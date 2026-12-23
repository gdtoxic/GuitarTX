#include "RouteCanvas.h"
#include "EffectRegistry.h"
#include "CabinetProcessor.h"
#include "GuitarTXLookAndFeel.h"

namespace
{
    constexpr float margin    = 12.0f;
    constexpr float ioWidth   = 30.0f;   // точка и подпись IN / OUT
    constexpr float gap       = 30.0f;   // между педалями: место для "+"
    constexpr float diamond   = 24.0f;
    constexpr float slotRadius = 8.0f;

    const juce::Colour wireColour  { 0xff5b636b };
    const juce::Colour blendColour { 0xff6f8fd8 };

    juce::String categoryOf(const juce::String& typeId)
    {
        for (const auto& descriptor : EffectRegistry::getAll())
            if (descriptor.typeId == typeId)
                return descriptor.category;

        return {};
    }
}

const juce::var RouteCanvas::pedalDragDescription { "GuitarTX.Pedal" };

juce::Colour RouteCanvas::categoryColour(const juce::String& category)
{
    if (category == "Dynamics")       return juce::Colour(0xff2fa37f);
    if (category == "Filter & EQ")    return juce::Colour(0xffc9a227);
    if (category == "Drive")          return juce::Colour(0xffd9542c);
    if (category == "Cabinet & Tone") return juce::Colour(0xff7d858e);
    if (category == "Pitch")          return juce::Colour(0xffc04a8e);
    if (category == "Modulation")     return juce::Colour(0xff7f5bd1);
    if (category == "Time")           return juce::Colour(0xff3478c9);
    if (category == "Special")        return juce::Colour(0xff2aa7b5);
    return juce::Colour(0xff6b7178);
}

//==============================================================================
// Педаль-картинка: корпус цвета группы, мини-ручки главных параметров, светодиод,
// табличка с именем и футсвитч (клик - вкл / выкл)
class PedalTile : public juce::Component
{
public:
    PedalTile(RouteCanvas& ownerCanvas, EffectBase& effectToShow)
        : owner(ownerCanvas), effect(effectToShow),
          colour(RouteCanvas::categoryColour(categoryOf(effectToShow.getTypeId()))),
          isCabinet(effectToShow.getTypeId() == CabinetProcessor::typeId)
    {
        // Мини-ручки: первые три числовых параметра (главные идут первыми в Layout эффектов)
        for (auto* parameter : effect.getParameters())
        {
            auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(parameter);

            if (ranged == nullptr || ranged->getParameterID() == EffectBase::enabledParameterId
                || dynamic_cast<juce::AudioParameterBool*>(parameter) != nullptr
                || dynamic_cast<juce::AudioParameterChoice*>(parameter) != nullptr)
                continue;

            knobs.push_back(ranged);

            if (knobs.size() == 3)
                break;
        }

        enabled = dynamic_cast<juce::RangedAudioParameter*>(effect.getValueTreeState().getParameter(EffectBase::enabledParameterId));
        setRepaintsOnMouseActivity(true);
        update();
    }

    EffectBase& getEffect() noexcept { return effect; }

    void setSelected(bool shouldBeSelected)
    {
        if (selected != shouldBeSelected)
        {
            selected = shouldBeSelected;
            repaint();
        }
    }

    // Вызывается таймером холста: перерисовка только при изменении
    void update()
    {
        juce::String signature = effect.isEffectEnabled() ? "1" : "0";
        signature << effect.getStatusText();

        for (auto* knob : knobs)
            signature << "|" << juce::String(knob->getValue(), 3);

        if (signature != lastSignature)
        {
            lastSignature = signature;
            repaint();
        }
    }

    juce::Rectangle<float> getFootswitchArea() const
    {
        auto area = getLocalBounds().toFloat().reduced(3.0f);
        return area.removeFromBottom(24.0f).withSizeKeepingCentre(19.0f, 19.0f);
    }

    void paint(juce::Graphics& g) override
    {
        const bool on = effect.isEffectEnabled();
        auto body = getLocalBounds().toFloat().reduced(3.0f);

        // Корпус
        const auto base = on ? colour : colour.withSaturation(colour.getSaturation() * 0.25f).darker(0.55f);
        g.setColour(base.darker(0.45f));
        g.fillRoundedRectangle(body.translated(0.0f, 2.0f), 7.0f);
        g.setColour(base);
        g.fillRoundedRectangle(body, 7.0f);
        g.setColour(base.brighter(0.25f).withAlpha(0.6f));
        g.drawRoundedRectangle(body.reduced(0.5f), 7.0f, 1.0f);

        auto inner = body.reduced(6.0f, 5.0f);

        if (isCabinet)
        {
            // Кабинет: решётка динамика вместо ручек
            auto grille = inner.removeFromTop(38.0f).withSizeKeepingCentre(inner.getWidth() - 4.0f, 34.0f);
            g.setColour(juce::Colours::black.withAlpha(0.45f));
            g.fillRoundedRectangle(grille, 4.0f);
            g.setColour(base.brighter(0.4f).withAlpha(0.35f));

            for (float y = grille.getY() + 4.0f; y < grille.getBottom() - 2.0f; y += 5.0f)
                for (float x = grille.getX() + 4.0f + std::fmod(y, 10.0f) * 0.3f; x < grille.getRight() - 2.0f; x += 5.0f)
                    g.fillEllipse(x - 1.0f, y - 1.0f, 2.0f, 2.0f);
        }
        else
        {
            // Мини-ручки: положение = значение параметра
            auto knobRow = inner.removeFromTop(24.0f);
            const int count = juce::jmax(1, (int) knobs.size());
            const float slot = knobRow.getWidth() / (float) count;

            for (size_t i = 0; i < knobs.size(); ++i)
            {
                const auto centre = juce::Point<float>(knobRow.getX() + slot * ((float) i + 0.5f), knobRow.getCentreY());
                const float radius = juce::jmin(8.5f, slot * 0.38f);
                const float angle = juce::MathConstants<float>::pi * (-0.75f + 1.5f * knobs[i]->getValue());

                g.setColour(juce::Colour(0xff1d1f22));
                g.fillEllipse(juce::Rectangle<float>(radius * 2.0f, radius * 2.0f).withCentre(centre));
                g.setColour(juce::Colours::white.withAlpha(on ? 0.9f : 0.4f));
                g.drawLine(centre.x, centre.y,
                           centre.x + std::sin(angle) * (radius - 1.5f),
                           centre.y - std::cos(angle) * (radius - 1.5f), 1.6f);
            }

            // Светодиод
            const auto led = juce::Rectangle<float>(6.0f, 6.0f).withCentre({ inner.getCentreX(), inner.getY() + 5.0f });
            g.setColour(on ? juce::Colour(0xffff3b30) : juce::Colour(0xff3a1714));
            g.fillEllipse(led);

            if (on)
            {
                g.setColour(juce::Colour(0xffff3b30).withAlpha(0.25f));
                g.fillEllipse(led.expanded(3.0f));
            }

            inner.removeFromTop(10.0f);
        }

        // Табличка с именем
        auto plate = inner.removeFromTop(22.0f);
        g.setColour(juce::Colours::black.withAlpha(0.28f));
        g.fillRoundedRectangle(plate, 3.0f);
        g.setColour(juce::Colours::white.withAlpha(on ? 0.95f : 0.55f));
        g.setFont(juce::FontOptions(11.5f, juce::Font::bold));
        g.drawFittedText(effect.getName().toUpperCase(), plate.toNearestInt().reduced(2, 0), juce::Justification::centred, 1, 0.7f);

        // Статус (OPEN / NO IR...) мелко под табличкой
        if (const auto status = on ? effect.getStatusText() : juce::String("OFF"); status.isNotEmpty())
        {
            g.setColour(juce::Colours::white.withAlpha(0.6f));
            g.setFont(juce::FontOptions(9.5f));
            g.drawText(status, inner.removeFromTop(11.0f), juce::Justification::centred, false);
        }

        // Футсвитч
        const auto foot = getFootswitchArea();
        const bool hot = isMouseOver() && foot.contains(getMouseXYRelative().toFloat());
        g.setColour(juce::Colour(0xffb8bec5).withAlpha(hot ? 1.0f : 0.85f));
        g.fillEllipse(foot);
        g.setColour(juce::Colour(0xff6e757d));
        g.drawEllipse(foot.reduced(3.0f), 1.2f);

        if (selected)
        {
            g.setColour(GuitarTXLookAndFeel::accent);
            g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(1.0f), 8.0f, 2.2f);
        }
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        dragStarted = false;

        if (e.mods.isPopupMenu())
        {
            owner.showPedalMenu(effect, *this);
            return;
        }

        if (getFootswitchArea().contains(e.position) && enabled != nullptr)
        {
            enabled->setValueNotifyingHost(effect.isEffectEnabled() ? 0.0f : 1.0f);
            update();
            footswitchPressed = true;
            return;
        }

        footswitchPressed = false;
        owner.setSelectedEffect(&effect);
    }

    void mouseDrag(const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu() || footswitchPressed || dragStarted || e.getDistanceFromDragStart() < 6)
            return;

        if (auto* container = juce::DragAndDropContainer::findParentDragContainerFor(this))
        {
            if (! container->isDragAndDropActive())
            {
                dragStarted = true;
                container->startDragging(RouteCanvas::pedalDragDescription, this);
            }
        }
    }

private:
    RouteCanvas& owner;
    EffectBase& effect;
    const juce::Colour colour;
    const bool isCabinet;

    std::vector<juce::RangedAudioParameter*> knobs;
    juce::RangedAudioParameter* enabled = nullptr;

    juce::String lastSignature;
    bool selected = false, footswitchPressed = false, dragStarted = false;
};

//==============================================================================
RouteCanvas::RouteCanvas(AudioEngine& engineToUse)
    : engine(engineToUse)
{
    setRepaintsOnMouseActivity(false);
    startTimerHz(12);
}

RouteCanvas::~RouteCanvas()
{
    stopTimer();
}

PedalTile* RouteCanvas::tileFor(const EffectBase* effect) const
{
    for (auto& tile : tiles)
        if (&tile->getEffect() == effect)
            return tile.get();

    return nullptr;
}

void RouteCanvas::refresh()
{
    tiles.clear();

    for (auto lane : AudioEngine::allLanes)
    {
        for (int i = 0; i < engine.getNumEffects(lane); ++i)
        {
            auto tile = std::make_unique<PedalTile>(*this, *engine.getEffect(i, lane));
            addAndMakeVisible(*tile);
            tiles.push_back(std::move(tile));
        }
    }

    // Выбор: педаль могла исчезнуть, Split / Merge - пропасть вместе с делением
    const bool routeSelected = selected == &engine.getSplitProcessor() || selected == &engine.getMergeProcessor();

    if ((routeSelected && ! engine.isSplit()) || (! routeSelected && selected != nullptr && tileFor(selected) == nullptr))
        setSelectedEffect(nullptr);
    else if (auto* tile = tileFor(selected))
        tile->setSelected(true);

    setSize(juce::jmax(getPreferredWidth(), getParentWidth()), getHeight());
    layoutPedals();
    repaint();
}

void RouteCanvas::setSelectedEffect(EffectBase* effect)
{
    const bool isRoute = effect == &engine.getSplitProcessor() || effect == &engine.getMergeProcessor();

    if (effect != nullptr && ! isRoute && tileFor(effect) == nullptr)
        effect = nullptr;

    for (auto& tile : tiles)
        tile->setSelected(&tile->getEffect() == effect);

    if (effect == selected)
        return;

    selected = effect;
    repaint();

    if (onSelectionChanged != nullptr)
        onSelectionChanged(selected);
}

//==============================================================================
int RouteCanvas::getPreferredWidth() const
{
    const int main = engine.getNumEffects(Lane::main);
    int columns = main;
    float extra = 0.0f;

    if (engine.isSplit())
    {
        columns += juce::jmax(1, juce::jmax(engine.getNumEffects(Lane::pathA), engine.getNumEffects(Lane::pathB)))
                 + engine.getNumEffects(Lane::post);
        extra = 2.0f * (diamond + gap);
    }

    return (int) std::ceil(2.0f * margin + 2.0f * (ioWidth + gap) + (float) columns * (pedalWidth + gap) + extra);
}

float RouteCanvas::rowCentre(Lane lane) const
{
    const float h = (float) getHeight();

    if (! engine.isSplit())
        return h * 0.5f;

    const float top    = 6.0f + pedalHeight * 0.5f;
    const float bottom = h - 6.0f - pedalHeight * 0.5f;

    switch (lane)
    {
        case Lane::pathA: return top;
        case Lane::pathB: return bottom;
        case Lane::main:
        case Lane::post:  break;
    }

    return (top + bottom) * 0.5f;
}

void RouteCanvas::layoutPedals()
{
    slots.clear();

    const bool split = engine.isSplit();
    const float centre = rowCentre(Lane::main);
    float x = margin;

    inPoint = { x + 6.0f, centre };
    x += ioWidth + gap;

    auto placeRow = [this](Lane lane, float startX, float y)
    {
        float rowX = startX;

        for (int i = 0; i < engine.getNumEffects(lane); ++i)
        {
            slots.push_back({ lane, i, { rowX - gap * 0.5f, y } });

            if (auto* tile = tileFor(engine.getEffect(i, lane)))
                tile->setBounds(juce::roundToInt(rowX), juce::roundToInt(y - pedalHeight * 0.5f), pedalWidth, pedalHeight);

            rowX += pedalWidth + gap;
        }

        return rowX;
    };

    x = placeRow(Lane::main, x, centre);
    slots.push_back({ Lane::main, engine.getNumEffects(Lane::main), { x - gap * 0.5f, centre } });

    if (split)
    {
        splitX = x + diamond * 0.5f;
        splitDiamond = juce::Rectangle<float>(diamond, diamond).withCentre({ splitX, centre });
        x += diamond + gap;

        const int columns = juce::jmax(1, juce::jmax(engine.getNumEffects(Lane::pathA), engine.getNumEffects(Lane::pathB)));
        const float pathWidth = (float) columns * (pedalWidth + gap);

        for (auto lane : { Lane::pathA, Lane::pathB })
        {
            const float y = rowCentre(lane);
            const int count = engine.getNumEffects(lane);
            const float end = placeRow(lane, x, y);

            // Пустая ветка: "+" посередине провода
            if (count == 0)
                slots.push_back({ lane, 0, { x + (pathWidth - gap) * 0.5f, y } });
            else
                slots.push_back({ lane, count, { end - gap * 0.5f, y } });
        }

        x += pathWidth;
        mergeX = x + diamond * 0.5f;
        mergeDiamond = juce::Rectangle<float>(diamond, diamond).withCentre({ mergeX, centre });
        x += diamond + gap;

        x = placeRow(Lane::post, x, centre);
        slots.push_back({ Lane::post, engine.getNumEffects(Lane::post), { x - gap * 0.5f, centre } });
    }
    else
    {
        splitDiamond = mergeDiamond = {};
    }

    outPoint = { x + 6.0f, centre };
}

void RouteCanvas::resized()
{
    layoutPedals();
}

//==============================================================================
void RouteCanvas::paint(juce::Graphics& g)
{
    g.fillAll(GuitarTXLookAndFeel::card);

    const float centre = rowCentre(Lane::main);
    const bool split = engine.isSplit();
    const bool blend = engine.getPathBMode() == AudioEngine::PathBMode::blend;

    // Провода
    g.setColour(wireColour);

    if (! split)
    {
        g.drawLine(inPoint.x, centre, outPoint.x, centre, 3.0f);
    }
    else
    {
        g.drawLine(inPoint.x, centre, splitX, centre, 3.0f);
        g.drawLine(mergeX, centre, outPoint.x, centre, 3.0f);

        for (auto lane : { Lane::pathA, Lane::pathB })
        {
            const float y = rowCentre(lane);
            juce::Path wire;
            wire.startNewSubPath(splitX, centre);
            wire.lineTo(splitX, y);
            wire.lineTo(mergeX, y);
            wire.lineTo(mergeX, centre);

            if (lane == Lane::pathB && blend)
            {
                // Blend: каждая педаль отдельно от Split, выходы складываются - пунктир
                juce::Path dashed;
                const float dashes[] { 7.0f, 5.0f };
                juce::PathStrokeType(3.0f).createDashedStroke(dashed, wire, dashes, 2);
                g.setColour(blendColour);
                g.fillPath(dashed);
                g.setColour(wireColour);
            }
            else
            {
                g.strokePath(wire, juce::PathStrokeType(3.0f));
            }
        }

        // Подписи веток
        g.setFont(juce::FontOptions(11.0f, juce::Font::bold));
        g.setColour(GuitarTXLookAndFeel::mutedText);
        // Слева от вертикали сплита: там пусто, педали веток не перекрываются
        g.drawText("A", juce::Rectangle<float>(splitX - 66.0f, rowCentre(Lane::pathA) - 7.0f, 60.0f, 14.0f), juce::Justification::centredRight);
        g.setColour(blend ? blendColour : GuitarTXLookAndFeel::mutedText);
        g.drawText(blend ? "B BLEND" : "B", juce::Rectangle<float>(splitX - 66.0f, rowCentre(Lane::pathB) - 7.0f, 60.0f, 14.0f),
                   juce::Justification::centredRight);
    }

    // IN / OUT
    g.setColour(GuitarTXLookAndFeel::text);
    g.fillEllipse(juce::Rectangle<float>(10.0f, 10.0f).withCentre(inPoint));
    g.fillEllipse(juce::Rectangle<float>(10.0f, 10.0f).withCentre(outPoint));
    g.setColour(GuitarTXLookAndFeel::mutedText);
    g.setFont(juce::FontOptions(11.0f, juce::Font::bold));
    g.drawText("IN",  juce::Rectangle<float>(inPoint.x - 14.0f, centre + 8.0f, 28.0f, 14.0f), juce::Justification::centred);
    g.drawText("OUT", juce::Rectangle<float>(outPoint.x - 16.0f, centre + 8.0f, 32.0f, 14.0f), juce::Justification::centred);

    // Ромбы Split / Merge
    auto drawDiamond = [&](juce::Rectangle<float> area, bool isSelected, bool isHover, const juce::String& text)
    {
        juce::Path shape;
        shape.addRectangle(area.withSizeKeepingCentre(area.getWidth() * 0.72f, area.getHeight() * 0.72f));
        shape.applyTransform(juce::AffineTransform::rotation(juce::MathConstants<float>::pi * 0.25f, area.getCentreX(), area.getCentreY()));

        g.setColour(isSelected ? GuitarTXLookAndFeel::accent : (isHover ? juce::Colour(0xff8a939c) : juce::Colour(0xff6b737b)));
        g.fillPath(shape);
        g.setColour(juce::Colours::black.withAlpha(0.8f));
        g.setFont(juce::FontOptions(10.0f, juce::Font::bold));
        g.drawText(text, area, juce::Justification::centred);
    };

    if (split)
    {
        auto& splitter = engine.getSplitProcessor();
        const bool crossover = splitter.getMode() == SplitProcessor::Mode::crossover;

        drawDiamond(splitDiamond, selected == &splitter, hoverHandle == Handle::split, crossover ? "X" : "Y");
        drawDiamond(mergeDiamond, selected == &engine.getMergeProcessor(), hoverHandle == Handle::merge, "+");

        if (crossover)
        {
            g.setColour(GuitarTXLookAndFeel::mutedText);
            g.setFont(juce::FontOptions(10.0f));
            g.drawText(juce::String(juce::roundToInt(splitter.getFrequency())) + " Hz",
                       splitDiamond.withSizeKeepingCentre(60.0f, 12.0f).translated(0.0f, 20.0f), juce::Justification::centred);
        }
    }

    // "+" на проводах
    for (const auto& slot : slots)
    {
        const bool hot = hoverSlot.has_value() && hoverSlot->lane == slot.lane && hoverSlot->index == slot.index;
        const auto circle = juce::Rectangle<float>(slotRadius * 2.0f, slotRadius * 2.0f).withCentre(slot.position);

        g.setColour(hot ? GuitarTXLookAndFeel::accent : juce::Colour(0xff2c3136));
        g.fillEllipse(circle);
        g.setColour(hot ? juce::Colours::black : GuitarTXLookAndFeel::mutedText);
        g.drawLine(slot.position.x - 4.0f, slot.position.y, slot.position.x + 4.0f, slot.position.y, 1.5f);
        g.drawLine(slot.position.x, slot.position.y - 4.0f, slot.position.x, slot.position.y + 4.0f, 1.5f);
    }

    if (engine.getAllEffects().empty() && ! split)
    {
        g.setColour(GuitarTXLookAndFeel::mutedText);
        g.setFont(juce::FontOptions(13.0f));
        g.drawText("Empty chain - press + to add a pedal", getLocalBounds().withTrimmedTop(getHeight() / 2 + 16).removeFromTop(20),
                   juce::Justification::centred);
    }
}

void RouteCanvas::paintOverChildren(juce::Graphics& g)
{
    // Куда встанет педаль при перетаскивании
    if (dropSlot.has_value())
    {
        const auto& p = dropSlot->position;
        g.setColour(GuitarTXLookAndFeel::accent);
        g.fillRoundedRectangle(p.x - 3.0f, p.y - pedalHeight * 0.5f, 6.0f, (float) pedalHeight, 3.0f);
    }

    // Новое место Split / Merge при перетаскивании ромба
    if (draggingHandle != Handle::none)
    {
        g.setColour(GuitarTXLookAndFeel::accent.withAlpha(0.8f));
        g.fillRoundedRectangle(handleDragX - 2.0f, 4.0f, 4.0f, (float) getHeight() - 8.0f, 2.0f);
    }
}

//==============================================================================
std::optional<RouteCanvas::Slot> RouteCanvas::nearestSlot(juce::Point<float> point, float maxDistance) const
{
    std::optional<Slot> best;
    float bestDistance = maxDistance;

    for (const auto& slot : slots)
    {
        // По горизонтали точнее, по вертикали - по ряду
        const float dx = std::abs(slot.position.x - point.x);
        const float dy = std::abs(slot.position.y - point.y) * 0.5f;
        const float distance = dx + dy;

        if (distance < bestDistance)
        {
            bestDistance = distance;
            best = slot;
        }
    }

    return best;
}

std::optional<RouteCanvas::Slot> RouteCanvas::slotUnderMouse(juce::Point<float> point) const
{
    for (const auto& slot : slots)
        if (slot.position.getDistanceFrom(point) <= slotRadius + 3.0f)
            return slot;

    return std::nullopt;
}

void RouteCanvas::mouseMove(const juce::MouseEvent& e)
{
    const auto slot = slotUnderMouse(e.position);
    const auto handle = splitDiamond.expanded(4.0f).contains(e.position) ? Handle::split
                      : mergeDiamond.expanded(4.0f).contains(e.position) ? Handle::merge
                                                                          : Handle::none;

    const bool slotChanged = slot.has_value() != hoverSlot.has_value()
                          || (slot.has_value() && (slot->lane != hoverSlot->lane || slot->index != hoverSlot->index));

    if (slotChanged || handle != hoverHandle)
    {
        hoverSlot = slot;
        hoverHandle = handle;
        setMouseCursor(handle != Handle::none ? juce::MouseCursor::LeftRightResizeCursor
                     : slot.has_value()       ? juce::MouseCursor::PointingHandCursor
                                              : juce::MouseCursor::NormalCursor);
        repaint();
    }
}

void RouteCanvas::mouseExit(const juce::MouseEvent&)
{
    if (hoverSlot.has_value() || hoverHandle != Handle::none)
    {
        hoverSlot.reset();
        hoverHandle = Handle::none;
        repaint();
    }
}

void RouteCanvas::mouseDown(const juce::MouseEvent& e)
{
    draggingHandle = Handle::none;

    if (e.mods.isPopupMenu())
    {
        showRouteMenu(e.getPosition());
        return;
    }

    if (auto slot = slotUnderMouse(e.position))
    {
        if (onAddRequested == nullptr || ! onAddRequested(*slot))
            showAddMenu(*slot);

        return;
    }

    if (splitDiamond.expanded(4.0f).contains(e.position))
    {
        setSelectedEffect(&engine.getSplitProcessor());
        draggingHandle = Handle::split;
    }
    else if (mergeDiamond.expanded(4.0f).contains(e.position))
    {
        setSelectedEffect(&engine.getMergeProcessor());
        draggingHandle = Handle::merge;
    }

    handleDragX = e.position.x;
}

void RouteCanvas::mouseDrag(const juce::MouseEvent& e)
{
    if (draggingHandle == Handle::none || e.getDistanceFromDragStart() < 6)
        return;

    handleDragX = e.position.x;
    repaint();
}

void RouteCanvas::mouseUp(const juce::MouseEvent& e)
{
    const auto handle = std::exchange(draggingHandle, Handle::none);

    if (handle == Handle::none || e.getDistanceFromDragStart() < 6)
    {
        repaint();
        return;
    }

    // Сколько педалей окажется левее нового места ромба
    auto countLeft = [this, x = e.position.x](Lane lane)
    {
        int count = 0;

        for (int i = 0; i < engine.getNumEffects(lane); ++i)
            if (auto* tile = tileFor(engine.getEffect(i, lane)); tile != nullptr && (float) tile->getBounds().getCentreX() < x)
                ++count;

        return count;
    };

    const bool moved = handle == Handle::split
                     ? engine.setSplitPosition(countLeft(Lane::main) + countLeft(Lane::pathA))
                     : engine.setMergePosition(countLeft(Lane::pathA) + countLeft(Lane::post));

    if (! moved)
    {
        juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::InfoIcon, "Route",
                                               "Sub 808 makes only its own sound, so it can stay only in path A or B.");
    }

    changed();
}

//==============================================================================
// Drag & drop: педали холста и эффекты из библиотеки
bool RouteCanvas::isInterestedInDragSource(const SourceDetails& details)
{
    if (details.description == pedalDragDescription)
        return dynamic_cast<PedalTile*>(details.sourceComponent.get()) != nullptr;

    return details.description.toString().startsWith(libraryDragPrefix);
}

void RouteCanvas::itemDragEnter(const SourceDetails& details)
{
    itemDragMove(details);
}

void RouteCanvas::itemDragMove(const SourceDetails& details)
{
    dropSlot = nearestSlot(details.localPosition.toFloat(), 90.0f);
    repaint();
}

void RouteCanvas::itemDragExit(const SourceDetails&)
{
    dropSlot.reset();
    repaint();
}

void RouteCanvas::itemDropped(const SourceDetails& details)
{
    const auto slot = nearestSlot(details.localPosition.toFloat(), 90.0f);
    dropSlot.reset();

    if (! slot.has_value())
    {
        repaint();
        return;
    }

    const auto description = details.description.toString();

    if (description.startsWith(libraryDragPrefix))
    {
        addEffectAt(description.fromFirstOccurrenceOf(libraryDragPrefix, false, false), *slot);
        return;
    }

    auto* tile = dynamic_cast<PedalTile*>(details.sourceComponent.get());

    if (tile == nullptr)
        return;

    Lane fromLane = Lane::main;
    int fromIndex = -1;

    if (! engine.locate(&tile->getEffect(), fromLane, fromIndex))
        return;

    bool moved = false;

    if (fromLane == slot->lane)
    {
        // Позиция "между" педалями; после изъятия исходной всё правее сдвигается влево
        const int toIndex = slot->index > fromIndex ? slot->index - 1 : slot->index;

        if (toIndex != fromIndex)
        {
            engine.moveEffect(fromIndex, toIndex, fromLane);
            moved = true;
        }
    }
    else
    {
        moved = engine.moveEffectToLane(fromLane, fromIndex, slot->lane, slot->index);
    }

    if (! moved)
    {
        repaint();
        return;
    }

    // Педаль-источник ещё участвует в завершении drag: пересоздаём педали позже
    juce::Component::SafePointer<RouteCanvas> safeThis(this);
    juce::MessageManager::callAsync([safeThis] { if (safeThis != nullptr) safeThis->changed(); });
}

//==============================================================================
bool RouteCanvas::addEffectAt(const juce::String& typeId, const Slot& slot)
{
    auto* effect = engine.insertEffect(typeId, slot.index, slot.lane);

    if (effect == nullptr)
    {
        juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::InfoIcon, "Add pedal",
                                               EffectRegistry::isParallelOnly(typeId)
                                                   ? juce::String("Sub 808 makes only its own sound - put it into path A or B of a split.")
                                                   : juce::String("This row is full."));
        return false;
    }

    // Педаль создаётся асинхронно с колбэком библиотеки - пересоздаём педали сразу
    changed();
    setSelectedEffect(effect);
    return true;
}

void RouteCanvas::showAddMenu(const Slot& slot)
{
    juce::PopupMenu menu;
    const auto& registry = EffectRegistry::getAll();

    std::vector<size_t> available;

    for (size_t i = 0; i < registry.size(); ++i)
        if (engine.canPlace(registry[i].typeId, slot.lane))
            available.push_back(i);

    std::stable_sort(available.begin(), available.end(), [&registry](size_t a, size_t b)
    {
        return registry[a].displayName.compareNatural(registry[b].displayName) < 0;
    });

    if (pickerAlphabetical)
    {
        for (const size_t i : available)
            menu.addItem((int) i + 1, registry[i].displayName);
    }
    else
    {
        for (const auto& category : EffectRegistry::getCategories())
        {
            bool headerAdded = false;

            for (const size_t i : available)
            {
                if (registry[i].category != category)
                    continue;

                if (! headerAdded)
                {
                    menu.addSectionHeader(category);
                    headerAdded = true;
                }

                menu.addItem((int) i + 1, registry[i].displayName);
            }
        }
    }

    static constexpr int splitHereId = 900, sortByGroupId = 1000, sortAlphabeticalId = 1001;

    menu.addSeparator();

    if (! engine.isSplit() && slot.lane == Lane::main)
        menu.addItem(splitHereId, "Split the signal here (paths A / B)");

    juce::PopupMenu sortMenu;
    sortMenu.addItem(sortByGroupId,      "By group", true, ! pickerAlphabetical);
    sortMenu.addItem(sortAlphabeticalId, "A-Z",      true, pickerAlphabetical);
    menu.addSubMenu(pickerAlphabetical ? "Sort: A-Z" : "Sort: by group", sortMenu);

    juce::Component::SafePointer<RouteCanvas> safeThis(this);
    const auto area = localAreaToGlobal(juce::Rectangle<float>(slotRadius * 2.0f, slotRadius * 2.0f).withCentre(slot.position).toNearestInt());

    menu.showMenuAsync(juce::PopupMenu::Options().withTargetScreenArea(area),
                       [safeThis, slot](int result)
                       {
                           if (safeThis == nullptr || result == 0)
                               return;

                           if (result == sortByGroupId || result == sortAlphabeticalId)
                           {
                               setPickerAlphabetical(result == sortAlphabeticalId);

                               if (safeThis->onPickerSortChanged != nullptr)
                                   safeThis->onPickerSortChanged();

                               safeThis->showAddMenu(slot);
                               return;
                           }

                           if (result == splitHereId)
                           {
                               safeThis->engine.setSplit(true);
                               safeThis->engine.setSplitPosition(slot.index);
                               safeThis->changed();
                               safeThis->setSelectedEffect(&safeThis->engine.getSplitProcessor());
                               return;
                           }

                           const auto& entries = EffectRegistry::getAll();

                           if (juce::isPositiveAndNotGreaterThan(result, (int) entries.size()))
                               safeThis->addEffectAt(entries[(size_t) result - 1].typeId, slot);
                       });
}

void RouteCanvas::showPedalMenu(EffectBase& effect, juce::Component& target)
{
    juce::PopupMenu menu;
    menu.addSectionHeader(effect.getName());
    menu.addItem(1, "Duplicate");
    menu.addItem(2, "Remove");
    menu.addSeparator();
    menu.addItem(3, "MIDI: footswitch On/Off...", onPedalMidiMenu != nullptr);

    juce::Component::SafePointer<RouteCanvas> safeThis(this);
    juce::Component::SafePointer<juce::Component> safeTarget(&target);
    auto* effectPtr = &effect;

    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&target),
                       [safeThis, safeTarget, effectPtr](int result)
                       {
                           if (safeThis == nullptr || safeThis->tileFor(effectPtr) == nullptr)
                               return;

                           if (result == 1)
                               safeThis->duplicateEffect(*effectPtr);
                           else if (result == 2)
                               safeThis->removeEffect(effectPtr);
                           else if (result == 3 && safeTarget != nullptr && safeThis->onPedalMidiMenu != nullptr)
                               safeThis->onPedalMidiMenu(*effectPtr, *safeTarget);
                       });
}

void RouteCanvas::showRouteMenu(juce::Point<int> where)
{
    static constexpr int splitId = 1, serialId = 2, blendId = 3, unsplitId = 4;

    juce::PopupMenu menu;
    menu.addSectionHeader("Route");

    if (! engine.isSplit())
    {
        menu.addItem(splitId, "Split the signal (paths A / B) at the end of the chain");
    }
    else
    {
        const bool blend = engine.getPathBMode() == AudioEngine::PathBMode::blend;
        menu.addItem(serialId, "Path B: pedals in series", true, ! blend);
        menu.addItem(blendId,  "Path B: Blend - each pedal gets the split signal, outputs add up", true, blend);
        menu.addSeparator();
        menu.addItem(unsplitId, "Remove split (paths go back into one chain)");
    }

    juce::Component::SafePointer<RouteCanvas> safeThis(this);

    menu.showMenuAsync(juce::PopupMenu::Options().withTargetScreenArea(localAreaToGlobal(juce::Rectangle<int>(where.x, where.y, 1, 1))),
                       [safeThis](int result)
                       {
                           if (safeThis == nullptr || result == 0)
                               return;

                           auto& engine = safeThis->engine;

                           if (result == splitId)
                               engine.setSplit(true);
                           else if (result == serialId)
                               engine.setPathBMode(AudioEngine::PathBMode::serial);
                           else if (result == blendId)
                               engine.setPathBMode(AudioEngine::PathBMode::blend);
                           else if (result == unsplitId)
                               engine.setSplit(false);

                           safeThis->changed();
                       });
}

void RouteCanvas::duplicateEffect(EffectBase& effect)
{
    Lane lane = Lane::main;
    int index = -1;

    if (! engine.locate(&effect, lane, index))
        return;

    const auto state = effect.saveState();

    if (auto* copy = engine.insertEffect(effect.getTypeId(), index + 1, lane))
    {
        copy->loadState(state, engine.getActiveScene());
        changed();
        setSelectedEffect(copy);
    }
}

void RouteCanvas::removeEffect(EffectBase* effect)
{
    Lane lane = Lane::main;
    int index = -1;

    if (! engine.locate(effect, lane, index))
        return;

    // Сначала убираем панель параметров (она держит attachments к эффекту)
    if (selected == effect)
        setSelectedEffect(nullptr);

    tiles.clear();
    engine.removeEffect(index, lane);
    changed();
}

juce::String RouteCanvas::describeSlot(const Slot& slot) const
{
    const juce::String position = "position " + juce::String(slot.index + 1);

    switch (slot.lane)
    {
        case Lane::main:  return (engine.isSplit() ? "before the split, " : "the chain, ") + position;
        case Lane::pathA: return "path A, " + position;
        case Lane::pathB: return "path B, " + position;
        case Lane::post:  return "after the merge, " + position;
    }

    return position;
}

void RouteCanvas::changed()
{
    refresh();

    if (onRackChanged != nullptr)
        onRackChanged();
}

void RouteCanvas::timerCallback()
{
    for (auto& tile : tiles)
        tile->update();

    // Режим Split (Y / X) и частота меняются с панели - ромб перерисовываем
    if (engine.isSplit())
        repaint(splitDiamond.expanded(40.0f, 24.0f).toNearestInt());
}

//==============================================================================
SceneTabs::SceneTabs(AudioEngine& engineToUse)
    : engine(engineToUse)
{
    startTimerHz(6);
}

juce::Rectangle<int> SceneTabs::getTabBounds(int scene) const
{
    const int width = juce::jmin(130, getWidth() / AudioEngine::numScenes);
    return { scene * width, 0, width - 4, getHeight() };
}

void SceneTabs::paint(juce::Graphics& g)
{
    const int active = engine.getActiveScene();

    for (int scene = 0; scene < AudioEngine::numScenes; ++scene)
    {
        const auto area = getTabBounds(scene).toFloat();
        const bool isActive = scene == active;

        g.setColour(isActive ? GuitarTXLookAndFeel::accent : (scene == hovered ? GuitarTXLookAndFeel::track : GuitarTXLookAndFeel::buttonFill));
        g.fillRoundedRectangle(area, 5.0f);

        auto text = area.reduced(8.0f, 0.0f);

        // Точка: у сцены есть свои значения
        if (engine.sceneHasValues(scene))
        {
            g.setColour(isActive ? GuitarTXLookAndFeel::background : GuitarTXLookAndFeel::accent);
            g.fillEllipse(juce::Rectangle<float>(6.0f, 6.0f).withCentre({ text.getX() + 3.0f, area.getCentreY() }));
            text.removeFromLeft(12.0f);
        }

        // Своё имя - с номером сцены впереди
        const auto name = engine.getSceneName(scene);
        const bool custom = name != "Scene " + juce::String(scene + 1);

        g.setColour(isActive ? GuitarTXLookAndFeel::background : GuitarTXLookAndFeel::text);
        g.setFont(juce::FontOptions(12.5f, isActive ? juce::Font::bold : juce::Font::plain));
        g.drawFittedText(custom ? juce::String(scene + 1) + "  " + name : name, text.toNearestInt(),
                         juce::Justification::centredLeft, 1, 0.8f);
    }
}

void SceneTabs::mouseDown(const juce::MouseEvent& e)
{
    for (int scene = 0; scene < AudioEngine::numScenes; ++scene)
    {
        if (! getTabBounds(scene).contains(e.getPosition()))
            continue;

        if (e.mods.isPopupMenu())
        {
            if (onMenu != nullptr)
                onMenu(scene, *this);
        }
        else if (onSelect != nullptr)
        {
            onSelect(scene);
        }

        repaint();
        return;
    }
}

void SceneTabs::mouseMove(const juce::MouseEvent& e)
{
    int now = -1;

    for (int scene = 0; scene < AudioEngine::numScenes; ++scene)
        if (getTabBounds(scene).contains(e.getPosition()))
            now = scene;

    if (now != hovered)
    {
        hovered = now;
        repaint();
    }
}

void SceneTabs::mouseExit(const juce::MouseEvent&)
{
    hovered = -1;
    repaint();
}

void SceneTabs::timerCallback()
{
    juce::String signature(engine.getActiveScene());

    for (int scene = 0; scene < AudioEngine::numScenes; ++scene)
        signature << "|" << engine.getSceneName(scene) << (engine.sceneHasValues(scene) ? "*" : "");

    if (signature != lastSignature)
    {
        lastSignature = signature;
        repaint();
    }
}

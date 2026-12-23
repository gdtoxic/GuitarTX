#include "EffectLibrary.h"
#include "EffectRegistry.h"
#include "RouteCanvas.h"
#include "GuitarTXLookAndFeel.h"

namespace
{
    const EffectLibrary::Info infos[] {
        { "noiseGate",   "Cuts hiss and hum between notes. Tight high-gain stops.",
                         "First in the chain, before the drive" },
        { "compressor",  "Evens out the level: more sustain, softer peaks.",
                         "Early: after the gate, before the drive" },
        { "wah",         "Sweeping filter: pedal, auto (follows picking) or LFO.",
                         "Before the drive" },
        { "overdrive",   "Mild drive, or a boost in front of a high-gain amp.",
                         "Before Distortion" },
        { "distortion",  "High-gain amp: models, gain, tone stack, power amp.",
                         "The core of the chain, before the Cabinet" },
        { "cabinet",     "Speaker cabinet: built-in models or your own IR files.",
                         "Right after the drive / amp" },
        { "toneMatch",   "Learns the tone of a reference recording and matches it.",
                         "After the Cabinet" },
        { "pitch",       "Octaves, whammy and dive bombs.",
                         "Before the drive for tracking, after it for wild sounds" },
        { "harmonizer",  "Adds harmony voices in your key.",
                         "After the Cabinet, or on path B" },
        { "modulation",  "Chorus, flanger, phaser, tremolo.",
                         "After the Cabinet (phaser also before the drive)" },
        { "delay",       "Repeats: digital, tape or ping-pong.",
                         "Near the end, before the Reverb; or on path B for wet / dry" },
        { "reverb",      "Room, plate or hall space.",
                         "Last; or on path B for wet / dry" },
        { "eq",          "Parametric EQ: cut mud, add presence.",
                         "After the Cabinet to shape the final tone" },
        { "chaos",       "Fuzz, bit crush and ring modulation.",
                         "Anywhere for noise; on path B to blend it in" },
        { "glitch",      "Stutter, glitch and freeze in time with the tempo.",
                         "Near the end, after the Cabinet" },
        { "sub808",      "Synth sub-bass that follows your notes - only its own sound.",
                         "Path A or B of a split (never alone in series)" },
    };

    void setValue(EffectBase& effect, const char* id, float value)
    {
        if (auto* parameter = effect.getValueTreeState().getParameter(id))
            parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
    }
}

const EffectLibrary::Info* EffectLibrary::findInfo(const juce::String& typeId)
{
    for (const auto& info : infos)
        if (typeId == info.typeId)
            return &info;

    return nullptr;
}

//==============================================================================
juce::StringArray EffectLibrary::adviseRoute(const AudioEngine& engine)
{
    using L = AudioEngine::Lane;
    juce::StringArray tips;

    auto typesOf = [&engine](std::initializer_list<L> lanes)
    {
        juce::StringArray types;

        for (auto lane : lanes)
            for (int i = 0; i < engine.getNumEffects(lane); ++i)
                types.add(engine.getEffect(i, lane)->getTypeId());

        return types;
    };

    // Порядок вдоль каждой ветки сигнала
    std::vector<juce::StringArray> paths { typesOf({ L::main }) };

    if (engine.isSplit())
        paths = { typesOf({ L::main, L::pathA, L::post }), typesOf({ L::main, L::pathB, L::post }) };

    auto before = [&paths](const char* first, std::initializer_list<const char*> seconds)
    {
        for (const auto& path : paths)
            for (int i = 0; i < path.size(); ++i)
                if (path[i] == first)
                    for (int j = i + 1; j < path.size(); ++j)
                        for (auto* second : seconds)
                            if (path[j] == second)
                                return true;

        return false;
    };

    auto anywhere = [&paths](const char* type)
    {
        for (const auto& path : paths)
            if (path.contains(type))
                return true;

        return false;
    };

    if (before("reverb", { "distortion", "overdrive" }))
        tips.add("Reverb before the drive sounds muddy - it usually goes after the Cabinet.");

    if (before("delay", { "distortion", "overdrive" }))
        tips.add("Delay before the drive smears the repeats - move it after the Cabinet.");

    if (before("cabinet", { "distortion", "overdrive" }))
        tips.add("Cabinet before the drive - usually the drive goes first, then the Cabinet.");

    if (before("distortion", { "wah" }))
        tips.add("Wah after the drive sounds harsh - try it before the drive.");

    if (before("distortion", { "noiseGate" }) || before("overdrive", { "noiseGate" }))
        tips.add("Noise Gate works best at the start of the chain, before the drive.");

    if (anywhere("distortion") && ! anywhere("cabinet"))
        tips.add("High gain without a Cabinet sounds fizzy - add a Cabinet after Distortion.");

    if (engine.isSplit() && engine.getNumEffects(L::pathA) == 0 && engine.getNumEffects(L::pathB) == 0
        && engine.getPathBMode() == AudioEngine::PathBMode::serial)
        tips.add("Both paths are empty - the signal is just doubled (+6 dB). Add pedals to A or B.");

    return tips;
}

//==============================================================================
juce::String EffectLibrary::templateName(Template preset)
{
    switch (preset)
    {
        case Template::basicRig:     return "Basic rig";
        case Template::wetDry:       return "Wet / Dry";
        case Template::lowHighSplit: return "Low / High split";
        case Template::dualAmp:      return "Dual amp (stereo)";
    }

    return {};
}

void EffectLibrary::applyTemplate(AudioEngine& engine, Template preset)
{
    using L = AudioEngine::Lane;

    engine.setSplit(false);
    engine.clearEffects();

    auto add = [&engine](const char* typeId, L lane = L::main) -> EffectBase*
    {
        return engine.insertEffect(typeId, -1, lane);
    };

    switch (preset)
    {
        case Template::basicRig:
            add("noiseGate");
            if (auto* od = add("overdrive")) { setValue(*od, "drive", 4.0f); setValue(*od, "level", 0.0f); }
            add("distortion");
            add("cabinet");
            if (auto* delay = add("delay")) setValue(*delay, "mix", 15.0f);
            if (auto* reverb = add("reverb")) setValue(*reverb, "mix", 15.0f);
            break;

        case Template::wetDry:
            // Сухая ветка A и только "мокрые" повторы и хвост в B
            add("noiseGate");
            add("distortion");
            add("cabinet");
            engine.setSplit(true);
            if (auto* delay = add("delay", L::pathB)) setValue(*delay, "mix", 100.0f);
            if (auto* reverb = add("reverb", L::pathB)) setValue(*reverb, "mix", 100.0f);
            setValue(engine.getMergeProcessor(), "levelB", -10.0f);
            break;

        case Template::lowHighSplit:
            // Низ чистый и плотный, верх с перегрузом
            add("noiseGate");
            engine.setSplit(true);
            setValue(engine.getSplitProcessor(), "mode", 1.0f);
            setValue(engine.getSplitProcessor(), "freq", 250.0f);
            add("compressor", L::pathA);
            add("distortion", L::pathB);
            add("cabinet", L::post);
            add("eq", L::post);
            break;

        case Template::dualAmp:
            // Два усилителя по разным сторонам стерео
            add("noiseGate");
            engine.setSplit(true);
            add("distortion", L::pathA);
            add("cabinet", L::pathA);
            if (auto* od = add("overdrive", L::pathB)) { setValue(*od, "drive", 4.0f); setValue(*od, "level", 0.0f); }
            if (auto* dist = add("distortion", L::pathB)) setValue(*dist, "model", 2.0f);
            add("cabinet", L::pathB);
            setValue(engine.getMergeProcessor(), "panA", -70.0f);
            setValue(engine.getMergeProcessor(), "panB", 70.0f);
            setValue(engine.getMergeProcessor(), "levelA", -3.0f);
            setValue(engine.getMergeProcessor(), "levelB", -3.0f);
            if (auto* reverb = add("reverb", L::post)) setValue(*reverb, "mix", 12.0f);
            break;
    }
}

//==============================================================================
// Список карточек: группы в порядке цепочки, фильтр по поиску
class EffectLibrary::CardList : public juce::Component
{
public:
    explicit CardList(EffectLibrary& ownerLibrary) : owner(ownerLibrary)
    {
        setFilter({});
    }

    void setFilter(const juce::String& text)
    {
        rows.clear();
        const auto& registry = EffectRegistry::getAll();

        for (const auto& category : EffectRegistry::getCategories())
        {
            bool header = false;

            for (const auto& descriptor : registry)
            {
                if (descriptor.category != category)
                    continue;

                const auto* info = findInfo(descriptor.typeId);
                const auto haystack = descriptor.displayName + " " + category + " " + (info != nullptr ? info->description : "");

                if (text.isNotEmpty() && ! haystack.containsIgnoreCase(text))
                    continue;

                if (! header)
                {
                    rows.push_back({ category, {}, true });
                    header = true;
                }

                rows.push_back({ category, descriptor.typeId, false });
            }
        }

        int height = 0;

        for (const auto& row : rows)
            height += row.header ? headerHeight : cardHeight;

        setSize(getWidth(), height + 4);
        repaint();
    }

    void paint(juce::Graphics& g) override
    {
        int y = 0;

        for (size_t i = 0; i < rows.size(); ++i)
        {
            const auto& row = rows[i];

            if (row.header)
            {
                g.setColour(RouteCanvas::categoryColour(row.category));
                g.setFont(juce::FontOptions(11.0f, juce::Font::bold));
                g.drawText(row.category.toUpperCase(), 4, y + 6, getWidth() - 8, headerHeight - 6, juce::Justification::centredLeft);
                y += headerHeight;
                continue;
            }

            auto card = juce::Rectangle<int>(0, y, getWidth(), cardHeight).reduced(2, 2).toFloat();
            g.setColour((int) i == hovered ? GuitarTXLookAndFeel::track : GuitarTXLookAndFeel::panel);
            g.fillRoundedRectangle(card, 5.0f);

            // Значок-педаль цвета группы
            auto swatch = card.withWidth(18.0f).reduced(0.0f, 8.0f).translated(6.0f, 0.0f);
            g.setColour(RouteCanvas::categoryColour(row.category));
            g.fillRoundedRectangle(swatch, 3.0f);
            g.setColour(juce::Colours::white.withAlpha(0.8f));
            g.fillEllipse(juce::Rectangle<float>(6.0f, 6.0f).withCentre({ swatch.getCentreX(), swatch.getBottom() - 6.0f }));

            auto text = card.withTrimmedLeft(32.0f).reduced(0.0f, 4.0f).toNearestInt();
            const auto* info = findInfo(row.typeId);

            juce::String name = row.typeId;
            for (const auto& descriptor : EffectRegistry::getAll())
                if (descriptor.typeId == row.typeId)
                    name = descriptor.displayName;

            g.setColour(GuitarTXLookAndFeel::text);
            g.setFont(juce::FontOptions(13.0f, juce::Font::bold));
            g.drawText(name, text.removeFromTop(16), juce::Justification::centredLeft, true);

            if (info != nullptr)
            {
                g.setColour(GuitarTXLookAndFeel::mutedText);
                g.setFont(juce::FontOptions(11.5f));
                g.drawFittedText(info->description, text.removeFromTop(15), juce::Justification::centredLeft, 1, 0.85f);
                g.setColour(GuitarTXLookAndFeel::accent.withAlpha(0.9f));
                g.setFont(juce::FontOptions(11.0f));
                g.drawFittedText(juce::String("Where: ") + info->placement, text, juce::Justification::centredLeft, 1, 0.85f);
            }

            y += cardHeight;
        }
    }

    void mouseMove(const juce::MouseEvent& e) override
    {
        const int row = rowAt(e.y);

        if (row != hovered)
        {
            hovered = row;
            repaint();
        }
    }

    void mouseExit(const juce::MouseEvent&) override
    {
        hovered = -1;
        repaint();
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        pressed = rowAt(e.y);
        dragging = false;
    }

    void mouseDrag(const juce::MouseEvent& e) override
    {
        if (dragging || pressed < 0 || e.getDistanceFromDragStart() < 6)
            return;

        if (auto* container = juce::DragAndDropContainer::findParentDragContainerFor(this))
        {
            dragging = true;
            const auto& row = rows[(size_t) pressed];

            juce::Image image(juce::Image::ARGB, RouteCanvas::pedalWidth, 40, true);
            {
                juce::Graphics g(image);
                g.setColour(RouteCanvas::categoryColour(row.category).withAlpha(0.9f));
                g.fillRoundedRectangle(image.getBounds().toFloat(), 6.0f);
                g.setColour(juce::Colours::white);
                g.setFont(juce::FontOptions(11.0f, juce::Font::bold));
                g.drawFittedText(row.typeId.toUpperCase(), image.getBounds().reduced(4), juce::Justification::centred, 2);
            }

            container->startDragging(juce::String(RouteCanvas::libraryDragPrefix) + row.typeId, this,
                                     juce::ScaledImage(image), true);
        }
    }

    void mouseUp(const juce::MouseEvent& e) override
    {
        if (! dragging && pressed >= 0 && pressed == rowAt(e.y) && owner.onAdd != nullptr)
            owner.onAdd(rows[(size_t) pressed].typeId);

        pressed = -1;
        dragging = false;
    }

private:
    struct Row
    {
        juce::String category, typeId;
        bool header = false;
    };

    int rowAt(int y) const
    {
        int top = 0;

        for (size_t i = 0; i < rows.size(); ++i)
        {
            const int height = rows[i].header ? headerHeight : cardHeight;

            if (y >= top && y < top + height)
                return rows[i].header ? -1 : (int) i;

            top += height;
        }

        return -1;
    }

    static constexpr int headerHeight = 24, cardHeight = 56;

    EffectLibrary& owner;
    std::vector<Row> rows;
    int hovered = -1, pressed = -1;
    bool dragging = false;
};

//==============================================================================
EffectLibrary::EffectLibrary(AudioEngine& engineToUse)
    : engine(engineToUse)
{
    titleLabel.setText("Effect library", juce::dontSendNotification);
    titleLabel.setFont(juce::FontOptions(15.0f, juce::Font::bold));
    addAndMakeVisible(titleLabel);

    closeButton.onClick = [this] { if (onClose != nullptr) onClose(); };
    addAndMakeVisible(closeButton);

    searchBox.setTextToShowWhenEmpty("Search: name, sound...", GuitarTXLookAndFeel::mutedText);
    searchBox.onTextChange = [this] { cards->setFilter(searchBox.getText().trim()); };
    addAndMakeVisible(searchBox);

    targetLabel.setFont(juce::FontOptions(12.0f));
    targetLabel.setColour(juce::Label::textColourId, GuitarTXLookAndFeel::accent);
    addAndMakeVisible(targetLabel);

    cards = std::make_unique<CardList>(*this);
    viewport.setViewedComponent(cards.get(), false);
    viewport.setScrollBarsShown(true, false);
    viewport.setScrollBarThickness(8);
    addAndMakeVisible(viewport);

    const std::array<Template, 4> templates { Template::basicRig, Template::wetDry, Template::lowHighSplit, Template::dualAmp };
    const std::array<const char*, 4> tooltips {
        "Gate - Overdrive - Distortion - Cabinet - Delay - Reverb in one chain",
        "Dry amp on path A, only delay and reverb (100% wet) on path B",
        "Crossover split at 250 Hz: clean compressed lows, distorted highs",
        "Two amps on paths A and B, panned left and right" };

    for (size_t i = 0; i < templateButtons.size(); ++i)
    {
        auto& button = templateButtons[i];
        button.setButtonText(templateName(templates[i]));
        button.setTooltip(juce::String(tooltips[i]) + ". Replaces the pedals of this preset");
        button.onClick = [this, preset = templates[i]] { if (onTemplate != nullptr) onTemplate(preset); };
        addAndMakeVisible(button);
    }

    tipsTitle.setText("TIPS FOR THIS CHAIN", juce::dontSendNotification);
    tipsTitle.setFont(juce::FontOptions(11.0f, juce::Font::bold));
    tipsTitle.setColour(juce::Label::textColourId, GuitarTXLookAndFeel::mutedText);
    addAndMakeVisible(tipsTitle);

    tipsLabel.setFont(juce::FontOptions(12.0f));
    tipsLabel.setJustificationType(juce::Justification::topLeft);
    addAndMakeVisible(tipsLabel);

    timerCallback();
    startTimerHz(2);
}

EffectLibrary::~EffectLibrary()
{
    viewport.setViewedComponent(nullptr, false);
}

void EffectLibrary::setTargetText(const juce::String& text)
{
    targetLabel.setText(text.isEmpty() ? juce::String("Click a card to add it after the selected pedal, or drag it onto a wire")
                                       : "Adding to: " + text + " - click a card",
                        juce::dontSendNotification);
}

void EffectLibrary::timerCallback()
{
    const auto tips = adviseRoute(engine);
    const auto text = tips.isEmpty() ? juce::String("No problems found. Signal order is fine.")
                                     : "- " + tips.joinIntoString("\n- ");

    if (text != lastTips)
    {
        lastTips = text;
        tipsLabel.setText(text, juce::dontSendNotification);
        tipsLabel.setColour(juce::Label::textColourId, tips.isEmpty() ? GuitarTXLookAndFeel::mutedText : GuitarTXLookAndFeel::text);
    }

    if (targetLabel.getText().isEmpty())
        setTargetText({});
}

void EffectLibrary::paint(juce::Graphics& g)
{
    g.setColour(GuitarTXLookAndFeel::card);
    g.fillRoundedRectangle(getLocalBounds().toFloat(), 8.0f);
    g.setColour(GuitarTXLookAndFeel::cardLine);
    g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(0.5f), 8.0f, 1.0f);
}

void EffectLibrary::resized()
{
    auto area = getLocalBounds().reduced(10);

    auto top = area.removeFromTop(26);
    closeButton.setBounds(top.removeFromRight(60));
    titleLabel.setBounds(top);
    area.removeFromTop(6);
    searchBox.setBounds(area.removeFromTop(26));
    area.removeFromTop(4);
    targetLabel.setBounds(area.removeFromTop(30));

    // Снизу: советы и заготовки
    tipsLabel.setBounds(area.removeFromBottom(52));
    tipsTitle.setBounds(area.removeFromBottom(18));
    area.removeFromBottom(6);

    auto templates = area.removeFromBottom(60);
    auto rowOne = templates.removeFromTop(28);
    templates.removeFromTop(4);
    const int half = rowOne.getWidth() / 2;
    templateButtons[0].setBounds(rowOne.removeFromLeft(half).reduced(2, 0));
    templateButtons[1].setBounds(rowOne.reduced(2, 0));
    templateButtons[2].setBounds(templates.removeFromLeft(half).reduced(2, 0));
    templateButtons[3].setBounds(templates.reduced(2, 0));
    area.removeFromBottom(6);

    viewport.setBounds(area);
    cards->setSize(area.getWidth() - viewport.getScrollBarThickness() - 2, cards->getHeight());
}

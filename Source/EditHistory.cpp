#include "EditHistory.h"
#include "EffectRegistry.h"

EditHistory::EditHistory(AudioEngine& engineToUse, int settlePollsToUse, int maxStepsToUse)
    : engine(engineToUse),
      settlePolls(juce::jmax(0, settlePollsToUse)),
      maxSteps((size_t) juce::jmax(1, maxStepsToUse))
{
}

//==============================================================================
bool EditHistory::State::sameAs(const State& other) const
{
    return canonical != nullptr && other.canonical != nullptr
        && canonical->isEquivalentTo(other.canonical.get(), false);
}

EditHistory::State EditHistory::capture() const
{
    State state { engine.createRackState(), engine.createRackState(true) };

    if (ignored != nullptr)
        stripIgnored(*state.canonical);

    return state;
}

// Состояние педали: <Parameters> <PARAM id=".." value=".."/> ... <SNAPSHOT id="значение" .../> </Parameters>
void EditHistory::stripIgnored(juce::XmlElement& canonical) const
{
    for (auto* effect : canonical.getChildWithTagNameIterator("Effect"))
    {
        const auto type = effect->getStringAttribute("type");
        auto* parameters = effect->getFirstChildElement();

        if (parameters == nullptr)
            continue;

        for (int i = parameters->getNumChildElements(); --i >= 0;)
        {
            auto* child = parameters->getChildElement(i);

            if (child->hasTagName("PARAM"))
            {
                if (ignored(type, child->getStringAttribute("id")))
                    parameters->removeChildElement(child, true);
            }
            else
            {
                for (int a = child->getNumAttributes(); --a >= 0;)
                    if (ignored(type, child->getAttributeName(a)))
                        child->removeAttribute(child->getAttributeName(a));
            }
        }
    }
}

void EditHistory::keepIgnoredValues(juce::XmlElement& target, const juce::XmlElement& current) const
{
    std::vector<juce::XmlElement*> targetEffects, currentEffects;

    for (auto* effect : target.getChildWithTagNameIterator("Effect"))
        targetEffects.push_back(effect);

    for (auto* effect : current.getChildWithTagNameIterator("Effect"))
        currentEffects.push_back(effect);

    for (size_t i = 0; i < juce::jmin(targetEffects.size(), currentEffects.size()); ++i)
    {
        const auto type = targetEffects[i]->getStringAttribute("type");

        if (type != currentEffects[i]->getStringAttribute("type"))
            continue;

        auto* to   = targetEffects[i]->getFirstChildElement();
        auto* from = currentEffects[i]->getFirstChildElement();

        if (to == nullptr || from == nullptr)
            continue;

        for (auto* param : to->getChildWithTagNameIterator("PARAM"))
        {
            const auto id = param->getStringAttribute("id");

            if (! ignored(type, id))
                continue;

            if (auto* live = from->getChildByAttribute("id", id))
                param->setAttribute("value", live->getStringAttribute("value"));
        }
    }
}

void EditHistory::push(std::vector<State>& stack, State state)
{
    if (! state.isValid())
        return;

    stack.push_back(std::move(state));

    if (stack.size() > maxSteps)
        stack.erase(stack.begin(), stack.begin() + (std::ptrdiff_t) (stack.size() - maxSteps));
}

void EditHistory::clearPending()
{
    pending = {};
    stablePolls = 0;
}

void EditHistory::commit(State now)
{
    push(undoStack, std::move(committed));
    redoStack.clear();
    committed = std::move(now);
    clearPending();
}

void EditHistory::leaveCompareByEdit()
{
    // Шаги: ... -> свои правки -> пресет (с него началась новая правка)
    comparing = false;
    push(undoStack, std::move(beforeCompare));
    beforeCompare = {};
    redoStack.clear();
}

//==============================================================================
void EditHistory::reset()
{
    undoStack.clear();
    redoStack.clear();
    comparing = false;
    beforeCompare = {};
    clearPending();
    committed = capture();
}

bool EditHistory::poll()
{
    if (! committed.isValid())
    {
        reset();
        return false;
    }

    auto now = capture();

    if (now.sameAs(committed))
    {
        clearPending();
        return false;
    }

    bool changed = false;

    if (comparing)
    {
        leaveCompareByEdit();
        changed = true;
    }

    if (pending.isValid() && now.sameAs(pending))
    {
        if (++stablePolls >= settlePolls)
        {
            commit(std::move(now));
            return true;
        }
    }
    else
    {
        pending = std::move(now);
        stablePolls = 0;

        if (settlePolls == 0)
        {
            commit(std::move(pending));
            return true;
        }
    }

    return changed;
}

void EditHistory::flush()
{
    if (! committed.isValid())
    {
        reset();
        return;
    }

    auto now = capture();

    if (now.sameAs(committed))
    {
        clearPending();
        return;
    }

    if (comparing)
        leaveCompareByEdit();

    commit(std::move(now));
}

//==============================================================================
EditHistory::Result EditHistory::apply(const State& target, const State& current)
{
    Result result;

    if (target.full == nullptr)
        return result;

    if (target.canonical != nullptr && current.canonical != nullptr)
        result.what = describeDifference(*current.canonical, *target.canonical);

    // Undo не переключает A/B: слушаем тот же снапшот, что и до него
    const int active = engine.getActiveSnapshot();

    if (ignored != nullptr)
    {
        juce::XmlElement adjusted(*target.full);
        keepIgnoredValues(adjusted, *engine.createRackState());
        result.apply = engine.applyRackState(adjusted);
    }
    else
    {
        result.apply = engine.applyRackState(*target.full);
    }

    if (result.done() && engine.getActiveSnapshot() != active)
        engine.selectSnapshot(active);

    return result;
}

EditHistory::Result EditHistory::undo()
{
    if (comparing)
        return stopCompare();

    flush();

    if (undoStack.empty())
        return {};

    auto target = std::move(undoStack.back());
    undoStack.pop_back();

    auto result = apply(target, committed);

    if (! result.done())
    {
        undoStack.push_back(std::move(target));
        return result;
    }

    push(redoStack, std::move(committed));
    committed = capture();
    clearPending();
    return result;
}

EditHistory::Result EditHistory::redo()
{
    if (comparing)
        return {};

    flush();

    if (redoStack.empty())
        return {};

    auto target = std::move(redoStack.back());
    redoStack.pop_back();

    auto result = apply(target, committed);

    if (! result.done())
    {
        redoStack.push_back(std::move(target));
        return result;
    }

    // push() в undoStack напрямую: commit() очистил бы оставшиеся шаги Redo
    push(undoStack, std::move(committed));
    committed = capture();
    clearPending();
    return result;
}

//==============================================================================
EditHistory::Result EditHistory::startCompare(const juce::XmlElement& savedPreset)
{
    if (comparing)
        return {};

    flush();

    State target { std::make_unique<juce::XmlElement>(savedPreset), nullptr };
    auto result = apply(target, committed);

    if (! result.done())
        return result;

    result.what = "saved preset";
    beforeCompare = std::move(committed);
    committed = capture();
    comparing = true;
    clearPending();
    return result;
}

EditHistory::Result EditHistory::stopCompare()
{
    if (! comparing)
        return {};

    auto result = apply(beforeCompare, committed);
    result.what = "your edits";

    comparing = false;
    beforeCompare = {};
    committed = capture();
    clearPending();
    return result;
}

//==============================================================================
juce::String EditHistory::describeDifference(const juce::XmlElement& before, const juce::XmlElement& after)
{
    auto children = [](const juce::XmlElement& rack)
    {
        std::vector<const juce::XmlElement*> list;

        for (auto* child : rack.getChildIterator())
            list.push_back(child);

        return list;
    };

    const auto a = children(before);
    const auto b = children(after);

    auto chainOf = [](const std::vector<const juce::XmlElement*>& list)
    {
        juce::StringArray chain;

        for (auto* child : list)
            chain.add(child->getTagName() + ":" + child->getStringAttribute("type") + ":" + child->getStringAttribute("lane"));

        return chain;
    };

    if (chainOf(a) != chainOf(b))
        return "Pedal chain";

    for (size_t i = 0; i < a.size(); ++i)
    {
        if (a[i]->isEquivalentTo(b[i], false))
            continue;

        if (a[i]->getTagName() != "Effect")
            return a[i]->getTagName();   // "Master"

        const auto typeId = a[i]->getStringAttribute("type");

        for (const auto& descriptor : EffectRegistry::getAll())
            if (descriptor.typeId == typeId)
                return descriptor.displayName.upToFirstOccurrenceOf(" (", false, false).trim();

        return typeId;
    }

    return {};
}

#include "EffectBase.h"

namespace
{
    constexpr float  tailSilenceLevel   = 1.0e-5f;   // -100 dBFS
    constexpr double tailSilenceSeconds = 0.3;        // столько тишины - и хвост закончился
}

//==============================================================================
EffectBase::EffectBase(Layout layout)
    : parameters(*this, nullptr, "PARAMS", withEnabledParameter(std::move(layout)))
{
    enabledValue = parameters.getRawParameterValue(enabledParameterId);
    jassert(enabledValue != nullptr);
}

EffectBase::EffectBase(Layout layout, const BusesProperties& buses)
    : ProcessorBase(buses),
      parameters(*this, nullptr, "PARAMS", withEnabledParameter(std::move(layout)))
{
    enabledValue = parameters.getRawParameterValue(enabledParameterId);
    jassert(enabledValue != nullptr);
}

EffectBase::Layout EffectBase::withEnabledParameter(Layout layout)
{
    layout.add(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID { enabledParameterId, 1 }, "On", true));

    return layout;
}

std::unique_ptr<juce::AudioParameterFloat> EffectBase::makeFloatParameter(
    const juce::String& id,
    const juce::String& name,
    float minValue, float maxValue, float step,
    float defaultValue,
    const juce::String& unit,
    int decimals,
    std::optional<float> skewCentre)
{
    juce::NormalisableRange<float> range(minValue, maxValue, step);

    if (skewCentre.has_value() && *skewCentre > minValue && *skewCentre < maxValue)
        range.setSkewForCentre(*skewCentre);

    auto attributes = juce::AudioParameterFloatAttributes()
                          .withLabel(unit)
                          .withStringFromValueFunction([decimals](float value, int)
                          {
                              return juce::String(value, decimals);
                          });

    return std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID { id, 1 }, name, range, defaultValue, attributes);
}

std::unique_ptr<juce::AudioParameterChoice> EffectBase::makeChoiceParameter(
    const juce::String& id,
    const juce::String& name,
    const juce::StringArray& choices,
    int defaultIndex)
{
    return std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID { id, 1 }, name, choices, defaultIndex);
}

std::atomic<float>& EffectBase::getParameterValue(const juce::String& parameterId)
{
    auto* value = parameters.getRawParameterValue(parameterId);

    // Параметр с таким id не объявлен в Layout эффекта
    jassert(value != nullptr);

    return *value;
}

//==============================================================================
namespace
{
    const juce::Identifier sceneTag    { "SCENE" };
    const juce::Identifier legacyTag   { "SNAPSHOT" };   // A/B до v0.7
    const juce::Identifier indexAttr   { "index" };
    const juce::Identifier idAttr      { "id" };
    const juce::Identifier valueAttr   { "value" };
}

juce::String EffectBase::canonicalText(const juce::String& parameterId, float normalisedValue) const
{
    for (auto* parameter : getParameters())
        if (auto* ranged = dynamic_cast<const juce::RangedAudioParameter*>(parameter))
            if (ranged->getParameterID() == parameterId)
            {
                const auto& range = ranged->getNormalisableRange();
                return juce::String(range.snapToLegalValue(range.convertFrom0to1(normalisedValue)), 3);
            }

    return juce::String(normalisedValue, 5);
}

juce::ValueTree EffectBase::saveState(StateForm form)
{
    auto state = parameters.copyState();

    if (form == StateForm::normal)
    {
        for (int scene = 0; scene < numScenes; ++scene)
        {
            if (scene == liveScene || ! scenes[(size_t) scene].has_value())
                continue;

            juce::ValueTree values(sceneTag);
            values.setProperty(indexAttr, scene, nullptr);

            for (const auto& [id, value] : *scenes[(size_t) scene])
                values.setProperty(juce::Identifier(id), (double) value, nullptr);

            state.appendChild(values, nullptr);
        }

        return state;
    }

    // Каноничная форма: основные значения - сцена 1, остальные - если отличаются.
    // Значения - текстом с привязкой к шагу: float-шум после переключений не считается правкой
    const auto first = getSceneValues(0).value_or(captureParameters());

    for (const auto& [id, value] : first)
        if (auto child = state.getChildWithProperty(idAttr, id); child.isValid())
            child.setProperty(valueAttr, canonicalText(id, value), nullptr);

    for (int scene = 1; scene < numScenes; ++scene)
    {
        const auto values = getSceneValues(scene);

        if (! values.has_value())
            continue;

        juce::ValueTree tree(sceneTag);
        tree.setProperty(indexAttr, scene, nullptr);
        bool differs = false;

        for (const auto& [id, value] : *values)
        {
            const auto text = canonicalText(id, value);
            const auto it   = first.find(id);
            differs = differs || it == first.end() || canonicalText(id, it->second) != text;
            tree.setProperty(juce::Identifier(id), text, nullptr);
        }

        if (differs)
            state.appendChild(tree, nullptr);
    }

    return state;
}

void EffectBase::loadState(const juce::ValueTree& state, int newLiveScene)
{
    if (! state.hasType(parameters.state.getType()))
        return;

    auto copy = state.createCopy();
    upgradeState(copy);
    clearScenes();
    liveScene = juce::jlimit(0, numScenes - 1, newLiveScene);

    auto readValues = [](const juce::ValueTree& tree)
    {
        ParameterValues values;

        for (int i = 0; i < tree.getNumProperties(); ++i)
        {
            const auto name = tree.getPropertyName(i);

            if (name != indexAttr)
                values[name.toString()] = juce::jlimit(0.0f, 1.0f, (float) (double) tree.getProperty(name));
        }

        return values;
    };

    for (int i = copy.getNumChildren(); --i >= 0;)
    {
        auto child = copy.getChild(i);

        if (child.hasType(sceneTag))
        {
            const int scene = (int) child.getProperty(indexAttr, -1);

            if (juce::isPositiveAndBelow(scene, numScenes) && scene != liveScene)
                scenes[(size_t) scene] = readValues(child);

            copy.removeChild(child, nullptr);
        }
        else if (child.hasType(legacyTag))
        {
            // Снапшот A/B: в файле лежит неактивный из двух
            const int scene = liveScene == 1 ? 0 : 1;
            scenes[(size_t) scene] = readValues(child);
            copy.removeChild(child, nullptr);
        }
    }

    parameters.replaceState(copy);
    stateRestored();
}

//==============================================================================
EffectBase::ParameterValues EffectBase::captureParameters() const
{
    ParameterValues values;

    for (auto* parameter : getParameters())
        if (auto* ranged = dynamic_cast<const juce::RangedAudioParameter*>(parameter))
            values[ranged->getParameterID()] = ranged->getValue();

    return values;
}

void EffectBase::applyParameters(const ParameterValues& values)
{
    for (auto* parameter : getParameters())
    {
        auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(parameter);

        if (ranged == nullptr)
            continue;

        // Параметры, которых не было при сохранении сцены (новая версия), не трогаем
        if (const auto it = values.find(ranged->getParameterID()); it != values.end())
            if (std::abs(ranged->getValue() - it->second) > 1.0e-6f)
                ranged->setValueNotifyingHost(it->second);
    }
}

void EffectBase::selectScene(int scene)
{
    scene = juce::jlimit(0, numScenes - 1, scene);

    if (scene == liveScene)
        return;

    auto live = captureParameters();

    // У сцены нет своих значений - она звучит как сцена 1 (а не как та, с которой пришли):
    // так пустые вкладки предсказуемы, и простое переключение не меняет пресет
    if (const auto& target = scenes[(size_t) scene]; target.has_value())
        applyParameters(*target);
    else if (liveScene != 0 && scenes[0].has_value())
        applyParameters(*scenes[0]);

    scenes[(size_t) liveScene] = std::move(live);
    scenes[(size_t) scene].reset();
    liveScene = scene;
}

std::optional<EffectBase::ParameterValues> EffectBase::getSceneValues(int scene) const
{
    if (! juce::isPositiveAndBelow(scene, numScenes))
        return std::nullopt;

    if (scene == liveScene)
        return captureParameters();

    return scenes[(size_t) scene];
}

void EffectBase::copyLiveToScene(int target)
{
    if (juce::isPositiveAndBelow(target, numScenes) && target != liveScene)
        scenes[(size_t) target] = captureParameters();
}

void EffectBase::clearScenes() noexcept
{
    for (auto& scene : scenes)
        scene.reset();
}

bool EffectBase::hasScenes() const noexcept
{
    for (int scene = 0; scene < numScenes; ++scene)
        if (scene != liveScene && scenes[(size_t) scene].has_value())
            return true;

    return false;
}

bool EffectBase::sceneDiffers(int scene, const juce::String& parameterId) const
{
    const auto values = getSceneValues(scene);
    const auto first  = getSceneValues(0);

    if (! values.has_value() || ! first.has_value())
        return false;

    const auto a = values->find(parameterId);
    const auto b = first->find(parameterId);

    return a != values->end() && b != first->end()
        && canonicalText(parameterId, a->second) != canonicalText(parameterId, b->second);
}

void EffectBase::getStateInformation(juce::MemoryBlock& destData)
{
    if (auto xml = saveState().createXml())
        copyXmlToBinary(*xml, destData);
}

void EffectBase::setStateInformation(const void* data, int sizeInBytes)
{
    if (auto xml = getXmlFromBinary(data, sizeInBytes))
        loadState(juce::ValueTree::fromXml(*xml), liveScene);
}

//==============================================================================
void EffectBase::prepareToPlay(double sampleRate, int maximumExpectedSamplesPerBlock)
{
    const int maxBlock = juce::jmax(1, maximumExpectedSamplesPerBlock);

    dryBuffer.setSize(2, maxBlock, false, true, false);
    feedGains.assign((size_t) maxBlock, 0.0f);

    tailActive      = false;
    silentSamples   = 0;
    tailHoldSamples = juce::roundToInt(sampleRate * tailSilenceSeconds);

    const bool enabled = isEffectEnabled();

    wetMix.reset(sampleRate, bypassFadeSeconds);
    wetMix.setCurrentAndTargetValue(enabled ? 1.0f : 0.0f);
    wasProcessing = enabled;

    prepareEffect(sampleRate, maxBlock);
}

void EffectBase::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;

    const int numSamples = buffer.getNumSamples();

    if (numSamples == 0)
        return;

    wetMix.setTargetValue(isEffectEnabled() ? 1.0f : 0.0f);

    if (hasSpillover())
    {
        processWithSpillover(buffer);
        return;
    }

    // Стабильное состояние: либо полностью включён, либо полностью в bypass
    if (! wetMix.isSmoothing())
    {
        if (wetMix.getTargetValue() < 0.5f)
        {
            wasProcessing = false;

            if (isParallelBranch())
                buffer.clear();

            return;
        }

        if (! wasProcessing)
        {
            resetEffect();
            wasProcessing = true;
        }

        processEffect(buffer);
        return;
    }

    // Переход on <-> off: смешиваем сухой и обработанный сигнал
    if (! wasProcessing)
    {
        resetEffect();
        wasProcessing = true;
    }

    const int numChannels = juce::jmin(buffer.getNumChannels(), 2);

    // Редкий случай: хост дал блок больше заявленного
    if (dryBuffer.getNumSamples() < numSamples)
        dryBuffer.setSize(2, numSamples, false, false, true);

    // В параллельной ветке "сухой" сигнал - тишина
    for (int ch = 0; ch < numChannels; ++ch)
    {
        if (isParallelBranch())
            dryBuffer.clear(ch, 0, numSamples);
        else
            dryBuffer.copyFrom(ch, 0, buffer, ch, 0, numSamples);
    }

    processEffect(buffer);

    auto* const* wet = buffer.getArrayOfWritePointers();
    auto* const* dry = dryBuffer.getArrayOfReadPointers();

    for (int i = 0; i < numSamples; ++i)
    {
        const float mix = wetMix.getNextValue();

        for (int ch = 0; ch < numChannels; ++ch)
            wet[ch][i] = dry[ch][i] + mix * (wet[ch][i] - dry[ch][i]);
    }
}

//==============================================================================
// Bypass с хвостом: на ВХОД эффекта плавно подаётся тишина, сухой сигнал идёт мимо.
//   выход = эффект(g * x) + (1 - g) * сухой,  g: 1 -> 0 при выключении
// Повторы/хвост доигрывают; когда хвост затих, обработка останавливается.
void EffectBase::processWithSpillover(juce::AudioBuffer<float>& buffer)
{
    const int numSamples  = buffer.getNumSamples();
    const int numChannels = juce::jmin(buffer.getNumChannels(), 2);

    const bool steadyOff = ! wetMix.isSmoothing() && wetMix.getTargetValue() < 0.5f;

    if (steadyOff && ! tailActive)
    {
        wasProcessing = false;

        if (isParallelBranch())
            buffer.clear();

        return;
    }

    // Свежий старт (хвоста нет) - чистое состояние; во время хвоста - продолжаем его
    if (! wasProcessing && ! tailActive)
        resetEffect();

    wasProcessing = true;

    if (! steadyOff && ! wetMix.isSmoothing())
    {
        processEffect(buffer);
        tailActive    = true;
        silentSamples = 0;
        return;
    }

    if (dryBuffer.getNumSamples() < numSamples)
        dryBuffer.setSize(2, numSamples, false, false, true);

    if ((int) feedGains.size() < numSamples)
        feedGains.resize((size_t) numSamples);

    for (int ch = 0; ch < numChannels; ++ch)
    {
        if (isParallelBranch())
            dryBuffer.clear(ch, 0, numSamples);
        else
            dryBuffer.copyFrom(ch, 0, buffer, ch, 0, numSamples);
    }

    auto* const* data = buffer.getArrayOfWritePointers();

    for (int i = 0; i < numSamples; ++i)
    {
        const float g = wetMix.getNextValue();
        feedGains[(size_t) i] = g;

        for (int ch = 0; ch < numChannels; ++ch)
            data[ch][i] *= g;
    }

    processEffect(buffer);

    // Уровень хвоста - до подмешивания сухого
    if (steadyOff)
    {
        float tailPeak = 0.0f;

        for (int ch = 0; ch < numChannels; ++ch)
            tailPeak = juce::jmax(tailPeak, buffer.getMagnitude(ch, 0, numSamples));

        silentSamples = tailPeak < tailSilenceLevel ? silentSamples + numSamples : 0;

        if (silentSamples >= tailHoldSamples)
            tailActive = false;
    }

    const auto* const* dry = dryBuffer.getArrayOfReadPointers();

    for (int i = 0; i < numSamples; ++i)
    {
        const float dryGain = 1.0f - feedGains[(size_t) i];

        for (int ch = 0; ch < numChannels; ++ch)
            data[ch][i] += dryGain * dry[ch][i];
    }
}

#include "RouteProcessors.h"

namespace
{
    constexpr double smoothingSeconds = 0.03;
}

//==============================================================================
juce::AudioProcessor::BusesProperties SplitProcessor::createBuses()
{
    return BusesProperties()
        .withInput("Input",   juce::AudioChannelSet::stereo(), true)
        .withOutput("Output", juce::AudioChannelSet::discreteChannels(4), true);
}

SplitProcessor::SplitProcessor()
    : EffectBase(createLayout(), createBuses())
{
    modeValue      = &getParameterValue("mode");
    frequencyValue = &getParameterValue("freq");
}

EffectBase::Layout SplitProcessor::createLayout()
{
    Layout layout;
    layout.add(makeChoiceParameter("mode", "Split", { "Y (both)", "Crossover" }, 0));
    layout.add(makeFloatParameter("freq", "Crossover", 60.0f, 3000.0f, 1.0f, 300.0f, "Hz", 0, 400.0f));
    return layout;
}

bool SplitProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    return layouts.getMainInputChannels() == 2 && layouts.getMainOutputChannels() == 4;
}

void SplitProcessor::prepareEffect(double sampleRate, int maxBlockSize)
{
    currentSampleRate = sampleRate;

    crossover.setType(juce::dsp::LinkwitzRileyFilterType::lowpass);
    crossover.prepare({ sampleRate, (juce::uint32) maxBlockSize, 2 });

    frequency.reset(sampleRate, smoothingSeconds);
    frequency.setCurrentAndTargetValue(getFrequency());
    crossover.setCutoffFrequency(getFrequency());

    crossoverMix.reset(sampleRate, smoothingSeconds);
    crossoverMix.setCurrentAndTargetValue(getMode() == Mode::crossover ? 1.0f : 0.0f);
}

void SplitProcessor::resetEffect()
{
    crossover.reset();
}

void SplitProcessor::processEffect(juce::AudioBuffer<float>& buffer)
{
    const int numSamples = buffer.getNumSamples();

    if (buffer.getNumChannels() < 4)
        return;

    frequency.setTargetValue(getFrequency());
    crossoverMix.setTargetValue(getMode() == Mode::crossover ? 1.0f : 0.0f);

    auto* inL = buffer.getWritePointer(0);
    auto* inR = buffer.getWritePointer(1);
    auto* bL  = buffer.getWritePointer(2);
    auto* bR  = buffer.getWritePointer(3);

    // Y без перехода - просто копия, фильтр не нужен
    if (! crossoverMix.isSmoothing() && crossoverMix.getTargetValue() < 0.5f)
    {
        juce::FloatVectorOperations::copy(bL, inL, numSamples);
        juce::FloatVectorOperations::copy(bR, inR, numSamples);
        crossover.reset();
        return;
    }

    constexpr int controlRate = 32;

    for (int i = 0; i < numSamples; ++i)
    {
        if (i % controlRate == 0 && frequency.isSmoothing())
            crossover.setCutoffFrequency(frequency.skip(juce::jmin(controlRate, numSamples - i)));

        const float mix = crossoverMix.getNextValue();

        for (int ch = 0; ch < 2; ++ch)
        {
            auto* a = ch == 0 ? inL : inR;
            auto* b = ch == 0 ? bL : bR;
            const float x = a[i];

            float low = 0.0f, high = 0.0f;
            crossover.processSample(ch, x, low, high);

            // mix: 0 - обе ветки получают x, 1 - низ в A, верх в B
            a[i] = x + mix * (low - x);
            b[i] = x + mix * (high - x);
        }
    }
}

//==============================================================================
juce::AudioProcessor::BusesProperties MergeProcessor::createBuses()
{
    return BusesProperties()
        .withInput("Input",   juce::AudioChannelSet::discreteChannels(4), true)
        .withOutput("Output", juce::AudioChannelSet::stereo(), true);
}

MergeProcessor::MergeProcessor()
    : EffectBase(createLayout(), createBuses())
{
    for (int path = 0; path < numPaths; ++path)
    {
        levelValues[(size_t) path] = &getParameterValue(parameterId("level", path));
        panValues[(size_t) path]   = &getParameterValue(parameterId("pan", path));
        onValues[(size_t) path]    = &getParameterValue(parameterId("on", path));
    }
}

EffectBase::Layout MergeProcessor::createLayout()
{
    Layout layout;

    for (int path = 0; path < numPaths; ++path)
    {
        const juce::String name = path == 0 ? "A" : "B";
        // Сначала вкл/выкл ветки, потом её уровень и панорама
        layout.add(std::make_unique<juce::AudioParameterBool>(juce::ParameterID { parameterId("on", path), 1 },
                                                              "Path " + name, true));
        layout.add(makeFloatParameter(parameterId("level", path), name + " level", -60.0f, 12.0f, 0.1f, 0.0f, "dB", 1, -6.0f));
        layout.add(makeFloatParameter(parameterId("pan", path), name + " pan", -100.0f, 100.0f, 1.0f, 0.0f, "", 0));
    }

    return layout;
}

void MergeProcessor::upgradeState(juce::ValueTree& state) const
{
    // v0.7.0: muteA / muteB -> onA / onB (обратное значение)
    for (int path = 0; path < numPaths; ++path)
    {
        const juce::Identifier oldId(parameterId("mute", path)), newId(parameterId("on", path));

        for (int i = 0; i < state.getNumChildren(); ++i)
        {
            auto child = state.getChild(i);

            if (child.getProperty("id").toString() == oldId.toString())
            {
                child.setProperty("id", newId.toString(), nullptr);
                child.setProperty("value", (double) child.getProperty("value") > 0.5 ? 0.0 : 1.0, nullptr);
            }
            else if (child.hasProperty(oldId))
            {
                child.setProperty(newId, (double) child.getProperty(oldId) > 0.5 ? 0.0 : 1.0, nullptr);
                child.removeProperty(oldId, nullptr);
            }
        }
    }
}

bool MergeProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    return layouts.getMainInputChannels() == 4 && layouts.getMainOutputChannels() == 2;
}

void MergeProcessor::prepareEffect(double sampleRate, int)
{
    for (auto& gain : gains)
        gain.reset(sampleRate, smoothingSeconds);

    for (int path = 0; path < numPaths; ++path)
    {
        const float level = isMuted(path) || getLevelDb(path) <= -59.9f ? 0.0f : juce::Decibels::decibelsToGain(getLevelDb(path));
        const float pan   = getPan(path) / 100.0f;
        gains[(size_t) path * 2].setCurrentAndTargetValue(level * juce::jmin(1.0f, 1.0f - pan));
        gains[(size_t) path * 2 + 1].setCurrentAndTargetValue(level * juce::jmin(1.0f, 1.0f + pan));
    }
}

void MergeProcessor::processEffect(juce::AudioBuffer<float>& buffer)
{
    const int numSamples = buffer.getNumSamples();

    if (buffer.getNumChannels() < 4)
        return;

    // Баланс: в центре обе стороны x1, к краю одна сторона уходит в ноль
    for (int path = 0; path < numPaths; ++path)
    {
        const float level = isMuted(path) || getLevelDb(path) <= -59.9f ? 0.0f : juce::Decibels::decibelsToGain(getLevelDb(path));
        const float pan   = getPan(path) / 100.0f;
        gains[(size_t) path * 2].setTargetValue(level * juce::jmin(1.0f, 1.0f - pan));
        gains[(size_t) path * 2 + 1].setTargetValue(level * juce::jmin(1.0f, 1.0f + pan));
    }

    auto* outL = buffer.getWritePointer(0);
    auto* outR = buffer.getWritePointer(1);
    const auto* bL = buffer.getReadPointer(2);
    const auto* bR = buffer.getReadPointer(3);

    for (int i = 0; i < numSamples; ++i)
    {
        const float aL = outL[i], aR = outR[i];

        outL[i] = aL * gains[0].getNextValue() + bL[i] * gains[2].getNextValue();
        outR[i] = aR * gains[1].getNextValue() + bR[i] * gains[3].getNextValue();
    }
}

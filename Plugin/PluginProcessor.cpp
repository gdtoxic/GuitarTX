#include "PluginProcessor.h"

namespace
{
    // Окно DAW показывает тот же MainComponent, что живёт в процессоре
    class GuitarTXEditor : public juce::AudioProcessorEditor
    {
    public:
        explicit GuitarTXEditor(GuitarTXPlugin& pluginToShow)
            : AudioProcessorEditor(pluginToShow), plugin(pluginToShow)
        {
            auto& content = plugin.getMainComponent();
            addAndMakeVisible(content);

            setResizable(false, false);
            setSize(content.getWidth(), content.getHeight());
        }

        ~GuitarTXEditor() override
        {
            // Окно закрыли - компонент остаётся у процессора (звук, MIDI, барабаны работают дальше)
            removeChildComponent(&plugin.getMainComponent());
        }

        void paint(juce::Graphics& g) override { g.fillAll(juce::Colours::black); }

        void resized() override { plugin.getMainComponent().setBounds(getLocalBounds()); }

    private:
        GuitarTXPlugin& plugin;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(GuitarTXEditor)
    };
}

//==============================================================================
GuitarTXPlugin::GuitarTXPlugin()
    : AudioProcessor(BusesProperties()
                         .withInput("Input", juce::AudioChannelSet::stereo(), true)
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true))
{
    for (int i = 0; i < numControls; ++i)
    {
        auto parameter = std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID { "control" + juce::String(i + 1), 1 },
            "Control " + juce::String(i + 1),
            juce::NormalisableRange<float>(0.0f, 1.0f), 0.0f);

        controls[(size_t) i] = parameter.get();
        addParameter(parameter.release());
    }

    lastControlValues.fill(-1);

    main = std::make_unique<MainComponent>(true);
    refreshCachedState();

    startTimer(1000);
}

GuitarTXPlugin::~GuitarTXPlugin()
{
    stopTimer();
    main = nullptr;
}

//==============================================================================
bool GuitarTXPlugin::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    const auto input  = layouts.getMainInputChannelSet();
    const auto output = layouts.getMainOutputChannelSet();

    // Гитара - моно или стерео (берётся левый канал), выход - стерео
    return output == juce::AudioChannelSet::stereo()
        && (input == juce::AudioChannelSet::mono() || input == juce::AudioChannelSet::stereo());
}

void GuitarTXPlugin::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    main->getAudioEngine().prepareForHost(sampleRate, samplesPerBlock);

    // Текущие значения Control - стартовая точка: при загрузке проекта ручки не "прыгают"
    for (int i = 0; i < numControls; ++i)
        lastControlValues[(size_t) i] = juce::roundToInt(controls[(size_t) i]->get() * 127.0f);
}

void GuitarTXPlugin::releaseResources()
{
    main->getAudioEngine().releaseForHost();
}

void GuitarTXPlugin::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    juce::ScopedNoDenormals noDenormals;

    auto& midi = main->getMidi();

    // MIDI дорожки -> MidiController (lock-free очередь, применяется в message thread)
    for (const auto metadata : midiMessages)
        midi.postMessage(metadata.getMessage());

    midiMessages.clear();

    // Автоматизация: Control N -> CC (101 + N) на канале 16, только при изменении
    for (int i = 0; i < numControls; ++i)
    {
        const int value = juce::roundToInt(controls[(size_t) i]->get() * 127.0f);

        if (value != lastControlValues[(size_t) i])
        {
            lastControlValues[(size_t) i] = value;
            midi.postMessage(juce::MidiMessage::controllerEvent(controlChannel, firstControlCc + i, value));
        }
    }

    // Лишние выходные каналы (моно-вход) - тишина до обработки
    for (int ch = getTotalNumInputChannels(); ch < getTotalNumOutputChannels(); ++ch)
        buffer.clear(ch, 0, buffer.getNumSamples());

    AudioEngine::HostTransport transport;

    if (auto* head = getPlayHead())
    {
        if (const auto position = head->getPosition())
        {
            if (const auto bpm = position->getBpm())
                transport.bpm = *bpm;

            if (const auto ppq = position->getPpqPosition())
                transport.ppqPosition = *ppq;

            transport.playing = position->getIsPlaying();

            if (const auto signature = position->getTimeSignature())
            {
                transport.beatsPerBarNumerator   = signature->numerator;
                transport.beatsPerBarDenominator = signature->denominator;
            }
        }
    }

    emptyMidi.clear();
    main->getAudioEngine().processForHost(buffer, emptyMidi, transport);
}

//==============================================================================
juce::AudioProcessorEditor* GuitarTXPlugin::createEditor()
{
    return new GuitarTXEditor(*this);
}

//==============================================================================
void GuitarTXPlugin::refreshCachedState()
{
    jassert(juce::MessageManager::getInstance()->isThisTheMessageThread());

    juce::MemoryBlock block;

    if (auto xml = main->createPluginState())
        copyXmlToBinary(*xml, block);

    const juce::ScopedLock lock(stateLock);
    cachedState = std::move(block);
}

void GuitarTXPlugin::getStateInformation(juce::MemoryBlock& destData)
{
    // Обычно вызывается из message thread - тогда состояние самое свежее
    if (juce::MessageManager::existsAndIsCurrentThread())
        refreshCachedState();

    const juce::ScopedLock lock(stateLock);

    // Новое состояние ещё не применено - отдаём его же, а не старое
    if (pendingState != nullptr)
    {
        copyXmlToBinary(*pendingState, destData);
        return;
    }

    destData = cachedState;
}

void GuitarTXPlugin::setStateInformation(const void* data, int sizeInBytes)
{
    auto xml = getXmlFromBinary(data, sizeInBytes);

    if (xml == nullptr || ! xml->hasTagName(MainComponent::pluginStateTag))
        return;

    if (juce::MessageManager::existsAndIsCurrentThread())
    {
        main->restorePluginState(*xml);
        refreshCachedState();
        return;
    }

    // Не из message thread: применит таймер
    const juce::ScopedLock lock(stateLock);
    pendingState = std::move(xml);
}

void GuitarTXPlugin::timerCallback()
{
    std::unique_ptr<juce::XmlElement> state;

    {
        const juce::ScopedLock lock(stateLock);
        state = std::move(pendingState);
    }

    if (state != nullptr)
        main->restorePluginState(*state);

    // Свежая копия на случай, если DAW спросит состояние не из message thread
    refreshCachedState();
}

//==============================================================================
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new GuitarTXPlugin();
}

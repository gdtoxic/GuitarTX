#pragma once

#include <JuceHeader.h>
#include "MainComponent.h"

// GuitarTX как VST3-плагин: та же цепочка, пресеты, барабаны и лупер внутри DAW.
//
//  - звук: вход дорожки -> граф AudioEngine (режим плагина) -> выход
//  - темп DAW задаёт общий темп (барабаны, Glitch Sync); барабаны стартуют с такта DAW
//  - MIDI дорожки идёт в MidiController (футсвитчи, педали, MIDI Learn)
//  - автоматизация: параметры Control 1-8 = CC 102-109 на канале 16 - назначаются
//    на любую ручку через MIDI Learn
//  - состояние (цепочка, пресет, барабаны, привязки MIDI) хранится в проекте DAW
//
// Окно (MainComponent) живёт столько же, сколько процессор: редактор DAW только
// показывает его, поэтому всё работает и с закрытым окном плагина.
class GuitarTXPlugin : public juce::AudioProcessor,
                       private juce::Timer
{
public:
    static constexpr int numControls   = 8;
    static constexpr int firstControlCc = 102;
    static constexpr int controlChannel = 16;

    GuitarTXPlugin();
    ~GuitarTXPlugin() override;

    MainComponent& getMainComponent() noexcept { return *main; }

    // --- AudioProcessor
    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) override;
    using AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "GuitarTX"; }
    bool acceptsMidi() const override  { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 2.0; }

    int getNumPrograms() override                               { return 1; }
    int getCurrentProgram() override                            { return 0; }
    void setCurrentProgram(int) override                        {}
    const juce::String getProgramName(int) override             { return "Default"; }
    void changeProgramName(int, const juce::String&) override   {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

private:
    void timerCallback() override;
    void refreshCachedState();

    std::unique_ptr<MainComponent> main;

    std::array<juce::AudioParameterFloat*, numControls> controls {};
    std::array<int, numControls> lastControlValues {};   // аудиопоток: последнее отправленное значение CC

    // Состояние для DAW: собирается в message thread, отдаётся из любого потока
    juce::CriticalSection stateLock;
    juce::MemoryBlock cachedState;
    std::unique_ptr<juce::XmlElement> pendingState;   // пришло не из message thread

    juce::MidiBuffer emptyMidi;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(GuitarTXPlugin)
};

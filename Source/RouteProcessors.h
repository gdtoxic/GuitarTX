#pragma once

#include "EffectBase.h"

// Узлы маршрута (v0.7): Serial -> Split -> A | B -> Merge -> Serial.
// Оба - EffectBase: параметры входят в сцены, сохраняются с пресетом, доступны MIDI Learn.
// В список педалей не попадают и в реестре эффектов не зарегистрированы.

//==============================================================================
// Split: стерео вход -> каналы 0-1 (ветка A) и 2-3 (ветка B).
//  Y         - обе ветки получают один и тот же сигнал;
//  Crossover - A получает низ, B - верх (Linkwitz-Riley 24 дБ/окт: сумма даёт исходную АЧХ)
class SplitProcessor : public EffectBase
{
public:
    static constexpr const char* typeId = "split";
    enum class Mode { y = 0, crossover = 1 };

    SplitProcessor();

    const juce::String getName() const override { return "Split"; }
    juce::String getTypeId() const override     { return typeId; }

    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;

    Mode  getMode() const noexcept      { return modeValue->load() > 0.5f ? Mode::crossover : Mode::y; }
    float getFrequency() const noexcept { return frequencyValue->load(); }

protected:
    void prepareEffect(double sampleRate, int maxBlockSize) override;
    void processEffect(juce::AudioBuffer<float>& buffer) override;
    void resetEffect() override;

private:
    static Layout createLayout();
    static BusesProperties createBuses();

    std::atomic<float>* modeValue = nullptr;
    std::atomic<float>* frequencyValue = nullptr;

    juce::dsp::LinkwitzRileyFilter<float> crossover;
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Multiplicative> frequency;
    juce::SmoothedValue<float> crossoverMix;   // 0 = Y, 1 = crossover: смена режима без щелчка
    double currentSampleRate = 48000.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SplitProcessor)
};

//==============================================================================
// Merge: каналы 0-1 (ветка A) и 2-3 (ветка B) -> стерео.
// У каждой ветки уровень, панорама (баланс: в центре без потерь) и Mute.
class MergeProcessor : public EffectBase
{
public:
    static constexpr const char* typeId = "merge";
    static constexpr int numPaths = 2;

    MergeProcessor();

    const juce::String getName() const override { return "Merge"; }
    juce::String getTypeId() const override     { return typeId; }

    void upgradeState(juce::ValueTree& state) const override;
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;

    float getLevelDb(int path) const noexcept { return levelValues[(size_t) path]->load(); }
    float getPan(int path) const noexcept     { return panValues[(size_t) path]->load(); }
    bool  isMuted(int path) const noexcept    { return onValues[(size_t) path]->load() < 0.5f; }

    // Id параметров ветки: "levelA", "panB", "onA"...
    static juce::String parameterId(const char* name, int path) { return juce::String(name) + (path == 0 ? "A" : "B"); }

protected:
    void prepareEffect(double sampleRate, int maxBlockSize) override;
    void processEffect(juce::AudioBuffer<float>& buffer) override;

private:
    static Layout createLayout();
    static BusesProperties createBuses();

    std::array<std::atomic<float>*, numPaths> levelValues {}, panValues {}, onValues {};
    std::array<juce::SmoothedValue<float>, numPaths * 2> gains;   // [путь * 2 + канал]

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MergeProcessor)
};

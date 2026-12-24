#pragma once

#include "ProcessorBase.h"

#include <array>
#include <map>
#include <optional>

// Базовый класс эффектов педалборда.
//
// Даёт каждому эффекту:
//  - параметры через AudioProcessorValueTreeState (UI строится по ним автоматически);
//  - общий параметр "enabled" с плавным (без щелчков) bypass;
//  - сохранение/загрузку состояния в ValueTree.
//
// Наследнику достаточно:
//  - передать в конструктор свой ParameterLayout;
//  - реализовать getName(), getTypeId(), prepareEffect(), processEffect().
class EffectBase : public ProcessorBase
{
public:
    using Layout = juce::AudioProcessorValueTreeState::ParameterLayout;
    using ProcessorBase::processBlock;

    static constexpr const char* enabledParameterId = "enabled";

    explicit EffectBase(Layout layout);

    // Узлы маршрута с другим числом каналов (Split, Merge)
    EffectBase(Layout layout, const BusesProperties& buses);

    // Стабильный идентификатор типа для сохранения (не менять после релиза)
    virtual juce::String getTypeId() const = 0;

    // Короткий текст состояния для плитки педали (например, OPEN/CLOSED у гейта)
    virtual juce::String getStatusText() const { return {}; }

    juce::AudioProcessorValueTreeState& getValueTreeState() noexcept { return parameters; }

    bool isEffectEnabled() const noexcept { return enabledValue->load() > 0.5f; }

    // Эффект стоит в ветке B в режиме Blend (как параллель до v0.7): у каждой педали ветки
    // свой вход от Split, выходы складываются. В bypass такой эффект молчит
    // (иначе он добавил бы к миксу копию чистой гитары).
    void setParallelBranch(bool isParallel) noexcept { parallelBranch.store(isParallel); }
    bool isParallelBranch() const noexcept           { return parallelBranch.load(); }

    // --- Сцены (вкладки пресета, message thread)
    // Живые значения параметров - активная сцена. Для остальных эффект помнит
    // нормированные значения 0..1 по id параметра. Нет значений у сцены - при переходе
    // на неё она становится копией текущей (звук не меняется)
    static constexpr int numScenes = 4;
    using ParameterValues = std::map<juce::String, float>;

    // Форма состояния:
    //  normal    - как есть (для сохранения и загрузки): живые значения + <SCENE index=..> остальных
    //  canonical - для сравнения пресетов: основные значения = сцена 1, значения округлены,
    //              остальные сцены пишутся, только если отличаются от сцены 1
    enum class StateForm { normal, canonical };

    juce::ValueTree saveState(StateForm form = StateForm::normal);

    // liveScene - какая сцена активна в загружаемом состоянии (атрибут цепочки).
    // Старый <SNAPSHOT> (A/B до v0.7) - "другой" снапшот: сцена 2 при активной 1 и наоборот
    void loadState(const juce::ValueTree& state, int liveScene = 0);

    ParameterValues captureParameters() const;
    void applyParameters(const ParameterValues& values);

    int  getLiveScene() const noexcept { return liveScene; }
    void selectScene(int scene);

    // Значения сцены: активной - живые, нет значений - nullopt
    std::optional<ParameterValues> getSceneValues(int scene) const;

    // Сцена target = копия текущих значений
    void copyLiveToScene(int target);
    void clearScenes() noexcept;
    bool hasScenes() const noexcept;           // есть значения хоть у одной неактивной сцены
    bool sceneDiffers(int scene, const juce::String& parameterId) const;   // отличается ли от сцены 1

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    void prepareToPlay(double sampleRate, int maximumExpectedSamplesPerBlock) final;
    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) final;

protected:
    virtual void prepareEffect(double sampleRate, int maxBlockSize) = 0;
    virtual void processEffect(juce::AudioBuffer<float>& buffer) = 0;

    // Сброс внутреннего состояния DSP при выходе из полного bypass
    virtual void resetEffect() {}

    // Хвост доигрывает после выключения (delay, reverb).
    // Требование к эффекту: выход = вход + "мокрая" часть (линейно по сухому сигналу)
    virtual bool hasSpillover() const { return false; }

    // Вызывается после loadState (message thread)
    virtual void stateRestored() {}

    // Перед loadState: перевести старые id параметров в новые (state - копия из файла)
    virtual void upgradeState(juce::ValueTree& /*state*/) const {}

    // Ссылка на текущее значение параметра (безопасно читать из аудиопотока)
    std::atomic<float>& getParameterValue(const juce::String& parameterId);

    static std::unique_ptr<juce::AudioParameterFloat> makeFloatParameter(
        const juce::String& id,
        const juce::String& name,
        float minValue, float maxValue, float step,
        float defaultValue,
        const juce::String& unit,
        int decimals = 1,
        std::optional<float> skewCentre = std::nullopt);   // nullopt = линейная шкала

    // Переключатель из нескольких вариантов (в UI - ручка с фиксированными позициями)
    static std::unique_ptr<juce::AudioParameterChoice> makeChoiceParameter(
        const juce::String& id,
        const juce::String& name,
        const juce::StringArray& choices,
        int defaultIndex);

private:
    static Layout withEnabledParameter(Layout layout);

    static constexpr double bypassFadeSeconds = 0.015;

    juce::AudioProcessorValueTreeState parameters;
    std::array<std::optional<ParameterValues>, numScenes> scenes;   // слот активной сцены не используется
    int liveScene = 0;

    // Значение параметра текстом в единицах, с привязкой к шагу ручки (для каноничной формы)
    juce::String canonicalText(const juce::String& parameterId, float normalisedValue) const;
    std::atomic<float>* enabledValue = nullptr;
    std::atomic<bool>   parallelBranch { false };

    void processWithSpillover(juce::AudioBuffer<float>& buffer);

    // Только аудиопоток
    juce::AudioBuffer<float> dryBuffer;
    std::vector<float>       feedGains;      // g по сэмплам для spillover
    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> wetMix;
    bool wasProcessing = false;

    // Spillover: хвост ещё звучит после выключения
    bool tailActive       = false;
    int  silentSamples    = 0;
    int  tailHoldSamples  = 0;
};

#include "PresetManager.h"
#include "CabinetProcessor.h"
#include "MasterProcessor.h"
#include "DistortionProcessor.h"
#include "NoiseGateProcessor.h"
#include "OverdriveProcessor.h"
#include "SubProcessor.h"
#include "ChaosProcessor.h"
#include "ToneMatchProcessor.h"
#include "PitchProcessor.h"
#include "DelayProcessor.h"
#include "GlitchProcessor.h"
#include "ReverbProcessor.h"
#include "EqProcessor.h"
#include "CompressorProcessor.h"
#include "ModulationProcessor.h"
#include "WahProcessor.h"
#include "HarmonizerProcessor.h"
#include "EffectRegistry.h"
#include "RouteProcessors.h"

namespace
{
    using ParameterList = std::vector<std::pair<const char*, float>>;

    struct EffectSpec
    {
        const char* typeId;
        ParameterList parameters;                  // значения в единицах параметра
        bool parallel = false;                     // параллельная ветка (до v0.7: = ветка B в Blend)
        ParameterList snapshotB {};                // отличия сцены 2 от сцены 1
        std::vector<ParameterList> moreScenes {};  // отличия сцен 3, 4 от сцены 1
        const char* lane = nullptr;                // v0.7: "a", "b", "post" (nullptr - основная цепочка)
    };

    // Маршрут пресета v0.7: Split -> A | B -> Merge
    struct RouteSpec
    {
        bool split = false;
        bool blend = false;                       // ветка B: Blend (каждая педаль от сплита) или Serial
        ParameterList splitParams {};
        ParameterList mergeParams {};
        std::vector<ParameterList> mergeScenes {};  // отличия Merge в сценах 2, 3, 4
    };

    struct FactoryPreset
    {
        const char* name;
        const char* category;      // подменю в списке пресетов
        std::vector<EffectSpec> chain;
        ParameterList master {};   // пусто = мастер по умолчанию
        ParameterList masterB {};  // отличия мастера в сцене 2 (например, Level соло)
        std::vector<ParameterList> masterScenes {};  // отличия мастера в сценах 3, 4
        RouteSpec route {};
        std::vector<const char*> sceneNames {};      // имена сцен 1..4 (пусто - без имён)
    };

    // Короткая запись педалей для пресетов v0.7: fx(тип, параметры, { сцена 2, сцена 3, сцена 4 }, дорожка)
    EffectSpec fx(const char* typeId, ParameterList parameters, std::vector<ParameterList> scenes = {}, const char* lane = nullptr)
    {
        EffectSpec spec { typeId, std::move(parameters) };
        spec.lane = lane;

        if (! scenes.empty())
        {
            spec.snapshotB = scenes.front();
            spec.moreScenes.assign(scenes.begin() + 1, scenes.end());
        }

        return spec;
    }

    EffectSpec onA(EffectSpec spec)    { spec.lane = "a";    return spec; }
    EffectSpec onB(EffectSpec spec)    { spec.lane = "b";    return spec; }
    EffectSpec onPost(EffectSpec spec) { spec.lane = "post"; return spec; }

    // Y: обе ветки получают весь сигнал; Crossover: низ -> B, верх -> A
    RouteSpec ySplit(ParameterList merge = {}, std::vector<ParameterList> mergeScenes = {}, bool blend = false)
    {
        return { true, blend, { { "mode", 0.0f } }, std::move(merge), std::move(mergeScenes) };
    }

    RouteSpec crossover(float frequency, ParameterList merge = {}, std::vector<ParameterList> mergeScenes = {})
    {
        return { true, false, { { "mode", 1.0f }, { "freq", frequency } }, std::move(merge), std::move(mergeScenes) };
    }

    const ParameterList& sceneDiff(const ParameterList& second, const std::vector<ParameterList>& more, int scene)
    {
        static const ParameterList none;

        if (scene == 1)
            return second;

        return juce::isPositiveAndBelow(scene - 2, (int) more.size()) ? more[(size_t) scene - 2] : none;
    }

    // Сколько сцен использует пресет (1 - без сцен)
    int factorySceneCount(const FactoryPreset& preset)
    {
        int count = juce::jmax(1, (int) preset.sceneNames.size());

        auto use = [&count](const ParameterList& second, const std::vector<ParameterList>& more)
        {
            if (! second.empty())
                count = juce::jmax(count, 2);

            for (size_t i = 0; i < more.size(); ++i)
                if (! more[i].empty())
                    count = juce::jmax(count, (int) i + 3);
        };

        for (const auto& spec : preset.chain)
            use(spec.snapshotB, spec.moreScenes);

        use(preset.masterB, preset.masterScenes);

        for (size_t i = 0; i < preset.route.mergeScenes.size(); ++i)
            if (! preset.route.mergeScenes[i].empty())
                count = juce::jmax(count, (int) i + 2);

        return juce::jmin(count, EffectBase::numScenes);
    }

    // Пресет в формате v0.7 (дорожки A / B / post, маршрут, сцены 3-4, имена)
    bool isRouteFactory(const FactoryPreset& preset)
    {
        if (preset.route.split || ! preset.sceneNames.empty() || ! preset.masterScenes.empty())
            return true;

        for (const auto& spec : preset.chain)
            if (spec.lane != nullptr || ! spec.moreScenes.empty())
                return true;

        return false;
    }

    // Встроенные пресеты под Doom / modern metal.
    // Не указанные параметры остаются по умолчанию.
    const std::vector<FactoryPreset>& getFactoryPresets()
    {
        // Короткие имена педалей для пресетов v0.7
        constexpr const char* GATE   = NoiseGateProcessor::typeId;
        constexpr const char* COMP   = CompressorProcessor::typeId;
        constexpr const char* WAH    = WahProcessor::typeId;
        constexpr const char* OD     = OverdriveProcessor::typeId;
        constexpr const char* DIST   = DistortionProcessor::typeId;
        constexpr const char* CAB    = CabinetProcessor::typeId;
        constexpr const char* EQ     = EqProcessor::typeId;
        constexpr const char* PITCH  = PitchProcessor::typeId;
        constexpr const char* HARM   = HarmonizerProcessor::typeId;
        constexpr const char* MOD    = ModulationProcessor::typeId;
        constexpr const char* DLY    = DelayProcessor::typeId;
        constexpr const char* REV    = ReverbProcessor::typeId;
        constexpr const char* GLITCH = GlitchProcessor::typeId;
        constexpr const char* CHAOS  = ChaosProcessor::typeId;
        constexpr const char* SUB    = SubProcessor::typeId;
        constexpr const char* ON     = EffectBase::enabledParameterId;

        static const std::vector<FactoryPreset> presets
        {
            // ===== Doom ========================================================
            // Ритм Doom; B: лид - больше середины, лента + зал
            { "Doom Rhythm", "Doom",
              { { NoiseGateProcessor::typeId,  { { "threshold", -55.0f }, { "hold", 40.0f }, { "release", 60.0f } },
                  false, { { "threshold", -62.0f }, { "release", 150.0f } } },
                { OverdriveProcessor::typeId,  { { "drive", 3.0f }, { "tone", 70.0f }, { "level", 0.0f } } },
                { DistortionProcessor::typeId, { { "gain", 40.0f }, { "tight", 140.0f }, { "bass", 4.0f },
                                                 { "mid", -5.0f }, { "treble", 2.0f }, { "presence", 3.0f },
                                                 { "level", -14.0f }, { "power", 25.0f }, { "sag", 15.0f }, { "resonance", 3.0f } },
                  false, { { "gain", 46.0f }, { "tight", 110.0f }, { "mid", 2.0f }, { "level", -15.5f } } },
                { CabinetProcessor::typeId,    {} },
                { EqProcessor::typeId,         { { "lowcut", 35.0f }, { "lowFreq", 90.0f }, { "lowGain", 4.0f },
                                                 { "mid1Freq", 300.0f }, { "mid1Gain", -3.0f },
                                                 { "mid2Freq", 1800.0f }, { "mid2Gain", 2.0f }, { "highcut", 8500.0f }, { "level", 1.0f } },
                  false, { { "lowGain", 1.0f }, { "mid1Freq", 800.0f }, { "mid1Gain", 2.5f }, { "mid1Q", 0.8f } } },
                { DelayProcessor::typeId,      { { EffectBase::enabledParameterId, 0.0f }, { "mode", 1.0f }, { "time", 420.0f },
                                                 { "feedback", 32.0f }, { "mix", 18.0f }, { "duck", 10.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { ReverbProcessor::typeId,     { { EffectBase::enabledParameterId, 0.0f }, { "mode", 2.0f }, { "decay", 3.0f },
                                                 { "predelay", 40.0f }, { "mix", 16.0f }, { "duck", 6.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } } },
              { { "level", -3.5f } },
              { { "level", -2.5f } } },

            { "Doom 808", "Doom",
              { { NoiseGateProcessor::typeId,  { { "threshold", -55.0f }, { "hold", 40.0f }, { "release", 60.0f } } },
                { OverdriveProcessor::typeId,  { { "drive", 3.0f }, { "tone", 70.0f }, { "level", 0.0f } } },
                { DistortionProcessor::typeId, { { "gain", 42.0f }, { "tight", 160.0f }, { "bass", 2.0f },
                                                 { "mid", -5.0f }, { "treble", 2.0f }, { "presence", 3.0f },
                                                 { "level", -14.0f } } },
                { CabinetProcessor::typeId,    {} },
                // Низ отдан 808: гитаре - срез гула и укус
                { EqProcessor::typeId,         { { "lowcut", 60.0f }, { "lowFreq", 110.0f }, { "lowGain", 1.0f },
                                                 { "mid1Freq", 300.0f }, { "mid1Gain", -3.0f },
                                                 { "mid2Freq", 1800.0f }, { "mid2Gain", 2.5f }, { "highcut", 8500.0f } } },
                { SubProcessor::typeId,        { { "mode", 0.0f }, { "octave", -1.0f }, { "level", -8.0f },
                                                 { "drive", 40.0f }, { "tone", 110.0f }, { "punch", 4.0f },
                                                 { "decay", 450.0f }, { "threshold", -52.0f } }, true } },
              { { "level", -2.0f } } },

            { "Doom Chaos", "Doom",
              { { NoiseGateProcessor::typeId,  { { "threshold", -52.0f }, { "hold", 30.0f }, { "release", 50.0f } } },
                { OverdriveProcessor::typeId,  { { "drive", 3.0f }, { "tone", 70.0f }, { "level", 0.0f } } },
                { DistortionProcessor::typeId, { { "gain", 44.0f }, { "tight", 170.0f }, { "bass", 2.0f },
                                                 { "mid", -6.0f }, { "treble", 3.0f }, { "presence", 3.0f },
                                                 { "level", -15.0f } } },
                { CabinetProcessor::typeId,    {} },
                { EqProcessor::typeId,         { { "lowcut", 40.0f }, { "lowFreq", 90.0f }, { "lowGain", 2.0f },
                                                 { "mid1Freq", 300.0f }, { "mid1Gain", -3.0f },
                                                 { "mid2Freq", 1800.0f }, { "mid2Gain", 2.0f }, { "highcut", 8500.0f } } },
                { SubProcessor::typeId,        { { "mode", 1.0f }, { "octave", -1.0f }, { "level", -12.0f },
                                                 { "drive", 60.0f }, { "tone", 90.0f }, { "punch", 2.0f },
                                                 { "decay", 250.0f }, { "threshold", -50.0f } }, true },
                { ChaosProcessor::typeId,      { { "fuzz", 40.0f }, { "bits", 6.0f }, { "rate", 6.0f },
                                                 { "ring", 180.0f }, { "ringMix", 40.0f }, { "gate", -38.0f },
                                                 { "level", -22.0f } }, true } },
              { { "level", -2.5f } } },

            // Сухой лид с короткой пластиной; B: + дилей
            { "Doom Lead", "Doom",
              { { NoiseGateProcessor::typeId,  { { "threshold", -62.0f }, { "release", 150.0f } } },
                { CompressorProcessor::typeId, { { "threshold", -28.0f }, { "ratio", 3.0f }, { "attack", 15.0f }, { "release", 160.0f }, { "makeup", 4.0f } } },
                { OverdriveProcessor::typeId,  { { "drive", 5.0f }, { "tone", 65.0f }, { "level", 0.0f } } },
                { DistortionProcessor::typeId, { { "gain", 46.0f }, { "tight", 100.0f }, { "bass", 1.0f },
                                                 { "mid", 2.0f }, { "treble", 3.0f }, { "presence", 2.0f },
                                                 { "level", -14.0f }, { "power", 25.0f }, { "sag", 20.0f } } },
                { CabinetProcessor::typeId,    {} },
                { EqProcessor::typeId,         { { "lowcut", 90.0f }, { "mid1Freq", 800.0f }, { "mid1Gain", 3.0f },
                                                 { "mid1Q", 0.8f }, { "mid2Freq", 2500.0f }, { "mid2Gain", 1.5f },
                                                 { "highcut", 8000.0f } } },
                { DelayProcessor::typeId,      { { EffectBase::enabledParameterId, 0.0f }, { "time", 400.0f },
                                                 { "feedback", 30.0f }, { "mix", 20.0f }, { "duck", 12.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 1.0f }, { "decay", 1.6f }, { "mix", 12.0f }, { "duck", 4.0f } } } },
              { { "level", -4.5f } } },

            // Октавный делитель под гитарой: вес "BFG"-риффов; B: каждый удар ныряет на октаву
            { "Doom Divider", "Doom",
              { { NoiseGateProcessor::typeId,  { { "threshold", -54.0f }, { "hold", 35.0f }, { "release", 55.0f } } },
                { OverdriveProcessor::typeId,  { { "drive", 2.0f }, { "tone", 75.0f }, { "level", 1.0f } } },
                { DistortionProcessor::typeId, { { "gain", 46.0f }, { "tight", 180.0f }, { "bass", 3.0f },
                                                 { "mid", -7.0f }, { "treble", 3.0f }, { "presence", 4.0f },
                                                 { "level", -16.0f } } },
                { PitchProcessor::typeId,      { { EffectBase::enabledParameterId, 0.0f }, { "shift", -12.0f }, { "mode", 1.0f },
                                                 { "time", 350.0f }, { "sens", -40.0f }, { "mix", 100.0f }, { "tone", 9000.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { CabinetProcessor::typeId,    {} },
                { EqProcessor::typeId,         { { "lowcut", 40.0f }, { "lowFreq", 90.0f }, { "lowGain", 2.0f },
                                                 { "mid1Freq", 300.0f }, { "mid1Gain", -3.0f },
                                                 { "mid2Freq", 1800.0f }, { "mid2Gain", 2.0f }, { "highcut", 8500.0f } } },
                { SubProcessor::typeId,        { { "mode", 2.0f }, { "octave", -1.0f }, { "level", -13.0f },
                                                 { "drive", 70.0f }, { "tone", 140.0f }, { "punch", 0.0f },
                                                 { "decay", 200.0f }, { "threshold", -50.0f }, { "glide", 0.0f } }, true } },
              { { "level", -3.0f }, { "threshold", -16.0f }, { "ratio", 3.0f }, { "attack", 15.0f }, { "release", 120.0f },
                { "makeup", 3.0f } } },

            // Лид + металлический ring-скрим поверх, ping-pong и зал
            { "Doom Lead Scream", "Doom",
              { { NoiseGateProcessor::typeId,  { { "threshold", -62.0f }, { "hold", 60.0f }, { "release", 180.0f } } },
                { OverdriveProcessor::typeId,  { { "drive", 6.0f }, { "tone", 65.0f }, { "level", 0.0f } } },
                { DistortionProcessor::typeId, { { "gain", 48.0f }, { "tight", 110.0f }, { "bass", 0.0f },
                                                 { "mid", 3.0f }, { "treble", 3.0f }, { "presence", 2.0f },
                                                 { "level", -14.5f } } },
                { CabinetProcessor::typeId,    {} },
                { EqProcessor::typeId,         { { "lowcut", 100.0f }, { "mid1Freq", 800.0f }, { "mid1Gain", 3.0f },
                                                 { "mid1Q", 0.8f }, { "highcut", 8000.0f } } },
                { DelayProcessor::typeId,      { { "mode", 2.0f }, { "time", 400.0f }, { "feedback", 32.0f },
                                                 { "mix", 18.0f }, { "duck", 10.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 2.0f }, { "decay", 2.5f }, { "mix", 15.0f }, { "duck", 4.0f } } },
                { ChaosProcessor::typeId,      { { "fuzz", 30.0f }, { "bits", 10.0f }, { "rate", 2.0f },
                                                 { "ring", 880.0f }, { "ringMix", 60.0f }, { "gate", -46.0f },
                                                 { "level", -26.0f } }, true } },
              { { "level", -4.5f } } },

            // Рыхлый, жирный фузз-слидж; B: октава вниз в смеси - ещё тяжелее
            { "Sludge Fuzz", "Doom",
              { { NoiseGateProcessor::typeId,  { { "threshold", -66.0f }, { "hold", 80.0f }, { "release", 250.0f } } },
                { PitchProcessor::typeId,      { { EffectBase::enabledParameterId, 0.0f }, { "shift", -12.0f }, { "mode", 0.0f },
                                                 { "mix", 40.0f }, { "tone", 3000.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { OverdriveProcessor::typeId,  { { "drive", 28.0f }, { "tone", 35.0f }, { "level", -10.0f } } },
                { DistortionProcessor::typeId, { { "model", 3.0f }, { "gain", 32.0f }, { "tight", 60.0f }, { "bass", 6.0f },
                                                 { "mid", 3.0f }, { "treble", -3.0f }, { "presence", -2.0f },
                                                 { "level", -9.5f } } },
                { CabinetProcessor::typeId,    {} },
                { EqProcessor::typeId,         { { "lowcut", 30.0f }, { "lowFreq", 70.0f }, { "lowGain", 4.0f },
                                                 { "mid1Freq", 250.0f }, { "mid1Gain", -3.0f },
                                                 { "highFreq", 4000.0f }, { "highGain", -2.0f }, { "highcut", 7500.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 0.0f }, { "decay", 1.0f }, { "mix", 10.0f } } } },
              { { "level", -2.5f } },
              { { "level", -2.0f } } },

            // Стена дрона: без гейта, длинный саб на 2 октавы ниже, тёмный зал; B: Freeze держит аккорд
            { "Drone Wall", "Doom",
              { { DistortionProcessor::typeId, { { "model", 3.0f }, { "gain", 52.0f }, { "tight", 50.0f }, { "bass", 6.0f },
                                                 { "mid", 0.0f }, { "treble", -4.0f }, { "presence", -4.0f },
                                                 { "level", -10.0f } } },
                { CabinetProcessor::typeId,    {} },
                { EqProcessor::typeId,         { { "lowcut", 30.0f }, { "lowFreq", 70.0f }, { "lowGain", 3.0f },
                                                 { "mid1Freq", 400.0f }, { "mid1Gain", -2.0f }, { "highcut", 7000.0f } } },
                { GlitchProcessor::typeId, { { EffectBase::enabledParameterId, 0.0f }, { "mode", 2.0f }, { "mix", 70.0f }, { "fade", 1200.0f }, { "tone", 5000.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 2.0f }, { "decay", 6.0f }, { "size", 80.0f },
                                                 { "damping", 4000.0f }, { "mix", 25.0f } } },
                { SubProcessor::typeId,        { { "mode", 0.0f }, { "octave", -2.0f }, { "level", -14.0f },
                                                 { "drive", 20.0f }, { "tone", 80.0f }, { "punch", 0.0f },
                                                 { "decay", 1500.0f }, { "threshold", -60.0f }, { "glide", 120.0f } }, true } },
              { { "level", 1.0f }, { "threshold", -24.0f }, { "ratio", 2.5f }, { "attack", 30.0f }, { "release", 400.0f },
                { "makeup", 4.0f } },
              { { "level", 0.5f } } },

            // Октава вниз в смеси ДО дисторшна: одна гитара звучит как гитара + бас
            { "Octave Down Doom", "Doom",
              { { NoiseGateProcessor::typeId,  { { "threshold", -55.0f }, { "hold", 40.0f }, { "release", 60.0f } } },
                { PitchProcessor::typeId,      { { "shift", -12.0f }, { "mode", 0.0f }, { "mix", 45.0f },
                                                 { "tone", 3500.0f }, { "level", 0.0f } } },
                { DistortionProcessor::typeId, { { "gain", 40.0f }, { "tight", 90.0f }, { "bass", 3.0f },
                                                 { "mid", -5.0f }, { "treble", 2.0f }, { "presence", 3.0f },
                                                 { "level", -14.0f } } },
                { CabinetProcessor::typeId,    {} },
                { EqProcessor::typeId,         { { "lowcut", 35.0f }, { "lowFreq", 90.0f }, { "lowGain", 2.0f },
                                                 { "mid1Freq", 300.0f }, { "mid1Gain", -3.0f },
                                                 { "mid2Freq", 1800.0f }, { "mid2Gain", 2.0f }, { "highcut", 8500.0f } } } },
              { { "level", -3.0f } } },

            // Каждый удар "ныряет" на октаву вниз - фирменный pitch-drop; B: наоборот, подъём к ноте
            { "Pitch Drop Hits", "Doom",
              { { NoiseGateProcessor::typeId,  { { "threshold", -52.0f }, { "hold", 30.0f }, { "release", 50.0f } } },
                { DistortionProcessor::typeId, { { "gain", 44.0f }, { "tight", 160.0f }, { "bass", 2.0f },
                                                 { "mid", -6.0f }, { "treble", 3.0f }, { "presence", 3.0f },
                                                 { "level", -13.5f } } },
                { PitchProcessor::typeId,      { { "shift", -12.0f }, { "mode", 1.0f }, { "time", 350.0f },
                                                 { "sens", -40.0f }, { "mix", 100.0f }, { "tone", 9000.0f } },
                  false, { { "mode", 2.0f }, { "time", 250.0f } } },
                { CabinetProcessor::typeId,    {} },
                { EqProcessor::typeId,         { { "lowcut", 35.0f }, { "lowFreq", 90.0f }, { "lowGain", 3.0f },
                                                 { "mid1Freq", 300.0f }, { "mid1Gain", -3.0f },
                                                 { "mid2Freq", 1800.0f }, { "mid2Gain", 2.0f }, { "highcut", 8500.0f } } } },
              { { "level", -3.5f } },
              { { "level", -4.0f } } },

            // Лид Doom с длинным залом и повторами, которые не мешают нотам
            // Дум-рифф; B: Freeze держит последний аккорд дроном под риффом
            { "Doom Freeze", "Doom",
              { { NoiseGateProcessor::typeId,  { { "threshold", -50.0f }, { "hold", 15.0f }, { "release", 30.0f } } },
                { OverdriveProcessor::typeId,  { { "drive", 3.0f }, { "tone", 70.0f }, { "level", 0.0f } } },
                { DistortionProcessor::typeId, { { "gain", 44.0f }, { "tight", 180.0f }, { "bass", 3.0f },
                                                 { "mid", -5.0f }, { "treble", 3.0f }, { "presence", 4.0f },
                                                 { "level", -15.0f } } },
                { CabinetProcessor::typeId,    {} },
                { EqProcessor::typeId,         { { "lowcut", 60.0f }, { "lowFreq", 110.0f }, { "lowGain", 1.0f },
                                                 { "mid1Freq", 350.0f }, { "mid1Gain", -3.0f },
                                                 { "mid2Freq", 2200.0f }, { "mid2Gain", 2.0f }, { "highcut", 9000.0f } } },
                { GlitchProcessor::typeId, { { EffectBase::enabledParameterId, 0.0f }, { "mode", 2.0f }, { "mix", 65.0f }, { "fade", 600.0f }, { "tone", 4500.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { ReverbProcessor::typeId, { { "mode", 2.0f }, { "decay", 3.5f }, { "predelay", 30.0f }, { "mix", 14.0f }, { "duck", 6.0f } } } },
              { { "level", -3.5f } },
              { { "level", -4.5f } } },
            { "Doom Hall Lead", "Doom",
              { { NoiseGateProcessor::typeId, { { "threshold", -62.0f }, { "release", 150.0f } } },
                { CompressorProcessor::typeId, { { "threshold", -28.0f }, { "ratio", 3.0f }, { "attack", 15.0f }, { "release", 160.0f }, { "makeup", 4.0f } } },
                { OverdriveProcessor::typeId, { { "drive", 6.0f }, { "tone", 65.0f }, { "level", 0.0f } } },
                { DistortionProcessor::typeId, { { "gain", 46.0f }, { "tight", 110.0f }, { "bass", 1.0f }, { "mid", 3.0f }, { "treble", 3.0f }, { "presence", 2.0f }, { "level", -14.5f }, { "power", 25.0f }, { "sag", 20.0f } } },
                { CabinetProcessor::typeId, {  } },
                { EqProcessor::typeId, { { "lowcut", 100.0f }, { "mid1Freq", 800.0f }, { "mid1Gain", 3.0f }, { "mid1Q", 0.8f }, { "mid2Freq", 2500.0f }, { "mid2Gain", 1.5f }, { "highcut", 8000.0f } } },
                { DelayProcessor::typeId, { { "mode", 0.0f }, { "time", 420.0f }, { "feedback", 30.0f }, { "mix", 22.0f }, { "tone", 5000.0f }, { "lowcut", 250.0f }, { "mod", 10.0f }, { "duck", 12.0f } } },
                { ReverbProcessor::typeId, { { "mode", 2.0f }, { "decay", 3.5f }, { "predelay", 40.0f }, { "size", 60.0f }, { "damping", 6000.0f }, { "lowcut", 200.0f }, { "mod", 40.0f }, { "mix", 20.0f }, { "duck", 6.0f } } } },
              { { "level", -4.5f } } },

            // ===== Metal =======================================================
            // Тугой чаг; B: соло - delay + пластина
            { "Tight Chug", "Metal",
              { { NoiseGateProcessor::typeId,  { { "threshold", -45.0f }, { "hold", 15.0f }, { "release", 30.0f } },
                  false, { { "threshold", -60.0f }, { "hold", 40.0f }, { "release", 140.0f } } },
                { OverdriveProcessor::typeId,  { { "drive", 0.0f }, { "tone", 85.0f }, { "level", 3.0f } } },
                { DistortionProcessor::typeId, { { "model", 4.0f }, { "gain", 36.0f }, { "tight", 220.0f }, { "bass", 2.0f },
                                                 { "mid", -2.0f }, { "treble", 4.0f }, { "presence", 4.0f },
                                                 { "level", -12.0f }, { "power", 25.0f }, { "sag", 15.0f }, { "resonance", 3.0f } },
                  false, { { "gain", 44.0f }, { "tight", 130.0f }, { "mid", 2.0f }, { "level", -13.0f } } },
                { CabinetProcessor::typeId,    {} },
                { EqProcessor::typeId,         { { "lowcut", 90.0f }, { "lowFreq", 120.0f }, { "lowGain", -2.0f },
                                                 { "mid1Freq", 400.0f }, { "mid1Gain", -3.0f }, { "mid1Q", 1.2f },
                                                 { "mid2Freq", 2500.0f }, { "mid2Gain", 1.5f }, { "highcut", 9000.0f } },
                  false, { { "mid1Freq", 800.0f }, { "mid1Gain", 2.5f }, { "mid1Q", 0.8f } } },
                { DelayProcessor::typeId,      { { EffectBase::enabledParameterId, 0.0f }, { "time", 380.0f },
                                                 { "feedback", 30.0f }, { "mix", 18.0f }, { "duck", 10.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { ReverbProcessor::typeId,     { { EffectBase::enabledParameterId, 0.0f }, { "mode", 1.0f }, { "decay", 2.0f },
                                                 { "mix", 15.0f }, { "duck", 6.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } } },
              { { "level", -5.0f } },
              { { "level", -4.0f } } },

            // Современный djent: очень тугой низ, буст, плотная компрессия; B: + октава вниз ("thall")
            { "Djent Tight", "Metal",
              { { NoiseGateProcessor::typeId,  { { "threshold", -42.0f }, { "attack", 0.5f }, { "hold", 10.0f },
                                                 { "release", 20.0f } } },
                { OverdriveProcessor::typeId,  { { "drive", 0.0f }, { "tone", 90.0f }, { "level", 6.0f } } },
                { DistortionProcessor::typeId, { { "model", 4.0f }, { "gain", 34.0f }, { "tight", 260.0f }, { "bass", 1.0f },
                                                 { "mid", 2.0f }, { "treble", 4.0f }, { "presence", 5.0f },
                                                 { "level", -12.0f } } },
                { PitchProcessor::typeId,      { { EffectBase::enabledParameterId, 0.0f }, { "shift", -12.0f }, { "mode", 0.0f },
                                                 { "mix", 40.0f }, { "tone", 2500.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { CabinetProcessor::typeId,    {} },
                { EqProcessor::typeId,         { { "lowcut", 100.0f }, { "lowFreq", 150.0f }, { "lowGain", -2.0f },
                                                 { "mid1Freq", 500.0f }, { "mid1Gain", -4.0f }, { "mid1Q", 1.5f },
                                                 { "mid2Freq", 1600.0f }, { "mid2Gain", 3.0f }, { "mid2Q", 1.2f },
                                                 { "highFreq", 4500.0f }, { "highGain", 2.0f }, { "highcut", 12000.0f } },
                  false, { { "lowcut", 60.0f }, { "lowGain", 0.0f }, { "level", 1.0f } } } },
              { { "level", -4.0f }, { "threshold", -20.0f }, { "ratio", 5.0f }, { "attack", 3.0f }, { "release", 60.0f },
                { "makeup", 5.0f } },
              { { "level", -3.5f } } },

            // Лид с октавой вверх: "визг" поверх ноты; B: две октавы
            { "Whammy Octave Lead", "Metal",
              { { NoiseGateProcessor::typeId,  { { "threshold", -62.0f }, { "release", 150.0f } } },
                { CompressorProcessor::typeId, { { "threshold", -28.0f }, { "ratio", 3.0f }, { "attack", 15.0f }, { "release", 160.0f }, { "makeup", 4.0f } } },
                { DistortionProcessor::typeId, { { "gain", 46.0f }, { "tight", 110.0f }, { "bass", 0.0f },
                                                 { "mid", 3.0f }, { "treble", 2.0f }, { "presence", 2.0f },
                                                 { "level", -14.0f }, { "power", 25.0f }, { "sag", 20.0f } } },
                { PitchProcessor::typeId,      { { "shift", 12.0f }, { "mode", 0.0f }, { "mix", 40.0f },
                                                 { "tone", 7000.0f }, { "level", 0.0f } },
                  false, { { "shift", 24.0f }, { "mix", 35.0f } } },
                { CabinetProcessor::typeId,    {} },
                { EqProcessor::typeId,         { { "lowcut", 100.0f }, { "mid1Freq", 800.0f }, { "mid1Gain", 3.0f },
                                                 { "mid1Q", 0.8f }, { "highcut", 8000.0f } } },
                { DelayProcessor::typeId,      { { "time", 400.0f }, { "feedback", 30.0f }, { "mix", 18.0f }, { "duck", 10.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 1.0f }, { "decay", 2.0f }, { "mix", 14.0f }, { "duck", 4.0f } } } },
              { { "level", -3.5f } },
              { { "level", -4.0f } } },

            // Трэш 80-х/90-х: буст + скупые средние, очень тугой низ; B: соло
            { "Thrash Rhythm", "Metal",
              { { NoiseGateProcessor::typeId, { { "threshold", -50.0f }, { "hold", 12.0f }, { "release", 20.0f } },
                  false, { { "threshold", -60.0f }, { "hold", 40.0f }, { "release", 140.0f } } },
                { OverdriveProcessor::typeId, { { "drive", 0.0f }, { "tone", 85.0f }, { "level", 6.0f } } },
                { DistortionProcessor::typeId, { { "model", 1.0f }, { "gain", 40.0f }, { "tight", 180.0f }, { "bass", 3.0f }, { "mid", -6.0f }, { "treble", 4.0f }, { "presence", 5.0f }, { "level", -14.0f }, { "power", 25.0f }, { "sag", 15.0f }, { "resonance", 3.0f } },
                  false, { { "gain", 45.0f }, { "mid", 0.0f }, { "level", -15.5f } } },
                { CabinetProcessor::typeId, {  } },
                { EqProcessor::typeId, { { "lowcut", 70.0f }, { "lowFreq", 100.0f }, { "lowGain", 3.0f }, { "mid1Freq", 650.0f }, { "mid1Gain", -4.0f }, { "mid1Q", 0.8f }, { "highFreq", 5000.0f }, { "highGain", 2.0f }, { "highcut", 11000.0f }, { "level", 1.0f } },
                  false, { { "mid1Gain", 1.0f } } },
                { DelayProcessor::typeId, { { EffectBase::enabledParameterId, 0.0f }, { "time", 380.0f }, { "feedback", 28.0f }, { "mix", 16.0f }, { "duck", 10.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { ReverbProcessor::typeId, { { EffectBase::enabledParameterId, 0.0f }, { "mode", 1.0f }, { "decay", 1.8f }, { "mix", 14.0f }, { "duck", 6.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } } },
              { { "level", -3.5f } },
              { { "level", -2.0f } } },

            // Классический хэви: меньше гейна, больше средних, комната; B: соло с лентой
            { "Classic Heavy", "Metal",
              { { NoiseGateProcessor::typeId, { { "threshold", -60.0f } } },
                { OverdriveProcessor::typeId, { { "drive", 10.0f }, { "tone", 60.0f }, { "level", -2.0f } } },
                { DistortionProcessor::typeId, { { "model", 2.0f }, { "gain", 30.0f }, { "tight", 100.0f }, { "bass", 2.0f }, { "mid", 3.0f }, { "treble", 3.0f }, { "presence", 2.0f }, { "level", -12.0f }, { "power", 25.0f }, { "sag", 15.0f }, { "resonance", 3.0f } },
                  false, { { "gain", 38.0f }, { "mid", 4.0f }, { "level", -13.0f } } },
                { CabinetProcessor::typeId, {  } },
                { EqProcessor::typeId, { { "lowcut", 80.0f }, { "mid1Freq", 700.0f }, { "mid1Gain", 2.0f }, { "mid1Q", 0.8f }, { "highcut", 9000.0f } } },
                { DelayProcessor::typeId, { { EffectBase::enabledParameterId, 0.0f }, { "mode", 1.0f }, { "time", 400.0f }, { "feedback", 30.0f }, { "mix", 18.0f }, { "duck", 8.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { ReverbProcessor::typeId, { { "mode", 0.0f }, { "decay", 1.0f }, { "predelay", 20.0f }, { "size", 50.0f }, { "damping", 6000.0f }, { "lowcut", 150.0f }, { "mod", 30.0f }, { "mix", 12.0f }, { "duck", 0.0f } } } },
              { { "level", -5.0f } },
              { { "level", -3.5f } } },

            // Брейкдаун: тугой чаг + саб под каждый удар; B: каждый удар ещё и ныряет на октаву
            { "Metalcore Breakdown", "Metal",
              { { NoiseGateProcessor::typeId, { { "threshold", -44.0f }, { "hold", 10.0f }, { "release", 15.0f } } },
                { OverdriveProcessor::typeId, { { "drive", 0.0f }, { "tone", 90.0f }, { "level", 6.0f } } },
                { DistortionProcessor::typeId, { { "gain", 44.0f }, { "tight", 240.0f }, { "bass", 5.0f }, { "mid", -5.0f }, { "treble", 4.0f }, { "presence", 5.0f }, { "level", -14.0f } } },
                { PitchProcessor::typeId, { { EffectBase::enabledParameterId, 0.0f }, { "shift", -12.0f }, { "mode", 1.0f }, { "time", 500.0f }, { "sens", -40.0f }, { "mix", 100.0f }, { "tone", 9000.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { CabinetProcessor::typeId, {  } },
                { EqProcessor::typeId, { { "lowcut", 60.0f }, { "lowFreq", 120.0f }, { "lowGain", 0.0f }, { "mid1Freq", 400.0f }, { "mid1Gain", -3.0f }, { "mid1Q", 1.2f }, { "mid2Freq", 2500.0f }, { "mid2Gain", 1.5f }, { "highcut", 9000.0f } } },
                { SubProcessor::typeId, { { "mode", 0.0f }, { "octave", -1.0f }, { "level", -14.0f }, { "drive", 30.0f }, { "tone", 110.0f }, { "punch", 6.0f }, { "decay", 400.0f }, { "threshold", -48.0f }, { "glide", 15.0f } }, true } },
              { { "level", -2.5f }, { "threshold", -20.0f }, { "ratio", 4.0f }, { "attack", 10.0f }, { "release", 120.0f }, { "makeup", 4.0f } } },

            // Современный лид: ровный сустейн, дилей приглушается, пока играешь
            { "Modern Lead", "Metal",
              { { NoiseGateProcessor::typeId, { { "threshold", -62.0f }, { "release", 150.0f } } },
                { CompressorProcessor::typeId, { { "threshold", -28.0f }, { "ratio", 3.0f }, { "attack", 15.0f }, { "release", 160.0f }, { "makeup", 4.0f } } },
                { OverdriveProcessor::typeId, { { "drive", 4.0f }, { "tone", 70.0f }, { "level", 0.0f } } },
                { DistortionProcessor::typeId, { { "gain", 46.0f }, { "tight", 120.0f }, { "bass", 1.0f }, { "mid", 4.0f }, { "treble", 3.0f }, { "presence", 3.0f }, { "level", -14.5f }, { "power", 25.0f }, { "sag", 20.0f } } },
                { CabinetProcessor::typeId, {  } },
                { EqProcessor::typeId, { { "lowcut", 100.0f }, { "mid1Freq", 800.0f }, { "mid1Gain", 2.5f }, { "mid1Q", 0.8f }, { "mid2Freq", 2500.0f }, { "mid2Gain", 2.0f }, { "highcut", 8500.0f } } },
                { DelayProcessor::typeId, { { "mode", 0.0f }, { "time", 420.0f }, { "feedback", 30.0f }, { "mix", 22.0f }, { "tone", 6000.0f }, { "lowcut", 250.0f }, { "mod", 0.0f }, { "duck", 12.0f } } },
                { ReverbProcessor::typeId, { { "mode", 1.0f }, { "decay", 2.0f }, { "predelay", 20.0f }, { "size", 50.0f }, { "damping", 6000.0f }, { "lowcut", 200.0f }, { "mod", 30.0f }, { "mix", 15.0f }, { "duck", 6.0f } } } },
              { { "level", -4.5f } } },

            // Соло: повторы гуляют по стерео, большой зал
            { "Solo Ping-Pong Hall", "Metal",
              { { NoiseGateProcessor::typeId, { { "threshold", -64.0f }, { "release", 180.0f } } },
                { CompressorProcessor::typeId, { { "threshold", -28.0f }, { "ratio", 3.0f }, { "attack", 15.0f }, { "release", 160.0f }, { "makeup", 4.0f } } },
                { OverdriveProcessor::typeId, { { "drive", 8.0f }, { "tone", 65.0f }, { "level", 0.0f } } },
                { DistortionProcessor::typeId, { { "gain", 48.0f }, { "tight", 100.0f }, { "bass", 0.0f }, { "mid", 5.0f }, { "treble", 3.0f }, { "presence", 2.0f }, { "level", -15.5f }, { "power", 25.0f }, { "sag", 20.0f } } },
                { CabinetProcessor::typeId, {  } },
                { EqProcessor::typeId, { { "lowcut", 110.0f }, { "mid1Freq", 900.0f }, { "mid1Gain", 3.0f }, { "mid1Q", 0.8f }, { "highcut", 8000.0f } } },
                { DelayProcessor::typeId, { { "mode", 2.0f }, { "time", 380.0f }, { "feedback", 35.0f }, { "mix", 25.0f }, { "tone", 5500.0f }, { "lowcut", 250.0f }, { "mod", 10.0f }, { "duck", 10.0f } } },
                { ReverbProcessor::typeId, { { "mode", 2.0f }, { "decay", 3.0f }, { "predelay", 40.0f }, { "size", 60.0f }, { "damping", 6500.0f }, { "lowcut", 200.0f }, { "mod", 40.0f }, { "mix", 22.0f }, { "duck", 4.0f } } } },
              { { "level", -4.0f } } },

            // ===== Nu-Metal ====================================================
            // Ню-метал: глубокий вырез средних, жирный низ, резкий гейт; B: whammy-визг поверх
            { "Drop Chug", "Nu-Metal",
              { { NoiseGateProcessor::typeId, { { "threshold", -46.0f }, { "hold", 12.0f }, { "release", 25.0f } } },
                { OverdriveProcessor::typeId, { { "drive", 0.0f }, { "tone", 90.0f }, { "level", 4.0f } } },
                { DistortionProcessor::typeId, { { "gain", 42.0f }, { "tight", 200.0f }, { "bass", 6.0f }, { "mid", -9.0f }, { "treble", 3.0f }, { "presence", 4.0f }, { "level", -11.5f } } },
                { PitchProcessor::typeId, { { EffectBase::enabledParameterId, 0.0f }, { "shift", 12.0f }, { "mode", 0.0f }, { "mix", 40.0f }, { "tone", 6500.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f }, { "level", 2.0f } } },
                { CabinetProcessor::typeId, {  } },
                { EqProcessor::typeId, { { "lowcut", 50.0f }, { "lowFreq", 80.0f }, { "lowGain", 3.0f }, { "mid1Freq", 700.0f }, { "mid1Gain", -3.0f }, { "mid1Q", 0.9f }, { "mid2Freq", 3000.0f }, { "mid2Gain", 2.0f }, { "highcut", 10000.0f } } } },
              { { "level", -4.0f }, { "threshold", -20.0f }, { "ratio", 4.0f }, { "attack", 10.0f }, { "release", 120.0f }, { "makeup", 4.0f } },
              { { "level", -3.5f } } },

            // Семиструнка: ещё больше выреза и низа, плотная компрессия; B: + октава вниз
            { "Scooped 7-String", "Nu-Metal",
              { { NoiseGateProcessor::typeId, { { "threshold", -48.0f }, { "hold", 15.0f }, { "release", 30.0f } } },
                { OverdriveProcessor::typeId, { { "drive", 0.0f }, { "tone", 85.0f }, { "level", 3.0f } } },
                { DistortionProcessor::typeId, { { "model", 1.0f }, { "gain", 45.0f }, { "tight", 160.0f }, { "bass", 7.0f }, { "mid", -10.0f }, { "treble", 5.0f }, { "presence", 5.0f }, { "level", -11.5f } } },
                { PitchProcessor::typeId, { { EffectBase::enabledParameterId, 0.0f }, { "shift", -12.0f }, { "mode", 0.0f }, { "mix", 35.0f }, { "tone", 3000.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f }, { "level", 2.0f } } },
                { CabinetProcessor::typeId, {  } },
                { EqProcessor::typeId, { { "lowcut", 45.0f }, { "lowFreq", 80.0f }, { "lowGain", 3.0f }, { "mid1Freq", 700.0f }, { "mid1Gain", -3.0f }, { "mid1Q", 0.9f }, { "highFreq", 7000.0f }, { "highGain", 1.0f }, { "highcut", 10000.0f } } } },
              { { "level", -3.0f }, { "threshold", -22.0f }, { "ratio", 5.0f }, { "attack", 8.0f }, { "release", 100.0f }, { "makeup", 5.0f } },
              { { "level", -2.5f } } },

            // Визг на октаву вверх поверх риффа (whammy конца 90-х); B: визг ходит треугольником +12 -> 0
            { "Whammy Squeal", "Nu-Metal",
              { { NoiseGateProcessor::typeId, { { "threshold", -50.0f }, { "hold", 15.0f }, { "release", 30.0f } } },
                { DistortionProcessor::typeId, { { "gain", 44.0f }, { "tight", 150.0f }, { "bass", 4.0f }, { "mid", -6.0f }, { "treble", 3.0f }, { "presence", 4.0f }, { "level", -12.0f } } },
                { PitchProcessor::typeId, { { "shift", 12.0f }, { "mode", 0.0f }, { "mix", 40.0f }, { "tone", 6500.0f }, { "level", 0.0f }, { "time", 250.0f }, { "sens", -45.0f } },
                  false, { { "lfo", 2.0f }, { "lfoRate", 1.0f }, { "lfoDepth", -12.0f }, { "retrig", 1.0f } } },
                { CabinetProcessor::typeId, {  } },
                { EqProcessor::typeId, { { "lowcut", 50.0f }, { "lowFreq", 80.0f }, { "lowGain", 3.0f }, { "mid1Freq", 700.0f }, { "mid1Gain", -3.0f }, { "mid1Q", 0.9f }, { "mid2Freq", 3000.0f }, { "mid2Gain", 1.5f }, { "highcut", 10000.0f } } } },
              { { "level", -4.0f } },
              { { "level", -3.5f } } },

            // Строй ниже на кварту без перестройки гитары (E -> B)
            { "Virtual Drop -5", "Nu-Metal",
              { { NoiseGateProcessor::typeId, { { "threshold", -50.0f }, { "hold", 15.0f }, { "release", 30.0f } } },
                { PitchProcessor::typeId, { { "shift", -5.0f }, { "mode", 0.0f }, { "mix", 100.0f }, { "tone", 9000.0f }, { "level", 0.0f }, { "time", 250.0f }, { "sens", -45.0f } } },
                { OverdriveProcessor::typeId, { { "drive", 0.0f }, { "tone", 85.0f }, { "level", 3.0f } } },
                { DistortionProcessor::typeId, { { "gain", 42.0f }, { "tight", 170.0f }, { "bass", 5.0f }, { "mid", -8.0f }, { "treble", 3.0f }, { "presence", 4.0f }, { "level", -13.5f } } },
                { CabinetProcessor::typeId, {  } },
                { EqProcessor::typeId, { { "lowcut", 45.0f }, { "lowFreq", 80.0f }, { "lowGain", 3.0f }, { "mid1Freq", 700.0f }, { "mid1Gain", -3.0f }, { "mid1Q", 0.9f }, { "mid2Freq", 3000.0f }, { "mid2Gain", 2.0f }, { "highcut", 10000.0f } } } },
              { { "level", -4.0f } } },

            // Чистый куплет с хорусом; B: тяжёлый припев
            { "Clean Verse", "Nu-Metal",
              { { NoiseGateProcessor::typeId, { { "threshold", -70.0f }, { "release", 200.0f } },
                  false, { { "threshold", -46.0f }, { "hold", 12.0f }, { "release", 25.0f } } },
                { CompressorProcessor::typeId, { { "threshold", -32.0f }, { "ratio", 4.0f }, { "attack", 8.0f }, { "release", 150.0f }, { "makeup", 8.0f } } },
                { OverdriveProcessor::typeId, { { EffectBase::enabledParameterId, 0.0f }, { "drive", 0.0f }, { "tone", 90.0f }, { "level", 4.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { DistortionProcessor::typeId, { { EffectBase::enabledParameterId, 0.0f }, { "gain", 42.0f }, { "tight", 200.0f }, { "bass", 6.0f }, { "mid", -9.0f }, { "treble", 3.0f }, { "presence", 4.0f }, { "level", -12.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { CabinetProcessor::typeId, { { "level", 10.0f } }, false, { { "level", 0.0f } } },
                { EqProcessor::typeId, { { "lowcut", 70.0f }, { "mid1Freq", 400.0f }, { "mid1Gain", -2.0f }, { "highFreq", 5000.0f }, { "highGain", 3.0f }, { "highcut", 16000.0f } },
                  false, { { "lowcut", 50.0f }, { "lowFreq", 80.0f }, { "lowGain", 3.0f }, { "mid1Freq", 700.0f }, { "mid1Gain", -3.0f }, { "highGain", 1.0f }, { "highcut", 10000.0f } } },
                { ModulationProcessor::typeId, { { "mode", 0.0f }, { "rate", 0.60f }, { "depth", 50.0f }, { "mix", 40.0f } } },
                { PitchProcessor::typeId, { { "shift", 0.0f }, { "mode", 0.0f }, { "mix", 35.0f }, { "tone", 9000.0f }, { "lfo", 1.0f }, { "lfoRate", 0.7f }, { "lfoDepth", -0.3f } },
                  false, { { EffectBase::enabledParameterId, 0.0f } } },
                { DelayProcessor::typeId, { { "mode", 0.0f }, { "time", 300.0f }, { "feedback", 20.0f }, { "mix", 15.0f }, { "tone", 6000.0f }, { "lowcut", 200.0f }, { "mod", 0.0f }, { "duck", 0.0f } },
                  false, { { EffectBase::enabledParameterId, 0.0f } } },
                { ReverbProcessor::typeId, { { "mode", 0.0f }, { "decay", 1.2f }, { "predelay", 20.0f }, { "size", 50.0f }, { "damping", 6000.0f }, { "lowcut", 150.0f }, { "mod", 30.0f }, { "mix", 20.0f }, { "duck", 0.0f } },
                  false, { { "mix", 8.0f } } } },
              { { "level", 3.0f }, { "threshold", -24.0f }, { "ratio", 3.0f }, { "attack", 8.0f }, { "release", 180.0f }, { "makeup", 6.0f } },
              { { "level", -2.0f } } },

            // ===== Industrial ==================================================
            // Trap-metal гибрид: гитара тоньше, низ отдан 808 с длинным хвостом и "ударом"
            { "808 Hybrid", "Industrial",
              { { NoiseGateProcessor::typeId,  { { "threshold", -50.0f }, { "hold", 25.0f }, { "release", 40.0f } } },
                { DistortionProcessor::typeId, { { "gain", 38.0f }, { "tight", 220.0f }, { "bass", -3.0f },
                                                 { "mid", -3.0f }, { "treble", 3.0f }, { "presence", 3.0f },
                                                 { "level", -14.0f } } },
                { CabinetProcessor::typeId,    {} },
                { EqProcessor::typeId,         { { "lowcut", 100.0f }, { "mid1Freq", 400.0f }, { "mid1Gain", -2.0f },
                                                 { "mid2Freq", 2500.0f }, { "mid2Gain", 2.0f }, { "highcut", 10000.0f } } },
                { SubProcessor::typeId,        { { "mode", 0.0f }, { "octave", -1.0f }, { "level", -6.0f },
                                                 { "drive", 35.0f }, { "tone", 120.0f }, { "punch", 7.0f },
                                                 { "decay", 700.0f }, { "threshold", -50.0f }, { "glide", 25.0f } }, true } },
              { { "level", -1.0f }, { "threshold", -18.0f }, { "ratio", 4.0f }, { "attack", 20.0f }, { "release", 150.0f },
                { "makeup", 3.0f } } },

            // Грязный квадратный саб + фузз-хаос: шум и давление
            { "808 Square Grind", "Industrial",
              { { NoiseGateProcessor::typeId,  { { "threshold", -50.0f }, { "hold", 30.0f }, { "release", 45.0f } } },
                { DistortionProcessor::typeId, { { "gain", 42.0f }, { "tight", 170.0f }, { "bass", 1.0f },
                                                 { "mid", -5.0f }, { "treble", 2.0f }, { "presence", 3.0f },
                                                 { "level", -15.0f } } },
                { CabinetProcessor::typeId,    {} },
                { EqProcessor::typeId,         { { "lowcut", 80.0f }, { "mid1Freq", 400.0f }, { "mid1Gain", -3.0f },
                                                 { "mid2Freq", 2000.0f }, { "mid2Gain", 1.5f }, { "highcut", 9000.0f } } },
                { SubProcessor::typeId,        { { "mode", 1.0f }, { "octave", -1.0f }, { "level", -12.0f },
                                                 { "drive", 85.0f }, { "tone", 160.0f }, { "punch", 5.0f },
                                                 { "decay", 350.0f }, { "threshold", -48.0f } }, true },
                { ChaosProcessor::typeId,      { { "fuzz", 50.0f }, { "bits", 5.0f }, { "rate", 4.0f },
                                                 { "ring", 110.0f }, { "ringMix", 25.0f }, { "gate", -36.0f },
                                                 { "level", -24.0f } }, true } },
              { { "level", -2.0f } } },

            // Индастриал: lo-fi крошка прямо в основной цепочке; B: "радио"-брейк
            { "Industrial Crush", "Industrial",
              { { NoiseGateProcessor::typeId,  { { "threshold", -48.0f }, { "hold", 20.0f }, { "release", 30.0f } } },
                { DistortionProcessor::typeId, { { "gain", 40.0f }, { "tight", 150.0f }, { "bass", 2.0f },
                                                 { "mid", -4.0f }, { "treble", 1.0f }, { "presence", 2.0f },
                                                 { "level", -12.0f } } },
                { ChaosProcessor::typeId,      { { "fuzz", 12.0f }, { "bits", 6.0f }, { "rate", 6.0f },
                                                 { "ring", 220.0f }, { "ringMix", 0.0f }, { "gate", -50.0f },
                                                 { "level", -10.0f } } },
                { CabinetProcessor::typeId,    {} },
                { EqProcessor::typeId,         { { "lowcut", 90.0f }, { "mid1Freq", 300.0f }, { "mid1Gain", -2.0f },
                                                 { "highcut", 9500.0f } },
                  false, { { "lowcut", 450.0f }, { "mid1Freq", 1000.0f }, { "mid1Gain", 6.0f }, { "mid1Q", 0.7f },
                           { "highcut", 3000.0f }, { "level", 0.0f } } } },
              { { "level", -4.0f } },
              { { "level", -4.5f } } },

            // Индастриал: рубленый гейт, жёсткая компрессия, цифровая грязь; B: октавная "пулемётная" трель
            { "Machine Rhythm", "Industrial",
              { { NoiseGateProcessor::typeId, { { "threshold", -44.0f }, { "hold", 8.0f }, { "release", 15.0f } } },
                { PitchProcessor::typeId, { { EffectBase::enabledParameterId, 0.0f }, { "shift", 0.0f }, { "mode", 0.0f }, { "mix", 100.0f }, { "tone", 7000.0f }, { "lfo", 3.0f }, { "lfoRate", 9.0f }, { "lfoDepth", -12.0f }, { "retrig", 1.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { DistortionProcessor::typeId, { { "gain", 46.0f }, { "tight", 230.0f }, { "bass", 3.0f }, { "mid", -4.0f }, { "treble", 5.0f }, { "presence", 5.0f }, { "level", -14.0f } } },
                { CabinetProcessor::typeId, {  } },
                { EqProcessor::typeId, { { "lowcut", 80.0f }, { "lowFreq", 120.0f }, { "lowGain", -1.0f }, { "mid1Freq", 400.0f }, { "mid1Gain", -3.0f }, { "mid1Q", 1.2f }, { "mid2Freq", 2500.0f }, { "mid2Gain", 1.5f }, { "highcut", 9000.0f } } },
                { ChaosProcessor::typeId, { { "fuzz", 45.0f }, { "bits", 6.0f }, { "rate", 4.0f }, { "ring", 220.0f }, { "ringMix", 0.0f }, { "gate", -40.0f }, { "level", -26.0f } }, true } },
              { { "level", -3.5f }, { "threshold", -18.0f }, { "ratio", 6.0f }, { "attack", 2.0f }, { "release", 80.0f }, { "makeup", 5.0f } },
              { { "level", -3.0f } } },

            // Металлический "робот": ring-модуляция поверх дисторшна; B: + случайные ноты
            { "Robot Ring", "Industrial",
              { { NoiseGateProcessor::typeId, { { "threshold", -48.0f }, { "hold", 10.0f }, { "release", 20.0f } } },
                { PitchProcessor::typeId, { { EffectBase::enabledParameterId, 0.0f }, { "shift", 0.0f }, { "mode", 0.0f }, { "mix", 100.0f }, { "tone", 8000.0f }, { "lfo", 7.0f }, { "lfoRate", 10.0f }, { "lfoDepth", 12.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { DistortionProcessor::typeId, { { "gain", 42.0f }, { "tight", 190.0f }, { "bass", 2.0f }, { "mid", -3.0f }, { "treble", 4.0f }, { "presence", 4.0f }, { "level", -14.0f } } },
                { CabinetProcessor::typeId, {  } },
                { EqProcessor::typeId, { { "lowcut", 80.0f }, { "mid1Freq", 250.0f }, { "mid1Gain", -4.0f }, { "mid1Q", 1.4f }, { "highcut", 9500.0f } } },
                { ChaosProcessor::typeId, { { "fuzz", 20.0f }, { "bits", 12.0f }, { "rate", 1.0f }, { "ring", 440.0f }, { "ringMix", 80.0f }, { "gate", -44.0f }, { "level", -22.0f } }, true } },
              { { "level", -4.0f } },
              { { "level", -4.5f } } },

            // Лид через биткрашер с короткими цифровыми повторами
            { "Bitcrush Lead", "Industrial",
              { { NoiseGateProcessor::typeId, { { "threshold", -58.0f }, { "release", 120.0f } } },
                { DistortionProcessor::typeId, { { "gain", 40.0f }, { "tight", 140.0f }, { "bass", 1.0f }, { "mid", 2.0f }, { "treble", 3.0f }, { "presence", 3.0f }, { "level", -12.0f } } },
                { ChaosProcessor::typeId, { { "fuzz", 10.0f }, { "bits", 5.0f }, { "rate", 10.0f }, { "ring", 220.0f }, { "ringMix", 0.0f }, { "gate", -60.0f }, { "level", -10.0f } } },
                { CabinetProcessor::typeId, {  } },
                { EqProcessor::typeId, { { "lowcut", 100.0f }, { "mid1Freq", 800.0f }, { "mid1Gain", 3.0f }, { "mid1Q", 0.8f }, { "highcut", 8000.0f } } },
                { DelayProcessor::typeId, { { "mode", 0.0f }, { "time", 250.0f }, { "feedback", 35.0f }, { "mix", 22.0f }, { "tone", 8000.0f }, { "lowcut", 200.0f }, { "mod", 0.0f }, { "duck", 0.0f } } },
                { ReverbProcessor::typeId, { { "mode", 1.0f }, { "decay", 1.2f }, { "mix", 10.0f } } } },
              { { "level", -4.5f } } },

            // Холодный чистый: хорус, ping-pong + пластина
            { "Cold Wave Clean", "Industrial",
              { { NoiseGateProcessor::typeId, { { "threshold", -70.0f }, { "release", 200.0f } } },
                { OverdriveProcessor::typeId, { { "drive", 4.0f }, { "tone", 80.0f }, { "level", 0.0f } } },
                { CabinetProcessor::typeId, { { "level", 9.0f } } },
                { EqProcessor::typeId, { { "lowcut", 90.0f }, { "mid1Freq", 400.0f }, { "mid1Gain", -2.0f }, { "highFreq", 5000.0f }, { "highGain", 3.0f }, { "highcut", 14000.0f } } },
                { ModulationProcessor::typeId, { { "mode", 0.0f }, { "rate", 0.50f }, { "depth", 60.0f }, { "mix", 60.0f } } },
                { DelayProcessor::typeId, { { "mode", 2.0f }, { "time", 300.0f }, { "feedback", 45.0f }, { "mix", 30.0f }, { "tone", 5000.0f }, { "lowcut", 200.0f }, { "mod", 10.0f }, { "duck", 0.0f } } },
                { ReverbProcessor::typeId, { { "mode", 1.0f }, { "decay", 2.5f }, { "predelay", 10.0f }, { "size", 60.0f }, { "damping", 5000.0f }, { "lowcut", 200.0f }, { "mod", 40.0f }, { "mix", 28.0f }, { "duck", 0.0f } } } },
              { { "level", 1.5f }, { "threshold", -24.0f }, { "ratio", 3.0f }, { "attack", 10.0f }, { "release", 150.0f }, { "makeup", 5.0f } } },

            // Тяжёлый стомп: квадратный саб + фузз-хаос под гитарой; B: статтер 1/16 с разгоном
            { "Stomp Sub", "Industrial",
              { { NoiseGateProcessor::typeId, { { "threshold", -48.0f }, { "hold", 12.0f }, { "release", 20.0f } } },
                { DistortionProcessor::typeId, { { "gain", 44.0f }, { "tight", 180.0f }, { "bass", 2.0f }, { "mid", -5.0f }, { "treble", 3.0f }, { "presence", 4.0f }, { "level", -15.0f } } },
                { CabinetProcessor::typeId, {  } },
                { EqProcessor::typeId, { { "lowcut", 80.0f }, { "lowFreq", 120.0f }, { "lowGain", -1.0f }, { "mid1Freq", 400.0f }, { "mid1Gain", -3.0f }, { "mid1Q", 1.2f }, { "mid2Freq", 2500.0f }, { "mid2Gain", 1.5f }, { "highcut", 9000.0f } } },
                { GlitchProcessor::typeId, { { EffectBase::enabledParameterId, 0.0f }, { "mode", 0.0f }, { "bpm", 130.0f }, { "division", 4.0f }, { "ramp", 35.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { SubProcessor::typeId, { { "mode", 1.0f }, { "octave", -1.0f }, { "level", -12.0f }, { "drive", 70.0f }, { "tone", 150.0f }, { "punch", 4.0f }, { "decay", 300.0f }, { "threshold", -48.0f }, { "glide", 15.0f } }, true },
                { ChaosProcessor::typeId, { { "fuzz", 50.0f }, { "bits", 4.0f }, { "rate", 8.0f }, { "ring", 110.0f }, { "ringMix", 20.0f }, { "gate", -34.0f }, { "level", -28.0f } }, true } },
              { { "level", -1.5f }, { "threshold", -18.0f }, { "ratio", 5.0f }, { "attack", 5.0f }, { "release", 100.0f }, { "makeup", 4.0f } },
              { { "level", -2.5f } } },

            // Статтер-брейкдаун: тугой ритм; B (или футсвитч Hold) - повтор 1/16 с разгоном, как в саундтреке Doom
            { "Stutter Breakdown", "Industrial",
              { { NoiseGateProcessor::typeId,  { { "threshold", -50.0f }, { "hold", 15.0f }, { "release", 30.0f } } },
                { OverdriveProcessor::typeId,  { { "drive", 3.0f }, { "tone", 70.0f }, { "level", 0.0f } } },
                { DistortionProcessor::typeId, { { "gain", 44.0f }, { "tight", 180.0f }, { "bass", 3.0f },
                                                 { "mid", -5.0f }, { "treble", 3.0f }, { "presence", 4.0f },
                                                 { "level", -15.0f } } },
                { CabinetProcessor::typeId,    {} },
                { EqProcessor::typeId,         { { "lowcut", 60.0f }, { "lowFreq", 110.0f }, { "lowGain", 1.0f },
                                                 { "mid1Freq", 350.0f }, { "mid1Gain", -3.0f },
                                                 { "mid2Freq", 2200.0f }, { "mid2Gain", 2.0f }, { "highcut", 9000.0f } } },
                { GlitchProcessor::typeId, { { EffectBase::enabledParameterId, 0.0f }, { "mode", 0.0f }, { "bpm", 120.0f }, { "division", 4.0f }, { "ramp", 50.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { SubProcessor::typeId, { { "mode", 0.0f }, { "octave", -1.0f }, { "level", -14.0f }, { "drive", 40.0f }, { "tone", 110.0f }, { "punch", 5.0f }, { "decay", 300.0f }, { "threshold", -46.0f } }, true } },
              { { "level", -1.5f }, { "threshold", -18.0f }, { "ratio", 5.0f }, { "attack", 4.0f }, { "release", 90.0f }, { "makeup", 4.0f } },
              { { "level", -3.5f } } },

            // Машина глитча: каждая 1/16 - повтор, реверс, дробление или октава; B: 1/32 и максимум хаоса
            { "Glitch Machine", "Industrial",
              { { NoiseGateProcessor::typeId,  { { "threshold", -50.0f }, { "hold", 15.0f }, { "release", 30.0f } } },
                { OverdriveProcessor::typeId,  { { "drive", 3.0f }, { "tone", 70.0f }, { "level", 0.0f } } },
                { DistortionProcessor::typeId, { { "gain", 44.0f }, { "tight", 180.0f }, { "bass", 3.0f },
                                                 { "mid", -5.0f }, { "treble", 3.0f }, { "presence", 4.0f },
                                                 { "level", -15.0f } } },
                { CabinetProcessor::typeId,    {} },
                { EqProcessor::typeId,         { { "lowcut", 60.0f }, { "lowFreq", 110.0f }, { "lowGain", 1.0f },
                                                 { "mid1Freq", 350.0f }, { "mid1Gain", -3.0f },
                                                 { "mid2Freq", 2200.0f }, { "mid2Gain", 2.0f }, { "highcut", 9000.0f } } },
                { GlitchProcessor::typeId, { { "mode", 1.0f }, { "bpm", 140.0f }, { "division", 4.0f }, { "chaos", 55.0f }, { "level", 1.5f } },
                  false, { { "division", 6.0f }, { "chaos", 95.0f } } },
                { ChaosProcessor::typeId, { { "fuzz", 30.0f }, { "bits", 7.0f }, { "rate", 3.0f }, { "ring", 220.0f }, { "ringMix", 0.0f }, { "gate", -40.0f }, { "level", -28.0f } }, true } },
              { { "level", -3.0f }, { "threshold", -18.0f }, { "ratio", 5.0f }, { "attack", 4.0f }, { "release", 90.0f }, { "makeup", 4.0f } },
              { { "level", -2.5f } } },

            // Чистая подложка: B замораживает аккорд в бесконечный пэд, мелодия - поверх
            { "Freeze Pad", "Industrial",
              { { NoiseGateProcessor::typeId, { { "threshold", -70.0f }, { "release", 200.0f } } },
                { OverdriveProcessor::typeId, { { "drive", 4.0f }, { "tone", 80.0f }, { "level", 0.0f } } },
                { CabinetProcessor::typeId, { { "level", 9.0f } } },
                { EqProcessor::typeId, { { "lowcut", 90.0f }, { "mid1Freq", 400.0f }, { "mid1Gain", -2.0f }, { "highFreq", 5000.0f }, { "highGain", 2.0f }, { "highcut", 14000.0f } } },
                { GlitchProcessor::typeId, { { EffectBase::enabledParameterId, 0.0f }, { "mode", 2.0f }, { "mix", 60.0f }, { "fade", 1500.0f }, { "tone", 6000.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { DelayProcessor::typeId, { { "mode", 2.0f }, { "time", 375.0f }, { "feedback", 40.0f }, { "mix", 22.0f }, { "tone", 5000.0f }, { "lowcut", 200.0f }, { "mod", 15.0f } } },
                { ReverbProcessor::typeId, { { "mode", 2.0f }, { "decay", 5.0f }, { "predelay", 30.0f }, { "size", 75.0f }, { "damping", 5000.0f }, { "lowcut", 200.0f }, { "mod", 40.0f }, { "mix", 30.0f } } } },
              { { "level", 1.0f }, { "threshold", -24.0f }, { "ratio", 3.0f }, { "attack", 10.0f }, { "release", 150.0f }, { "makeup", 5.0f } },
              { { "level", 0.0f } } },

            // ===== Extreme =====================================================
            // Блэк: тонкий жужжащий перегруз, холодный зал; B: атмосферная часть - лента и огромный зал
            { "Black Metal Tremolo", "Extreme",
              { { NoiseGateProcessor::typeId, { { "threshold", -65.0f }, { "release", 120.0f } } },
                { OverdriveProcessor::typeId, { { "drive", 0.0f }, { "tone", 80.0f }, { "level", 3.0f } } },
                { DistortionProcessor::typeId, { { "gain", 50.0f }, { "tight", 140.0f }, { "bass", -2.0f }, { "mid", 2.0f }, { "treble", 5.0f }, { "presence", 6.0f }, { "level", -16.0f } } },
                { CabinetProcessor::typeId, {  } },
                { EqProcessor::typeId, { { "lowcut", 120.0f }, { "mid2Freq", 3000.0f }, { "mid2Gain", 2.0f }, { "highcut", 9000.0f } } },
                { DelayProcessor::typeId, { { EffectBase::enabledParameterId, 0.0f }, { "mode", 1.0f }, { "time", 500.0f }, { "feedback", 40.0f }, { "mix", 20.0f }, { "mod", 30.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { ReverbProcessor::typeId, { { "mode", 2.0f }, { "decay", 4.5f }, { "predelay", 20.0f }, { "size", 70.0f }, { "damping", 7000.0f }, { "lowcut", 250.0f }, { "mod", 40.0f }, { "mix", 30.0f }, { "duck", 6.0f } },
                  false, { { "decay", 8.0f }, { "size", 90.0f }, { "mix", 40.0f } } } },
              { { "level", -4.5f } } },

            // Шведская "бензопила" (стиль HM-2): горб средних и верха, много низа, маленькая комната
            { "Swedish Buzzsaw", "Extreme",
              { { NoiseGateProcessor::typeId, { { "threshold", -48.0f }, { "hold", 15.0f }, { "release", 30.0f } } },
                { OverdriveProcessor::typeId, { { "drive", 30.0f }, { "tone", 70.0f }, { "level", -10.0f } } },
                { DistortionProcessor::typeId, { { "gain", 44.0f }, { "tight", 90.0f }, { "bass", 8.0f }, { "mid", 8.0f }, { "treble", 6.0f }, { "presence", 4.0f }, { "level", -18.0f } } },
                { CabinetProcessor::typeId, {  } },
                { EqProcessor::typeId, { { "lowcut", 60.0f }, { "mid1Freq", 300.0f }, { "mid1Gain", -2.0f }, { "highcut", 8000.0f } } },
                { ReverbProcessor::typeId, { { "mode", 0.0f }, { "decay", 0.9f }, { "mix", 10.0f } } } },
              { { "level", -4.0f } } },

            // Грайнд: максимум гейна, мгновенный гейт, грязь параллельно; B: + октава вниз (горграйнд)
            { "Grind Gate", "Extreme",
              { { NoiseGateProcessor::typeId, { { "threshold", -40.0f }, { "attack", 0.3f }, { "hold", 5.0f }, { "release", 10.0f } } },
                { PitchProcessor::typeId, { { EffectBase::enabledParameterId, 0.0f }, { "shift", -12.0f }, { "mode", 0.0f }, { "mix", 50.0f }, { "tone", 3000.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { DistortionProcessor::typeId, { { "gain", 56.0f }, { "tight", 120.0f }, { "bass", 5.0f }, { "mid", 0.0f }, { "treble", 4.0f }, { "presence", 4.0f }, { "level", -18.0f } } },
                { CabinetProcessor::typeId, {  } },
                { EqProcessor::typeId, { { "lowcut", 70.0f }, { "mid1Freq", 300.0f }, { "mid1Gain", -2.0f }, { "highcut", 9500.0f } } },
                { ChaosProcessor::typeId, { { "fuzz", 40.0f }, { "bits", 8.0f }, { "rate", 2.0f }, { "ring", 220.0f }, { "ringMix", 0.0f }, { "gate", -38.0f }, { "level", -28.0f } }, true } },
              { { "level", -3.0f }, { "threshold", -16.0f }, { "ratio", 6.0f }, { "attack", 2.0f }, { "release", 60.0f }, { "makeup", 4.0f } },
              { { "level", -2.5f } } },

            // Блэкгейз: стена дисторшна в ленточных повторах и длинном зале
            { "Blackgaze", "Extreme",
              { { NoiseGateProcessor::typeId, { { "threshold", -62.0f } } },
                { DistortionProcessor::typeId, { { "gain", 46.0f }, { "tight", 110.0f }, { "bass", 1.0f }, { "mid", 0.0f }, { "treble", 3.0f }, { "presence", 3.0f }, { "level", -15.0f } } },
                { CabinetProcessor::typeId, {  } },
                { EqProcessor::typeId, { { "lowcut", 90.0f }, { "mid1Freq", 300.0f }, { "mid1Gain", -2.0f }, { "highcut", 8000.0f } } },
                { ModulationProcessor::typeId, { { "mode", 0.0f }, { "rate", 0.40f }, { "depth", 40.0f }, { "mix", 30.0f } } },
                { DelayProcessor::typeId, { { "mode", 1.0f }, { "time", 500.0f }, { "feedback", 40.0f }, { "mix", 25.0f }, { "tone", 5000.0f }, { "lowcut", 250.0f }, { "mod", 30.0f }, { "duck", 4.0f } } },
                { ReverbProcessor::typeId, { { "mode", 2.0f }, { "decay", 8.0f }, { "predelay", 50.0f }, { "size", 80.0f }, { "damping", 5500.0f }, { "lowcut", 250.0f }, { "mod", 60.0f }, { "mix", 45.0f }, { "duck", 4.0f } } } },
              { { "level", -3.0f } } },

            // Похоронный дум: медленно, октава вниз в смеси, длинные тёмные повторы и бесконечный зал;
            // B: Freeze - удержанный аккорд под медленным риффом
            { "Funeral Doom", "Extreme",
              { { NoiseGateProcessor::typeId, { { "threshold", -66.0f }, { "release", 300.0f } } },
                { PitchProcessor::typeId, { { "shift", -12.0f }, { "mode", 0.0f }, { "mix", 35.0f }, { "tone", 2500.0f }, { "level", 0.0f }, { "time", 250.0f }, { "sens", -45.0f } } },
                { DistortionProcessor::typeId, { { "model", 3.0f }, { "gain", 48.0f }, { "tight", 50.0f }, { "bass", 6.0f }, { "mid", 0.0f }, { "treble", -3.0f }, { "presence", -3.0f }, { "level", -12.0f } } },
                { CabinetProcessor::typeId, {  } },
                { EqProcessor::typeId, { { "lowcut", 30.0f }, { "lowFreq", 70.0f }, { "lowGain", 3.0f }, { "mid1Freq", 250.0f }, { "mid1Gain", -3.0f }, { "highcut", 7000.0f } } },
                { GlitchProcessor::typeId, { { EffectBase::enabledParameterId, 0.0f }, { "mode", 2.0f }, { "mix", 55.0f }, { "fade", 2000.0f }, { "tone", 4000.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { DelayProcessor::typeId, { { "mode", 1.0f }, { "time", 800.0f }, { "feedback", 40.0f }, { "mix", 16.0f }, { "tone", 3000.0f }, { "mod", 30.0f } } },
                { ReverbProcessor::typeId, { { "mode", 2.0f }, { "decay", 9.0f }, { "predelay", 60.0f }, { "size", 80.0f }, { "damping", 4500.0f }, { "lowcut", 150.0f }, { "mod", 40.0f }, { "mix", 35.0f }, { "duck", 0.0f } } } },
              { { "level", -1.0f } },
              { { "level", -1.5f } } },

            // ===== Alt Rock ====================================================
            // Альтернатива: открытый кранч, лёгкая комната; B: соло с дилеем
            { "Crunch Rhythm", "Alt Rock",
              { { NoiseGateProcessor::typeId, { { "threshold", -62.0f } } },
                { OverdriveProcessor::typeId, { { "drive", 18.0f }, { "tone", 60.0f }, { "level", -8.0f } } },
                { DistortionProcessor::typeId, { { "model", 2.0f }, { "gain", 22.0f }, { "tight", 90.0f }, { "bass", 2.0f }, { "mid", 2.0f }, { "treble", 1.0f }, { "presence", 2.0f }, { "level", -12.0f }, { "power", 25.0f }, { "sag", 15.0f }, { "resonance", 3.0f } },
                  false, { { "gain", 32.0f }, { "mid", 4.0f }, { "level", -13.0f } } },
                { CabinetProcessor::typeId, {  } },
                { EqProcessor::typeId, { { "lowcut", 80.0f }, { "mid1Freq", 700.0f }, { "mid1Gain", 1.5f }, { "highcut", 10000.0f } } },
                { DelayProcessor::typeId, { { EffectBase::enabledParameterId, 0.0f }, { "mode", 1.0f }, { "time", 400.0f }, { "feedback", 30.0f }, { "mix", 20.0f }, { "duck", 8.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { ReverbProcessor::typeId, { { "mode", 0.0f }, { "decay", 0.8f }, { "predelay", 20.0f }, { "size", 50.0f }, { "damping", 6000.0f }, { "lowcut", 150.0f }, { "mod", 30.0f }, { "mix", 12.0f }, { "duck", 0.0f } } } },
              { { "level", -4.0f } },
              { { "level", -3.5f } } },

            // Гранж: фузз в перегруз, плотная середина; B: соло с лентой
            { "Grunge Wall", "Alt Rock",
              { { NoiseGateProcessor::typeId, { { "threshold", -62.0f } } },
                { OverdriveProcessor::typeId, { { "drive", 28.0f }, { "tone", 45.0f }, { "level", -10.0f } } },
                { DistortionProcessor::typeId, { { "gain", 34.0f }, { "tight", 70.0f }, { "bass", 4.0f }, { "mid", 3.0f }, { "treble", -1.0f }, { "presence", 0.0f }, { "level", -14.0f }, { "power", 25.0f }, { "sag", 15.0f }, { "resonance", 3.0f } } },
                { CabinetProcessor::typeId, {  } },
                { EqProcessor::typeId, { { "lowcut", 60.0f }, { "mid1Freq", 800.0f }, { "mid1Gain", 2.0f }, { "highcut", 7500.0f } } },
                { DelayProcessor::typeId, { { EffectBase::enabledParameterId, 0.0f }, { "mode", 1.0f }, { "time", 380.0f }, { "feedback", 30.0f }, { "mix", 16.0f }, { "mod", 20.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { ReverbProcessor::typeId, { { "mode", 0.0f }, { "decay", 1.0f }, { "predelay", 20.0f }, { "size", 50.0f }, { "damping", 6000.0f }, { "lowcut", 150.0f }, { "mod", 30.0f }, { "mix", 10.0f }, { "duck", 0.0f } } } },
              { { "level", -3.5f } },
              { { "level", -2.0f } } },

            // Шугейз: хорус, плывущие ленточные повторы в огромном зале
            { "Shoegaze Wash", "Alt Rock",
              { { DistortionProcessor::typeId, { { "gain", 26.0f }, { "tight", 80.0f }, { "bass", 1.0f }, { "mid", -2.0f }, { "treble", 0.0f }, { "presence", -2.0f }, { "level", -8.0f } } },
                { CabinetProcessor::typeId, {  } },
                { EqProcessor::typeId, { { "lowcut", 80.0f }, { "mid1Freq", 300.0f }, { "mid1Gain", -2.0f }, { "highcut", 8000.0f } } },
                { ModulationProcessor::typeId, { { "mode", 0.0f }, { "rate", 0.35f }, { "depth", 75.0f }, { "mix", 50.0f } } },
                { PitchProcessor::typeId, { { "shift", 0.0f }, { "mode", 0.0f }, { "mix", 45.0f }, { "tone", 8000.0f }, { "lfo", 1.0f }, { "lfoRate", 0.6f }, { "lfoDepth", -0.35f } } },
                { DelayProcessor::typeId, { { "mode", 1.0f }, { "time", 450.0f }, { "feedback", 45.0f }, { "mix", 30.0f }, { "tone", 4000.0f }, { "lowcut", 200.0f }, { "mod", 40.0f }, { "duck", 0.0f } } },
                { ReverbProcessor::typeId, { { "mode", 2.0f }, { "decay", 6.0f }, { "predelay", 30.0f }, { "size", 80.0f }, { "damping", 5000.0f }, { "lowcut", 200.0f }, { "mod", 60.0f }, { "mix", 45.0f }, { "duck", 0.0f } } } },
              { { "level", -1.5f } } },

            // Чистые арпеджио: лёгкий хорус, дилей и пластина, повторы уступают нотам
            { "Clean Arpeggio", "Alt Rock",
              { { NoiseGateProcessor::typeId, { { "threshold", -72.0f }, { "release", 200.0f } } },
                { CompressorProcessor::typeId, { { "threshold", -32.0f }, { "ratio", 4.0f }, { "attack", 8.0f }, { "release", 150.0f }, { "makeup", 8.0f } } },
                { CabinetProcessor::typeId, { { "level", 10.0f } } },
                { EqProcessor::typeId, { { "lowcut", 70.0f }, { "mid1Freq", 400.0f }, { "mid1Gain", -2.0f }, { "highFreq", 5000.0f }, { "highGain", 3.0f }, { "highcut", 16000.0f } } },
                { ModulationProcessor::typeId, { { "mode", 0.0f }, { "rate", 0.70f }, { "depth", 45.0f }, { "mix", 35.0f } } },
                { PitchProcessor::typeId, { { "shift", 0.0f }, { "mode", 0.0f }, { "mix", 30.0f }, { "tone", 9000.0f }, { "lfo", 1.0f }, { "lfoRate", 0.8f }, { "lfoDepth", -0.25f } } },
                { DelayProcessor::typeId, { { "mode", 0.0f }, { "time", 375.0f }, { "feedback", 30.0f }, { "mix", 25.0f }, { "tone", 7000.0f }, { "lowcut", 150.0f }, { "mod", 0.0f }, { "duck", 6.0f } } },
                { ReverbProcessor::typeId, { { "mode", 1.0f }, { "decay", 1.8f }, { "predelay", 20.0f }, { "size", 50.0f }, { "damping", 6000.0f }, { "lowcut", 150.0f }, { "mod", 30.0f }, { "mix", 22.0f }, { "duck", 0.0f } } } },
              { { "level", 3.0f }, { "threshold", -24.0f }, { "ratio", 3.0f }, { "attack", 8.0f }, { "release", 180.0f }, { "makeup", 6.0f } } },

            // Пунктирная восьмая (~130 BPM): "звенящая" ритм-партия
            { "Dotted Eighth", "Alt Rock",
              { { NoiseGateProcessor::typeId, { { "threshold", -70.0f }, { "release", 200.0f } } },
                { CompressorProcessor::typeId, { { "threshold", -32.0f }, { "ratio", 4.0f }, { "attack", 8.0f }, { "release", 150.0f }, { "makeup", 8.0f } } },
                { OverdriveProcessor::typeId, { { "drive", 6.0f }, { "tone", 70.0f }, { "level", -4.0f } } },
                { CabinetProcessor::typeId, { { "level", 9.5f } } },
                { EqProcessor::typeId, { { "lowcut", 90.0f }, { "mid1Freq", 400.0f }, { "mid1Gain", -2.0f }, { "highFreq", 5000.0f }, { "highGain", 3.0f }, { "highcut", 14000.0f } } },
                { DelayProcessor::typeId, { { "mode", 0.0f }, { "time", 346.0f }, { "feedback", 40.0f }, { "mix", 40.0f }, { "tone", 6500.0f }, { "lowcut", 200.0f }, { "mod", 0.0f }, { "duck", 0.0f } } },
                { ReverbProcessor::typeId, { { "mode", 1.0f }, { "decay", 1.5f }, { "predelay", 20.0f }, { "size", 50.0f }, { "damping", 6000.0f }, { "lowcut", 150.0f }, { "mod", 30.0f }, { "mix", 15.0f }, { "duck", 0.0f } } } },
              { { "level", 1.5f }, { "threshold", -22.0f }, { "ratio", 3.0f }, { "attack", 8.0f }, { "release", 150.0f }, { "makeup", 4.0f } } },

            // Лид альтернативы: певучий перегруз, длинный дилей
            { "Alt Lead Delay", "Alt Rock",
              { { NoiseGateProcessor::typeId, { { "threshold", -62.0f }, { "release", 150.0f } } },
                { CompressorProcessor::typeId, { { "threshold", -28.0f }, { "ratio", 3.0f }, { "attack", 15.0f }, { "release", 160.0f }, { "makeup", 4.0f } } },
                { OverdriveProcessor::typeId, { { "drive", 10.0f }, { "tone", 70.0f }, { "level", 0.0f } } },
                { DistortionProcessor::typeId, { { "gain", 38.0f }, { "tight", 110.0f }, { "bass", 0.0f }, { "mid", 4.0f }, { "treble", 2.0f }, { "presence", 2.0f }, { "level", -14.0f }, { "power", 25.0f }, { "sag", 20.0f } } },
                { CabinetProcessor::typeId, {  } },
                { EqProcessor::typeId, { { "lowcut", 100.0f }, { "mid1Freq", 800.0f }, { "mid1Gain", 2.5f }, { "mid1Q", 0.8f }, { "highcut", 8500.0f } } },
                { DelayProcessor::typeId, { { "mode", 0.0f }, { "time", 420.0f }, { "feedback", 35.0f }, { "mix", 28.0f }, { "tone", 6000.0f }, { "lowcut", 200.0f }, { "mod", 10.0f }, { "duck", 10.0f } } },
                { ReverbProcessor::typeId, { { "mode", 2.0f }, { "decay", 2.5f }, { "predelay", 40.0f }, { "size", 50.0f }, { "damping", 6000.0f }, { "lowcut", 150.0f }, { "mod", 30.0f }, { "mix", 18.0f }, { "duck", 0.0f } } } },
              { { "level", -4.5f } } },

            // ===== Clean & Crunch ==============================================
            // Кранч с комнатой; B: погорячее
            { "Crunch", "Clean & Crunch",
              { { NoiseGateProcessor::typeId,  { { "threshold", -60.0f } } },
                { OverdriveProcessor::typeId,  { { "drive", 20.0f }, { "tone", 55.0f }, { "level", -5.0f } },
                  false, { { "drive", 30.0f }, { "level", -8.0f } } },
                { CabinetProcessor::typeId,    {} },
                { EqProcessor::typeId,         { { "lowcut", 70.0f }, { "mid1Freq", 800.0f }, { "mid1Gain", 1.5f }, { "highcut", 10000.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 0.0f }, { "decay", 0.8f }, { "mix", 10.0f } } } },
              { { "level", -1.0f } },
              { { "level", -1.5f } } },

            // Эталон: только кабинет, без обработки
            { "Clean (Cab Only)", "Clean & Crunch",
              { { CabinetProcessor::typeId,    { { "level", 9.0f } } } },
              { { "level", 0.5f } } },

            // Чистый звук с мягкой компрессией, искрой и пластиной; дилей - под рукой (выключен)
            { "Clean Compressed", "Clean & Crunch",
              { { NoiseGateProcessor::typeId,  { { "threshold", -72.0f }, { "release", 200.0f } } },
                { CompressorProcessor::typeId, { { "threshold", -32.0f }, { "ratio", 4.0f }, { "attack", 8.0f }, { "release", 150.0f }, { "makeup", 8.0f } } },
                { CabinetProcessor::typeId,    { { "level", 8.5f } } },
                { EqProcessor::typeId,         { { "lowcut", 70.0f }, { "mid1Freq", 400.0f }, { "mid1Gain", -2.0f },
                                                 { "highFreq", 5000.0f }, { "highGain", 3.0f }, { "highcut", 16000.0f } } },
                { DelayProcessor::typeId,      { { EffectBase::enabledParameterId, 0.0f }, { "time", 360.0f },
                                                 { "feedback", 25.0f }, { "mix", 18.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 1.0f }, { "decay", 1.4f }, { "mix", 14.0f } } } },
              { { "level", 2.5f }, { "threshold", -26.0f }, { "ratio", 3.0f }, { "attack", 8.0f }, { "release", 180.0f },
                { "makeup", 7.0f } } },

            // ===== Top Picks ===================================================
            // Готовые "рабочие" звуки с двумя снапшотами: A - ритм, B - соло / вторая часть песни

            // Doom-ритм с делителем; B: лид с дилеем, без саба
            { "BFG Rhythm / Lead", "Top Picks",
              { { NoiseGateProcessor::typeId,  { { "threshold", -54.0f }, { "hold", 35.0f }, { "release", 55.0f } },
                  false, { { "threshold", -62.0f }, { "release", 150.0f } } },
                { OverdriveProcessor::typeId,  { { "drive", 3.0f }, { "tone", 72.0f }, { "level", 0.0f } } },
                { DistortionProcessor::typeId, { { "gain", 45.0f }, { "tight", 170.0f }, { "bass", 3.0f },
                                                 { "mid", -6.0f }, { "treble", 3.0f }, { "presence", 3.0f },
                                                 { "level", -15.0f }, { "power", 25.0f }, { "sag", 15.0f }, { "resonance", 3.0f } },
                  false, { { "gain", 48.0f }, { "tight", 110.0f }, { "mid", 2.0f }, { "level", -14.6f } } },
                { CabinetProcessor::typeId,    {} },
                { EqProcessor::typeId,         { { "lowcut", 35.0f }, { "lowFreq", 90.0f }, { "lowGain", 4.0f },
                                                 { "mid1Freq", 300.0f }, { "mid1Gain", -3.0f },
                                                 { "mid2Freq", 1800.0f }, { "mid2Gain", 2.0f }, { "highcut", 8500.0f } },
                  false, { { "lowcut", 90.0f }, { "lowGain", 0.0f }, { "mid1Freq", 800.0f }, { "mid1Gain", 3.0f },
                           { "mid1Q", 0.8f }, { "mid2Freq", 2500.0f } } },
                { DelayProcessor::typeId,      { { EffectBase::enabledParameterId, 0.0f }, { "mode", 1.0f }, { "time", 420.0f },
                                                 { "feedback", 35.0f }, { "mix", 20.0f }, { "duck", 8.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { SubProcessor::typeId,        { { "mode", 2.0f }, { "octave", -1.0f }, { "level", -14.0f },
                                                 { "drive", 70.0f }, { "tone", 140.0f }, { "punch", 0.0f },
                                                 { "decay", 200.0f }, { "threshold", -50.0f }, { "glide", 0.0f } },
                  true, { { EffectBase::enabledParameterId, 0.0f } } } },
              { { "level", -3.0f }, { "threshold", -16.0f }, { "ratio", 3.0f }, { "attack", 15.0f }, { "release", 120.0f }, { "makeup", 3.0f } },
              { { "level", -4.0f } } },

            // Современный металл: плотный чаг; B: соло с середины, delay + plate
            { "Modern Metal A/B", "Top Picks",
              { { NoiseGateProcessor::typeId,  { { "threshold", -48.0f }, { "hold", 10.0f }, { "release", 25.0f } },
                  false, { { "threshold", -60.0f }, { "hold", 40.0f }, { "release", 140.0f } } },
                { OverdriveProcessor::typeId,  { { "drive", 0.0f }, { "tone", 80.0f }, { "level", 2.0f } } },
                { DistortionProcessor::typeId, { { "gain", 40.0f }, { "tight", 180.0f }, { "bass", 3.0f },
                                                 { "mid", -5.0f }, { "treble", 3.0f }, { "presence", 4.0f },
                                                 { "level", -13.0f }, { "power", 25.0f }, { "sag", 15.0f }, { "resonance", 3.0f } },
                  false, { { "gain", 46.0f }, { "tight", 120.0f }, { "mid", 1.0f }, { "level", -14.0f } } },
                { CabinetProcessor::typeId,    {} },
                { EqProcessor::typeId,         { { "lowcut", 90.0f }, { "lowGain", -2.0f }, { "mid1Freq", 400.0f },
                                                 { "mid1Gain", -3.0f }, { "mid1Q", 1.2f }, { "mid2Freq", 2500.0f },
                                                 { "mid2Gain", 1.5f }, { "highcut", 9000.0f } },
                  false, { { "mid1Freq", 800.0f }, { "mid1Gain", 3.5f }, { "mid1Q", 0.8f }, { "level", 1.0f } } },
                { DelayProcessor::typeId,      { { EffectBase::enabledParameterId, 0.0f }, { "time", 380.0f },
                                                 { "feedback", 30.0f }, { "mix", 18.0f }, { "duck", 10.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { ReverbProcessor::typeId,     { { EffectBase::enabledParameterId, 0.0f }, { "mode", 1.0f }, { "decay", 2.2f },
                                                 { "mix", 16.0f }, { "duck", 6.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } } },
              { { "level", -3.5f } },
              { { "level", -3.0f } } },

            // Чистый куплет -> стена хай-гейна одним нажатием
            { "Clean to Crush", "Top Picks",
              { { NoiseGateProcessor::typeId,  { { "threshold", -70.0f }, { "release", 200.0f } },
                  false, { { "threshold", -50.0f }, { "hold", 15.0f }, { "release", 30.0f } } },
                { CompressorProcessor::typeId, { { "threshold", -32.0f }, { "ratio", 4.0f }, { "attack", 8.0f }, { "release", 150.0f }, { "makeup", 8.0f } } },
                { DistortionProcessor::typeId, { { EffectBase::enabledParameterId, 0.0f }, { "gain", 44.0f }, { "tight", 160.0f },
                                                 { "bass", 4.0f }, { "mid", -6.0f }, { "treble", 3.0f },
                                                 { "presence", 4.0f }, { "level", -14.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f }, { "level", -11.5f } } },
                { CabinetProcessor::typeId,    { { "level", 7.5f } }, false, { { "level", 0.0f } } },
                { EqProcessor::typeId,         { { "lowcut", 70.0f }, { "mid1Freq", 400.0f }, { "mid1Gain", -2.0f },
                                                 { "highFreq", 5000.0f }, { "highGain", 4.0f }, { "highcut", 16000.0f } },
                  false, { { "lowcut", 50.0f }, { "lowFreq", 80.0f }, { "lowGain", 4.0f }, { "mid1Freq", 700.0f },
                           { "mid1Gain", -5.0f }, { "highGain", 1.0f }, { "highcut", 10000.0f } } },
                { DelayProcessor::typeId,      { { "time", 360.0f }, { "feedback", 25.0f }, { "mix", 15.0f }, { "mod", 20.0f } },
                  false, { { EffectBase::enabledParameterId, 0.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 2.0f }, { "decay", 3.0f }, { "mix", 25.0f } },
                  false, { { "mode", 0.0f }, { "decay", 0.8f }, { "mix", 10.0f } } } },
              { { "level", 2.5f }, { "threshold", -24.0f }, { "ratio", 3.0f }, { "attack", 8.0f }, { "release", 150.0f }, { "makeup", 6.0f } },
              { { "level", -3.0f } } },

            // Drop-строй без перестройки; B: whammy-визг октавой вверх
            { "Nu-Metal Drop A/B", "Top Picks",
              { { NoiseGateProcessor::typeId,  { { "threshold", -50.0f }, { "hold", 15.0f }, { "release", 30.0f } } },
                { PitchProcessor::typeId,      { { "shift", -2.0f }, { "mode", 0.0f }, { "mix", 100.0f }, { "tone", 9000.0f } },
                  false, { { "shift", 12.0f }, { "mix", 45.0f }, { "tone", 6500.0f } } },
                { DistortionProcessor::typeId, { { "gain", 42.0f }, { "tight", 170.0f }, { "bass", 5.0f },
                                                 { "mid", -8.0f }, { "treble", 3.0f }, { "presence", 4.0f },
                                                 { "level", -13.5f } } },
                { CabinetProcessor::typeId,    {} },
                { EqProcessor::typeId,         { { "lowcut", 50.0f }, { "lowFreq", 80.0f }, { "lowGain", 5.0f },
                                                 { "mid1Freq", 700.0f }, { "mid1Gain", -6.0f }, { "mid1Q", 0.9f },
                                                 { "mid2Freq", 3000.0f }, { "mid2Gain", 2.0f }, { "highcut", 10000.0f } } } },
              { { "level", -4.0f } },
              { { "level", -4.5f } } },

            // Мясо Mick Gordon: дисторшн + октава вниз + 808 + щепоть хаоса
            { "Eternal Hybrid", "Top Picks",
              { { NoiseGateProcessor::typeId,  { { "threshold", -52.0f }, { "hold", 30.0f }, { "release", 45.0f } } },
                { DistortionProcessor::typeId, { { "gain", 46.0f }, { "tight", 175.0f }, { "bass", 3.0f },
                                                 { "mid", -6.0f }, { "treble", 3.0f }, { "presence", 3.0f },
                                                 { "level", -15.0f } } },
                { PitchProcessor::typeId,      { { "shift", -12.0f }, { "mode", 0.0f }, { "mix", 30.0f }, { "tone", 3000.0f } },
                  false, { { "mode", 1.0f }, { "time", 350.0f }, { "mix", 60.0f } } },
                { CabinetProcessor::typeId,    {} },
                { EqProcessor::typeId,         { { "lowcut", 35.0f }, { "lowFreq", 90.0f }, { "lowGain", 4.0f },
                                                 { "mid1Freq", 300.0f }, { "mid1Gain", -3.0f },
                                                 { "mid2Freq", 1800.0f }, { "mid2Gain", 2.0f }, { "highcut", 8500.0f } } },
                { SubProcessor::typeId,        { { "mode", 0.0f }, { "octave", -1.0f }, { "level", -12.0f },
                                                 { "drive", 45.0f }, { "tone", 110.0f }, { "punch", 4.0f },
                                                 { "decay", 400.0f }, { "threshold", -52.0f } }, true },
                { ChaosProcessor::typeId,      { { "fuzz", 35.0f }, { "bits", 7.0f }, { "rate", 5.0f },
                                                 { "ring", 160.0f }, { "ringMix", 30.0f }, { "gate", -40.0f },
                                                 { "level", -28.0f } }, true } },
              { { "level", -2.0f }, { "threshold", -16.0f }, { "ratio", 3.0f }, { "attack", 15.0f }, { "release", 120.0f }, { "makeup", 3.0f } },
              { { "level", -1.0f } } },

            // Thall: djent-клац + октава вниз под гитарой
            { "Thall", "Top Picks",
              { { NoiseGateProcessor::typeId,  { { "threshold", -46.0f }, { "attack", 0.5f }, { "hold", 5.0f }, { "release", 15.0f } } },
                { OverdriveProcessor::typeId,  { { "drive", 0.0f }, { "tone", 90.0f }, { "level", 3.0f } } },
                { DistortionProcessor::typeId, { { "gain", 41.0f }, { "tight", 200.0f }, { "bass", 2.0f },
                                                 { "mid", -3.0f }, { "treble", 4.0f }, { "presence", 5.0f },
                                                 { "level", -13.0f } } },
                { PitchProcessor::typeId,      { { "shift", -12.0f }, { "mode", 0.0f }, { "mix", 40.0f }, { "tone", 2500.0f } } },
                { CabinetProcessor::typeId,    {} },
                { EqProcessor::typeId,         { { "lowcut", 60.0f }, { "lowFreq", 150.0f }, { "lowGain", -1.0f },
                                                 { "mid1Freq", 500.0f }, { "mid1Gain", -4.0f }, { "mid1Q", 1.5f },
                                                 { "mid2Freq", 1600.0f }, { "mid2Gain", 4.0f }, { "mid2Q", 1.2f },
                                                 { "highFreq", 4500.0f }, { "highGain", 3.0f }, { "highcut", 12000.0f } } } },
              { { "level", -4.0f } } },

            // Соло на стадионе: середина, ping-pong и зал
            { "Arena Lead", "Top Picks",
              { { NoiseGateProcessor::typeId,  { { "threshold", -64.0f }, { "hold", 60.0f }, { "release", 200.0f } } },
                { CompressorProcessor::typeId, { { "threshold", -28.0f }, { "ratio", 3.0f }, { "attack", 15.0f }, { "release", 160.0f }, { "makeup", 4.0f } } },
                { OverdriveProcessor::typeId,  { { "drive", 6.0f }, { "tone", 60.0f }, { "level", 0.0f } } },
                { DistortionProcessor::typeId, { { "gain", 47.0f }, { "tight", 100.0f }, { "bass", 0.0f },
                                                 { "mid", 3.0f }, { "treble", 2.0f }, { "presence", 2.0f },
                                                 { "level", -14.9f }, { "power", 25.0f }, { "sag", 20.0f } } },
                { HarmonizerProcessor::typeId, { { EffectBase::enabledParameterId, 0.0f }, { "key", 4.0f }, { "scale", 1.0f }, { "voice1", 6.0f }, { "mix", 65.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { CabinetProcessor::typeId,    {} },
                { EqProcessor::typeId,         { { "lowcut", 100.0f }, { "mid1Freq", 800.0f }, { "mid1Gain", 4.0f },
                                                 { "mid1Q", 0.8f }, { "mid2Freq", 2500.0f }, { "mid2Gain", 2.0f },
                                                 { "highcut", 8000.0f } } },
                { DelayProcessor::typeId,      { { "mode", 2.0f }, { "time", 450.0f }, { "feedback", 40.0f },
                                                 { "mix", 24.0f }, { "mod", 15.0f }, { "duck", 10.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 2.0f }, { "decay", 4.0f }, { "predelay", 40.0f },
                                                 { "mix", 22.0f }, { "duck", 6.0f } } } },
              { { "level", -4.5f } },
              { { "level", -5.0f } } },

            // ===== Live Scenes =================================================
            // v0.7: одна цепочка - 4 части песни во вкладках сцен (переключение без щелчков)

            // Метал-песня целиком: куплет, припев шире, соло с дилеем, чистый проигрыш
            { "Metal Song: 4 Parts", "Live Scenes",
              { fx(GATE, { { "threshold", -55.0f }, { "hold", 40.0f }, { "release", 60.0f } },
                   { {}, { { "threshold", -62.0f }, { "release", 150.0f } }, { { "threshold", -70.0f }, { "release", 200.0f } } }),
                fx(OD,   { { "drive", 3.0f }, { "tone", 70.0f }, { "level", 0.0f } }, { {}, { { "drive", 6.0f } }, { { ON, 0.0f } } }),
                fx(DIST, { { "model", 0.0f }, { "gain", 40.0f }, { "tight", 150.0f }, { "bass", 3.0f }, { "mid", -5.0f },
                           { "treble", 2.0f }, { "presence", 3.0f }, { "level", -14.0f } },
                   { { { "gain", 44.0f }, { "mid", -3.0f } },
                     { { "gain", 46.0f }, { "mid", 2.0f }, { "tight", 110.0f }, { "level", -15.0f } },
                     { { ON, 0.0f } } }),
                fx(CAB,  {}, { {}, {}, { { "level", 7.5f } } }),
                fx(MOD,  { { ON, 0.0f }, { "mode", 0.0f }, { "rate", 0.7f }, { "depth", 45.0f }, { "mix", 40.0f } },
                   { {}, {}, { { ON, 1.0f } } }),
                fx(DLY,  { { ON, 0.0f }, { "mode", 1.0f }, { "time", 420.0f }, { "feedback", 30.0f }, { "mix", 16.0f }, { "duck", 10.0f } },
                   { { { ON, 1.0f }, { "mode", 2.0f }, { "mix", 10.0f } }, { { ON, 1.0f } },
                     { { ON, 1.0f }, { "mix", 22.0f }, { "feedback", 35.0f } } }),
                fx(REV,  { { "mode", 0.0f }, { "decay", 0.8f }, { "mix", 8.0f } },
                   { { { "mode", 2.0f }, { "decay", 2.5f }, { "mix", 14.0f } }, { { "mode", 1.0f }, { "decay", 2.0f }, { "mix", 16.0f } },
                     { { "mode", 2.0f }, { "decay", 4.0f }, { "mix", 30.0f } } }) },
              { { "level", -3.0f } }, { { "level", -3.5f } }, { { { "level", -3.0f } }, { { "level", 2.5f } } },
              {}, { "Verse", "Chorus", "Solo", "Clean Break" } },

            // Студийный wet/dry: сухой усилитель в A, 100% мокрые дилей и зал в B, баланс - в Merge
            { "Wet / Dry Studio", "Live Scenes",
              { fx(GATE, { { "threshold", -55.0f }, { "hold", 40.0f }, { "release", 80.0f } }),
                fx(OD,   { { "drive", 3.0f }, { "tone", 70.0f }, { "level", 0.0f } }),
                fx(DIST, { { "gain", 40.0f }, { "tight", 140.0f }, { "bass", 3.0f }, { "mid", -4.0f }, { "presence", 3.0f }, { "level", -14.0f } },
                   { { { "gain", 46.0f }, { "mid", 1.0f }, { "level", -15.0f } }, { { "gain", 30.0f }, { "level", -12.0f } } }),
                fx(CAB,  {}),
                fx(EQ,   { { "lowcut", 80.0f }, { "highcut", 9000.0f } }),
                onB(fx(DLY, { { "mode", 1.0f }, { "time", 380.0f }, { "feedback", 35.0f }, { "mix", 100.0f }, { "mod", 15.0f }, { "lowcut", 200.0f } },
                       { { { "feedback", 40.0f } }, { { "feedback", 55.0f }, { "time", 520.0f } } })),
                onB(fx(REV, { { "mode", 2.0f }, { "decay", 3.0f }, { "mix", 100.0f }, { "lowcut", 250.0f } },
                       { {}, { { "decay", 7.0f } } })) },
              { { "level", -3.5f } }, { { "level", -3.5f } }, { { { "level", -4.0f } }, { { "level", -3.0f } } },
              ySplit({ { "levelB", -14.0f } },
                     { { { "levelB", -8.0f } }, { { "levelB", -3.0f }, { "levelA", -3.0f } }, { { "onB", 0.0f } } }),
              { "Rhythm", "Lead", "Ambient", "Dry" } },

            // Два усилителя в стерео: современный слева, британский справа
            { "Stereo Dual Amp", "Live Scenes",
              { fx(GATE, { { "threshold", -55.0f }, { "hold", 40.0f }, { "release", 60.0f } }),
                fx(OD,   { { "drive", 3.0f }, { "tone", 70.0f }, { "level", 0.0f } }),
                onA(fx(DIST, { { "model", 0.0f }, { "gain", 40.0f }, { "tight", 150.0f }, { "mid", -5.0f }, { "presence", 3.0f }, { "level", -14.0f } },
                           { { { "gain", 46.0f }, { "mid", 0.0f } } })),
                onA(fx(CAB,  { { "model", 1.0f } })),
                onB(fx(DIST, { { "model", 2.0f }, { "gain", 34.0f }, { "tight", 120.0f }, { "mid", 2.0f }, { "level", -13.0f } },
                           { { { "gain", 40.0f } } })),
                onB(fx(CAB,  { { "model", 2.0f } })),
                onPost(fx(DLY, { { ON, 0.0f }, { "mode", 2.0f }, { "time", 400.0f }, { "feedback", 30.0f }, { "mix", 15.0f } }, { { { ON, 1.0f } } })),
                onPost(fx(REV, { { "mode", 0.0f }, { "decay", 0.9f }, { "mix", 10.0f } })) },
              { { "level", -1.5f } }, { { "level", -1.5f } }, { { { "level", -4.0f } } },
              ySplit({ { "levelA", -3.0f }, { "levelB", -3.0f }, { "panA", -100.0f }, { "panB", 100.0f } },
                     { {}, { { "panA", 0.0f }, { "panB", 0.0f } } }),
              { "Wide", "Lead", "Mono" } },

            // Кроссовер для низких строев: низ чистый и плотный, верх - на перегрузе. Гул не "плывёт"
            { "Tight Lows Crossover", "Live Scenes",
              { fx(GATE, { { "threshold", -52.0f }, { "hold", 20.0f }, { "release", 40.0f } }),
                onA(fx(OD,   { { "drive", 3.0f }, { "tone", 70.0f }, { "level", 0.0f } })),
                onA(fx(DIST, { { "model", 4.0f }, { "gain", 44.0f }, { "tight", 120.0f }, { "mid", -3.0f }, { "presence", 3.0f }, { "level", -14.0f } },
                           { {}, { { "gain", 48.0f }, { "mid", 3.0f }, { "level", -15.0f } } })),
                onA(fx(CAB,  { { "model", 1.0f } })),
                onB(fx(COMP, { { "threshold", -30.0f }, { "ratio", 4.0f }, { "attack", 10.0f }, { "makeup", 6.0f } })),
                onB(fx(CAB,  { { "model", 1.0f } })),
                onPost(fx(DLY, { { ON, 0.0f }, { "time", 380.0f }, { "feedback", 30.0f }, { "mix", 15.0f } }, { {}, { { ON, 1.0f } } })) },
              { { "level", -0.5f } }, { { "level", -0.5f } }, { { { "level", 0.0f } } },
              crossover(220.0f, { { "levelB", -6.0f } }, { { { "levelB", -2.0f } }, { { "levelB", -9.0f } } }),
              { "Tight", "Heavy", "Lead" } },

            // Чистые нарастания для эмбиента и worship: октава сверху, лёгкий драйв, бесконечный пэд
            { "Ambient Clean Swells", "Live Scenes",
              { fx(COMP, { { "threshold", -30.0f }, { "ratio", 3.0f }, { "attack", 20.0f }, { "makeup", 6.0f } }),
                fx(OD,   { { ON, 0.0f }, { "drive", 14.0f }, { "tone", 55.0f }, { "level", -4.0f } }, { {}, { { ON, 1.0f } } }),
                fx(CAB,  { { "model", 3.0f }, { "level", 6.0f } }, { {}, { { "level", 1.0f } } }),
                fx(HARM, { { ON, 0.0f }, { "voice1", 10.0f }, { "voice2", 0.0f }, { "mix", 35.0f } }, { { { ON, 1.0f } } }),
                fx(MOD,  { { "mode", 0.0f }, { "rate", 0.6f }, { "depth", 40.0f }, { "mix", 35.0f } }),
                fx(DLY,  { { "mode", 0.0f }, { "time", 450.0f }, { "feedback", 40.0f }, { "mix", 25.0f }, { "mod", 20.0f } }),
                fx(REV,  { { "mode", 2.0f }, { "decay", 4.0f }, { "mix", 30.0f } }, { {}, {}, { { "decay", 12.0f }, { "mix", 55.0f } } }) },
              { { "level", 3.5f } }, { { "level", 3.0f } }, { { { "level", 1.5f } }, { { "level", 3.5f } } },
              {}, { "Clean", "Shimmer", "Drive", "Pad" } },

            // Блюз-вечер: британский кранч, соло с лентой, почти чистый и рокабилли-слэпбэк
            { "Blues Night", "Live Scenes",
              { fx(COMP, { { "threshold", -24.0f }, { "ratio", 2.5f }, { "attack", 15.0f }, { "makeup", 3.0f } }),
                fx(DIST, { { "model", 2.0f }, { "gain", 20.0f }, { "tight", 80.0f }, { "bass", 2.0f }, { "mid", 3.0f },
                           { "treble", 1.0f }, { "presence", 1.0f }, { "level", -8.0f } },
                   { { { "gain", 30.0f }, { "mid", 5.0f }, { "level", -9.0f } }, { { "gain", 8.0f }, { "level", -4.0f } },
                     { { "gain", 22.0f } } }),
                fx(CAB,  { { "model", 3.0f } }),
                fx(DLY,  { { ON, 0.0f }, { "mode", 1.0f }, { "time", 380.0f }, { "feedback", 25.0f }, { "mix", 15.0f } },
                   { { { ON, 1.0f } }, {}, { { ON, 1.0f }, { "time", 110.0f }, { "feedback", 10.0f }, { "mix", 25.0f } } }),
                fx(REV,  { { "mode", 1.0f }, { "decay", 1.5f }, { "mix", 14.0f } }, { {}, {}, { { "mode", 0.0f }, { "mix", 10.0f } } }) },
              { { "level", -2.5f } }, { { "level", -4.0f } }, { { { "level", 1.0f } }, { { "level", -3.0f } } },
              {}, { "Rhythm", "Lead", "Edge", "Slapback" } },

            // Djent: сухой чаг, кристальный чистый, лид и эмбиент-лид
            { "Djent Chug & Clean", "Live Scenes",
              { fx(GATE, { { "threshold", -50.0f }, { "hold", 15.0f }, { "release", 30.0f } },
                   { { { "threshold", -70.0f }, { "release", 200.0f } }, {}, { { "threshold", -62.0f }, { "release", 150.0f } } }),
                fx(OD,   { { "drive", 0.0f }, { "tone", 80.0f }, { "level", 0.0f } }),
                fx(DIST, { { "model", 4.0f }, { "gain", 42.0f }, { "tight", 180.0f }, { "bass", 2.0f }, { "mid", -2.0f }, { "level", -14.0f } },
                   { { { ON, 0.0f } }, { { "gain", 46.0f }, { "mid", 2.0f } }, { { "gain", 30.0f }, { "level", -12.0f } } }),
                fx(CAB,  { { "model", 1.0f } }, { { { "level", 7.5f } } }),
                fx(EQ,   { { "lowcut", 70.0f }, { "mid1Freq", 500.0f }, { "mid1Gain", -3.0f } }),
                fx(MOD,  { { ON, 0.0f }, { "mode", 0.0f }, { "rate", 0.8f }, { "depth", 35.0f }, { "mix", 35.0f } }, { { { ON, 1.0f } } }),
                fx(DLY,  { { ON, 0.0f }, { "mode", 2.0f }, { "time", 375.0f }, { "feedback", 30.0f }, { "mix", 18.0f } },
                   { {}, { { ON, 1.0f } }, { { ON, 1.0f }, { "feedback", 50.0f }, { "mix", 30.0f } } }),
                fx(REV,  { { "mode", 0.0f }, { "decay", 0.6f }, { "mix", 6.0f } },
                   { { { "mode", 2.0f }, { "decay", 3.0f }, { "mix", 25.0f } }, {}, { { "mode", 2.0f }, { "decay", 6.0f }, { "mix", 40.0f } } }) },
              { { "level", -4.0f } }, { { "level", 3.5f } }, { { { "level", -3.5f } }, { { "level", -3.0f } } },
              {}, { "Chug", "Clean", "Lead", "Ambient" } },

            // Doom (Mick Gordon) на сцену: 808 подключается вкладкой, лид и гудящий дрон
            { "Doom Live Set", "Live Scenes",
              { fx(GATE, { { "threshold", -55.0f }, { "hold", 40.0f }, { "release", 60.0f } }, { {}, {}, { { "threshold", -62.0f }, { "release", 150.0f } } }),
                fx(OD,   { { "drive", 3.0f }, { "tone", 70.0f }, { "level", 0.0f } }),
                fx(DIST, { { "gain", 42.0f }, { "tight", 160.0f }, { "bass", 2.0f }, { "mid", -5.0f }, { "treble", 2.0f },
                           { "presence", 3.0f }, { "level", -14.0f } },
                   { {}, { { "gain", 46.0f }, { "mid", 2.0f }, { "tight", 110.0f }, { "level", -15.0f } }, { { "gain", 48.0f } } }),
                fx(CAB,  {}),
                fx(EQ,   { { "lowcut", 60.0f }, { "lowFreq", 110.0f }, { "lowGain", 1.0f }, { "mid1Freq", 300.0f }, { "mid1Gain", -3.0f },
                           { "mid2Freq", 1800.0f }, { "mid2Gain", 2.5f }, { "highcut", 8500.0f } }),
                onB(fx(SUB, { { ON, 0.0f }, { "mode", 0.0f }, { "octave", -1.0f }, { "level", -8.0f }, { "drive", 40.0f }, { "tone", 110.0f },
                              { "punch", 4.0f }, { "decay", 450.0f }, { "threshold", -52.0f } },
                       { { { ON, 1.0f } }, {}, { { ON, 1.0f }, { "decay", 1200.0f }, { "level", -10.0f } } })),
                onPost(fx(DLY, { { ON, 0.0f }, { "mode", 1.0f }, { "time", 420.0f }, { "feedback", 32.0f }, { "mix", 18.0f } },
                              { {}, { { ON, 1.0f } } })),
                onPost(fx(REV, { { ON, 0.0f }, { "mode", 2.0f }, { "decay", 3.0f }, { "mix", 16.0f } },
                              { {}, { { ON, 1.0f } }, { { ON, 1.0f }, { "decay", 9.0f }, { "mix", 35.0f } } })) },
              { { "level", -4.0f } }, { { "level", -2.0f } }, { { { "level", -3.5f } }, { { "level", -3.0f } } },
              ySplit({}, {}, true),
              { "Riff", "Riff + 808", "Lead", "Drone" } },

            // Ню-метал песня: мягкий куплет, тяжёлый припев, бридж на кварту ниже, визг октавой
            { "Nu-Metal Song", "Live Scenes",
              { fx(GATE,  { { "threshold", -55.0f }, { "hold", 30.0f }, { "release", 50.0f } }),
                fx(PITCH, { { ON, 0.0f }, { "shift", -5.0f }, { "mix", 100.0f }, { "tone", 6000.0f } },
                    { {}, { { ON, 1.0f } }, { { ON, 1.0f }, { "shift", 12.0f }, { "mix", 60.0f } } }),
                fx(DIST,  { { "model", 1.0f }, { "gain", 30.0f }, { "tight", 120.0f }, { "bass", 4.0f }, { "mid", -6.0f }, { "treble", 2.0f }, { "level", -12.0f } },
                    { { { "gain", 44.0f }, { "level", -14.0f } }, { { "gain", 46.0f }, { "level", -14.5f } }, { { "gain", 44.0f }, { "mid", 0.0f }, { "level", -14.0f } } }),
                fx(CAB,   {}),
                fx(MOD,   { { "mode", 2.0f }, { "rate", 0.5f }, { "depth", 40.0f }, { "mix", 30.0f } }, { { { ON, 0.0f } }, { { ON, 0.0f } }, { { ON, 0.0f } } }),
                fx(REV,   { { "mode", 0.0f }, { "decay", 1.0f }, { "mix", 10.0f } }) },
              { { "level", -1.5f } }, { { "level", -3.0f } }, { { { "level", -2.5f } }, { { "level", -4.0f } } },
              {}, { "Verse", "Chorus", "Bridge Drop", "Squeal" } },

            // Поп-панк: плотный американский кранч, припев жирнее, короткий лид
            { "Pop-Punk Power", "Live Scenes",
              { fx(GATE, { { "threshold", -58.0f }, { "hold", 30.0f }, { "release", 60.0f } }),
                fx(OD,   { { "drive", 4.0f }, { "tone", 65.0f }, { "level", 0.0f } }),
                fx(DIST, { { "model", 1.0f }, { "gain", 30.0f }, { "tight", 100.0f }, { "bass", 2.0f }, { "mid", 2.0f }, { "treble", 3.0f }, { "level", -11.0f } },
                   { { { "gain", 36.0f }, { "level", -12.0f } }, { { "gain", 38.0f }, { "mid", 5.0f }, { "level", -12.5f } } }),
                fx(CAB,  { { "model", 2.0f } }),
                fx(DLY,  { { ON, 0.0f }, { "time", 300.0f }, { "feedback", 20.0f }, { "mix", 12.0f } }, { {}, { { ON, 1.0f } } }),
                fx(REV,  { { "mode", 0.0f }, { "decay", 0.7f }, { "mix", 8.0f } }) },
              { { "level", -3.0f } }, { { "level", -3.0f } }, { { { "level", -3.0f } } },
              {}, { "Verse", "Chorus", "Lead" } },

            // Чистый ритм под "акустику": блеск, тремоло и комната
            { "Strummer", "Live Scenes",
              { fx(COMP, { { "threshold", -30.0f }, { "ratio", 4.0f }, { "attack", 5.0f }, { "makeup", 8.0f } }),
                fx(CAB,  { { "model", 4.0f }, { "level", 6.0f } }),
                fx(EQ,   { { "lowcut", 100.0f }, { "mid1Freq", 400.0f }, { "mid1Gain", -4.0f }, { "highFreq", 5000.0f }, { "highGain", 4.0f } },
                   { { { "highGain", 7.0f }, { "highFreq", 7000.0f } } }),
                fx(MOD,  { { ON, 0.0f }, { "mode", 3.0f }, { "rate", 5.0f }, { "depth", 50.0f }, { "mix", 100.0f } }, { {}, { { ON, 1.0f } } }),
                fx(REV,  { { "mode", 0.0f }, { "decay", 0.9f }, { "mix", 12.0f } },
                   { { { "mode", 1.0f }, { "decay", 1.8f }, { "mix", 18.0f } }, {}, { { "decay", 1.6f }, { "size", 80.0f }, { "mix", 28.0f } } }) },
              { { "level", 4.0f } }, { { "level", 4.5f } }, { { { "level", 7.0f } }, { { "level", 4.5f } } },
              {}, { "Strum", "Sparkle", "Tremolo", "Room" } },

            // Арена 80-х: кранч, лид с хорусом и дилеем, чистый хорус и баллада
            { "80s Arena", "Live Scenes",
              { fx(GATE, { { "threshold", -60.0f }, { "release", 120.0f } }),
                fx(COMP, { { "threshold", -26.0f }, { "ratio", 3.0f }, { "makeup", 4.0f } }),
                fx(DIST, { { "model", 2.0f }, { "gain", 32.0f }, { "tight", 90.0f }, { "mid", 3.0f }, { "treble", 3.0f }, { "presence", 4.0f }, { "level", -11.0f } },
                   { { { "gain", 40.0f }, { "mid", 5.0f }, { "level", -12.0f } }, { { ON, 0.0f } }, { { "gain", 26.0f }, { "level", -10.0f } } }),
                fx(CAB,  { { "model", 2.0f } }, { {}, { { "level", 7.0f } } }),
                fx(MOD,  { { ON, 0.0f }, { "mode", 0.0f }, { "rate", 0.9f }, { "depth", 50.0f }, { "mix", 40.0f } },
                   { { { ON, 1.0f }, { "mix", 25.0f } }, { { ON, 1.0f } }, { { ON, 1.0f } } }),
                fx(DLY,  { { ON, 0.0f }, { "mode", 2.0f }, { "time", 450.0f }, { "feedback", 35.0f }, { "mix", 20.0f } },
                   { { { ON, 1.0f } }, { { ON, 1.0f }, { "mix", 15.0f } }, { { ON, 1.0f }, { "time", 600.0f }, { "mix", 28.0f } } }),
                fx(REV,  { { "mode", 2.0f }, { "decay", 2.0f }, { "mix", 14.0f } }, { {}, {}, { { "decay", 4.5f }, { "mix", 30.0f } } }) },
              { { "level", -4.0f } }, { { "level", -4.0f } }, { { { "level", 4.0f } }, { { "level", -2.5f } } },
              {}, { "Rhythm", "Lead", "Clean Chorus", "Ballad" } },

            // Фанк: автовау, чистый компрессор, фейзер и кранч
            { "Funk Machine", "Live Scenes",
              { fx(COMP, { { "threshold", -32.0f }, { "ratio", 6.0f }, { "attack", 3.0f }, { "release", 100.0f }, { "makeup", 9.0f } }),
                fx(WAH,  { { "mode", 1.0f }, { "sens", -40.0f }, { "q", 7.0f } }, { { { ON, 0.0f } }, { { ON, 0.0f } }, { { "q", 5.0f } } }),
                fx(OD,   { { ON, 0.0f }, { "drive", 16.0f }, { "tone", 60.0f }, { "level", -5.0f } }, { {}, {}, { { ON, 1.0f } } }),
                fx(CAB,  { { "model", 4.0f }, { "level", 6.0f } }, { {}, {}, { { "level", 1.0f } } }),
                fx(MOD,  { { ON, 0.0f }, { "mode", 2.0f }, { "rate", 0.6f }, { "depth", 60.0f }, { "feedback", 30.0f }, { "mix", 50.0f } },
                   { {}, { { ON, 1.0f } } }),
                fx(REV,  { { "mode", 0.0f }, { "decay", 0.7f }, { "mix", 10.0f } }) },
              { { "level", 7.0f } }, { { "level", 4.5f } }, { { { "level", 7.0f } }, { { "level", 2.5f } } },
              {}, { "Auto-Wah", "Clean", "Phaser", "Crunch" } },

            // Нью-йоркская (параллельная) компрессия: сжатая копия подмешана к живой - атака и плотность
            { "NY Compression", "Live Scenes",
              { onB(fx(COMP, { { "threshold", -45.0f }, { "ratio", 10.0f }, { "attack", 1.0f }, { "release", 80.0f }, { "makeup", 18.0f } })),
                onPost(fx(OD,  { { ON, 0.0f }, { "drive", 18.0f }, { "tone", 60.0f }, { "level", -6.0f } }, { { { ON, 1.0f } } })),
                onPost(fx(CAB, { { "model", 3.0f }, { "level", 6.0f } }, { { { "level", 1.0f } } })),
                onPost(fx(REV, { { "mode", 1.0f }, { "decay", 1.4f }, { "mix", 14.0f } })) },
              { { "level", 2.0f } }, { { "level", -0.5f } }, {},
              ySplit({ { "levelB", -8.0f } }),
              { "Clean", "Crunch" } },

            // Студийный дабл: копия на 18 мс в другой канал - "две гитары" из одной
            { "Studio Double", "Live Scenes",
              { fx(GATE, { { "threshold", -55.0f }, { "hold", 40.0f }, { "release", 60.0f } }),
                fx(OD,   { { "drive", 3.0f }, { "tone", 70.0f }, { "level", 0.0f } }),
                fx(DIST, { { "gain", 40.0f }, { "tight", 150.0f }, { "mid", -4.0f }, { "presence", 3.0f }, { "level", -14.0f } },
                   { { { "gain", 46.0f }, { "mid", 1.0f }, { "level", -15.0f } } }),
                fx(CAB,  {}),
                onB(fx(DLY, { { "mode", 0.0f }, { "time", 18.0f }, { "feedback", 0.0f }, { "mix", 100.0f }, { "tone", 7000.0f }, { "lowcut", 80.0f } })),
                onPost(fx(DLY, { { ON, 0.0f }, { "mode", 1.0f }, { "time", 420.0f }, { "feedback", 30.0f }, { "mix", 15.0f } }, { { { ON, 1.0f } } })) },
              { { "level", -2.0f } }, { { "level", -1.5f } }, { { { "level", -3.0f } } },
              ySplit({ { "levelA", -3.0f }, { "levelB", -3.0f }, { "panA", -100.0f }, { "panB", 100.0f } },
                     { {}, { { "onB", 0.0f }, { "panA", 0.0f }, { "levelA", 0.0f } } }),
              { "Double", "Lead", "Single" } },

            // ===== Split Lab ===================================================
            // v0.7: эксперименты с маршрутом - ветки, кроссовер, стерео и сцены как "ручка безумия"

            // Ручка интенсивности: каждая сцена подмешивает больше хаоса и саба
            { "Intensity Dial", "Split Lab",
              { fx(GATE, { { "threshold", -55.0f }, { "hold", 30.0f }, { "release", 60.0f } }),
                fx(DIST, { { "gain", 30.0f }, { "tight", 140.0f }, { "mid", -3.0f }, { "level", -12.0f } },
                   { { { "gain", 38.0f }, { "level", -13.0f } }, { { "gain", 44.0f }, { "level", -14.0f } }, { { "gain", 50.0f }, { "level", -15.0f } } }),
                fx(CAB,  {}),
                onB(fx(CHAOS, { { "fuzz", 30.0f }, { "bits", 10.0f }, { "rate", 3.0f }, { "ring", 120.0f }, { "ringMix", 10.0f }, { "level", -22.0f } },
                         { { { "bits", 8.0f }, { "ringMix", 25.0f } }, { { "bits", 6.0f }, { "rate", 8.0f }, { "ringMix", 45.0f } },
                           { { "fuzz", 50.0f }, { "bits", 4.0f }, { "rate", 16.0f }, { "ring", 330.0f }, { "ringMix", 70.0f } } })),
                onB(fx(SUB, { { ON, 0.0f }, { "mode", 2.0f }, { "octave", -1.0f }, { "level", -10.0f }, { "drive", 60.0f } },
                       { {}, { { ON, 1.0f } }, { { ON, 1.0f }, { "octave", -2.0f }, { "level", -8.0f }, { "drive", 90.0f } } })),
                onPost(fx(REV, { { "mode", 0.0f }, { "decay", 1.0f }, { "mix", 10.0f } })) },
              { { "level", -3.0f } }, { { "level", -3.5f } }, { { { "level", -3.5f } }, { { "level", -2.0f } } },
              ySplit({ { "levelB", -24.0f } }, { { { "levelB", -16.0f } }, { { "levelB", -10.0f } }, { { "levelB", -5.0f } } }, true),
              { "1: Grit", "2: Burn", "3: Melt", "4: Annihilate" } },

            // Левое и правое полушарие: фузз слева, чистая гармония с пинг-понгом справа. Сцены меняют их местами
            { "Left Brain Right Brain", "Split Lab",
              { fx(GATE, { { "threshold", -58.0f }, { "hold", 30.0f }, { "release", 100.0f } }),
                onA(fx(DIST, { { "model", 3.0f }, { "gain", 46.0f }, { "tight", 60.0f }, { "bass", 4.0f }, { "level", -15.0f } })),
                onA(fx(CAB,  { { "model", 2.0f } })),
                onB(fx(HARM, { { "key", 4.0f }, { "scale", 1.0f }, { "voice1", 8.0f }, { "voice2", 10.0f }, { "mix", 60.0f } })),
                onB(fx(CAB,  { { "model", 3.0f }, { "level", 6.0f } })),
                onB(fx(DLY,  { { "mode", 2.0f }, { "time", 375.0f }, { "feedback", 45.0f }, { "mix", 35.0f } })) },
              { { "level", 2.0f } }, { { "level", 2.0f } }, { { { "level", 1.5f } } },
              ySplit({ { "panA", -80.0f }, { "panB", 80.0f }, { "levelA", -2.0f } },
                     { { { "panA", 80.0f }, { "panB", -80.0f } }, { { "panA", 0.0f }, { "panB", 0.0f }, { "levelA", -4.0f }, { "levelB", -3.0f } } }),
              { "Split Mind", "Swap", "Merge" } },

            // Собор глитчей: сухой усилитель, а в ветке B заикание / глитч / заморозка тонет в зале
            { "Glitch Cathedral", "Split Lab",
              { fx(GATE, { { "threshold", -55.0f }, { "hold", 30.0f }, { "release", 60.0f } }),
                fx(OD,   { { "drive", 3.0f }, { "tone", 70.0f }, { "level", 0.0f } }),
                fx(DIST, { { "gain", 40.0f }, { "tight", 150.0f }, { "mid", -4.0f }, { "level", -14.0f } }),
                fx(CAB,  {}),
                onB(fx(GLITCH, { { "mode", 0.0f }, { "bpm", 120.0f }, { "division", 4.0f }, { "chaos", 40.0f }, { "mix", 100.0f } },
                          { { { "mode", 1.0f }, { "chaos", 70.0f } }, { { "mode", 2.0f }, { "fade", 1500.0f } },
                            { { "mode", 1.0f }, { "chaos", 100.0f }, { "ramp", 60.0f }, { "division", 6.0f } } })),
                onB(fx(REV, { { "mode", 2.0f }, { "decay", 6.0f }, { "mix", 100.0f }, { "lowcut", 250.0f } },
                       { {}, { { "decay", 12.0f } } })) },
              { { "level", -4.5f } }, { { "level", -3.5f } }, { { { "level", -4.5f } }, { { "level", -2.5f } } },
              ySplit({ { "levelB", -8.0f } }, { {}, { { "levelB", -5.0f } }, { { "levelB", -2.0f }, { "levelA", -8.0f } } }),
              { "Stutter", "Glitch", "Freeze", "Collapse" } },

            // Стена шиммера: октава вверх уходит в 100% мокрый зал, сухая гитара остаётся чёткой
            { "Shimmer Wall", "Split Lab",
              { fx(COMP, { { "threshold", -28.0f }, { "ratio", 3.0f }, { "makeup", 5.0f } }),
                fx(OD,   { { "drive", 10.0f }, { "tone", 55.0f }, { "level", -3.0f } }),
                fx(CAB,  { { "model", 3.0f }, { "level", 5.0f } }),
                onA(fx(REV,  { { "mode", 1.0f }, { "decay", 1.2f }, { "mix", 15.0f } })),
                onB(fx(PITCH, { { "shift", 12.0f }, { "mix", 100.0f }, { "tone", 6000.0f } }, { {}, { { "shift", 24.0f }, { "tone", 8000.0f } } })),
                onB(fx(REV,   { { "mode", 2.0f }, { "decay", 10.0f }, { "mix", 100.0f }, { "lowcut", 300.0f }, { "mod", 60.0f } },
                         { {}, {}, { { "decay", 20.0f } } })) },
              { { "level", 0.5f } }, { { "level", 0.5f } }, { { { "level", 0.5f } }, { { "level", 0.5f } } },
              ySplit({ { "levelB", -10.0f } }, { { { "levelB", -6.0f } }, { { "levelB", -8.0f } }, { { "levelB", -3.0f }, { "levelA", -4.0f } } }),
              { "Shimmer", "Octave Sky", "Two Octaves", "Frozen" } },

            // Гитара-бас-синт: ниже 150 Гц - квадратный саб, выше - фузз. Третья сцена качает LFO-вау
            { "Bass Synth Split", "Split Lab",
              { fx(GATE, { { "threshold", -55.0f }, { "hold", 30.0f }, { "release", 50.0f } }),
                onA(fx(WAH,  { { ON, 0.0f }, { "mode", 2.0f }, { "rate", 2.0f }, { "q", 9.0f } }, { {}, { { ON, 1.0f } } })),
                onA(fx(DIST, { { "model", 3.0f }, { "gain", 50.0f }, { "tight", 200.0f }, { "level", -16.0f } })),
                onA(fx(CAB,  { { "model", 1.0f } })),
                onB(fx(SUB,  { { "mode", 1.0f }, { "octave", -1.0f }, { "level", -6.0f }, { "drive", 50.0f }, { "tone", 200.0f }, { "glide", 30.0f } },
                        { { { "mode", 2.0f }, { "drive", 90.0f } }, { { "glide", 80.0f } } })) },
              { { "level", 0.5f } }, { { "level", 1.0f } }, { { { "level", 1.0f } } },
              RouteSpec { true, true, { { "mode", 1.0f }, { "freq", 150.0f } }, {} },
              { "Synth Bass", "Fuzz Bass", "Wobble" } },

            // Космическая станция: лента с модуляцией и флэнджер в мокрой ветке, чёрная дыра на 20 секунд
            { "Space Station Echo", "Split Lab",
              { fx(GATE, { { "threshold", -58.0f }, { "hold", 30.0f }, { "release", 100.0f } }),
                fx(OD,   { { "drive", 3.0f }, { "tone", 70.0f }, { "level", 0.0f } }),
                fx(DIST, { { "gain", 36.0f }, { "tight", 130.0f }, { "level", -13.0f } }),
                fx(CAB,  {}),
                onB(fx(DLY, { { "mode", 1.0f }, { "time", 520.0f }, { "feedback", 60.0f }, { "mix", 100.0f }, { "mod", 40.0f } },
                       { { { "feedback", 85.0f } }, { { "feedback", 70.0f }, { "time", 760.0f } } })),
                onB(fx(MOD, { { "mode", 1.0f }, { "rate", 0.15f }, { "depth", 70.0f }, { "feedback", 40.0f }, { "mix", 50.0f } })),
                onB(fx(REV, { { "mode", 2.0f }, { "decay", 5.0f }, { "mix", 60.0f } }, { {}, { { "decay", 20.0f }, { "mix", 100.0f } } })) },
              { { "level", -4.0f } }, { { "level", -4.5f } }, { { { "level", -4.5f } } },
              ySplit({ { "levelB", -9.0f } }, { { { "levelB", -6.0f } }, { { "levelB", -4.0f } } }),
              { "Orbit", "Re-entry", "Black Hole" } },

            // Две гитары в гармонии: ритм слева, справа - та же партия терцией, квинтой или октавой выше
            { "Twin Harmony", "Split Lab",
              { fx(GATE, { { "threshold", -60.0f }, { "hold", 30.0f }, { "release", 120.0f } }),
                fx(OD,   { { "drive", 4.0f }, { "tone", 65.0f }, { "level", 0.0f } }),
                onA(fx(DIST, { { "model", 0.0f }, { "gain", 42.0f }, { "tight", 130.0f }, { "mid", 0.0f }, { "level", -14.0f } })),
                onA(fx(CAB,  { { "model", 1.0f } })),
                onB(fx(HARM, { { ON, 0.0f }, { "key", 4.0f }, { "scale", 1.0f }, { "voice1", 6.0f }, { "mix", 100.0f } },
                        { { { ON, 1.0f } }, { { ON, 1.0f }, { "voice1", 8.0f } }, { { ON, 1.0f }, { "voice1", 10.0f } } })),
                onB(fx(DIST, { { "model", 2.0f }, { "gain", 40.0f }, { "tight", 110.0f }, { "mid", 3.0f }, { "level", -14.0f } })),
                onB(fx(CAB,  { { "model", 2.0f } })),
                onPost(fx(DLY, { { "mode", 1.0f }, { "time", 400.0f }, { "feedback", 25.0f }, { "mix", 14.0f } })),
                onPost(fx(REV, { { "mode", 2.0f }, { "decay", 2.0f }, { "mix", 14.0f } })) },
              { { "level", -3.0f } }, { { "level", -2.5f } }, { { { "level", -3.0f } }, { { "level", -3.0f } } },
              ySplit({ { "levelA", -3.0f }, { "levelB", -3.0f }, { "panA", -70.0f }, { "panB", 70.0f } }),
              { "Unison", "Thirds", "Fifths", "Octave" } },

            // Призрак ротора: два тремоло с разной скоростью слева и справа - звук "крутится"
            { "Rotary Ghost", "Split Lab",
              { fx(COMP, { { "threshold", -28.0f }, { "ratio", 3.0f }, { "makeup", 5.0f } }),
                fx(OD,   { { "drive", 12.0f }, { "tone", 50.0f }, { "level", -3.0f } }),
                fx(CAB,  { { "model", 4.0f }, { "level", 5.0f } }),
                onA(fx(MOD, { { "mode", 3.0f }, { "rate", 1.0f }, { "depth", 60.0f }, { "mix", 100.0f } },
                       { { { "rate", 6.0f } }, { { ON, 0.0f } } })),
                onB(fx(MOD, { { "mode", 3.0f }, { "rate", 1.3f }, { "depth", 60.0f }, { "mix", 100.0f } },
                       { { { "rate", 6.7f } }, { { ON, 0.0f } } })),
                onB(fx(MOD, { { "mode", 0.0f }, { "rate", 0.4f }, { "depth", 50.0f }, { "mix", 40.0f } })),
                onPost(fx(REV, { { "mode", 0.0f }, { "decay", 1.2f }, { "size", 70.0f }, { "mix", 16.0f } })) },
              { { "level", 4.5f } }, { { "level", 5.0f } }, { { { "level", 2.5f } } },
              ySplit({ { "levelA", -3.0f }, { "levelB", -3.0f }, { "panA", -100.0f }, { "panB", 100.0f } }),
              { "Slow", "Fast", "Stop" } },

            // Песня кита: в мокрой ветке каждая нота ныряет на октаву вниз и тонет в зале
            { "Whale Song", "Split Lab",
              { fx(COMP, { { "threshold", -30.0f }, { "ratio", 3.0f }, { "makeup", 6.0f } }),
                fx(CAB,  { { "model", 3.0f }, { "level", 6.0f } }),
                onA(fx(REV,   { { "mode", 1.0f }, { "decay", 1.5f }, { "mix", 18.0f } })),
                onB(fx(PITCH, { { "mode", 1.0f }, { "shift", -12.0f }, { "time", 900.0f }, { "sens", -50.0f }, { "mix", 100.0f }, { "tone", 3000.0f } },
                         { { { "mode", 2.0f }, { "shift", 7.0f }, { "time", 600.0f } }, { { "shift", -24.0f }, { "time", 1800.0f } } })),
                onB(fx(MOD,   { { "mode", 0.0f }, { "rate", 0.2f }, { "depth", 80.0f }, { "mix", 50.0f } })),
                onB(fx(REV,   { { "mode", 2.0f }, { "decay", 8.0f }, { "mix", 100.0f }, { "damping", 2500.0f } }, { {}, { { "decay", 16.0f } } })) },
              { { "level", 3.5f } }, { { "level", 3.5f } }, { { { "level", 3.5f } } },
              ySplit({ { "levelB", -6.0f } }),
              { "Deep", "Call", "Abyss" } },

            // Сломанное радио: верх выше 1.2 кГц крошится в биты, низ - тёплый, всё через "телефон"
            { "Radio Crossover", "Split Lab",
              { fx(COMP, { { "threshold", -28.0f }, { "ratio", 4.0f }, { "makeup", 6.0f } }),
                fx(OD,   { { "drive", 20.0f }, { "tone", 45.0f }, { "level", -6.0f } }),
                onA(fx(CHAOS, { { "fuzz", 20.0f }, { "bits", 5.0f }, { "rate", 10.0f }, { "ring", 900.0f }, { "ringMix", 25.0f }, { "level", -10.0f } },
                         { { { "bits", 3.0f }, { "rate", 20.0f } }, { { "bits", 3.0f }, { "ringMix", 60.0f } } })),
                onB(fx(EQ,    { { "highcut", 3000.0f }, { "mid1Freq", 400.0f }, { "mid1Gain", 3.0f } })),
                onPost(fx(CAB,    { { "model", 4.0f } })),
                onPost(fx(EQ,     { { "lowcut", 300.0f }, { "highcut", 3500.0f }, { "mid1Freq", 1200.0f }, { "mid1Gain", 6.0f }, { "level", 3.0f } })),
                onPost(fx(GLITCH, { { ON, 0.0f }, { "mode", 1.0f }, { "bpm", 120.0f }, { "division", 5.0f }, { "chaos", 80.0f }, { "mix", 100.0f } },
                            { {}, { { ON, 1.0f } } })) },
              { { "level", -3.5f } }, { { "level", -3.5f } }, { { { "level", -3.5f } } },
              crossover(1200.0f),
              { "AM", "Static", "Lost Signal" } },

            // Землетрясение 808: две сабовые педали в Blend - октава и две октавы вниз, финал с фуззом
            { "808 Earthquake", "Split Lab",
              { fx(GATE, { { "threshold", -52.0f }, { "hold", 30.0f }, { "release", 50.0f } }),
                fx(OD,   { { "drive", 3.0f }, { "tone", 70.0f }, { "level", 0.0f } }),
                fx(DIST, { { "model", 4.0f }, { "gain", 44.0f }, { "tight", 200.0f }, { "level", -14.0f } }),
                fx(CAB,  {}),
                fx(EQ,   { { "lowcut", 90.0f }, { "mid2Freq", 2000.0f }, { "mid2Gain", 2.0f } }),
                onB(fx(SUB,   { { "mode", 0.0f }, { "octave", -1.0f }, { "level", -10.0f }, { "punch", 6.0f }, { "decay", 500.0f }, { "threshold", -50.0f } },
                         { {}, { { ON, 0.0f } } })),
                onB(fx(SUB,   { { ON, 0.0f }, { "mode", 0.0f }, { "octave", -2.0f }, { "level", -12.0f }, { "punch", 9.0f }, { "decay", 900.0f }, { "threshold", -50.0f } },
                         { { { ON, 1.0f } }, { { ON, 1.0f }, { "mode", 2.0f }, { "level", -10.0f } } })),
                onB(fx(CHAOS, { { ON, 0.0f }, { "fuzz", 50.0f }, { "bits", 6.0f }, { "ringMix", 0.0f }, { "level", -26.0f } }, { {}, { { ON, 1.0f } } })) },
              { { "level", -3.5f } }, { { "level", -3.0f } }, { { { "level", -3.5f } } },
              ySplit({}, {}, true),
              { "Rumble", "Quake", "Aftershock" } },

            // Машина дронов: ветка B замораживает аккорд и растягивает его в бесконечный хор
            { "Drone Machine", "Split Lab",
              { fx(COMP, { { "threshold", -28.0f }, { "ratio", 3.0f }, { "makeup", 5.0f } }),
                fx(OD,   { { "drive", 18.0f }, { "tone", 50.0f }, { "level", -5.0f } }, { {}, { { "drive", 30.0f }, { "level", -8.0f } } }),
                fx(CAB,  { { "model", 3.0f }, { "level", 3.0f } }),
                onB(fx(GLITCH, { { "mode", 2.0f }, { "fade", 2500.0f }, { "mix", 100.0f } }, { {}, { { "mode", 1.0f }, { "chaos", 80.0f }, { "fade", 400.0f } } })),
                onB(fx(MOD,    { { "mode", 0.0f }, { "rate", 0.1f }, { "depth", 80.0f }, { "mix", 60.0f } })),
                onB(fx(REV,    { { "mode", 2.0f }, { "decay", 15.0f }, { "mix", 100.0f }, { "lowcut", 200.0f } })) },
              { { "level", -3.0f } }, { { "level", -2.5f } }, { { { "level", -4.0f } } },
              ySplit({ { "levelB", -4.0f } }, { { { "levelB", 0.0f }, { "levelA", -6.0f } }, { { "levelB", -2.0f } } }),
              { "Hold", "Swell", "Storm" } },

            // Арпеджиатор: в ветке B LFO прыгает октавами, ping-pong раскидывает ноты по стерео
            { "Arp Machine", "Split Lab",
              { fx(GATE, { { "threshold", -60.0f }, { "hold", 30.0f }, { "release", 120.0f } }),
                fx(COMP, { { "threshold", -28.0f }, { "ratio", 3.0f }, { "makeup", 5.0f } }),
                fx(OD,   { { "drive", 14.0f }, { "tone", 55.0f }, { "level", -4.0f } }),
                fx(CAB,  { { "model", 3.0f }, { "level", 4.0f } }),
                onB(fx(PITCH, { { "shift", 0.0f }, { "mix", 100.0f }, { "tone", 7000.0f }, { "lfo", 3.0f }, { "lfoRate", 4.0f }, { "lfoDepth", 12.0f }, { "retrig", 1.0f } },
                         { { { "lfo", 4.0f }, { "lfoRate", 2.0f }, { "lfoDepth", 24.0f } }, { { "lfo", 7.0f }, { "lfoRate", 8.0f }, { "lfoDepth", 7.0f } } })),
                onB(fx(DLY,   { { "mode", 2.0f }, { "time", 250.0f }, { "feedback", 40.0f }, { "mix", 40.0f } })),
                onPost(fx(REV, { { "mode", 2.0f }, { "decay", 2.5f }, { "mix", 18.0f } })) },
              { { "level", -1.0f } }, { { "level", -0.5f } }, { { { "level", -0.5f } } },
              ySplit({ { "levelB", -6.0f } }),
              { "Octaves", "Rise", "Random" } },

            // Дуэль вау: LFO-вау слева, автовау справа после одного перегруза
            { "Dual Wah Duel", "Split Lab",
              { fx(GATE, { { "threshold", -55.0f }, { "hold", 30.0f }, { "release", 80.0f } }),
                fx(DIST, { { "model", 1.0f }, { "gain", 36.0f }, { "tight", 110.0f }, { "mid", 2.0f }, { "level", -12.0f } },
                   { {}, { { "gain", 44.0f }, { "level", -13.5f } } }),
                onA(fx(WAH, { { "mode", 2.0f }, { "rate", 0.8f }, { "q", 7.0f } }, { { { "rate", 2.0f } }, { { ON, 0.0f } } })),
                onB(fx(WAH, { { "mode", 1.0f }, { "sens", -40.0f }, { "q", 8.0f } }, { { { "mode", 2.0f }, { "rate", 2.0f } } })),
                onPost(fx(CAB, { { "model", 2.0f } })),
                onPost(fx(DLY, { { "mode", 2.0f }, { "time", 330.0f }, { "feedback", 30.0f }, { "mix", 15.0f } })) },
              { { "level", -0.5f } }, { { "level", 0.5f } }, { { { "level", -2.0f } } },
              ySplit({ { "levelA", -3.0f }, { "levelB", -3.0f }, { "panA", -100.0f }, { "panB", 100.0f } },
                     { {}, { { "panA", -30.0f }, { "panB", 30.0f } } }),
              { "Duel", "Sync", "Solo" } },

            // Дуэль частот: низ - doom-фузз, верх - октава вверх с флэнджером и пинг-понгом
            { "Frequency Duel", "Split Lab",
              { fx(GATE, { { "threshold", -55.0f }, { "hold", 30.0f }, { "release", 80.0f } }),
                onB(fx(DIST,  { { "model", 3.0f }, { "gain", 50.0f }, { "tight", 40.0f }, { "bass", 4.0f }, { "level", -16.0f } })),
                onB(fx(CAB,   { { "model", 2.0f } })),
                onA(fx(PITCH, { { "shift", 12.0f }, { "mix", 60.0f }, { "tone", 6000.0f } }, { { { "mix", 30.0f } }, { { "lfo", 1.0f }, { "lfoRate", 0.5f }, { "lfoDepth", 12.0f } } })),
                onA(fx(DIST,  { { "model", 0.0f }, { "gain", 30.0f }, { "tight", 300.0f }, { "level", -12.0f } })),
                onA(fx(CAB,   { { "model", 1.0f } })),
                onA(fx(MOD,   { { "mode", 1.0f }, { "rate", 0.3f }, { "depth", 60.0f }, { "feedback", 50.0f }, { "mix", 50.0f } })),
                onA(fx(DLY,   { { "mode", 2.0f }, { "time", 375.0f }, { "feedback", 40.0f }, { "mix", 30.0f } })) },
              { { "level", 1.5f } }, { { "level", 0.0f } }, { { { "level", 1.5f } } },
              crossover(500.0f, {}, { { { "levelB", 3.0f }, { "levelA", -4.0f } }, {} }),
              { "Split", "Low Focus", "Chaos" } },

            // ===== Showcase ====================================================
            // Витрина возможностей: модели усилителя, параллельная ветка, Pitch, Glitch, Chaos,
            // снапшоты A/B. Каждый пресет - законченный звук "из коробки"

            // American (5150 / Rectifier): стена ритма; B: соло - середина, ping-pong + зал
            { "Rectifier Wall", "Showcase",
              { { NoiseGateProcessor::typeId,  { { "threshold", -50.0f }, { "hold", 15.0f }, { "release", 35.0f } },
                  false, { { "threshold", -60.0f }, { "hold", 40.0f }, { "release", 150.0f } } },
                { OverdriveProcessor::typeId,  { { "drive", 0.0f }, { "tone", 75.0f }, { "level", 3.0f } } },
                { DistortionProcessor::typeId, { { "model", 1.0f }, { "gain", 40.0f }, { "tight", 150.0f }, { "bass", 3.0f },
                                                 { "mid", -4.0f }, { "treble", 2.0f }, { "presence", 3.0f }, { "level", -14.0f } },
                  false, { { "gain", 45.0f }, { "tight", 110.0f }, { "mid", 3.0f }, { "level", -15.0f } } },
                { CabinetProcessor::typeId,    { { "model", 1.0f } } },
                { EqProcessor::typeId,         { { "lowcut", 80.0f }, { "mid1Freq", 450.0f }, { "mid1Gain", -2.5f },
                                                 { "mid2Freq", 2200.0f }, { "mid2Gain", 1.5f }, { "highcut", 9000.0f } },
                  false, { { "mid1Freq", 900.0f }, { "mid1Gain", 2.5f }, { "mid1Q", 0.8f } } },
                { DelayProcessor::typeId,      { { EffectBase::enabledParameterId, 0.0f }, { "mode", 2.0f }, { "time", 375.0f },
                                                 { "feedback", 30.0f }, { "mix", 20.0f }, { "duck", 10.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { ReverbProcessor::typeId,     { { EffectBase::enabledParameterId, 0.0f }, { "mode", 2.0f }, { "decay", 2.8f },
                                                 { "mix", 15.0f }, { "duck", 6.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } } },
              { { "level", -3.5f } },
              { { "level", -2.5f } } },

            // British (JCM800): отзывчивый кранч под атаку; B: буст овердрайвом + лента
            { "Plexi Crunch to Lead", "Showcase",
              { { NoiseGateProcessor::typeId,  { { "threshold", -62.0f }, { "release", 120.0f } } },
                { OverdriveProcessor::typeId,  { { EffectBase::enabledParameterId, 0.0f }, { "drive", 8.0f }, { "tone", 60.0f },
                                                 { "level", 4.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { DistortionProcessor::typeId, { { "model", 2.0f }, { "gain", 26.0f }, { "tight", 90.0f }, { "bass", 1.0f },
                                                 { "mid", 3.0f }, { "treble", 2.0f }, { "presence", 2.0f }, { "level", -12.5f } },
                  false, { { "gain", 34.0f }, { "level", -15.0f } } },
                { CabinetProcessor::typeId,    { { "model", 2.0f } } },
                { EqProcessor::typeId,         { { "lowcut", 70.0f }, { "mid1Freq", 350.0f }, { "mid1Gain", -1.5f },
                                                 { "highFreq", 5000.0f }, { "highGain", 1.5f }, { "highcut", 10000.0f } } },
                { DelayProcessor::typeId,      { { EffectBase::enabledParameterId, 0.0f }, { "mode", 1.0f }, { "time", 330.0f },
                                                 { "feedback", 28.0f }, { "mix", 18.0f }, { "mod", 20.0f }, { "duck", 8.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 0.0f }, { "decay", 0.9f }, { "mix", 12.0f } } } },
              { { "level", -2.0f } },
              { { "level", -2.5f } } },

            // Doom Fuzz (Big Muff) + октава вниз и 808 в параллели; B: Freeze-пэд поверх игры
            { "Fuzz Cathedral", "Showcase",
              { { NoiseGateProcessor::typeId,  { { "threshold", -58.0f }, { "hold", 60.0f }, { "release", 150.0f } } },
                { DistortionProcessor::typeId, { { "model", 3.0f }, { "gain", 42.0f }, { "tight", 60.0f }, { "bass", 4.0f },
                                                 { "mid", -2.0f }, { "treble", 0.0f }, { "presence", 1.0f }, { "level", -7.5f } } },
                { PitchProcessor::typeId,      { { "shift", -12.0f }, { "mode", 0.0f }, { "mix", 35.0f }, { "tone", 3000.0f } } },
                { CabinetProcessor::typeId,    { { "model", 2.0f } } },
                { EqProcessor::typeId,         { { "lowcut", 40.0f }, { "lowFreq", 90.0f }, { "lowGain", 2.0f },
                                                 { "mid1Freq", 600.0f }, { "mid1Gain", 1.5f }, { "highcut", 7000.0f } } },
                { GlitchProcessor::typeId,     { { EffectBase::enabledParameterId, 0.0f }, { "mode", 2.0f }, { "mix", 55.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 2.0f }, { "decay", 6.0f }, { "predelay", 50.0f }, { "size", 85.0f },
                                                 { "damping", 4500.0f }, { "lowcut", 180.0f }, { "mix", 24.0f }, { "duck", 4.0f } } },
                { SubProcessor::typeId,        { { "mode", 0.0f }, { "octave", -1.0f }, { "level", -14.0f }, { "tone", 100.0f },
                                                 { "punch", 2.0f }, { "decay", 600.0f } },
                  true } },
              { { "level", 1.5f }, { "threshold", -20.0f }, { "ratio", 3.0f }, { "attack", 20.0f }, { "release", 200.0f }, { "makeup", 3.0f } },
              { { "level", 1.0f } } },

            // Tight (djent): срез низа до клиппинга, саб-синус под чагом; B: лид - whammy +12 с LFO-трелью
            { "Djent Laser", "Showcase",
              { { NoiseGateProcessor::typeId,  { { "threshold", -46.0f }, { "attack", 0.5f }, { "hold", 5.0f }, { "release", 15.0f } },
                  false, { { "threshold", -58.0f }, { "hold", 40.0f }, { "release", 120.0f } } },
                { DistortionProcessor::typeId, { { "model", 4.0f }, { "gain", 38.0f }, { "tight", 160.0f }, { "bass", 2.0f },
                                                 { "mid", -3.0f }, { "treble", 3.0f }, { "presence", 4.0f }, { "level", -13.0f } },
                  false, { { "gain", 44.0f }, { "mid", 2.0f } } },
                { PitchProcessor::typeId,      { { EffectBase::enabledParameterId, 0.0f }, { "shift", 12.0f }, { "mix", 45.0f },
                                                 { "lfo", 3.0f }, { "lfoRate", 6.0f }, { "lfoDepth", -12.0f }, { "level", -2.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { CabinetProcessor::typeId,    { { "model", 1.0f } } },
                { EqProcessor::typeId,         { { "lowcut", 90.0f }, { "mid1Freq", 500.0f }, { "mid1Gain", -3.0f }, { "mid1Q", 1.4f },
                                                 { "mid2Freq", 3000.0f }, { "mid2Gain", 2.0f }, { "highcut", 9500.0f } } },
                { DelayProcessor::typeId,      { { EffectBase::enabledParameterId, 0.0f }, { "mode", 0.0f }, { "time", 250.0f },
                                                 { "feedback", 25.0f }, { "mix", 16.0f }, { "duck", 12.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { SubProcessor::typeId,        { { "mode", 0.0f }, { "octave", -1.0f }, { "level", -16.0f }, { "tone", 90.0f },
                                                 { "punch", 4.0f }, { "decay", 180.0f }, { "threshold", -45.0f } },
                  true, { { EffectBase::enabledParameterId, 0.0f } } } },
              { { "level", -4.5f } },
              { { "level", -2.5f } } },

            // Mick Gordon: Modern + Chaos (ring / bitcrush) и делитель в параллели; B: статтер 1/16 по темпу
            { "Demon Machine", "Showcase",
              { { NoiseGateProcessor::typeId,  { { "threshold", -50.0f }, { "hold", 20.0f }, { "release", 40.0f } } },
                { OverdriveProcessor::typeId,  { { "drive", 2.0f }, { "tone", 75.0f }, { "level", 1.0f } } },
                { DistortionProcessor::typeId, { { "model", 0.0f }, { "gain", 46.0f }, { "tight", 170.0f }, { "bass", 3.0f },
                                                 { "mid", -6.0f }, { "treble", 3.0f }, { "presence", 3.0f }, { "level", -15.0f } } },
                { CabinetProcessor::typeId,    {} },
                { EqProcessor::typeId,         { { "lowcut", 40.0f }, { "lowFreq", 90.0f }, { "lowGain", 3.0f },
                                                 { "mid1Freq", 320.0f }, { "mid1Gain", -3.0f }, { "highcut", 8500.0f } } },
                { GlitchProcessor::typeId,     { { EffectBase::enabledParameterId, 0.0f }, { "mode", 0.0f }, { "division", 4.0f },
                                                 { "sync", 1.0f }, { "ramp", 30.0f }, { "mix", 100.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { ChaosProcessor::typeId,      { { "fuzz", 44.0f }, { "bits", 5.0f }, { "rate", 4.0f }, { "ring", 110.0f },
                                                 { "ringMix", 40.0f }, { "gate", -45.0f }, { "level", -24.0f } },
                  true },
                { SubProcessor::typeId,        { { "mode", 2.0f }, { "octave", -1.0f }, { "level", -14.0f }, { "drive", 70.0f },
                                                 { "tone", 140.0f }, { "punch", 0.0f }, { "decay", 220.0f } },
                  true } },
              { { "level", -3.5f }, { "threshold", -16.0f }, { "ratio", 3.0f }, { "attack", 15.0f }, { "release", 120.0f }, { "makeup", 3.0f } },
              { { "level", -5.0f } } },

            // Whammy: каждый удар - подъём на октаву (Rise), American; B: случайные ступени LFO
            { "Whammy Riser", "Showcase",
              { { NoiseGateProcessor::typeId,  { { "threshold", -52.0f }, { "hold", 30.0f }, { "release", 60.0f } } },
                { DistortionProcessor::typeId, { { "model", 1.0f }, { "gain", 42.0f }, { "tight", 140.0f }, { "bass", 2.0f },
                                                 { "mid", -2.0f }, { "treble", 2.0f }, { "presence", 3.0f }, { "level", -14.0f } } },
                { PitchProcessor::typeId,      { { "shift", 12.0f }, { "mode", 2.0f }, { "time", 220.0f }, { "sens", -45.0f },
                                                 { "mix", 100.0f } },
                  false, { { "mode", 0.0f }, { "shift", 0.0f }, { "lfo", 7.0f }, { "lfoRate", 8.0f }, { "lfoDepth", 12.0f } } },
                { CabinetProcessor::typeId,    { { "model", 1.0f } } },
                { EqProcessor::typeId,         { { "lowcut", 90.0f }, { "mid1Freq", 800.0f }, { "mid1Gain", 2.0f },
                                                 { "highcut", 8500.0f } } },
                { DelayProcessor::typeId,      { { "mode", 2.0f }, { "time", 300.0f }, { "feedback", 30.0f }, { "mix", 18.0f },
                                                 { "duck", 10.0f } } } },
              { { "level", -3.0f } },
              { { "level", -3.5f } } },

            // Чистый эмбиент: октава вверх в параллели, лента и огромный зал; B: Freeze-пэд, играешь поверх
            { "Ambient Freeze", "Showcase",
              { { NoiseGateProcessor::typeId,  { { "threshold", -72.0f }, { "release", 250.0f } } },
                { OverdriveProcessor::typeId,  { { "drive", 3.0f }, { "tone", 75.0f }, { "level", 0.0f } } },
                { CabinetProcessor::typeId,    { { "model", 4.0f }, { "level", 8.0f } } },
                { EqProcessor::typeId,         { { "lowcut", 100.0f }, { "mid1Freq", 400.0f }, { "mid1Gain", -2.0f },
                                                 { "highFreq", 5000.0f }, { "highGain", 2.5f }, { "highcut", 14000.0f } } },
                { GlitchProcessor::typeId,     { { EffectBase::enabledParameterId, 0.0f }, { "mode", 2.0f }, { "mix", 60.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { DelayProcessor::typeId,      { { "mode", 1.0f }, { "time", 450.0f }, { "feedback", 45.0f }, { "mix", 24.0f },
                                                 { "tone", 4500.0f }, { "lowcut", 200.0f }, { "mod", 30.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 2.0f }, { "decay", 9.0f }, { "predelay", 60.0f }, { "size", 90.0f },
                                                 { "damping", 5000.0f }, { "lowcut", 250.0f }, { "mod", 50.0f }, { "mix", 34.0f } } },
                { PitchProcessor::typeId,      { { "shift", 12.0f }, { "mix", 100.0f }, { "tone", 5000.0f }, { "level", -16.0f } },
                  true } },
              { { "level", 1.5f }, { "threshold", -26.0f }, { "ratio", 2.5f }, { "attack", 20.0f }, { "release", 250.0f }, { "makeup", 6.0f } },
              { { "level", 0.5f } } },

            // Индастриал: Chaos как основной перегруз + глитч по сетке; B: биткраш жёстче и гейт
            { "Industrial Glitch Rig", "Showcase",
              { { NoiseGateProcessor::typeId,  { { "threshold", -48.0f }, { "hold", 10.0f }, { "release", 20.0f } } },
                { DistortionProcessor::typeId, { { "model", 4.0f }, { "gain", 36.0f }, { "tight", 150.0f }, { "bass", 2.0f },
                                                 { "mid", -2.0f }, { "treble", 1.0f }, { "presence", 2.0f }, { "level", -13.0f } } },
                { ChaosProcessor::typeId,      { { "fuzz", 20.0f }, { "bits", 10.0f }, { "rate", 2.0f }, { "ringMix", 0.0f },
                                                 { "gate", -50.0f }, { "level", -8.5f } },
                  false, { { "bits", 5.0f }, { "rate", 6.0f }, { "ringMix", 25.0f }, { "gate", -38.0f }, { "level", -7.0f } } },
                { CabinetProcessor::typeId,    {} },
                { EqProcessor::typeId,         { { "lowcut", 60.0f }, { "mid1Freq", 1000.0f }, { "mid1Gain", 2.0f },
                                                 { "highcut", 9000.0f } } },
                { GlitchProcessor::typeId,     { { "mode", 1.0f }, { "division", 4.0f }, { "sync", 1.0f }, { "chaos", 45.0f },
                                                 { "mix", 100.0f } },
                  false, { { "chaos", 80.0f }, { "division", 6.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 0.0f }, { "decay", 0.8f }, { "mix", 10.0f } } } },
              { { "level", -6.0f } },
              { { "level", -5.5f } } },

            // ----- Showcase v0.5: компрессор, модуляция, wah, гармонайзер, оконечник, микрофон -----

            // Соло на wah-педали (Position - под экспрессию через MIDI Learn), American с оконечником
            { "Wah Shred Lead", "Showcase",
              { { NoiseGateProcessor::typeId,  { { "threshold", -58.0f }, { "hold", 40.0f }, { "release", 140.0f } } },
                { CompressorProcessor::typeId, { { "threshold", -30.0f }, { "ratio", 4.0f }, { "attack", 10.0f },
                                                 { "release", 150.0f }, { "makeup", 6.0f } } },
                { WahProcessor::typeId,        { { "mode", 0.0f }, { "position", 60.0f }, { "q", 7.0f } } },
                { DistortionProcessor::typeId, { { "model", 1.0f }, { "gain", 42.0f }, { "tight", 120.0f }, { "bass", 1.0f },
                                                 { "mid", 2.0f }, { "treble", 2.0f }, { "presence", 3.0f }, { "level", -13.5f },
                                                 { "power", 40.0f }, { "sag", 30.0f } } },
                { CabinetProcessor::typeId,    { { "model", 1.0f } } },
                { DelayProcessor::typeId,      { { "mode", 1.0f }, { "time", 360.0f }, { "feedback", 30.0f }, { "mix", 18.0f },
                                                 { "duck", 10.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 1.0f }, { "decay", 2.0f }, { "mix", 14.0f } } } },
              { { "level", -3.0f } } },

            // Авто-wah по атаке на чистом звуке: фанк / ню-метал куплет; B: + фейзер
            { "Auto Wah Funk", "Showcase",
              { { CompressorProcessor::typeId, { { "threshold", -34.0f }, { "ratio", 6.0f }, { "attack", 4.0f },
                                                 { "release", 120.0f }, { "makeup", 10.0f } } },
                { WahProcessor::typeId,        { { "mode", 1.0f }, { "sens", -42.0f }, { "q", 8.0f } } },
                { CabinetProcessor::typeId,    { { "model", 4.0f }, { "level", 8.5f } } },
                { ModulationProcessor::typeId, { { EffectBase::enabledParameterId, 0.0f }, { "mode", 2.0f }, { "rate", 0.6f },
                                                 { "depth", 70.0f }, { "feedback", 40.0f }, { "mix", 50.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 0.0f }, { "decay", 0.8f }, { "mix", 12.0f } } } },
              { { "level", 5.0f } },
              { { "level", 6.5f } } },

            // Лид в терцию по ладу (ми минор, как у Iron Maiden / Opeth); B: + квинта вторым голосом
            { "Harmony Lead (E minor)", "Showcase",
              { { NoiseGateProcessor::typeId,  { { "threshold", -58.0f }, { "hold", 40.0f }, { "release", 140.0f } } },
                { CompressorProcessor::typeId, { { "threshold", -26.0f }, { "ratio", 3.0f }, { "attack", 12.0f }, { "makeup", 4.0f } } },
                { DistortionProcessor::typeId, { { "model", 2.0f }, { "gain", 38.0f }, { "tight", 100.0f }, { "mid", 4.0f },
                                                 { "treble", 2.0f }, { "presence", 2.0f }, { "level", -15.0f }, { "power", 30.0f } } },
                { HarmonizerProcessor::typeId, { { "key", 4.0f }, { "scale", 1.0f }, { "voice1", 6.0f }, { "voice2", 0.0f },
                                                 { "mix", 70.0f } },
                  false, { { "voice2", 8.0f }, { "mix", 60.0f } } },
                { CabinetProcessor::typeId,    { { "model", 2.0f } } },
                { DelayProcessor::typeId,      { { "mode", 1.0f }, { "time", 400.0f }, { "feedback", 28.0f }, { "mix", 18.0f },
                                                 { "duck", 10.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 2.0f }, { "decay", 2.6f }, { "mix", 16.0f } } } },
              { { "level", -4.5f } } },

            // Чистый с хорусом и пластиной; B: флэнжер
            { "Chorus Clean", "Showcase",
              { { CompressorProcessor::typeId, { { "threshold", -30.0f }, { "ratio", 4.0f }, { "attack", 8.0f }, { "makeup", 8.0f } } },
                { OverdriveProcessor::typeId,  { { "drive", 2.0f }, { "tone", 70.0f }, { "level", 0.0f } } },
                { CabinetProcessor::typeId,    { { "model", 3.0f }, { "level", 7.0f } } },
                { ModulationProcessor::typeId, { { "mode", 0.0f }, { "rate", 0.7f }, { "depth", 55.0f }, { "mix", 60.0f } },
                  false, { { "mode", 1.0f }, { "rate", 0.25f }, { "depth", 70.0f }, { "feedback", 55.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 1.0f }, { "decay", 2.4f }, { "mix", 20.0f } } } },
              { { "level", 2.5f } } },

            // Медленный фейзер на Doom Fuzz (в духе Electric Wizard); B: тремоло-волны
            { "Phaser Doom", "Showcase",
              { { NoiseGateProcessor::typeId,  { { "threshold", -60.0f }, { "hold", 60.0f }, { "release", 180.0f } } },
                { DistortionProcessor::typeId, { { "model", 3.0f }, { "gain", 40.0f }, { "tight", 60.0f }, { "bass", 4.0f },
                                                 { "mid", -1.0f }, { "level", -6.5f }, { "sag", 40.0f } } },
                { CabinetProcessor::typeId,    { { "model", 2.0f }, { "distance", 40.0f } } },
                { ModulationProcessor::typeId, { { "mode", 2.0f }, { "rate", 0.15f }, { "depth", 80.0f }, { "feedback", 50.0f },
                                                 { "mix", 80.0f } },
                  false, { { "mode", 3.0f }, { "rate", 3.0f }, { "depth", 60.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 2.0f }, { "decay", 5.0f }, { "predelay", 40.0f }, { "mix", 20.0f } } } },
              { { "level", -1.0f } },
              { { "level", -1.5f } } },

            // Индастриал: флэнжер с сильной обратной связью "реактивный самолёт"
            { "Jet Flanger Riff", "Showcase",
              { { NoiseGateProcessor::typeId,  { { "threshold", -50.0f }, { "hold", 15.0f }, { "release", 30.0f } } },
                { DistortionProcessor::typeId, { { "model", 4.0f }, { "gain", 40.0f }, { "tight", 150.0f }, { "level", -14.0f } } },
                { CabinetProcessor::typeId,    {} },
                { ModulationProcessor::typeId, { { "mode", 1.0f }, { "rate", 0.2f }, { "depth", 85.0f }, { "feedback", -75.0f },
                                                 { "mix", 90.0f } } },
                { EqProcessor::typeId,         { { "lowcut", 70.0f }, { "mid1Freq", 1000.0f }, { "mid1Gain", 1.5f }, { "highcut", 9000.0f } } } },
              { { "level", -3.5f } } },

            // Студийный ритм: Modern + оконечник с резонансом, микрофон чуть с края и отодвинут
            { "Studio Rhythm (mic)", "Showcase",
              { { NoiseGateProcessor::typeId,  { { "threshold", -50.0f }, { "hold", 12.0f }, { "release", 30.0f } } },
                { OverdriveProcessor::typeId,  { { "drive", 0.0f }, { "tone", 80.0f }, { "level", 2.0f } } },
                { DistortionProcessor::typeId, { { "model", 0.0f }, { "gain", 40.0f }, { "tight", 170.0f }, { "bass", 2.0f },
                                                 { "mid", -4.0f }, { "treble", 2.0f }, { "presence", 3.0f }, { "level", -11.5f },
                                                 { "power", 50.0f }, { "sag", 25.0f }, { "resonance", 4.0f } } },
                { CabinetProcessor::typeId,    { { "model", 1.0f }, { "position", 35.0f }, { "distance", 25.0f } } },
                { EqProcessor::typeId,         { { "lowcut", 80.0f }, { "mid1Freq", 400.0f }, { "mid1Gain", -2.0f }, { "highcut", 9500.0f } } } },
              { { "level", -3.0f } } },

            // Эмбиент: тремоло + огромный зал
            { "Tremolo Dream", "Showcase",
              { { CompressorProcessor::typeId, { { "threshold", -30.0f }, { "ratio", 3.0f }, { "makeup", 6.0f } } },
                { CabinetProcessor::typeId,    { { "model", 4.0f }, { "level", 10.5f } } },
                { ModulationProcessor::typeId, { { "mode", 3.0f }, { "rate", 5.0f }, { "depth", 70.0f } } },
                { DelayProcessor::typeId,      { { "mode", 1.0f }, { "time", 480.0f }, { "feedback", 40.0f }, { "mix", 22.0f },
                                                 { "mod", 30.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 2.0f }, { "decay", 7.0f }, { "predelay", 50.0f }, { "mix", 30.0f } } } },
              { { "level", 4.0f }, { "threshold", -26.0f }, { "ratio", 2.5f }, { "attack", 20.0f }, { "release", 250.0f }, { "makeup", 6.0f } } },

            // ===== Insane ======================================================
            // LFO на Pitch, глитчи и прочее безумие

            // Пулемётная трель: каждая нота дробится между исходной высотой и октавой вниз
            { "Octave Machine Gun", "Insane",
              { { NoiseGateProcessor::typeId,  { { "threshold", -50.0f }, { "hold", 15.0f }, { "release", 30.0f } } },
                { PitchProcessor::typeId,      { { "shift", 0.0f }, { "mode", 0.0f }, { "mix", 100.0f }, { "tone", 7000.0f },
                                                 { "lfo", 3.0f }, { "lfoRate", 9.0f }, { "lfoDepth", -12.0f }, { "retrig", 1.0f } } },
                { DistortionProcessor::typeId, { { "gain", 46.0f }, { "tight", 170.0f }, { "bass", 3.0f },
                                                 { "mid", -5.0f }, { "treble", 3.0f }, { "presence", 4.0f },
                                                 { "level", -14.0f } } },
                { CabinetProcessor::typeId,    {} } },
              { { "level", -3.5f } } },

            // Случайные ноты в ладу полутонов: "робот поёт"
            { "Random Robot", "Insane",
              { { NoiseGateProcessor::typeId,  { { "threshold", -52.0f }, { "hold", 20.0f }, { "release", 40.0f } } },
                { PitchProcessor::typeId,      { { "shift", 0.0f }, { "mode", 0.0f }, { "mix", 100.0f }, { "tone", 8000.0f },
                                                 { "lfo", 7.0f }, { "lfoRate", 10.0f }, { "lfoDepth", 12.0f } } },
                { DistortionProcessor::typeId, { { "gain", 42.0f }, { "tight", 140.0f }, { "bass", 1.0f },
                                                 { "mid", 0.0f }, { "treble", 3.0f }, { "presence", 3.0f },
                                                 { "level", -14.0f } } },
                { CabinetProcessor::typeId,    {} },
                { DelayProcessor::typeId,      { { "mode", 2.0f }, { "time", 150.0f }, { "feedback", 35.0f }, { "mix", 20.0f } } },
                { ChaosProcessor::typeId,      { { "fuzz", 30.0f }, { "bits", 8.0f }, { "rate", 3.0f },
                                                 { "ring", 600.0f }, { "ringMix", 70.0f }, { "gate", -42.0f },
                                                 { "level", -28.0f } }, true } },
              { { "level", -4.5f } } },

            // Сирена: октава вверх и обратно по треугольнику
            { "Air Raid Siren", "Insane",
              { { NoiseGateProcessor::typeId,  { { "threshold", -62.0f }, { "hold", 60.0f }, { "release", 200.0f } } },
                { PitchProcessor::typeId,      { { "shift", 0.0f }, { "mode", 0.0f }, { "mix", 100.0f }, { "tone", 8000.0f },
                                                 { "lfo", 2.0f }, { "lfoRate", 0.6f }, { "lfoDepth", 12.0f } } },
                { DistortionProcessor::typeId, { { "gain", 48.0f }, { "tight", 110.0f }, { "bass", 0.0f },
                                                 { "mid", 3.0f }, { "treble", 3.0f }, { "presence", 2.0f },
                                                 { "level", -14.0f } } },
                { CabinetProcessor::typeId,    {} },
                { ReverbProcessor::typeId,     { { "mode", 2.0f }, { "decay", 3.5f }, { "mix", 22.0f } } } },
              { { "level", -5.0f } } },

            // Каждая нота пикирует на две октавы, снова и снова
            { "Dive Bomb Loop", "Insane",
              { { NoiseGateProcessor::typeId,  { { "threshold", -55.0f }, { "hold", 40.0f }, { "release", 80.0f } } },
                { PitchProcessor::typeId,      { { "shift", 0.0f }, { "mode", 0.0f }, { "mix", 100.0f }, { "tone", 6000.0f },
                                                 { "lfo", 5.0f }, { "lfoRate", 1.5f }, { "lfoDepth", -24.0f }, { "retrig", 1.0f } } },
                { DistortionProcessor::typeId, { { "gain", 50.0f }, { "tight", 120.0f }, { "bass", 2.0f },
                                                 { "mid", 0.0f }, { "treble", 2.0f }, { "presence", 2.0f },
                                                 { "level", -15.0f } } },
                { CabinetProcessor::typeId,    {} } },
              { { "level", -3.0f } } },

            // Морская болезнь: медленное "плавание" высоты, плёночный дилей
            { "Seasick", "Insane",
              { { NoiseGateProcessor::typeId,  { { "threshold", -60.0f }, { "hold", 50.0f }, { "release", 150.0f } } },
                { PitchProcessor::typeId,      { { "shift", 0.0f }, { "mode", 0.0f }, { "mix", 100.0f }, { "tone", 7000.0f },
                                                 { "lfo", 1.0f }, { "lfoRate", 4.5f }, { "lfoDepth", -0.7f } } },
                { OverdriveProcessor::typeId,  { { "drive", 24.0f }, { "tone", 40.0f }, { "level", -8.0f } } },
                { DistortionProcessor::typeId, { { "gain", 30.0f }, { "tight", 70.0f }, { "bass", 5.0f },
                                                 { "mid", 3.0f }, { "treble", -2.0f }, { "presence", -1.0f },
                                                 { "level", -14.0f } } },
                { CabinetProcessor::typeId,    {} },
                { DelayProcessor::typeId,      { { "mode", 1.0f }, { "time", 520.0f }, { "feedback", 55.0f },
                                                 { "mix", 30.0f }, { "mod", 70.0f } } } },
              { { "level", -3.5f } } },

            // Лестница глитчей: случайные шаги вниз + биткраш в "телефоне"; B: полный диапазон + нарезка Glitch
            { "Glitch Stairs", "Insane",
              { { NoiseGateProcessor::typeId,  { { "threshold", -50.0f }, { "hold", 10.0f }, { "release", 25.0f } } },
                { PitchProcessor::typeId,      { { "shift", 0.0f }, { "mode", 0.0f }, { "mix", 100.0f }, { "tone", 9000.0f },
                                                 { "lfo", 7.0f }, { "lfoRate", 16.0f }, { "lfoDepth", -12.0f } } },
                { DistortionProcessor::typeId, { { "gain", 44.0f }, { "tight", 160.0f }, { "bass", 2.0f },
                                                 { "mid", -2.0f }, { "treble", 3.0f }, { "presence", 3.0f },
                                                 { "level", -14.0f } } },
                { CabinetProcessor::typeId,    {} },
                { EqProcessor::typeId,         { { "lowcut", 300.0f }, { "mid2Freq", 1500.0f }, { "mid2Gain", 5.0f },
                                                 { "highcut", 4500.0f }, { "level", 3.0f } },
                  false, { { "lowcut", 20.0f }, { "mid2Gain", 0.0f }, { "highcut", 20000.0f }, { "level", 0.0f } } },
                { GlitchProcessor::typeId, { { EffectBase::enabledParameterId, 0.0f }, { "mode", 1.0f }, { "bpm", 140.0f }, { "division", 4.0f }, { "chaos", 60.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { ChaosProcessor::typeId,      { { "fuzz", 45.0f }, { "bits", 4.0f }, { "rate", 12.0f },
                                                 { "ring", 220.0f }, { "ringMix", 20.0f }, { "gate", -38.0f },
                                                 { "level", -24.0f } }, true } },
              { { "level", -5.0f } },
              { { "level", -3.5f } } },

            // Вертолёт: быстрый пилообразный подъём на квинту + короткий ping-pong
            { "Helicopter", "Insane",
              { { NoiseGateProcessor::typeId,  { { "threshold", -55.0f }, { "hold", 30.0f }, { "release", 60.0f } } },
                { PitchProcessor::typeId,      { { "shift", 0.0f }, { "mode", 0.0f }, { "mix", 100.0f }, { "tone", 8000.0f },
                                                 { "lfo", 4.0f }, { "lfoRate", 12.0f }, { "lfoDepth", 7.0f } } },
                { DistortionProcessor::typeId, { { "gain", 44.0f }, { "tight", 130.0f }, { "bass", 2.0f },
                                                 { "mid", 0.0f }, { "treble", 2.0f }, { "presence", 3.0f },
                                                 { "level", -14.0f } } },
                { CabinetProcessor::typeId,    {} },
                { DelayProcessor::typeId,      { { "mode", 2.0f }, { "time", 85.0f }, { "feedback", 45.0f }, { "mix", 25.0f } } } },
              { { "level", -4.0f } } },

            // Чёрная дыра: -2 октавы, саб, бесконечный дилей и 15-секундный зал
            { "Black Hole", "Insane",
              { { PitchProcessor::typeId,      { { "shift", -24.0f }, { "mode", 0.0f }, { "mix", 50.0f }, { "tone", 2500.0f } } },
                { DistortionProcessor::typeId, { { "gain", 50.0f }, { "tight", 50.0f }, { "bass", 6.0f },
                                                 { "mid", 0.0f }, { "treble", -4.0f }, { "presence", -4.0f },
                                                 { "level", -13.5f } } },
                { CabinetProcessor::typeId,    {} },
                { DelayProcessor::typeId,      { { "mode", 1.0f }, { "time", 900.0f }, { "feedback", 85.0f },
                                                 { "mix", 30.0f }, { "tone", 2500.0f }, { "mod", 40.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 2.0f }, { "decay", 15.0f }, { "size", 100.0f },
                                                 { "damping", 3000.0f }, { "mix", 45.0f } } },
                { SubProcessor::typeId,        { { "mode", 2.0f }, { "octave", -2.0f }, { "level", -14.0f },
                                                 { "drive", 60.0f }, { "tone", 90.0f }, { "decay", 1200.0f },
                                                 { "threshold", -58.0f } }, true } },
              { { "level", 0.5f }, { "threshold", -20.0f }, { "ratio", 4.0f }, { "attack", 20.0f }, { "release", 300.0f }, { "makeup", 3.0f } } },

            // Сломанное радио: AM-полоса, крошка битов, плавающая высота
            { "Broken Radio", "Insane",
              { { NoiseGateProcessor::typeId,  { { "threshold", -56.0f }, { "hold", 30.0f }, { "release", 60.0f } } },
                { PitchProcessor::typeId,      { { "shift", 0.0f }, { "mode", 0.0f }, { "mix", 100.0f }, { "tone", 9000.0f },
                                                 { "lfo", 6.0f }, { "lfoRate", 3.0f }, { "lfoDepth", -1.0f } } },
                { DistortionProcessor::typeId, { { "gain", 36.0f }, { "tight", 200.0f }, { "bass", -2.0f },
                                                 { "mid", 4.0f }, { "treble", 2.0f }, { "presence", 2.0f },
                                                 { "level", -13.0f } } },
                { CabinetProcessor::typeId,    {} },
                { EqProcessor::typeId,         { { "lowcut", 300.0f }, { "mid2Freq", 1500.0f }, { "mid2Gain", 5.0f },
                                                 { "highcut", 4500.0f }, { "level", 2.5f } } },
                { DelayProcessor::typeId,      { { "mode", 1.0f }, { "time", 260.0f }, { "feedback", 40.0f },
                                                 { "mix", 22.0f }, { "mod", 60.0f } } },
                { ChaosProcessor::typeId,      { { "fuzz", 25.0f }, { "bits", 5.0f }, { "rate", 8.0f },
                                                 { "ring", 50.0f }, { "ringMix", 15.0f }, { "gate", -40.0f },
                                                 { "level", -26.0f } }, true } },
              { { "level", -5.0f } } },

            // Крик Slayer'а: октавная трель вверх поверх дикого хай-гейна и ring-модуляции
            { "Slayer Scream", "Insane",
              { { NoiseGateProcessor::typeId,  { { "threshold", -58.0f }, { "hold", 40.0f }, { "release", 120.0f } } },
                { DistortionProcessor::typeId, { { "gain", 55.0f }, { "tight", 120.0f }, { "bass", 0.0f },
                                                 { "mid", 3.0f }, { "treble", 3.0f }, { "presence", 3.0f },
                                                 { "level", -16.0f } } },
                { PitchProcessor::typeId,      { { "shift", 0.0f }, { "mode", 0.0f }, { "mix", 50.0f }, { "tone", 6000.0f },
                                                 { "lfo", 3.0f }, { "lfoRate", 6.0f }, { "lfoDepth", 12.0f } } },
                { CabinetProcessor::typeId,    {} },
                { ChaosProcessor::typeId,      { { "fuzz", 40.0f }, { "bits", 9.0f }, { "rate", 2.0f },
                                                 { "ring", 1200.0f }, { "ringMix", 65.0f }, { "gate", -46.0f },
                                                 { "level", -26.0f } }, true } },
              { { "level", -3.0f } } },

            // Застрявший вах + дилей: носовой лид из 70-х, доведённый до абсурда
            { "Stuck Wah Lead", "Insane",
              { { NoiseGateProcessor::typeId,  { { "threshold", -62.0f }, { "hold", 50.0f }, { "release", 160.0f } } },
                { WahProcessor::typeId, { { "mode", 0.0f }, { "position", 55.0f }, { "q", 9.0f } } },
                { OverdriveProcessor::typeId,  { { "drive", 18.0f }, { "tone", 60.0f }, { "level", -4.0f } } },
                { DistortionProcessor::typeId, { { "gain", 40.0f }, { "tight", 120.0f }, { "bass", 0.0f },
                                                 { "mid", 4.0f }, { "treble", 2.0f }, { "presence", 2.0f },
                                                 { "level", -13.0f } } },
                { CabinetProcessor::typeId,    {} },
                { EqProcessor::typeId,         { { "lowcut", 150.0f }, { "highcut", 6000.0f } } },
                { DelayProcessor::typeId,      { { "mode", 1.0f }, { "time", 330.0f }, { "feedback", 40.0f }, { "mix", 22.0f } } } },
              { { "level", -4.5f } } },

            // Deathcore: бездна - максимум гейна, делитель на 2 октавы, жёсткий гейт
            { "Deathcore Abyss", "Insane",
              { { NoiseGateProcessor::typeId,  { { "threshold", -44.0f }, { "attack", 0.3f }, { "hold", 5.0f }, { "release", 12.0f } } },
                { OverdriveProcessor::typeId,  { { "drive", 0.0f }, { "tone", 85.0f }, { "level", 3.0f } } },
                { DistortionProcessor::typeId, { { "gain", 58.0f }, { "tight", 190.0f }, { "bass", 4.0f },
                                                 { "mid", -7.0f }, { "treble", 3.0f }, { "presence", 5.0f },
                                                 { "level", -16.8f } } },
                { CabinetProcessor::typeId,    {} },
                { EqProcessor::typeId,         { { "lowcut", 45.0f }, { "lowFreq", 80.0f }, { "lowGain", 3.0f },
                                                 { "mid1Freq", 650.0f }, { "mid1Gain", -5.0f }, { "highcut", 9500.0f } } },
                { SubProcessor::typeId,        { { "mode", 2.0f }, { "octave", -2.0f }, { "level", -16.0f },
                                                 { "drive", 80.0f }, { "tone", 120.0f }, { "punch", 0.0f },
                                                 { "decay", 150.0f }, { "threshold", -46.0f }, { "glide", 0.0f } }, true } },
              { { "level", -2.0f }, { "threshold", -16.0f }, { "ratio", 4.0f }, { "attack", 10.0f }, { "release", 100.0f }, { "makeup", 3.0f } } },

            // Бесконечный фидбек: дилей на грани самовозбуждения; B - "замороженный" хвост
            { "Infinite Feedback", "Insane",
              { { NoiseGateProcessor::typeId,  { { "threshold", -64.0f }, { "hold", 60.0f }, { "release", 200.0f } } },
                { DistortionProcessor::typeId, { { "gain", 46.0f }, { "tight", 100.0f }, { "bass", 0.0f },
                                                 { "mid", 2.0f }, { "treble", 2.0f }, { "presence", 2.0f },
                                                 { "level", -12.0f } } },
                { CabinetProcessor::typeId,    {} },
                { DelayProcessor::typeId,      { { "mode", 2.0f }, { "time", 600.0f }, { "feedback", 88.0f },
                                                 { "mix", 35.0f }, { "tone", 4000.0f }, { "mod", 30.0f } },
                  false, { { "feedback", 95.0f }, { "mix", 50.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 2.0f }, { "decay", 8.0f }, { "mix", 30.0f } },
                  false, { { "decay", 20.0f }, { "mix", 55.0f } } } },
              { { "level", -1.0f }, { "threshold", -22.0f }, { "ratio", 4.0f }, { "attack", 20.0f }, { "release", 250.0f }, { "makeup", 3.0f } } },

            // Пулемётный лид: B - нота дробится в 1/32 и разгоняется до гула
            { "Stutter Lead", "Insane",
              { { NoiseGateProcessor::typeId,  { { "threshold", -62.0f }, { "release", 150.0f } } },
                { OverdriveProcessor::typeId,  { { "drive", 5.0f }, { "tone", 65.0f }, { "level", 0.0f } } },
                { DistortionProcessor::typeId, { { "gain", 46.0f }, { "tight", 100.0f }, { "bass", 1.0f },
                                                 { "mid", 2.0f }, { "treble", 3.0f }, { "presence", 2.0f },
                                                 { "level", -14.5f } } },
                { CabinetProcessor::typeId,    {} },
                { EqProcessor::typeId,         { { "lowcut", 90.0f }, { "mid1Freq", 800.0f }, { "mid1Gain", 3.0f },
                                                 { "mid1Q", 0.8f }, { "highcut", 8000.0f } } },
                { GlitchProcessor::typeId, { { EffectBase::enabledParameterId, 0.0f }, { "mode", 0.0f }, { "bpm", 150.0f }, { "division", 6.0f }, { "ramp", 70.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { DelayProcessor::typeId,      { { "time", 400.0f }, { "feedback", 30.0f }, { "mix", 16.0f }, { "duck", 12.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 1.0f }, { "decay", 1.6f }, { "mix", 12.0f }, { "duck", 4.0f } } } },
              { { "level", -4.5f } },
              { { "level", -5.5f } } },

            // Зажёванная лента: глитч по восьмым с максимумом хаоса, тёмный тон, ленточный дилей; B: 1/16T
            { "Broken Tape", "Insane",
              { { NoiseGateProcessor::typeId,  { { "threshold", -52.0f }, { "hold", 10.0f }, { "release", 40.0f } } },
                { DistortionProcessor::typeId, { { "gain", 40.0f }, { "tight", 150.0f }, { "bass", 2.0f },
                                                 { "mid", 0.0f }, { "treble", 1.0f }, { "presence", 2.0f },
                                                 { "level", -14.0f } } },
                { CabinetProcessor::typeId,    {} },
                { EqProcessor::typeId,         { { "lowcut", 120.0f }, { "mid1Freq", 900.0f }, { "mid1Gain", 3.0f }, { "highcut", 6000.0f } } },
                { GlitchProcessor::typeId, { { "mode", 1.0f }, { "bpm", 110.0f }, { "division", 2.0f }, { "chaos", 100.0f }, { "tone", 7000.0f } },
                  false, { { "division", 5.0f } } },
                { DelayProcessor::typeId,      { { "mode", 1.0f }, { "time", 330.0f }, { "feedback", 45.0f }, { "mix", 25.0f }, { "mod", 60.0f }, { "tone", 3500.0f } } } },
              { { "level", -3.5f } } },

            // ===== Classics ====================================================
            // Узнаваемые звуки разных эпох и жанров: от сёрфа и кантри до арена-рока и синтвейва

            // Сёрф-клин: яркий комбо, "пружинный" плотный ревер и слэпбэк; B: + тремоло
            { "Surf Spring Clean", "Classics",
              { { CompressorProcessor::typeId, { { "threshold", -30.0f }, { "ratio", 3.0f }, { "attack", 6.0f }, { "makeup", 6.0f } } },
                { CabinetProcessor::typeId,    { { "model", 4.0f }, { "level", 9.0f } } },
                { EqProcessor::typeId,         { { "lowcut", 90.0f }, { "mid1Freq", 500.0f }, { "mid1Gain", -2.0f },
                                                 { "highFreq", 4500.0f }, { "highGain", 3.5f }, { "highcut", 14000.0f } } },
                { ModulationProcessor::typeId, { { EffectBase::enabledParameterId, 0.0f }, { "mode", 3.0f }, { "rate", 6.0f },
                                                 { "depth", 55.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { DelayProcessor::typeId,      { { "mode", 0.0f }, { "time", 95.0f }, { "feedback", 8.0f }, { "mix", 14.0f },
                                                 { "lowcut", 200.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 1.0f }, { "decay", 2.6f }, { "predelay", 0.0f }, { "size", 35.0f },
                                                 { "damping", 7000.0f }, { "lowcut", 300.0f }, { "mix", 34.0f } } } },
              { { "level", 2.5f }, { "threshold", -26.0f }, { "ratio", 2.5f }, { "attack", 20.0f }, { "release", 250.0f }, { "makeup", 6.0f } },
              { { "level", 4.5f } } },

            // Рокабилли: лёгкий перегруз и короткий ленточный слэпбэк 50-х
            { "Rockabilly Slapback", "Classics",
              { { NoiseGateProcessor::typeId,  { { "threshold", -66.0f }, { "release", 150.0f } } },
                { OverdriveProcessor::typeId,  { { "drive", 12.0f }, { "tone", 62.0f }, { "level", -3.0f } } },
                { CabinetProcessor::typeId,    { { "model", 3.0f } } },
                { EqProcessor::typeId,         { { "lowcut", 80.0f }, { "mid2Freq", 1800.0f }, { "mid2Gain", 2.0f }, { "highcut", 11000.0f } } },
                { DelayProcessor::typeId,      { { "mode", 1.0f }, { "time", 115.0f }, { "feedback", 6.0f }, { "mix", 30.0f },
                                                 { "tone", 5000.0f }, { "mod", 10.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 0.0f }, { "decay", 0.8f }, { "mix", 10.0f } } } },
              { { "level", 1.5f } } },

            // Техасский блюз: British на грани перегруза + буст, середина вперёд; B: соло - больше gain и лента
            { "Texas Blues Crunch", "Classics",
              { { NoiseGateProcessor::typeId,  { { "threshold", -64.0f }, { "release", 150.0f } } },
                { OverdriveProcessor::typeId,  { { "drive", 8.0f }, { "tone", 55.0f }, { "level", 3.0f } } },
                { DistortionProcessor::typeId, { { "model", 2.0f }, { "gain", 22.0f }, { "tight", 70.0f }, { "bass", 2.0f },
                                                 { "mid", 4.0f }, { "treble", 1.0f }, { "presence", 1.0f }, { "level", -12.0f },
                                                 { "power", 35.0f }, { "sag", 35.0f } },
                  false, { { "gain", 29.0f }, { "level", -13.5f } } },
                { CabinetProcessor::typeId,    { { "model", 3.0f } } },
                { EqProcessor::typeId,         { { "lowcut", 75.0f }, { "mid1Freq", 750.0f }, { "mid1Gain", 2.0f }, { "highcut", 9000.0f } } },
                { DelayProcessor::typeId,      { { EffectBase::enabledParameterId, 0.0f }, { "mode", 1.0f }, { "time", 340.0f },
                                                 { "feedback", 22.0f }, { "mix", 16.0f }, { "mod", 15.0f }, { "duck", 8.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 0.0f }, { "decay", 1.1f }, { "mix", 12.0f } } } },
              { { "level", -4.5f } },
              { { "level", -3.0f } } },

            // Фанк: сильная компрессия, звонкий клин под "чикен-скрэтч"; B: + фейзер
            { "Funk Chicken Scratch", "Classics",
              { { CompressorProcessor::typeId, { { "threshold", -36.0f }, { "ratio", 8.0f }, { "attack", 2.0f },
                                                 { "release", 100.0f }, { "makeup", 12.0f } } },
                { CabinetProcessor::typeId,    { { "model", 4.0f }, { "level", 6.5f } } },
                { EqProcessor::typeId,         { { "lowcut", 130.0f }, { "mid1Freq", 400.0f }, { "mid1Gain", -3.0f },
                                                 { "mid2Freq", 2500.0f }, { "mid2Gain", 4.0f }, { "highcut", 12000.0f } } },
                { ModulationProcessor::typeId, { { EffectBase::enabledParameterId, 0.0f }, { "mode", 2.0f }, { "rate", 0.9f },
                                                 { "depth", 60.0f }, { "feedback", 30.0f }, { "mix", 50.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 0.0f }, { "decay", 0.6f }, { "mix", 8.0f } } } },
              { { "level", 4.5f }, { "threshold", -24.0f }, { "ratio", 3.0f }, { "attack", 8.0f }, { "release", 150.0f }, { "makeup", 5.0f } },
              { { "level", 6.5f } } },

            // Джангл-поп "12 струн": октава вверх тихо подмешана, лёгкий хорус, яркий верх
            { "Jangle 12-String", "Classics",
              { { CompressorProcessor::typeId, { { "threshold", -32.0f }, { "ratio", 4.0f }, { "attack", 5.0f }, { "makeup", 8.0f } } },
                { CabinetProcessor::typeId,    { { "model", 3.0f }, { "level", 9.0f } } },
                { EqProcessor::typeId,         { { "lowcut", 110.0f }, { "highFreq", 5000.0f }, { "highGain", 3.0f }, { "highcut", 15000.0f } } },
                { ModulationProcessor::typeId, { { "mode", 0.0f }, { "rate", 0.9f }, { "depth", 25.0f }, { "mix", 30.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 1.0f }, { "decay", 1.6f }, { "mix", 16.0f } } },
                { PitchProcessor::typeId,      { { "shift", 12.0f }, { "mix", 100.0f }, { "tone", 9000.0f }, { "level", -14.0f } },
                  true } },
              { { "level", 3.0f }, { "threshold", -26.0f }, { "ratio", 2.5f }, { "attack", 20.0f }, { "release", 250.0f }, { "makeup", 6.0f } } },

            // Классический рок-стэк 70-х: British, 4x12 Vintage, оконечник в насыщение; B: буст + дилей для соло
            { "Classic Rock Stack", "Classics",
              { { NoiseGateProcessor::typeId,  { { "threshold", -62.0f }, { "release", 120.0f } } },
                { OverdriveProcessor::typeId,  { { EffectBase::enabledParameterId, 0.0f }, { "drive", 6.0f }, { "tone", 60.0f },
                                                 { "level", 4.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { DistortionProcessor::typeId, { { "model", 2.0f }, { "gain", 30.0f }, { "tight", 90.0f }, { "bass", 2.0f },
                                                 { "mid", 3.0f }, { "treble", 2.0f }, { "presence", 2.0f }, { "level", -13.5f },
                                                 { "power", 45.0f }, { "sag", 30.0f }, { "resonance", 2.0f } },
                  false, { { "level", -15.5f } } },
                { CabinetProcessor::typeId,    { { "model", 2.0f } } },
                { EqProcessor::typeId,         { { "lowcut", 70.0f }, { "mid1Freq", 900.0f }, { "mid1Gain", 1.5f }, { "highcut", 9500.0f } } },
                { DelayProcessor::typeId,      { { EffectBase::enabledParameterId, 0.0f }, { "mode", 1.0f }, { "time", 380.0f },
                                                 { "feedback", 25.0f }, { "mix", 16.0f }, { "duck", 8.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 0.0f }, { "decay", 1.2f }, { "mix", 12.0f } } } },
              { { "level", -3.5f } },
              { { "level", -2.0f } } },

            // Соло на арене 80-х: American + буст, хорус, ping-pong и зал; B: гармония в терцию (ля минор)
            { "80s Arena Solo", "Classics",
              { { NoiseGateProcessor::typeId,  { { "threshold", -60.0f }, { "hold", 40.0f }, { "release", 150.0f } } },
                { CompressorProcessor::typeId, { { "threshold", -28.0f }, { "ratio", 3.0f }, { "attack", 12.0f }, { "makeup", 4.0f } } },
                { OverdriveProcessor::typeId,  { { "drive", 6.0f }, { "tone", 65.0f }, { "level", 2.0f } } },
                { DistortionProcessor::typeId, { { "model", 1.0f }, { "gain", 42.0f }, { "tight", 110.0f }, { "bass", 1.0f },
                                                 { "mid", 3.0f }, { "treble", 2.0f }, { "presence", 3.0f }, { "level", -15.0f },
                                                 { "power", 30.0f }, { "sag", 20.0f } } },
                { HarmonizerProcessor::typeId, { { EffectBase::enabledParameterId, 0.0f }, { "key", 9.0f }, { "scale", 1.0f },
                                                 { "voice1", 6.0f }, { "voice2", 0.0f }, { "mix", 60.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { CabinetProcessor::typeId,    { { "model", 1.0f } } },
                { ModulationProcessor::typeId, { { "mode", 0.0f }, { "rate", 0.7f }, { "depth", 35.0f }, { "mix", 25.0f } } },
                { DelayProcessor::typeId,      { { "mode", 2.0f }, { "time", 420.0f }, { "feedback", 35.0f }, { "mix", 22.0f },
                                                 { "duck", 10.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 2.0f }, { "decay", 3.0f }, { "predelay", 30.0f }, { "mix", 18.0f },
                                                 { "duck", 4.0f } } } },
              { { "level", -3.0f } },
              { { "level", -3.5f } } },

            // Стоунер из пустыни: Doom Fuzz, тёплый Vintage-кабинет, середина не вырезана; B: + октава вниз
            { "Desert Stoner Fuzz", "Classics",
              { { NoiseGateProcessor::typeId,  { { "threshold", -60.0f }, { "hold", 50.0f }, { "release", 150.0f } } },
                { DistortionProcessor::typeId, { { "model", 3.0f }, { "gain", 44.0f }, { "tight", 45.0f }, { "bass", 5.0f },
                                                 { "mid", 2.0f }, { "treble", -1.0f }, { "presence", 1.0f }, { "level", -7.5f },
                                                 { "sag", 35.0f } } },
                { PitchProcessor::typeId,      { { EffectBase::enabledParameterId, 0.0f }, { "shift", -12.0f }, { "mix", 30.0f },
                                                 { "tone", 3000.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { CabinetProcessor::typeId,    { { "model", 2.0f }, { "distance", 20.0f } } },
                { EqProcessor::typeId,         { { "lowcut", 45.0f }, { "mid1Freq", 800.0f }, { "mid1Gain", 2.0f }, { "highcut", 7500.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 0.0f }, { "decay", 1.4f }, { "mix", 12.0f } } } },
              { { "level", -3.0f } },
              { { "level", -2.0f } } },

            // Неоклассический шред: плотный American, ровная компрессия; B: гармония в терцию (ля гармонический минор)
            { "Neo-Classical Shred", "Classics",
              { { NoiseGateProcessor::typeId,  { { "threshold", -58.0f }, { "hold", 30.0f }, { "release", 120.0f } } },
                { CompressorProcessor::typeId, { { "threshold", -30.0f }, { "ratio", 4.0f }, { "attack", 10.0f }, { "makeup", 5.0f } } },
                { OverdriveProcessor::typeId,  { { "drive", 4.0f }, { "tone", 70.0f }, { "level", 2.0f } } },
                { DistortionProcessor::typeId, { { "model", 1.0f }, { "gain", 46.0f }, { "tight", 140.0f }, { "bass", 0.0f },
                                                 { "mid", 4.0f }, { "treble", 2.0f }, { "presence", 2.0f }, { "level", -15.5f } } },
                { HarmonizerProcessor::typeId, { { EffectBase::enabledParameterId, 0.0f }, { "key", 9.0f }, { "scale", 2.0f },
                                                 { "voice1", 6.0f }, { "voice2", 0.0f }, { "mix", 65.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { CabinetProcessor::typeId,    { { "model", 1.0f } } },
                { EqProcessor::typeId,         { { "lowcut", 100.0f }, { "mid1Freq", 1000.0f }, { "mid1Gain", 2.0f }, { "highcut", 8500.0f } } },
                { DelayProcessor::typeId,      { { "mode", 0.0f }, { "time", 380.0f }, { "feedback", 25.0f }, { "mix", 15.0f },
                                                 { "duck", 12.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 2.0f }, { "decay", 2.2f }, { "mix", 14.0f }, { "duck", 4.0f } } } },
              { { "level", -3.5f } },
              { { "level", -4.5f } } },

            // Дрим-поп: хорус, тихая октава вверх и огромный зал
            { "Dream Pop Shimmer", "Classics",
              { { CompressorProcessor::typeId, { { "threshold", -30.0f }, { "ratio", 3.0f }, { "makeup", 6.0f } } },
                { CabinetProcessor::typeId,    { { "model", 4.0f }, { "level", 9.5f } } },
                { ModulationProcessor::typeId, { { "mode", 0.0f }, { "rate", 0.4f }, { "depth", 70.0f }, { "mix", 45.0f } } },
                { PitchProcessor::typeId,      { { "shift", 12.0f }, { "mix", 22.0f }, { "tone", 6000.0f } } },
                { DelayProcessor::typeId,      { { "mode", 1.0f }, { "time", 520.0f }, { "feedback", 45.0f }, { "mix", 25.0f },
                                                 { "tone", 4500.0f }, { "mod", 35.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 2.0f }, { "decay", 8.0f }, { "predelay", 50.0f }, { "size", 90.0f },
                                                 { "mod", 60.0f }, { "mix", 40.0f } } } },
              { { "level", 3.5f }, { "threshold", -26.0f }, { "ratio", 2.5f }, { "attack", 20.0f }, { "release", 250.0f }, { "makeup", 6.0f } } },

            // Пост-рок: лёгкий перегруз в длинную ленту и зал; B: Freeze держит аккорд стеной
            { "Post-Rock Build", "Classics",
              { { NoiseGateProcessor::typeId,  { { "threshold", -70.0f }, { "release", 250.0f } } },
                { CompressorProcessor::typeId, { { "threshold", -28.0f }, { "ratio", 3.0f }, { "makeup", 4.0f } } },
                { OverdriveProcessor::typeId,  { { "drive", 14.0f }, { "tone", 60.0f }, { "level", -4.0f } } },
                { CabinetProcessor::typeId,    { { "model", 3.0f } } },
                { GlitchProcessor::typeId,     { { EffectBase::enabledParameterId, 0.0f }, { "mode", 2.0f }, { "mix", 55.0f },
                                                 { "fade", 1200.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { DelayProcessor::typeId,      { { "mode", 1.0f }, { "time", 500.0f }, { "feedback", 55.0f }, { "mix", 30.0f },
                                                 { "tone", 4500.0f }, { "lowcut", 200.0f }, { "mod", 30.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 2.0f }, { "decay", 10.0f }, { "predelay", 40.0f }, { "size", 95.0f },
                                                 { "lowcut", 250.0f }, { "mix", 40.0f } } } },
              { { "level", 4.5f }, { "threshold", -24.0f }, { "ratio", 3.0f }, { "attack", 20.0f }, { "release", 250.0f }, { "makeup", 4.0f } },
              { { "level", 3.5f } } },

            // Регги: сухой "скэнк" без низа, дилей на четверть
            { "Reggae Skank", "Classics",
              { { CompressorProcessor::typeId, { { "threshold", -32.0f }, { "ratio", 5.0f }, { "attack", 3.0f }, { "makeup", 9.0f } } },
                { CabinetProcessor::typeId,    { { "model", 4.0f }, { "level", 8.5f } } },
                { EqProcessor::typeId,         { { "lowcut", 250.0f }, { "mid2Freq", 2000.0f }, { "mid2Gain", 3.0f }, { "highcut", 9000.0f } } },
                { DelayProcessor::typeId,      { { "mode", 1.0f }, { "time", 375.0f }, { "feedback", 30.0f }, { "mix", 18.0f },
                                                 { "lowcut", 400.0f }, { "tone", 3500.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 1.0f }, { "decay", 1.2f }, { "mix", 12.0f } } } },
              { { "level", 3.0f }, { "threshold", -24.0f }, { "ratio", 3.0f }, { "attack", 8.0f }, { "release", 150.0f }, { "makeup", 5.0f } } },

            // Кантри "чикен-пикин": компрессия на щелчок, звенящий верх, слэпбэк
            { "Country Chicken Pickin'", "Classics",
              { { CompressorProcessor::typeId, { { "threshold", -34.0f }, { "ratio", 6.0f }, { "attack", 3.0f },
                                                 { "release", 120.0f }, { "makeup", 10.0f } } },
                { OverdriveProcessor::typeId,  { { "drive", 4.0f }, { "tone", 80.0f }, { "level", 0.0f } } },
                { CabinetProcessor::typeId,    { { "model", 3.0f }, { "level", 5.0f } } },
                { EqProcessor::typeId,         { { "lowcut", 100.0f }, { "mid1Freq", 450.0f }, { "mid1Gain", -2.5f },
                                                 { "highFreq", 5000.0f }, { "highGain", 3.0f }, { "highcut", 14000.0f } } },
                { DelayProcessor::typeId,      { { "mode", 0.0f }, { "time", 120.0f }, { "feedback", 5.0f }, { "mix", 20.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 0.0f }, { "decay", 0.7f }, { "mix", 8.0f } } } },
              { { "level", 4.0f }, { "threshold", -24.0f }, { "ratio", 3.0f }, { "attack", 8.0f }, { "release", 150.0f }, { "makeup", 5.0f } } },

            // Синтвейв-лид: гладкий Modern, глубокий хорус, ping-pong и зал
            { "Synthwave Lead", "Classics",
              { { NoiseGateProcessor::typeId,  { { "threshold", -60.0f }, { "hold", 40.0f }, { "release", 150.0f } } },
                { CompressorProcessor::typeId, { { "threshold", -28.0f }, { "ratio", 4.0f }, { "attack", 10.0f }, { "makeup", 4.0f } } },
                { DistortionProcessor::typeId, { { "model", 0.0f }, { "gain", 36.0f }, { "tight", 120.0f }, { "bass", 0.0f },
                                                 { "mid", 3.0f }, { "treble", 1.0f }, { "presence", 1.0f }, { "level", -13.0f } } },
                { CabinetProcessor::typeId,    {} },
                { EqProcessor::typeId,         { { "lowcut", 120.0f }, { "mid1Freq", 1200.0f }, { "mid1Gain", 2.0f }, { "highcut", 8000.0f } } },
                { ModulationProcessor::typeId, { { "mode", 0.0f }, { "rate", 0.5f }, { "depth", 60.0f }, { "mix", 40.0f } } },
                { DelayProcessor::typeId,      { { "mode", 2.0f }, { "time", 400.0f }, { "feedback", 45.0f }, { "mix", 26.0f },
                                                 { "duck", 10.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 2.0f }, { "decay", 4.0f }, { "predelay", 40.0f }, { "mix", 22.0f } } } },
              { { "level", -3.5f } } },

            // Спагетти-вестерн: звенящий клин, тремоло, лента и простор пустыни
            { "Spaghetti Western", "Classics",
              { { CompressorProcessor::typeId, { { "threshold", -30.0f }, { "ratio", 3.0f }, { "makeup", 6.0f } } },
                { CabinetProcessor::typeId,    { { "model", 2.0f }, { "level", 9.0f } } },
                { EqProcessor::typeId,         { { "lowcut", 90.0f }, { "highFreq", 4000.0f }, { "highGain", 3.0f }, { "highcut", 12000.0f } } },
                { ModulationProcessor::typeId, { { "mode", 3.0f }, { "rate", 6.5f }, { "depth", 60.0f } } },
                { DelayProcessor::typeId,      { { "mode", 1.0f }, { "time", 420.0f }, { "feedback", 35.0f }, { "mix", 25.0f },
                                                 { "mod", 20.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 2.0f }, { "decay", 3.5f }, { "predelay", 40.0f }, { "mix", 25.0f } } } },
              { { "level", 4.5f }, { "threshold", -26.0f }, { "ratio", 2.5f }, { "attack", 20.0f }, { "release", 250.0f }, { "makeup", 6.0f } } },

            // Прог-интерлюдия: прозрачный клин, медленный хорус, ping-pong; B: + квинта для аккордов-пэдов
            { "Prog Clean Interlude", "Classics",
              { { CompressorProcessor::typeId, { { "threshold", -30.0f }, { "ratio", 4.0f }, { "attack", 8.0f }, { "makeup", 7.0f } } },
                { CabinetProcessor::typeId,    { { "model", 3.0f }, { "level", 9.0f } } },
                { EqProcessor::typeId,         { { "lowcut", 90.0f }, { "mid1Freq", 350.0f }, { "mid1Gain", -2.0f },
                                                 { "highFreq", 5000.0f }, { "highGain", 2.0f }, { "highcut", 15000.0f } } },
                { HarmonizerProcessor::typeId, { { EffectBase::enabledParameterId, 0.0f }, { "key", 4.0f }, { "scale", 1.0f },
                                                 { "voice1", 8.0f }, { "voice2", 0.0f }, { "mix", 45.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { ModulationProcessor::typeId, { { "mode", 0.0f }, { "rate", 0.3f }, { "depth", 45.0f }, { "mix", 35.0f } } },
                { DelayProcessor::typeId,      { { "mode", 2.0f }, { "time", 330.0f }, { "feedback", 30.0f }, { "mix", 20.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 1.0f }, { "decay", 2.5f }, { "mix", 22.0f } } } },
              { { "level", 2.5f }, { "threshold", -26.0f }, { "ratio", 2.5f }, { "attack", 20.0f }, { "release", 250.0f }, { "makeup", 6.0f } } },

            // ===== Experimental ================================================
            // Звуковой дизайн: гитара как синтезатор, инопланетяне и подводные миры

            // Каскад октав: октава вниз в основной цепочке, две октавы вверх в параллели
            { "Octave Cascade", "Experimental",
              { { NoiseGateProcessor::typeId,  { { "threshold", -60.0f }, { "hold", 40.0f }, { "release", 150.0f } } },
                { PitchProcessor::typeId,      { { "shift", -12.0f }, { "mix", 50.0f }, { "tone", 5000.0f } } },
                { DistortionProcessor::typeId, { { "model", 0.0f }, { "gain", 34.0f }, { "tight", 90.0f }, { "bass", 1.0f },
                                                 { "mid", 2.0f }, { "treble", 1.0f }, { "presence", 1.0f }, { "level", -12.5f } } },
                { CabinetProcessor::typeId,    {} },
                { DelayProcessor::typeId,      { { "mode", 2.0f }, { "time", 375.0f }, { "feedback", 40.0f }, { "mix", 22.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 2.0f }, { "decay", 4.0f }, { "mix", 22.0f } } },
                { PitchProcessor::typeId,      { { "shift", 24.0f }, { "mix", 100.0f }, { "tone", 5000.0f }, { "level", -18.0f } },
                  true } },
              { { "level", -3.0f } } },

            // Под водой: медленный LFO-wah, глубокий хорус, без верхов, гулкий зал
            { "Underwater", "Experimental",
              { { CompressorProcessor::typeId, { { "threshold", -30.0f }, { "ratio", 3.0f }, { "makeup", 6.0f } } },
                { OverdriveProcessor::typeId,  { { "drive", 10.0f }, { "tone", 40.0f }, { "level", -2.0f } } },
                { WahProcessor::typeId,        { { "mode", 2.0f }, { "rate", 0.25f }, { "q", 9.0f }, { "mix", 100.0f } } },
                { CabinetProcessor::typeId,    { { "model", 4.0f }, { "level", 3.0f } } },
                { ModulationProcessor::typeId, { { "mode", 0.0f }, { "rate", 0.2f }, { "depth", 100.0f }, { "mix", 60.0f } } },
                { EqProcessor::typeId,         { { "lowcut", 60.0f }, { "highcut", 2500.0f }, { "level", 2.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 2.0f }, { "decay", 6.0f }, { "damping", 2000.0f }, { "mix", 40.0f } } } },
              { { "level", 5.0f }, { "threshold", -26.0f }, { "ratio", 2.5f }, { "attack", 20.0f }, { "release", 250.0f }, { "makeup", 6.0f } } },

            // Сигнал с другой планеты: случайные ноты, ring-модулятор в параллели, ping-pong
            { "Alien Transmission", "Experimental",
              { { NoiseGateProcessor::typeId,  { { "threshold", -58.0f }, { "hold", 30.0f }, { "release", 100.0f } } },
                { PitchProcessor::typeId,      { { "shift", 0.0f }, { "mix", 100.0f }, { "tone", 8000.0f },
                                                 { "lfo", 7.0f }, { "lfoRate", 6.0f }, { "lfoDepth", 7.0f } } },
                { OverdriveProcessor::typeId,  { { "drive", 18.0f }, { "tone", 60.0f }, { "level", -6.0f } } },
                { CabinetProcessor::typeId,    { { "model", 4.0f } } },
                { DelayProcessor::typeId,      { { "mode", 2.0f }, { "time", 280.0f }, { "feedback", 50.0f }, { "mix", 28.0f },
                                                 { "mod", 40.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 2.0f }, { "decay", 5.0f }, { "mix", 25.0f } } },
                { ChaosProcessor::typeId,      { { "fuzz", 20.0f }, { "bits", 10.0f }, { "rate", 2.0f },
                                                 { "ring", 900.0f }, { "ringMix", 85.0f }, { "gate", -45.0f },
                                                 { "level", -26.0f } }, true } },
              { { "level", 1.0f } } },

            // Стеклянная гармоника: октава и квинта вверх по ладу, хрупкий клин и длинная пластина
            { "Glass Harmonica", "Experimental",
              { { CompressorProcessor::typeId, { { "threshold", -30.0f }, { "ratio", 4.0f }, { "makeup", 7.0f } } },
                { CabinetProcessor::typeId,    { { "model", 4.0f }, { "level", 9.0f } } },
                { HarmonizerProcessor::typeId, { { "key", 4.0f }, { "scale", 0.0f }, { "voice1", 10.0f }, { "voice2", 8.0f },
                                                 { "mix", 60.0f } } },
                { EqProcessor::typeId,         { { "lowcut", 200.0f }, { "highFreq", 6000.0f }, { "highGain", 3.0f } } },
                { ModulationProcessor::typeId, { { "mode", 0.0f }, { "rate", 1.2f }, { "depth", 30.0f }, { "mix", 30.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 1.0f }, { "decay", 6.0f }, { "predelay", 30.0f }, { "mix", 35.0f } } } },
              { { "level", 1.0f }, { "threshold", -26.0f }, { "ratio", 2.5f }, { "attack", 20.0f }, { "release", 250.0f }, { "makeup", 6.0f } } },

            // Призрак терменвокса: широкое вибрато высоты, мягкий перегруз, пластина
            { "Theremin Ghost", "Experimental",
              { { NoiseGateProcessor::typeId,  { { "threshold", -64.0f }, { "hold", 60.0f }, { "release", 250.0f } } },
                { CompressorProcessor::typeId, { { "threshold", -30.0f }, { "ratio", 4.0f }, { "attack", 20.0f }, { "makeup", 6.0f } } },
                { PitchProcessor::typeId,      { { "shift", 0.0f }, { "mix", 100.0f }, { "tone", 4000.0f },
                                                 { "lfo", 1.0f }, { "lfoRate", 5.5f }, { "lfoDepth", -0.6f } } },
                { OverdriveProcessor::typeId,  { { "drive", 16.0f }, { "tone", 35.0f }, { "level", -5.0f } } },
                { CabinetProcessor::typeId,    { { "model", 4.0f } } },
                { EqProcessor::typeId,         { { "lowcut", 200.0f }, { "mid1Freq", 1000.0f }, { "mid1Gain", 3.0f }, { "highcut", 5000.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 1.0f }, { "decay", 4.0f }, { "predelay", 40.0f }, { "mix", 30.0f } } } },
              { { "level", 2.0f } } },

            // Рубленый гейт: тремоло-квадрат на хай-гейне, звук нарезан как синт-секвенция; B: статтер 1/16
            { "Gated Chop", "Experimental",
              { { NoiseGateProcessor::typeId,  { { "threshold", -52.0f }, { "hold", 15.0f }, { "release", 30.0f } } },
                { DistortionProcessor::typeId, { { "model", 4.0f }, { "gain", 42.0f }, { "tight", 150.0f }, { "bass", 2.0f },
                                                 { "mid", -2.0f }, { "treble", 3.0f }, { "presence", 3.0f }, { "level", -13.5f } } },
                { CabinetProcessor::typeId,    { { "model", 1.0f } } },
                { ModulationProcessor::typeId, { { "mode", 3.0f }, { "rate", 8.0f }, { "depth", 100.0f } } },
                { GlitchProcessor::typeId,     { { EffectBase::enabledParameterId, 0.0f }, { "mode", 0.0f }, { "sync", 1.0f },
                                                 { "division", 4.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 0.0f }, { "decay", 0.9f }, { "mix", 12.0f } } } },
              { { "level", -1.5f } },
              { { "level", -4.0f } } },

            // Подземный толчок: делитель на две октавы и 808 в параллели, сухая гитара сверху
            { "Sub Quake", "Experimental",
              { { NoiseGateProcessor::typeId,  { { "threshold", -50.0f }, { "hold", 20.0f }, { "release", 40.0f } } },
                { DistortionProcessor::typeId, { { "model", 4.0f }, { "gain", 40.0f }, { "tight", 200.0f }, { "bass", 0.0f },
                                                 { "mid", -3.0f }, { "treble", 3.0f }, { "presence", 4.0f }, { "level", -14.0f } } },
                { CabinetProcessor::typeId,    { { "model", 1.0f } } },
                { EqProcessor::typeId,         { { "lowcut", 120.0f }, { "mid2Freq", 2500.0f }, { "mid2Gain", 2.0f }, { "highcut", 9000.0f } } },
                { SubProcessor::typeId,        { { "mode", 0.0f }, { "octave", -2.0f }, { "level", -10.0f }, { "drive", 50.0f },
                                                 { "tone", 80.0f }, { "punch", 6.0f }, { "decay", 700.0f }, { "threshold", -50.0f } },
                  true },
                { SubProcessor::typeId,        { { "mode", 2.0f }, { "octave", -1.0f }, { "level", -16.0f }, { "drive", 80.0f },
                                                 { "tone", 160.0f }, { "decay", 250.0f }, { "threshold", -50.0f } },
                  true } },
              { { "level", -2.5f }, { "threshold", -18.0f }, { "ratio", 4.0f }, { "attack", 15.0f }, { "release", 150.0f }, { "makeup", 3.0f } } },

            // Бесконечный орган: октава вниз и вверх по ладу, хорус; B: Freeze - держит аккорд, играешь поверх
            { "Endless Organ", "Experimental",
              { { CompressorProcessor::typeId, { { "threshold", -30.0f }, { "ratio", 4.0f }, { "attack", 15.0f }, { "makeup", 6.0f } } },
                { HarmonizerProcessor::typeId, { { "key", 4.0f }, { "scale", 1.0f }, { "voice1", 1.0f }, { "voice2", 10.0f },
                                                 { "mix", 55.0f } } },
                { OverdriveProcessor::typeId,  { { "drive", 8.0f }, { "tone", 45.0f }, { "level", 0.0f } } },
                { CabinetProcessor::typeId,    { { "model", 4.0f }, { "level", 3.0f } } },
                { ModulationProcessor::typeId, { { "mode", 0.0f }, { "rate", 5.5f }, { "depth", 35.0f }, { "mix", 45.0f } } },
                { GlitchProcessor::typeId,     { { EffectBase::enabledParameterId, 0.0f }, { "mode", 2.0f }, { "mix", 60.0f },
                                                 { "fade", 2000.0f }, { "tone", 6000.0f } },
                  false, { { EffectBase::enabledParameterId, 1.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 2.0f }, { "decay", 5.0f }, { "mix", 28.0f } } } },
              { { "level", 4.0f }, { "threshold", -24.0f }, { "ratio", 3.0f }, { "attack", 20.0f }, { "release", 250.0f }, { "makeup", 4.0f } },
              { { "level", 3.5f } } },

            // Резинка: каждая нота растягивается вверх на квинту (пила с перезапуском), флэнжер
            { "Rubber Band", "Experimental",
              { { NoiseGateProcessor::typeId,  { { "threshold", -56.0f }, { "hold", 30.0f }, { "release", 80.0f } } },
                { PitchProcessor::typeId,      { { "shift", 0.0f }, { "mix", 100.0f }, { "tone", 7000.0f },
                                                 { "lfo", 4.0f }, { "lfoRate", 1.2f }, { "lfoDepth", 7.0f }, { "retrig", 1.0f } } },
                { DistortionProcessor::typeId, { { "model", 0.0f }, { "gain", 38.0f }, { "tight", 120.0f }, { "bass", 1.0f },
                                                 { "mid", 1.0f }, { "treble", 2.0f }, { "presence", 2.0f }, { "level", -13.0f } } },
                { CabinetProcessor::typeId,    {} },
                { ModulationProcessor::typeId, { { "mode", 1.0f }, { "rate", 0.4f }, { "depth", 60.0f }, { "feedback", 50.0f },
                                                 { "mix", 50.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 0.0f }, { "decay", 1.0f }, { "mix", 12.0f } } } },
              { { "level", -3.5f } } },

            // Кротовая нора: каждая нота пикирует на октаву, флэнжер-воронка, 12-секундный зал
            { "Wormhole", "Experimental",
              { { NoiseGateProcessor::typeId,  { { "threshold", -60.0f }, { "hold", 50.0f }, { "release", 200.0f } } },
                { DistortionProcessor::typeId, { { "model", 3.0f }, { "gain", 40.0f }, { "tight", 60.0f }, { "bass", 3.0f },
                                                 { "mid", 0.0f }, { "treble", 0.0f }, { "presence", 1.0f }, { "level", -7.0f } } },
                { PitchProcessor::typeId,      { { "shift", -12.0f }, { "mode", 1.0f }, { "time", 1500.0f }, { "sens", -45.0f },
                                                 { "mix", 100.0f }, { "tone", 6000.0f } } },
                { CabinetProcessor::typeId,    { { "model", 2.0f } } },
                { ModulationProcessor::typeId, { { "mode", 1.0f }, { "rate", 0.08f }, { "depth", 100.0f }, { "feedback", -85.0f },
                                                 { "mix", 70.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 2.0f }, { "decay", 12.0f }, { "size", 100.0f }, { "damping", 3500.0f },
                                                 { "mix", 38.0f } } } },
              { { "level", 1.0f }, { "threshold", -20.0f }, { "ratio", 4.0f }, { "attack", 20.0f }, { "release", 300.0f }, { "makeup", 3.0f } } },

            // Хор призраков: голоса на октаву вниз и квинту вверх, глубокий хорус и бесконечный зал
            { "Ghost Choir", "Experimental",
              { { NoiseGateProcessor::typeId,  { { "threshold", -68.0f }, { "release", 250.0f } } },
                { CompressorProcessor::typeId, { { "threshold", -30.0f }, { "ratio", 3.0f }, { "attack", 25.0f }, { "makeup", 6.0f } } },
                { HarmonizerProcessor::typeId, { { "key", 4.0f }, { "scale", 1.0f }, { "voice1", 1.0f }, { "voice2", 8.0f },
                                                 { "mix", 70.0f } } },
                { CabinetProcessor::typeId,    { { "model", 4.0f }, { "level", 8.0f } } },
                { EqProcessor::typeId,         { { "lowcut", 120.0f }, { "highcut", 6000.0f } } },
                { ModulationProcessor::typeId, { { "mode", 0.0f }, { "rate", 0.25f }, { "depth", 90.0f }, { "mix", 55.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 2.0f }, { "decay", 14.0f }, { "predelay", 80.0f }, { "size", 100.0f },
                                                 { "mod", 70.0f }, { "mix", 50.0f } } } },
              { { "level", 1.5f }, { "threshold", -26.0f }, { "ratio", 2.5f }, { "attack", 20.0f }, { "release", 250.0f }, { "makeup", 6.0f } } },

            // Рой комаров: ring-модулятор на высокой частоте, быстрый LFO-wah, случайные шаги высоты
            { "Mosquito Swarm", "Experimental",
              { { NoiseGateProcessor::typeId,  { { "threshold", -54.0f }, { "hold", 20.0f }, { "release", 60.0f } } },
                { PitchProcessor::typeId,      { { "shift", 12.0f }, { "mix", 60.0f }, { "tone", 9000.0f },
                                                 { "lfo", 7.0f }, { "lfoRate", 14.0f }, { "lfoDepth", 3.0f } } },
                { WahProcessor::typeId,        { { "mode", 2.0f }, { "rate", 8.0f }, { "q", 12.0f }, { "mix", 100.0f } } },
                { DistortionProcessor::typeId, { { "model", 0.0f }, { "gain", 36.0f }, { "tight", 200.0f }, { "bass", -4.0f },
                                                 { "mid", 2.0f }, { "treble", 3.0f }, { "presence", 2.0f }, { "level", -13.0f } } },
                { CabinetProcessor::typeId,    {} },
                { ChaosProcessor::typeId,      { { "fuzz", 30.0f }, { "bits", 12.0f }, { "rate", 1.0f },
                                                 { "ring", 1800.0f }, { "ringMix", 100.0f }, { "gate", -40.0f },
                                                 { "level", -26.0f } }, true } },
              { { "level", -2.5f } } },

            // Музыкальная шкатулка: две октавы вверх, лёгкое тремоло, ping-pong и пластина
            { "Music Box", "Experimental",
              { { CompressorProcessor::typeId, { { "threshold", -32.0f }, { "ratio", 4.0f }, { "attack", 3.0f }, { "makeup", 7.0f } } },
                { PitchProcessor::typeId,      { { "shift", 24.0f }, { "mix", 100.0f }, { "tone", 8000.0f } } },
                { CabinetProcessor::typeId,    { { "model", 4.0f }, { "level", 9.0f } } },
                { EqProcessor::typeId,         { { "lowcut", 300.0f }, { "highcut", 10000.0f } } },
                { ModulationProcessor::typeId, { { "mode", 3.0f }, { "rate", 4.0f }, { "depth", 25.0f } } },
                { DelayProcessor::typeId,      { { "mode", 2.0f }, { "time", 250.0f }, { "feedback", 35.0f }, { "mix", 24.0f } } },
                { ReverbProcessor::typeId,     { { "mode", 1.0f }, { "decay", 3.0f }, { "mix", 28.0f } } } },
              { { "level", 4.0f }, { "threshold", -26.0f }, { "ratio", 2.5f }, { "attack", 20.0f }, { "release", 250.0f }, { "makeup", 6.0f } } },

            // Лазер: каждая атака взлетает на две октавы, флэнжер и короткий ping-pong; B: падение вниз
            { "Sci-Fi Laser", "Experimental",
              { { NoiseGateProcessor::typeId,  { { "threshold", -54.0f }, { "hold", 20.0f }, { "release", 60.0f } } },
                { DistortionProcessor::typeId, { { "model", 0.0f }, { "gain", 40.0f }, { "tight", 150.0f }, { "bass", 1.0f },
                                                 { "mid", 0.0f }, { "treble", 3.0f }, { "presence", 3.0f }, { "level", -14.0f } } },
                { PitchProcessor::typeId,      { { "shift", 24.0f }, { "mode", 2.0f }, { "time", 90.0f }, { "sens", -42.0f },
                                                 { "mix", 100.0f }, { "tone", 9000.0f } },
                  false, { { "shift", -24.0f }, { "mode", 1.0f }, { "time", 200.0f } } },
                { CabinetProcessor::typeId,    {} },
                { ModulationProcessor::typeId, { { "mode", 1.0f }, { "rate", 2.0f }, { "depth", 70.0f }, { "feedback", 60.0f },
                                                 { "mix", 50.0f } } },
                { DelayProcessor::typeId,      { { "mode", 2.0f }, { "time", 140.0f }, { "feedback", 40.0f }, { "mix", 22.0f } } } },
              { { "level", -3.0f } },
              { { "level", -1.5f } } },

            // ===== Utility =====================================================
            // Заготовка под Tone Match: Load reference -> Learn my tone
            { "Tone Match Template", "Utility",
              { { NoiseGateProcessor::typeId,  { { "threshold", -55.0f }, { "hold", 40.0f }, { "release", 60.0f } } },
                { OverdriveProcessor::typeId,  { { "drive", 3.0f }, { "tone", 70.0f }, { "level", 0.0f } } },
                { DistortionProcessor::typeId, { { "gain", 40.0f }, { "tight", 140.0f }, { "bass", 3.0f },
                                                 { "mid", -4.0f }, { "treble", 2.0f }, { "presence", 2.0f },
                                                 { "level", -14.0f } } },
                { CabinetProcessor::typeId,    {} },
                { ToneMatchProcessor::typeId,  { { "amount", 100.0f }, { "smoothing", 1.0f }, { "level", 0.0f } } } },
              { { "level", -3.5f } } },

            // Все педали сразу; лишние выключены - удобная стартовая точка
            { "Full Rig", "Utility",
              { { NoiseGateProcessor::typeId,  { { "threshold", -55.0f } } },
                { CompressorProcessor::typeId, { { EffectBase::enabledParameterId, 0.0f } } },
                { WahProcessor::typeId,        { { EffectBase::enabledParameterId, 0.0f } } },
                { OverdriveProcessor::typeId,  { { "drive", 3.0f }, { "tone", 70.0f }, { "level", 0.0f } } },
                { DistortionProcessor::typeId, {} },
                { CabinetProcessor::typeId,    {} },
                { EqProcessor::typeId,         { { EffectBase::enabledParameterId, 0.0f } } },
                { ToneMatchProcessor::typeId,  { { EffectBase::enabledParameterId, 0.0f } } },
                { PitchProcessor::typeId,      { { EffectBase::enabledParameterId, 0.0f } } },
                { HarmonizerProcessor::typeId, { { EffectBase::enabledParameterId, 0.0f } } },
                { ModulationProcessor::typeId, { { EffectBase::enabledParameterId, 0.0f } } },
                { GlitchProcessor::typeId,     { { EffectBase::enabledParameterId, 0.0f } } },
                { DelayProcessor::typeId,      { { EffectBase::enabledParameterId, 0.0f } } },
                { ReverbProcessor::typeId,     { { EffectBase::enabledParameterId, 0.0f } } },
                { SubProcessor::typeId,        { { EffectBase::enabledParameterId, 0.0f } }, true },
                { ChaosProcessor::typeId,      { { EffectBase::enabledParameterId, 0.0f } }, true } },
              { { "level", -4.0f } } },
        };

        return presets;
    }

    const juce::Identifier presetNameAttr { "presetName" };

    // Совпадает ли цепочка с эталоном старой версии. Параметры, которых в старой версии
    // ещё не было (например, LFO у Pitch), не учитываются
    bool matchesLegacyBaseline(juce::XmlElement current, const juce::XmlElement& legacy)
    {
        auto stripNewParameters = [](juce::XmlElement* params, const juce::XmlElement* reference)
        {
            if (params == nullptr || reference == nullptr)
                return;

            for (int i = params->getNumChildElements(); --i >= 0;)
            {
                auto* param = params->getChildElement(i);

                // Только параметры; блок снапшота сравнивается как есть
                if (param->hasTagName("PARAM")
                    && reference->getChildByAttribute("id", param->getStringAttribute("id")) == nullptr)
                    params->removeChildElement(param, true);
            }
        };

        auto* currentChild = current.getFirstChildElement();
        auto* legacyChild  = legacy.getFirstChildElement();

        while (currentChild != nullptr && legacyChild != nullptr)
        {
            stripNewParameters(currentChild->getFirstChildElement(), legacyChild->getFirstChildElement());
            currentChild = currentChild->getNextElement();
            legacyChild  = legacyChild->getNextElement();
        }

        return current.isEquivalentTo(&legacy, false);
    }

    // Каноничный эталон до v0.7 (дорожки main / parallel, <SNAPSHOT> = B) -> текущий вид:
    // маршрут как в AudioEngine::upgradeRackState, снапшот B -> <SCENE index="1">
    std::unique_ptr<juce::XmlElement> upgradeCanonicalBaseline(const juce::XmlElement& legacy)
    {
        auto upgraded = AudioEngine::upgradeRackState(legacy);

        auto convert = [](juce::XmlElement* holder)
        {
            if (holder == nullptr)
                return;

            auto* params = holder->getFirstChildElement();

            if (params == nullptr)
                return;

            if (auto* snapshot = params->getChildByName("SNAPSHOT"))
            {
                auto scene = std::make_unique<juce::XmlElement>("SCENE");
                scene->setAttribute("index", 1);

                for (int i = 0; i < snapshot->getNumAttributes(); ++i)
                    scene->setAttribute(snapshot->getAttributeName(i), snapshot->getAttributeValue(i));

                params->replaceChildElement(snapshot, scene.release());
            }
        };

        for (auto* effect : upgraded->getChildWithTagNameIterator("Effect"))
            convert(effect);

        convert(upgraded->getChildByName("Master"));
        return upgraded;
    }

    // Снапшот B заводского пресета: значения A + отличия B, нормированные 0..1
    // (формат EffectBase::saveState). Диапазоны параметров берём у временного экземпляра эффекта
    std::unique_ptr<juce::XmlElement> createSnapshotXml(EffectBase& effect, const ParameterList& a, const ParameterList& b)
    {
        auto setAll = [&effect](const ParameterList& values)
        {
            for (const auto& [id, value] : values)
                if (auto* parameter = effect.getValueTreeState().getParameter(id))
                    parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
        };

        setAll(a);
        setAll(b);

        auto xml = std::make_unique<juce::XmlElement>("SNAPSHOT");

        for (const auto& [id, value] : effect.captureParameters())
            xml->setAttribute(id, (double) value);

        return xml;
    }

    std::unique_ptr<juce::XmlElement> createSnapshotXml(const char* typeId, const ParameterList& a, const ParameterList& b)
    {
        auto effect = EffectRegistry::create(typeId);
        return effect != nullptr ? createSnapshotXml(*effect, a, b) : nullptr;
    }

    // Состояние процессора для пресета v0.7: все параметры сцены 1 (PARAM, в единицах)
    // и <SCENE index=k> со значениями каждой следующей сцены. Каждая сцена - со свежего экземпляра:
    // отличия одной сцены не переходят в другую
    std::unique_ptr<juce::XmlElement> createSceneParams(const std::function<std::unique_ptr<EffectBase>()>& make,
                                                        const ParameterList& a, const ParameterList& second,
                                                        const std::vector<ParameterList>& more, int sceneCount)
    {
        auto setAll = [](EffectBase& effect, const ParameterList& values)
        {
            for (const auto& [id, value] : values)
                if (auto* parameter = effect.getValueTreeState().getParameter(id))
                    parameter->setValueNotifyingHost(parameter->convertTo0to1(value));
        };

        auto base = make();

        if (base == nullptr)
            return nullptr;

        setAll(*base, a);

        auto params = std::make_unique<juce::XmlElement>("PARAMS");

        for (auto* parameter : base->getParameters())
        {
            if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(parameter))
            {
                auto* param = params->createNewChildElement("PARAM");
                param->setAttribute("id", ranged->getParameterID());
                param->setAttribute("value", (double) ranged->convertFrom0to1(ranged->getValue()));
            }
        }

        for (int scene = 1; scene < sceneCount; ++scene)
        {
            auto copy = make();
            setAll(*copy, a);
            setAll(*copy, sceneDiff(second, more, scene));

            auto* xml = params->createNewChildElement("SCENE");
            xml->setAttribute("index", scene);

            for (const auto& [id, value] : copy->captureParameters())
                xml->setAttribute(id, (double) value);
        }

        return params;
    }
}


namespace
{
    // Состав цепочки для вычисления тегов (и для factory, и для user-пресетов)
    struct EffectInfo
    {
        juce::String type;
        bool enabled = true;
        std::map<juce::String, float> params;   // в единицах параметра

        float get(const char* id, float fallback) const
        {
            const auto it = params.find(id);
            return it != params.end() ? it->second : fallback;
        }
    };

    juce::StringArray deriveTags(const std::vector<EffectInfo>& chain, const juce::String& name, bool hasSnapshots)
    {
        auto find = [&chain](const char* type) -> const EffectInfo*
        {
            for (const auto& e : chain)
                if (e.type == type)
                    return &e;
            return nullptr;
        };

        // Значения по умолчанию - как у самих эффектов (Distortion gain 38 dB, Overdrive drive 12 dB)
        const auto* distortion = find(DistortionProcessor::typeId);
        const auto* overdrive  = find(OverdriveProcessor::typeId);
        const float gain  = distortion != nullptr && distortion->enabled ? distortion->get("gain", 38.0f) : -1.0f;
        const float drive = overdrive  != nullptr && overdrive->enabled  ? overdrive->get("drive", 12.0f) : -1.0f;

        const bool clean  = gain < 0.0f && drive < 15.0f;
        const bool crunch = ! clean && gain <= 30.0f;

        juce::StringArray tags;
        tags.add(clean ? "clean" : crunch ? "crunch" : "high-gain");

        bool lead = false;
        for (const char* word : { "lead", "solo", "scream", "squeal", "siren" })
            lead = lead || name.containsIgnoreCase(word);

        if (lead)        tags.add("lead");
        else if (! clean) tags.add("rhythm");

        if (find(PitchProcessor::typeId) != nullptr)  tags.add("pitch");
        if (find(SubProcessor::typeId) != nullptr)    tags.add("sub");
        if (find(ChaosProcessor::typeId) != nullptr)  tags.add("chaos");
        if (find(DelayProcessor::typeId) != nullptr)  tags.add("delay");
        if (find(ReverbProcessor::typeId) != nullptr) tags.add("reverb");

        const auto* reverb = find(ReverbProcessor::typeId);
        const auto* delay  = find(DelayProcessor::typeId);
        const bool ambient = (reverb != nullptr && reverb->enabled
                              && (reverb->get("decay", 2.0f) >= 4.0f || reverb->get("mix", 25.0f) >= 30.0f))
                          || (delay != nullptr && delay->enabled && delay->get("feedback", 35.0f) >= 60.0f);
        if (ambient)
            tags.add("ambient");

        if (hasSnapshots)
        {
            tags.add("scenes");
            tags.add("A/B");   // поиск по старому слову
        }

        return tags;
    }

    std::vector<EffectInfo> describeFactory(const FactoryPreset& preset)
    {
        std::vector<EffectInfo> chain;

        for (const auto& spec : preset.chain)
        {
            EffectInfo info;
            info.type = spec.typeId;

            for (const auto& [id, value] : spec.parameters)
                info.params[id] = value;

            info.enabled = info.get(EffectBase::enabledParameterId, 1.0f) > 0.5f;
            chain.push_back(std::move(info));
        }

        return chain;
    }

    bool hasFactorySnapshots(const FactoryPreset& preset)
    {
        return factorySceneCount(preset) > 1;
    }

    juce::StringArray parseTagList(const juce::String& text)
    {
        juce::StringArray tags;
        tags.addTokens(text, ",;", "\"");
        tags.trim();
        tags.removeEmptyStrings();
        tags.removeDuplicates(true);
        return tags;
    }

    const juce::Identifier tagsAttr       { "tags" };
    const juce::Identifier favouritesTag  { "GuitarTXFavourites" };
    constexpr const char*  favouritesFile = "favourites.xml";
    const juce::Identifier libraryTag     { "GuitarTXLibrary" };
    constexpr const char*  libraryFile    = "library.xml";
}

//==============================================================================
juce::String PresetManager::Preset::getKey() const
{
    if (isFactory)
        return "factory:" + name;

    return "user:" + (folder.isEmpty() ? name : folder + "/" + name);
}

//==============================================================================
PresetManager::PresetManager(AudioEngine& engineToUse, juce::File userDirectoryToUse)
    : engine(engineToUse),
      userDirectory(userDirectoryToUse == juce::File() ? getPresetDirectory() : userDirectoryToUse)
{
    loadFavourites();
    loadLibrarySettings();
}

juce::File PresetManager::getPresetDirectory()
{
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
               .getChildFile("GuitarTX")
               .getChildFile("Presets");
}

juce::String PresetManager::sanitiseName(const juce::String& name)
{
    return juce::File::createLegalFileName(name.trim()).substring(0, 64).trim();
}

juce::String PresetManager::folderOf(const juce::File& file) const
{
    const auto parent = file.getParentDirectory();

    if (parent == userDirectory || ! parent.isAChildOf(userDirectory))
        return {};

    return parent.getRelativePathFrom(userDirectory).replaceCharacter('\\', '/');
}

juce::File PresetManager::folderDirectory(const juce::String& folder) const
{
    // Только вложенные папки: ".." и абсолютные пути отбрасываются
    juce::StringArray parts;
    parts.addTokens(folder.replaceCharacter('\\', '/'), "/", {});

    auto directory = userDirectory;

    for (const auto& part : parts)
    {
        const auto clean = sanitiseName(part);

        if (clean.isNotEmpty() && clean != "." && clean != "..")
            directory = directory.getChildFile(clean);
    }

    return directory;
}

//==============================================================================
const PresetManager::UserInfo& PresetManager::getUserInfo(const juce::File& file) const
{
    auto& info = userInfoCache[file.getFullPathName()];
    const auto modified = file.getLastModificationTime();

    if (info.modified == modified && modified != juce::Time())
        return info;

    info = {};
    info.modified = modified;

    if (auto xml = juce::XmlDocument::parse(file))
    {
        std::vector<EffectInfo> chain;

        for (auto* effect : xml->getChildWithTagNameIterator("Effect"))
        {
            EffectInfo e;
            e.type = effect->getStringAttribute("type");

            if (auto* params = effect->getFirstChildElement())
            {
                // Нет value - параметр ни разу не менялся и стоит по умолчанию
                for (auto* param : params->getChildWithTagNameIterator("PARAM"))
                    if (param->hasAttribute("value"))
                        e.params[param->getStringAttribute("id")] = (float) param->getDoubleAttribute("value");

                info.hasSnapshots = info.hasSnapshots || params->getChildByName("SNAPSHOT") != nullptr
                                                      || params->getChildByName("SCENE") != nullptr;
            }

            e.enabled = e.get(EffectBase::enabledParameterId, 1.0f) > 0.5f;
            chain.push_back(std::move(e));
        }

        info.userTags = parseTagList(xml->getStringAttribute(tagsAttr));
        info.tags     = deriveTags(chain, file.getFileNameWithoutExtension(), info.hasSnapshots);

        for (const auto& tag : info.userTags)
            info.tags.addIfNotAlreadyThere(tag, true);
    }

    return info;
}

std::vector<PresetManager::Preset> PresetManager::getPresets() const
{
    std::vector<Preset> result;

    for (const auto& factory : getFactoryPresets())
    {
        Preset preset;
        preset.name         = factory.name;
        preset.isFactory    = true;
        preset.category     = factory.category;
        preset.hasSnapshots = hasFactorySnapshots(factory);
        preset.tags         = deriveTags(describeFactory(factory), preset.name, preset.hasSnapshots);
        result.push_back(std::move(preset));
    }

    auto files = userDirectory.findChildFiles(juce::File::findFiles, true, juce::String("*") + fileExtension);

    // Корень, затем подпапки; внутри - по алфавиту
    std::sort(files.begin(), files.end(), [this](const juce::File& a, const juce::File& b)
    {
        const auto folderA = folderOf(a), folderB = folderOf(b);

        if (folderA != folderB)
            return folderA.isEmpty() || (! folderB.isEmpty() && folderA.compareNatural(folderB) < 0);

        return a.getFileNameWithoutExtension().compareNatural(b.getFileNameWithoutExtension()) < 0;
    });

    for (const auto& file : files)
    {
        const auto& info = getUserInfo(file);

        Preset preset;
        preset.name         = file.getFileNameWithoutExtension();
        preset.file         = file;
        preset.folder       = folderOf(file);
        preset.tags         = info.tags;
        preset.userTags     = info.userTags;
        preset.hasSnapshots = info.hasSnapshots;
        result.push_back(std::move(preset));
    }

    return result;
}

juce::StringArray PresetManager::getUserFolders() const
{
    juce::StringArray folders;

    for (const auto& directory : userDirectory.findChildFiles(juce::File::findDirectories, true))
        folders.add(directory.getRelativePathFrom(userDirectory).replaceCharacter('\\', '/'));

    folders.sortNatural();
    return folders;
}

bool PresetManager::userPresetExists(const juce::String& name, const juce::String& folder) const
{
    return folderDirectory(folder).getChildFile(sanitiseName(name) + fileExtension).existsAsFile();
}

bool PresetManager::matchesSearch(const Preset& preset, const juce::String& query)
{
    juce::StringArray words;
    words.addTokens(query, " ,", "\"");
    words.removeEmptyStrings();

    for (const auto& word : words)
    {
        bool found = preset.name.containsIgnoreCase(word)
                  || preset.category.containsIgnoreCase(word)
                  || preset.folder.containsIgnoreCase(word);

        for (const auto& tag : preset.tags)
            found = found || tag.containsIgnoreCase(word);

        if (! found)
            return false;
    }

    return true;
}

//==============================================================================
// Избранное
//==============================================================================
juce::String PresetManager::sortModeName(SortMode mode)
{
    switch (mode)
    {
        case SortMode::library: return "Library order";
        case SortMode::name:    return "Name";
        case SortMode::genre:   return "Genre";
    }

    return {};
}

juce::String PresetManager::getGenre(const Preset& preset)
{
    if (preset.isFactory)
        return preset.category;

    return preset.folder.isNotEmpty() ? preset.folder : juce::String("User");
}

void PresetManager::sortPresets(std::vector<Preset>& presets, SortMode mode)
{
    if (mode == SortMode::library)
        return;

    auto byName = [](const Preset& a, const Preset& b)
    {
        const int order = a.name.compareNatural(b.name);

        if (order != 0)
            return order < 0;

        return a.isFactory && ! b.isFactory;   // одноимённые: factory первым
    };

    if (mode == SortMode::name)
    {
        std::stable_sort(presets.begin(), presets.end(), byName);
        return;
    }

    std::stable_sort(presets.begin(), presets.end(), [&byName](const Preset& a, const Preset& b)
    {
        const int order = getGenre(a).compareNatural(getGenre(b));
        return order != 0 ? order < 0 : byName(a, b);
    });
}

void PresetManager::setSortMode(SortMode mode)
{
    if (mode == sortMode)
        return;

    sortMode = mode;

    juce::XmlElement xml(libraryTag);
    xml.setAttribute("sort", mode == SortMode::name ? "name" : mode == SortMode::genre ? "genre" : "library");

    if (userDirectory.createDirectory())
        xml.writeTo(userDirectory.getChildFile(libraryFile));
}

void PresetManager::loadLibrarySettings()
{
    sortMode = SortMode::library;

    if (auto xml = juce::XmlDocument::parse(userDirectory.getChildFile(libraryFile)))
    {
        if (xml->hasTagName(libraryTag))
        {
            const auto sort = xml->getStringAttribute("sort");
            sortMode = sort == "name" ? SortMode::name : sort == "genre" ? SortMode::genre : SortMode::library;
        }
    }
}

juce::StringArray PresetManager::validateFactoryPresets() const
{
    juce::StringArray problems, names;

    auto checkValues = [&problems](const juce::String& where, EffectBase& effect, const ParameterList& values)
    {
        for (const auto& [id, value] : values)
        {
            auto* parameter = dynamic_cast<juce::RangedAudioParameter*>(effect.getValueTreeState().getParameter(id));

            if (parameter == nullptr)
            {
                problems.add(where + ": unknown parameter '" + id + "'");
                continue;
            }

            const auto& range = parameter->getNormalisableRange();

            if (value < range.start - 1.0e-4f || value > range.end + 1.0e-4f)
                problems.add(where + ": " + id + " = " + juce::String(value) + " outside "
                             + juce::String(range.start) + ".." + juce::String(range.end));
        }
    };

    for (const auto& preset : getFactoryPresets())
    {
        const juce::String name(preset.name);

        if (names.contains(name))
            problems.add("duplicate name '" + name + "'");

        names.add(name);

        if (juce::String(preset.category).isEmpty())
            problems.add(name + ": no category");

        std::map<juce::String, int> laneCounts;

        for (const auto& spec : preset.chain)
        {
            const auto where = name + " / " + spec.typeId;
            auto effect = EffectRegistry::create(spec.typeId);

            if (effect == nullptr)
            {
                problems.add(where + ": unknown pedal");
                continue;
            }

            const juce::String lane = spec.lane != nullptr ? juce::String(spec.lane) : spec.parallel ? juce::String("b") : juce::String("main");

            if (lane != "main" && lane != "a" && lane != "b" && lane != "post")
                problems.add(where + ": unknown lane '" + lane + "'");

            if (spec.lane != nullptr && ! preset.route.split)
                problems.add(where + ": lane without a split");

            if (spec.lane != nullptr && spec.parallel)
                problems.add(where + ": both lane and parallel");

            if (EffectRegistry::isParallelOnly(spec.typeId) && lane != "a" && lane != "b")
                problems.add(where + ": parallel-only pedal outside paths A / B");

            ++laneCounts[lane];
            checkValues(where, *effect, spec.parameters);
            checkValues(where + " (scene 2)", *effect, spec.snapshotB);

            for (size_t i = 0; i < spec.moreScenes.size(); ++i)
                checkValues(where + " (scene " + juce::String((int) i + 3) + ")", *effect, spec.moreScenes[i]);
        }

        for (const auto& [lane, count] : laneCounts)
            if (count > AudioEngine::maxEffects)
                problems.add(name + ": too many pedals on " + lane);

        if (preset.route.split)
        {
            SplitProcessor splitter;
            MergeProcessor merger;
            checkValues(name + " / split", splitter, preset.route.splitParams);
            checkValues(name + " / merge", merger, preset.route.mergeParams);

            for (const auto& diff : preset.route.mergeScenes)
                checkValues(name + " / merge (scene)", merger, diff);
        }
        else if (! preset.route.mergeScenes.empty())
            problems.add(name + ": merge scenes without a split");

        if (preset.sceneNames.size() > (size_t) EffectBase::numScenes)
            problems.add(name + ": too many scene names");

        if (! preset.masterB.empty() && preset.master.empty())
            problems.add(name + " / master: snapshot B without master settings");

        ParameterList masterValues = preset.master;
        masterValues.insert(masterValues.end(), preset.masterB.begin(), preset.masterB.end());

        for (const auto& diff : preset.masterScenes)
            masterValues.insert(masterValues.end(), diff.begin(), diff.end());

        for (const auto& [id, value] : masterValues)
        {
            juce::RangedAudioParameter* parameter = nullptr;

            for (auto* candidate : engine.getMaster().getParameters())
                if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(candidate))
                    if (ranged->getParameterID() == id)
                        parameter = ranged;

            if (parameter == nullptr)
                problems.add(name + " / master: unknown parameter '" + juce::String(id) + "'");
            else if (! parameter->getNormalisableRange().getRange().contains(value)
                     && value != parameter->getNormalisableRange().end)
                problems.add(name + " / master: " + juce::String(id) + " = " + juce::String(value) + " out of range");
        }
    }

    return problems;
}

void PresetManager::loadFavourites()
{
    favourites.clear();

    if (auto xml = juce::XmlDocument::parse(userDirectory.getChildFile(favouritesFile)))
        if (xml->hasTagName(favouritesTag))
            for (auto* child : xml->getChildWithTagNameIterator("Preset"))
                favourites.addIfNotAlreadyThere(child->getStringAttribute("key"));
}

void PresetManager::saveFavourites() const
{
    juce::XmlElement xml(favouritesTag);

    for (const auto& key : favourites)
        xml.createNewChildElement("Preset")->setAttribute("key", key);

    if (userDirectory.createDirectory())
        xml.writeTo(userDirectory.getChildFile(favouritesFile));
}

bool PresetManager::isFavourite(const Preset& preset) const
{
    return favourites.contains(preset.getKey());
}

void PresetManager::setFavourite(const Preset& preset, bool shouldBeFavourite)
{
    if (shouldBeFavourite) favourites.addIfNotAlreadyThere(preset.getKey());
    else                   favourites.removeString(preset.getKey());

    saveFavourites();
}

//==============================================================================
// Теги, папки, импорт / экспорт
bool PresetManager::setUserTags(const Preset& preset, const juce::StringArray& tags)
{
    if (preset.isFactory)
        return false;

    auto xml = juce::XmlDocument::parse(preset.file);

    if (xml == nullptr)
        return false;

    juce::StringArray clean;
    for (const auto& tag : tags)
        clean.addArray(parseTagList(tag));
    clean.removeDuplicates(true);

    if (clean.isEmpty()) xml->removeAttribute(tagsAttr);
    else                 xml->setAttribute(tagsAttr, clean.joinIntoString(", "));

    userInfoCache.erase(preset.file.getFullPathName());
    return xml->writeTo(preset.file);
}

bool PresetManager::createFolder(const juce::String& folder)
{
    const auto directory = folderDirectory(folder);
    return directory != userDirectory && directory.createDirectory();
}

bool PresetManager::moveToFolder(const Preset& preset, const juce::String& folder)
{
    if (preset.isFactory || ! preset.file.existsAsFile())
        return false;

    const auto directory = folderDirectory(folder);
    const auto target    = directory.getChildFile(preset.file.getFileName());

    if (target == preset.file)
        return true;

    if (target.exists() || ! directory.createDirectory() || ! preset.file.moveFileTo(target))
        return false;

    const bool favourite = isFavourite(preset);
    favourites.removeString(preset.getKey());

    Preset moved = preset;
    moved.file   = target;
    moved.folder = folderOf(target);

    if (favourite)
        favourites.add(moved.getKey());

    saveFavourites();

    if (! currentIsFactory && currentFile == preset.file)
        currentFile = target;

    userInfoCache.erase(preset.file.getFullPathName());
    return true;
}

PresetManager::ImportResult PresetManager::importPresets(const juce::Array<juce::File>& files)
{
    ImportResult result;

    for (const auto& file : files)
    {
        auto xml = juce::XmlDocument::parse(file);

        if (xml == nullptr || ! xml->hasTagName("GuitarTXRack"))
        {
            result.skipped.add(file.getFileName());
            continue;
        }

        auto base = sanitiseName(xml->getStringAttribute(presetNameAttr, file.getFileNameWithoutExtension()));

        if (base.isEmpty())
            base = "Imported";

        // Совпадающее имя: "Name 2", "Name 3", ...
        auto name = base;
        for (int n = 2; userPresetExists(name); ++n)
            name = base + " " + juce::String(n);

        xml->setAttribute(presetNameAttr, name);

        if (userDirectory.createDirectory() && xml->writeTo(userDirectory.getChildFile(name + fileExtension)))
            result.imported.add(name);
        else
            result.skipped.add(file.getFileName());
    }

    return result;
}

bool PresetManager::exportPreset(const Preset& preset, const juce::File& destination) const
{
    auto xml = loadPresetXml(preset);

    if (xml == nullptr)
        return false;

    xml->setAttribute(presetNameAttr, preset.name);

    const auto target = destination.hasFileExtension(fileExtension) ? destination
                                                                    : destination.withFileExtension(fileExtension);
    return xml->writeTo(target);
}

//==============================================================================
// Заводской пресет v0.7 сразу в текущем формате (createRackState): дорожки, маршрут, сцены, имена
namespace
{
    std::unique_ptr<juce::XmlElement> createRouteFactoryXml(const FactoryPreset& factory)
    {
        const int sceneCount = factorySceneCount(factory);
        static const std::vector<ParameterList> noScenes;

        auto xml = std::make_unique<juce::XmlElement>("GuitarTXRack");
        xml->setAttribute("version", 3);

        for (const auto& spec : factory.chain)
        {
            auto* effect = xml->createNewChildElement("Effect");
            effect->setAttribute("type", spec.typeId);

            if (spec.lane != nullptr)
                effect->setAttribute("lane", spec.lane);
            else if (spec.parallel)
                effect->setAttribute("lane", "b");

            const juce::String typeId(spec.typeId);

            if (auto params = createSceneParams([typeId] { return EffectRegistry::create(typeId); },
                                                spec.parameters, spec.snapshotB, spec.moreScenes, sceneCount))
                effect->addChildElement(params.release());
        }

        if (factory.route.split)
        {
            auto* route = xml->createNewChildElement("Route");
            route->setAttribute("pathB", factory.route.blend ? "blend" : "serial");

            const ParameterList none;
            const auto& mergeScenes = factory.route.mergeScenes;
            const ParameterList& mergeSecond = mergeScenes.empty() ? none : mergeScenes.front();
            const std::vector<ParameterList> mergeMore(mergeScenes.size() > 1 ? mergeScenes.begin() + 1 : mergeScenes.end(),
                                                       mergeScenes.end());

            if (auto params = createSceneParams([] { return std::make_unique<SplitProcessor>(); },
                                                factory.route.splitParams, none, noScenes, sceneCount))
                route->createNewChildElement("Split")->addChildElement(params.release());

            if (auto params = createSceneParams([] { return std::make_unique<MergeProcessor>(); },
                                                factory.route.mergeParams, mergeSecond, mergeMore, sceneCount))
                route->createNewChildElement("Merge")->addChildElement(params.release());
        }

        if (auto params = createSceneParams([] { return std::make_unique<MasterProcessor>(); },
                                            factory.master, factory.masterB, factory.masterScenes, sceneCount))
            xml->createNewChildElement("Master")->addChildElement(params.release());

        if (! factory.sceneNames.empty())
        {
            auto* scenes = xml->createNewChildElement("Scenes");

            for (size_t i = 0; i < factory.sceneNames.size(); ++i)
            {
                auto* scene = scenes->createNewChildElement("Scene");
                scene->setAttribute("index", (int) i);
                scene->setAttribute("name", factory.sceneNames[i]);
            }
        }

        return xml;
    }
}

//==============================================================================
std::unique_ptr<juce::XmlElement> PresetManager::createFactoryXml(const juce::String& name) const
{
    for (const auto& factory : getFactoryPresets())
    {
        if (name != factory.name)
            continue;

        if (isRouteFactory(factory))
            return createRouteFactoryXml(factory);

        auto xml = std::make_unique<juce::XmlElement>("GuitarTXRack");
        xml->setAttribute("version", 2);

        for (const auto& spec : factory.chain)
        {
            auto* effect = xml->createNewChildElement("Effect");
            effect->setAttribute("type", spec.typeId);

            if (spec.parallel)
                effect->setAttribute("lane", "parallel");

            auto* params = effect->createNewChildElement("PARAMS");

            for (const auto& [id, value] : spec.parameters)
            {
                auto* param = params->createNewChildElement("PARAM");
                param->setAttribute("id", id);
                param->setAttribute("value", (double) value);
            }

            if (! spec.snapshotB.empty())
                if (auto snapshot = createSnapshotXml(spec.typeId, spec.parameters, spec.snapshotB))
                    params->addChildElement(snapshot.release());
        }


        if (! factory.master.empty())
        {
            auto params = createMasterParams(factory.master);

            if (! factory.masterB.empty())
            {
                MasterProcessor scratch;   // значения по умолчанию + A + отличия B
                params->addChildElement(createSnapshotXml(scratch, factory.master, factory.masterB).release());
            }

            xml->createNewChildElement("Master")->addChildElement(params.release());
        }

        return xml;
    }

    return nullptr;
}

// Полный набор параметров мастера: значения по умолчанию + переопределения пресета.
// Мастер не пересоздаётся при смене пресета, поэтому неуказанные параметры
// нельзя оставлять как есть - иначе они "протекут" из предыдущего пресета.
std::unique_ptr<juce::XmlElement> PresetManager::createMasterParams(
    const std::vector<std::pair<const char*, float>>& overrides) const
{
    auto params = std::make_unique<juce::XmlElement>("PARAMS");

    for (auto* parameter : engine.getMaster().getParameters())
    {
        auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(parameter);

        if (ranged == nullptr)
            continue;

        float value = ranged->convertFrom0to1(ranged->getDefaultValue());

        for (const auto& [id, overrideValue] : overrides)
            if (ranged->getParameterID() == id)
                value = overrideValue;

        auto* param = params->createNewChildElement("PARAM");
        param->setAttribute("id", ranged->getParameterID());
        param->setAttribute("value", (double) value);
    }

    return params;
}

std::unique_ptr<juce::XmlElement> PresetManager::loadPresetXml(const Preset& preset) const
{
    if (preset.isFactory)
        return createFactoryXml(preset.name);

    return juce::XmlDocument::parse(preset.file);
}

//==============================================================================
juce::File PresetManager::findCurrentImpulse() const
{
    for (int i = 0; i < engine.getNumEffects(); ++i)
        if (auto* cabinet = dynamic_cast<CabinetProcessor*>(engine.getEffect(i)))
            if (cabinet->hasImpulseResponse())
                return cabinet->getImpulseResponseFile();

    return {};
}

void PresetManager::applyFallbackImpulse(const juce::File& impulse)
{
    if (! impulse.existsAsFile())
        return;

    for (int i = 0; i < engine.getNumEffects(); ++i)
        if (auto* cabinet = dynamic_cast<CabinetProcessor*>(engine.getEffect(i)))
            if (cabinet->getImpulseResponseFile() == juce::File())
                cabinet->loadImpulseResponse(impulse);
}

bool PresetManager::loadPreset(const Preset& preset)
{
    auto xml = loadPresetXml(preset);

    if (xml == nullptr)
        return false;

    // Factory-пресеты не знают про IR пользователя: подставляем текущий
    const auto currentImpulse = findCurrentImpulse();

    if (! engine.restoreRackState(*xml))
        return false;

    applyFallbackImpulse(currentImpulse);
    setCurrent(preset.name, preset.isFactory, preset.file);

    return true;
}

bool PresetManager::loadNext(int direction)
{
    const auto presets = getPresets();

    if (presets.empty())
        return false;

    int index = -1;

    for (size_t i = 0; i < presets.size(); ++i)
        if (isCurrent(presets[i]))
            index = (int) i;

    const int count = (int) presets.size();
    const int next  = index < 0 ? (direction > 0 ? 0 : count - 1)
                                : ((index + direction) % count + count) % count;

    return loadPreset(presets[(size_t) next]);
}

//==============================================================================
bool PresetManager::saveUserPreset(const juce::String& name, const juce::String& folder)
{
    const auto cleanName = sanitiseName(name);

    if (cleanName.isEmpty())
        return false;

    const auto directory = folderDirectory(folder);

    if (! directory.createDirectory())
        return false;

    const auto file = directory.getChildFile(cleanName + fileExtension);

    auto xml = engine.createRackState();
    xml->setAttribute(presetNameAttr, cleanName);

    // Перезапись: свои теги остаются
    if (file.existsAsFile())
        if (auto previous = juce::XmlDocument::parse(file))
            if (previous->hasAttribute(tagsAttr))
                xml->setAttribute(tagsAttr, previous->getStringAttribute(tagsAttr));

    if (! xml->writeTo(file))
        return false;

    userInfoCache.erase(file.getFullPathName());
    setCurrent(cleanName, false, file);
    return true;
}

bool PresetManager::saveCurrentUserPreset()
{
    if (currentIsFactory || currentName.isEmpty())
        return false;

    return saveUserPreset(currentName, folderOf(currentFile));
}

bool PresetManager::deletePreset(const Preset& preset)
{
    if (preset.isFactory || ! preset.file.deleteFile())
        return false;

    if (favourites.contains(preset.getKey()))
    {
        favourites.removeString(preset.getKey());
        saveFavourites();
    }

    userInfoCache.erase(preset.file.getFullPathName());

    if (! currentIsFactory && currentFile == preset.file)
    {
        currentName.clear();
        currentFile = juce::File();
        baselineState.reset();
        savedState.reset();
    }

    return true;
}

//==============================================================================
juce::String PresetManager::getCurrentFolder() const
{
    return currentIsFactory ? juce::String() : folderOf(currentFile);
}

bool PresetManager::isCurrent(const Preset& preset) const
{
    if (preset.isFactory != currentIsFactory || currentName.isEmpty())
        return false;

    return preset.isFactory ? preset.name == currentName : preset.file == currentFile;
}

void PresetManager::setCurrent(const juce::String& name, bool isFactory, const juce::File& file)
{
    currentName      = name;
    currentIsFactory = isFactory;
    currentFile      = isFactory ? juce::File() : file;
    baselineState    = engine.createRackState(true);
    savedState       = engine.createRackState();
}

void PresetManager::restoreCurrent(const juce::String& name, bool isFactory,
                                   std::unique_ptr<juce::XmlElement> baseline, const juce::File& file,
                                   std::unique_ptr<juce::XmlElement> saved)
{
    currentName      = name;
    currentIsFactory = isFactory;
    currentFile      = isFactory ? juce::File()
                                 : (file != juce::File() ? file : userDirectory.getChildFile(name + fileExtension));
    baselineState    = std::move(baseline);
    savedState.reset();

    if (saved != nullptr && saved->hasTagName("GuitarTXRack"))
        savedState = std::move(saved);

    // Сессии до v0.3.1 хранили эталон в обычной форме: если цепочка с ним совпадает,
    // пересоздаём эталон в каноничной форме, иначе пресет честно помечается изменённым
    if (baselineState != nullptr && baselineState->getStringAttribute("form") != "canonical"
        && matchesLegacyBaseline(*engine.createRackState(), *baselineState))
    {
        baselineState = engine.createRackState(true);

        if (savedState == nullptr)
            savedState = engine.createRackState();
    }
    else if (baselineState != nullptr && baselineState->getStringAttribute("form") == "canonical"
             && baselineState->getIntAttribute("version", 1) < 3)
    {
        // Эталон до v0.7: тот же звук, но другой вид (маршрут, сцены). Совпадает с текущим
        // (без настроек Split / Merge, которых раньше не было) - пресет не изменён
        auto current  = engine.createRackState(true);
        auto upgraded = upgradeCanonicalBaseline(*baselineState);
        juce::XmlElement comparable(*current);

        if (auto* route = comparable.getChildByName("Route"))
            route->deleteAllChildElements();

        if (comparable.isEquivalentTo(upgraded.get(), false) || matchesLegacyBaseline(comparable, *upgraded))
            baselineState = std::move(current);
    }
    else if (baselineState != nullptr && baselineState->getStringAttribute("form") == "canonical")
    {
        // Эталон из прошлой версии без новых параметров (например, Level в Master, v0.5.3):
        // если отличие только в них - пресет не изменён, эталон обновляем
        auto current = engine.createRackState(true);

        if (! current->isEquivalentTo(baselineState.get(), false) && matchesLegacyBaseline(*current, *baselineState))
            baselineState = std::move(current);
    }
}

std::unique_ptr<juce::XmlElement> PresetManager::createSavedState() const
{
    if (currentName.isEmpty())
        return nullptr;

    if (savedState != nullptr)
        return std::make_unique<juce::XmlElement>(*savedState);

    Preset preset;
    preset.name      = currentName;
    preset.isFactory = currentIsFactory;
    preset.file      = currentFile;

    if (! preset.isFactory && ! preset.file.existsAsFile())
        return nullptr;

    return loadPresetXml(preset);
}

bool PresetManager::isModified() const
{
    if (baselineState == nullptr)
        return hasCurrentPreset();

    return ! engine.createRackState(true)->isEquivalentTo(baselineState.get(), false);
}

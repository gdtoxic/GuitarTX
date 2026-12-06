#include "EffectRegistry.h"
#include "NoiseGateProcessor.h"
#include "OverdriveProcessor.h"
#include "DistortionProcessor.h"
#include "CabinetProcessor.h"
#include "SubProcessor.h"
#include "ChaosProcessor.h"
#include "ToneMatchProcessor.h"
#include "PitchProcessor.h"
#include "DelayProcessor.h"
#include "ReverbProcessor.h"
#include "EqProcessor.h"
#include "GlitchProcessor.h"
#include "CompressorProcessor.h"
#include "ModulationProcessor.h"
#include "WahProcessor.h"
#include "HarmonizerProcessor.h"

namespace
{
    template <typename EffectType>
    EffectDescriptor describe(const juce::String& category, const juce::String& displayName, bool parallelOnly = false)
    {
        return { EffectType::typeId, displayName,
                 [] { return std::unique_ptr<EffectBase>(std::make_unique<EffectType>()); },
                 parallelOnly, category };
    }
}

const juce::StringArray& EffectRegistry::getCategories()
{
    static const juce::StringArray categories { "Dynamics", "Filter & EQ", "Drive", "Cabinet & Tone",
                                                "Pitch", "Modulation", "Time", "Special" };
    return categories;
}

const std::vector<EffectDescriptor>& EffectRegistry::getAll()
{
    static const std::vector<EffectDescriptor> registry
    {
        describe<NoiseGateProcessor> ("Dynamics",       "Noise Gate"),
        describe<CompressorProcessor>("Dynamics",       "Compressor"),
        describe<WahProcessor>       ("Filter & EQ",    "Wah (pedal / auto / LFO)"),
        describe<OverdriveProcessor> ("Drive",          "Overdrive"),
        describe<DistortionProcessor>("Drive",          "Distortion (High Gain)"),
        describe<CabinetProcessor>   ("Cabinet & Tone", "Cabinet (IR)"),
        describe<ToneMatchProcessor> ("Cabinet & Tone", "Tone Match"),
        describe<PitchProcessor>     ("Pitch",          "Pitch (octave / whammy / dive)"),
        describe<HarmonizerProcessor>("Pitch",          "Harmonizer (in key)"),
        describe<ModulationProcessor>("Modulation",     "Modulation (chorus / flanger / phaser / tremolo)"),
        describe<DelayProcessor>     ("Time",           "Delay (digital / tape / ping-pong)"),
        describe<ReverbProcessor>    ("Time",           "Reverb (room / plate / hall)"),
        describe<EqProcessor>        ("Filter & EQ",    "EQ (parametric)"),
        describe<ChaosProcessor>     ("Special",        "Chaos (fuzz / crush / ring)"),
        describe<GlitchProcessor>    ("Special",        "Glitch (stutter / glitch / freeze)"),
        describe<SubProcessor>       ("Special",        "Sub 808", true),
    };

    return registry;
}

std::unique_ptr<EffectBase> EffectRegistry::create(const juce::String& typeId)
{
    for (const auto& descriptor : getAll())
        if (descriptor.typeId == typeId)
            return descriptor.create();

    return nullptr;
}

bool EffectRegistry::isParallelOnly(const juce::String& typeId)
{
    for (const auto& descriptor : getAll())
        if (descriptor.typeId == typeId)
            return descriptor.parallelOnly;

    return false;
}

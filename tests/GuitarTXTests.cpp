// Интеграционные тесты GuitarTX (без аудиоустройства и UI):
//   Pitch (точность, Dive/Rise, bypass), Delay (тайминги, ping-pong, стабильность, duck),
//   Reverb (RT60, стабильность, стерео), встроенный кабинет, EQ, хвосты при bypass,
//   MIDI (learn, футсвитчи, program change, XML), узел тюнера (детекция, mute), загрузка всех заводских пресетов,
//   LFO у Pitch, кривые EQ, сброс IR, снапшоты A/B, рекордер DI + Wet и re-amp,
//   история правок (Undo / Redo) и Compare с сохранённым пресетом.
//
//   cmake -B build -DGUITARTX_BUILD_TESTS=ON && cmake --build build --config Release
//   build/GuitarTXTests_artefacts/Release/GuitarTXTests
#include <JuceHeader.h>
#include "AudioEngine.h"
#include "PresetManager.h"
#include "PitchProcessor.h"
#include "PitchDetector.h"
#include "TunerProcessor.h"
#include "DelayProcessor.h"
#include "ReverbProcessor.h"
#include "Biquad.h"
#include "CabinetProcessor.h"
#include "EqProcessor.h"
#include "MidiController.h"
#include "Recorder.h"
#include "DistortionProcessor.h"
#include "NoiseGateProcessor.h"
#include "GlitchProcessor.h"
#include "DrumMachine.h"
#include "DrumLibrary.h"
#include "RiffAnalyzer.h"
#include "DrumGenerator.h"
#include "DrumAssistant.h"
#include "ListenProcessor.h"
#include "LooperProcessor.h"
#include "GlobalTempo.h"
#include "EffectRegistry.h"
#include "CompressorProcessor.h"
#include "ModulationProcessor.h"
#include "WahProcessor.h"
#include "HarmonizerProcessor.h"
#include "InputSampler.h"
#include "EditHistory.h"
#include "MasterProcessor.h"
#include "RouteProcessors.h"
#include "SubProcessor.h"
#include <cstdio>
#include <cstdlib>

static int failures = 0;
// В GitHub Actions каждый провал дублируется аннотацией ::error:: (видна в сводке запуска)
static const bool onCi = std::getenv("GITHUB_ACTIONS") != nullptr;
#define CHECK(cond, ...) do { if (!(cond)) { ++failures; \
    std::printf("FAIL: " __VA_ARGS__); std::printf("\n"); \
    if (onCi) { std::printf("::error::" __VA_ARGS__); std::printf("\n"); } \
    std::fflush(stdout); } } while (0)

static void setParam(EffectBase& e, const char* id, float v)
{
    auto* p = e.getValueTreeState().getParameter(id);
    p->setValueNotifyingHost(p->convertTo0to1(v));
}

static float tone(double t, double f) { float s = 0; for (int h = 1; h <= 5; ++h) s += (float) (0.25 / h * std::sin(2 * juce::MathConstants<double>::pi * f * h * t + h)); return s; }

static float measure(const std::vector<float>& x, int from, int length, double sr)
{
    PitchDetector d; d.prepare(sr);
    d.push(x.data() + from, std::min(length, (int) x.size() - from));
    return d.detect().frequency;
}

static void testPitch()
{
    const double sr = 48000; const int block = 256;
    // Static: -12, +7, +12
    for (float shift : { -12.0f, 7.0f, 12.0f })
    {
        PitchProcessor p; p.setPlayConfigDetails(2, 2, sr, block); p.prepareToPlay(sr, block);
        setParam(p, "shift", shift); setParam(p, "mode", 0); setParam(p, "mix", 100);
        p.prepareToPlay(sr, block);
        const int n = (int) sr / block * block; std::vector<float> out(n);
        juce::AudioBuffer<float> buf(2, block); juce::MidiBuffer midi;
        for (int i = 0; i < n; i += block) {
            for (int k = 0; k < block; ++k) { float s = tone((i + k) / sr, 110.0); buf.setSample(0, k, s); buf.setSample(1, k, s); }
            p.processBlock(buf, midi);
            for (int k = 0; k < block; ++k) out[(size_t) (i + k)] = buf.getSample(0, k);
        }
        const float f = measure(out, n / 2, 8192, sr), expected = 110.0f * std::exp2(shift / 12.0f);
        const float cents = 1200.0f * std::log2(f / expected);
        std::printf("Pitch static %+5.1f st: %.2f Hz (expected %.2f) %+.1f c\n", shift, f, expected, cents);
        CHECK(std::abs(cents) < 5.0f, "static shift %g off by %g cents", shift, cents);
    }

    // Dive / Rise: notes every 600 ms (250 ms ring + silence), time 300 ms
    for (int mode : { 1, 2 })
    {
        PitchProcessor p; p.setPlayConfigDetails(2, 2, sr, block);
        setParam(p, "shift", -12); setParam(p, "mode", (float) mode); setParam(p, "time", 300); setParam(p, "sens", -45); setParam(p, "mix", 100);
        p.prepareToPlay(sr, block);
        const int n = (int) (sr * 1.8) / block * block; std::vector<float> out(n);
        juce::AudioBuffer<float> buf(2, block); juce::MidiBuffer midi;
        std::vector<std::pair<double, float>> shiftTrace;
        for (int i = 0; i < n; i += block) {
            for (int k = 0; k < block; ++k) {
                const double t = (i + k) / sr, local = std::fmod(t, 0.6);
                const float env = local < 0.45 ? (float) std::exp(-local * 3.0) : 0.0f;
                const float s = env * tone(t, 110.0);
                buf.setSample(0, k, s); buf.setSample(1, k, s);
            }
            p.processBlock(buf, midi);
            for (int k = 0; k < block; ++k) out[(size_t) (i + k)] = buf.getSample(0, k);
            shiftTrace.push_back({ i / sr, p.getStatusText().getFloatValue() });
        }
        auto shiftAt = [&](double t) { for (auto& [tt, s] : shiftTrace) if (tt >= t) return s; return 0.0f; };
        std::printf("Pitch %s: shift @0.61s %.1f  @0.75s %.1f  @0.95s %.1f  @1.25s %.1f\n", mode == 1 ? "Dive" : "Rise",
                    shiftAt(0.61), shiftAt(0.75), shiftAt(0.95), shiftAt(1.25));
        if (mode == 1) { CHECK(shiftAt(0.61) > -2.0f, "dive should start near 0"); CHECK(shiftAt(0.95) < -11.0f, "dive should reach -12"); }
        else           { CHECK(shiftAt(0.61) < -10.0f, "rise should start near -12"); CHECK(shiftAt(0.95) > -1.0f, "rise should reach 0"); }
        bool finite = true; for (float v : out) finite &= std::isfinite(v);
        CHECK(finite, "non-finite output");
    }

    // Bypass toggling: no NaN, output continuous
    {
        PitchProcessor p; p.setPlayConfigDetails(2, 2, sr, block); p.prepareToPlay(sr, block);
        juce::AudioBuffer<float> buf(2, block); juce::MidiBuffer midi; float maxAbs = 0; bool finite = true;
        for (int b = 0; b < 400; ++b) {
            for (int k = 0; k < block; ++k) { float s = tone((b * block + k) / sr, 82.41); buf.setSample(0, k, s); buf.setSample(1, k, s); }
            if (b % 50 == 0) setParam(p, EffectBase::enabledParameterId, (b / 50) % 2 ? 0.0f : 1.0f);
            p.processBlock(buf, midi);
            for (int k = 0; k < block; ++k) { float v = buf.getSample(0, k); finite &= std::isfinite(v); maxAbs = std::max(maxAbs, std::abs(v)); }
        }
        std::printf("Pitch bypass toggling: finite=%d max=%.3f\n", (int) finite, maxAbs);
        CHECK(finite && maxAbs < 2.0f, "bypass toggling misbehaves");
    }
}


// Прогоняет эффект по входу (стерео: in -> [L, R]) блоками
template <typename Effect>
static std::array<std::vector<float>, 2> run(Effect& effect, const std::vector<float>& input, int block = 256,
                                             std::function<void(int)> beforeBlock = {})
{
    std::array<std::vector<float>, 2> out { std::vector<float>(input.size()), std::vector<float>(input.size()) };
    juce::AudioBuffer<float> buf(2, block);
    juce::MidiBuffer midi;

    for (size_t start = 0; start < input.size(); start += (size_t) block)
    {
        const int n = (int) std::min((size_t) block, input.size() - start);
        buf.setSize(2, n, false, false, true);

        for (int k = 0; k < n; ++k)
        {
            buf.setSample(0, k, input[start + (size_t) k]);
            buf.setSample(1, k, input[start + (size_t) k]);
        }

        if (beforeBlock)
            beforeBlock((int) start);

        effect.processBlock(buf, midi);

        for (int k = 0; k < n; ++k)
        {
            out[0][start + (size_t) k] = buf.getSample(0, k);
            out[1][start + (size_t) k] = buf.getSample(1, k);
        }
    }

    return out;
}

static bool allFinite(const std::array<std::vector<float>, 2>& x, float limit, float* peak = nullptr)
{
    float maxAbs = 0.0f;
    for (const auto& ch : x)
        for (float v : ch)
        {
            if (! std::isfinite(v)) return false;
            maxAbs = std::max(maxAbs, std::abs(v));
        }
    if (peak != nullptr) *peak = maxAbs;
    return maxAbs < limit;
}

static void testDelay()
{
    const double sr = 48000;

    // Digital: импульс -> повторы на 250 / 500 / 750 мс, каждый в 0.5 раза тише
    {
        DelayProcessor d; d.setPlayConfigDetails(2, 2, sr, 256);
        setParam(d, "mode", 0); setParam(d, "time", 250); setParam(d, "feedback", 50); setParam(d, "mix", 100);
        setParam(d, "tone", 16000); setParam(d, "lowcut", 20); setParam(d, "mod", 0); setParam(d, "duck", 0);
        d.prepareToPlay(sr, 256);

        std::vector<float> in((size_t) (sr * 1.0), 0.0f);
        in[0] = 1.0f;
        auto out = run(d, in);

        float prev = 0.0f;
        for (int k = 1; k <= 3; ++k)
        {
            const int expected = (int) std::lround(0.25 * sr * k);
            // Позиция - по пику, уровень - по энергии в окне (Tone в петле "размазывает" импульс)
            int best = expected; float maxAbs = 0.0f; double energy = 0.0;
            for (int i = expected - 50; i <= expected + 50; ++i)
            {
                const float v = out[0][(size_t) i];
                energy += (double) v * v;
                if (std::abs(v) > maxAbs) { maxAbs = std::abs(v); best = i; }
            }
            const auto peak = (float) std::sqrt(energy);

            std::printf("Delay digital echo %d: at %d (expected %d), level %.3f\n", k, best, expected, peak);
            CHECK(std::abs(best - expected) <= 2, "echo %d at wrong time", k);
            if (k > 1) CHECK(peak / prev > 0.4f && peak / prev < 0.6f, "echo %d feedback ratio %.2f", k, peak / prev);
            prev = peak;
        }
    }

    // Ping-Pong: 1-й повтор слева, 2-й справа
    {
        DelayProcessor d; d.setPlayConfigDetails(2, 2, sr, 256);
        setParam(d, "mode", 2); setParam(d, "time", 200); setParam(d, "feedback", 60); setParam(d, "mix", 100);
        setParam(d, "tone", 16000); setParam(d, "lowcut", 20);
        d.prepareToPlay(sr, 256);

        std::vector<float> in((size_t) (sr * 0.7), 0.0f);
        in[0] = 1.0f;
        auto out = run(d, in);

        auto peakAround = [&](int ch, double t)
        {
            const int c = (int) std::lround(t * sr); float p = 0.0f;
            for (int i = c - 50; i <= c + 50; ++i) p = std::max(p, std::abs(out[(size_t) ch][(size_t) i]));
            return p;
        };

        std::printf("Delay ping-pong: 200ms L %.3f R %.3f | 400ms L %.3f R %.3f\n",
                    peakAround(0, 0.2), peakAround(1, 0.2), peakAround(0, 0.4), peakAround(1, 0.4));
        CHECK(peakAround(0, 0.2) > 0.3f && peakAround(1, 0.2) < 0.01f, "first ping should be left only");
        CHECK(peakAround(1, 0.4) > 0.2f && peakAround(0, 0.4) < 0.01f, "second ping should be right only");
    }

    // Tape, feedback 95 %, mod 100 %: громкий шум 6 с - без разноса
    {
        DelayProcessor d; d.setPlayConfigDetails(2, 2, sr, 256);
        setParam(d, "mode", 1); setParam(d, "time", 120); setParam(d, "feedback", 95); setParam(d, "mix", 100);
        setParam(d, "mod", 100); setParam(d, "tone", 16000); setParam(d, "lowcut", 20);
        d.prepareToPlay(sr, 256);

        juce::Random rng(1);
        std::vector<float> in((size_t) (sr * 6.0));
        for (auto& v : in) v = rng.nextFloat() * 1.6f - 0.8f;

        float peak = 0.0f;
        const bool ok = allFinite(run(d, in), 8.0f, &peak);
        std::printf("Delay tape fb 95%%: finite & bounded = %d (peak %.2f)\n", (int) ok, peak);
        CHECK(ok, "tape delay unstable");
    }

    // Duck 20 дБ: пока звучит громкий тон, повторы тише
    {
        auto wetLevel = [&](float duck)
        {
            DelayProcessor d; d.setPlayConfigDetails(2, 2, sr, 256);
            setParam(d, "time", 100); setParam(d, "feedback", 30); setParam(d, "mix", 100); setParam(d, "duck", duck);
            d.prepareToPlay(sr, 256);

            std::vector<float> in((size_t) sr);
            for (size_t i = 0; i < in.size(); ++i) in[i] = 0.5f * tone((double) i / sr, 220.0);

            auto out = run(d, in);
            double e = 0.0;
            for (size_t i = (size_t) (0.5 * sr); i < in.size(); ++i) { const double w = out[0][i] - in[i]; e += w * w; }
            return 10.0 * std::log10(e + 1e-20);
        };

        const double drop = wetLevel(0.0f) - wetLevel(20.0f);
        std::printf("Delay duck 20 dB: echoes %.1f dB quieter while playing\n", drop);
        CHECK(drop > 15.0 && drop < 25.0, "duck depth %.1f dB", drop);
    }
}

// RT60 по импульсному отклику (интеграл Шрёдера, наклон -5...-35 дБ)
static double measureRt60(const std::vector<float>& ir, double sr)
{
    std::vector<double> energy(ir.size());
    double sum = 0.0;
    for (size_t i = ir.size(); i-- > 0;) { sum += (double) ir[i] * ir[i]; energy[i] = sum; }

    const double total = energy[0];
    double t5 = -1.0, t35 = -1.0;

    for (size_t i = 0; i < energy.size(); ++i)
    {
        const double db = 10.0 * std::log10(energy[i] / total + 1e-30);
        if (t5 < 0.0 && db <= -5.0)  t5  = (double) i / sr;
        if (t35 < 0.0 && db <= -35.0) { t35 = (double) i / sr; break; }
    }

    return t35 > 0.0 ? (t35 - t5) * 2.0 : -1.0;   // T30 -> RT60
}

static void testReverb()
{
    const double sr = 48000;
    const char* modes[] { "Room", "Plate", "Hall" };

    for (int mode = 0; mode < 3; ++mode)
        for (float decay : { 1.0f, 3.0f })
        {
            ReverbProcessor r; r.setPlayConfigDetails(2, 2, sr, 256);
            setParam(r, "mode", (float) mode); setParam(r, "decay", decay); setParam(r, "mix", 100);
            setParam(r, "predelay", 0); setParam(r, "damping", 16000); setParam(r, "lowcut", 20); setParam(r, "mod", 0);
            r.prepareToPlay(sr, 256);

            std::vector<float> in((size_t) (sr * (decay * 2.5 + 0.5)), 0.0f);
            in[0] = 1.0f;
            auto out = run(r, in);

            std::vector<float> wet(out[0]);
            wet[0] -= 1.0f;   // убираем сухой импульс

            // RT60 принято мерить в средней полосе (500 Гц ... 2 кГц)
            Biquad hp, lp; hp.setHighPass(sr, 500.0f); lp.setLowPass(sr, 2000.0f);
            for (auto& v : wet) v = lp.processSample(0, hp.processSample(0, v));

            const double rt = measureRt60(wet, sr);

            std::printf("Reverb %-5s decay %.1f s: measured RT60 %.2f s\n", modes[mode], decay, rt);
            CHECK(rt > decay * 0.7 && rt < decay * 1.3, "%s RT60 %.2f vs %.1f", modes[mode], rt, decay);
        }

    // Стабильность: decay 20 s, mod 100 %, шум 10 с, size меняется на ходу
    {
        ReverbProcessor r; r.setPlayConfigDetails(2, 2, sr, 256);
        setParam(r, "mode", 2); setParam(r, "decay", 20); setParam(r, "mix", 100); setParam(r, "mod", 100);
        setParam(r, "damping", 16000); setParam(r, "lowcut", 20);
        r.prepareToPlay(sr, 256);

        juce::Random rng(2);
        std::vector<float> in((size_t) (sr * 10.0));
        for (auto& v : in) v = rng.nextFloat() * 0.8f - 0.4f;

        auto out = run(r, in, 256, [&](int start) { setParam(r, "size", (float) ((start / 48000) * 25 % 100)); });
        float peak = 0.0f;
        const bool ok = allFinite(out, 10.0f, &peak);
        std::printf("Reverb decay 20 s, mod 100%%, size sweep: finite & bounded = %d (peak %.2f)\n", (int) ok, peak);
        CHECK(ok, "reverb unstable");

        // Стерео: корреляция L/R хвоста (без сухого)
        double lr = 0, ll = 0, rr = 0;
        for (size_t i = (size_t) (sr * 2); i < in.size(); ++i)
        {
            const double l = out[0][i] - in[i], rgt = out[1][i] - in[i];
            lr += l * rgt; ll += l * l; rr += rgt * rgt;
        }
        const double correlation = lr / std::sqrt(ll * rr + 1e-30);
        std::printf("Reverb stereo L/R correlation: %.2f\n", correlation);
        CHECK(std::abs(correlation) < 0.5, "reverb too mono (%.2f)", correlation);
    }
}

// Уровень синуса f на выходе эффекта (дБ относительно входа)
template <typename Effect>
static double sineGainDb(Effect& effect, double f, double sr = 48000.0)
{
    std::vector<float> in((size_t) (sr * 0.5));
    for (size_t i = 0; i < in.size(); ++i) in[i] = 0.25f * (float) std::sin(juce::MathConstants<double>::twoPi * f * (double) i / sr);
    auto out = run(effect, in);
    double ei = 0.0, eo = 0.0;
    for (size_t i = in.size() / 2; i < in.size(); ++i) { ei += (double) in[i] * in[i]; eo += (double) out[0][i] * out[0][i]; }
    return 10.0 * std::log10(eo / ei);
}

static void testCabinet()
{
    const double sr = 48000;
    const char* names[] { "Auto(no IR)", "4x12 Modern", "4x12 Vintage", "2x12 Open", "1x12 Combo" };
    std::vector<double> noiseLevels;

    for (int model = 0; model <= 4; ++model)
    {
        auto make = [&]
        {
            auto c = std::make_unique<CabinetProcessor>();
            c->setPlayConfigDetails(2, 2, sr, 256);
            setParam(*c, "model", (float) model);
            c->prepareToPlay(sr, 256);
            return c;
        };

        auto c40 = make(); auto c1k = make(); auto c10k = make();
        const double g40 = sineGainDb(*c40, 40.0), g1k = sineGainDb(*c1k, 1000.0), g10k = sineGainDb(*c10k, 10000.0);

        // Розовоподобный шум (фильтрованный белый) - сравнение громкости моделей
        auto cn = make();
        juce::Random rng(3);
        std::vector<float> noise((size_t) sr);
        float state = 0.0f;
        for (auto& v : noise) { state = 0.97f * state + 0.03f * (rng.nextFloat() * 2.0f - 1.0f); v = state * 3.0f; }
        auto out = run(*cn, noise);
        double e = 0.0, ei = 0.0;
        for (size_t i = noise.size() / 4; i < noise.size(); ++i) { e += (double) out[0][i] * out[0][i]; ei += (double) noise[i] * noise[i]; }
        noiseLevels.push_back(10.0 * std::log10(e / ei));

        std::printf("Cabinet %-12s: 40 Hz %+6.1f  1 kHz %+5.1f  10 kHz %+6.1f dB | noise %+5.1f dB | status %s\n",
                    names[model], g40, g1k, g10k, noiseLevels.back(), cn->getStatusText().toRawUTF8());
        CHECK(g10k - g1k < -20.0, "%s: no high cut", names[model]);
        CHECK(g40 - g1k < -6.0, "%s: no low cut", names[model]);
    }

    const auto [mn, mx] = std::minmax_element(noiseLevels.begin(), noiseLevels.end());
    CHECK(*mx - *mn < 4.0, "built-in models differ in loudness by %.1f dB", *mx - *mn);

    // Level действует и без IR
    CabinetProcessor c; c.setPlayConfigDetails(2, 2, sr, 256); setParam(c, "level", 6.0f); c.prepareToPlay(sr, 256);
    CabinetProcessor ref; ref.setPlayConfigDetails(2, 2, sr, 256); ref.prepareToPlay(sr, 256);
    const double diff = sineGainDb(c, 1000.0) - sineGainDb(ref, 1000.0);
    std::printf("Cabinet level +6 dB without IR: %+.2f dB\n", diff);
    CHECK(std::abs(diff - 6.0) < 0.3, "cabinet level without IR");
}

static void testEq()
{
    const double sr = 48000;

    // По умолчанию - прозрачный
    {
        EqProcessor eq; eq.setPlayConfigDetails(2, 2, sr, 256); eq.prepareToPlay(sr, 256);
        juce::Random rng(4);
        std::vector<float> in((size_t) sr / 2);
        for (auto& v : in) v = rng.nextFloat() - 0.5f;
        auto out = run(eq, in);
        float maxDiff = 0.0f;
        for (size_t i = 0; i < in.size(); ++i) maxDiff = std::max(maxDiff, std::abs(out[0][i] - in[i]));
        std::printf("EQ flat: max deviation %.2e\n", maxDiff);
        CHECK(maxDiff < 1.0e-4f, "flat EQ changes the signal");
    }

    // Mid 1: +6 дБ на 1 кГц
    {
        EqProcessor eq; eq.setPlayConfigDetails(2, 2, sr, 256);
        setParam(eq, "mid1Freq", 1000.0f); setParam(eq, "mid1Gain", 6.0f); setParam(eq, "mid1Q", 1.0f);
        eq.prepareToPlay(sr, 256);
        const double g = sineGainDb(eq, 1000.0);
        const float graph = EqProcessor::getResponseDb([&] { std::array<Biquad, EqProcessor::numBands> b; EqProcessor::configure(b, eq.getSettings(), sr); return b; }(),
                                                       eq.getSettings(), 1000.0, sr);
        std::printf("EQ mid1 +6 dB @ 1 kHz: measured %+.2f dB, graph %+.2f dB\n", g, graph);
        CHECK(std::abs(g - 6.0) < 0.3 && std::abs(graph - 6.0f) < 0.3f, "peak band gain");
    }

    // Low Cut 200 Гц: 50 Гц ослаблен (12 дБ/окт, 2 октавы ~ -24 дБ)
    {
        EqProcessor eq; eq.setPlayConfigDetails(2, 2, sr, 256); setParam(eq, "lowcut", 200.0f); eq.prepareToPlay(sr, 256);
        const double g = sineGainDb(eq, 50.0);
        std::printf("EQ low cut 200 Hz: 50 Hz %+.1f dB\n", g);
        CHECK(g < -20.0, "low cut too weak");
    }
}

static void testSpillover()
{
    const double sr = 48000;

    // Delay: импульс, выключение через 100 мс - повтор на 200 мс всё равно звучит
    {
        DelayProcessor d; d.setPlayConfigDetails(2, 2, sr, 256);
        setParam(d, "time", 200); setParam(d, "feedback", 40); setParam(d, "mix", 100);
        setParam(d, "tone", 16000); setParam(d, "lowcut", 20);
        d.prepareToPlay(sr, 256);

        std::vector<float> in((size_t) (sr * 0.5), 0.0f);
        in[0] = 1.0f;
        auto out = run(d, in, 256, [&](int start) { if (start >= (int) (0.1 * sr)) setParam(d, EffectBase::enabledParameterId, 0.0f); });

        float echo = 0.0f;
        for (int i = (int) (0.2 * sr) - 50; i < (int) (0.2 * sr) + 50; ++i) echo = std::max(echo, std::abs(out[0][(size_t) i]));
        std::printf("Spillover delay: echo after bypass %.3f\n", echo);
        CHECK(echo > 0.5f, "delay tail cut on bypass");
    }

    // Reverb в параллельной ветке: после выключения - только хвост, без сухого
    {
        ReverbProcessor r; r.setPlayConfigDetails(2, 2, sr, 256); r.setParallelBranch(true);
        setParam(r, "decay", 2.0f); setParam(r, "mix", 100);
        r.prepareToPlay(sr, 256);

        std::vector<float> in((size_t) (sr * 10.0));
        for (size_t i = 0; i < in.size(); ++i) in[i] = i < (size_t) (sr * 0.5) ? 0.3f * tone((double) i / sr, 220.0) : 0.0f;
        auto out = run(r, in, 256, [&](int start) { if (start >= (int) (0.5 * sr)) setParam(r, EffectBase::enabledParameterId, 0.0f); });

        double tail = 0.0;
        for (size_t i = (size_t) (0.6 * sr); i < (size_t) (1.0 * sr); ++i) tail += (double) out[0][i] * out[0][i];
        float late = 0.0f;
        for (size_t i = (size_t) (9.0 * sr); i < in.size(); ++i) late = std::max(late, std::abs(out[0][i]));
        std::printf("Spillover reverb (parallel): tail energy %.3f, output after 9 s %.2e\n", tail, late);
        CHECK(tail > 0.01, "reverb tail cut on bypass");
        CHECK(late == 0.0f, "reverb keeps processing after tail ended");
    }

    // Main lane: после хвоста - выход в точности равен сухому
    {
        DelayProcessor d; d.setPlayConfigDetails(2, 2, sr, 256);
        setParam(d, "time", 100); setParam(d, "feedback", 30); setParam(d, "mix", 50);
        d.prepareToPlay(sr, 256);

        juce::Random rng(5);
        std::vector<float> in((size_t) (sr * 8.0));
        for (auto& v : in) v = (rng.nextFloat() - 0.5f) * 0.5f;
        auto out = run(d, in, 256, [&](int start) { if (start >= (int) (0.2 * sr)) setParam(d, EffectBase::enabledParameterId, 0.0f); });

        float maxDiff = 0.0f;
        for (size_t i = (size_t) (7.0 * sr); i < in.size(); ++i) maxDiff = std::max(maxDiff, std::abs(out[0][i] - in[i]));
        std::printf("Spillover delay (main): after tail, output - dry = %.2e\n", maxDiff);
        CHECK(maxDiff == 0.0f, "dry not restored after tail");
    }
}

static void testMidi()
{
    AudioEngine engine;
    PresetManager presets(engine);

    for (const auto& p : presets.getPresets())
        if (p.name == "Whammy Squeal")
            presets.loadPreset(p);

    MidiController midi(engine);
    int programChange = -1, steps = 0, tunerToggles = 0;
    midi.onProgramChange = [&](int n) { programChange = n; };
    midi.onPresetStep    = [&](int d) { steps += d; };
    midi.onToggleTuner   = [&] { ++tunerToggles; };

    auto cc = [&](int channel, int controller, int value)
    {
        midi.postMessage(juce::MidiMessage::controllerEvent(channel, controller, value));
        midi.processPending();
    };

    auto findEffect = [&](const char* type) -> EffectBase*
    {
        for (int i = 0; i < engine.getNumEffects(); ++i)
            if (engine.getEffect(i)->getTypeId() == type)
                return engine.getEffect(i);
        return nullptr;
    };

    auto* pitch = findEffect("pitch");
    auto* dist  = findEffect("distortion");
    CHECK(pitch != nullptr && dist != nullptr, "test preset has no pitch / distortion");
    if (pitch == nullptr || dist == nullptr) return;

    auto value = [](EffectBase& e, const char* id)
    {
        auto* p = e.getValueTreeState().getParameter(id);
        return p->convertFrom0to1(p->getValue());
    };

    // Педаль экспрессии -> Pitch: Position
    midi.startLearn({ MidiController::Kind::parameter, "pitch", "position" });
    cc(1, 11, 30);
    CHECK(! midi.isLearning() && midi.getMappings().size() == 1, "learn did not create a mapping");
    cc(1, 11, 127); const float top = value(*pitch, "position");
    cc(1, 11, 0);   const float bottom = value(*pitch, "position");
    cc(1, 11, 64);  const float middle = value(*pitch, "position");
    std::printf("MIDI expression CC11 -> Pitch Position: 127 -> %.0f%%, 0 -> %.0f%%, 64 -> %.0f%%  (%s)\n",
                top, bottom, middle, midi.describe(midi.getMappings()[0]).toRawUTF8());
    CHECK(std::abs(top - 100.0f) < 0.5f && bottom < 0.5f && std::abs(middle - 50.0f) < 1.5f, "expression mapping");

    // Канал: привязка выучена на канале 1 - канал 2 игнорируется
    cc(2, 11, 127);
    CHECK(value(*pitch, "position") < 55.0f, "channel filter");

    // Футсвитч Momentary: нажатие (127) переключает, отпускание (0) - нет
    midi.startLearn({ MidiController::Kind::footswitch, "distortion", {} });
    cc(1, 80, 127);
    const bool start = dist->isEffectEnabled();
    cc(1, 80, 0);   const bool afterRelease = dist->isEffectEnabled();
    cc(1, 80, 127); const bool afterPress   = dist->isEffectEnabled();
    cc(1, 80, 0);
    cc(1, 80, 127); const bool afterPress2  = dist->isEffectEnabled();
    std::printf("MIDI footswitch momentary: %d -> release %d -> press %d -> press %d\n",
                (int) start, (int) afterRelease, (int) afterPress, (int) afterPress2);
    CHECK(afterRelease == start && afterPress != start && afterPress2 == start, "momentary footswitch");

    // Latching: 127 = вкл, 0 = выкл
    for (size_t i = 0; i < midi.getMappings().size(); ++i)
        if (midi.getMappings()[i].kind == MidiController::Kind::footswitch)
            midi.setSwitchMode(i, MidiController::SwitchMode::latching);
    cc(1, 80, 0);   const bool latchOff = dist->isEffectEnabled();
    cc(1, 80, 127); const bool latchOn  = dist->isEffectEnabled();
    CHECK(! latchOff && latchOn, "latching footswitch");

    // Next preset: только по фронту нажатия
    midi.startLearn({ MidiController::Kind::nextPreset, {}, {} });
    cc(1, 81, 127);              // learn
    cc(1, 81, 0);
    cc(1, 81, 127); cc(1, 81, 127);   // повтор без отпускания - один шаг
    cc(1, 81, 0);
    std::printf("MIDI next preset: steps = %d\n", steps);
    CHECK(steps == 1, "preset step edge detection");

    // Tuner
    midi.startLearn({ MidiController::Kind::tuner, {}, {} });
    cc(1, 82, 127); cc(1, 82, 0); cc(1, 82, 127);
    CHECK(tunerToggles == 1, "tuner toggle");

    // Program Change и ноты
    midi.postMessage(juce::MidiMessage::programChange(1, 7));
    midi.postMessage(juce::MidiMessage::noteOn(1, 60, 1.0f));
    midi.processPending();
    CHECK(programChange == 7, "program change");

    // XML туда-обратно
    const auto xml = midi.createXml();
    MidiController restored(engine);
    restored.restoreFromXml(*xml);
    bool same = restored.getMappings().size() == midi.getMappings().size();
    for (size_t i = 0; same && i < midi.getMappings().size(); ++i)
        same = restored.describe(restored.getMappings()[i]) == midi.describe(midi.getMappings()[i]);
    std::printf("MIDI mappings: %d, XML round trip %s\n", (int) midi.getMappings().size(), same ? "ok" : "MISMATCH");
    CHECK(same && midi.getMappings().size() == 4, "xml round trip");
}

static void testTuner()
{
    const double sr = 48000; const int block = 128;
    TunerProcessor t; t.setPlayConfigDetails(2, 2, sr, block); t.prepareToPlay(sr, block); t.setCapturing(true);
    juce::AudioBuffer<float> buf(2, block); juce::MidiBuffer midi;
    PitchDetector d; d.prepare(t.getAnalysisRate()); std::vector<float> tmp(TunerProcessor::fifoCapacity);
    for (int b = 0; b < 400; ++b) {
        for (int k = 0; k < block; ++k) { float s = 0.5f * tone((b * block + k) / sr, 82.41); buf.setSample(0, k, s); buf.setSample(1, k, s); }
        t.processBlock(buf, midi);
        int n; while ((n = t.readSamples(tmp.data(), (int) tmp.size())) > 0) d.push(tmp.data(), n);
    }
    auto r = d.detect(); auto note = PitchDetector::toNote(r.frequency, 440);
    std::printf("Tuner node: rate %.0f Hz, detected %.3f Hz = %s%d %+.2f c\n", t.getAnalysisRate(), r.frequency,
                PitchDetector::getNoteName(note.midiNote), PitchDetector::getOctave(note.midiNote), note.cents);
    CHECK(std::abs(1200.0f * std::log2(r.frequency / 82.41f)) < 1.0f, "tuner node pitch wrong");
    t.setMuted(true); float tail = 0;
    for (int b = 0; b < 20; ++b) { for (int k = 0; k < block; ++k) { buf.setSample(0, k, 0.5f); buf.setSample(1, k, 0.5f); } t.processBlock(buf, midi); if (b > 10) tail = std::max(tail, buf.getMagnitude(0, block)); }
    CHECK(tail == 0.0f, "mute not silent");
    std::printf("Tuner mute: residual %.6f\n", tail);
}

static void testPresets()
{
    AudioEngine engine;
    PresetManager presets(engine);
    int factory = 0, withSnapshots = 0;

    for (const auto& preset : presets.getPresets())
    {
        if (! preset.isFactory)
            continue;

        ++factory;
        CHECK(presets.loadPreset(preset), "preset %s failed to load", preset.name.toRawUTF8());
        CHECK(! engine.getAllEffects().empty(),
              "preset %s is empty", preset.name.toRawUTF8());
        CHECK(! presets.isModified(), "preset %s reports modified right after load", preset.name.toRawUTF8());

        if (engine.hasScenes())
        {
            ++withSnapshots;
            // Все сцены в "неудобном" порядке: 4 -> 2 -> 3 -> 1
            for (int scene : { 3, 1, 2 })
            {
                engine.selectScene(scene);
                CHECK(! presets.isModified(), "preset %s reports modified after switching to scene %d", preset.name.toRawUTF8(), scene + 1);
            }

            engine.selectScene(0);
            CHECK(! presets.isModified(), "preset %s reports modified after switching back to scene 1", preset.name.toRawUTF8());

            if (preset.name == "Twin Harmony")
                CHECK(engine.getSceneName(1) == "Thirds" && engine.isSplit(), "Twin Harmony: scene names / route not loaded");
        }
    }

    std::printf("Presets: %d factory presets loaded, %d with snapshot B\n", factory, withSnapshots);
    CHECK(factory >= 150, "expected at least 150 factory presets, got %d", factory);

    // Опечатки в заводских пресетах: неизвестные параметры, значения вне диапазона, повторы имён
    const auto problems = presets.validateFactoryPresets();

    for (const auto& problem : problems)
        CHECK(false, "factory preset: %s", problem.toRawUTF8());

    std::printf("Factory preset validation: %d problem(s)\n", problems.size());

    // Новые категории на месте
    int classics = 0, experimental = 0;
    for (const auto& preset : presets.getPresets())
    {
        classics     += preset.isFactory && preset.category == "Classics" ? 1 : 0;
        experimental += preset.isFactory && preset.category == "Experimental" ? 1 : 0;
    }
    CHECK(classics >= 16 && experimental >= 14, "new categories: Classics %d, Experimental %d", classics, experimental);
}

static void testSorting()
{
    // Пресеты: по имени и по жанру
    auto make = [](const char* name, bool factory, const char* category, const char* folder)
    {
        PresetManager::Preset p;
        p.name = name; p.isFactory = factory; p.category = category; p.folder = folder;
        return p;
    };

    std::vector<PresetManager::Preset> list { make("Zed", true, "Metal", ""), make("alpha", false, "", ""),
                                              make("Beta", true, "Doom", ""), make("Preset 10", true, "Doom", ""),
                                              make("Preset 9", true, "Doom", ""), make("Gamma", false, "", "Live") };
    auto byName = list;
    PresetManager::sortPresets(byName, PresetManager::SortMode::name);
    CHECK(byName[0].name == "alpha" && byName[1].name == "Beta" && byName[2].name == "Gamma"
          && byName[3].name == "Preset 9" && byName[4].name == "Preset 10" && byName[5].name == "Zed",
          "sort by name (natural, case-insensitive): %s %s %s %s %s %s", byName[0].name.toRawUTF8(), byName[1].name.toRawUTF8(),
          byName[2].name.toRawUTF8(), byName[3].name.toRawUTF8(), byName[4].name.toRawUTF8(), byName[5].name.toRawUTF8());

    auto byGenre = list;
    PresetManager::sortPresets(byGenre, PresetManager::SortMode::genre);
    CHECK(byGenre[0].name == "Beta" && byGenre[1].name == "Preset 9" && byGenre[2].name == "Preset 10"
          && byGenre[3].name == "Gamma" && byGenre[4].name == "Zed" && byGenre[5].name == "alpha",
          "sort by genre: %s %s %s %s %s %s", byGenre[0].name.toRawUTF8(), byGenre[1].name.toRawUTF8(), byGenre[2].name.toRawUTF8(),
          byGenre[3].name.toRawUTF8(), byGenre[4].name.toRawUTF8(), byGenre[5].name.toRawUTF8());

    auto library = list;
    PresetManager::sortPresets(library, PresetManager::SortMode::library);
    CHECK(library[0].name == "Zed" && library[5].name == "Gamma", "library order must stay as is");

    // Режим сортировки запоминается в папке пользователя
    {
        const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("GuitarTXSortTest");
        dir.deleteRecursively();

        AudioEngine engine;
        {
            PresetManager first(engine, dir);
            CHECK(first.getSortMode() == PresetManager::SortMode::library, "default sort mode");
            first.setSortMode(PresetManager::SortMode::genre);
        }

        PresetManager second(engine, dir);
        CHECK(second.getSortMode() == PresetManager::SortMode::genre, "sort mode must persist");
        dir.deleteRecursively();
    }

    // Педали: у каждой есть группа из списка, в каждой группе есть педали
    const auto& categories = EffectRegistry::getCategories();
    for (const auto& descriptor : EffectRegistry::getAll())
        CHECK(categories.contains(descriptor.category), "pedal %s has unknown group '%s'",
              descriptor.typeId.toRawUTF8(), descriptor.category.toRawUTF8());

    for (const auto& category : categories)
    {
        int count = 0;
        for (const auto& descriptor : EffectRegistry::getAll())
            count += descriptor.category == category ? 1 : 0;
        CHECK(count > 0, "pedal group %s is empty", category.toRawUTF8());
    }

    std::printf("Sorting: presets by name / genre, pedal groups -> %s\n", failures == 0 ? "ok" : "see failures");
}

// LFO: Square с размахом -12 - половину цикла исходная высота, половину - октава вниз
static void testPitchLfo()
{
    const double sr = 48000; const int block = 256;
    PitchProcessor p; p.setPlayConfigDetails(2, 2, sr, block);
    setParam(p, "shift", 0); setParam(p, "mode", 0); setParam(p, "mix", 100); setParam(p, "tone", 12000);
    setParam(p, "lfo", 3); setParam(p, "lfoRate", 1.0f); setParam(p, "lfoDepth", -12.0f);
    p.prepareToPlay(sr, block);

    std::vector<float> in((size_t) (sr * 2.0) / block * block);
    for (size_t i = 0; i < in.size(); ++i) in[i] = tone((double) i / sr, 220.0);

    const auto out = run(p, in, block);
    const float high = measure(out[0], (int) (sr * 1.10), 8192, sr);   // фаза 0.10..0.27 -> 0 st
    const float low  = measure(out[0], (int) (sr * 1.60), 8192, sr);   // фаза 0.60..0.77 -> -12 st
    std::printf("Pitch LFO square -12 st @ 1 Hz: first half %.1f Hz, second half %.1f Hz\n", high, low);
    CHECK(std::abs(1200.0f * std::log2(high / 220.0f)) < 10.0f, "LFO square: first half not at original pitch (%.1f Hz)", high);
    CHECK(std::abs(1200.0f * std::log2(low / 110.0f)) < 10.0f, "LFO square: second half not an octave down (%.1f Hz)", low);

    // Random Steps: только целые полутоны
    PitchProcessor r; r.setPlayConfigDetails(2, 2, sr, block);
    setParam(r, "shift", 0); setParam(r, "mode", 0); setParam(r, "mix", 100);
    setParam(r, "lfo", 7); setParam(r, "lfoRate", 4.0f); setParam(r, "lfoDepth", 12.0f);
    r.prepareToPlay(sr, block);
    const auto steps = run(r, in, block);
    int checked = 0, offGrid = 0;
    for (double t = 0.55; t + 0.2 < 2.0; t += 0.25)   // середина каждого шага (4 Гц)
    {
        const float f = measure(steps[0], (int) (t * sr), 4096, sr);
        if (f <= 0.0f) continue;
        const float semis = 12.0f * std::log2(f / 220.0f);
        ++checked;
        if (std::abs(semis - std::round(semis)) > 0.15f || semis < -0.2f || semis > 12.2f) ++offGrid;
    }
    std::printf("Pitch LFO random steps: %d steps checked, %d off the semitone grid\n", checked, offGrid);
    CHECK(checked >= 4 && offGrid == 0, "random steps not quantised to semitones");

    // Off: прежнее поведение (Static -12)
    PitchProcessor off; off.setPlayConfigDetails(2, 2, sr, block);
    setParam(off, "shift", -12); setParam(off, "mix", 100); setParam(off, "lfoDepth", 24.0f);
    off.prepareToPlay(sr, block);
    const float f = measure(run(off, in, block)[0], (int) sr, 8192, sr);
    CHECK(std::abs(1200.0f * std::log2(f / 110.0f)) < 5.0f, "LFO off changes pitch (%.1f Hz)", f);
}

static void testEqCurves()
{
    EqProcessor eq;
    const auto& curves = EqProcessor::getCurvePresets();
    int matched = 0;

    CHECK(eq.findMatchingCurvePreset() == 0, "default EQ should match Flat");

    for (size_t i = 0; i < curves.size(); ++i)
    {
        eq.applyCurvePreset(curves[i]);
        const int found = eq.findMatchingCurvePreset();
        // Две кривые могут совпасть только если они одинаковые - такого быть не должно
        if (found == (int) i) ++matched;
        else std::printf("  curve %s matched as %d\n", curves[i].name, found);

        std::array<Biquad, EqProcessor::numBands> bands;
        EqProcessor::configure(bands, eq.getSettings(), 48000.0);
        for (double hz : { 30.0, 100.0, 1000.0, 5000.0, 15000.0 })
            CHECK(std::isfinite(EqProcessor::getResponseDb(bands, eq.getSettings(), hz, 48000.0)), "curve %s response", curves[i].name);
    }

    setParam(eq, "mid1Gain", 1.3f);
    CHECK(eq.findMatchingCurvePreset() < 0 || eq.findMatchingCurvePreset() != 0, "edited curve still matches");

    std::printf("EQ curves: %d / %d apply and are recognised\n", matched, (int) curves.size());
    CHECK(matched == (int) curves.size(), "EQ curve recognition");
}

static void testCabinetClearIr()
{
    const auto file = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("guitartx_test_ir.wav");
    {
        juce::WavAudioFormat wav;
        file.deleteFile();
        std::unique_ptr<juce::OutputStream> stream = file.createOutputStream();
        CHECK(stream != nullptr, "cannot create test IR file");
        if (stream == nullptr) return;
        auto writer = wav.createWriterFor(stream, juce::AudioFormatWriterOptions{}.withSampleRate(48000).withNumChannels(1).withBitsPerSample(24));
        CHECK(writer != nullptr, "cannot create test IR writer");
        if (writer == nullptr) return;
        juce::AudioBuffer<float> ir(1, 256); ir.clear(); ir.setSample(0, 0, 1.0f); ir.setSample(0, 10, 0.5f);
        writer->writeFromAudioSampleBuffer(ir, 0, 256);
    }

    CabinetProcessor cab;
    CHECK(cab.loadImpulseResponse(file), "IR load");
    CHECK(cab.isUsingImpulseResponse(), "IR not used after load");
    cab.clearImpulseResponse();
    std::printf("Cabinet clear IR: using IR %d, path '%s', status %s\n", (int) cab.isUsingImpulseResponse(),
                cab.getImpulseResponseFile().getFullPathName().toRawUTF8(), cab.getStatusText().toRawUTF8());
    CHECK(! cab.isUsingImpulseResponse() && cab.getImpulseResponseFile() == juce::File(), "IR not cleared");

    // Состояние без IR: после восстановления IR не возвращается
    CabinetProcessor restored;
    restored.loadState(cab.saveState());
    CHECK(! restored.hasImpulseResponse(), "cleared IR came back after state restore");
    file.deleteFile();
}

static float valueOf(EffectBase& effect, const char* id)
{
    auto* p = effect.getValueTreeState().getParameter(id);
    return p->convertFrom0to1(p->getValue());
}

static juce::AudioBuffer<float> renderRack(const juce::XmlElement& sourceRack, const std::vector<float>& input, double sr, int block);
static juce::AudioBuffer<float> renderLegacyRack(const juce::XmlElement& rack, const std::vector<float>& input, double sr, int block);

// v0.7: Split (Y / Crossover) и Merge (уровень, панорама, Mute)
static void testRouteProcessors()
{
    const double sr = 48000.0;
    const int block = 256, length = 187 * block;   // кратно блоку, ~1 с

    auto renderSine = [&](double freq, auto&& configure)
    {
        SplitProcessor splitter;
        MergeProcessor merger;
        configure(splitter, merger);

        splitter.setPlayConfigDetails(2, 4, sr, block);
        splitter.prepareToPlay(sr, block);
        merger.setPlayConfigDetails(4, 2, sr, block);
        merger.prepareToPlay(sr, block);

        juce::AudioBuffer<float> four(4, block), out(2, length);
        juce::MidiBuffer midi;

        for (int start = 0; start < length; start += block)
        {
            four.clear();

            for (int k = 0; k < block; ++k)
            {
                const float x = (float) (0.5 * std::sin(2.0 * juce::MathConstants<double>::pi * freq * (start + k) / sr));
                four.setSample(0, k, x);
                four.setSample(1, k, x);
            }

            splitter.processBlock(four, midi);
            merger.processBlock(four, midi);

            for (int ch = 0; ch < 2; ++ch)
                out.copyFrom(ch, start, four, ch, 0, block);
        }

        // Амплитуда во второй половине (фильтры установились)
        return std::pair { out.getMagnitude(0, length / 2, length / 2), out.getMagnitude(1, length / 2, length / 2) };
    };

    // Y, обе ветки 0 dB: A + B = 2 x вход
    const auto [yL, yR] = renderSine(440.0, [](SplitProcessor&, MergeProcessor&) {});
    CHECK(std::abs(yL - 1.0f) < 0.01f && std::abs(yR - 1.0f) < 0.01f, "Y split sum: %.3f / %.3f", yL, yR);

    // Crossover: низ + верх = исходный сигнал на любой частоте
    float worst = 0.0f;

    for (double freq : { 60.0, 200.0, 300.0, 450.0, 1000.0, 5000.0 })
    {
        const auto [l, r] = renderSine(freq, [](SplitProcessor& split, MergeProcessor&) { setParam(split, "mode", 1.0f); setParam(split, "freq", 300.0f); });
        worst = std::max(worst, std::abs(juce::Decibels::gainToDecibels(l / 0.5f)));
        juce::ignoreUnused(r);
    }

    std::printf("Route: Y sum %.3f, crossover flat within %.3f dB\n", yL, worst);
    CHECK(worst < 0.1f, "crossover sum is not flat: %.3f dB", worst);

    // Crossover без ветки B (B off): на 60 Гц почти весь сигнал, на 5 кГц почти ничего
    const auto [lowA, lowAR]   = renderSine(60.0,   [](SplitProcessor& split, MergeProcessor& merge) { setParam(split, "mode", 1.0f); setParam(merge, "onB", 0.0f); });
    const auto [highA, highAR] = renderSine(5000.0, [](SplitProcessor& split, MergeProcessor& merge) { setParam(split, "mode", 1.0f); setParam(merge, "onB", 0.0f); });
    juce::ignoreUnused(lowAR, highAR);
    CHECK(lowA > 0.45f && highA < 0.01f, "crossover A: low %.3f, high %.4f", lowA, highA);

    // Уровень и панорама: A -6 dB, B mute; A в правый край
    const auto [levelL, levelR] = renderSine(440.0, [](SplitProcessor&, MergeProcessor& merge) { setParam(merge, "levelA", -6.0f); setParam(merge, "onB", 0.0f); });
    const auto [panL, panR]     = renderSine(440.0, [](SplitProcessor&, MergeProcessor& merge) { setParam(merge, "panA", 100.0f); setParam(merge, "onB", 0.0f); });
    std::printf("Route: A -6 dB -> %.3f / %.3f, A pan right -> %.3f / %.3f\n", levelL, levelR, panL, panR);
    CHECK(std::abs(levelL - 0.25f) < 0.005f && std::abs(levelR - 0.25f) < 0.005f, "merge level");
    CHECK(panL < 0.001f && std::abs(panR - 0.5f) < 0.005f, "merge pan");
}

// v0.7: операции маршрута в движке и сохранение
// v0.7.0 -> v0.7.1: muteA / muteB в сохранённом Merge превращаются в onA / onB
static void testMergeUpgrade()
{
    MergeProcessor merge;
    auto state = merge.saveState();

    for (int i = 0; i < state.getNumChildren(); ++i)
    {
        auto child = state.getChild(i);
        const auto id = child.getProperty("id").toString();

        if (id == "onA") { child.setProperty("id", "muteA", nullptr); child.setProperty("value", 0.0, nullptr); }
        if (id == "onB") { child.setProperty("id", "muteB", nullptr); child.setProperty("value", 1.0, nullptr); }
    }

    juce::ValueTree scene("SCENE");
    scene.setProperty("index", 1, nullptr);
    scene.setProperty("muteA", 1.0, nullptr);
    state.appendChild(scene, nullptr);

    merge.loadState(state);
    const bool liveOk = ! merge.isMuted(0) && merge.isMuted(1);
    merge.selectScene(1);
    const bool sceneOk = merge.isMuted(0);
    CHECK(liveOk && sceneOk, "Merge mute -> on upgrade");
    std::printf("Merge upgrade: live %s, scene 2 %s\n", liveOk ? "ok" : "FAIL", sceneOk ? "ok" : "FAIL");
}

static void testRouteEngine()
{
    AudioEngine engine;
    engine.createDefaultRack();   // gate, distortion, cabinet

    using L = AudioEngine::Lane;
    CHECK(! engine.isSplit() && engine.insertEffect(SubProcessor::typeId) == nullptr && engine.insertEffect(DelayProcessor::typeId, -1, L::pathA) == nullptr,
          "without split: no Sub 808 in main, no path A");

    engine.setSplit(true);
    CHECK(engine.isSplit() && engine.getNumEffects(L::main) == 3, "split at the end of main");

    // Delay в A, Sub в B, Reverb после Merge
    auto* delay  = engine.insertEffect(DelayProcessor::typeId, -1, L::pathA);
    auto* sub    = engine.insertEffect(SubProcessor::typeId, -1, L::pathB);
    auto* reverb = engine.insertEffect(ReverbProcessor::typeId, -1, L::post);
    CHECK(delay != nullptr && sub != nullptr && reverb != nullptr, "insert into routes");
    CHECK(engine.insertEffect(SubProcessor::typeId, -1, L::post) == nullptr, "Sub 808 only in paths");

    // Split левее кабинета: кабинет уходит в ветку A
    CHECK(engine.setSplitPosition(2) && engine.getNumEffects(L::main) == 2 && engine.getEffect(0, L::pathA)->getTypeId() == CabinetProcessor::typeId,
          "split position");

    // Merge правее: Reverb уходит в конец A
    CHECK(engine.setMergePosition(engine.getNumEffects(L::pathA) + 1) && engine.getNumEffects(L::post) == 0
          && engine.getEffect(engine.getNumEffects(L::pathA) - 1, L::pathA) == reverb, "merge position");

    // Перенос между рядами - тот же объект
    CHECK(engine.moveEffectToLane(L::pathA, engine.indexOf(reverb, L::pathA), L::post, 0) && engine.getEffect(0, L::post) == reverb, "move to lane");
    CHECK(! engine.moveEffectToLane(L::pathB, 0, L::main, 0), "Sub 808 cannot leave the path");

    // Blend: педали B выключены - молчат
    engine.setPathBMode(AudioEngine::PathBMode::blend);
    CHECK(sub->isParallelBranch() && ! delay->isParallelBranch(), "blend flags");

    setParam(engine.getMergeProcessor(), "levelB", -4.0f);
    setParam(engine.getSplitProcessor(), "mode", 1.0f);

    // Сохранение / восстановление
    const auto state = engine.createRackState();
    AudioEngine other;
    CHECK(other.restoreRackState(*state), "restore route");
    CHECK(other.isSplit() && other.getPathBMode() == AudioEngine::PathBMode::blend
          && other.getNumEffects(L::main) == 2 && other.getNumEffects(L::pathA) == 2 && other.getNumEffects(L::pathB) == 1
          && other.getNumEffects(L::post) == 1 && std::abs(valueOf(other.getMergeProcessor(), "levelB") + 4.0f) < 0.05f
          && other.getSplitProcessor().getMode() == SplitProcessor::Mode::crossover, "route round trip");

    // Та же схема - применение на месте, без пересборки
    setParam(*other.getEffect(0, L::post), "mix", 10.0f);
    CHECK(other.applyRackState(*state) == AudioEngine::ApplyResult::inPlace, "apply route in place");

    // Без деления: A, B, post - в main, Sub 808 удаляется
    engine.setSplit(false);
    CHECK(! engine.isSplit() && engine.getNumEffects(L::main) == 5 && engine.getNumEffects(L::pathB) == 0, "unsplit: %d pedals", engine.getNumEffects(L::main));

    for (auto* effect : engine.getAllEffects())
        CHECK(effect->getTypeId() != SubProcessor::typeId && ! effect->isParallelBranch(), "unsplit leftovers");
}

// v0.7: 4 сцены, имена, старый формат A/B
static void testScenes()
{
    AudioEngine engine;
    engine.createDefaultRack();

    auto* dist = engine.getEffect(1);
    auto* gate = engine.getEffect(0);

    for (int scene = 0; scene < AudioEngine::numScenes; ++scene)
    {
        engine.selectScene(scene);
        setParam(*dist, "gain", 10.0f + 10.0f * scene);
    }

    engine.selectScene(3);
    setParam(*gate, EffectBase::enabledParameterId, 0.0f);
    engine.setSceneName(3, "Ambient");

    bool ok = true;

    for (int scene : { 0, 2, 1, 3, 0 })
    {
        engine.selectScene(scene);
        ok = ok && std::abs(valueOf(*dist, "gain") - (10.0f + 10.0f * scene)) < 0.05f
                && gate->isEffectEnabled() == (scene != 3);
    }

    CHECK(ok, "4 scenes switching");

    // Копия сцены
    engine.selectScene(2);
    engine.copySceneTo(1);
    engine.selectScene(1);
    CHECK(std::abs(valueOf(*dist, "gain") - 30.0f) < 0.05f, "copy scene");

    // Сохранение в сцене 4
    engine.selectScene(3);
    const auto state = engine.createRackState();
    AudioEngine other;
    other.restoreRackState(*state);
    const bool restored = other.getActiveScene() == 3 && other.getSceneName(3) == "Ambient" && other.getSceneName(0) == "Scene 1"
                       && ! other.getEffect(0)->isEffectEnabled();
    other.selectScene(0);
    CHECK(restored && std::abs(valueOf(*other.getEffect(1), "gain") - 10.0f) < 0.05f, "scenes round trip");

    // Каноничная форма не зависит от активной сцены
    const auto canonical3 = engine.createRackState(true);
    engine.selectScene(0);
    CHECK(engine.createRackState(true)->isEquivalentTo(canonical3.get(), false), "canonical form depends on scene");

    // Старый формат: снапшот B активен -> сцена 2, A -> сцена 1
    auto legacy = juce::parseXML(R"(<GuitarTXRack version="2" snapshot="B">
        <Effect type="distortion"><PARAMS><PARAM id="gain" value="50"/><SNAPSHOT gain="0.2"/></PARAMS></Effect>
    </GuitarTXRack>)");

    AudioEngine old;
    CHECK(legacy != nullptr && old.restoreRackState(*legacy), "legacy restore");
    const float liveGain = valueOf(*old.getEffect(0), "gain");
    const int liveScene = old.getActiveScene();
    old.selectScene(0);
    const float aGain = valueOf(*old.getEffect(0), "gain");
    std::printf("Scenes: legacy B active -> scene %d gain %.1f, A gain %.1f\n", liveScene + 1, liveGain, aGain);
    CHECK(liveScene == 1 && std::abs(liveGain - 50.0f) < 0.05f && std::abs(aGain - 12.0f) < 0.05f, "legacy snapshot -> scenes");
}

// v0.7: старые пресеты звучат как раньше - рендер по новой схеме = рендер по старой
static void testPresetMigration()
{
    const double sr = 48000.0;
    const int block = 256;
    std::vector<float> input((size_t) (sr * 1.5));

    for (size_t i = 0; i < input.size(); ++i)
        input[i] = 0.3f * tone((double) i / sr, 82.4) * (i % 24000 < 18000 ? 1.0f : 0.0f);

    AudioEngine engine;
    PresetManager presets(engine);
    int checked = 0, withParallel = 0, randomised = 0;
    double worst = 0.0;
    juce::String worstName;

    for (const auto& preset : presets.getPresets())
    {
        if (! preset.isFactory)
            continue;

        const auto legacy = presets.createFactoryXml(preset.name);

        // Пресеты v0.7 создаются сразу в текущем формате - переводить нечего
        if (legacy == nullptr || legacy->getIntAttribute("version", 1) >= 3)
            continue;

        bool parallel = false;
        for (auto* child : legacy->getChildWithTagNameIterator("Effect"))
            parallel = parallel || child->getStringAttribute("lane") == "parallel";

        withParallel += parallel ? 1 : 0;

        for (int scene : { 0, 1 })
        {
            juce::XmlElement legacyScene(*legacy);
            if (scene == 1) legacyScene.setAttribute("snapshot", "B");

            const auto before = renderLegacyRack(legacyScene, input, sr, block);

            // Случайные эффекты (LFO Random у Pitch и т.п.) звучат по-разному при каждом рендере:
            // такие пресеты сравнивать нельзя
            const auto again = renderLegacyRack(legacyScene, input, sr, block);
            double noise = 0.0;
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < before.getNumSamples(); ++i)
                    noise = std::max(noise, (double) std::abs(before.getSample(ch, i) - again.getSample(ch, i)));

            if (noise > 1.0e-6)
            {
                ++randomised;
                continue;
            }

            // Через движок: загрузка старого XML и сохранение в новом виде
            engine.restoreRackState(legacyScene);
            const auto after = renderRack(*engine.createRackState(), input, sr, block);

            double diff = 0.0;
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < before.getNumSamples(); ++i)
                    diff = std::max(diff, (double) std::abs(before.getSample(ch, i) - after.getSample(ch, i)));

            if (diff > worst) { worst = diff; worstName = preset.name + (scene == 1 ? " (B)" : ""); }
        }

        ++checked;
    }

    std::printf("Preset migration: %d presets (%d with parallel pedals, %d random scenes skipped), max difference %.2e (%s)\n",
                checked, withParallel, randomised, worst, worstName.toRawUTF8());
    CHECK(checked >= 120 && withParallel > 0 && worst < 1.0e-4, "migrated presets sound different: %.2e in %s", worst, worstName.toRawUTF8());
}


static void testSnapshots()
{
    AudioEngine engine;
    engine.createDefaultRack();   // gate, distortion, cabinet

    auto* gate = engine.getEffect(0);
    auto* dist = engine.getEffect(1);
    setParam(*dist, "gain", 30.0f);

    engine.selectScene(1);
    CHECK(engine.getActiveScene() == 1 && std::abs(valueOf(*dist, "gain") - 30.0f) < 0.05f, "new snapshot B must start as a copy of A");

    setParam(*dist, "gain", 55.0f);
    setParam(*gate, EffectBase::enabledParameterId, 0.0f);

    engine.selectScene(0);
    const bool aOk = std::abs(valueOf(*dist, "gain") - 30.0f) < 0.05f && gate->isEffectEnabled();
    engine.selectScene(1);
    const bool bOk = std::abs(valueOf(*dist, "gain") - 55.0f) < 0.05f && ! gate->isEffectEnabled();
    std::printf("Snapshots: A gain %.1f / gate on, B gain %.1f / gate off -> %s\n", 30.0f, valueOf(*dist, "gain"), aOk && bOk ? "ok" : "FAIL");
    CHECK(aOk && bOk, "snapshot switching");

    // Сохранение / восстановление (в B)
    auto state = engine.createRackState();
    AudioEngine other;
    CHECK(other.restoreRackState(*state), "restore with snapshots");
    auto* dist2 = other.getEffect(1);
    const bool restoredB = other.getActiveScene() == 1 && std::abs(valueOf(*dist2, "gain") - 55.0f) < 0.05f;
    other.selectScene(0);
    const bool restoredA = std::abs(valueOf(*dist2, "gain") - 30.0f) < 0.05f && other.getEffect(0)->isEffectEnabled();
    std::printf("Snapshots XML round trip: B %s, A %s\n", restoredB ? "ok" : "FAIL", restoredA ? "ok" : "FAIL");
    CHECK(restoredB && restoredA, "snapshot XML round trip");

    // Каноничная форма: в B она совпадает с "тем же пресетом в A"
    auto canonicalB = engine.createRackState(true);
    engine.selectScene(0);
    auto canonicalA = engine.createRackState(true);
    CHECK(canonicalA->isEquivalentTo(canonicalB.get(), false), "canonical form differs between A and B");

    // Пресет: переключение A/B без правок - не "изменён", правка в B - "изменён"
    PresetManager presets(engine);
    for (const auto& preset : presets.getPresets())
        if (preset.isFactory && preset.name == "Modern Metal A/B")
            presets.loadPreset(preset);

    CHECK(engine.hasScenes(), "factory A/B preset has no snapshot B");
    auto* lead = engine.getEffect(2);
    const float gainA = valueOf(*lead, "gain");
    engine.selectScene(1);
    const float gainB = valueOf(*lead, "gain");
    const bool unchanged = ! presets.isModified();
    setParam(*lead, "gain", 20.0f);
    const bool changed = presets.isModified();
    std::printf("Factory snapshot: gain A %.1f, B %.1f; modified after switch %d, after edit %d\n", gainA, gainB, (int) ! unchanged, (int) changed);
    CHECK(std::abs(gainA - 40.0f) < 0.05f && std::abs(gainB - 46.0f) < 0.05f, "factory snapshot values");
    CHECK(unchanged && changed, "preset modified flag with snapshots");

    // Новый пресет без снапшотов: снова A
    for (const auto& preset : presets.getPresets())
        if (preset.isFactory && preset.name == "Doom 808")
            presets.loadPreset(preset);
    CHECK(engine.getActiveScene() == 0 && ! engine.hasScenes(), "snapshot state leaked into the next preset");

    // Сессия v0.3.0: эталон в обычной форме и без новых параметров Pitch (LFO) - не "изменён"
    for (const auto& preset : presets.getPresets())
        if (preset.isFactory && preset.name == "Whammy Squeal")
            presets.loadPreset(preset);

    auto legacy = engine.createRackState();
    for (auto* effect : legacy->getChildWithTagNameIterator("Effect"))
        if (auto* params = effect->getFirstChildElement())
            for (int i = params->getNumChildElements(); --i >= 0;)
                if (params->getChildElement(i)->getStringAttribute("id").startsWith("lfo")
                    || params->getChildElement(i)->getStringAttribute("id") == "retrig")
                    params->removeChildElement(params->getChildElement(i), true);

    presets.restoreCurrent("Whammy Squeal", true, std::move(legacy));
    const bool legacyClean = ! presets.isModified();
    setParam(*engine.getEffect(1), "gain", 10.0f);
    std::printf("Legacy session baseline: modified %d, after edit %d\n", (int) ! legacyClean, (int) presets.isModified());
    CHECK(legacyClean && presets.isModified(), "legacy baseline migration");
}

static std::vector<float> readWav(const juce::File& file, int channel, int& numChannels, double& rate)
{
    juce::AudioFormatManager formats; formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
    if (reader == nullptr) { numChannels = 0; return {}; }
    numChannels = (int) reader->numChannels; rate = reader->sampleRate;
    juce::AudioBuffer<float> buf((int) reader->numChannels, (int) reader->lengthInSamples);
    reader->read(&buf, 0, (int) reader->lengthInSamples, 0, true, true);
    return std::vector<float>(buf.getReadPointer(channel), buf.getReadPointer(channel) + buf.getNumSamples());
}

static void testRecorder()
{
    const double sr = 48000; const int block = 256, blocks = 400;
    const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("guitartx_rec_test");
    folder.deleteRecursively();

    Recorder recorder;
    Recorder::Options options; options.folder = folder; options.format = Recorder::Format::float32;
    recorder.setOptions(options);

    auto inNode = recorder.createInputNode(), outNode = recorder.createOutputNode();
    inNode->prepareToPlay(sr, block); outNode->prepareToPlay(sr, block);

    juce::String error;
    CHECK(recorder.start(error), "recorder start: %s", error.toRawUTF8());

    juce::AudioBuffer<float> buf(2, block); juce::MidiBuffer midi;
    auto signal = [sr](int i) { return 0.5f * (float) std::sin(2.0 * juce::MathConstants<double>::pi * 220.0 * i / sr); };

    for (int b = 0; b < blocks; ++b)
    {
        for (int k = 0; k < block; ++k) { buf.setSample(0, k, signal(b * block + k)); buf.setSample(1, k, signal(b * block + k)); }
        inNode->processBlock(buf, midi);
        buf.applyGain(0, 0, block, 0.5f);   // "эффекты": L тише, R без изменений
        outNode->processBlock(buf, midi);
    }

    recorder.stop();

    int diCh = 0, wetCh = 0; double diRate = 0, wetRate = 0;
    const auto di   = readWav(recorder.getLastDiFile(), 0, diCh, diRate);
    const auto wetL = readWav(recorder.getLastWetFile(), 0, wetCh, wetRate);
    const auto wetR = readWav(recorder.getLastWetFile(), 1, wetCh, wetRate);

    float diErr = 0, wetErr = 0;
    for (size_t i = 0; i < std::min(di.size(), wetL.size()); ++i)
    {
        diErr  = std::max(diErr,  std::abs(di[i] - signal((int) i)));
        wetErr = std::max(wetErr, std::abs(wetL[i] - 0.5f * signal((int) i)) + std::abs(wetR[i] - signal((int) i)));
    }

    std::printf("Recorder: DI %d ch %zu samples, Wet %d ch %zu samples @ %.0f Hz, max error DI %.1e, Wet %.1e\n",
                diCh, di.size(), wetCh, wetL.size(), wetRate, diErr, wetErr);
    CHECK(diCh == 1 && wetCh == 2, "recorder channel counts");
    CHECK(di.size() == (size_t) (blocks * block) && wetL.size() == di.size(), "DI and Wet must have equal length");
    CHECK(diErr < 1.0e-6f && wetErr < 1.0e-6f, "recorded audio differs");

    // Re-amp: DI-файл подаётся вместо входа, пишется только Wet
    CHECK(recorder.startReamp(recorder.getLastDiFile(), error), "re-amp start: %s", error.toRawUTF8());
    std::vector<float> fed;
    for (int b = 0; b < blocks / 2; ++b)
    {
        buf.clear();   // гитара молчит
        juce::Thread::sleep(3);   // фоновое чтение файла рассчитано на реальное время, а тест быстрее
        inNode->processBlock(buf, midi);
        for (int k = 0; k < block; ++k) fed.push_back(buf.getSample(1, k));
        outNode->processBlock(buf, midi);
    }
    const auto reampFile = recorder.getLastWetFile();
    recorder.stop(); recorder.stopReamp();

    float reampErr = 0;
    for (size_t i = 0; i < fed.size(); ++i) reampErr = std::max(reampErr, std::abs(fed[i] - signal((int) i)));
    std::printf("Re-amp: input replaced by file, max error %.1e, DI track %s, wet file %s\n", reampErr,
                recorder.getLastDiFile() == juce::File() ? "skipped" : "written", reampFile.getFileName().toRawUTF8());
    CHECK(reampErr < 1.0e-5f, "re-amp input differs from DI file");
    CHECK(recorder.getLastDiFile() == juce::File() && reampFile.existsAsFile(), "re-amp files");

    // Стемы: гитара, луп и барабаны отдельными стерео-дорожками той же длины
    {
        Recorder stems;
        Recorder::Options stemOptions = options;
        stemOptions.recordStems = true;
        stems.setOptions(stemOptions);
        stems.setTakeName("Doom / Rhythm: 1");

        auto in = stems.createInputNode(), out = stems.createOutputNode();
        auto tapGuitar = stems.createStemNode(Recorder::Stem::guitar);
        auto tapLoop   = stems.createStemNode(Recorder::Stem::loop);
        auto tapDrums  = stems.createStemNode(Recorder::Stem::drums);
        in->prepareToPlay(sr, block); out->prepareToPlay(sr, block);

        CHECK(stems.start(error), "stem recorder start: %s", error.toRawUTF8());

        auto loopSignal  = [sr](int i) { return 0.3f * (float) std::sin(2.0 * juce::MathConstants<double>::pi * 330.0 * i / sr); };
        auto drumSignal  = [sr](int i) { return 0.2f * (float) std::sin(2.0 * juce::MathConstants<double>::pi * 55.0 * i / sr); };

        for (int b = 0; b < blocks; ++b)
        {
            for (int k = 0; k < block; ++k) { buf.setSample(0, k, signal(b * block + k)); buf.setSample(1, k, signal(b * block + k)); }
            in->processBlock(buf, midi);
            tapGuitar->processBlock(buf, midi);
            for (int k = 0; k < block; ++k) { buf.addSample(0, k, loopSignal(b * block + k)); buf.addSample(1, k, loopSignal(b * block + k)); }
            tapLoop->processBlock(buf, midi);
            for (int k = 0; k < block; ++k) { buf.addSample(0, k, drumSignal(b * block + k)); buf.addSample(1, k, drumSignal(b * block + k)); }
            tapDrums->processBlock(buf, midi);
            out->processBlock(buf, midi);
        }

        stems.stop();

        const auto files = stems.getLastFiles();
        int ch = 0; double rate = 0;
        const auto guitar = readWav(stems.getLastStemFile(Recorder::Stem::guitar), 1, ch, rate);
        const auto loop   = readWav(stems.getLastStemFile(Recorder::Stem::loop),   0, ch, rate);
        const auto drums  = readWav(stems.getLastStemFile(Recorder::Stem::drums),  1, ch, rate);

        float stemErr = 0;
        for (size_t i = 0; i < std::min({ guitar.size(), loop.size(), drums.size() }); ++i)
            stemErr = std::max({ stemErr, std::abs(guitar[i] - signal((int) i)), std::abs(loop[i] - loopSignal((int) i)),
                                 std::abs(drums[i] - drumSignal((int) i)) });

        std::printf("Recorder stems: %d files, Guitar / Loop / Drums %zu / %zu / %zu samples, max error %.1e\n",
                    files.size(), guitar.size(), loop.size(), drums.size(), stemErr);
        CHECK(files.size() == 5, "DI + Wet + 3 stems expected, got %d files", files.size());
        CHECK(guitar.size() == (size_t) (blocks * block) && loop.size() == guitar.size() && drums.size() == guitar.size(),
              "stems must have the length of the recording");
        CHECK(stemErr < 1.0e-5f, "stems must separate guitar, loop and drums");
        CHECK(stems.getLastStemFile(Recorder::Stem::guitar).getFileName().endsWith(" Doom Rhythm 1 Guitar.wav"),
              "preset name in the file name: %s", stems.getLastStemFile(Recorder::Stem::guitar).getFileName().toRawUTF8());
    }

    folder.deleteRecursively();
}

// Библиотека пресетов: теги, папки, избранное, импорт/экспорт, поиск (во временной папке)
static void testPresetLibrary()
{
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("guitartx_presets_test");
    dir.deleteRecursively();

    AudioEngine engine;
    auto presets = std::make_unique<PresetManager>(engine, dir);

    auto find = [&presets](const juce::String& name, const juce::String& folder = {}, bool factory = false)
    {
        for (const auto& p : presets->getPresets())
            if (p.name == name && p.isFactory == factory && (factory || p.folder == folder))
                return p;
        return PresetManager::Preset {};
    };

    // Вычисленные теги заводских пресетов
    const auto doom  = find("Doom Rhythm", {}, true);
    const auto clean = find("Clean Arpeggio", {}, true);
    const auto hole  = find("Black Hole", {}, true);
    const auto arena = find("Arena Lead", {}, true);
    std::printf("Factory tags: Doom Rhythm [%s], Clean Arpeggio [%s], Black Hole [%s], Arena Lead [%s]\n",
                doom.tags.joinIntoString(",").toRawUTF8(), clean.tags.joinIntoString(",").toRawUTF8(),
                hole.tags.joinIntoString(",").toRawUTF8(), arena.tags.joinIntoString(",").toRawUTF8());
    CHECK(doom.tags.contains("high-gain") && doom.tags.contains("rhythm") && doom.tags.contains("A/B") && doom.hasSnapshots, "Doom Rhythm tags");
    CHECK(clean.tags.contains("clean") && clean.tags.contains("pitch") && ! clean.tags.contains("rhythm"), "Clean Arpeggio tags");
    CHECK(hole.tags.contains("ambient") && arena.tags.contains("lead"), "ambient / lead tags");

    // Сохранение в корень и в подпапку; одинаковые имена в разных папках
    presets->loadPreset(doom);
    CHECK(presets->saveUserPreset("Riff"), "save root");
    CHECK(presets->saveUserPreset("Riff", "Live/Set 1"), "save folder");
    CHECK(presets->saveUserPreset("Alpha", "Live/Set 1"), "save folder 2");
    CHECK(presets->getCurrentFolder() == "Live/Set 1", "current folder");

    // Теги user-пресета вычисляются по файлу так же, как у заводского (On/Off по умолчанию не записан в файл)
    CHECK(find("Riff").tags.contains("high-gain") && find("Riff").tags.contains("A/B"), "user preset tags from file");

    juce::StringArray order;
    for (const auto& p : presets->getPresets())
        if (! p.isFactory)
            order.add((p.folder.isEmpty() ? "" : p.folder + "/") + p.name);
    std::printf("User presets: %s; folders: %s\n", order.joinIntoString(" | ").toRawUTF8(),
                presets->getUserFolders().joinIntoString(", ").toRawUTF8());
    CHECK(order.joinIntoString("|") == "Riff|Live/Set 1/Alpha|Live/Set 1/Riff", "user order (root first, then folders)");

    // Следующий/предыдущий различает одноимённые пресеты
    presets->loadPreset(find("Riff"));
    presets->loadNext(+1);
    CHECK(presets->getCurrentName() == "Alpha", "next after root Riff");
    presets->loadNext(+1);
    CHECK(presets->getCurrentName() == "Riff" && presets->getCurrentFolder() == "Live/Set 1", "next reaches folder Riff");

    // Save перезаписывает на месте и сохраняет теги
    CHECK(presets->setUserTags(find("Riff", "Live/Set 1"), { "Opener", "drop D" }), "set tags");
    CHECK(presets->saveCurrentUserPreset(), "save current");
    const auto tagged = find("Riff", "Live/Set 1");
    CHECK(tagged.userTags.joinIntoString(",") == "Opener,drop D" && tagged.tags.contains("Opener"), "user tags kept after save");

    // Поиск: все слова запроса
    CHECK(PresetManager::matchesSearch(tagged, "riff opener") && PresetManager::matchesSearch(tagged, "set 1"), "search hit");
    CHECK(! PresetManager::matchesSearch(tagged, "riff ambient"), "search miss");
    CHECK(PresetManager::matchesSearch(hole, "insane ambient"), "search by category + tag");

    // Избранное переживает перезапуск и перенос в папку
    presets->setFavourite(find("Riff"), true);
    presets->setFavourite(doom, true);
    presets->loadPreset(find("Riff"));
    CHECK(presets->moveToFolder(find("Riff"), "Favs"), "move to folder");
    CHECK(presets->getCurrentFolder() == "Favs", "current follows move");

    presets = std::make_unique<PresetManager>(engine, dir);
    const bool favMoved = presets->isFavourite(find("Riff", "Favs"));
    const bool favFactory = presets->isFavourite(find("Doom Rhythm", {}, true));
    std::printf("Favourites after restart: moved user %d, factory %d\n", (int) favMoved, (int) favFactory);
    CHECK(favMoved && favFactory, "favourites persist");

    // Экспорт factory -> импорт (дважды: второе имя с номером), мусор пропускается
    const auto exported = dir.getSiblingFile("guitartx_export.gtxpreset");
    CHECK(presets->exportPreset(hole, exported), "export");
    const auto junk = dir.getSiblingFile("guitartx_junk.gtxpreset");
    junk.replaceWithText("not a preset");

    const auto result = presets->importPresets({ exported, exported, junk });
    std::printf("Import: %s; skipped: %s\n", result.imported.joinIntoString(", ").toRawUTF8(),
                result.skipped.joinIntoString(", ").toRawUTF8());
    CHECK(result.imported.joinIntoString("|") == "Black Hole|Black Hole 2" && result.skipped.size() == 1, "import result");

    // Импортированный пресет звучит как заводской
    presets->loadPreset(hole);
    auto factoryState = engine.createRackState(true);
    CHECK(presets->loadPreset(find("Black Hole")), "load imported");
    auto importedState = engine.createRackState(true);
    CHECK(factoryState->isEquivalentTo(importedState.get(), false), "imported preset differs from the factory one");

    exported.deleteFile();
    junk.deleteFile();
    dir.deleteRecursively();
}

static float maxStep(const std::vector<float>& x, size_t from, size_t to)
{
    float m = 0.0f;
    for (size_t i = from + 1; i < std::min(to, x.size()); ++i) m = std::max(m, std::abs(x[i] - x[i - 1]));
    return m;
}

static void testGlitch()
{
    const double sr = 48000; const int block = 256;

    // Stutter 1/16 @ 120 BPM = 6000 сэмплов: щелчок из первой доли повторяется ровно с этим шагом
    {
        GlitchProcessor g; g.setPlayConfigDetails(2, 2, sr, block);
        setParam(g, "mode", 0); setParam(g, "bpm", 120); setParam(g, "division", 4); setParam(g, "mix", 100);
        g.prepareToPlay(sr, block);

        std::vector<float> in((size_t) (sr * 1.0) / block * block, 0.0f);
        in[1000] = 1.0f;
        const auto out = run(g, in, block);

        std::vector<int> hits;
        for (size_t i = 1; i < out[0].size(); ++i)
            if (std::abs(out[0][i]) > 0.5f) hits.push_back((int) i);

        bool spacing = hits.size() >= 6;
        for (size_t k = 1; k < hits.size(); ++k) spacing = spacing && hits[k] - hits[k - 1] == 6000;
        std::printf("Glitch stutter 1/16 @ 120: %zu hits, first %d, spacing %d\n", hits.size(),
                    hits.empty() ? -1 : hits[0], hits.size() > 1 ? hits[1] - hits[0] : 0);
        CHECK(spacing && hits[0] == 1000, "stutter timing");
    }

    // Stutter на синусе: без щелчков на границах повторов (шаг сигнала не больше, чем у самого синуса x2)
    {
        GlitchProcessor g; g.setPlayConfigDetails(2, 2, sr, block);
        setParam(g, "mode", 0); setParam(g, "bpm", 137); setParam(g, "division", 5); setParam(g, "ramp", 40);
        g.prepareToPlay(sr, block);

        std::vector<float> in((size_t) (sr * 1.5) / block * block);
        for (size_t i = 0; i < in.size(); ++i) in[i] = 0.5f * (float) std::sin(2.0 * juce::MathConstants<double>::pi * 220.0 * (double) i / sr);
        const auto out = run(g, in, block);

        const float sineStep = maxStep(in, 0, in.size());
        const float outStep  = maxStep(out[0], 0, out[0].size());
        std::printf("Glitch stutter click check: max step %.4f (sine %.4f)\n", outStep, sineStep);
        CHECK(outStep < 2.0f * sineStep && allFinite(out, 2.0f), "stutter clicks");
    }

    // Freeze: держит звук после того, как гитара замолчала; после выключения затухает и выключается
    {
        GlitchProcessor g; g.setPlayConfigDetails(2, 2, sr, block);
        setParam(g, "mode", 2); setParam(g, "mix", 100); setParam(g, "fade", 100);
        g.prepareToPlay(sr, block);

        const size_t n = (size_t) (sr * 6.0) / block * block;
        std::vector<float> in(n, 0.0f);
        for (size_t i = 0; i < (size_t) (sr * 0.6); ++i)
            in[i] = 0.4f * (float) std::sin(2.0 * juce::MathConstants<double>::pi * 110.0 * (double) i / sr);

        const auto off = (int) (sr * 3.0) / block * block;
        const auto out = run(g, in, block, [&g, off](int start) { if (start == off) setParam(g, EffectBase::enabledParameterId, 0.0f); });

        auto rms = [&out](double from, double to)
        {
            double e = 0; int c = 0;
            for (size_t i = (size_t) (from * 48000); i < (size_t) (to * 48000); ++i) { e += out[0][i] * out[0][i]; ++c; }
            return std::sqrt(e / c);
        };

        const double held = rms(1.5, 2.9), after = rms(4.5, 6.0);
        const float  step = maxStep(out[0], (size_t) (sr * 0.7), (size_t) (sr * 2.9));
        std::printf("Glitch freeze: held RMS %.3f (input 0.283), after release %.2e, max step %.4f\n", held, after, step);
        CHECK(held > 0.12 && after < 1.0e-4 && step < 0.05f && allFinite(out, 2.0f), "freeze sustain / release");
    }

    // Glitch: детерминированно, конечно, без щелчков, звук действительно меняется
    {
        GlitchProcessor g; g.setPlayConfigDetails(2, 2, sr, block);
        setParam(g, "mode", 1); setParam(g, "bpm", 140); setParam(g, "division", 4); setParam(g, "chaos", 80);
        g.prepareToPlay(sr, block);

        std::vector<float> in((size_t) (sr * 3.0) / block * block);
        for (size_t i = 0; i < in.size(); ++i)
            in[i] = 0.4f * (float) std::sin(2.0 * juce::MathConstants<double>::pi * (110.0 + 40.0 * (double) i / sr) * (double) i / sr);
        const auto out = run(g, in, block);

        double diff = 0;
        for (size_t i = 0; i < in.size(); ++i) diff += std::abs(out[0][i] - in[i]);
        const float sineStep = maxStep(in, 0, in.size());
        const float outStep  = maxStep(out[0], 0, out[0].size());
        std::printf("Glitch glitch: mean |out-in| %.3f, max step %.4f (input %.4f)\n", diff / (double) in.size(), outStep, sineStep);
        CHECK(diff / (double) in.size() > 0.02 && outStep < 3.0f * sineStep && allFinite(out, 2.0f), "glitch mode");
    }

    // Tap tempo: 4 нажатия по 500 мс = 120 BPM, пауза больше 2 с начинает заново
    {
        GlitchProcessor::TapTempo tap;
        std::optional<double> result;
        for (double t : { 0.0, 500.0, 1000.0, 1500.0 }) result = tap.tap(t);
        const auto restarted = tap.tap(5000.0);
        std::printf("Tap tempo: %.1f BPM, after pause %s\n", result.value_or(0.0), restarted.has_value() ? "value" : "none");
        CHECK(result.has_value() && std::abs(*result - 120.0) < 0.01 && ! restarted.has_value(), "tap tempo");
    }
}

// Позиции ударов: начала участков выше порога после тишины
static std::vector<int> onsets(const std::vector<float>& x, float threshold)
{
    std::vector<int> result;
    int quiet = 1000;

    for (size_t i = 0; i < x.size(); ++i)
    {
        if (std::abs(x[i]) > threshold && quiet >= 100) result.push_back((int) i);
        quiet = std::abs(x[i]) > threshold * 0.1f ? 0 : quiet + 1;
    }

    return result;
}

static juce::String joinInts(const std::vector<int>& v)
{
    juce::StringArray parts;
    for (int x : v) parts.add(juce::String(x));
    return parts.joinIntoString(" ");
}

static void testDrums()
{
    const double sr = 48000; const int block = 256;
    auto& tempo = GlobalTempo::get();

    // Щелчок-сэмпл: удар виден ровно в сэмпле срабатывания
    const auto clickFile = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("guitartx_click.wav");
    {
        clickFile.deleteFile();
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream>(clickFile);
        auto writer = wav.createWriterFor(stream, juce::AudioFormatWriterOptions{}.withSampleRate(sr).withNumChannels(1).withBitsPerSample(24));
        juce::AudioBuffer<float> click(1, 2000);
        click.clear();
        click.setSample(0, 0, 1.0f);
        writer->writeFromAudioSampleBuffer(click, 0, click.getNumSamples());
    }

    auto makeDrums = [&](std::unique_ptr<DrumMachine>& drums)
    {
        drums = std::make_unique<DrumMachine>();
        drums->setLevelDb(0.0f);   // до prepare: иначе громкость плавно доезжает и первый удар тише
        drums->setPlayConfigDetails(2, 2, sr, block);
        drums->prepareToPlay(sr, block);
        juce::String error;
        CHECK(drums->loadSample(0, clickFile, error), "load click sample: %s", error.toRawUTF8());
    };

    auto silence = [&](double seconds) { return std::vector<float>((size_t) (seconds * sr) / block * block, 0.0f); };

    // 1. Четверти на 120 BPM: ровно каждые 24000 сэмплов
    {
        tempo.setBpm(120.0);
        std::unique_ptr<DrumMachine> drums; makeDrums(drums);
        drums->setPattern(DrumPattern::fromRows("Quarters", DrumPattern::Grid::sixteenth, 0.0f,
                                                { { DrumPattern::Track::kick, "x...x...x...x..." } }), true);
        drums->setPlaying(true);

        const auto hits = onsets(run(*drums, silence(2.1), block)[0], 0.3f);
        std::printf("Drums 120 BPM quarters: %s\n", joinInts(hits).toRawUTF8());
        CHECK(hits == std::vector<int>({ 0, 24000, 48000, 72000, 96000 }), "drum quarter timing");
    }

    // 2. Swing 50 %: каждый второй шаг 1/16 сдвинут на четверть шага (1500 сэмплов)
    {
        tempo.setBpm(120.0);
        std::unique_ptr<DrumMachine> drums; makeDrums(drums);
        drums->setPattern(DrumPattern::fromRows("Swing", DrumPattern::Grid::sixteenth, 50.0f,
                                                { { DrumPattern::Track::kick, "xxxx" } }), true);
        drums->setPlaying(true);

        const auto hits = onsets(run(*drums, silence(0.6), block)[0], 0.3f);
        std::printf("Drums swing 50%%: %s\n", joinInts(hits).toRawUTF8());
        CHECK(hits.size() >= 4 && hits[0] == 0 && hits[1] == 7500 && hits[2] == 12000 && hits[3] == 19500, "drum swing");
    }

    // 3. Смена темпа на ходу: шаг пересчитывается со следующего удара, без двойных ударов
    {
        tempo.setBpm(120.0);
        std::unique_ptr<DrumMachine> drums; makeDrums(drums);
        drums->setPattern(DrumPattern::fromRows("Quarters", DrumPattern::Grid::sixteenth, 0.0f,
                                                { { DrumPattern::Track::kick, "x..." } }), true);
        drums->setPlaying(true);

        const int change = (int) (sr * 0.6) / block * block;
        const auto hits = onsets(run(*drums, silence(2.0), block, [&](int start) { if (start == change) tempo.setBpm(60.0); })[0], 0.3f);
        std::printf("Drums tempo 120 -> 60: %s\n", joinInts(hits).toRawUTF8());
        // 0, 24000; шаг 1 уже назначен на 30000 по 120 BPM, дальше шаги по 12000 (60 BPM) -> 66000
        CHECK(hits.size() >= 3 && hits[0] == 0 && hits[1] == 24000 && hits[2] == 66000, "drum tempo change");
        tempo.setBpm(120.0);
    }

    // 4. Выбор другого паттерна во время игры - с начала следующего такта
    {
        tempo.setBpm(120.0);
        std::unique_ptr<DrumMachine> drums; makeDrums(drums);
        drums->setPattern(DrumPattern::fromRows("A", DrumPattern::Grid::sixteenth, 0.0f,
                                                { { DrumPattern::Track::kick, "x..............." } }), true);
        drums->setPlaying(true);

        const auto b = DrumPattern::fromRows("B", DrumPattern::Grid::sixteenth, 0.0f,
                                             { { DrumPattern::Track::kick, "x.......x......." } });
        const int switchAt = (int) (sr * 0.5) / block * block;
        bool queuedSeen = false;
        const auto hits = onsets(run(*drums, silence(3.2), block, [&](int start)
        {
            if (start == switchAt) { drums->setPattern(b, false); queuedSeen = drums->hasQueuedPattern(); }
        })[0], 0.3f);

        std::printf("Drums queued pattern: %s\n", joinInts(hits).toRawUTF8());
        CHECK(queuedSeen && hits == std::vector<int>({ 0, 96000, 144000 }) && ! drums->hasQueuedPattern(), "queued pattern switch");
    }

    // 5. Синтезированные звуки всех китов: конечные, нужного уровня, затухают в ноль
    {
        for (int kit = 0; kit < 3; ++kit)
            for (int t = 0; t < DrumPattern::numTracks; ++t)
            {
                const auto sound = DrumSynth::render((DrumPattern::Track) t, (DrumSynth::Kit) kit, sr);
                const int n = sound.getNumSamples();
                const float peak = sound.getMagnitude(0, 0, n);
                const float tail = sound.getMagnitude(0, n - 64, 64);
                const float head = sound.getMagnitude(0, 0, juce::jmin(n, 2400));
                bool finite = true;
                for (int i = 0; i < n; ++i) finite = finite && std::isfinite(sound.getSample(0, i));

                CHECK(finite && peak > 0.2f && peak <= 1.0f && tail < 0.01f && head > 0.5f * peak,
                      "drum sound %s / %s: peak %.3f tail %.4f", DrumSynth::kitNames()[kit].toRawUTF8(),
                      DrumPattern::trackNames()[t].toRawUTF8(), peak, tail);
            }
        std::printf("Drum synth: 3 kits x 8 sounds OK\n");
    }

    // 6. Заводские паттерны со всеми китами: без перегруза, уровень разумный
    {
        tempo.setBpm(140.0);
        float worst = 0.0f;
        double quietest = 0.0, loudest = -100.0;

        for (int kit = 0; kit < 3; ++kit)
            for (const auto& pattern : DrumLibrary::getFactoryPatterns())
            {
                DrumMachine drums;
                drums.setPlayConfigDetails(2, 2, sr, block);
                drums.prepareToPlay(sr, block);
                drums.setKit((DrumSynth::Kit) kit);
                drums.setPattern(pattern, true);
                drums.setPlaying(true);

                const auto out = run(drums, silence(3.5), block);
                float peak = 0.0f;
                CHECK(allFinite(out, 1.0f, &peak), "pattern %s kit %d clips (peak %.3f)", pattern.name.toRawUTF8(), kit, peak);
                double e = 0; for (float v : out[0]) e += v * v;
                const double rmsDb = 10.0 * std::log10(e / (double) out[0].size() + 1e-12);
                worst = juce::jmax(worst, peak);
                if (pattern.name != "Click") { quietest = juce::jmin(quietest, rmsDb); loudest = juce::jmax(loudest, rmsDb); }
            }

        std::printf("Drum patterns: max peak %.3f, RMS %.1f ... %.1f dB (default level -10 dB)\n", worst, quietest, loudest);
        CHECK(worst < 1.0f && loudest < -9.0 && quietest > -40.0, "drum pattern levels");
        tempo.setBpm(120.0);
    }

    // 7. Паттерн: текст, XML, библиотека
    {
        const auto& factory = DrumLibrary::getFactoryPatterns();
        CHECK(factory.size() >= 14, "expected at least 14 factory drum patterns, got %d", (int) factory.size());

        const auto djent = std::find_if(factory.begin(), factory.end(), [](const DrumPattern& p) { return p.name == "Djent Groove"; });
        CHECK(djent != factory.end() && djent->length == 32 && djent->rowText(0).startsWith("X..x.x..x..X.x.."), "factory pattern parsing");

        auto xml = djent->toXml();
        const auto back = DrumPattern::fromXml(*xml);
        CHECK(back.has_value() && *back == *djent, "pattern xml round trip");

        const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("guitartx_patterns");
        dir.deleteRecursively();
        DrumLibrary library(dir);
        auto mine = *djent; mine.name = "My Groove"; mine.swing = 20.0f;
        CHECK(library.saveUserPattern(mine) && library.userPatternExists("My Groove"), "save user pattern");
        const auto users = library.getUserPatterns();
        CHECK(users.size() == 1 && users[0] == mine, "load user pattern");
        CHECK(library.deleteUserPattern("My Groove") && library.getUserPatterns().empty(), "delete user pattern");
        dir.deleteRecursively();
        std::printf("Drum library: %d factory patterns, user save/load/delete OK\n", (int) factory.size());
    }

    // 8. Состояние сессии: кит, дорожки, сэмпл, паттерн, темп
    {
        tempo.setBpm(133.0);
        std::unique_ptr<DrumMachine> drums; makeDrums(drums);
        drums->setKit(DrumSynth::Kit::industrial);
        drums->setLevelDb(-3.0f);
        drums->getTrack(1).tune.store(-3.0f);
        drums->getTrack(2).mute.store(true);
        drums->getTrack(3).pan.store(40.0f);
        drums->setPattern(DrumLibrary::getFactoryPatterns()[3], true);

        const auto state = drums->createState();
        tempo.setBpm(90.0);

        DrumMachine other;
        other.restoreState(*state);
        const bool ok = other.getKit() == DrumSynth::Kit::industrial && std::abs(other.getLevelDb() + 3.0f) < 0.01f
                     && std::abs(other.getTrack(1).tune.load() + 3.0f) < 0.01f && other.getTrack(2).mute.load()
                     && std::abs(other.getTrack(3).pan.load() - 40.0f) < 0.01f && other.getSampleFile(0) == clickFile
                     && other.getPattern() == DrumLibrary::getFactoryPatterns()[3] && std::abs(tempo.getBpm() - 133.0) < 0.01;
        CHECK(ok, "drum state round trip");
        tempo.setBpm(120.0);
    }

    // 9. Glitch Sync: доля 1/16 считается от общего темпа
    {
        tempo.setBpm(150.0);
        GlitchProcessor g; g.setPlayConfigDetails(2, 2, sr, block);
        setParam(g, "mode", 0); setParam(g, "bpm", 90); setParam(g, "sync", 1); setParam(g, "division", 4);
        g.prepareToPlay(sr, block);

        std::vector<float> in((size_t) sr / block * block, 0.0f);
        in[500] = 1.0f;
        const auto out = run(g, in, block);
        std::vector<int> hits;
        for (size_t i = 1; i < out[0].size(); ++i) if (std::abs(out[0][i]) > 0.5f) hits.push_back((int) i);

        std::printf("Glitch sync @ 150 BPM: spacing %d (expected 4800)\n", hits.size() > 1 ? hits[1] - hits[0] : 0);
        CHECK(hits.size() > 2 && hits[1] - hits[0] == 4800, "glitch sync");

        g.setTempo(100.0);   // с Sync Tap меняет общий темп
        CHECK(std::abs(tempo.getBpm() - 100.0) < 0.01, "glitch tap with sync sets global tempo");
        tempo.setBpm(120.0);
    }

    // 10. MIDI: Drums play/stop и Tap tempo -> общий темп
    {
        AudioEngine engine;
        MidiController midi(engine);
        int toggles = 0;
        midi.onToggleDrums = [&] { ++toggles; };

        auto cc = [&](int controller, int value)
        {
            midi.postMessage(juce::MidiMessage::controllerEvent(1, controller, value));
            midi.processPending();
        };

        midi.startLearn({ MidiController::Kind::drums, {}, {} });
        cc(30, 127); cc(30, 0);
        cc(30, 127); cc(30, 0);
        cc(30, 127); cc(30, 0);

        midi.startLearn({ MidiController::Kind::tapTempo, {}, {} });
        cc(31, 127); cc(31, 0);

        for (int i = 0; i < 3; ++i) { cc(31, 127); cc(31, 0); juce::Thread::sleep(400); }

        std::printf("MIDI drums: %d toggles, tap tempo -> %.0f BPM\n", toggles, tempo.getBpm());
        CHECK(toggles == 2 && std::abs(tempo.getBpm() - 150.0) < 8.0, "midi drums / tap tempo");
        tempo.setBpm(120.0);
    }

    clickFile.deleteFile();
}

// Синтетический рифф: 'X' - акцент, 'x' - удар (палм-мьют), '-' - нота тянется, '.' - пауза
static std::vector<float> synthRiff(double bpm, int stepsPerBeat, const char* riff, int repeats, double jitterMs,
                                    double sr = 48000.0, juce::int64 seed = 7)
{
    const juce::String text(riff);
    const double step = 60.0 / bpm / stepsPerBeat;
    const int total = text.length() * repeats;
    std::vector<float> out((size_t) ((total * step + 1.5) * sr), 0.0f);
    juce::Random random(seed);

    for (int i = 0; i < total; ++i)
    {
        const auto c = text[i % text.length()];

        if (c != 'x' && c != 'X')
            continue;

        int sustain = 1;
        while (i + sustain < total && text[(i + sustain) % text.length()] == '-') ++sustain;

        const double start = i * step + random.nextDouble() * 2.0 * jitterMs * 0.001 - jitterMs * 0.001;
        const double length = sustain > 1 ? sustain * step : 0.06;   // палм-мьют глохнет быстро
        const double f = random.nextBool() ? 82.4 : 123.5;
        const float amp = c == 'X' ? 0.8f : 0.45f;
        const int s0 = juce::jmax(0, (int) (start * sr));
        double phase = 0.0;

        for (int n = 0; n < (int) ((length + 0.08) * sr) && s0 + n < (int) out.size(); ++n)
        {
            const double t = n / sr;
            phase += f / sr;
            const double saw = 2.0 * (phase - std::floor(phase)) - 1.0;
            const double env = std::exp(-t / (sustain > 1 ? 1.5 : 0.05)) * (t > length ? std::exp(-(t - length) / 0.01) : 1.0);
            const double pick = t < 0.004 ? (random.nextDouble() * 2.0 - 1.0) * 0.8 * (1.0 - t / 0.004) : 0.0;   // щелчок медиатора
            out[(size_t) (s0 + n)] += (float) ((saw * env + pick) * amp);
        }
    }

    return out;
}

static juce::String stepsText(const RiffAnalysis& a)
{
    juce::String text;
    for (int s = 0; s < a.length; ++s) text << (a.strength[(size_t) s] > 0.0f ? 'x' : '.');
    return text;
}

static void testRiffAnalysis()
{
    const double sr = 48000;

    // 1. 16-е на 140 BPM, два повтора, разброс атак +-4 мс
    {
        const auto riff = synthRiff(140.0, 4, "X.xxX.x.xxX.x.x.", 2, 4.0);
        const auto a = RiffAnalyzer::analyze(riff.data(), (int) riff.size(), sr);
        std::printf("Riff 140 / 16ths: %s | %s | conf %.2f\n", a.message.toRawUTF8(), stepsText(a).toRawUTF8(), a.confidence);
        CHECK(a.valid && std::abs(a.bpm - 140.0) < 1.0 && a.grid == DrumPattern::Grid::sixteenth && a.length == 32
              && stepsText(a).startsWith("x.xxx.x.xxx.x.x.") && a.confidence > 0.7, "riff 16ths");
    }

    // 1b. То же с шумом и фоном сети 50 Гц (как у реального DI)
    {
        auto riff = synthRiff(140.0, 4, "X.xxX.x.xxX.x.x.", 2, 4.0, sr, 21);
        juce::Random noise(3);
        for (size_t i = 0; i < riff.size(); ++i)
            riff[i] += 0.004f * (noise.nextFloat() * 2.0f - 1.0f) + 0.01f * (float) std::sin(2.0 * juce::MathConstants<double>::pi * 50.0 * (double) i / sr);
        const auto a = RiffAnalyzer::analyze(riff.data(), (int) riff.size(), sr);
        std::printf("Riff 140 + noise/hum: %s | %s\n", a.message.toRawUTF8(), stepsText(a).toRawUTF8());
        CHECK(a.valid && std::abs(a.bpm - 140.0) < 1.0 && stepsText(a).startsWith("x.xxx.x.xxx.x.x."), "riff with noise");
    }

    // 2. Триоли на 100 BPM
    {
        const auto riff = synthRiff(100.0, 3, "X.xX.xX..X.x", 2, 4.0);
        const auto a = RiffAnalyzer::analyze(riff.data(), (int) riff.size(), sr);
        std::printf("Riff 100 / triplets: %s | %s\n", a.message.toRawUTF8(), stepsText(a).toRawUTF8());
        CHECK(a.valid && std::abs(a.bpm - 100.0) < 1.0 && a.grid == DrumPattern::Grid::eighthTriplet
              && stepsText(a).startsWith("x.xx.xx..x.x"), "riff triplets");
    }

    // 3. Медленный дум с тянущимися нотами: подсказка темпа снимает неоднозначность x2
    {
        const auto riff = synthRiff(75.0, 4, "X---x.x.X-------", 2, 5.0);
        const auto a = RiffAnalyzer::analyze(riff.data(), (int) riff.size(), sr, 80.0);
        std::printf("Riff 75 doom (hint 80): %s | %s\n", a.message.toRawUTF8(), stepsText(a).toRawUTF8());
        CHECK(a.valid && std::abs(a.bpm - 75.0) < 1.5 && stepsText(a).startsWith("x...x.x.x......."), "riff doom with hint");
        CHECK(a.sounding[1] && ! a.sounding[7] && a.sounding[9], "riff sustain / rest detection");
    }

    // 4. Тишина и одиночная нота - не рифф
    {
        std::vector<float> silence((size_t) sr * 2, 0.0f);
        const auto a = RiffAnalyzer::analyze(silence.data(), (int) silence.size(), sr);
        const auto one = synthRiff(120.0, 4, "X...............", 1, 0.0);
        const auto b = RiffAnalyzer::analyze(one.data(), (int) one.size(), sr);
        CHECK(! a.valid && ! b.valid, "riff: silence / single note rejected");
    }
}

//==============================================================================
// Реалистичная "живая" гитара (Karplus-Strong) для проверки LISTEN.
//  X - аккорд-квинта с акцентом, x - палм-мьют, C - открытый аккорд (звенит),
//  h / p - хаммер-он / пулл-офф (без медиатора), s - слайд (без медиатора, не обязан ловиться),
//  '-' - тянуть, '.' - заглушить, r - пауза, но струны звенят дальше.
class KarplusString
{
public:
    explicit KarplusString(double rate) : sr(rate), line((size_t) (rate / 30.0) + 4, 0.0f) {}

    void pluck(double frequency, float amplitude, float brightness, juce::Random& random)
    {
        period = targetPeriod = sr / frequency;
        glide = 1.0;
        float lp = 0.0f;

        // Медиатор заново возбуждает струну: прежнее колебание почти гасится
        for (auto& v : line)
            v *= 0.1f;

        // Возбуждение: шум с фильтром (медиатор ярче, палм-мьют темнее)
        for (int i = 0; i < (int) period; ++i)
        {
            lp += brightness * ((random.nextFloat() * 2.0f - 1.0f) - lp);
            line[(write + line.size() - (size_t) i - 1) % line.size()] += amplitude * lp * 2.0f;
        }
    }

    void legato(double frequency, float amplitude, bool slide)
    {
        targetPeriod = sr / frequency;
        glide = slide ? 1.0 - std::exp(-1.0 / (0.04 * sr)) : 1.0;

        if (! slide)
            period = targetPeriod;

        // Удар пальца: небольшая "встряска" струны без шума медиатора
        for (int i = 0; i < (int) targetPeriod / 2; ++i)
            line[(write + line.size() - (size_t) i - 1) % line.size()] *= 1.0f + amplitude;
    }

    // Затухание за один период (один проход по линии задержки)
    void setDamping(float value) noexcept { damping = value; }

    float next()
    {
        period += (targetPeriod - period) * glide;
        const double readPos = (double) write - period;
        const double wrapped = readPos < 0.0 ? readPos + (double) line.size() : readPos;
        const auto i0 = (size_t) wrapped;
        const float frac = (float) (wrapped - (double) i0);
        const float a = line[i0 % line.size()], b = line[(i0 + 1) % line.size()], c = line[(i0 + 2) % line.size()];
        const float delayed = a + frac * (b - a);
        const float next = delayed + frac * (c - b);
        const float y = damping * 0.5f * (delayed + next);
        line[write] = y;
        write = (write + 1) % line.size();
        return y;
    }

private:
    double sr, period = 100.0, targetPeriod = 100.0, glide = 1.0;
    std::vector<float> line;
    size_t write = 0;
    float damping = 0.99f;
};

struct LiveRiff
{
    std::vector<float> audio;
    juce::String expected;   // x - атака должна найтись, . - не должна, ? - всё равно
};

static LiveRiff synthLiveRiff(double bpm, int stepsPerBeat, const char* pattern, int repeats, double driftMs,
                              float noiseLevel, juce::int64 seed)
{
    const double sr = 48000.0;
    const juce::String text(pattern);
    const double step = 60.0 / bpm / stepsPerBeat;
    const int total = text.length() * repeats;
    juce::Random random(seed);

    LiveRiff riff;
    riff.audio.assign((size_t) ((total * step + 1.5) * sr), 0.0f);

    for (int i = 0; i < text.length(); ++i)
    {
        const auto c = text[i];
        riff.expected << (juce::String("XxCHhp").containsChar(c) ? 'x' : c == 's' ? '?' : '.');
    }

    // Человеческий тайминг: медленный "плавающий" сдвиг + случайный разброс, в сумме до +-driftMs
    std::vector<double> times((size_t) total + 1);
    for (int i = 0; i <= total; ++i)
        times[(size_t) i] = i * step + 0.001 * driftMs * (0.6 * std::sin(i * 0.37 + 1.0) + 0.4 * (random.nextDouble() * 2.0 - 1.0));

    std::vector<KarplusString> strings(4, KarplusString(sr));
    const double low = 82.41;   // E2
    const double chord[] = { 1.0, 1.4983, 2.0, 2.5198 };
    int semis = 0;

    for (int i = 0; i < total; ++i)
    {
        const auto c = text[i % text.length()];
        const int from = juce::jmax(0, (int) (times[(size_t) i] * sr));
        const int to = juce::jmin((int) riff.audio.size(), (int) (times[(size_t) i + 1] * sr));

        if (c == 'X' || c == 'x' || c == 'C')
        {
            semis = c == 'C' ? 5 : (random.nextInt(3) == 0 ? 3 : 0);
            const int voices = c == 'x' ? 1 : c == 'X' ? 3 : 4;

            // Не задействованные струны глушатся рукой
            for (int v = voices; v < 4; ++v)
                strings[(size_t) v].setDamping(0.6f);

            for (int v = 0; v < voices; ++v)
            {
                const double f = low * std::exp2(semis / 12.0) * chord[v];
                strings[(size_t) v].pluck(f, c == 'x' ? 0.8f : 0.6f, c == 'x' ? 0.3f : 0.7f, random);
                strings[(size_t) v].setDamping(c == 'x' ? 0.93f : 0.997f);
            }
        }
        else if (c == 'h' || c == 'p' || c == 's')
        {
            semis += c == 'p' ? -2 : 2;
            strings[0].legato(low * std::exp2(semis / 12.0), c == 's' ? 0.0f : 0.4f, c == 's');
        }
        else if (c == '.')
        {
            for (auto& string : strings)
                string.setDamping(0.7f);
        }

        // Щелчок медиатора: 2-3 мс широкополосного шума (у хаммер-она / слайда его нет)
        const bool picked = c == 'X' || c == 'x' || c == 'C';
        const float click = picked ? 0.2f : 0.0f;

        for (int n = from; n < to; ++n)
        {
            float sum = 0.0f;
            for (auto& string : strings) sum += string.next();

            const int k = n - from;
            if (click > 0.0f && k < 120)
                sum += click * (random.nextFloat() * 2.0f - 1.0f) * (1.0f - (float) k / 120.0f);

            riff.audio[(size_t) n] += sum;
        }
    }

    // Шум, фон сети 50 Гц + гармоника, остаток звенящих струн в конце
    for (size_t n = 0; n < riff.audio.size(); ++n)
    {
        const double t = (double) n / sr;
        riff.audio[n] += noiseLevel * (random.nextFloat() * 2.0f - 1.0f)
                       + noiseLevel * 2.0f * (float) (std::sin(2.0 * juce::MathConstants<double>::pi * 50.0 * t)
                                                     + 0.5 * std::sin(2.0 * juce::MathConstants<double>::pi * 150.0 * t));
    }

    return riff;
}

static int riffMismatches(const RiffAnalysis& a, const juce::String& expected)
{
    int errors = 0;

    for (int s = 0; s < a.length; ++s)
    {
        const auto e = expected[s % expected.length()];
        if (e != '?' && (e == 'x') != (a.strength[(size_t) s] > 0.0f))
            ++errors;
    }

    return errors;
}

static void testListenLiveGuitar()
{
    const double sr = 48000.0;

    struct Case
    {
        const char* name;
        double bpm;
        int spb;
        const char* riff;
        double driftMs;
        float noise;
        std::optional<double> hint;
    };

    const Case cases[] = {
        { "djent chugs + chords",    140.0, 4, "X.xxX.xhx.xxC--.",   8.0, 0.002f, std::nullopt },
        { "gallop thrash",           180.0, 4, "XxxXxxXxxXxxC---",  10.0, 0.002f, std::nullopt },
        { "doom ringing chords",      70.0, 4, "C-------X---x.xr",  15.0, 0.003f, 80.0 },
        { "hammer-ons / pull-offs",  120.0, 4, "Xhp.XhpsX.x.xhx.",  12.0, 0.002f, std::nullopt },
        { "triplets + palm mutes",   100.0, 3, "X.xX.xxhxC--",      10.0, 0.002f, std::nullopt },
        { "sloppy + hum",            125.0, 4, "X.x.xxX.x.xxC-r.",  15.0, 0.008f, std::nullopt },
    };

    int seed = 100;

    for (const auto& c : cases)
    {
        const auto live = synthLiveRiff(c.bpm, c.spb, c.riff, 2, c.driftMs, c.noise, ++seed);
        const auto a = RiffAnalyzer::analyze(live.audio.data(), (int) live.audio.size(), sr, c.hint);
        const int errors = a.valid ? riffMismatches(a, live.expected) : 99;
        const bool gridOk = a.grid == (c.spb == 3 ? DrumPattern::Grid::eighthTriplet : DrumPattern::Grid::sixteenth);

        std::printf("Live %-24s %5.1f BPM: %s | %s (expected %s) errors %d\n", c.name, c.bpm,
                    a.message.toRawUTF8(), stepsText(a).toRawUTF8(), live.expected.toRawUTF8(), errors);
        CHECK(a.valid && std::abs(a.bpm - c.bpm) < 1.5 && gridOk && errors <= 1,
              "live riff '%s': bpm %.1f, %d step errors", c.name, a.bpm, errors);
    }

    // Дубли LISTEN: сохраняются в WAV с темпом в имени, хранятся только последние maxTakes
    {
        const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("GuitarTXTakesTest");
        folder.deleteRecursively();

        DrumMachine drums;
        ListenProcessor listener;
        DrumAssistant assistant(drums, listener);
        assistant.setTakesFolder(folder);

        const auto live = synthLiveRiff(140.0, 4, "X.xxX.xhx.xxC--.", 1, 5.0, 0.002f, 7);
        const auto riff = RiffAnalyzer::analyze(live.audio.data(), (int) live.audio.size(), sr);
        const auto take = assistant.saveTake(live.audio, sr, riff);

        std::vector<float> back;
        double backRate = 0.0;
        juce::String error;
        const bool read = RiffAnalyzer::readFile(take, back, backRate, error);
        CHECK(take.existsAsFile() && take.getFileName().contains("(" + juce::String(juce::roundToInt(riff.bpm)) + " BPM)") && read && backRate == sr
              && back.size() == live.audio.size(), "LISTEN take saved: %s", take.getFileName().toRawUTF8());

        const auto again = read ? RiffAnalyzer::analyze(back.data(), (int) back.size(), backRate) : RiffAnalysis {};
        CHECK(again.valid && std::abs(again.bpm - riff.bpm) < 0.5, "LISTEN take re-analyzes the same");

        for (int i = 0; i < DrumAssistant::maxTakes + 3; ++i)
            assistant.saveTake(std::vector<float>(4800, 0.1f), sr, RiffAnalysis {});

        const int kept = folder.getNumberOfChildFiles(juce::File::findFiles, "Listen *.wav");
        CHECK(kept == DrumAssistant::maxTakes, "LISTEN takes kept: %d", kept);
        CHECK(folder.findChildFiles(juce::File::findFiles, false, "*(no riff)*.wav").size() > 0, "failed take named 'no riff'");

        assistant.setTakesFolder({});
        CHECK(assistant.saveTake(live.audio, sr, riff) == juce::File(), "takes can be switched off");
        folder.deleteRecursively();
    }
}

static void testDrumGenerator()
{
    using T = DrumPattern::Track;
    using S = DrumGenerator::Style;

    // 1. Все стили: валидно, детерминированно, разные seed - разные варианты
    int different = 0;

    for (int st = 0; st < DrumGenerator::numStyles; ++st)
    {
        const auto style = (S) st;
        const auto a = DrumGenerator::byStyle(style, 0.6f, 1234);
        const auto b = DrumGenerator::byStyle(style, 0.6f, 1234);
        const auto c = DrumGenerator::byStyle(style, 0.6f, 98765);

        int kicks = 0, snares = 0;
        for (int s = 0; s < a.length; ++s) { kicks += a.get((int) T::kick, s) > 0; snares += a.get((int) T::snare, s) >= 2; }

        CHECK(a == b && a.length >= 12 && a.length <= 32 && a.get((int) T::kick, 0) > 0 && kicks >= 2 && snares >= 1,
              "style %s: length %d kicks %d snares %d", DrumGenerator::styleNames()[st].toRawUTF8(), a.length, kicks, snares);
        different += (a != c) ? 1 : 0;
    }

    std::printf("Drum generator: %d of %d styles vary by seed\n", different, DrumGenerator::numStyles);
    CHECK(different >= DrumGenerator::numStyles - 1, "style variants differ by seed");

    // 2. Основа стиля: дум - снейр на "три", рок - на 2 и 4, бласт - по очереди с бочкой
    {
        const auto doom = DrumGenerator::byStyle(S::doom, 0.5f, 1);
        const int spb = doom.stepsPerBeat();
        CHECK(doom.get((int) T::snare, 2 * spb) == 3 && doom.get((int) T::snare, spb) == 0, "doom half-time snare");

        const auto rock = DrumGenerator::byStyle(S::rock, 0.5f, 1);
        CHECK(rock.get((int) T::snare, 4) == 3 && rock.get((int) T::snare, 12) == 3, "rock backbeat");
    }

    // 3. По риффу: кик в унисон с атаками (djent, плотно), томы в паузе
    {
        const auto riff = synthRiff(140.0, 4, "X.xxX.x.xx......", 2, 3.0);
        const auto a = RiffAnalyzer::analyze(riff.data(), (int) riff.size(), 48000.0);
        const auto p = DrumGenerator::fromRiff(a, S::djent, 1.0f, 5);

        juce::String kicks;
        for (int s = 0; s < 16; ++s) kicks << (p.get((int) T::kick, s) > 0 ? 'x' : '.');

        bool toms = false;
        for (int s = 10; s < 16; ++s) toms = toms || p.get((int) T::lowTom, s) > 0 || p.get((int) T::highTom, s) > 0;

        std::printf("Riff -> djent kick: %s (riff X.xxX.x.xx......), toms in gap: %s\n", kicks.toRawUTF8(), toms ? "yes" : "no");
        CHECK(kicks == "x.xxx.x.xx......" && p.length == a.length && toms, "kick follows riff");
    }

    // 4. Vary: основа (снейр) на месте, но паттерн другой; сбивка меняет только конец
    {
        const auto base = DrumGenerator::byStyle(S::nuMetal, 0.5f, 77);
        const auto varied = DrumGenerator::vary(base, S::nuMetal, 1.0f, 3);
        bool snareKept = true;

        for (int s = 0; s < base.length; ++s)
            if (base.get((int) T::snare, s) >= 2) snareKept = snareKept && varied.get((int) T::snare, s) == base.get((int) T::snare, s);

        CHECK(varied != base && snareKept, "vary keeps backbone");

        const auto fill = DrumGenerator::makeFill(base, S::nuMetal, 11);
        const int spb = base.stepsPerBeat();
        bool headSame = true, tailBusy = false;

        for (int t = 0; t < DrumPattern::numTracks; ++t)
            for (int s = 0; s < base.length - 2 * spb; ++s)
                headSame = headSame && fill.get(t, s) == base.get(t, s);

        for (int s = base.length - spb; s < base.length; ++s)
            tailBusy = tailBusy || fill.get((int) T::snare, s) > 0 || fill.get((int) T::lowTom, s) > 0 || fill.get((int) T::highTom, s) > 0;

        CHECK(headSame && tailBusy && fill.length == base.length, "fill changes only the end");
    }
}

static void testDrumFillsAndFollow()
{
    const double sr = 48000; const int block = 256;
    auto& tempo = GlobalTempo::get();
    using T = DrumPattern::Track;

    const auto clickFile = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("guitartx_click2.wav");
    {
        clickFile.deleteFile();
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream>(clickFile);
        auto writer = wav.createWriterFor(stream, juce::AudioFormatWriterOptions{}.withSampleRate(sr).withNumChannels(1).withBitsPerSample(24));
        juce::AudioBuffer<float> click(1, 2000);
        click.clear();
        click.setSample(0, 0, 1.0f);
        writer->writeFromAudioSampleBuffer(click, 0, click.getNumSamples());
    }

    // 1. Сбивка каждые 2 повтора, после неё - крэш на сильную долю
    {
        tempo.setBpm(120.0);
        DrumMachine drums;
        drums.setLevelDb(0.0f);
        drums.setPlayConfigDetails(2, 2, sr, block);
        drums.prepareToPlay(sr, block);
        juce::String error;
        CHECK(drums.loadSample((int) T::crash, clickFile, error), "crash click");

        for (int t = 0; t < DrumPattern::numTracks; ++t)
            drums.getTrack(t).mute.store(t != (int) T::crash);

        drums.setStyle(DrumGenerator::Style::rock);
        drums.setFillEvery(2);
        drums.setPattern(DrumPattern::fromRows("Plain", DrumPattern::Grid::sixteenth, 0.0f,
                                               { { T::kick, "x..............." } }), true);

        const auto& fill = drums.getFill();
        bool fillHasHits = false;
        for (int s = 8; s < 16; ++s) fillHasHits = fillHasHits || fill.get((int) T::snare, s) > 0 || fill.get((int) T::lowTom, s) > 0
                                                  || fill.get((int) T::highTom, s) > 0;

        drums.setPlaying(true);
        std::vector<bool> fillFlags;
        const auto out = run(drums, std::vector<float>((size_t) (sr * 6.2) / block * block, 0.0f), block,
                             [&](int start)
                             {
                                 for (double t : { 0.5, 1.5, 2.5, 3.5, 4.5, 5.5 })
                                     if (start == (int) (t * sr) / block * block) fillFlags.push_back(drums.isPlayingFill());
                             });
        const auto hits = onsets(out[0], 0.3f);

        // 1 повтор = 2 с (96000): сбивка во втором, крэш в начале третьего (192000)
        std::printf("Drum fills: fill flags per half-loop %d%d%d%d%d%d, crash at %s\n", (int) fillFlags[0], (int) fillFlags[1],
                    (int) fillFlags[2], (int) fillFlags[3], (int) fillFlags[4], (int) fillFlags[5], joinInts(hits).toRawUTF8());
        CHECK(fillHasHits && ! fillFlags[0] && ! fillFlags[1] && fillFlags[2] && fillFlags[3] && ! fillFlags[4]
              && hits == std::vector<int>({ 192000 }), "fill every 2 loops + crash");
    }

    // 2. FOLLOW: барабаны вступают с первой нотой и подтягиваются к темпу гитары (125 при старте 120)
    {
        tempo.setBpm(120.0);
        ListenProcessor listener;
        DrumMachine drums;
        drums.setOnsetSource(&listener);
        drums.setLevelDb(0.0f);
        drums.setFillEvery(0);

        for (auto* p : { (juce::AudioProcessor*) &listener, (juce::AudioProcessor*) &drums })
        {
            p->setPlayConfigDetails(2, 2, sr, block);
            p->prepareToPlay(sr, block);
        }

        juce::String error;
        CHECK(drums.loadSample((int) T::kick, clickFile, error), "kick click");
        drums.setFillEvery(0);
        drums.setPattern(DrumPattern::fromRows("Quarters", DrumPattern::Grid::sixteenth, 0.0f,
                                               { { T::kick, "x...x...x...x..." } }), true);
        drums.setFollow(true);
        CHECK(drums.isWaitingForFirstNote() && ! drums.isPlaying(), "follow waits for the first note");

        // Гитара: щипки на четверти 125 BPM с 0.3 с, лёгкий разброс
        const double beat = 60.0 / 125.0;
        const int total = (int) (sr * 14.0) / block * block;
        std::vector<float> guitar((size_t) total, 0.0f);
        std::vector<int> plucks;
        juce::Random random(5);

        for (double t = 0.3; t < 13.5; t += beat)
        {
            const int s0 = (int) ((t + (random.nextDouble() - 0.5) * 0.006) * sr);
            plucks.push_back(s0);
            for (int n = 0; n < (int) (0.2 * sr) && s0 + n < total; ++n)
                guitar[(size_t) (s0 + n)] += 0.3f * (float) std::sin(2.0 * juce::MathConstants<double>::pi * 110.0 * n / sr)
                                           * (float) std::exp(-n / (0.05 * sr));
        }

        juce::AudioBuffer<float> buf(2, block);
        juce::MidiBuffer midi;
        std::vector<float> drumOut((size_t) total, 0.0f);

        for (int start = 0; start < total; start += block)
        {
            for (int k = 0; k < block; ++k) { buf.setSample(0, k, guitar[(size_t) (start + k)]); buf.setSample(1, k, guitar[(size_t) (start + k)]); }
            listener.processBlock(buf, midi);
            drums.processBlock(buf, midi);
            for (int k = 0; k < block; ++k) drumOut[(size_t) (start + k)] = buf.getSample(0, k) - guitar[(size_t) (start + k)];
        }

        const auto kicks = onsets(drumOut, 0.3f);

        // Ошибка фазы в последних 3 секундах: удар бочки против ближайшего щипка
        double worst = 0.0;
        int compared = 0;

        for (int k : kicks)
        {
            if (k < (int) (10.0 * sr) || k > (int) (13.3 * sr)) continue;
            int best = 1 << 30;
            for (int p : plucks) best = std::abs(k - p) < std::abs(best) ? k - p : best;
            worst = juce::jmax(worst, std::abs((double) best / sr * 1000.0));
            ++compared;
        }

        const double firstMs = kicks.empty() ? -1.0 : (double) (kicks[0] - plucks[0]) / sr * 1000.0;
        std::printf("FOLLOW: first kick %.1f ms after the first note, tempo 120 -> %.1f BPM, 10-13.3 s phase error <= %.1f ms (%d kicks)\n",
                    firstMs, tempo.getBpm(), worst, compared);
        CHECK(drums.isPlaying() && firstMs >= 0.0 && firstMs < 8.0 && std::abs(tempo.getBpm() - 125.0) < 2.0
              && compared >= 5 && worst < 20.0, "follow start / tempo / phase");
        tempo.setBpm(120.0);
    }

    // 3. Ассистент: анализ буфера -> паттерн по риффу и темп; генерация по стилю; вариация
    {
        tempo.setBpm(100.0);
        ListenProcessor listener;
        DrumMachine drums;
        DrumAssistant assistant(drums, listener);

        const auto riff = synthRiff(150.0, 4, "X.xxX.x.xx.xX.x.", 2, 3.0);
        CHECK(assistant.analyzeBuffer(riff, sr) && std::abs(tempo.getBpm() - 150.0) < 1.0 && assistant.hasRiff()
              && drums.getPattern().name.startsWith("Riff"), "assistant: riff -> pattern + tempo");

        assistant.useRiff = false;
        drums.setStyle(DrumGenerator::Style::blast);
        assistant.generate();
        const bool styled = drums.getPattern().name.startsWith("Blast");
        const auto before = drums.getPattern();
        assistant.vary();
        CHECK(styled && drums.getPattern().name.endsWith("(var)"), "assistant: style generate / vary (%s)", drums.getPattern().name.toRawUTF8());
        juce::ignoreUnused(before);

        // LISTEN: запись идёт через FIFO узла
        listener.setPlayConfigDetails(2, 2, sr, block);
        listener.prepareToPlay(sr, block);
        listener.setCapturing(true);
        juce::AudioBuffer<float> buf(2, block); juce::MidiBuffer midi;
        for (int b = 0; b < 40; ++b) { buf.clear(); buf.setSample(0, 5, 0.5f); listener.processBlock(buf, midi); }
        std::vector<float> captured;
        listener.drainCapture(captured);
        CHECK(captured.size() == (size_t) (40 * block) && std::abs(captured[5] - 0.5f) < 1e-6f, "listen capture fifo");
        tempo.setBpm(120.0);
    }

    clickFile.deleteFile();
}

// Learn для всех действий (кнопки окна MIDI): назначение, срабатывание, таймаут
static void testMidiLearnActions()
{
    AudioEngine engine;
    MidiController midi(engine);
    using K = MidiController::Kind;

    std::map<K, int> fired;
    midi.onPresetStep     = [&](int d) { ++fired[d > 0 ? K::nextPreset : K::previousPreset]; };
    midi.onToggleTuner    = [&] { ++fired[K::tuner]; };
    midi.onToggleRecord   = [&] { ++fired[K::record]; };
    midi.onToggleSnapshot = [&] { ++fired[K::snapshot]; };
    midi.onToggleDrums    = [&] { ++fired[K::drums]; };
    midi.onListen         = [&] { ++fired[K::listen]; };
    bool timedOut = false;
    midi.onLearnTimeout   = [&] { timedOut = true; };

    auto cc = [&](int controller, int value)
    {
        midi.postMessage(juce::MidiMessage::controllerEvent(1, controller, value));
        midi.processPending();
    };

    const std::vector<K> kinds { K::nextPreset, K::previousPreset, K::tuner, K::record, K::snapshot, K::drums, K::listen };
    int controller = 40;
    bool ok = true;

    for (auto kind : kinds)
    {
        midi.startLearn({ kind, {}, {} });
        // Пока ждём - таймер не отменяет Learn (так было: окно MIDI сбрасывалось через ~30 мс)
        ok = ok && ! midi.checkLearnTimeout(juce::Time::getMillisecondCounterHiRes() + 1000.0) && midi.isLearning();
        cc(controller, 127); cc(controller, 0);      // назначение
        cc(controller, 127); cc(controller, 0);      // нажатие
        ok = ok && ! midi.isLearning() && fired[kind] == 1;
        ++controller;
    }

    CHECK(ok && midi.getMappings().size() == kinds.size(), "learn all actions (%d mappings)", (int) midi.getMappings().size());

    // Ноты вместо CC (Arduino через Hairless MIDI часто шлёт Note On / Off)
    {
        auto note = [&](int number, bool on)
        {
            midi.postMessage(on ? juce::MidiMessage::noteOn(1, number, (juce::uint8) 100) : juce::MidiMessage::noteOff(1, number));
            midi.processPending();
        };

        const int before = fired[K::snapshot];
        midi.startLearn({ K::snapshot, {}, {} });
        note(60, true); note(60, false);      // назначение
        note(60, true); note(60, false);      // нажатие
        note(60, true); note(60, false);      // ещё раз
        const auto* mapping = midi.findMapping({ K::snapshot, {}, {} });
        std::printf("MIDI learn by note: %s, fired %d\n", mapping != nullptr ? midi.describe(*mapping).toRawUTF8() : "none",
                    fired[K::snapshot] - before);
        CHECK(mapping != nullptr && MidiController::isNote(mapping->controller) && fired[K::snapshot] - before == 2,
              "learn by note on / off");

        auto xml = midi.createXml();
        MidiController other(engine);
        other.restoreFromXml(*xml);
        const auto* restored = other.findMapping({ K::snapshot, {}, {} });
        CHECK(restored != nullptr && restored->controller == mapping->controller, "note mapping saved");
    }

    // Hold: снапшот B только пока держишь
    {
        std::vector<std::pair<K, bool>> holds;
        midi.onHold = [&](K kind, bool down) { holds.emplace_back(kind, down); };
        midi.setSwitchMode({ K::snapshot, {}, {} }, MidiController::SwitchMode::latching);

        const auto* mapping = midi.findMapping({ K::snapshot, {}, {} });
        const int before = fired[K::snapshot];
        const int note = mapping->controller - MidiController::noteBase;

        midi.postMessage(juce::MidiMessage::noteOn(1, note, (juce::uint8) 100));  midi.processPending();
        midi.postMessage(juce::MidiMessage::noteOn(1, note, (juce::uint8) 100));  midi.processPending();   // дребезг: без нового события
        midi.postMessage(juce::MidiMessage::noteOff(1, note));                    midi.processPending();

        std::printf("MIDI hold: %d events (%s)\n", (int) holds.size(), midi.describe(*mapping).toRawUTF8());
        CHECK(holds.size() == 2 && holds[0] == std::make_pair(K::snapshot, true) && holds[1] == std::make_pair(K::snapshot, false)
              && fired[K::snapshot] == before && midi.describe(*mapping).contains("[hold]"), "hold mode for snapshot");
    }

    midi.startLearn({ K::snapshot, {}, {} });
    const bool cancelled = midi.checkLearnTimeout(juce::Time::getMillisecondCounterHiRes() + MidiController::learnTimeoutMs + 10.0);
    CHECK(cancelled && timedOut && ! midi.isLearning(), "learn timeout");
    std::printf("MIDI learn: %d actions learned and triggered, timeout OK\n", (int) kinds.size());
}

// Граф лупера для тестов: Listen (часы) -> Looper -> Drums
struct LooperRig
{
    static constexpr double sr = 48000.0;
    static constexpr int block = 240;   // 48000 и 96000 делятся нацело

    ListenProcessor listener;
    LooperProcessor looper;
    DrumMachine drums;

    LooperRig()
    {
        looper.setClockSource(&listener);
        looper.setDrums(&drums);
        drums.setOnsetSource(&listener);
        drums.setLevelDb(0.0f);
        drums.setFillEvery(0);

        for (auto* p : { (juce::AudioProcessor*) &listener, (juce::AudioProcessor*) &looper, (juce::AudioProcessor*) &drums })
        {
            p->setPlayConfigDetails(2, 2, sr, block);
            p->prepareToPlay(sr, block);
        }
    }

    // beforeBlock(start): команды; возвращает выход (левый канал)
    std::vector<float> run(const std::vector<float>& input, const std::function<void(int)>& beforeBlock = {})
    {
        std::vector<float> out(input.size(), 0.0f);
        juce::AudioBuffer<float> buf(2, block);
        juce::MidiBuffer midi;

        for (size_t start = 0; start + block <= input.size(); start += block)
        {
            if (beforeBlock) beforeBlock((int) start);

            for (int k = 0; k < block; ++k)
            {
                buf.setSample(0, k, input[start + (size_t) k]);
                buf.setSample(1, k, input[start + (size_t) k]);
            }

            listener.processBlock(buf, midi);
            looper.processBlock(buf, midi);
            drums.processBlock(buf, midi);

            for (int k = 0; k < block; ++k)
                out[start + (size_t) k] = buf.getSample(0, k);
        }

        return out;
    }
};

static std::vector<int> peaksAbove(const std::vector<float>& x, float threshold, int from = 0)
{
    std::vector<int> result;
    for (size_t i = (size_t) from; i < x.size(); ++i)
        if (std::abs(x[i]) > threshold && (result.empty() || (int) i - result.back() > 100))
            result.push_back((int) i);
    return result;
}

static void testLooper()
{
    using T = DrumPattern::Track;
    auto& tempo = GlobalTempo::get();
    const double sr = LooperRig::sr;

    // 1. Свободный луп 2 с: повтор ровно через длину, темп 120 по длине, барабаны вступают с началом лупа
    {
        tempo.setBpm(90.0);
        LooperRig rig;
        rig.drums.setPattern(DrumPattern::fromRows("Q", DrumPattern::Grid::sixteenth, 0.0f, { { T::kick, "x..............." } }), true);
        for (int t = 1; t < DrumPattern::numTracks; ++t) rig.drums.getTrack(t).mute.store(true);
        rig.drums.setLevelDb(-60.0f);   // барабаны почти не слышны: проверяем лупер

        std::vector<float> in((size_t) (sr * 7.0), 0.0f);
        in[1000] = 0.5f;

        bool drumsStarted = false;
        int drumsStartBlock = -1;
        const auto out = rig.run(in, [&](int start)
        {
            if (start == 0)     rig.looper.pressMain();
            if (start == 96000) rig.looper.pressMain();
            if (! drumsStarted && rig.drums.isRunningNow()) { drumsStarted = true; drumsStartBlock = start; }
        });

        const auto hits = peaksAbove(out, 0.3f);
        std::printf("Looper free: hits %s, tempo %.1f, bars %d, drums started at block %d\n", joinInts(hits).toRawUTF8(),
                    tempo.getBpm(), rig.looper.getBars(), drumsStartBlock);
        CHECK(hits.size() >= 3 && hits[0] == 1000 && hits[1] == 97000 && hits[2] == 193000
              && std::abs(tempo.getBpm() - 120.0) < 0.01 && rig.looper.getBars() == 1
              && drumsStarted && drumsStartBlock == 96000 + LooperRig::block, "free loop / tempo / drums with loop");
        tempo.setBpm(120.0);
    }

    // 2. Наложение, Undo / Redo, второй слой; x2
    {
        LooperRig rig;
        rig.looper.setDrumsWithLoop(false);
        std::vector<float> in((size_t) (sr * 16.0), 0.0f);
        in[1000] = 0.4f;           // основа: позиция 1000
        in[96000 + 30000] = 0.4f;  // слой 1: позиция 30000 (наложение 2.5..3 с)
        in[96000 * 3 + 60000] = 0.4f; // слой 2: позиция 60000

        std::map<int, std::vector<int>> passes;   // проход лупа -> позиции ударов
        const auto out = rig.run(in, [&](int start)
        {
            switch (start)
            {
                case 0:            rig.looper.pressMain(); break;   // запись
                case 96000:        rig.looper.pressMain(); break;   // игра
                case 96000 + 24000:rig.looper.pressMain(); break;   // наложение 1
                case 96000 + 48000:rig.looper.pressMain(); break;   // игра
                case 96000 * 2 + 10:break;
                case 96000 * 3:    rig.looper.undo(); break;        // проход 3 - без слоя 1
                case 96000 * 3 + 48000: rig.looper.redo(); rig.looper.pressMain(); break;   // вернуть, наложение 2
                case 96000 * 3 + 72000: rig.looper.pressMain(); break;
                case 96000 * 5:    rig.looper.doubleLength(); break;
                default: break;
            }
        });

        auto positionsIn = [&](int from, int to)
        {
            std::vector<int> result;
            for (int h : peaksAbove(out, 0.2f, from))
                if (h < to) result.push_back(h - from);
            return result;
        };

        const auto pass2 = positionsIn(96000 * 2, 96000 * 3);   // основа + слой 1
        const auto pass3 = positionsIn(96000 * 3, 96000 * 3 + 40000);   // undo: только основа
        const auto pass5 = positionsIn(96000 * 4, 96000 * 5);   // основа + слой 1 + слой 2
        const auto doubled = positionsIn(96000 * 6, 96000 * 8); // после x2 (длина 4 с): каждый удар дважды

        std::printf("Looper layers: pass2 %s | undo %s | pass5 %s | x2 %s, length %.1f s\n", joinInts(pass2).toRawUTF8(),
                    joinInts(pass3).toRawUTF8(), joinInts(pass5).toRawUTF8(), joinInts(doubled).toRawUTF8(), rig.looper.getLengthSeconds());

        CHECK(pass2 == std::vector<int>({ 1000, 30000 }) && pass3 == std::vector<int>({ 1000 })
              && pass5 == std::vector<int>({ 1000, 30000, 60000 }), "overdub / undo / redo");
        CHECK(std::abs(rig.looper.getLengthSeconds() - 4.0) < 0.001
              && doubled == std::vector<int>({ 1000, 30000, 60000, 97000, 126000, 156000 }), "double length");
    }

    // 3. Синхронно с барабанами (120 BPM, такт 96000): запись "с доли" задним числом, конец - на доле
    {
        tempo.setBpm(120.0);
        LooperRig rig;
        rig.drums.setPattern(DrumPattern::fromRows("Silent", DrumPattern::Grid::sixteenth, 0.0f, { { T::kick, "................" } }), true);
        rig.drums.setPlaying(true);

        std::vector<float> in((size_t) (sr * 9.0), 0.0f);
        in[97000] = 0.5f;    // до нажатия - попадёт из буфера
        in[150000] = 0.5f;

        const auto out = rig.run(in, [&](int start)
        {
            if (start == 100080) rig.looper.pressMain();          // 4 % такта после доли 96000
            if (start == 192000 + 5040) rig.looper.pressMain();   // сразу после доли 192000 - луп 1 такт
        });

        const auto hits = peaksAbove(out, 0.3f, 192000 + 6000);
        std::printf("Looper sync: loop %.3f s, bars %d, hits %s\n", rig.looper.getLengthSeconds(), rig.looper.getBars(),
                    joinInts(hits).toRawUTF8());
        CHECK(std::abs(rig.looper.getLengthSeconds() - 2.0) < 0.001 && rig.looper.getBars() == 1
              && hits.size() >= 4 && hits[0] == 246000 && hits[1] == 289000 && hits[2] == 342000 && hits[3] == 385000,
              "sync record from the downbeat / close on the bar");

        // Ожидание доли: нажатие в середине такта - запись с начала следующего
        LooperRig rig2;
        rig2.drums.setPattern(DrumPattern::fromRows("Silent", DrumPattern::Grid::sixteenth, 0.0f, { { T::kick, "................" } }), true);
        rig2.drums.setPlaying(true);
        bool waited = false;
        rig2.run(std::vector<float>((size_t) (sr * 5.0), 0.0f), [&](int start)
        {
            if (start == 150000) rig2.looper.pressMain();
            if (start == 180000) waited = rig2.looper.isWaitingForBar() && rig2.looper.getState() == LooperProcessor::State::armed;
            if (start == 200160) waited = waited && rig2.looper.getState() == LooperProcessor::State::recording;
        });
        CHECK(waited, "armed until the next bar");
    }

    // 4. Шов лупа без щелчка: непрерывный синус, длина - не целое число периодов
    {
        LooperRig rig;
        rig.looper.setDrumsWithLoop(false);
        const int length = 96000;
        std::vector<float> in((size_t) (sr * 6.0), 0.0f);
        for (int i = 0; i < length + 2000; ++i)
            in[(size_t) i] = 0.3f * (float) std::sin(2.0 * juce::MathConstants<double>::pi * 97.3 * i / sr);

        const auto out = rig.run(in, [&](int start)
        {
            if (start == 0) rig.looper.pressMain();
            if (start == length) rig.looper.pressMain();
        });

        float seam = 0.0f, inside = 0.0f;
        for (int i = 2 * length - 400; i < 2 * length + 400; ++i) seam = juce::jmax(seam, std::abs(out[(size_t) i] - out[(size_t) i - 1]));
        for (int i = 2 * length + 10000; i < 2 * length + 20000; ++i) inside = juce::jmax(inside, std::abs(out[(size_t) i] - out[(size_t) i - 1]));
        std::printf("Looper seam: max step %.4f at the seam, %.4f inside\n", seam, inside);
        CHECK(seam < 2.0f * inside, "loop seam crossfade");
    }

    // 5. Стоп / игра / очистка; сохранение WAV
    {
        LooperRig rig;
        rig.looper.setDrumsWithLoop(false);
        std::vector<float> in((size_t) (sr * 6.0), 0.0f);
        in[500] = 0.5f;
        const auto out = rig.run(in, [&](int start)
        {
            if (start == 0) rig.looper.pressMain();
            if (start == 48000) rig.looper.pressMain();
            if (start == 96000) rig.looper.stop();
            if (start == 144000) rig.looper.play();
        });

        const auto hits = peaksAbove(out, 0.3f);
        const auto file = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("guitartx_loop.wav");
        juce::String error;
        const bool saved = rig.looper.saveToFile(file, error);
        const bool sizeOk = file.getSize() > 48000 * 6;
        file.deleteFile();

        rig.looper.clear();
        rig.run(std::vector<float>(LooperRig::block, 0.0f));

        std::printf("Looper stop/play: %s, saved %s\n", joinInts(hits).toRawUTF8(), saved ? "yes" : error.toRawUTF8());
        CHECK(hits == std::vector<int>({ 500, 48500, 144500, 192500, 240500 }) && saved && sizeOk
              && rig.looper.getState() == LooperProcessor::State::empty, "stop / play / save / clear");
    }
}

// Отметка этапа для CI: при падении процесса последняя отметка показывает, где
static void stage(const char* name)
{
    if (onCi)
        std::printf("::notice::test stage %s\n", name);

    std::fflush(stdout);
}

//==============================================================================
// Модели усилителя: конечный выход, громкость близка к Modern, звучат по-разному
static std::vector<float> runDistortion(int model, float gain, std::vector<float> input)
{
    const double sr = 48000.0;
    const int block = 256;
    DistortionProcessor d;
    d.setPlayConfigDetails(2, 2, sr, block);
    setParam(d, "model", (float) model);
    setParam(d, "gain", gain);
    d.prepareToPlay(sr, block);

    juce::AudioBuffer<float> buf(2, block);
    juce::MidiBuffer midi;

    for (size_t i = 0; i + (size_t) block <= input.size(); i += (size_t) block)
    {
        for (int k = 0; k < block; ++k)
        {
            buf.setSample(0, k, input[i + (size_t) k]);
            buf.setSample(1, k, input[i + (size_t) k]);
        }

        d.processBlock(buf, midi);

        for (int k = 0; k < block; ++k)
            input[i + (size_t) k] = buf.getSample(0, k);
    }

    return input;
}

// v0.6.0: свой WAV в лупере, запись "с начала лупа" (точный сэмпл), движок в режиме плагина
static void testLooperFilesAndSync()
{
    auto& tempo = GlobalTempo::get();
    const auto folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("guitartx_loopfile_test");
    folder.deleteRecursively();
    folder.createDirectory();

    // 1. WAV 44.1 кГц, 2 с, щелчок на 0.5 с -> луп 2 с на 48 кГц, щелчок на 24000, повтор через 96000
    {
        const auto file = folder.getChildFile("loop.wav");
        {
            juce::AudioBuffer<float> clip(1, 88200);
            clip.clear();
            clip.setSample(0, 22050, 0.8f);

            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream>(file);
            auto writer = wav.createWriterFor(stream, juce::AudioFormatWriterOptions {}
                                                          .withSampleRate(44100.0).withNumChannels(1).withBitsPerSample(24));
            CHECK(writer != nullptr && writer->writeFromAudioSampleBuffer(clip, 0, clip.getNumSamples()), "write test loop wav");
        }

        tempo.setBpm(90.0);
        LooperRig rig;
        rig.looper.setDrumsWithLoop(false);

        juce::String error;
        const bool loaded = rig.looper.loadFromFile(file, error);
        CHECK(loaded, "looper load: %s", error.toRawUTF8());

        std::vector<float> in((size_t) (LooperRig::sr * 5.0), 0.0f);
        const auto out = rig.run(in);
        const auto hits = peaksAbove(out, 0.2f);

        std::printf("Looper file: hits %s, length %.3f s, tempo %.1f, bars %d\n", joinInts(hits).toRawUTF8(),
                    rig.looper.getLengthSeconds(), tempo.getBpm(), rig.looper.getBars());

        CHECK(hits.size() >= 2 && std::abs(hits[0] - 24000) <= 3 && std::abs(hits[1] - hits[0] - 96000) <= 1
              && std::abs(rig.looper.getLengthSeconds() - 2.0) < 0.001
              && std::abs(tempo.getBpm() - 120.0) < 0.01 && rig.looper.getBars() == 1, "loop from file");
        CHECK(rig.looper.getState() == LooperProcessor::State::playing && rig.looper.getNextLoopStart() > 0,
              "loaded loop plays, next cycle known");

        juce::String badError;
        CHECK(! rig.looper.loadFromFile(folder.getChildFile("missing.wav"), badError) && badError.isNotEmpty(),
              "missing file is reported");
        tempo.setBpm(120.0);
    }

    // 2. Рекордер стартует ровно в заданный сэмпл часов графа (узел записи - раньше Listen)
    {
        const double sr = 48000.0;
        const int block = 256, blocks = 200;
        const juce::int64 startAt = 10037;

        Recorder recorder;
        Recorder::Options options;
        options.folder = folder;
        options.format = Recorder::Format::float32;
        options.recordStems = true;
        recorder.setOptions(options);

        ListenProcessor listener;
        listener.setPlayConfigDetails(2, 2, sr, block);
        listener.prepareToPlay(sr, block);
        recorder.setClockSource(&listener);

        auto inNode  = recorder.createInputNode();
        auto outNode = recorder.createOutputNode();
        auto guitar  = recorder.createStemNode(Recorder::Stem::guitar);
        auto loop    = recorder.createStemNode(Recorder::Stem::loop);
        auto drums   = recorder.createStemNode(Recorder::Stem::drums);

        for (auto* node : { inNode.get(), outNode.get(), guitar.get(), loop.get(), drums.get() })
        {
            node->setPlayConfigDetails(2, 2, sr, block);
            node->prepareToPlay(sr, block);
        }

        auto signal = [](juce::int64 i) { return (float) (i % 1000) / 1000.0f - 0.5f; };

        juce::String error;
        CHECK(recorder.startAt(startAt, error), "recorder startAt: %s", error.toRawUTF8());
        CHECK(recorder.isWaitingToStart(), "recorder waits for the start sample");

        juce::AudioBuffer<float> buf(2, block);
        juce::MidiBuffer midi;
        bool startedInTime = true;

        for (int b = 0; b < blocks; ++b)
        {
            for (int k = 0; k < block; ++k)
            {
                buf.setSample(0, k, signal((juce::int64) b * block + k));
                buf.setSample(1, k, signal((juce::int64) b * block + k));
            }

            inNode->processBlock(buf, midi);
            listener.processBlock(buf, midi);
            guitar->processBlock(buf, midi);
            loop->processBlock(buf, midi);
            drums->processBlock(buf, midi);
            outNode->processBlock(buf, midi);

            // Блок, где лежит startAt, уже пройден - ожидания нет
            if ((juce::int64) (b + 1) * block > startAt && recorder.isWaitingToStart())
                startedInTime = false;
        }

        recorder.stop();

        int channels = 0;
        double rate = 0.0;
        const auto di  = readWav(recorder.getLastDiFile(), 0, channels, rate);
        const auto wet = readWav(recorder.getLastWetFile(), 0, channels, rate);
        const auto gtr = readWav(recorder.getLastStemFile(Recorder::Stem::guitar), 0, channels, rate);

        const auto expectedLength = (size_t) ((juce::int64) blocks * block - startAt);
        std::printf("Recorder startAt: DI %d samples (expected %d), first %.4f (expected %.4f)\n", (int) di.size(),
                    (int) expectedLength, di.empty() ? 0.0f : di[0], signal(startAt));

        CHECK(startedInTime && di.size() == expectedLength && wet.size() == expectedLength && gtr.size() == expectedLength
              && std::abs(di[0] - signal(startAt)) < 1.0e-6f && std::abs(wet[0] - signal(startAt)) < 1.0e-6f
              && std::abs(gtr[0] - signal(startAt)) < 1.0e-6f, "recording starts at the exact sample");
    }

    // 3. Движок плагина: без аудиоустройства, темп от хоста
    {
        AudioEngine engine { AudioEngine::PluginMode {} };
        CHECK(engine.isPlugin() && engine.getDeviceManager().getCurrentAudioDevice() == nullptr, "plugin engine has no device");

        engine.prepareForHost(48000.0, 256);

        juce::AudioBuffer<float> buf(2, 256);
        juce::MidiBuffer midi;
        AudioEngine::HostTransport transport;
        transport.bpm = 97.0;
        transport.ppqPosition = 1.0;
        transport.playing = true;

        bool finite = true;

        for (int b = 0; b < 50; ++b)
        {
            for (int k = 0; k < 256; ++k)
            {
                buf.setSample(0, k, 0.1f * (float) std::sin(k * 0.05));
                buf.setSample(1, k, 0.0f);
            }

            engine.processForHost(buf, midi, transport);

            for (int ch = 0; ch < 2; ++ch)
                for (int k = 0; k < 256; ++k)
                    finite = finite && std::isfinite(buf.getSample(ch, k));
        }

        std::printf("Plugin engine: tempo %.1f, %s\n", tempo.getBpm(), engine.getDeviceDescription().toRawUTF8());
        CHECK(std::abs(tempo.getBpm() - 97.0) < 1.0e-6 && finite && engine.getDeviceDescription().contains("VST3"),
              "plugin engine takes the host tempo");

        engine.releaseForHost();
        tempo.setBpm(120.0);
    }

    folder.deleteRecursively();
}

static void testAmpModels()
{
    const double sr = 48000.0;
    const int n = 256 * 750;   // 4 с
    std::vector<float> riff((size_t) n);

    // Чаги на E2 и аккорд на A2 + E3: затухающие ноты с гармониками
    for (int i = 0; i < n; ++i)
    {
        const double t = i / sr, local = std::fmod(t, 0.25);
        const bool chord = std::fmod(t, 1.0) >= 0.75;
        const double f = chord ? 110.0 : 82.41;
        float s = 0.0f;

        for (int h = 1; h <= 6; ++h)
            s += (float) (std::sin(2.0 * juce::MathConstants<double>::pi * f * h * t) / h);

        if (chord)
            s += 0.7f * (float) std::sin(2.0 * juce::MathConstants<double>::pi * 164.81 * t);

        riff[(size_t) i] = 0.25f * s * (float) std::exp(-local * (chord ? 4.0 : 18.0));
    }

    auto rmsDb = [] (const std::vector<float>& x, size_t from)
    {
        double sum = 0.0;
        for (size_t i = from; i < x.size(); ++i) sum += (double) x[i] * x[i];
        return 10.0 * std::log10(sum / (double) (x.size() - from) + 1.0e-20);
    };

    const auto modern = runDistortion(0, 30.0f, riff);
    const double modernDb = rmsDb(modern, 4800);

    double checksum = 0.0;
    for (size_t i = 0; i < modern.size(); i += 7) checksum += std::abs((double) modern[i]) * (double) (i % 13 + 1);
    std::printf("Amp models: Modern %.2f dB (checksum %.6f)\n", modernDb, checksum);
    // Эталон - исходный дисторшн v0.4.1: Modern обязан звучать как раньше (старые пресеты)
    CHECK(std::abs(checksum / 23109.305125 - 1.0) < 1.0e-3, "Modern changed vs v0.4.1: checksum %.6f", checksum);

    const auto names = DistortionProcessor::modelNames();
    CHECK(names.size() == 5, "expected 5 amp models");

    for (int model = 1; model < names.size(); ++model)
    {
        for (float gain : { 10.0f, 30.0f, 45.0f })
        {
            const auto out = runDistortion(model, gain, riff);
            bool finite = true;
            for (float v : out) finite = finite && std::isfinite(v) && std::abs(v) < 4.0f;

            const double db = rmsDb(out, 4800);
            const double reference = rmsDb(runDistortion(0, gain, riff), 4800);
            double diff = 0.0;
            for (size_t i = 4800; i < out.size(); ++i) diff += std::abs((double) out[i] - (double) modern[i]);

            std::printf("  %-10s gain %2.0f: %6.2f dB (Modern %6.2f, %+.2f)\n", names[model].toRawUTF8(), gain, db, reference, db - reference);
            CHECK(finite, "%s: output not finite / too loud", names[model].toRawUTF8());
            CHECK(std::abs(db - reference) < 3.0, "%s gain %g: level %.2f dB vs Modern %.2f", names[model].toRawUTF8(), gain, db, reference);

            if (gain == 30.0f)
                CHECK(diff / (double) (out.size() - 4800) > 0.005, "%s sounds the same as Modern", names[model].toRawUTF8());
        }
    }
}

//==============================================================================
// Новые педали v0.5: компрессор, модуляция, wah, гармонайзер
static std::vector<float> runEffect(EffectBase& effect, std::vector<float> input,
                                    std::initializer_list<std::pair<const char*, float>> parameters)
{
    const double sr = 48000.0;
    const int block = 256;
    effect.setPlayConfigDetails(2, 2, sr, block);

    for (const auto& [id, value] : parameters)
        setParam(effect, id, value);

    effect.prepareToPlay(sr, block);
    juce::AudioBuffer<float> buf(2, block);
    juce::MidiBuffer midi;

    for (size_t i = 0; i + (size_t) block <= input.size(); i += (size_t) block)
    {
        for (int k = 0; k < block; ++k)
            for (int ch = 0; ch < 2; ++ch)
                buf.setSample(ch, k, input[i + (size_t) k]);

        effect.processBlock(buf, midi);

        for (int k = 0; k < block; ++k)
            input[i + (size_t) k] = buf.getSample(0, k);
    }

    return input;
}

static double rmsDbOf(const std::vector<float>& x, size_t from, size_t to)
{
    double sum = 0.0;
    for (size_t i = from; i < to; ++i) sum += (double) x[i] * x[i];
    return 10.0 * std::log10(sum / (double) juce::jmax((size_t) 1, to - from) + 1.0e-20);
}

static std::vector<float> sineSignal(double hz, double seconds, float amplitude)
{
    std::vector<float> x((size_t) (seconds * 48000.0) / 256 * 256);
    for (size_t i = 0; i < x.size(); ++i)
        x[i] = amplitude * (float) std::sin(2.0 * juce::MathConstants<double>::pi * hz * (double) i / 48000.0);
    return x;
}

static void testNewPedals()
{
    const double sr = 48000.0;

    // 1. Компрессор: разница громких и тихих фраз уменьшается
    {
        auto input = sineSignal(220.0, 2.0, 1.0f);
        for (size_t i = 0; i < input.size(); ++i)
            input[i] *= (i / 24000) % 2 == 0 ? 0.5f : 0.05f;   // 0.5 с громко / 0.5 с тихо

        CompressorProcessor comp;
        const auto out = runEffect(comp, input, { { "threshold", -30.0f }, { "ratio", 8.0f }, { "attack", 2.0f },
                                                  { "release", 60.0f }, { "makeup", 0.0f } });
        const double inDiff  = rmsDbOf(input, 54000, 72000) - rmsDbOf(input, 30000, 48000);
        const double outDiff = rmsDbOf(out, 54000, 72000) - rmsDbOf(out, 30000, 48000);
        std::printf("Compressor: loud/quiet %.1f dB -> %.1f dB, status \"%s\"\n", inDiff, outDiff, comp.getStatusText().toRawUTF8());
        CHECK(outDiff < inDiff - 8.0 && outDiff > 2.0, "compressor: dynamics %.1f -> %.1f dB", inDiff, outDiff);
    }

    // 2. Модуляция: Chorus / Flanger / Phaser меняют звук без скачка громкости, Tremolo качает громкость
    {
        juce::Random random(5);
        std::vector<float> noise((size_t) sr);
        for (auto& v : noise) v = 0.2f * (random.nextFloat() * 2.0f - 1.0f);

        for (int mode = 0; mode < 3; ++mode)
        {
            ModulationProcessor mod;
            const auto out = runEffect(mod, noise, { { "mode", (float) mode }, { "depth", 70.0f }, { "feedback", 40.0f },
                                                     { "mix", 100.0f }, { "rate", 1.0f } });
            double diff = 0.0;
            bool finite = true;
            for (size_t i = 0; i < out.size(); ++i) { diff += std::abs(out[i] - noise[i]); finite = finite && std::isfinite(out[i]); }
            const double db = rmsDbOf(out, 4800, out.size()) - rmsDbOf(noise, 4800, noise.size());
            std::printf("Modulation %s: level %+.1f dB\n", mod.getStatusText().toRawUTF8(), db);
            CHECK(finite && diff / (double) out.size() > 0.01 && std::abs(db) < 4.0, "modulation mode %d", mode);
        }

        ModulationProcessor tremolo;
        const auto out = runEffect(tremolo, sineSignal(440.0, 1.0, 0.5f), { { "mode", 3.0f }, { "depth", 100.0f }, { "rate", 4.0f } });
        double loud = -200.0, quiet = 200.0;
        for (size_t w = 4800; w + 480 < out.size(); w += 480)
        {
            const double db = rmsDbOf(out, w, w + 480);
            loud = std::max(loud, db); quiet = std::min(quiet, db);
        }
        std::printf("Tremolo: swing %.1f dB\n", loud - quiet);
        CHECK(loud - quiet > 15.0, "tremolo depth");
    }

    // 3. Wah: пятка пропускает низ, носок - верх; Auto открывается от громкой игры
    {
        auto through = [](float position, double hz)
        {
            WahProcessor wah;
            const auto in = sineSignal(hz, 0.5, 0.3f);
            const auto out = runEffect(wah, in, { { "mode", 0.0f }, { "position", position }, { "mix", 100.0f } });
            return rmsDbOf(out, 12000, out.size()) - rmsDbOf(in, 12000, in.size());
        };

        const double heelLow = through(0.0f, 400.0), heelHigh = through(0.0f, 2000.0);
        const double toeLow = through(100.0f, 400.0), toeHigh = through(100.0f, 2000.0);
        std::printf("Wah: heel 400 Hz %+.1f / 2 kHz %+.1f dB, toe 400 Hz %+.1f / 2 kHz %+.1f dB\n", heelLow, heelHigh, toeLow, toeHigh);
        CHECK(heelLow > heelHigh + 6.0 && toeHigh > toeLow + 6.0, "wah sweep");

        WahProcessor loudWah, quietWah;
        runEffect(loudWah, sineSignal(300.0, 0.5, 0.5f), { { "mode", 1.0f }, { "sens", -40.0f } });
        runEffect(quietWah, sineSignal(300.0, 0.5, 0.01f), { { "mode", 1.0f }, { "sens", -40.0f } });
        CHECK(loudWah.getCurrentPosition() > 0.7f && quietWah.getCurrentPosition() < 0.2f,
              "auto wah: loud %.2f quiet %.2f", loudWah.getCurrentPosition(), quietWah.getCurrentPosition());
    }

    // 4. Гармонайзер: ступени лада и реальный сдвиг
    {
        using H = HarmonizerProcessor;
        CHECK(H::diatonicShift(64, 4, 1, 2) == 3 && H::diatonicShift(66, 4, 1, 2) == 3 && H::diatonicShift(67, 4, 1, 2) == 4,
              "harmonizer: thirds in E minor");
        CHECK(H::diatonicShift(60, 0, 0, 2) == 4 && H::diatonicShift(62, 0, 0, 2) == 3 && H::diatonicShift(71, 0, 0, 4) == 6,
              "harmonizer: C major third / fifth");
        CHECK(H::diatonicShift(64, 4, 1, 7) == 12 && H::diatonicShift(64, 4, 1, -2) == -4 && H::diatonicShift(65, 4, 1, 2) == 2,
              "harmonizer: octave, third below, note outside the scale");

        // A3 (220 Гц) в ми миноре: терция вверх - C4 (261.6 Гц)
        std::vector<float> input((size_t) (1.5 * sr) / 256 * 256);
        for (size_t i = 0; i < input.size(); ++i)
        {
            const double t = (double) i / sr;
            for (int h = 1; h <= 4; ++h)
                input[i] += (float) (0.3 / h * std::sin(2.0 * juce::MathConstants<double>::pi * 220.0 * h * t));
        }

        HarmonizerProcessor harmonizer;
        const auto out = runEffect(harmonizer, input, { { "key", 4.0f }, { "scale", 1.0f }, { "voice1", 6.0f },
                                                        { "voice2", 0.0f }, { "mix", 100.0f } });
        std::vector<float> harmony(out.size());
        for (size_t i = 0; i < out.size(); ++i) harmony[i] = out[i] - input[i];

        PitchDetector detector;
        detector.prepare(sr);
        detector.push(harmony.data() + harmony.size() - 8192, 8192);
        const float hz = detector.detect().frequency;
        std::printf("Harmonizer: A3 -> %.1f Hz (expected 261.6), detected note %d\n", hz, harmonizer.getDetectedNote());
        CHECK(std::abs(1200.0f * std::log2(hz / 261.63f)) < 25.0f && harmonizer.getDetectedNote() == 57, "harmonizer third up");

        // Низкие ноты drop-строя и смена ноты: A1 (55 Гц) -> E2 (82 Гц) - детектор ведёт обе, без октавных ошибок
        auto tone = [sr](double hz, double seconds)
        {
            std::vector<float> v((size_t) (seconds * sr) / 256 * 256);
            for (size_t i = 0; i < v.size(); ++i)
                for (int h = 1; h <= 6; ++h)
                    v[i] += (float) (0.3 / h * std::sin(2.0 * juce::MathConstants<double>::pi * hz * h * (double) i / sr));
            return v;
        };

        HarmonizerProcessor low;
        runEffect(low, tone(55.0, 0.6), { { "voice1", 6.0f }, { "mix", 100.0f } });
        const int lowNote = low.getDetectedNote();
        auto two = tone(55.0, 0.6);
        const auto e2 = tone(82.41, 0.6);
        two.insert(two.end(), e2.begin(), e2.end());
        HarmonizerProcessor change;
        runEffect(change, two, { { "voice1", 6.0f }, { "mix", 100.0f } });
        std::printf("Harmonizer: A1 -> note %d (33), A1 then E2 -> note %d (40)\n", lowNote, change.getDetectedNote());
        CHECK(lowNote == 33 && change.getDetectedNote() == 40, "harmonizer low notes");
    }

    // 5. Кабинет: позиция микрофона темнее к краю, расстояние убирает низ; IR B смешивается с моделью
    {
        auto cabinetGain = [sr](std::initializer_list<std::pair<const char*, float>> parameters, double hz)
        {
            CabinetProcessor cab;
            const auto in = sineSignal(hz, 0.5, 0.2f);
            const auto out = runEffect(cab, in, parameters);
            juce::ignoreUnused(sr);
            return rmsDbOf(out, 12000, out.size()) - rmsDbOf(in, 12000, in.size());
        };

        const double centre6k = cabinetGain({ { "model", 1.0f } }, 4000.0);
        const double edge6k   = cabinetGain({ { "model", 1.0f }, { "position", 100.0f } }, 4000.0);
        const double close100 = cabinetGain({ { "model", 1.0f } }, 110.0);
        const double far100   = cabinetGain({ { "model", 1.0f }, { "distance", 100.0f } }, 110.0);
        std::printf("Cabinet mic: 4 kHz centre %+.1f / edge %+.1f dB, 110 Hz close %+.1f / far %+.1f dB\n",
                    centre6k, edge6k, close100, far100);
        CHECK(edge6k < centre6k - 5.0 && far100 < close100 - 3.0, "cabinet mic position / distance");

        // IR B: короткий тёмный отклик (экспонента), смешивается со встроенной моделью
        const auto irFile = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("gtx_ir_b.wav");
        {
            irFile.deleteFile();
            juce::AudioBuffer<float> ir(1, 2048);
            for (int i = 0; i < ir.getNumSamples(); ++i) ir.setSample(0, i, std::exp(-(float) i / 40.0f));
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream>(irFile);
            auto writer = wav.createWriterFor(stream, juce::AudioFormatWriterOptions {}.withSampleRate(sr).withNumChannels(1).withBitsPerSample(24));
            writer->writeFromAudioSampleBuffer(ir, 0, ir.getNumSamples());
        }

        auto blended = [&](float mix)
        {
            CabinetProcessor cab;
            cab.loadImpulseResponse(irFile, CabinetProcessor::slotB);
            auto in = sineSignal(4000.0, 1.0, 0.2f);

            // Свёртка готовится в фоне: даём ей время, затем меряем
            cab.setPlayConfigDetails(2, 2, sr, 256);
            setParam(cab, "model", 1.0f);
            setParam(cab, "mix", mix);
            cab.prepareToPlay(sr, 256);
            juce::AudioBuffer<float> warm(2, 256); juce::MidiBuffer midi;
            for (int k = 0; k < 40; ++k) { warm.clear(); cab.processBlock(warm, midi); juce::Thread::sleep(5); }

            const auto out = runEffect(cab, in, { { "model", 1.0f }, { "mix", mix } });
            return std::make_pair(rmsDbOf(out, 24000, out.size()) - rmsDbOf(in, 24000, in.size()), cab.getStatusText());
        };

        const auto [modelOnly, statusA] = blended(0.0f);
        const auto [irOnly, statusB] = blended(100.0f);
        std::printf("Cabinet IR B at 4 kHz: mix 0 %+.1f dB, mix 100 %+.1f dB, status \"%s\"\n", modelOnly, irOnly, statusB.toRawUTF8());
        CHECK(irOnly < modelOnly - 6.0 && statusB.contains("IR B"), "cabinet IR B blend");
        irFile.deleteFile();
    }

    // 6. Оконечник Distortion: по умолчанию выключен, включённый - другой звук без скачка громкости
    {
        std::vector<float> riff((size_t) sr * 2);
        for (size_t i = 0; i < riff.size(); ++i)
        {
            const double t = (double) i / sr, local = std::fmod(t, 0.25);
            riff[i] = 0.25f * (float) (std::sin(2.0 * juce::MathConstants<double>::pi * 82.41 * t)
                                       + 0.5 * std::sin(2.0 * juce::MathConstants<double>::pi * 164.8 * t)) * (float) std::exp(-local * 10.0);
        }

        for (int model = 0; model < 5; ++model)
        {
            DistortionProcessor plain, powered;
            const auto a = runEffect(plain, riff, { { "model", (float) model } });
            const auto b = runEffect(powered, riff, { { "model", (float) model }, { "power", 80.0f }, { "sag", 70.0f },
                                                      { "resonance", 6.0f } });
            double diff = 0.0;
            bool finite = true;
            for (size_t i = 0; i < a.size(); ++i) { diff += std::abs(a[i] - b[i]); finite = finite && std::isfinite(b[i]); }
            const double db = rmsDbOf(b, 4800, b.size()) - rmsDbOf(a, 4800, a.size());
            std::printf("Power amp, model %d: level %+.1f dB\n", model, db);
            CHECK(finite && diff / (double) a.size() > 0.002 && std::abs(db) < 4.0, "power amp section, model %d", model);
        }
    }
}

//==============================================================================
// Стресс всех эффектов: крайние значения каждого параметра и "кручение ручек" во время игры.
// Ловит NaN / Inf, перегруз, щелчки (одиночные выбросы второй разности) и всплески времени обработки
struct StressResult
{
    bool finite = true;
    float peak = 0.0f;
    double clickRatio = 0.0;   // макс. |d2| к локальному RMS(d2)
    double clickAt = 0.0;      // секунда
    double avgBlockUs = 0.0, maxBlockUs = 0.0;
};

static StressResult stressRun(EffectBase& effect, const std::vector<float>& input, int block, bool automate, juce::int64 seed,
                              std::vector<double>* blockTimes = nullptr)
{
    const double sr = 48000.0;
    effect.setPlayConfigDetails(2, 2, sr, block);
    effect.prepareToPlay(sr, block);

    juce::AudioBuffer<float> buf(2, block);
    juce::MidiBuffer midi;
    juce::Random random(seed);
    std::vector<float> out(input.size(), 0.0f);
    auto& params = effect.getParameters();
    StressResult r;
    double total = 0.0;
    int blocks = 0;

    for (size_t start = 0; start + (size_t) block <= input.size(); start += (size_t) block)
    {
        // Каждые ~50 мс одна случайная ручка плавно не двигается, а прыгает - как резкий поворот или MIDI
        if (automate && blocks % juce::jmax(1, 2400 / block) == 0 && ! params.isEmpty())
        {
            auto* p = params[random.nextInt(params.size())];
            if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(p))
                if (ranged->getParameterID() != EffectBase::enabledParameterId)
                    ranged->setValueNotifyingHost(random.nextFloat());
        }

        for (int k = 0; k < block; ++k)
            for (int ch = 0; ch < 2; ++ch)
                buf.setSample(ch, k, input[start + (size_t) k]);

        const auto t0 = juce::Time::getHighResolutionTicks();
        effect.processBlock(buf, midi);
        const double us = juce::Time::highResolutionTicksToSeconds(juce::Time::getHighResolutionTicks() - t0) * 1.0e6;
        total += us;
        r.maxBlockUs = std::max(r.maxBlockUs, us);
        if (blockTimes != nullptr)
            blockTimes->push_back(us);
        ++blocks;

        for (int k = 0; k < block; ++k)
        {
            const float v = buf.getSample(0, k);
            r.finite = r.finite && std::isfinite(v);
            r.peak = std::max(r.peak, std::abs(v));
            out[start + (size_t) k] = std::isfinite(v) ? v : 0.0f;
        }
    }

    r.avgBlockUs = total / juce::jmax(1, blocks);

    // Щелчок: |d2| много больше, чем RMS(d2) вокруг (окно 20 мс), и не тише -40 дБ
    std::vector<double> d2(out.size(), 0.0);
    for (size_t i = 2; i < out.size(); ++i)
        d2[i] = (double) out[i] - 2.0 * out[i - 1] + out[i - 2];

    const size_t window = 960;
    double sum = 0.0;
    std::vector<double> prefix(d2.size() + 1, 0.0);
    for (size_t i = 0; i < d2.size(); ++i) prefix[i + 1] = prefix[i] + d2[i] * d2[i];
    juce::ignoreUnused(sum);

    for (size_t i = window + 4800; i + window < d2.size(); ++i)
    {
        const double rms = std::sqrt((prefix[i + window] - prefix[i - window]) / (2.0 * window)) + 1.0e-7;
        const double ratio = std::abs(d2[i]) / rms;

        if (std::abs(d2[i]) > 0.01 && ratio > r.clickRatio)
        {
            r.clickRatio = ratio;
            r.clickAt = (double) i / sr;
        }
    }

    return r;
}

// Плавное "кручение" одного параметра от минимума к максимуму шагами 1/127 (как MIDI CC / экспрессия)
// toggle = false: плавный проход min -> max; true: резкие прыжки 15 % <-> 85 % каждые 100 мс (как MIDI / снапшот)
static StressResult sweepRun(EffectBase& effect, const juce::String& parameterId, const std::vector<float>& input, int block,
                             bool toggle = false)
{
    const double sr = 48000.0;
    effect.setPlayConfigDetails(2, 2, sr, block);
    effect.prepareToPlay(sr, block);
    auto* parameter = effect.getValueTreeState().getParameter(parameterId);

    juce::AudioBuffer<float> buf(2, block);
    juce::MidiBuffer midi;
    std::vector<float> out(input.size(), 0.0f);
    StressResult r;
    const size_t blocks = input.size() / (size_t) block;

    for (size_t b = 0; b < blocks; ++b)
    {
        const float position = toggle ? ((b / (size_t) juce::jmax(1, 4800 / block)) % 2 == 1 ? 0.85f : 0.15f)
                                      : juce::jlimit(0.0f, 1.0f, (float) b / (float) (blocks * 3 / 4));
        parameter->setValueNotifyingHost(std::round(position * 127.0f) / 127.0f);

        for (int k = 0; k < block; ++k)
            for (int ch = 0; ch < 2; ++ch)
                buf.setSample(ch, k, input[b * (size_t) block + (size_t) k]);

        effect.processBlock(buf, midi);

        for (int k = 0; k < block; ++k)
        {
            const float v = buf.getSample(0, k);
            r.finite = r.finite && std::isfinite(v);
            r.peak = std::max(r.peak, std::abs(v));
            out[b * (size_t) block + (size_t) k] = std::isfinite(v) ? v : 0.0f;
        }
    }

    std::vector<double> prefix(out.size() + 1, 0.0), d2(out.size(), 0.0);
    for (size_t i = 2; i < out.size(); ++i) d2[i] = (double) out[i] - 2.0 * out[i - 1] + out[i - 2];
    for (size_t i = 0; i < d2.size(); ++i) prefix[i + 1] = prefix[i] + d2[i] * d2[i];

    const size_t window = 960;
    for (size_t i = window + 4800; i + window < d2.size(); ++i)
    {
        const double rms = std::sqrt((prefix[i + window] - prefix[i - window]) / (2.0 * window)) + 1.0e-7;
        if (std::abs(d2[i]) > 0.005 && std::abs(d2[i]) / rms > r.clickRatio)
        {
            r.clickRatio = std::abs(d2[i]) / rms;
            r.clickAt = (double) i / sr;
        }
    }

    return r;
}

static void testStressAllEffects()
{
    const double sr = 48000.0;

    // Живой рифф (Karplus-Strong), пик -6 дБ, плюс тишина (хвосты, денормалы)
    auto riff = synthLiveRiff(120.0, 4, "X.xxX.xhx.xxC--.", 3, 10.0, 0.002f, 77).audio;
    riff.resize(riff.size() + (size_t) sr, 0.0f);
    float inPeak = 0.0f;
    for (auto v : riff) inPeak = std::max(inPeak, std::abs(v));
    for (auto& v : riff) v *= 0.5f / inPeak;

    std::printf("\nStress: default / random knob jumps (peak dB, click ratio) | CPU avg / worst-of-best max us, block 64 (budget 1333)\n");

    for (const auto& descriptor : EffectRegistry::getAll())
    {
        auto base = descriptor.create();
        const auto reference = stressRun(*base, riff, 256, false, 1);

        auto jumpy = descriptor.create();
        const auto jumps = stressRun(*jumpy, riff, 256, true, 5);

        // Один и тот же прогон 5 раз: для каждого блока - лучшее время (шум планировщика отсеивается),
        // худший блок из этих лучших - настоящий пик нагрузки эффекта
        double avg = 1.0e9;
        std::vector<double> bestPerBlock;
        for (int rep = 0; rep < 5; ++rep)
        {
            auto timed = descriptor.create();
            std::vector<double> times;
            const auto t = stressRun(*timed, riff, 64, true, 7, &times);
            avg = std::min(avg, t.avgBlockUs);

            if (bestPerBlock.empty())
                bestPerBlock = times;
            else
                for (size_t b = 0; b < std::min(times.size(), bestPerBlock.size()); ++b)
                    bestPerBlock[b] = std::min(bestPerBlock[b], times[b]);
        }
        const double worst = bestPerBlock.empty() ? 0.0 : *std::max_element(bestPerBlock.begin(), bestPerBlock.end());

        std::printf("  %-11s ref %+5.1f dB click %5.1f | jumps %+5.1f dB click %5.1f @%.2fs | cpu %6.1f / %7.1f us%s\n",
                    descriptor.typeId.toRawUTF8(), 20.0 * std::log10(reference.peak + 1e-9), reference.clickRatio,
                    20.0 * std::log10(jumps.peak + 1e-9), jumps.clickRatio, jumps.clickAt, avg, worst,
                    reference.finite && jumps.finite ? "" : "  NaN!");
        CHECK(reference.finite && jumps.finite, "%s: NaN / Inf", descriptor.typeId.toRawUTF8());

        // Каждый параметр: плавный проход min -> max и крайние значения
        for (auto* p : base->getParameters())
        {
            auto* ranged = dynamic_cast<juce::RangedAudioParameter*>(p);
            if (ranged == nullptr || ranged->getParameterID() == EffectBase::enabledParameterId)
                continue;

            auto swept = descriptor.create();
            const auto sweep = sweepRun(*swept, ranged->getParameterID(), riff, 256);
            auto toggled = descriptor.create();
            const auto jump = sweepRun(*toggled, ranged->getParameterID(), riff, 256, true);

            float extremePeak = 0.0f;
            bool extremeFinite = true;
            for (const float value : { 0.0f, 1.0f })
            {
                auto effect = descriptor.create();
                effect->getValueTreeState().getParameter(ranged->getParameterID())->setValueNotifyingHost(value);
                const auto r = stressRun(*effect, riff, 256, false, 3);
                extremePeak = std::max(extremePeak, r.peak);
                extremeFinite = extremeFinite && r.finite;
            }

            const double sweepDb = 20.0 * std::log10(sweep.peak + 1e-9), extremeDb = 20.0 * std::log10(extremePeak + 1e-9);
            const double clickLimit = std::max(25.0, reference.clickRatio * 1.6);
            const bool clicky = sweep.clickRatio > clickLimit || jump.clickRatio > clickLimit;

            if (clicky || extremeDb > 6.0 || ! sweep.finite || ! extremeFinite)
                std::printf("     !! %-10s sweep click %5.1f @%.2fs peak %+5.1f | jump click %5.1f @%.2fs | extreme peak %+5.1f dB%s\n",
                            ranged->getParameterID().toRawUTF8(), sweep.clickRatio, sweep.clickAt, sweepDb,
                            jump.clickRatio, jump.clickAt, extremeDb, sweep.finite && extremeFinite ? "" : "  NaN!");

            CHECK(sweep.finite && extremeFinite, "%s %s: NaN / Inf", descriptor.typeId.toRawUTF8(), ranged->getParameterID().toRawUTF8());
        }
    }
}

// Сэмплер на входе: щипок запускает сэмпл, высота - по сыгранной ноте, гитара не слышна
static void testInputSampler()
{
    const double sr = 48000.0;
    const int block = 128;
    const auto file = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("guitartx_sampler_test.wav");
    file.deleteFile();

    // Сэмпл: A3 (220 Гц) с гармониками и затуханием, 44.1 кГц
    {
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> stream = file.createOutputStream();
        auto writer = wav.createWriterFor(stream, juce::AudioFormatWriterOptions {}.withSampleRate(44100.0).withNumChannels(1).withBitsPerSample(24));
        juce::AudioBuffer<float> data(1, 44100);
        for (int i = 0; i < data.getNumSamples(); ++i)
        {
            const double t = i / 44100.0;
            float v = 0.0f;
            for (int h = 1; h <= 4; ++h)
                v += (float) (0.3 / h * std::sin(juce::MathConstants<double>::twoPi * 220.0 * h * t));
            data.setSample(0, i, v * (float) std::exp(-2.0 * t));
        }
        writer->writeFromAudioSampleBuffer(data, 0, data.getNumSamples());
    }

    InputSampler sampler;
    juce::String error;
    CHECK(sampler.load(file, error), "sampler load: %s", error.toRawUTF8());
    std::printf("Sampler: root detected %d (57 = A3), %.2f s\n", sampler.getDetectedRoot(), sampler.getSampleSeconds());
    CHECK(sampler.getDetectedRoot() == 57, "sampler root note");

    // Гитара: щипки E2 (0.1 с) и A2 (0.6 с), Karplus-Strong
    std::vector<float> guitar((size_t) (1.2 * sr), 0.0f);
    juce::Random random(3);
    auto pluck = [&](double start, double hz)
    {
        const int period = (int) std::lround(sr / hz);
        std::vector<float> ks((size_t) period);
        for (auto& v : ks) v = random.nextFloat() * 2.0f - 1.0f;
        int idx = 0;
        for (size_t i = (size_t) (start * sr); i < guitar.size(); ++i)
        {
            const int next = (idx + 1) % period;
            const float y = ks[(size_t) idx];
            ks[(size_t) idx] = 0.996f * 0.5f * (ks[(size_t) idx] + ks[(size_t) next]);
            idx = next;
            guitar[i] = 0.4f * y;   // новая нота заменяет старую, как на одной струне
        }
    };
    pluck(0.1, 82.41);
    pluck(0.6, 110.0);

    auto run = [&](InputSampler& s)
    {
        s.setPlayConfigDetails(2, 2, sr, block);
        s.prepareToPlay(sr, block);
        std::vector<float> out(guitar.size(), 0.0f);
        juce::AudioBuffer<float> buf(2, block);
        juce::MidiBuffer midi;

        for (size_t start = 0; start + (size_t) block <= guitar.size(); start += (size_t) block)
        {
            for (int ch = 0; ch < 2; ++ch)
                for (int k = 0; k < block; ++k)
                    buf.setSample(ch, k, guitar[start + (size_t) k]);

            s.processBlock(buf, midi);

            for (int k = 0; k < block; ++k)
                out[start + (size_t) k] = buf.getSample(0, k);
        }
        return out;
    };

    auto pitchAt = [sr](const std::vector<float>& out, double from)
    {
        PitchDetector detector;
        detector.prepare(sr);
        detector.push(out.data() + (size_t) (from * sr), 8192);
        return detector.detect().frequency;
    };

    sampler.setEnabled(true);
    const auto out = run(sampler);

    // Задержка до звука после первого щипка
    size_t first = (size_t) (0.1 * sr);
    while (first < out.size() && std::abs(out[first]) < 1.0e-3f)
        ++first;
    const double latencyMs = 1000.0 * ((double) first / sr - 0.1);

    const float hz1 = pitchAt(out, 0.2), hz2 = pitchAt(out, 0.7);
    std::printf("Sampler: %d triggers, last note %d, latency %.1f ms, E2 -> %.1f Hz (82.4), A2 -> %.1f Hz (110)\n",
                sampler.getTriggerCount(), sampler.getLastNote(), latencyMs, hz1, hz2);
    CHECK(sampler.getTriggerCount() == 2 && sampler.getLastNote() == 45, "sampler triggers");
    CHECK(std::abs(1200.0f * std::log2(hz1 / 82.41f)) < 30.0f && std::abs(1200.0f * std::log2(hz2 / 110.0f)) < 30.0f,
          "sampler follows the played note");
    CHECK(latencyMs > 0.0 && latencyMs < 45.0, "sampler latency %.1f ms", latencyMs);

    // Follow pitch выключен - сэмпл в своей высоте
    InputSampler fixedPitch;
    fixedPitch.load(file, error);
    fixedPitch.setFollowPitch(false);
    fixedPitch.setEnabled(true);
    const auto fixedOut = run(fixedPitch);
    const float hzFixed = pitchAt(fixedOut, 0.2);
    std::printf("Sampler fixed pitch: %d triggers, %.1f Hz (220)\n", fixedPitch.getTriggerCount(), hzFixed);
    CHECK(fixedPitch.getTriggerCount() == 2 && std::abs(1200.0f * std::log2(hzFixed / 220.0f)) < 30.0f, "sampler fixed pitch");

    // Выключен - гитара как есть
    InputSampler off;
    off.load(file, error);
    off.setEnabled(false);
    const auto offOut = run(off);
    float diff = 0.0f;
    for (size_t i = 0; i < offOut.size() - (size_t) block; ++i)
        diff = std::max(diff, std::abs(offOut[i] - guitar[i]));
    CHECK(diff < 1.0e-6f && off.getTriggerCount() == 0, "sampler off: guitar passes (%.6f)", diff);

    file.deleteFile();
}

// THD компрессора на низкой ноте при самых быстрых attack / release: усиление не должно "дрожать" с волной
static void testCompressorDistortion()
{
    for (float release : { 10.0f, 40.0f, 150.0f })
    {
        CompressorProcessor comp;
        const auto in = sineSignal(82.41, 1.0, 0.5f);
        const auto out = runEffect(comp, in, { { "threshold", -40.0f }, { "ratio", 10.0f }, { "attack", 0.1f },
                                               { "release", release }, { "makeup", 0.0f } });
        double fundamental = 0.0, harmonics = 0.0;

        for (int h = 1; h <= 10; ++h)
        {
            double re = 0.0, im = 0.0;

            for (size_t i = out.size() / 2; i < out.size(); ++i)
            {
                const double phase = juce::MathConstants<double>::twoPi * 82.41 * h * (double) i / 48000.0;
                re += out[i] * std::cos(phase);
                im += out[i] * std::sin(phase);
            }

            (h == 1 ? fundamental : harmonics) += re * re + im * im;
        }

        const double thd = 100.0 * std::sqrt(harmonics / juce::jmax(1.0e-12, fundamental));
        std::printf("Compressor THD at 82 Hz, release %4.0f ms: %.2f %%\n", release, thd);
        CHECK(thd < 2.0, "compressor THD %.2f %% at release %.0f ms", thd, release);
    }
}

static void testEditHistory()
{
    AudioEngine engine;
    engine.createDefaultRack();   // gate, distortion, cabinet

    auto* dist = engine.getEffect(1);
    setParam(*dist, "gain", 20.0f);

    EditHistory history(engine, 1, 100);
    history.reset();
    CHECK(! history.canUndo() && ! history.canRedo(), "history must start empty");

    // Правка фиксируется, когда значение продержалось один опрос
    setParam(*dist, "gain", 30.0f);
    const bool firstPoll = history.poll();
    const bool secondPoll = history.poll();
    CHECK(! firstPoll && secondPoll && history.getNumUndoSteps() == 1, "settled edit must become one step (%d %d, steps %d)",
          (int) firstPoll, (int) secondPoll, history.getNumUndoSteps());

    // Поворот ручки (значение меняется на каждом опросе) - один шаг после остановки
    for (float g = 31.0f; g <= 36.0f; g += 1.0f)
    {
        setParam(*dist, "gain", g);
        history.poll();
    }

    history.poll();
    CHECK(history.getNumUndoSteps() == 2, "knob turn must be one step, got %d", history.getNumUndoSteps());

    // Undo / Redo без перестройки цепочки
    auto undone = history.undo();
    const bool samePedal = engine.getEffect(1) == dist;
    CHECK(undone.apply == AudioEngine::ApplyResult::inPlace && samePedal, "undo of a knob must not rebuild the chain");
    CHECK(std::abs(valueOf(*dist, "gain") - 30.0f) < 0.05f, "undo restores gain 30, got %.2f", valueOf(*dist, "gain"));
    CHECK(undone.what == "Distortion", "undo label '%s'", undone.what.toRawUTF8());

    auto redone = history.redo();
    CHECK(redone.done() && std::abs(valueOf(*dist, "gain") - 36.0f) < 0.05f, "redo restores gain 36, got %.2f", valueOf(*dist, "gain"));

    history.undo();
    history.undo();
    CHECK(std::abs(valueOf(*dist, "gain") - 20.0f) < 0.05f && ! history.canUndo() && history.getNumRedoSteps() == 2,
          "two undos return to the start");

    // Новая правка после Undo стирает Redo
    setParam(*dist, "gain", 25.0f);
    history.poll();
    history.poll();
    CHECK(! history.canRedo() && history.getNumUndoSteps() == 1, "new edit must clear redo");

    // Незафиксированная правка: Undo сразу возвращает значение до неё
    setParam(*dist, "gain", 50.0f);
    history.undo();
    CHECK(std::abs(valueOf(*dist, "gain") - 25.0f) < 0.05f, "undo of an unsettled edit, got %.2f", valueOf(*dist, "gain"));
    history.redo();

    // Переключение A/B - не правка
    const int stepsBefore = history.getNumUndoSteps();
    engine.selectScene(1);
    history.poll();
    history.poll();
    CHECK(history.getNumUndoSteps() == stepsBefore, "A/B switch must not be an undo step");

    // Undo в B остаётся в B
    setParam(*dist, "gain", 60.0f);
    history.poll();
    history.poll();
    history.undo();
    CHECK(engine.getActiveScene() == 1 && std::abs(valueOf(*dist, "gain") - 50.0f) < 0.05f,
          "undo in snapshot B: active %d, gain %.2f", engine.getActiveScene(), valueOf(*dist, "gain"));
    engine.selectScene(0);
    history.reset();

    // Состав цепочки: Undo пересобирает её
    CHECK(engine.insertEffect(DelayProcessor::typeId) != nullptr, "insert delay");
    history.poll();
    history.poll();
    auto chainUndo = history.undo();
    CHECK(chainUndo.rebuilt() && engine.getNumEffects() == 3 && chainUndo.what == "Pedal chain",
          "undo of an added pedal: rebuilt %d, pedals %d, label '%s'", (int) chainUndo.rebuilt(), engine.getNumEffects(),
          chainUndo.what.toRawUTF8());
    history.redo();
    CHECK(engine.getNumEffects() == 4 && engine.getEffect(3)->getTypeId() == DelayProcessor::typeId, "redo of an added pedal");

    // Лимит шагов
    {
        EditHistory small(engine, 0, 3);
        small.reset();

        for (int i = 0; i < 6; ++i)
        {
            setParam(*engine.getEffect(1), "gain", 10.0f + (float) i);
            small.poll();
        }

        CHECK(small.getNumUndoSteps() == 3, "history limit 3, got %d", small.getNumUndoSteps());
    }

    // Параметр под MIDI-экспрессией: его движение - не правка, Undo его не трогает
    {
        EditHistory expression(engine, 1, 100);
        expression.setIgnoredParameters([](const juce::String& type, const juce::String& id)
                                        { return type == DistortionProcessor::typeId && id == "gain"; });
        expression.reset();

        auto* drive = engine.getEffect(1);
        setParam(*drive, "gain", 12.0f);
        expression.poll();
        expression.poll();
        const bool noStep = ! expression.canUndo();

        setParam(*drive, "bass", 4.0f);
        expression.poll();
        expression.poll();
        setParam(*drive, "gain", 44.0f);   // нога двигает педаль дальше
        expression.undo();

        std::printf("Expression pedal: no step %d, gain after undo %.1f\n", (int) noStep, valueOf(*drive, "gain"));
        CHECK(noStep, "expression-controlled parameter must not create undo steps");
        CHECK(std::abs(valueOf(*drive, "gain") - 44.0f) < 0.05f, "undo must keep the expression position");
    }

    // Compare с сохранённым пресетом
    PresetManager presets(engine);

    for (const auto& preset : presets.getPresets())
        if (preset.isFactory && preset.name == "Doom 808")
            presets.loadPreset(preset);

    history.reset();
    auto* first = engine.getAllEffects().front();   // с параллелью педали стоят в ветке A
    const bool wasOn = first->isEffectEnabled();
    setParam(*first, EffectBase::enabledParameterId, wasOn ? 0.0f : 1.0f);
    history.poll();
    history.poll();
    CHECK(presets.isModified(), "edit marks the preset modified");

    auto saved = presets.createSavedState();
    CHECK(saved != nullptr, "saved preset state");

    if (saved != nullptr)
    {
        auto started = history.startCompare(*saved);
        CHECK(started.done() && history.isComparing() && ! presets.isModified() && first->isEffectEnabled() == wasOn,
              "compare plays the saved preset");

        history.poll();
        history.poll();
        CHECK(history.isComparing(), "compare must survive polls without edits");

        history.stopCompare();
        CHECK(! history.isComparing() && presets.isModified() && first->isEffectEnabled() != wasOn,
              "compare off returns the edits");

        // Правка во время Compare: выход из Compare, Undo -> пресет -> своя версия
        history.startCompare(*saved);
        setParam(*first, EffectBase::enabledParameterId, wasOn ? 0.0f : 1.0f);
        history.poll();
        history.poll();
        CHECK(! history.isComparing(), "edit during compare must leave compare");

        history.undo();
        CHECK(! presets.isModified(), "first undo after compare-edit returns to the saved preset");
        history.undo();
        CHECK(first->isEffectEnabled() != wasOn && presets.isModified(), "second undo returns to the own edits");
    }

    // Сессия до v0.5.2 (без сохранённого состояния): Compare берёт пресет из factory-списка
    auto baseline = engine.createRackState(true);
    presets.restoreCurrent("Doom 808", true, std::move(baseline));
    CHECK(presets.getSavedState() == nullptr && presets.createSavedState() != nullptr, "saved state fallback for old sessions");

    std::printf("Edit history: undo / redo / compare -> %s\n", failures == 0 ? "ok" : "see failures");
}

// Цель выравнивания громкости заводских пресетов
// (по замеру v0.5.3: после выставления Level все 120 пресетов в пределах -16.5 .. -15.8)
static constexpr double loudnessTarget    = -16.0;
static constexpr double loudnessTolerance = 1.0;
static constexpr bool   enforceLoudness   = true;   // B: вровень с A, соло-B на +1.5 дБ (допуск -17 .. -13.5)

//==============================================================================
// Громкость заводских пресетов: цепочка из пресета (как в AudioEngine: основная дорожка,
// параллельные ветки от входа, сумма -> Master), вход - живой рифф и аккорды с пиком -12 dBFS.
// Громкость - по BS.1770 (K-взвешивание, без гейта), dB относительно полной шкалы

// Отрисовать состояние педалборда (формат createRackState) офлайн
// Офлайн-рендер цепочки по её XML - та же схема, что собирает AudioEngine:
// [main] -> Split -> A | B (последовательно или Blend) -> Merge -> [post] -> Master.
// Старый формат (до v0.7) сначала переводится upgradeRackState
static juce::AudioBuffer<float> renderRack(const juce::XmlElement& sourceRack, const std::vector<float>& input, double sr, int block)
{
    const auto rack = AudioEngine::upgradeRackState(sourceRack);
    const int scene = rack->getIntAttribute("scene", 0);

    using Chain = std::vector<std::unique_ptr<EffectBase>>;
    std::map<juce::String, Chain> lanes;

    auto* route = rack->getChildByName("Route");
    const bool blend = route != nullptr && route->getStringAttribute("pathB") == "blend";

    for (auto* child : rack->getChildWithTagNameIterator("Effect"))
    {
        auto effect = EffectRegistry::create(child->getStringAttribute("type"));
        if (effect == nullptr) continue;

        const auto lane = child->getStringAttribute("lane", "main");
        effect->setParallelBranch(lane == "b" && blend);

        if (auto* state = child->getFirstChildElement())
            effect->loadState(juce::ValueTree::fromXml(*state), scene);

        lanes[lane].push_back(std::move(effect));
    }

    MasterProcessor master;
    SplitProcessor splitter;
    MergeProcessor merger;

    auto loadInto = [scene](EffectBase& e, const juce::XmlElement* holder)
    {
        if (holder != nullptr)
            if (auto* state = holder->getFirstChildElement())
                e.loadState(juce::ValueTree::fromXml(*state), scene);
    };

    loadInto(master, rack->getChildByName("Master"));

    if (route != nullptr)
    {
        loadInto(splitter, route->getChildByName("Split"));
        loadInto(merger,   route->getChildByName("Merge"));
    }

    auto prepare = [sr, block](EffectBase& e, int ins, int outs) { e.setPlayConfigDetails(ins, outs, sr, block); e.prepareToPlay(sr, block); };

    for (auto& [name, chain] : lanes)
        for (auto& e : chain)
            prepare(*e, 2, 2);

    prepare(master, 2, 2);
    prepare(splitter, 2, 4);
    prepare(merger, 4, 2);

    juce::AudioBuffer<float> out(2, (int) input.size());
    juce::AudioBuffer<float> buf(2, block), four(4, block), pathA(2, block), pathB(2, block), branch(2, block);
    juce::MidiBuffer midi;

    auto run = [&midi](Chain& chain, juce::AudioBuffer<float>& b) { for (auto& e : chain) e->processBlock(b, midi); };

    for (int start = 0; start < (int) input.size(); start += block)
    {
        const int n = juce::jmin(block, (int) input.size() - start);

        for (auto* b : { &buf, &four, &pathA, &pathB, &branch })
            b->setSize(b->getNumChannels(), n, false, false, true);

        for (int ch = 0; ch < 2; ++ch)
            buf.copyFrom(ch, 0, input.data() + start, n);

        run(lanes["main"], buf);

        if (route != nullptr)
        {
            four.clear();
            for (int ch = 0; ch < 2; ++ch) four.copyFrom(ch, 0, buf, ch, 0, n);
            splitter.processBlock(four, midi);

            for (int ch = 0; ch < 2; ++ch) pathA.copyFrom(ch, 0, four, ch, 0, n);
            run(lanes["a"], pathA);

            if (blend)
            {
                pathB.clear();

                for (auto& e : lanes["b"])
                {
                    for (int ch = 0; ch < 2; ++ch) branch.copyFrom(ch, 0, four, ch + 2, 0, n);
                    e->processBlock(branch, midi);
                    for (int ch = 0; ch < 2; ++ch) pathB.addFrom(ch, 0, branch, ch, 0, n);
                }
            }
            else
            {
                for (int ch = 0; ch < 2; ++ch) pathB.copyFrom(ch, 0, four, ch + 2, 0, n);
                run(lanes["b"], pathB);
            }

            for (int ch = 0; ch < 2; ++ch)
            {
                four.copyFrom(ch, 0, pathA, ch, 0, n);
                four.copyFrom(ch + 2, 0, pathB, ch, 0, n);
            }

            merger.processBlock(four, midi);
            for (int ch = 0; ch < 2; ++ch) buf.copyFrom(ch, 0, four, ch, 0, n);
            run(lanes["post"], buf);
        }

        master.processBlock(buf, midi);

        for (int ch = 0; ch < 2; ++ch)
            out.copyFrom(ch, start, buf, ch, 0, n);
    }

    return out;
}

// Рендер старым способом (до v0.7): основная цепочка + каждая параллельная педаль отдельно
// от сухого входа, выключенная параллельная педаль молчит. Эталон для проверки переноса пресетов
static juce::AudioBuffer<float> renderLegacyRack(const juce::XmlElement& rack, const std::vector<float>& input, double sr, int block)
{
    const bool snapshotB = rack.getStringAttribute("snapshot") == "B";
    std::vector<std::unique_ptr<EffectBase>> mainChain, parallel;

    for (auto* child : rack.getChildWithTagNameIterator("Effect"))
    {
        auto effect = EffectRegistry::create(child->getStringAttribute("type"));
        if (effect == nullptr) continue;

        if (auto* state = child->getFirstChildElement())
            effect->loadState(juce::ValueTree::fromXml(*state), snapshotB ? 1 : 0);

        const bool isParallel = child->getStringAttribute("lane") == "parallel"
                             || EffectRegistry::isParallelOnly(child->getStringAttribute("type"));
        effect->setParallelBranch(isParallel);
        (isParallel ? parallel : mainChain).push_back(std::move(effect));
    }

    MasterProcessor master;
    if (auto* masterXml = rack.getChildByName("Master"))
        if (auto* state = masterXml->getFirstChildElement())
            master.loadState(juce::ValueTree::fromXml(*state), snapshotB ? 1 : 0);

    auto prepare = [sr, block](EffectBase& e) { e.setPlayConfigDetails(2, 2, sr, block); e.prepareToPlay(sr, block); };
    for (auto& e : mainChain) prepare(*e);
    for (auto& e : parallel) prepare(*e);
    prepare(master);

    juce::AudioBuffer<float> out(2, (int) input.size());
    juce::AudioBuffer<float> buf(2, block), branch(2, block), dry(2, block);
    juce::MidiBuffer midi;

    for (int start = 0; start < (int) input.size(); start += block)
    {
        const int n = juce::jmin(block, (int) input.size() - start);
        buf.setSize(2, n, false, false, true);
        branch.setSize(2, n, false, false, true);
        dry.setSize(2, n, false, false, true);

        for (int ch = 0; ch < 2; ++ch)
            dry.copyFrom(ch, 0, input.data() + start, n);

        buf.makeCopyOf(dry, true);
        for (auto& e : mainChain) e->processBlock(buf, midi);

        for (auto& e : parallel)
        {
            branch.makeCopyOf(dry, true);
            e->processBlock(branch, midi);
            for (int ch = 0; ch < 2; ++ch) buf.addFrom(ch, 0, branch, ch, 0, n);
        }

        master.processBlock(buf, midi);

        for (int ch = 0; ch < 2; ++ch)
            out.copyFrom(ch, start, buf, ch, 0, n);
    }

    return out;
}

// Громкость (K-взвешивание BS.1770, без гейта) и пик, начиная с skipSeconds
static std::pair<double, double> measureLoudness(const juce::AudioBuffer<float>& audio, double sr, double skipSeconds)
{
    double power = 0.0, peak = 0.0;
    const int from = juce::jmin(audio.getNumSamples(), (int) (skipSeconds * sr));
    const int count = audio.getNumSamples() - from;

    for (int ch = 0; ch < audio.getNumChannels(); ++ch)
    {
        juce::IIRFilter shelf, highPass;
        shelf.setCoefficients(juce::IIRCoefficients::makeHighShelf(sr, 1681.0, 0.7071, 1.5849));
        highPass.setCoefficients(juce::IIRCoefficients::makeHighPass(sr, 38.0, 0.5));

        double sum = 0.0;
        for (int i = 0; i < audio.getNumSamples(); ++i)
        {
            const float x = audio.getSample(ch, i);
            const float k = highPass.processSingleSampleRaw(shelf.processSingleSampleRaw(x));

            if (i >= from)
            {
                sum += (double) k * k;
                peak = std::max(peak, (double) std::abs(x));
            }
        }

        power += count > 0 ? sum / count : 0.0;
    }

    return { -0.691 + 10.0 * std::log10(power + 1.0e-12), 20.0 * std::log10(peak + 1.0e-12) };
}

static void testPresetLoudness()
{
    const double sr = 48000.0;
    const int block = 256;

    // Вход: чаг-рифф, затем аккорды с длинным сустейном; пик -12 dBFS (типичный DI)
    auto input = synthLiveRiff(120.0, 4, "X.xxX.xhx.xxC--.", 3, 6.0, 0.0005f, 11).audio;
    const auto chords = synthLiveRiff(90.0, 4, "C-------X-------", 2, 6.0, 0.0005f, 12).audio;
    input.insert(input.end(), chords.begin(), chords.end());

    float inPeak = 0.0f;
    for (auto v : input) inPeak = std::max(inPeak, std::abs(v));
    for (auto& v : input) v *= 0.25f / inPeak;

    AudioEngine engine;
    PresetManager presets(engine);

    struct Row { juce::String name, category; double loudness, peak; int scene = 0; };
    std::vector<Row> rows, rowsB;

    for (const auto& preset : presets.getPresets())
    {
        if (! preset.isFactory)
            continue;

        presets.loadPreset(preset);
        const auto rack = engine.createRackState();
        const auto audio = renderRack(*rack, input, sr, block);
        const auto [loudness, peak] = measureLoudness(audio, sr, 0.3);

        CHECK(std::isfinite(loudness), "%s: loudness is not finite", preset.name.toRawUTF8());
        rows.push_back({ preset.name, preset.category, loudness, peak });

        // Сцены 2-4: тот же вход, переключено на сцену
        for (int scene = 1; scene < EffectBase::numScenes; ++scene)
        {
            if (! engine.sceneHasValues(scene))
                continue;

            engine.selectScene(scene);
            const auto rackB = engine.createRackState();
            const auto [loudnessB, peakB] = measureLoudness(renderRack(*rackB, input, sr, block), sr, 0.3);
            rowsB.push_back({ preset.name, preset.category, loudnessB, peakB, scene });
            engine.selectScene(0);
        }
    }

    std::vector<double> values;
    for (const auto& row : rows) values.push_back(row.loudness);
    std::sort(values.begin(), values.end());
    const double median = values.empty() ? 0.0 : values[values.size() / 2];

    std::printf("\nPreset loudness (K-weighted, dBFS), median %.1f, min %.1f, max %.1f, %zu presets\n",
                median, values.empty() ? 0.0 : values.front(), values.empty() ? 0.0 : values.back(), rows.size());

    // Машиночитаемые строки: LOUD|категория|имя|громкость|пик|отклонение от цели
    for (const auto& row : rows)
        std::printf("LOUD|%s|%s|%.2f|%.2f|%+.2f\n", row.category.toRawUTF8(), row.name.toRawUTF8(),
                    row.loudness, row.peak, row.loudness - loudnessTarget);

    // Снапшот B: LOUDB|категория|имя|громкость|пик|разница с A
    for (const auto& row : rowsB)
    {
        double a = 0.0;
        for (const auto& r : rows) if (r.name == row.name) a = r.loudness;
        std::printf("LOUDB|%s|%s|%d|%.2f|%.2f|%+.2f\n", row.category.toRawUTF8(), row.name.toRawUTF8(), row.scene + 1,
                    row.loudness, row.peak, row.loudness - a);

        // B может быть громче A (соло-буст), но не тише цели и не громче +2.5 дБ
        if (enforceLoudness)
            CHECK(row.loudness >= loudnessTarget - loudnessTolerance && row.loudness <= loudnessTarget + 2.5,
                  "preset '%s' scene %d loudness %.1f dB, allowed %.1f .. %.1f", row.name.toRawUTF8(), row.scene + 1, row.loudness,
                  loudnessTarget - loudnessTolerance, loudnessTarget + 2.5);
    }

    int outside = 0;
    for (const auto& row : rows)
        if (std::abs(row.loudness - loudnessTarget) > loudnessTolerance)
            ++outside;

    std::printf("Preset loudness: target %.1f +- %.1f dB, outside %d of %zu\n", loudnessTarget, loudnessTolerance, outside, rows.size());

    if (enforceLoudness)
        for (const auto& row : rows)
            CHECK(std::abs(row.loudness - loudnessTarget) <= loudnessTolerance,
                  "preset '%s' loudness %.1f dB, target %.1f +- %.1f", row.name.toRawUTF8(), row.loudness,
                  loudnessTarget, loudnessTolerance);
}

int main()
{
    juce::ScopedJuceInitialiser_GUI init;
    testPitch();
    testDelay();
    testReverb();
    testCabinet();
    testEq();
    testSpillover();
    testMidi();
    testTuner();
    stage("testPresets");
    testPresets();
    stage("testPitchLfo");
    testPitchLfo();
    stage("testEqCurves");
    testEqCurves();
    stage("testCabinetClearIr");
    testCabinetClearIr();
    stage("testRouteProcessors");
    testRouteProcessors();
    stage("testRouteEngine");
    testMergeUpgrade();
    testRouteEngine();
    stage("testScenes");
    testScenes();
    stage("testPresetMigration");
    testPresetMigration();
    stage("testSnapshots");
    testSnapshots();
    stage("testRecorder");
    testRecorder();
    stage("testPresetLibrary");
    testPresetLibrary();
    stage("testGlitch");
    testGlitch();
    stage("testMidiLearnActions");
    testMidiLearnActions();
    stage("testDrums");
    testDrums();
    stage("testRiffAnalysis");
    testRiffAnalysis();
    stage("testListenLiveGuitar");
    testListenLiveGuitar();
    stage("testDrumGenerator");
    testDrumGenerator();
    stage("testDrumFillsAndFollow");
    testDrumFillsAndFollow();
    stage("testLooper");
    testLooper();
    stage("testLooperFilesAndSync");
    testLooperFilesAndSync();
    stage("testAmpModels");
    testAmpModels();
    stage("testNewPedals");
    testNewPedals();
    stage("testInputSampler");
    testInputSampler();
    stage("testCompressorDistortion");
    testCompressorDistortion();
    stage("testEditHistory");
    testEditHistory();
    stage("testSorting");
    testSorting();
    stage("testPresetLoudness");
    testPresetLoudness();
    stage("testStressAllEffects");
    testStressAllEffects();
    std::printf(failures == 0 ? "ALL TESTS PASSED\n" : "%d FAILURE(S)\n", failures);
    return failures == 0 ? 0 : 1;
}

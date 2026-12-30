#include "AudioEngine.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <random>
#include <utility>

// Only the low-level device layer is used (one playback device + callback);
// decoding/encoding pull in file-format machinery this project never touches
// since every clip is synthesized in memory below.
#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MINIAUDIO_IMPLEMENTATION
#include <miniaudio.h>

namespace {

constexpr uint32_t kSampleRate = 48000;
constexpr float kPi = 3.14159265358979f;
constexpr float kRainGain = 0.22f;  // under everything else, and well below the limiter

// One-pole lowpass smoothing coefficient for a given cutoff. Most of the
// "filtering" below is this single pole -- crude by DSP standards, and good
// enough for the engine and for colouring noise.
float lowpassAlpha(float cutoffHz) {
    return 1.0f - std::exp(-2.0f * kPi * cutoffHz / static_cast<float>(kSampleRate));
}

// Two-pole resonator: rings at centerHz when driven, decaying over roughly
// decaySeconds. Driven by noise it makes a narrowband hiss/whistle; driven
// by an impulse it makes a metallic ping -- both used below.
struct Resonator {
    float y1 = 0.0f, y2 = 0.0f, a1 = 0.0f, a2 = 0.0f;

    void tune(float centerHz, float decaySeconds) {
        const float r = std::exp(-1.0f / (decaySeconds * kSampleRate));
        a1 = 2.0f * r * std::cos(2.0f * kPi * centerHz / kSampleRate);
        a2 = -r * r;
    }
    float process(float input) {
        const float y = a1 * y1 + a2 * y2 + input;
        y2 = y1;
        y1 = y;
        return y;
    }
};

void normalize(std::vector<float>& samples, float peak) {
    float maxAbs = 0.0f;
    for (float s : samples) maxAbs = std::max(maxAbs, std::abs(s));
    if (maxAbs < 1e-6f) return;
    const float scale = peak / maxAbs;
    for (float& s : samples) s *= scale;
}

// Linear fade over the clip's final fadeSeconds so one-shots end at exactly
// zero instead of clicking.
void fadeOutTail(std::vector<float>& samples, float fadeSeconds) {
    const size_t fade = std::min(samples.size(),
                                 static_cast<size_t>(fadeSeconds * kSampleRate));
    for (size_t i = 0; i < fade; ++i) {
        samples[samples.size() - fade + i] *= 1.0f - static_cast<float>(i) / fade;
    }
}

// Loop-seam treatment for the drone layers: the synthesizers generate
// loopLength + fade samples, and this crossfades the aperiodic tail (noise,
// resonator ring-outs) into the head before truncating. Periodic components
// are chosen to complete integer cycles over loopLength, so they need no
// help.
void makeSeamless(std::vector<float>& samples, size_t loopLength) {
    const size_t fade = samples.size() - loopLength;
    for (size_t i = 0; i < fade; ++i) {
        const float w = static_cast<float>(i) / fade;
        samples[i] = samples[i] * w + samples[loopLength + i] * (1.0f - w);
    }
    samples.resize(loopLength);
}

// -------------------------------------------------------------------------
// Engine layers. Tuned to the Challenger 2's Perkins CV12-6A: a 26-litre
// four-stroke V12 firing six times per revolution, so idle around 650 rpm
// puts the firing fundamental near 65 Hz -- much smoother and higher than a
// truck diesel's lumpy chug. The loop is synthesized at idle and the
// playback-rate range in updateEngineSound revs it upward. (The real rev
// span to the 2300 rpm governor is ~3.5x, but resampling noise that far
// chipmunks it; ~1.5x reads better, the usual game compromise.)

std::vector<float> synthesizeCombustionLoop() {
    constexpr float kSeconds = 2.0f;  // periodic components below are multiples of 0.5 Hz
    constexpr float kFiringHz = 65.0f;
    const size_t count = static_cast<size_t>(kSampleRate * kSeconds);
    const size_t fade = kSampleRate / 8;
    std::vector<float> samples(count + fade);

    std::mt19937 rng(0x7A6E51u);
    std::uniform_real_distribution<float> white(-1.0f, 1.0f);
    float knockLp = 0.0f, brown = 0.0f;
    const float knockAlpha = lowpassAlpha(1400.0f);
    for (size_t i = 0; i < samples.size(); ++i) {
        const float t = static_cast<float>(i) / kSampleRate;
        // Firing-order stack plus the half-order (crankshaft) rumble every
        // big diesel carries under the firing tone.
        float tones = std::sin(2.0f * kPi * kFiringHz * 0.5f * t) * 0.22f +
                      std::sin(2.0f * kPi * kFiringHz * t) * 0.50f +
                      std::sin(2.0f * kPi * kFiringHz * 2.0f * t + 1.3f) * 0.30f +
                      std::sin(2.0f * kPi * kFiringHz * 3.0f * t + 0.7f) * 0.17f +
                      std::sin(2.0f * kPi * kFiringHz * 4.0f * t + 2.1f) * 0.10f +
                      std::sin(2.0f * kPi * kFiringHz * 5.0f * t + 0.4f) * 0.06f;
        // Slight slow unevenness so twelve cylinders don't sound like a
        // synthesizer holding a chord.
        tones *= 1.0f + 0.06f * std::sin(2.0f * kPi * 4.5f * t + 0.8f) +
                 0.05f * std::sin(2.0f * kPi * 11.0f * t);
        // Diesel knock: a midband noise tick gated at the firing rate. The
        // high power on the gate narrows each tick to a click rather than a
        // half-cycle whoosh.
        knockLp += knockAlpha * (white(rng) - knockLp);
        const float gate = std::pow(0.5f + 0.5f * std::sin(2.0f * kPi * kFiringHz * t - 0.6f), 6.0f);
        const float knock = knockLp * gate * 1.1f;
        // Broadband exhaust wash.
        brown = brown * 0.988f + white(rng) * 0.09f;
        samples[i] = std::tanh(tones * 1.15f + knock + brown * 0.9f);
    }
    makeSeamless(samples, count);
    normalize(samples, 0.75f);
    return samples;
}

// Turbocharger whine: a vibrato'd whistle around 1.1 kHz with a faint
// second harmonic, thickened by a resonator hissing at the same center so
// it isn't a bare test tone. The vibrato rate (6.5 Hz) and mean frequency
// both complete integer cycles over the loop, keeping the sine seamless.
std::vector<float> synthesizeTurboLoop() {
    constexpr float kSeconds = 2.0f;
    const size_t count = static_cast<size_t>(kSampleRate * kSeconds);
    const size_t fade = kSampleRate / 8;
    std::vector<float> samples(count + fade);

    std::mt19937 rng(0x7B0B01u);
    std::uniform_real_distribution<float> white(-1.0f, 1.0f);
    Resonator hiss;
    hiss.tune(1100.0f, 0.008f);
    double phase = 0.0;
    for (size_t i = 0; i < samples.size(); ++i) {
        const float t = static_cast<float>(i) / kSampleRate;
        const float whineHz = 1100.0f + 18.0f * std::sin(2.0f * kPi * 6.5f * t);
        phase += 2.0 * kPi * whineHz / kSampleRate;
        const float p = static_cast<float>(phase);
        const float whine = std::sin(p) * 0.55f + std::sin(2.0f * p) * 0.14f;
        samples[i] = whine + hiss.process(white(rng) * 0.02f);
    }
    makeSeamless(samples, count);
    normalize(samples, 0.5f);
    return samples;
}

// -------------------------------------------------------------------------
// One-shots.

// The gun, the explosions and the splash are all built the same way: a hard front,
// a body of noise that darkens as it dies away, a low thump, and an outdoor tail.
// Noise does most of the work. Clear tones are what give a synthesized blast away.

std::vector<float> silence(float seconds) { return std::vector<float>(static_cast<size_t>(kSampleRate * seconds)); }

struct Noise {
    std::mt19937 rng;
    explicit Noise(uint32_t seed) : rng(seed) {}
    float white() { return std::uniform_real_distribution<float>(-1.0f, 1.0f)(rng); }
    float unit() { return std::uniform_real_distribution<float>(0.0f, 1.0f)(rng); }
};

// Two poles, so what is above the cutoff really goes.
struct Lowpass {
    float a = 0.0f, b = 0.0f;
    float process(float input, float cutoffHz) {
        const float alpha = lowpassAlpha(cutoffHz);
        a += alpha * (input - a);
        b += alpha * (a - b);
        return b;
    }
};

// Noise whose cutoff falls from bright to dark, and which churns as it fades.
void addBlast(std::vector<float>& out, Noise& noise, float start, float gain, float bright, float dark,
              float darkening, float decay, float churn) {
    Lowpass body, slow;
    for (size_t i = static_cast<size_t>(start * kSampleRate); i < out.size(); ++i) {
        const float t = static_cast<float>(i) / kSampleRate - start;
        const float turbulence = 1.0f + churn * std::clamp(slow.process(noise.white(), 14.0f) * 45.0f, -0.9f, 1.2f) * std::min(1.0f, t * 12.0f);
        out[i] += gain * turbulence * std::exp(-t * decay) * (1.0f - std::exp(-t * 1500.0f)) *
                  body.process(noise.white(), dark + (bright - dark) * std::exp(-t * darkening));
    }
}

// The push in the chest: one falling sweep, over in a couple of hundred milliseconds.
void addThump(std::vector<float>& out, float start, float gain, float fromHz, float toHz, float fall, float decay) {
    double phase = 0.0;
    for (size_t i = static_cast<size_t>(start * kSampleRate); i < out.size(); ++i) {
        const float t = static_cast<float>(i) / kSampleRate - start;
        phase += 2.0 * kPi * (toHz + (fromHz - toHz) * std::exp(-t * fall)) / kSampleRate;
        out[i] += gain * static_cast<float>(std::sin(phase)) * std::exp(-t * decay) * (1.0f - std::exp(-t * 600.0f));
    }
}

// The pressure wave itself: up at once, then a longer, shallower dip.
void addPressureWave(std::vector<float>& out, float gain, float seconds) {
    for (size_t i = 0; i < out.size(); ++i) {
        const float t = static_cast<float>(i) / kSampleRate / seconds;
        if (t > 5.0f) break;
        out[i] += gain * (t < 1.0f ? 1.0f - t : -0.5f * std::sin(kPi * (t - 1.0f) / 4.0f));
    }
}

// Woods and hillsides giving the sound back: eight delays feeding one another, each
// pass duller than the last, so it rolls rather than repeats.
void addOutdoorTail(std::vector<float>& samples, float gain, float seconds, float cutoffHz) {
    constexpr size_t kLines = 8;
    constexpr float kDelays[kLines] = {0.0413f, 0.0537f, 0.0671f, 0.0797f, 0.0931f, 0.1093f, 0.1277f, 0.1511f};
    std::array<std::vector<float>, kLines> lines;
    std::array<size_t, kLines> at{};
    std::array<float, kLines> dull{}, keep{};
    for (size_t n = 0; n < kLines; ++n) {
        lines[n].assign(static_cast<size_t>(kDelays[n] * kSampleRate), 0.0f);
        keep[n] = std::pow(0.001f, kDelays[n] / seconds);
    }
    const float alpha = lowpassAlpha(cutoffHz);
    for (float& sample : samples) {
        std::array<float, kLines> heard;
        float sum = 0.0f, wet = 0.0f;
        for (size_t n = 0; n < kLines; ++n) {
            dull[n] += alpha * (lines[n][at[n]] - dull[n]);
            heard[n] = dull[n] * keep[n];
            sum += heard[n];
            wet += n % 2 ? -heard[n] : heard[n];
        }
        for (size_t n = 0; n < kLines; ++n) {
            lines[n][at[n]] = sample + heard[n] - sum * (2.0f / kLines);
            if (++at[n] == lines[n].size()) at[n] = 0;
        }
        sample += wet * gain;
    }
}

// Pushed into its limits, as a microphone or an ear is: denser, not just louder.
void saturate(std::vector<float>& samples, float drive) {
    for (float& s : samples) s = std::tanh(s * drive);
}

// L30A1 120 mm gun, heard from just behind the tank.
std::vector<float> synthesizeShot() {
    std::vector<float> samples = silence(3.4f);
    Noise noise(0x5A07u);
    addPressureWave(samples, 2.4f, 0.0012f);
    addBlast(samples, noise, 0.0f, 5.0f, 12000.0f, 900.0f, 45.0f, 24.0f, 0.0f);    // crack
    addBlast(samples, noise, 0.002f, 9.0f, 2600.0f, 130.0f, 11.0f, 6.5f, 0.35f);   // blast
    addThump(samples, 0.0f, 1.5f, 150.0f, 36.0f, 16.0f, 7.0f);
    saturate(samples, 1.5f);
    addOutdoorTail(samples, 0.42f, 3.2f, 1300.0f);
    fadeOutTail(samples, 0.8f);
    normalize(samples, 0.95f);
    return samples;
}

// A shell bursting: slower and dirtier than the gun, with the fireball's roar
// after the bang.
std::vector<float> synthesizeExplosion() {
    std::vector<float> samples = silence(3.6f);
    Noise noise(0xB0031u);
    addPressureWave(samples, 1.6f, 0.002f);
    addBlast(samples, noise, 0.0f, 4.0f, 8000.0f, 500.0f, 26.0f, 15.0f, 0.0f);
    addBlast(samples, noise, 0.004f, 10.0f, 1700.0f, 110.0f, 5.0f, 3.6f, 0.7f);
    addBlast(samples, noise, 0.05f, 5.0f, 420.0f, 90.0f, 1.5f, 1.9f, 0.9f);        // roar
    addThump(samples, 0.0f, 1.4f, 95.0f, 29.0f, 9.0f, 4.5f);
    saturate(samples, 1.6f);
    addOutdoorTail(samples, 0.36f, 3.0f, 900.0f);
    fadeOutTail(samples, 0.9f);
    normalize(samples, 0.95f);
    return samples;
}

// One small thing landing or breaking: a tick of noise through a short ring.
void addKnock(std::vector<float>& out, Noise& noise, float at, float hz, float ring, float gain, float cutoff) {
    Resonator body, upper;
    body.tune(hz, ring);
    upper.tune(hz * 2.76f, ring * 0.5f);
    float lp = 0.0f;
    const size_t start = static_cast<size_t>(at * kSampleRate);
    for (size_t i = 0; start + i < out.size() && i < size_t(kSampleRate / 5); ++i) {
        const float t = static_cast<float>(i) / kSampleRate;
        const float burst = noise.white() * std::exp(-t * 260.0f);
        lp += lowpassAlpha(cutoff) * (noise.white() * std::exp(-t * 55.0f) - lp);
        out[start + i] += gain * (0.05f * body.process(burst) + 0.03f * upper.process(burst) + 0.5f * lp + 0.25f * burst);
    }
}

// Earth and stones thrown up by a shell, coming down again.
std::vector<float> synthesizeEarthfall() {
    std::vector<float> samples = silence(2.6f);
    Noise noise(0xEA47u);
    for (int i = 0; i < 260; ++i) {
        const float when = noise.unit() + noise.unit() + 0.4f * noise.unit();  // thickest around one second
        const float heavy = noise.unit() * noise.unit() * noise.unit();
        addKnock(samples, noise, when, 90.0f + 260.0f * (1.0f - heavy) * noise.unit(), 0.006f,
                 0.15f + 0.85f * heavy, 4200.0f - 3400.0f * heavy);
    }
    fadeOutTail(samples, 0.5f);
    normalize(samples, 0.6f);
    return samples;
}

// A shell on armour: a hard crack and a heavy plate that is struck but, being
// tonnes of steel, hardly rings. The partials are not in tune with each other.
std::vector<float> synthesizeArmourHit() {
    std::vector<float> samples = silence(1.5f);
    Noise noise(0xA4304u);
    struct Partial { float hz, ring, gain; };
    constexpr Partial kPlate[] = {{143.0f, 0.10f, 1.0f}, {231.0f, 0.13f, 0.8f}, {387.0f, 0.10f, 0.6f},
                                  {618.0f, 0.075f, 0.5f}, {1009.0f, 0.05f, 0.35f}, {1571.0f, 0.03f, 0.25f}, {2477.0f, 0.018f, 0.2f}};
    for (const Partial& partial : kPlate) {
        Resonator ring;
        ring.tune(partial.hz, partial.ring);
        for (size_t i = 0; i < samples.size(); ++i) {
            const float t = static_cast<float>(i) / kSampleRate;
            samples[i] += partial.gain * 0.05f * ring.process(noise.white() * std::exp(-t * 420.0f)) * std::min(1.0f, partial.hz / 300.0f);
        }
    }
    normalize(samples, 1.0f);
    addPressureWave(samples, 1.2f, 0.0008f);
    addBlast(samples, noise, 0.0f, 3.0f, 9000.0f, 1500.0f, 60.0f, 38.0f, 0.0f);
    saturate(samples, 1.4f);
    addOutdoorTail(samples, 0.22f, 1.4f, 1500.0f);
    fadeOutTail(samples, 0.4f);
    normalize(samples, 0.9f);
    return samples;
}

// A shell into water: the slap, the deep gulp as the hole closes, a column of
// spray going up, and the drops coming back down.
std::vector<float> synthesizeSplash() {
    std::vector<float> samples = silence(2.6f);
    Noise noise(0x5B1A5u);
    addBlast(samples, noise, 0.0f, 3.2f, 5000.0f, 500.0f, 22.0f, 16.0f, 0.0f);
    addThump(samples, 0.015f, 1.1f, 120.0f, 42.0f, 10.0f, 8.0f);
    Lowpass top, bottom;
    for (size_t i = 0; i < samples.size(); ++i) {
        const float t = static_cast<float>(i) / kSampleRate;
        const float spray = 1.3f * (1.0f - std::exp(-t * 16.0f)) * std::exp(-t * 3.6f) +
                            0.55f * std::exp(-(t - 1.0f) * (t - 1.0f) * 7.0f);
        const float hiss = top.process(noise.white(), 5200.0f);
        samples[i] += 0.75f * spray * (hiss - bottom.process(hiss, 700.0f));
    }
    // Bubbles: each a short note that rises as it closes.
    for (int n = 0; n < 90; ++n) {
        const float when = 0.12f + 1.9f * noise.unit() * std::sqrt(noise.unit()), hz = 350.0f + 1500.0f * noise.unit() * noise.unit();
        const float gain = 0.10f * (0.3f + noise.unit()), decay = 45.0f + 60.0f * noise.unit();
        double phase = 0.0;
        const size_t start = static_cast<size_t>(when * kSampleRate);
        for (size_t i = 0; start + i < samples.size() && i < size_t(kSampleRate / 10); ++i) {
            const float t = static_cast<float>(i) / kSampleRate;
            phase += 2.0 * kPi * hz * (1.0f + 5.0f * t) / kSampleRate;
            samples[start + i] += gain * static_cast<float>(std::sin(phase)) * std::exp(-t * decay) * std::min(1.0f, t * 900.0f);
        }
    }
    addOutdoorTail(samples, 0.12f, 1.2f, 1800.0f);
    fadeOutTail(samples, 0.5f);
    normalize(samples, 0.85f);
    return samples;
}

// A crate under the tracks: one heavy crack as it gives, dry snaps crowding after
// it, wood grinding, then boards landing.
std::vector<float> synthesizeCrunch() {
    std::vector<float> samples = silence(1.3f);
    Noise noise(0xC4A7Eu);
    addKnock(samples, noise, 0.0f, 170.0f, 0.03f, 1.3f, 3000.0f);
    addKnock(samples, noise, 0.012f, 420.0f, 0.014f, 1.3f, 7000.0f);
    for (int i = 0; i < 34; ++i)
        addKnock(samples, noise, 0.02f + 0.6f * noise.unit() * noise.unit(), 320.0f + 1600.0f * noise.unit() * noise.unit(), 0.008f,
                 0.25f + 1.1f * noise.unit() * noise.unit(), 9000.0f);
    // Grinding is hundreds of tiny breaks, not a hiss.
    Lowpass grit;
    for (size_t i = 0; i < samples.size(); ++i) {
        const float t = static_cast<float>(i) / kSampleRate;
        const float press = std::min(1.0f, t * 20.0f) * std::exp(-t * 6.0f);
        samples[i] += 14.0f * press * grit.process(noise.unit() < 0.012f ? noise.white() : 0.0f, 4500.0f);
    }
    for (int i = 0; i < 7; ++i)
        addKnock(samples, noise, 0.4f + 0.55f * noise.unit(), 120.0f + 170.0f * noise.unit(), 0.025f, 0.35f + 0.5f * noise.unit(), 1000.0f);
    fadeOutTail(samples, 0.3f);
    normalize(samples, 0.85f);
    return samples;
}

// Something stowed: a latch going over, then home.
std::vector<float> synthesizePickup() {
    std::vector<float> samples = silence(0.45f);
    Noise noise(0x71C4u);
    addKnock(samples, noise, 0.0f, 900.0f, 0.007f, 0.7f, 5000.0f);
    addKnock(samples, noise, 0.11f, 330.0f, 0.016f, 1.0f, 2600.0f);
    addKnock(samples, noise, 0.118f, 1250.0f, 0.008f, 0.5f, 6000.0f);
    fadeOutTail(samples, 0.1f);
    normalize(samples, 0.6f);
    return samples;
}

// Steady rain on grass and leaves: a soft hiss with a little body under it, and single
// drops close by, each a tick with a trace of ringing.
std::vector<float> synthesizeRain() {
    const size_t count = kSampleRate * 7, fade = kSampleRate / 2;
    std::vector<float> samples(count + fade);
    std::mt19937 rng(0x4A11u);
    std::uniform_real_distribution<float> white(-1.0f, 1.0f), chance(0.0f, 1.0f);
    float top = 0.0f, bottom = 0.0f, low = 0.0f, lower = 0.0f, tick = 0.0f, drift = 0.0f;
    const float topAlpha = lowpassAlpha(5200.0f), bottomAlpha = lowpassAlpha(900.0f), lowAlpha = lowpassAlpha(420.0f),
                driftAlpha = lowpassAlpha(0.7f), tickDecay = std::exp(-1.0f / (0.0016f * kSampleRate));
    Resonator drop;
    for (float& sample : samples) {
        const float noise = white(rng);
        top += topAlpha * (noise - top);
        bottom += bottomAlpha * (top - bottom);
        low += lowAlpha * (noise - low);
        lower += lowAlpha * (low - lower);
        drift += driftAlpha * (white(rng) - drift);  // it comes in slow waves
        if (chance(rng) < 90.0f / kSampleRate) {
            tick = 0.25f + 0.75f * chance(rng) * chance(rng);
            drop.tune(1400.0f + 3200.0f * chance(rng), 0.0025f);
        }
        const float struck = tick * white(rng);
        tick *= tickDecay;
        sample = ((top - bottom) * 0.62f + lower * 0.55f) * (1.0f + 25.0f * drift) + drop.process(struck) * 0.05f;
    }
    makeSeamless(samples, count);
    normalize(samples, 0.8f);
    return samples;
}

}  // namespace

AudioEngine::AudioEngine(bool offline)
    : enabled_(offline) {
    if (offline) makeOneShots();
    loopClips_[kCombustion] = synthesizeCombustionLoop();
    loopClips_[kTurbo] = synthesizeTurboLoop();
    // Two engines in step would sound like one louder engine.
    for (size_t layer = 0; layer < kLoopLayerCount; ++layer)
        engines_[kOpponent].loops[layer].cursor = static_cast<double>(loopClips_[layer].size()) * 0.37;
}

void AudioEngine::makeOneShots() {
    if (!shotClip_.empty()) return;
    shotClip_ = synthesizeShot();
    explosionClip_ = synthesizeExplosion();
    earthClip_ = synthesizeEarthfall();
    armourClip_ = synthesizeArmourHit();
    splashClip_ = synthesizeSplash();
    crunchClip_ = synthesizeCrunch();
    pickupClip_ = synthesizePickup();
    rainClip_ = synthesizeRain();
}

AudioEngine::~AudioEngine() {
    if (device_) ma_device_uninit(device_.get());
}

void AudioEngine::dataCallback(ma_device* device, void* output, const void* /*input*/,
                               uint32_t frameCount) {
    auto* self = static_cast<AudioEngine*>(device->pUserData);
    self->mix(static_cast<float*>(output), frameCount);
}

void AudioEngine::mix(float* output, uint32_t frameCount) {
    struct Playing { LoopLayer* loop; const std::vector<float>* clip; float gain, pitch; };
    std::array<Playing, static_cast<size_t>(kEngineCount) * static_cast<size_t>(kLoopLayerCount)> playing;
    size_t count = 0;
    for (EngineState& engine : engines_)
        for (size_t layer = 0; layer < kLoopLayerCount; ++layer) {
            LoopLayer& loop = engine.loops[layer];
            playing[count++] = {&loop, &loopClips_[layer], loop.gain.load(std::memory_order_relaxed),
                                loop.pitch.load(std::memory_order_relaxed)};
        }

    const float master = level(kMaster), engineLevel = level(kEngine), effects = level(kEffects);
    const float rain = kRainGain * rain_.load(std::memory_order_relaxed);

    std::lock_guard<std::mutex> lock(voiceMutex_);
    for (uint32_t frame = 0; frame < frameCount; ++frame) {
        float sample = 0.0f;

        // Loop layers: pitch is a plain playback-rate change (linear
        // interpolation between loop samples), which conveniently deepens
        // the idle and raises full throttle just like a real rev range.
        for (const Playing& layer : playing) {
            LoopLayer& loop = *layer.loop;
            const std::vector<float>& clip = *layer.clip;
            const size_t length = clip.size();
            if (length == 0) continue;
            const size_t index = static_cast<size_t>(loop.cursor);
            const size_t next = index + 1 < length ? index + 1 : 0;
            const float frac = static_cast<float>(loop.cursor - static_cast<double>(index));
            sample += (clip[index] * (1.0f - frac) + clip[next] * frac) * layer.gain;
            loop.cursor += layer.pitch;
            if (loop.cursor >= static_cast<double>(length))
                loop.cursor -= static_cast<double>(length);
        }

        float left = 0.0f, right = 0.0f;
        for (Voice& voice : voices_) {
            if (!voice.active) continue;
            if (voice.wait > 0) { --voice.wait; continue; }
            const std::vector<float>& clip = *voice.clip;
            const size_t index = static_cast<size_t>(voice.cursor);
            const float after = index + 1 < clip.size() ? clip[index + 1] : 0.0f;
            voice.dull += voice.clarity * (std::lerp(clip[index], after, static_cast<float>(voice.cursor - static_cast<double>(index))) - voice.dull);
            left += voice.dull * voice.left;
            right += voice.dull * voice.right;
            voice.cursor += voice.pitch;
            if (voice.cursor >= static_cast<double>(clip.size())) voice.active = false;
        }

        if (!rainClip_.empty()) {
            rainLevel_ += (rain - rainLevel_) * 1.5e-5f;
            if (rainLevel_ > 1e-4f) {
                const size_t length = rainClip_.size();
                left += rainClip_[rainCursor_] * rainLevel_;
                right += rainClip_[(rainCursor_ + length * 2 / 5) % length] * rainLevel_;
                rainCursor_ = (rainCursor_ + 1) % length;
            }
        }

        // Soft limiter: simultaneous explosions sum past [-1, 1]; tanh
        // rounds that off instead of hard-clipping.
        // The volume comes after it, so that quieter is only quieter.
        output[frame * 2] = master * std::tanh((left * effects + sample * engineLevel) * 0.9f);
        output[frame * 2 + 1] = master * std::tanh((right * effects + sample * engineLevel) * 0.9f);
    }
}

bool AudioEngine::ensureDevice() {
    if (device_) return true;
    if (deviceFailed_) return false;

    auto device = std::make_unique<ma_device>();
    ma_device_config config = ma_device_config_init(ma_device_type_playback);
    config.playback.format = ma_format_f32;
    config.playback.channels = 2;
    config.sampleRate = kSampleRate;
    config.dataCallback = &AudioEngine::dataCallback;
    config.pUserData = this;
    if (ma_device_init(nullptr, &config, device.get()) != MA_SUCCESS) {
        deviceFailed_ = true;
        std::cerr << "No usable audio playback device; sound stays off\n";
        return false;
    }
    device_ = std::move(device);
    return true;
}

void AudioEngine::setEnabled(bool enabled) {
    if (enabled == enabled_) return;
    if (enabled) {
        if (!ensureDevice()) return;
        makeOneShots();
        if (!deviceStarted_) {
            if (ma_device_start(device_.get()) != MA_SUCCESS) {
                std::cerr << "Audio device failed to start; sound stays off\n";
                return;
            }
            deviceStarted_ = true;
        }
        enabled_ = true;
    } else {
        if (device_ && deviceStarted_) {
            ma_device_stop(device_.get());
            deviceStarted_ = false;
        }
        // Silence everything so re-enabling later doesn't resume a stale
        // explosion tail from whenever sound was switched off.
        std::lock_guard<std::mutex> lock(voiceMutex_);
        for (Voice& voice : voices_) voice.active = false;
        rainLevel_ = 0.0f;
        for (EngineState& engine : engines_) {
            for (LoopLayer& loop : engine.loops) loop.gain.store(0.0f, std::memory_order_relaxed);
            engine.revs = engine.turbo = engine.loudness = 0.0f;
        }
        enabled_ = false;
    }
}

void AudioEngine::setVolume(Volume which, float volume) {
    // Squared, since loudness is heard in proportions: half way sounds about half as loud.
    volume = std::clamp(volume, 0.0f, 1.0f);
    volumes_[which].store(volume * volume, std::memory_order_relaxed);
}

void AudioEngine::updateEngineSound(Engine which, bool running, float intensity, float listenerDistance, float deltaTime) {
    EngineState& engine = engines_[which];
    intensity = running ? std::clamp(intensity, 0.0f, 1.0f) : 0.0f;
    // ~quarter-second spool for the block itself: fast enough to track a
    // tapped W key, slow enough that the pitch glides between idle and speed
    // instead of stepping. The turbo chases the same target at less than
    // half that rate -- audible spool-up lag after the revs rise.
    engine.revs += (intensity - engine.revs) * std::min(1.0f, deltaTime * 4.0f);
    engine.turbo += (intensity - engine.turbo) * std::min(1.0f, deltaTime * 1.7f);
    constexpr float kFull = 12.0f, kFade = 14.0f;  // the chase cameras stand 6 to 9 away
    const float nearness = kFade / (kFade + std::max(0.0f, listenerDistance - kFull));
    engine.loudness += ((running ? nearness : 0.0f) - engine.loudness) * std::min(1.0f, deltaTime * 5.0f);

    // No two engines run at quite the same speed.
    const float tune = which == kOpponent ? 0.94f : 1.0f;
    LoopLayer& combustion = engine.loops[kCombustion];
    combustion.gain.store((0.20f + 0.34f * engine.revs) * engine.loudness, std::memory_order_relaxed);
    combustion.pitch.store((1.0f + 0.48f * engine.revs) * tune, std::memory_order_relaxed);
    // Squared gain keeps the whine inaudible at idle and through gentle
    // manoeuvring; it only sings under real load.
    LoopLayer& turbo = engine.loops[kTurbo];
    turbo.gain.store(0.30f * engine.turbo * engine.turbo * engine.loudness, std::memory_order_relaxed);
    turbo.pitch.store((1.0f + 0.85f * engine.turbo) * tune, std::memory_order_relaxed);
}

void AudioEngine::playShot(Place place) { startVoice(shotClip_, 0.95f, place); }

void AudioEngine::playExplosion(Place place, Surface surface, float size) {
    startVoice(explosionClip_, 0.95f * std::sqrt(size), place, 1.0f / std::sqrt(size));
    switch (surface) {
        case Surface::Earth: startVoice(earthClip_, 1.0f * std::sqrt(size), place); break;
        case Surface::Armour: startVoice(armourClip_, 0.9f, place); break;
        case Surface::Crate: startVoice(crunchClip_, 0.7f, place); break;
        case Surface::Solid: break;
    }
}

void AudioEngine::playSplash(Place place) { startVoice(splashClip_, 0.8f, place); }
void AudioEngine::playCrunch(Place place) { startVoice(crunchClip_, 0.75f, place); }
void AudioEngine::playPickup() { startVoice(pickupClip_, 0.5f, {}); }

void AudioEngine::startVoice(const std::vector<float>& clip, float gain, Place place, float pitch) {
    if (!enabled_) return;
    const float distance = std::max(0.0f, place.distance);
    // Inverse-distance rolloff from where the chase camera stands: your own gun is at
    // full volume, the far side of the map well back.
    gain *= 14.0f / (14.0f + std::max(0.0f, distance - 8.0f));
    // Air takes the top off first. Sound also takes its time: a third of a second
    // from a hundred metres.
    const float cutoffHz = 20000.0f / (1.0f + std::pow(distance / 30.0f, 1.4f));
    constexpr float kSpeedOfSound = 343.0f;
    // Off to one side, one ear hears more than the other, but never all of it.
    const float side = 0.7f * std::clamp(place.side, -1.0f, 1.0f);

    std::lock_guard<std::mutex> lock(voiceMutex_);
    Voice* slot = nullptr;
    double oldestCursor = 0.0;
    for (Voice& voice : voices_) {
        if (!voice.active) { slot = &voice; break; }
        // All slots busy: steal the voice furthest through its clip, whose
        // remaining tail is the quietest thing playing.
        if (voice.cursor >= oldestCursor) {
            oldestCursor = voice.cursor;
            slot = &voice;
        }
    }
    // No two alike.
    pitch *= std::uniform_real_distribution<float>(0.94f, 1.06f)(variation_);
    *slot = {&clip, 0.0, gain * std::sqrt(1.0f - side), gain * std::sqrt(1.0f + side), pitch, lowpassAlpha(cutoffHz), 0.0f,
             static_cast<uint32_t>(distance / kSpeedOfSound * kSampleRate), true};
}

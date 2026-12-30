#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <random>
#include <vector>

struct ma_device;

// Sound effects for driving, firing and explosions. Every clip is
// synthesized procedurally at startup from sines and filtered
// noise, see the generators in AudioEngine.cpp -- rather than loaded from
// audio files, for the same reason the textures are generated: the repo
// ships no downloaded assets. Playback goes through a single miniaudio
// output device with a small hand-rolled voice mixer instead of miniaudio's
// high-level engine API, because the only nontrivial requirement here is a
// continuously looping engine drone whose pitch/volume follow the tank's
// speed, which is easiest to do sample-accurately in our own callback.
//
// Everything is off until setEnabled(true) -- the OS audio device is not
// even opened before then, so the default-off state (the terrain menu's
// SOUND toggle) leaves the audio stack completely untouched.
class AudioEngine {
public:
    // offline: ready to play into mix(), with no device ever opened.
    explicit AudioEngine(bool offline = false);
    ~AudioEngine();

    AudioEngine(const AudioEngine&) = delete;
    AudioEngine& operator=(const AudioEngine&) = delete;

    // Starts or stops the output device. The device is opened lazily on the
    // first enable; if no usable audio device exists this quietly fails and
    // enabled() stays false, so a headless/CI run never crashes over sound.
    void setEnabled(bool enabled);
    bool enabled() const { return enabled_; }

    // From 0 to 1, each. The master volume is on top of the other two. All start at 1.
    enum Volume { kMaster = 0, kEngine, kEffects, kVolumeCount };
    void setVolume(Volume which, float volume);

    // Drives one tank's looping engine sound. intensity is 0 (stationary idle)
    // to 1 (full speed or a hard pivot turn); it is smoothed internally against
    // deltaTime so the engine audibly spools up and down rather than
    // snapping between states. An engine that is not running fades out. It is at
    // full volume within the chase camera's distance and fades beyond. Call once
    // per frame for each.
    enum Engine { kPlayer = 0, kOpponent, kEngineCount };
    void updateEngineSound(Engine engine, bool running, float intensity, float listenerDistance, float deltaTime);

    // Rain falling all around, from 0 (none) to 1. It comes and goes over a second or so.
    void setRain(float amount) { rain_.store(amount, std::memory_order_relaxed); }

    // Where a sound comes from: how far from the camera, and how far to one side (-1 all
    // left, 1 all right). Distance makes it quieter, duller and later.
    struct Place { float distance = 0.0f, side = 0.0f; };
    enum class Surface { Earth, Solid, Crate, Armour };

    void playShot(Place place);
    // size: 1 as usual, more is deeper, longer and louder.
    void playExplosion(Place place, Surface surface, float size = 1.0f);
    void playSplash(Place place);
    void playCrunch(Place place);  // a crate breaking up
    void playPickup();

    // Fills stereo output with what is playing. The device's callback; also lets
    // the mix be examined without a device.
    void mix(float* output, uint32_t frameCount);

private:
    struct Voice {
        const std::vector<float>* clip = nullptr;  // non-owning, points at a clip member below
        double cursor = 0.0;
        float left = 1.0f, right = 1.0f;
        float pitch = 1.0f;
        float clarity = 1.0f, dull = 0.0f;  // a lowpass: its coefficient and its memory
        uint32_t wait = 0;                  // samples until the sound arrives
        bool active = false;
    };

    static void dataCallback(ma_device* device, void* output, const void* input,
                             uint32_t frameCount);
    void startVoice(const std::vector<float>& clip, float gain, Place place, float pitch = 1.0f);
    bool ensureDevice();

    float level(Volume which) const { return volumes_[which].load(std::memory_order_relaxed); }
    std::array<std::atomic<float>, kVolumeCount> volumes_{1.0f, 1.0f, 1.0f};  // as multiplied

    // The engine sound is two independently gained/pitched loop layers
    // rather than one clip, because the CV12's audible signature is two
    // sources that scale differently with speed: the diesel's combustion
    // drone (present even at idle) and the turbocharger whine (silent at
    // idle, spooling up with a lag under load). See the matching
    // synthesizers and the gain/pitch curves in updateEngineSound.
    struct LoopLayer {
        double cursor = 0.0;  // callback thread only
        std::atomic<float> gain{0.0f};
        std::atomic<float> pitch{1.0f};
    };
    enum LoopIndex { kCombustion = 0, kTurbo, kLoopLayerCount };
    std::array<std::vector<float>, kLoopLayerCount> loopClips_;  // mono PCM at kSampleRate, loop-seamless

    // Heard from two places in one loop at once, a different one in each ear.
    std::vector<float> rainClip_;
    std::atomic<float> rain_{0.0f};
    float rainLevel_ = 0.0f;   // callback thread only, as is the next
    size_t rainCursor_ = 0;

    // Mono PCM at kSampleRate, made when sound is first turned on: a game played
    // without it need not wait.
    void makeOneShots();
    std::vector<float> shotClip_, explosionClip_, earthClip_, armourClip_, splashClip_, crunchClip_, pickupClip_;
    std::mt19937 variation_{0x50B0u};

    // One-shot voice pool. Small and fixed-size so the mixer callback never
    // allocates; if every slot is busy the oldest voice is stolen, which for
    // overlapping explosion tails is inaudible.
    static constexpr size_t kMaxVoices = 24;
    std::array<Voice, kMaxVoices> voices_{};
    // Guards voices_ between the game thread (startVoice) and the device
    // callback. Both critical sections are a few microseconds, far below an
    // audio buffer period, so a plain mutex is fine here.
    std::mutex voiceMutex_;

    struct EngineState {
        std::array<LoopLayer, kLoopLayerCount> loops;
        // Smoothed drive intensity, game thread only. The turbo tracks its own
        // slower value: real turbochargers spool well behind the throttle, and
        // that lag is a big part of why the whine reads as a turbo at all.
        float revs = 0.0f, turbo = 0.0f;
        float loudness = 0.0f;  // likewise smoothed: 1 running and near
    };
    std::array<EngineState, kEngineCount> engines_;

    std::unique_ptr<ma_device> device_;  // null until first enable
    bool deviceStarted_ = false;
    bool deviceFailed_ = false;  // remember a failed open; don't retry every toggle
    bool enabled_ = false;
};

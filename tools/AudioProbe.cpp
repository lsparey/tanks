// Auditions the synthesized sound effects without launching the game:
// engine drone spooling idle -> full throttle, an opponent driving up and away
// again, then every other sound in turn. Name one or more sounds to hear only
// those. Also the quickest way to check the machine actually exposes a usable
// playback device (exit code 1 if not).
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <thread>

#include "../src/audio/AudioEngine.h"

namespace {

using Surface = AudioEngine::Surface;
struct Sound { const char* name; const char* what; void (*play)(AudioEngine&); };
constexpr Sound kSounds[] = {
    {"shot", "Your own gun", [](AudioEngine& a) { a.playShot({7, 0}); }},
    {"far-shot", "The opponent's gun, 90 away to the left", [](AudioEngine& a) { a.playShot({90, -1}); }},
    {"ground", "A shell bursting in the ground, 30 away", [](AudioEngine& a) { a.playExplosion({30, 0}, Surface::Earth); }},
    {"far-ground", "The same, 100 away to the right", [](AudioEngine& a) { a.playExplosion({100, 1}, Surface::Earth); }},
    {"solid", "A shell on a tree or boulder, 30 away", [](AudioEngine& a) { a.playExplosion({30, 0}, Surface::Solid); }},
    {"armour", "A shell on a tank, 20 away", [](AudioEngine& a) { a.playExplosion({20, 0}, Surface::Armour); }},
    {"crate", "A crate blown up, 20 away", [](AudioEngine& a) { a.playExplosion({20, 0}, Surface::Crate); }},
    {"big", "A bigger blast, 20 away", [](AudioEngine& a) { a.playExplosion({20, 0}, Surface::Earth, 1.5f); }},
    {"splash", "A shell into water, 20 away", [](AudioEngine& a) { a.playSplash({20, 0}); }},
    {"crunch", "Driving over a crate", [](AudioEngine& a) { a.playCrunch({7, 0}); }},
    {"pickup", "Collecting a power-up", [](AudioEngine& a) { a.playPickup(); }},
};

void play(AudioEngine& audio, const Sound& sound) {
    std::cout << sound.name << ": " << sound.what << '\n' << std::flush;
    sound.play(audio);
    std::this_thread::sleep_for(std::chrono::milliseconds(3500));
}

}  // namespace

int main(int argc, char** argv) {
    AudioEngine audio;
    audio.setEnabled(true);
    if (!audio.enabled()) {
        std::cerr << "Audio device unavailable\n";
        return 1;
    }
    using namespace std::chrono_literals;

    if (argc > 1) {
        for (int i = 1; i < argc; ++i)
            for (const Sound& sound : kSounds)
                if (std::strcmp(argv[i], sound.name) == 0) play(audio, sound);
        return 0;
    }

    std::cout << "Engine: idle, then spooling to full throttle\n";
    for (int frame = 0; frame <= 240; ++frame) {
        // First second holds idle, then ramps -- mimics per-frame calls from
        // Application::mainLoop.
        float intensity = std::min(1.0f, std::max(0.0f, (frame - 60) / 120.0f));
        audio.updateEngineSound(AudioEngine::kPlayer, true, intensity, 0.0f, 1.0f / 60.0f);
        std::this_thread::sleep_for(16ms);
    }

    std::cout << "Opponent: from 90 units away to 10 and back, over an idling engine\n";
    for (int frame = 0; frame <= 480; ++frame) {
        audio.updateEngineSound(AudioEngine::kPlayer, true, 0.0f, 0.0f, 1.0f / 60.0f);
        audio.updateEngineSound(AudioEngine::kOpponent, true, 0.8f, 10.0f + std::abs(frame - 240) / 3.0f, 1.0f / 60.0f);
        std::this_thread::sleep_for(16ms);
    }

    for (const Sound& sound : kSounds) play(audio, sound);

    audio.setEnabled(false);
    return 0;
}

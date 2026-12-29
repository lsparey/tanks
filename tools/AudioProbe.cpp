// Auditions the synthesized sound effects without launching the game:
// engine drone spooling idle -> full throttle, an opponent driving up and away
// again, a gun shot, then a near, a far and a bigger-blast explosion. Also the quickest way to check the machine actually exposes
// a usable playback device (exit code 1 if not).
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <thread>

#include "../src/audio/AudioEngine.h"

int main() {
    AudioEngine audio;
    audio.setEnabled(true);
    if (!audio.enabled()) {
        std::cerr << "Audio device unavailable\n";
        return 1;
    }
    using namespace std::chrono_literals;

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

    std::cout << "Shot\n";
    audio.playShot();
    std::this_thread::sleep_for(1200ms);

    std::cout << "Explosion (point blank)\n";
    audio.playExplosion(0.0f);
    std::this_thread::sleep_for(2500ms);

    std::cout << "Explosion (60 units away)\n";
    audio.playExplosion(60.0f);
    std::this_thread::sleep_for(2500ms);

    std::cout << "Bigger blast (point blank)\n";
    audio.playExplosion(0.0f, 1.5f);
    std::this_thread::sleep_for(3000ms);

    audio.setEnabled(false);
    return 0;
}

// What the mixer plays, examined without opening an audio device.
#include "audio/AudioEngine.h"

#include <cmath>
#include <stdexcept>
#include <vector>

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

// Settles both engines, then measures the loudness of the next second.
struct Tank { bool running = true; float intensity = 0, distance = 0; };
float loudness(AudioEngine& audio, Tank player, Tank opponent) {
    for (int i = 0; i < 300; ++i) {
        audio.updateEngineSound(AudioEngine::kPlayer, player.running, player.intensity, player.distance, 1.f / 60);
        audio.updateEngineSound(AudioEngine::kOpponent, opponent.running, opponent.intensity, opponent.distance, 1.f / 60);
    }
    std::vector<float> samples(2 * 48000);
    audio.mix(samples.data(), 48000);
    double sum = 0;
    for (float s : samples) {
        require(std::isfinite(s) && std::abs(s) <= 1, "The mix is valid sound");
        sum += double(s) * s;
    }
    return float(std::sqrt(sum / double(samples.size())));
}

int main() {
    AudioEngine audio;
    const Tank off{false};
    require(loudness(audio, off, off) < 1e-4f, "No engine running is silence");
    const float idle = loudness(audio, {}, off), fast = loudness(audio, {true, 1, 0}, off);
    require(idle > .02f && fast > 1.5f * idle, "An engine is louder under load");
    require(std::abs(loudness(audio, {true, 0, 9}, off) - idle) < .1f * idle, "The chase camera hears its own tank in full");

    const float near = loudness(audio, off, {true, 1, 10}), middle = loudness(audio, off, {true, 1, 40}),
                far = loudness(audio, off, {true, 1, 100});
    require(near > 2 * middle && middle > 1.5f * far && far > .005f, "The opponent fades with distance but is still heard");
    require(near > .8f * fast && near < 1.25f * fast, "Up close both tanks are as loud");
    require(loudness(audio, off, {false, 1, 10}) < 1e-4f, "A destroyed tank is silent");

    // Two in step would double the sound; two separate engines add up to less.
    const float both = loudness(audio, {true, 1, 0}, {true, 1, 10});
    require(both > 1.1f * fast && both < 1.7f * fast, "Two engines sound like two");
}

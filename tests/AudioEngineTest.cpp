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

    // The volumes: each turns down its own part, and the master everything.
    {
        AudioEngine mixer(true);
        const float full = loudness(mixer, {true, 1, 0}, off);
        mixer.setVolume(AudioEngine::kEffects, 0);
        require(std::abs(loudness(mixer, {true, 1, 0}, off) - full) < .1f * full, "The effects volume leaves the engine alone");
        mixer.setVolume(AudioEngine::kMaster, .5f);
        const float half = loudness(mixer, {true, 1, 0}, off);
        require(half > .2f * full && half < .3f * full, "The master volume turns the engine down");
        mixer.setVolume(AudioEngine::kEngine, 0);
        require(loudness(mixer, {true, 1, 0}, off) == 0, "The engine can be turned off");
        mixer.setVolume(AudioEngine::kMaster, 1);
        mixer.playShot({});
        require(loudness(mixer, {true, 1, 0}, off) == 0, "and so can the effects");
        mixer.setVolume(AudioEngine::kEffects, 1);
        mixer.playShot({});
        require(loudness(mixer, {true, 1, 0}, off) > .01f, "A gun is heard without the engine");
    }

    // Rain: heard, but well under an idling engine and a gun; stops when it does.
    {
        AudioEngine wet(true);
        require(loudness(wet, off, off) == 0, "No rain is silence");
        wet.setRain(1);
        for (int i = 0; i < 5; ++i) loudness(wet, off, off);
        const float falling = loudness(wet, off, off);
        require(falling > .01f && falling < .7f * idle, "Rain is heard under the engine");
        std::vector<float> dry(2 * 24000), both(2 * 24000);
        AudioEngine gun(true);
        gun.playShot({});
        gun.mix(dry.data(), 24000);
        wet.playShot({});
        wet.mix(both.data(), 24000);
        double shot = 0, added = 0;
        for (size_t i = 0; i < dry.size(); ++i) { shot += double(dry[i]) * dry[i]; added += double(both[i] - dry[i]) * (both[i] - dry[i]); }
        require(added < .1 * shot, "Rain leaves a gunshot as it was");
        wet.setVolume(AudioEngine::kEffects, 0);
        require(loudness(wet, off, off) == 0, "The effects volume turns rain down");
        wet.setVolume(AudioEngine::kEffects, 1);
        wet.setRain(0);
        for (int i = 0; i < 8; ++i) loudness(wet, off, off);
        require(loudness(wet, off, off) < 1e-3f, "It stops raining");
    }

    // One-shots: each is heard, stays valid, and ends in silence.
    using Surface = AudioEngine::Surface;
    struct Heard { float left = 0, right = 0; int starts = -1; };
    AudioEngine quiet(true);
    auto listen = [&](auto play) {
        play(quiet);
        std::vector<float> samples(2 * 48000 * 5);
        quiet.mix(samples.data(), 48000 * 5);
        Heard heard;
        for (int i = 0; i < 48000 * 5; ++i) {
            const float left = samples[i * 2], right = samples[i * 2 + 1];
            require(std::isfinite(left) && std::isfinite(right) && std::abs(left) <= 1 && std::abs(right) <= 1, "The mix is valid sound");
            if (heard.starts < 0 && (left != 0 || right != 0)) heard.starts = i;
            heard.left += left * left;
            heard.right += right * right;
        }
        require(heard.starts >= 0 && heard.left > 1, "The sound is heard");
        require(samples[samples.size() - 1] == 0, "The sound ends");
        return heard;
    };
    listen([](AudioEngine& a) { a.playPickup(); });
    listen([](AudioEngine& a) { a.playCrunch({}); });
    listen([](AudioEngine& a) { a.playSplash({}); });
    for (Surface surface : {Surface::Earth, Surface::Solid, Surface::Crate, Surface::Armour})
        listen([=](AudioEngine& a) { a.playExplosion({}, surface, 1.5f); });
    const Heard here = listen([](AudioEngine& a) { a.playShot({}); });
    const Heard there = listen([](AudioEngine& a) { a.playShot({100, 0}); });
    require(there.left < 0.1f * here.left, "A distant gun is quieter");
    require(here.starts < 5 && std::abs(there.starts - 13994) < 50, "and arrives at the speed of sound");
    const Heard aside = listen([](AudioEngine& a) { a.playShot({40, 1}); });
    require(aside.right > 3 * aside.left && aside.left > 0, "A sound to the right is mostly in the right ear");
    // More at once than there are voices for.
    listen([](AudioEngine& a) { for (int i = 0; i < 40; ++i) a.playExplosion({float(i), 0}, Surface::Earth); });
}

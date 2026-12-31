#pragma once

#include <algorithm>
#include <cmath>
#include <optional>
#include <random>
#include <vector>
#include <glm/glm.hpp>

#include "Wind.h"

// Fire, smoke, dust and spray. Presentation only: nothing here feeds back into
// recoil, damage or projectile physics. ParticlePass draws the particles.
namespace WeaponEffects {
constexpr size_t kMaxScorches = 16;
// A shot and its explosion use about eighty; the rest is room for track dust.
constexpr size_t kMaxParticles = 512;

template<class T> void addBounded(std::vector<T>& items, T item, size_t limit) {
    if (items.size() >= limit) items.erase(items.begin());
    items.push_back(item);
}
template<class T, class... More> void update(std::vector<T>& items, float dt, More... more) {
    for (auto& item : items) item.update(dt, more...);
    std::erase_if(items, [](const auto& item) { return item.remaining <= 0; });
}

// Values must match particle.frag.
enum class Look { Cloud, Spray, Spark, Halo };  // Halo: plain light in the particle's own colour

struct Particle {
    glm::vec3 position{0}, velocity{0};
    glm::vec3 colour{.5f};               // of the smoke or dust itself, before light falls on it
    float startSize = .2f, endSize = 1;  // radius
    float lifetime = 1, remaining = 1;
    float density = .5f;                 // opacity where thickest
    float appear = .03f;                 // seconds until it is that thick
    float heat = 0;                      // 1 glows white-yellow, less glows red
    float cooling = 6;                   // how much of that is lost over its life
    float drag = 4, rise = .5f, gravity = 0;
    float stretch = 0;                   // seconds of travel it is drawn out over
    float seed = 0;
    Look look = Look::Cloud;

    void update(float dt, float windSeconds = 0) {
        // Solved exactly for a steady breeze, so the path hardly depends on the frame rate.
        const glm::vec2 wind = Wind::speed({position.x, position.z}, windSeconds);
        const glm::vec3 drift(wind.x, rise - gravity / drag, wind.y);
        const float decay = std::exp(-drag * dt);
        position += drift * dt + (velocity - drift) * ((1 - decay) / drag);
        velocity = drift + (velocity - drift) * decay;
        remaining -= dt;
    }
    float age() const { return 1 - glm::clamp(remaining / lifetime, 0.0f, 1.0f); }
    float size() const { return glm::mix(startSize, endSize, (1 - std::exp(-3 * age())) / .9502f); }
    float opacity() const {
        return density * glm::smoothstep(-.5f * appear, appear, lifetime - remaining) * (1 - glm::smoothstep(.3f, 1.0f, age()));
    }
    float glow() const { return heat * std::exp(-cooling * age()); }
};

// What the ground gives up when it is struck or driven over.
struct Ground {
    glm::vec3 colour{.27f, .20f, .13f};
    float dust = 1;  // 0 wet or thick turf to 1 bare and dry
    float damp = 0;  // 0 firm to 1 sodden
};
Ground groundAt(float rock, float moisture);

enum class Burst { Ground, Crate, Hard };  // Hard: a tank, rock or tree
// What a power-up makes of an explosion. reach: how far it spreads, 1 as usual.
// fierce: burns whiter and longer and throws more sparks, but spreads no further.
struct Charge { float reach = 1; bool fierce = false; };

using Particles = std::vector<Particle>;
void explosion(Particles&, glm::vec3 position, const Ground&, Burst, std::mt19937&, Charge = {});
// height is the muzzle's above the ground, whose dust the blast lifts when it is near.
// power: 0 to 1, as the shot was fired.
void muzzleBlast(Particles&, glm::vec3 muzzle, glm::vec3 direction, float height, float power, const Ground&, std::mt19937&);
void splash(Particles&, glm::vec3 position, std::mt19937&);
// Water thrown aside by a track or the bow. amount: 0 to 1.
void wadeSpray(Particles&, glm::vec3 position, glm::vec3 velocity, float amount, std::mt19937&);
void crushDust(Particles&, glm::vec3 position, const Ground&, std::mt19937&);
void trackDust(Particles&, glm::vec3 position, glm::vec3 velocity, const Ground&, float amount, std::mt19937&);
// Soil and torn grass thrown back by a track that has lost its grip.
void slipClods(Particles&, glm::vec3 position, glm::vec3 velocity, const Ground&, std::mt19937&);
void shellTrail(Particles&, glm::vec3 position, glm::vec3 direction, std::mt19937&);
// A burning tank: ammunition going up, then one flame and one roll of smoke at a time.
void cookOff(Particles&, glm::vec3 position, glm::vec3 up, std::mt19937&);
void wreckFlame(Particles&, glm::vec3 position, float strength, std::mt19937&);
void wreckSmoke(Particles&, glm::vec3 position, float strength, std::mt19937&);

struct Scorch {
    glm::vec3 position{0};
    float radius = 1.15f, remaining = 45.0f;
    void update(float dt) { remaining -= dt; }
    // Stay readable for 33 seconds, then fade without a sudden disappearance.
    float opacity() const { return .78f * glm::smoothstep(0.0f,12.0f,remaining); }
};

// Where a shell has struck a trunk or a boulder: the surface is broken at the
// middle and sooty round it. They stay until newer ones take their place.
constexpr size_t kMaxHitMarks = 16;
struct HitMark { glm::vec3 position{0}; float radius = .5f; };
// Shells burst at the edge of a tree's crown. This is where one on this path
// would have met the trunk, or nothing if it would have gone by.
std::optional<HitMark> trunkMark(glm::vec3 burst, glm::vec3 flight, glm::vec3 foot, float treeScale);
} // namespace WeaponEffects

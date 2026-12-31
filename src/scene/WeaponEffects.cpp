#include "WeaponEffects.h"

namespace WeaponEffects {
namespace {
const glm::vec3 kSoot(.045f, .042f, .04f), kSmoke(.34f, .335f, .325f);

float between(std::mt19937& rng, float low, float high) {
    return std::uniform_real_distribution<float>(low, high)(rng);
}
glm::vec3 around(std::mt19937& rng, float up, float out) {
    const float angle = between(rng, 0, 6.2831853f), reach = std::sqrt(between(rng, 0, 1)) * out;
    return {std::cos(angle) * reach, up, std::sin(angle) * reach};
}
void add(Particles& particles, Particle p, float life, std::mt19937& rng) {
    p.lifetime = p.remaining = life;
    p.seed = between(rng, 0, 100);
    addBounded(particles, p, kMaxParticles);
}
void sparks(Particles& particles, glm::vec3 position, int count, float speed, std::mt19937& rng) {
    for (int i = 0; i < count; ++i) {
        Particle p;
        p.position = position;
        p.velocity = glm::normalize(around(rng, between(rng, .25f, 1.1f), 1)) * between(rng, .5f, 1) * speed;
        p.startSize = between(rng, .018f, .035f);
        p.endSize = p.startSize * .5f;
        p.density = 1;
        p.heat = 1;
        p.cooling = 1.6f;
        p.drag = 1.1f;
        p.gravity = 9.8f;
        p.stretch = .035f;
        p.look = Look::Spark;
        add(particles, p, between(rng, .35f, .9f), rng);
    }
}
// Dust driven outwards along the ground, all round.
void skirt(Particles& particles, glm::vec3 centre, int count, float speed, float size, const Ground& ground,
           float density, std::mt19937& rng) {
    for (int i = 0; i < count; ++i) {
        const float angle = (float(i) + between(rng, 0, 1)) * 6.2831853f / float(count);
        const glm::vec3 out(std::cos(angle), 0, std::sin(angle));
        Particle p;
        p.position = centre + out * size * .5f + glm::vec3(0, size * .3f, 0);
        p.velocity = out * speed * between(rng, .6f, 1.1f) + glm::vec3(0, speed * .06f, 0);
        p.colour = ground.colour * between(rng, .85f, 1.1f);
        p.startSize = size * .5f;
        p.endSize = size * between(rng, 1.3f, 2.0f);
        p.density = density * between(rng, .7f, 1);
        p.appear = .12f;
        p.drag = 3.2f;
        p.rise = .12f;
        add(particles, p, between(rng, 1.1f, 2.0f), rng);
    }
}
}  // namespace

Ground groundAt(float rock, float moisture) {
    const float wet = glm::smoothstep(.35f, .85f, moisture), bare = glm::smoothstep(.15f, .6f, rock);
    Ground ground;
    ground.colour = glm::mix(ground.colour, glm::vec3(.40f, .38f, .33f), bare) * (1 - .45f * wet);
    ground.dust = glm::mix(.4f, 1.0f, bare) * (1 - .8f * wet);
    ground.damp = wet * (1 - bare);
    return ground;
}

void explosion(Particles& all, glm::vec3 position, const Ground& ground, Burst burst, std::mt19937& rng, Charge charge) {
    Particles particles;
    // The flash itself, over within a few frames.
    Particle flash;
    flash.position = position + glm::vec3(0, .4f, 0);
    flash.startSize = .9f;
    flash.endSize = 2.2f;
    flash.density = 1;
    flash.heat = 1.5f;
    flash.cooling = 1.2f;
    flash.colour = kSoot;
    add(particles, flash, .12f, rng);

    // Burning gas, which rolls outwards and turns to soot as it cools.
    for (int i = 0; i < 9; ++i) {
        Particle p;
        p.position = position + around(rng, between(rng, .1f, .5f), .4f);
        p.velocity = around(rng, between(rng, 1.5f, 6.0f), 4.2f);
        p.colour = kSoot;
        p.startSize = between(rng, .35f, .6f);
        p.endSize = between(rng, 1.1f, 1.7f);
        p.density = .95f;
        p.heat = between(rng, .85f, 1.15f);
        p.cooling = 3.4f;
        p.drag = 4.5f;
        p.rise = 1.6f;
        add(particles, p, between(rng, .7f, 1.2f), rng);
    }
    // Smoke that outlives it, climbing and leaning with the wind.
    for (int i = 0; i < 11; ++i) {
        const float high = float(i) / 10;
        Particle p;
        p.position = position + around(rng, .3f + high * .6f, .5f);
        p.velocity = around(rng, 1.5f + high * 5, 1.6f);
        p.colour = glm::mix(kSoot * 1.6f, kSmoke * .55f, between(rng, 0, 1));
        p.startSize = between(rng, .5f, .8f);
        p.endSize = between(rng, 1.6f, 2.5f);
        p.density = between(rng, .55f, .8f);
        p.appear = .35f;  // from behind the fire
        p.heat = .3f;
        p.cooling = 16;
        p.drag = 2.6f;
        p.rise = between(rng, .7f, 1.2f);
        add(particles, p, between(rng, 2.4f, 4.4f), rng);
    }
    if (burst == Burst::Ground) {
        // Earth thrown up in ragged jets that fall back.
        for (int i = 0; i < 14; ++i) {
            Particle p;
            p.position = position + around(rng, .1f, .35f);
            p.velocity = around(rng, between(rng, 5.0f, 10.5f), 3.6f);
            p.colour = ground.colour * between(rng, .2f, .5f);
            p.startSize = between(rng, .14f, .26f);
            p.endSize = between(rng, .5f, .9f);
            p.density = .95f;
            p.drag = 1.5f;
            p.gravity = 9.8f;
            p.rise = 0;
            p.stretch = .09f;
            add(particles, p, between(rng, .8f, 1.5f), rng);
        }
    }
    // Turf gives less dust than bare earth, but a blast always lifts some.
    if (burst != Burst::Hard) skirt(particles, position, burst == Burst::Ground ? 14 : 9, 7, 1.0f, ground, .3f + .4f * ground.dust, rng);
    sparks(particles, position + glm::vec3(0, .3f, 0), (burst == Burst::Hard ? 34 : 16) + (charge.fierce ? 14 : 0),
           (burst == Burst::Hard ? 13.f : 9.f) * (charge.fierce ? 1.5f : 1.f), rng);

    for (Particle& p : particles) {
        if (charge.fierce && p.look == Look::Cloud && p.heat > .5f) {
            p.heat *= 1.35f;
            p.cooling *= .7f;
        }
        // What falls back goes as far as the square of its speed.
        p.position = position + (p.position - position) * charge.reach;
        p.velocity *= p.gravity > 0 ? std::sqrt(charge.reach) : charge.reach;
        const float bulk = p.look == Look::Spark ? 1 : 1 + .6f * (charge.reach - 1);
        p.startSize *= bulk;
        p.endSize *= bulk;
        addBounded(all, p, kMaxParticles);
    }
}

void muzzleBlast(Particles& particles, glm::vec3 muzzle, glm::vec3 direction, float height, float power,
                 const Ground& ground, std::mt19937& rng) {
    direction = glm::normalize(direction);
    // The shell must stay ahead of its own flash, and a weak shot is a slow one.
    const float force = .4f + .6f * power;
    const glm::vec3 side = glm::normalize(glm::cross(direction, std::abs(direction.y) < .9f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0)));
    // A tongue ahead, one to each side, and a ball at the mouth that still shows
    // from straight behind the gun.
    const glm::vec3 jets[] = {direction, direction, glm::normalize(side + direction * .3f), glm::normalize(direction * .3f - side), direction};
    for (int i = 0; i < 5; ++i) {
        const bool ball = i == 4;
        Particle p;
        p.position = muzzle + jets[i] * (ball ? .15f : .3f);
        p.velocity = jets[i] * (ball ? 1.f : i < 2 ? 11.f : 8.f) * force;
        p.colour = kSmoke;
        p.startSize = ball ? .28f : .16f;
        p.endSize = ball ? .7f : .4f;
        p.density = 1;
        p.heat = 1.35f;
        p.cooling = 1.8f;
        p.stretch = ball ? 0.f : .07f;
        add(particles, p, ball ? .09f : .12f, rng);
    }
    for (int i = 0; i < 12; ++i) {
        const float along = float(i) / 11;
        Particle p;
        p.position = muzzle + direction * (.15f + along * .7f);
        // Thrown aside more than along, which leaves the line of fire clear.
        const float aside = between(rng, .8f, 3.2f) * (i % 2 ? 1 : -1);
        p.velocity = (direction * (1 + along * 7) + side * aside) * force + glm::vec3(0, between(rng, -.7f, 1.0f), 0);
        p.appear = .16f;
        p.colour = kSmoke * between(rng, 1.0f, 1.45f);
        p.startSize = between(rng, .14f, .24f);
        p.endSize = between(rng, .7f, 1.25f);
        p.density = between(rng, .2f, .38f);  // the gunner still has to see the shot land
        p.heat = .5f;
        p.cooling = 22;
        p.drag = 3.8f;
        p.rise = .3f;
        add(particles, p, between(rng, .6f, 1.2f), rng);
    }
    sparks(particles, muzzle + direction * .3f, 6, 7, rng);
    const float near = 1 - glm::smoothstep(1.2f, 3.2f, height);
    if (near > .02f)
        skirt(particles, muzzle + direction * 1.4f - glm::vec3(0, height, 0), 8, 4, .7f, ground, near * (.12f + .4f * ground.dust), rng);
}

void splash(Particles& particles, glm::vec3 position, std::mt19937& rng) {
    // A column straight up, a crown thrown out around it, and mist where it falls back.
    for (int i = 0; i < 40; ++i) {
        const bool column = i < 14, mist = i >= 35;
        Particle p;
        p.position = position + around(rng, .1f, column ? .12f : .3f);
        p.velocity = column ? around(rng, between(rng, 5, 9), .7f) : mist ? around(rng, .5f, .8f) : around(rng, between(rng, 2.5f, 4.5f), 2.6f);
        p.colour = glm::vec3(.72f, .78f, .82f);
        p.startSize = between(rng, .08f, .16f);
        p.endSize = mist ? 1.3f : between(rng, .3f, .7f);
        p.density = mist ? .2f : between(rng, .35f, .65f);
        p.drag = 1.3f;
        p.gravity = mist ? 0.f : 9.8f;
        p.rise = mist ? .15f : 0.f;
        p.stretch = mist ? 0.f : .07f;
        p.look = Look::Spray;
        add(particles, p, mist ? between(rng, 1.0f, 1.6f) : between(rng, .7f, 1.3f), rng);
    }
}

void wadeSpray(Particles& particles, glm::vec3 position, glm::vec3 velocity, float amount, std::mt19937& rng) {
    for (int i = 0; i < 2; ++i) {
        Particle p;
        p.position = position + around(rng, .03f, .22f);
        p.velocity = velocity * between(rng, .6f, 1.1f) + around(rng, between(rng, .7f, 1.9f) * amount, .5f);
        p.colour = glm::vec3(.72f, .78f, .82f);
        p.startSize = between(rng, .06f, .12f);
        p.endSize = between(rng, .22f, .45f);
        p.density = between(rng, .25f, .55f) * amount;
        p.drag = 1.4f;
        p.gravity = 9.8f;
        p.rise = 0;
        p.stretch = .06f;
        p.look = Look::Spray;
        add(particles, p, between(rng, .35f, .6f), rng);
    }
}

void crushDust(Particles& particles, glm::vec3 position, const Ground& ground, std::mt19937& rng) {
    skirt(particles, position, 8, 2.4f, .5f, ground, .15f + .25f * ground.dust, rng);
}

void trackDust(Particles& particles, glm::vec3 position, glm::vec3 velocity, const Ground& ground, float amount,
               std::mt19937& rng) {
    const float dust = amount * ground.dust;
    if (dust < .03f) return;
    Particle p;
    p.position = position;
    p.velocity = velocity + around(rng, .1f, .4f);
    p.colour = ground.colour * between(rng, .9f, 1.1f);
    p.startSize = .16f;
    p.endSize = glm::mix(.6f, 1.3f, dust);
    p.density = std::min(.6f, .1f + .8f * dust);
    p.drag = 2.2f;
    p.rise = .22f;
    add(particles, p, glm::mix(.8f, 1.9f, dust), rng);
}

void slipClods(Particles& particles, glm::vec3 position, glm::vec3 velocity, const Ground& ground, std::mt19937& rng) {
    for (int i = 0; i < 3; ++i) {
        Particle p;
        p.position = position + around(rng, .02f, .18f);
        p.velocity = velocity * between(rng, .5f, 1.15f) + around(rng, between(rng, .1f, .5f), .5f);
        p.colour = glm::mix(glm::vec3(.16f, .11f, .065f), ground.colour, .35f) * between(rng, .75f, 1.1f) * (1 - .3f * ground.damp);
        p.startSize = between(rng, .035f, .07f);
        p.endSize = p.startSize * 1.3f;
        p.density = .95f;
        p.appear = .01f;
        p.drag = .5f;
        p.gravity = 9.8f;
        p.rise = 0;
        add(particles, p, between(rng, .45f, .75f), rng);
    }
}

void shellTrail(Particles& particles, glm::vec3 position, glm::vec3 direction, std::mt19937& rng) {
    Particle p;
    p.position = position;
    p.velocity = direction * -.4f;
    p.colour = kSmoke * 1.4f;
    p.startSize = .08f;
    p.endSize = .3f;
    p.density = .12f;
    p.rise = .15f;
    add(particles, p, .7f, rng);
}

void cookOff(Particles& particles, glm::vec3 position, glm::vec3 up, std::mt19937& rng) {
    // A jet of burning propellant out of the turret ring.
    for (int i = 0; i < 16; ++i) {
        const float along = float(i) / 15;
        Particle p;
        p.position = position + up * (.2f + along * .8f);
        p.velocity = up * (3 + along * 13) + around(rng, 0, .5f + along);
        p.colour = kSoot;
        p.startSize = .3f + .2f * along;
        p.endSize = between(rng, .8f, 1.5f);
        p.density = .95f;
        p.heat = between(rng, 1.0f, 1.3f);
        p.cooling = 3;
        p.drag = 3.5f;
        p.rise = 2;
        add(particles, p, between(rng, .6f, 1.1f), rng);
    }
    sparks(particles, position, 30, 14, rng);
}

void wreckFlame(Particles& particles, glm::vec3 position, float strength, std::mt19937& rng) {
    Particle p;
    p.position = position + around(rng, 0, .28f * strength);
    p.velocity = around(rng, between(rng, .8f, 2.2f), .3f);
    p.colour = kSoot;
    p.startSize = between(rng, .22f, .38f) * strength;
    p.endSize = between(rng, .45f, .75f) * strength;
    p.density = .85f;
    p.appear = .08f;
    p.heat = between(rng, .85f, 1.15f);
    p.cooling = 2.3f;
    p.drag = 1.5f;
    p.rise = 2.6f;
    add(particles, p, between(rng, .45f, .85f), rng);
    if (between(rng, 0, 1) > .12f) return;
    // Now and then an ember goes up with it.
    p.velocity = around(rng, between(rng, 2, 4), .8f);
    p.startSize = between(rng, .015f, .03f);
    p.endSize = .01f;
    p.density = 1;
    p.heat = .9f;
    p.cooling = 1;
    p.drag = .8f;
    p.stretch = .03f;
    p.look = Look::Spark;
    add(particles, p, between(rng, .9f, 1.8f), rng);
}

void wreckSmoke(Particles& particles, glm::vec3 position, float strength, std::mt19937& rng) {
    Particle p;
    p.position = position + around(rng, .2f, .3f);
    p.velocity = around(rng, 2, .3f);
    p.colour = kSoot * between(rng, .6f, 1.2f);
    p.startSize = .4f * strength;
    p.endSize = between(rng, 2.0f, 3.2f) * strength;
    p.density = .72f;
    p.appear = .5f;  // out of the top of the flames
    p.drag = .9f;
    p.rise = between(rng, 1.9f, 2.5f);
    add(particles, p, between(rng, 5, 7.5f), rng);
}

std::optional<HitMark> trunkMark(glm::vec3 burst, glm::vec3 flight, glm::vec3 foot, float treeScale) {
    const glm::vec2 level(flight.x, flight.z);
    if (glm::length(level) < .1f * glm::length(flight)) return {};  // straight down through the crown
    const glm::vec2 to(foot.x - burst.x, foot.z - burst.z);
    const glm::vec3 nearest = burst + flight * (glm::dot(to, level) / glm::dot(level, level));
    const float height = nearest.y - foot.y, thickness = .17f * treeScale;
    if (height < 0 || height > 1.6f * treeScale) return {};
    if (glm::distance(glm::vec2(nearest.x, nearest.z), glm::vec2(foot.x, foot.z)) > thickness + .15f) return {};
    const glm::vec2 side = -glm::normalize(level) * thickness * (1 - .35f * height / treeScale);
    return HitMark{{foot.x + side.x, nearest.y, foot.z + side.y}, .42f};
}
}  // namespace WeaponEffects

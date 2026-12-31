#pragma once

#include <algorithm>
#include <vector>

// How a controller shakes, worked out from what happens in the game. Knows nothing of
// controllers, so it can be tested without one (see ControllerMotors for driving them).
class Rumble {
public:
    // An Xbox controller's two motors, 0 to 1. deep: the slow, heavy one. sharp: the light, buzzing one.
    struct Motors {
        float deep = 0, sharp = 0;
        bool operator==(const Motors&) const = default;
    };

    // Strongest at once, then dying away over its length.
    void jolt(Motors strength, float seconds) {
        if (seconds > 0) jolts_.push_back({strength, seconds, seconds});
    }

    // What to shake with for this frame.
    Motors update(float deltaTime) {
        Motors now;
        for (Jolt& jolt : jolts_) {
            const float left = jolt.left / jolt.seconds;
            now.deep = std::max(now.deep, jolt.strength.deep * left);
            now.sharp = std::max(now.sharp, jolt.strength.sharp * left);
            jolt.left -= deltaTime;
        }
        std::erase_if(jolts_, [](const Jolt& jolt) { return jolt.left <= 0; });
        return {std::clamp(now.deep, 0.0f, 1.0f), std::clamp(now.sharp, 0.0f, 1.0f)};
    }

    static Motors scaled(Motors motors, float by) { return {motors.deep * by, motors.sharp * by}; }

    // What each event feels like.
    static constexpr Motors kShot{1.0f, 0.7f}, kMortar{0.7f, 0.4f}, kPickup{0.0f, 0.45f}, kCrush{0.45f, 0.3f}, kWall{0.7f, 0.5f};
    static constexpr float kShotSeconds = 0.35f, kMortarSeconds = 0.3f, kPickupSeconds = 0.12f, kCrushSeconds = 0.2f, kWallSeconds = 0.3f;
    // Being hit: damage as a fraction of full health.
    void hit(float damage) {
        const float hard = std::clamp(damage / 0.5f, 0.0f, 1.0f);
        jolt({0.6f + 0.4f * hard, 0.5f + 0.5f * hard}, 0.35f + 0.45f * hard);
    }
    // An explosion some way off, in metres. reach: how big it is, 1 as usual.
    void blast(float distance, float reach) {
        const float felt = std::clamp(1.0f - distance / (22.0f * reach), 0.0f, 1.0f);
        if (felt > 0) jolt(scaled({0.7f, 0.35f}, felt), 0.3f + 0.2f * felt);
    }
    // Driving into something solid: the speed lost to it, in metres a second. Leaning on it is not felt.
    void bump(float speed) {
        if (speed < kLeastBump) return;
        const float hard = std::clamp(speed / 5.5f, 0.0f, 1.0f);
        jolt({0.35f + 0.65f * hard, 0.2f + 0.4f * hard}, 0.15f + 0.2f * hard);
    }
    static constexpr float kLeastBump = 0.6f;

private:
    struct Jolt { Motors strength; float seconds, left; };
    std::vector<Jolt> jolts_;
};

#pragma once

#include <algorithm>

// Makes a held key start slowly and build up to full speed, so that a tap lays
// the gun finely and holding still swings it round quickly.
class KeyRamp {
public:
    static constexpr float kStart = 0.12f;     // share of full speed at first
    static constexpr float kSlowTime = 0.25f;  // seconds before it speeds up
    static constexpr float kFullTime = 1.1f;   // seconds until full speed

    // `direction` is what the keys ask for, -1, 0 or 1; returns the speed to use.
    // Letting go or changing direction starts again from slow.
    float update(float direction, float deltaTime) {
        if (direction != direction_) held_ = 0.0f;
        direction_ = direction;
        const float t = std::clamp((held_ - kSlowTime) / (kFullTime - kSlowTime), 0.0f, 1.0f);
        held_ += deltaTime;
        return direction * (kStart + (1.0f - kStart) * t * t * (3.0f - 2.0f * t));
    }

private:
    float direction_ = 0.0f, held_ = 0.0f;
};

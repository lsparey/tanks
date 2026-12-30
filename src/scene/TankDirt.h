#pragma once

#include <algorithm>
#include <cmath>

#include <glm/glm.hpp>

// What a tank has picked up from the ground it has driven over: mud thrown up by the
// tracks, pale dust, and water, each from none to 1. Presentation only.
struct TankDirt {
    float mud = 0.0f, dust = 0.0f, wet = 0.0f;

    // Under one track, of the two.
    struct Ground {
        float damp = 0.0f;   // 0 firm to 1 sodden
        float loose = 0.0f;  // dust it gives up, 0 to 1
        float water = 0.0f;  // metres standing over it
    };

    // `churn`: how hard the track is digging, 0 rolling straight to 1 slewing round.
    void drive(const Ground& ground, float metres, float churn) {
        const float part = 0.5f * std::min(metres, 1.0f);  // further in a frame, it was put there
        if (ground.water > 0.04f) {
            const float deep = glm::smoothstep(0.04f, 0.7f, ground.water);
            wet += (std::max(wet, 0.35f + 0.65f * deep) - wet) * std::min(1.0f, 1.2f * part);
            mud -= mud * std::min(1.0f, 0.10f * deep * part);
            dust -= dust * std::min(1.0f, 0.16f * deep * part);
            return;
        }
        // Climbing out wet, it picks up the bank. Firm turf only ever dirties it so far.
        const float sticky = std::max(ground.damp, 0.7f * wet);
        gather(mud, glm::mix(0.55f, 1.0f, sticky), (0.014f + 0.026f * sticky) * (1.0f + churn) * part);
        gather(dust, ground.loose, 0.020f * ground.loose * (1.0f - wet) * part);
    }
    void dry(float seconds) { wet *= std::exp(-seconds / kDrySeconds); }

    static constexpr float kDrySeconds = 45.0f;

private:
    static void gather(float& amount, float most, float share) { amount += std::max(0.0f, most - amount) * std::min(share, 1.0f); }
};

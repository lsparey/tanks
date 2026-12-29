#include "OpponentAI.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace OpponentAI {

std::optional<Difficulty> parseDifficulty(const char* text) {
    if (std::strcmp(text, "easy") == 0) return kEasy;
    if (std::strcmp(text, "medium") == 0) return kMedium;
    if (std::strcmp(text, "hard") == 0) return kHard;
    char* end = nullptr;
    const float spread = std::strtof(text, &end);
    if (end == text || *end != '\0' || !(spread >= 0.0f && spread <= 45.0f)) return std::nullopt;
    Difficulty custom = kMedium;
    custom.name = "";
    custom.spreadDegrees = spread;
    return custom;
}

float aimSpread(const Difficulty& difficulty, float accuracyBonus, int shotsAtSamePlace) {
    constexpr float kCorrection = 0.6f, kLeast = 0.35f;
    const float corrected = std::max(kLeast, std::pow(kCorrection, static_cast<float>(std::max(0, shotsAtSamePlace))));
    return glm::radians(difficulty.spreadDegrees * corrected / (1.0f + std::max(0.0f, accuracyBonus)));
}

float scoreSpot(const Spot& spot, const Difficulty& difficulty, float spreadRadians, bool targetSeen) {
    // A shot is worth less from far away: the same error in angle misses by more. A blast
    // reaches about this far, so missing by that much is worth half.
    constexpr float kForgiven = 4.0f;
    const float miss = spreadRadians * spot.targetDistance / kForgiven;
    float score = spot.shotDamage / (1.0f + miss * miss);
    if (difficulty.takesCover && spot.hidden) score += 0.3f;
    if (!targetSeen && !spot.hidden) score += 0.4f;
    if (spot.crate) {
        switch (*spot.crate) {
            case PowerUpType::ExtraShell: score += 0.9f; break;
            case PowerUpType::IncreasedDamage: score += 0.7f; break;
            case PowerUpType::LargerSplash: score += 0.4f; break;
            case PowerUpType::MoreFuel: score += 0.3f; break;
            case PowerUpType::TighterAccuracy: score += 0.3f; break;
            case PowerUpType::AimAssist: break;  // it has no use for one
        }
    }
    // With nothing to shoot at from anywhere, closer is better.
    return score - 0.008f * spot.drive - 0.004f * spot.targetDistance;
}

float solvePowerForDistance(float horizontalDistance, float dropHeight, float elevationRadians, float gravity,
                            float minShotSpeed, float maxShotSpeed) {
    float cosElevation = std::cos(elevationRadians);
    float effectiveDrop = dropHeight + horizontalDistance * std::tan(elevationRadians);
    if (effectiveDrop <= 1e-4f || cosElevation <= 1e-4f) return 1.0f;  // unreachable at this elevation: max power
    float requiredSpeed = horizontalDistance *
        std::sqrt(std::max(gravity, 1e-4f) / (2.0f * cosElevation * cosElevation * effectiveDrop));
    float range = std::max(maxShotSpeed - minShotSpeed, 1e-4f);
    return std::clamp((requiredSpeed - minShotSpeed) / range, 0.0f, 1.0f);
}

}  // namespace OpponentAI

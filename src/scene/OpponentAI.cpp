#include "OpponentAI.h"

#include "Mortar.h"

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

float gunWorth(float damage, float spreadRadians, float distance) {
    constexpr float kForgiven = 5.0f;  // missing by this much is worth half
    const float miss = spreadRadians * distance / kForgiven;
    return damage / (1.0f + miss * miss);
}

float mortarWorth(float damage, float spreadRadians, float scatter, float distance) {
    // From the middle of the tank, on average; its hull is about a metre and a half across that.
    const float miss = 0.6f * (scatter + spreadRadians * distance);
    return damage * std::max(0.0f, 1.0f - std::max(0.0f, miss - 1.5f) / Mortar::kBlastRadius);
}

float scoreSpot(const Spot& spot, const Difficulty& difficulty, bool targetSeen) {
    float score = spot.shotWorth;
    // Little, as only the mortar can be fired from cover, and there is time to reach some afterwards.
    if (difficulty.takesCover && spot.hidden) score += 0.05f;
    // Some is worth keeping to get away with, though not at the price of having no shot.
    constexpr float kFuelToHide = 14.0f;
    if (difficulty.takesCover && spot.fuelAfterwards < kFuelToHide) score -= 0.15f;
    if (!targetSeen && !spot.hidden) score += 0.4f;
    // With nothing to shoot at from anywhere, closer is better.
    return score - 0.004f * spot.drive - 0.010f * spot.targetDistance;
}

float scoreCrate(PowerUpType crate, float scoreThere, float bestSpot, float drive, float fuelAfterwards) {
    float worth = 0.0f;
    switch (crate) {
        case PowerUpType::ExtraShell: worth = 1.0f; break;
        case PowerUpType::IncreasedDamage: worth = 0.8f; break;
        case PowerUpType::LargerSplash: worth = 0.5f; break;
        case PowerUpType::MoreFuel: worth = 0.6f; break;
        case PowerUpType::TighterAccuracy: worth = 0.5f; break;
        case PowerUpType::Mortar: worth = 0.7f; break;
    }
    if (crate == PowerUpType::MoreFuel) fuelAfterwards += 20.0f;
    constexpr float kEnoughToGoOn = 12.0f;
    const float then = fuelAfterwards >= kEnoughToGoOn ? std::max(scoreThere, 0.85f * bestSpot) : scoreThere;
    return worth + then - 0.012f * drive;
}

PowerUpType chooseSupply(const std::array<int, kPowerUpTypeCount>& held, bool hasMortar, bool targetSeen) {
    const auto has = [&](PowerUpType type) { return held[static_cast<size_t>(type)] > 0; };
    if (!hasMortar) return targetSeen ? PowerUpType::ExtraShell : PowerUpType::Mortar;
    return has(PowerUpType::IncreasedDamage) ? PowerUpType::ExtraShell : PowerUpType::IncreasedDamage;
}

std::optional<float> elevationFor(float distance, float rise, float gravity, float speed) {
    const float v2 = speed * speed, under = v2 * v2 - gravity * (gravity * distance * distance + 2.0f * rise * v2);
    if (under < 0.0f || distance <= 1e-4f) return std::nullopt;
    // Multiplied through by the other root, as subtracting two nearly equal numbers loses the answer.
    return std::atan((gravity * distance * distance + 2.0f * rise * v2) / (distance * (v2 + std::sqrt(under))));
}

}  // namespace OpponentAI

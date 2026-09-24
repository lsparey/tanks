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
    float aimSkill = std::strtof(text, &end);
    if (end == text || *end != '\0' || !(aimSkill > 0.0f)) return std::nullopt;
    return Difficulty{aimSkill, false};
}

float nearestStepTolerance(float ratePerSecond, float deltaTime, float floor) {
    return std::max(floor, 0.55f * ratePerSecond * deltaTime);
}

glm::vec2 chooseMoveTarget(glm::vec2 myPosition, glm::vec2 playerPosition,
                            std::span<const glm::vec2> aliveCrates,
                            float seekRadius, float engagementRange,
                            std::span<const PowerUpType> crateTypes, float selfFuelFraction,
                            float opponentClearance, bool ignoreAimCrates) {
    constexpr float kFuelSkipThreshold = 0.6f;
    float opponentClearanceSq = opponentClearance * opponentClearance;
    const glm::vec2* nearestCrate = nullptr;
    float nearestCrateDistanceSq = seekRadius * seekRadius;
    for (size_t i = 0; i < aliveCrates.size(); ++i) {
        if (i < crateTypes.size() && crateTypes[i] == PowerUpType::MoreFuel &&
            selfFuelFraction > kFuelSkipThreshold)
            continue;
        if (ignoreAimCrates && i < crateTypes.size() &&
            (crateTypes[i] == PowerUpType::AimAssist || crateTypes[i] == PowerUpType::TighterAccuracy))
            continue;
        glm::vec2 toPlayerFromCrate = aliveCrates[i] - playerPosition;
        if (glm::dot(toPlayerFromCrate, toPlayerFromCrate) < opponentClearanceSq) continue;
        glm::vec2 delta = aliveCrates[i] - myPosition;
        float distanceSq = glm::dot(delta, delta);
        if (distanceSq < nearestCrateDistanceSq) {
            nearestCrateDistanceSq = distanceSq;
            nearestCrate = &aliveCrates[i];
        }
    }
    if (nearestCrate) return *nearestCrate;

    glm::vec2 toPlayer = playerPosition - myPosition;
    float distance = glm::length(toPlayer);
    if (distance <= engagementRange) return myPosition;  // already in range: hold
    glm::vec2 direction = distance > 1e-4f ? toPlayer / distance : glm::vec2(0.0f, 1.0f);
    return playerPosition - direction * engagementRange;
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

float aimErrorRadians(float difficulty, float accuracyBonus) {
    constexpr float kBaseAiErrorDegrees = 6.0f;  // at difficulty 1.0, accuracyBonus 0
    constexpr float kAccuracyBonusScale = 4.0f;  // degrees removed per accuracyBonus unit
    float degrees = kBaseAiErrorDegrees / std::max(difficulty, 0.1f) - accuracyBonus * kAccuracyBonusScale;
    return glm::radians(std::max(0.0f, degrees));
}

}  // namespace OpponentAI

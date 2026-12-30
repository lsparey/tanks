#pragma once

#include <array>
#include <cstddef>

// Power-ups granted by collecting a crate (see PLAN.md's "Power-up
// crates"). IncreasedDamage/LargerSplash/ExtraShell are held in
// MatchState::CombatantState::powerUps until armed and consumed (see
// MatchState::armPowerUp/consumeArmedPowerUp); TighterAccuracy/
// MoreFuel apply immediately on collection instead (see
// MatchState::collectPowerUp), and Mortar is held until fired (MatchState::useMortar) -- there's no "this shot" meaning for a
// passive stat boost to wait on.
//
// Lives in its own header (rather than MatchState.h) so a Box can carry the
// type it holds without the scene/render side depending on the whole rules
// engine.
enum class PowerUpType { ExtraShell, IncreasedDamage, LargerSplash, Mortar, TighterAccuracy, MoreFuel };
inline constexpr size_t kPowerUpTypeCount = 6;
inline constexpr std::array<PowerUpType, kPowerUpTypeCount> kAllPowerUpTypes = {
    PowerUpType::ExtraShell,  PowerUpType::IncreasedDamage, PowerUpType::LargerSplash,
    PowerUpType::Mortar,      PowerUpType::TighterAccuracy, PowerUpType::MoreFuel,
};
// In the order the action bar and the resupply choice show them.
inline constexpr std::array<PowerUpType, kPowerUpTypeCount> kPowerUpOrder = {
    PowerUpType::Mortar,     PowerUpType::IncreasedDamage, PowerUpType::LargerSplash,
    PowerUpType::ExtraShell, PowerUpType::TighterAccuracy, PowerUpType::MoreFuel,
};

#include "MatchState.h"

#include <algorithm>

MatchState::MatchState(float playerFuelCapacity, float opponentFuelCapacity, CombatantId first) : active_(first) {
    auto& player = combatants_[static_cast<size_t>(CombatantId::Player)];
    player.fuelRemaining = player.fuelCapacity = playerFuelCapacity;
    auto& opponent = combatants_[static_cast<size_t>(CombatantId::Opponent)];
    opponent.fuelRemaining = opponent.fuelCapacity = opponentFuelCapacity;
}

std::optional<CombatantId> MatchState::winner() const {
    if (phase_ != Phase::GameOver) return std::nullopt;
    if (combatants_[static_cast<size_t>(CombatantId::Player)].alive) return CombatantId::Player;
    if (combatants_[static_cast<size_t>(CombatantId::Opponent)].alive) return CombatantId::Opponent;
    return std::nullopt;
}

void MatchState::spendFuel(float amount) {
    if (phase_ != Phase::Turn && phase_ != Phase::Resolving) return;
    auto& active = combatants_[static_cast<size_t>(active_)];
    active.fuelRemaining = std::max(0.0f, active.fuelRemaining - std::max(0.0f, amount));
}

void MatchState::recordShotFired() {
    if (phase_ != Phase::Turn) return;
    auto& active = combatants_[static_cast<size_t>(active_)];
    if (active.shellsRemaining <= 0) return;
    --active.shellsRemaining;
    phase_ = Phase::Resolving;
}

void MatchState::applyDamage(CombatantId target, float damageInFullHits) {
    if (phase_ != Phase::Resolving || damageInFullHits <= 0.0f) return;
    auto& victim = combatants_[static_cast<size_t>(target)];
    if (!victim.alive) return;
    victim.health = std::max(0.0f, victim.health - damageInFullHits);
    if (victim.health <= 0.0f) {
        victim.alive = false;
        phase_ = Phase::GameOver;
    }
}

void MatchState::damageTracks(CombatantId target) {
    if (phase_ != Phase::Resolving || target == active_) return;
    combatants_[static_cast<size_t>(target)].tracksDamaged = true;
}

void MatchState::notifyProjectilesSettled() {
    if (phase_ != Phase::Resolving) return;
    if (combatants_[static_cast<size_t>(active_)].shellsRemaining > 0) phase_ = Phase::Turn;
    else endTurn();
}

void MatchState::endTurn() {
    combatants_[static_cast<size_t>(active_)].mortarThisTurn = false;
    combatants_[static_cast<size_t>(active_)].tracksDamaged = false;  // repaired
    active_ = active_ == CombatantId::Player ? CombatantId::Opponent : CombatantId::Player;
    auto& next = combatants_[static_cast<size_t>(active_)];
    next.fuelRemaining = next.fuelCapacity * (next.tracksDamaged ? 0.5f : 1.0f);
    next.shellsRemaining = next.shellsPerTurn;
    phase_ = Phase::Turn;
}

void MatchState::collectPowerUp(CombatantId id, PowerUpType type) {
    auto& c = combatants_[static_cast<size_t>(id)];
    switch (type) {
        case PowerUpType::MoreFuel:
            // Both the tank and the gauge: a fuel crate is fuel you can use
            // right now, not just a bigger tank next turn.
            c.fuelCapacity += 20.0f;
            c.fuelRemaining += 20.0f;
            break;
        case PowerUpType::TighterAccuracy:
            c.accuracyBonus += 0.5f;
            break;
        case PowerUpType::ExtraShell:
            // Straight into the tank, like fuel: an extra shot you can take
            // this turn with no arming step. Unused, it lapses at the turn
            // boundary when shellsRemaining resets to shellsPerTurn.
            ++c.shellsRemaining;
            break;
        default:
            ++c.powerUps[static_cast<size_t>(type)];
            break;
    }
}

void MatchState::armPowerUp(PowerUpType type) {
    auto& active = combatants_[static_cast<size_t>(active_)];
    if (type == PowerUpType::Mortar) return;  // fired by choosing where it lands, not armed
    if (active.powerUps[static_cast<size_t>(type)] > 0) active.armedPowerUp = type;
}

bool MatchState::hasMortar(CombatantId id) const {
    return combatant(id).mortarThisTurn || combatant(id).powerUps[static_cast<size_t>(PowerUpType::Mortar)] > 0;
}

void MatchState::useMortar() {
    auto& active = combatants_[static_cast<size_t>(active_)];
    int& count = active.powerUps[static_cast<size_t>(PowerUpType::Mortar)];
    if (active.mortarThisTurn || count <= 0) return;
    --count;
    active.mortarThisTurn = true;
}

void MatchState::consumeArmedPowerUp() {
    auto& active = combatants_[static_cast<size_t>(active_)];
    active.damageMultiplier = 1.0f;
    active.splashRadiusMultiplier = 1.0f;
    if (!active.armedPowerUp) return;
    PowerUpType type = *active.armedPowerUp;
    active.armedPowerUp.reset();
    int& count = active.powerUps[static_cast<size_t>(type)];
    if (count <= 0) return;
    --count;
    switch (type) {
        case PowerUpType::IncreasedDamage:
            active.damageMultiplier = 2.0f;
            break;
        case PowerUpType::LargerSplash:
            active.splashRadiusMultiplier = 1.5f;
            break;
        case PowerUpType::Mortar:
        case PowerUpType::ExtraShell:
        case PowerUpType::TighterAccuracy:
        case PowerUpType::MoreFuel:
            break;
    }
}

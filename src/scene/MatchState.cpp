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
    active.firedThisTurn = true;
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

void MatchState::spotted() { combatants_[static_cast<size_t>(active_)].spottedThisTurn = true; }

bool MatchState::mayHoldGround() const {
    const auto& active = combatant(active_);
    return phase_ == Phase::Turn && !active.firedThisTurn && !active.spottedThisTurn && !active.resuppliedThisTurn;
}

void MatchState::endTurnEarly() {
    if (phase_ != Phase::Turn) return;
    combatants_[static_cast<size_t>(active_)].resupply = mayHoldGround();
    endTurn();
}

bool MatchState::mayResupply(CombatantId id) const { return phase_ == Phase::Turn && active_ == id && combatant(id).resupply; }

void MatchState::resupply(PowerUpType type) {
    if (!mayResupply(active_)) return;
    combatants_[static_cast<size_t>(active_)].resupply = false;
    combatants_[static_cast<size_t>(active_)].resuppliedThisTurn = true;
    collectPowerUp(active_, type);
}

void MatchState::endTurn() {
    combatants_[static_cast<size_t>(active_)].mortarThisTurn = false;
    combatants_[static_cast<size_t>(active_)].tracksDamaged = false;  // repaired
    active_ = active_ == CombatantId::Player ? CombatantId::Opponent : CombatantId::Player;
    auto& next = combatants_[static_cast<size_t>(active_)];
    next.fuelRemaining = next.fuelCapacity * (next.tracksDamaged ? 0.5f : 1.0f);
    next.shellsRemaining = next.shellsPerTurn;
    next.firedThisTurn = next.spottedThisTurn = next.resuppliedThisTurn = false;
    phase_ = Phase::Turn;
}

void MatchState::collectPowerUp(CombatantId id, PowerUpType type) {
    auto& c = combatants_[static_cast<size_t>(id)];
    switch (type) {
        case PowerUpType::MoreFuel:
            // Both the tank and the gauge: a fuel crate is fuel you can use
            // right now, not just a bigger tank next turn.
            c.fuelCapacity += kFuelPerCrate;
            c.fuelRemaining += kFuelPerCrate;
            break;
        case PowerUpType::TighterAccuracy:
            c.accuracyBonus += kAccuracyPerCrate;
            break;
        default:
            ++c.powerUps[static_cast<size_t>(type)];
            break;
    }
}

void MatchState::armPowerUp(PowerUpType type, bool on) {
    if (type == PowerUpType::Mortar) return;  // fired by choosing where it lands, not armed
    auto& active = combatants_[static_cast<size_t>(active_)];
    active.armed[static_cast<size_t>(type)] = on && active.powerUps[static_cast<size_t>(type)] > 0;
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
    const auto use = [&](PowerUpType type) {
        int& count = active.powerUps[static_cast<size_t>(type)];
        if (!active.isArmed(type) || count <= 0) return false;
        --count;
        return true;
    };
    if (use(PowerUpType::IncreasedDamage)) active.damageMultiplier = 2.0f;
    if (use(PowerUpType::LargerSplash)) active.splashRadiusMultiplier = 1.5f;
    if (use(PowerUpType::ExtraShell)) ++active.shellsRemaining;  // the shot about to be fired is free
    active.armed.fill(false);
}

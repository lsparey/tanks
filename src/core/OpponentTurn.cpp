#include "Application.h"

#include <algorithm>
#include <cmath>

// How the computer takes its turn: choose somewhere to fire from, drive there, aim, fire,
// and get out of sight. OpponentAI has the judgement; this works out the facts it judges.
// It knows where its target is only from its own Sighting.

namespace {
constexpr float kTwoPi = 6.2831853f;
// Shot scoring: damage dealt minus this times damage to itself. In a race to zero health a
// hit that also costs the shooter is worth less than a clean one.
constexpr float kSelfDamageWeight = 1.5f;
constexpr float kNearestToTarget = 14.0f;  // closer than this, small errors swing the bearing wildly

float yawOf(glm::vec2 direction) { return std::atan2(direction.x, direction.y); }
}  // namespace

ArmourHit::Hull Application::hullOf(const Tank& tank) const {
    const Tank::HullCapsule c = tank.hullCapsule();
    return {tank.position(), c.axis, c.halfSegmentLength, c.radius, tank.height()};
}

Application::Hulls Application::liveHulls() const {
    Hulls hulls;
    if (matchEnabled_) {
        hulls[0] = hullOf(*tank_);
        if (hasOpponent_) hulls[1] = hullOf(*opponentTank_);
    }
    return hulls;
}

bool Application::clearLine(const ArmourHit::Hull& from, const ArmourHit::Hull& to) const {
    // From the turret roof to the other's turret roof, middle, bow and stern: a tank with
    // only its turret over a crest is seen.
    const glm::vec3 eye = from.position + glm::vec3(0, from.height, 0);
    auto end = [&](float along) {
        const glm::vec2 at = glm::vec2(to.position.x, to.position.z) + to.axis * along;
        return glm::vec3(at.x, terrain_->heightAt(at.x, at.y) + 0.5f * to.height, at.y);
    };
    const float bow = 0.45f * to.length();
    for (glm::vec3 part : {to.position + glm::vec3(0, 0.95f * to.height, 0), end(0), end(bow), end(-bow)}) {
        const int steps = std::max(1, static_cast<int>(glm::distance(eye, part) / 0.5f));
        bool clear = true;
        for (int i = 1; i < steps && clear; ++i) {
            const glm::vec3 p = glm::mix(eye, part, static_cast<float>(i) / static_cast<float>(steps));
            clear = p.y > terrain_->heightAt(p.x, p.z);
        }
        if (clear && firstSolidAlong(eye, part) >= 1.0f) return true;
    }
    return false;
}

void Application::updateSightings(float deltaTime) {
    if (!matchEnabled_ || !hasOpponent_) return;
    const ArmourHit::Hull player = hullOf(*tank_), opponent = hullOf(*opponentTank_);
    // A person's gun can find a gap the commander cannot see through.
    sightings_[0].update(opponentTank_->position(), opponentTank_->forward(), deltaTime,
                         [&] { return clearLine(player, opponent) || (viewer() == CombatantId::Player && laserRange().onTarget); });
    sightings_[1].update(tank_->position(), tank_->forward(), deltaTime, [&] { return clearLine(opponent, player) || (viewer() == CombatantId::Opponent && laserRange().onTarget); });
}

ArmourHit::Hull Application::believedTarget(CombatantId selfId) const {
    const bool targetIsPlayer = selfId == CombatantId::Opponent;
    ArmourHit::Hull target = hullOf(targetIsPlayer ? *tank_ : *opponentTank_);  // for its size
    const auto& known = sightings_[static_cast<size_t>(selfId)].known();
    // Until it has seen anything, all it knows is where the other side started.
    target.position = known ? known->position : targetIsPlayer ? playerSpawnPosition_ : opponentSpawnPosition_;
    const glm::vec2 facing = known ? glm::vec2(known->forward.x, known->forward.z)
                                   : targetIsPlayer ? playerSpawnForward_ : opponentSpawnForward_;
    if (glm::length(facing) > 1e-3f) target.axis = glm::normalize(facing);
    if (const auto& guess = aiTurnState_[static_cast<size_t>(selfId)].guess; guess && !(known && known->inView))
        target.position = *guess;
    return target;
}

bool Application::clearDrive(glm::vec2 from, glm::vec2 to, float clearance) const {
    const glm::vec2 way = to - from;
    const float length = glm::length(way), edge = boundaryHalfExtent_ - 6.0f;
    if (std::abs(to.x) > edge || std::abs(to.y) > edge) return false;
    for (const auto& obstacle : obstacles_) {
        const float t = length > 1e-3f ? glm::clamp(glm::dot(obstacle.center - from, way) / (length * length), 0.0f, 1.0f) : 0.0f;
        // One it is already beside does not stop it driving away.
        const float room = std::min(obstacle.radius + clearance, glm::length(obstacle.center - from) - 0.1f);
        if (glm::length(from + way * t - obstacle.center) < room) return false;
    }
    for (float d = 2.0f; d <= length; d += 2.0f) {
        const glm::vec2 p = from + way * (d / length);
        if (isUnderwater(p.x, p.y)) return false;
    }
    return !isUnderwater(to.x, to.y);
}

void Application::guessWhereTargetWent(const Tank& self, CombatantId selfId) {
    AiTurnState& turn = aiTurnState_[static_cast<size_t>(selfId)];
    const auto& known = sightings_[static_cast<size_t>(selfId)].known();
    if (turn.guess || !aiDifficulty_[static_cast<size_t>(selfId)].searches || (known && known->inView)) return;
    const ArmourHit::Hull me = hullOf(self), last = believedTarget(selfId);
    if (!clearLine(me, last)) return;  // it may well still be there
    // In plain view and empty: somewhere close by that it could have reached and that
    // cannot be seen from here.
    const glm::vec2 left(last.position.x, last.position.z);
    std::uniform_real_distribution<float> turnDist(0.0f, kTwoPi), awayDist(5.0f, 16.0f);
    for (int i = 0; i < 24; ++i) {
        const float angle = turnDist(powerUpRng_), away = awayDist(powerUpRng_);
        const glm::vec2 at = left + away * glm::vec2(std::sin(angle), std::cos(angle));
        if (!clearDrive(left, at, last.radius)) continue;
        ArmourHit::Hull there = last;
        there.position = {at.x, terrain_->heightAt(at.x, at.y), at.y};
        if (clearLine(me, there)) continue;
        turn.guess = there.position;
        return;
    }
}

void Application::beginChoosing(const Tank& self, CombatantId selfId) {
    AiTurnState& turn = aiTurnState_[static_cast<size_t>(selfId)];
    const auto& difficulty = aiDifficulty_[static_cast<size_t>(selfId)];
    guessWhereTargetWent(self, selfId);
    turn.stage = AiTurnState::Stage::Choose;
    turn.candidates.clear();
    turn.judged = 0;
    turn.bestScore = -1e9f;
    turn.bestSpot = -1e9f;
    const glm::vec2 here(self.position().x, self.position().z);
    turn.moveTarget = here;
    turn.via.reset();
    turn.fetching.reset();
    turn.candidates.push_back({here, {}, {}});
    const glm::vec3 believed = believedTarget(selfId).position;
    const glm::vec2 target(believed.x, believed.z);
    // Turning costs fuel as well as driving, and some is worth keeping to get away with.
    const float fuel = matchState_.combatant(selfId).fuelRemaining;
    const float reach = turn.retreating ? std::min(fuel - 2.0f, 14.0f) : fuel - (difficulty.takesCover ? 14.0f : 5.0f);
    const float clearance = self.hullCapsule().radius + 0.6f;
    constexpr int kDirections = 12;
    const std::array<float, 4> rings = turn.retreating ? std::array{4.5f, 7.0f, 10.0f, 14.0f} : std::array{7.0f, 14.0f, 22.0f, 32.0f};
    for (float ring : rings) {
        if (ring > reach) continue;
        for (int i = 0; i < kDirections; ++i) {
            const float angle = kTwoPi * (static_cast<float>(i) + (ring > 10.0f ? 0.5f : 0.0f)) / kDirections;
            const glm::vec2 at = here + ring * glm::vec2(std::sin(angle), std::cos(angle));
            if (glm::length(at - target) >= kNearestToTarget && clearDrive(here, at, clearance)) turn.candidates.push_back({at, {}, {}});
        }
    }
    // Last, so that they are weighed against the best spot. After firing there is only time
    // for one close by, which is well worth it for another shell.
    const float crateReach = turn.retreating ? std::min(fuel - 2.0f, 14.0f) : fuel - 3.0f;
    // Touching one with the nose collects it, so it can be right beside a tree.
    const auto reachable = [&](glm::vec2 from, glm::vec2 crate, float size) {
        const glm::vec2 way = crate - from;
        const float distance = glm::length(way), nose = size * 0.5f + self.hullCapsule().radius;
        return clearDrive(from, distance > nose ? from + way * ((distance - nose) / distance) : from, clearance);
    };
    for (const auto& box : boxes_) {
        const glm::vec2 at(box.position.x, box.position.z), way = at - here;
        const float distance = glm::length(way);
        if (!box.alive || distance > crateReach || glm::length(at - target) < kNearestToTarget) continue;
        if (reachable(here, at, box.size)) {
            turn.candidates.push_back({at, box.powerUp, {}});
            continue;
        }
        if (turn.retreating || distance < 1.0f) continue;
        // Round whatever is in the way, or in from another side: the shortest that is clear.
        const glm::vec2 aside = glm::vec2(-way.y, way.x) / distance;
        std::vector<glm::vec2> ways;
        for (float offset : {5.0f, -5.0f, 9.0f, -9.0f}) ways.push_back(here + way * 0.5f + aside * offset);
        for (int i = 0; i < 8; ++i) {
            const float angle = kTwoPi * static_cast<float>(i) / 8.0f;
            ways.push_back(at + 8.0f * glm::vec2(std::sin(angle), std::cos(angle)));
        }
        std::optional<glm::vec2> best;
        float shortest = crateReach;
        for (const glm::vec2 via : ways) {
            const float drive = glm::length(via - here) + glm::length(at - via);
            if (drive > shortest || !clearDrive(here, via, clearance) || !reachable(via, at, box.size)) continue;
            best = via;
            shortest = drive;
        }
        if (best) turn.candidates.push_back({at, box.powerUp, best});
    }
}

bool Application::keepChoosing(const Tank& self, CombatantId selfId) {
    AiTurnState& turn = aiTurnState_[static_cast<size_t>(selfId)];
    const auto& difficulty = aiDifficulty_[static_cast<size_t>(selfId)];
    const auto& known = sightings_[static_cast<size_t>(selfId)].known();
    const bool inView = known && known->inView;
    const ArmourHit::Hull target = believedTarget(selfId), me = hullOf(self);
    const glm::vec3 muzzle = self.muzzleWorldPosition();
    const glm::vec2 here(me.position.x, me.position.z);
    const float muzzleUp = muzzle.y - terrain_->heightAt(here.x, here.y);
    const float muzzleReach = glm::length(glm::vec2(muzzle.x, muzzle.z) - here);
    const float spread = spreadFor(selfId);
    std::uniform_real_distribution<float> opinion(-difficulty.misjudgement, difficulty.misjudgement);
    // Each takes many simulated shots, so one a frame keeps the picture smooth. Looking for
    // cover takes none, and there are only seconds to reach it.
    const size_t until = turn.retreating ? turn.candidates.size() : std::min(turn.judged + 1, turn.candidates.size());
    while (turn.judged < until) {
        const AiTurnState::Candidate& candidate = turn.candidates[turn.judged++];
        ArmourHit::Hull there = me;
        there.position = {candidate.at.x, terrain_->heightAt(candidate.at.x, candidate.at.y), candidate.at.y};
        OpponentAI::Spot spot;
        spot.drive = candidate.via ? glm::length(*candidate.via - here) + glm::length(candidate.at - *candidate.via)
                                   : glm::length(candidate.at - here);
        spot.targetDistance = glm::length(candidate.at - glm::vec2(target.position.x, target.position.z));
        spot.hidden = !clearLine(target, there);
        float score;
        if (turn.retreating) {
            score = (spot.hidden ? 1.0f : 0.0f) - 0.02f * spot.drive;
            if (candidate.crate == PowerUpType::ExtraShell) score += 1.5f;
            else if (candidate.crate && candidate.crate != PowerUpType::AimAssist) score += 0.5f;
        } else {
            spot.shotDamage = planTacticalShot(candidate.at, there.position.y + muzzleUp, muzzleReach, target, selfId, {}).damage;
            score = OpponentAI::scoreSpot(spot, difficulty, spread, inView) + opinion(powerUpRng_);
            if (candidate.crate)
                score = OpponentAI::scoreCrate(*candidate.crate, score, turn.bestSpot, spot.drive,
                                               matchState_.combatant(selfId).fuelRemaining - spot.drive - 4.0f);
        }
        // Crates are weighed against this alone, or each would borrow the worth of the one before.
        if (!candidate.crate) turn.bestSpot = std::max(turn.bestSpot, score);
        if (score <= turn.bestScore) continue;
        turn.bestScore = score;
        turn.moveTarget = candidate.at;
        turn.via = candidate.via;
        turn.fetching.reset();
        if (candidate.crate) turn.fetching = candidate.at;
    }
    return turn.judged < turn.candidates.size();
}

float Application::spreadFor(CombatantId selfId) const {
    const AiGunnery& gunnery = aiGunnery_[static_cast<size_t>(selfId)];
    constexpr float kSamePlace = 4.0f;
    const bool same = glm::distance(gunnery.firedAt, believedTarget(selfId).position) < kSamePlace;
    return OpponentAI::aimSpread(aiDifficulty_[static_cast<size_t>(selfId)], matchState_.combatant(selfId).accuracyBonus,
                                 same ? gunnery.shots : 0);
}

Tank::Controls Application::driveTowards(const Tank& self, AiTurnState& turn, float deltaTime) {
    Tank::Controls controls;
    // The way was clear when it was chosen, but hulls swing wide and slopes slide. If a
    // second of throttle has not moved it, back off turning for a while and try again.
    constexpr float kStuckSpeed = 0.3f, kStuckSeconds = 1.0f, kBackOffSeconds = 2.0f;
    if (turn.backOffSeconds > 0.0f) {
        turn.backOffSeconds -= deltaTime;
        controls.turn = turn.backOffTurn;
        controls.throttle = -1.0f;
        return controls;
    }
    const glm::vec2 here(self.position().x, self.position().z), next = turn.via.value_or(turn.moveTarget);
    const glm::vec2 way = turn.backwards ? here - next : next - here;
    const float error = std::remainder(yawOf(way) - yawOf({self.forward().x, self.forward().z}), kTwoPi);
    const float speed = self.signedSpeed() * (turn.backwards ? -1.0f : 1.0f);  // the way it means to go
    // Facing the wrong way, it stops and turns on the spot: turning while rolling makes wide
    // arcs, and round a spot close by, circles that never reach it.
    constexpr float kTurnFirst = 0.35f, kRolling = 0.6f, kSlowWithin = 7.0f;
    controls.turn = glm::clamp(3.0f * error, -1.0f, 1.0f);
    float forwards;
    if (std::abs(error) > kTurnFirst) {
        forwards = speed > kRolling ? -1.0f : 0.0f;
        if (forwards < 0.0f) controls.turn = 0.0f;  // both tracks brake
    } else {
        forwards = (1.0f - 0.6f * std::abs(error) / kTurnFirst) * glm::clamp(glm::length(way) / kSlowWithin, 0.35f, 1.0f);
    }
    controls.throttle = turn.backwards ? -forwards : forwards;
    const bool moving = std::abs(self.signedSpeed()) > kStuckSpeed || forwards <= 0.0f;
    turn.stationarySeconds = moving ? 0.0f : turn.stationarySeconds + deltaTime;
    if (turn.stationarySeconds >= kStuckSeconds) {
        turn.stationarySeconds = 0.0f;
        turn.backOffSeconds = kBackOffSeconds;
        turn.backOffTurn = std::uniform_real_distribution<float>(0.0f, 1.0f)(powerUpRng_) < 0.5f ? -1.0f : 1.0f;
    }
    return controls;
}

Tank::Controls Application::stopFacing(const Tank& self, float yaw) {
    Tank::Controls controls;
    constexpr float kRolling = 0.4f, kFacing = 0.08f;
    const float error = std::remainder(yaw - yawOf({self.forward().x, self.forward().z}), kTwoPi);
    if (std::abs(self.signedSpeed()) > kRolling) controls.throttle = self.signedSpeed() > 0.0f ? -1.0f : 1.0f;
    else if (std::abs(error) > kFacing) controls.turn = glm::clamp(3.0f * error, -1.0f, 1.0f);
    return controls;
}

bool Application::planShot(const Tank& self, CombatantId selfId) {
    AiTurnState& turn = aiTurnState_[static_cast<size_t>(selfId)];
    if (turn.partsPlanned == 0) guessWhereTargetWent(self, selfId);
    const glm::vec3 muzzle = self.muzzleWorldPosition();
    const glm::vec2 here(self.position().x, self.position().z);
    const TacticalPlan part = planTacticalShot(here, muzzle.y, glm::length(glm::vec2(muzzle.x, muzzle.z) - here),
                                               believedTarget(selfId), selfId, turn.partsPlanned);
    const bool better = part.score > turn.plan.score || (part.score == turn.plan.score && part.miss < turn.plan.miss);
    if (turn.partsPlanned == 0 || better) turn.plan = part;
    return ++turn.partsPlanned == kPlanParts;
}

void Application::driveTankWithAI(Tank& self, const Tank& other, CombatantId selfId, float deltaTime) {
    if (!matchEnabled_ || !hasOpponent_) return;
    using Stage = AiTurnState::Stage;
    AiTurnState& turn = aiTurnState_[static_cast<size_t>(selfId)];
    if (matchState_.activeCombatant() != selfId || matchState_.isGameOver()) {
        // Still settled on the ground each frame, as a tank driven by hand is.
        self.update(Tank::Controls{}, deltaTime, *terrain_, obstacles_, boundaryHalfExtent_, 0.0f);
        turn = {};
        return;
    }
    const auto& me = matchState_.combatant(selfId);
    const bool myTurn = matchState_.phase() == Phase::Turn;
    // Driving goes on briefly after a shot; see postFireDriveWindow_.
    const bool mayDrive = me.fuelRemaining > 0.0f && (myTurn || postFireDriveWindow_ > 0.0f);
    const glm::vec2 here(self.position().x, self.position().z);
    constexpr int kMostMoves = 3;
    Tank::Controls controls;
    bool aligned = false;

    // Driving over an extra shell on the way to cover gives it another shot to take.
    if (myTurn && turn.retreating) turn = {};
    if (turn.stage == Stage::Begin) beginChoosing(self, selfId);
    if (turn.stage == Stage::Choose && !keepChoosing(self, selfId)) {
        turn.stage = Stage::Drive;
        turn.movementSeconds = turn.stationarySeconds = turn.backOffSeconds = 0.0f;
        ++turn.moves;
        const glm::vec2 way = turn.via.value_or(turn.moveTarget) - here;
        constexpr float kBehind = 2.0f, kFarthestBackwards = 15.0f;
        turn.backwards = glm::length(way) < kFarthestBackwards && !turn.via &&
                         std::abs(std::remainder(yawOf(way) - yawOf({self.forward().x, self.forward().z}), kTwoPi)) > kBehind;
    }
    if (turn.stage == Stage::Drive) {
        turn.movementSeconds += deltaTime;
        constexpr float kArrived = 2.0f, kMaxMovementSeconds = 25.0f, kMaxFacingSeconds = 6.0f;
        if (turn.via && glm::length(*turn.via - here) < kArrived) turn.via.reset();
        // Reaching any part of a crate collects it, and another appears elsewhere.
        const bool collected = turn.fetching && std::none_of(boxes_.begin(), boxes_.end(), [&](const Box& box) {
            return box.alive && glm::distance(glm::vec2(box.position.x, box.position.z), *turn.fetching) < 0.1f; });
        const bool there = collected || (!turn.via && glm::length(turn.moveTarget - here) <= kArrived);
        const ArmourHit::Hull target = believedTarget(selfId);
        // At its spot, turn the front armour to the target: its turn is next.
        const Tank::Controls settling = stopFacing(self, yawOf(glm::vec2(target.position.x, target.position.z) - here));
        if (mayDrive && !there && turn.movementSeconds < kMaxMovementSeconds) {
            controls = driveTowards(self, turn, deltaTime);
        } else if (mayDrive && !(collected && !turn.retreating) && (settling.throttle != 0.0f || settling.turn != 0.0f) &&
                   turn.movementSeconds < kMaxMovementSeconds + kMaxFacingSeconds) {
            controls = settling;
        } else if (turn.retreating) {
            turn.stage = Stage::Done;
        } else {
            turn.stage = Stage::Aim;
            // Fetching a crate leaves it somewhere chosen for the crate, not the shot.
            constexpr float kFuelToMoveAgain = 12.0f;
            if (turn.fetching && me.fuelRemaining >= kFuelToMoveAgain && turn.moves < kMostMoves) turn.stage = Stage::Begin;
        }
    }
    if (turn.stage == Stage::Aim && myTurn) {
        // Aiming while the hull still swings would aim somewhere else by the time it fires.
        constexpr float kMaxAngularSpeedToAim = 0.05f;
        if (turn.partsPlanned < kPlanParts && self.angularSpeed() <= kMaxAngularSpeedToAim && planShot(self, selfId) && !turn.aimSolved) {
            constexpr float kFuelToRelocate = 15.0f;
            if (turn.plan.damage <= 0.0f && me.fuelRemaining >= kFuelToRelocate && turn.moves < kMostMoves) {
                turn.stage = Stage::Begin;  // no shot from here after all
                turn.partsPlanned = 0;
            } else {
                if (!me.armedPowerUp) {
                    for (PowerUpType held : {PowerUpType::IncreasedDamage, PowerUpType::LargerSplash})
                        if (me.powerUps[static_cast<size_t>(held)] > 0) { matchState_.armPowerUp(held); break; }
                }
                // Rolled once a shot, or the gun would never settle.
                const float spread = spreadFor(selfId);
                std::uniform_real_distribution<float> error(-spread, spread);
                turn.yawError = error(powerUpRng_);
                turn.rangeError = 2.0f * error(powerUpRng_);
                turn.replans = 0;
                turn.aimSeconds = 0.0f;
                turn.aimSolved = true;
            }
        }
        if (turn.aimSolved && turn.partsPlanned == kPlanParts) aligned = aimAt(self, believedTarget(selfId), turn, deltaTime, controls);
    }

    const glm::vec3 position = self.position();
    float wadeDepth = 0.0f;
    if (auto level = waterLevelAt(position.x, position.z))
        wadeDepth = std::max(0.0f, *level - terrain_->heightAt(position.x, position.z));
    std::vector<CollisionSystem::CircleObstacle> obstacles = obstacles_;
    obstacles.push_back({{other.position().x, other.position().z}, opponentFootprintRadius_});
    self.update(controls, deltaTime, *terrain_, obstacles, boundaryHalfExtent_, wadeDepth);
    if (turn.stage != Stage::Aim)
        matchState_.spendFuel(MatchState::movementFuelCost(self.signedSpeed(), self.angularSpeed(), deltaTime));
    if (!aligned) return;

    // Fly the shot about to leave the barrel first, without the error put in on purpose:
    // the plan was made before the turret swung. If it now falls well short, plan again.
    constexpr int kMaxReplans = 2;
    if (turn.replans < kMaxReplans) {
        Hulls hulls;
        const size_t selfIndex = static_cast<size_t>(selfId);
        hulls[selfIndex] = hullOf(self);
        hulls[1 - selfIndex] = believedTarget(selfId);
        const glm::vec3 barrel = self.aimDirection();
        const float yaw = yawOf({barrel.x, barrel.z}) - turn.yawError, level = glm::length(glm::vec2(barrel.x, barrel.z));
        const glm::vec3 meant(std::sin(yaw) * level, barrel.y, std::cos(yaw) * level);
        const SimulatedShot check = simulateShot(self.muzzleWorldPosition(), meant * (self.shotSpeed() / (1.0f + 0.5f * turn.rangeError)),
                                                 hulls, selfId, trees_, rocks_);
        if (check.targetDamage - kSelfDamageWeight * check.selfDamage < 0.8f * turn.plan.damage - 0.05f) {
            turn.partsPlanned = 0;
            ++turn.replans;
            return;
        }
    }
    AiGunnery& gunnery = aiGunnery_[static_cast<size_t>(selfId)];
    const glm::vec3 at = believedTarget(selfId).position;
    gunnery.shots = glm::distance(gunnery.firedAt, at) < 4.0f ? gunnery.shots + 1 : 1;
    gunnery.firedAt = at;
    fireProjectile(self, selfId);
    turn.aimSolved = false;
    turn.partsPlanned = 0;
    if (matchState_.combatant(selfId).shellsRemaining > 0) return;  // another shot from here
    turn.retreating = true;
    turn.guess.reset();
    turn.stage = aiDifficulty_[static_cast<size_t>(selfId)].takesCover ? Stage::Begin : Stage::Done;
}

bool Application::aimAt(const Tank& self, const ArmourHit::Hull& target, AiTurnState& turn, float deltaTime,
                        Tank::Controls& controls) const {
    // Worked out afresh every frame from where the barrel is, in the world: the gun pitches
    // with the hull, and either tank may still be sliding to a stop.
    const glm::vec2 at = glm::vec2(target.position.x, target.position.z) + target.axis * turn.plan.aimAlong;
    const glm::vec3 muzzle = self.muzzleWorldPosition(), barrel = self.aimDirection();
    const glm::vec2 toAim = at - glm::vec2(muzzle.x, muzzle.z);
    const float power = OpponentAI::solvePowerForDistance(glm::length(toAim), muzzle.y - target.position.y - turn.plan.aimHeight,
                                                          turn.plan.worldElevation, Projectile::kGravity, Tank::kMinShotSpeed, Tank::kMaxShotSpeed);
    // Range goes with the square of speed.
    const float speed = glm::mix(Tank::kMinShotSpeed, Tank::kMaxShotSpeed, power) * (1.0f + 0.5f * turn.rangeError);
    const float wanted = glm::clamp((speed - Tank::kMinShotSpeed) / (Tank::kMaxShotSpeed - Tank::kMinShotSpeed), 0.0f, 1.0f);

    // Full speed until the last frame, then just as far as it needs, as a stick allows.
    // Against a stop is as close as it gets.
    auto settle = [&](float error, float rate, float closeEnough, bool atTop, bool atBottom, float& control) {
        if (std::abs(error) <= closeEnough || (error > 0.0f && atTop) || (error < 0.0f && atBottom)) return true;
        control = glm::clamp(error / (rate * std::max(deltaTime, 1e-4f)), -1.0f, 1.0f);
        return false;
    };
    // The muzzle swings with the turret, so turning it also changes the bearing from there: by
    // more than the turn itself when the target is nearer than the barrel is long.
    const float reach = glm::length(glm::vec2(muzzle.x - self.position().x, muzzle.z - self.position().z));
    const float yaw = std::remainder(yawOf(toAim) + turn.yawError - yawOf({barrel.x, barrel.z}), kTwoPi) /
                      (1.0f + reach / std::max(0.1f, glm::length(toAim)));
    const float elevation = turn.plan.worldElevation - std::asin(glm::clamp(barrel.y, -1.0f, 1.0f));
    const bool traversed = settle(yaw, self.turretTurnSpeed(), 0.001f, false, false, controls.traverse);
    const bool elevated = settle(elevation, Tank::kGunElevationSpeedRadians, 0.0007f, self.gunElevation() >= Tank::kMaximumGunElevation - 1e-4f,
                                 self.gunElevation() <= Tank::kMinimumGunElevation + 1e-4f, controls.elevate);
    const bool powered = settle(wanted - self.shotPower(), Tank::kShotPowerAdjustSpeed, 0.001f, self.shotPower() >= 1.0f,
                                self.shotPower() <= 0.0f, controls.power);
    // A turn only ends with a shot, so it always fires in the end.
    constexpr float kMostAimingSeconds = 20.0f;
    turn.aimSeconds += deltaTime;
    return (traversed && elevated && powered) || turn.aimSeconds > kMostAimingSeconds;
}

Application::SimulatedShot Application::simulateShot(glm::vec3 muzzle, glm::vec3 velocity, const Hulls& hulls, CombatantId shooter,
                                                     std::span<const TreeInstance> trees, std::span<const RockInstance> rocks) const {
    SimulatedShot result;
    const auto& self = hulls[static_cast<size_t>(shooter)];
    const auto& target = hulls[1 - static_cast<size_t>(shooter)];
    if (!self || !target) return result;
    Projectile shell;
    shell.position = shell.previousPosition = muzzle;
    shell.velocity = velocity;
    while (shell.alive) {
        shell.update(Projectile::kStep);
        if (std::abs(shell.position.x) > boundaryHalfExtent_ || std::abs(shell.position.z) > boundaryHalfExtent_) break;
        auto impact = findShellImpact(shell, hulls, trees, rocks);
        if (!impact) continue;
        result.miss = ArmourHit::distance(*target, {impact->point.x, impact->point.z});
        if (impact->kind != ShellImpact::Kind::Water) {
            result.targetDamage = ArmourHit::assess(*target, impact->point, kSplashRadius, 1.0f).damage;
            result.selfDamage = ArmourHit::assess(*self, impact->point, kSplashRadius, 1.0f).damage;
        }
        break;
    }
    return result;
}

Application::TacticalPlan Application::planTacticalShot(glm::vec2 pivotXZ, float muzzleY, float muzzleReach,
                                                       const ArmourHit::Hull& target, CombatantId selfId, std::optional<int> part) const {
    // Scored as a blend of the exact solve and a step of power/elevation
    // either side (about what control quantization and the muzzle-position
    // prediction below cost), so a shot that only works on a knife edge --
    // a gap in the canopy, a crest the shell barely skims -- loses to a
    // robust one.
    constexpr float kPowerJitter = 0.006f;
    constexpr float kElevationJitter = 0.004f;

    const glm::vec2 targetXZ(target.position.x, target.position.z);
    glm::vec2 toTarget = targetXZ - pivotXZ;
    float targetDistance = glm::length(toTarget);
    glm::vec2 bearing = targetDistance > 1e-4f ? toTarget / targetDistance : glm::vec2(0.0f, 1.0f);
    Hulls hulls;
    const size_t selfIndex = static_cast<size_t>(selfId);
    hulls[selfIndex] = hullOf(selfId == CombatantId::Player ? *tank_ : *opponentTank_);
    hulls[selfIndex]->position = {pivotXZ.x, terrain_->heightAt(pivotXZ.x, pivotXZ.y), pivotXZ.y};
    hulls[selfIndex]->axis = bearing;
    hulls[1 - selfIndex] = target;

    // Only trees/rocks near the firing line can matter -- every candidate
    // flies in (nearly) the same vertical plane toward the target's hull.
    auto nearFiringLine = [&](glm::vec3 p, float radius) {
        glm::vec2 q(p.x, p.z);
        float along = glm::clamp(glm::dot(q - pivotXZ, bearing), 0.0f, targetDistance);
        return glm::length(q - (pivotXZ + bearing * along)) <= radius + 0.5f * target.length() + 2.0f;
    };
    std::vector<TreeInstance> corridorTrees;
    for (const auto& tree : trees_) if (nearFiringLine(tree.position, 1.1f * tree.scale)) corridorTrees.push_back(tree);
    std::vector<RockInstance> corridorRocks;
    for (const auto& rock : rocks_) if (nearFiringLine(rock.position, 0.85f * rock.scale)) corridorRocks.push_back(rock);

    // The gun's travel is hull-relative, so which world elevations are
    // reachable depends on how the hull is pitched along the firing line
    // (it faces the target before firing, so the hull lies along it).
    constexpr float kSlopeProbe = 2.0f;
    glm::vec2 ahead = pivotXZ + bearing * kSlopeProbe, behind = pivotXZ - bearing * kSlopeProbe;
    float hullPitch = std::atan((terrain_->heightAt(ahead.x, ahead.y) - terrain_->heightAt(behind.x, behind.y)) /
                                (2.0f * kSlopeProbe));
    constexpr float kElevationMargin = 0.02f;
    float lowest = Tank::kMinimumGunElevation + hullPitch + kElevationMargin;
    float highest = Tank::kMaximumGunElevation + hullPitch - kElevationMargin;

    // Aim points in the target's own frame: hull centre and the rear half, low on
    // the hull for flat shots and on the deck for plunging ones: one pair to a part. A quick
    // plan (scouting a firing position) only asks "is there a shot at all".
    const float alongOptions[] = {0.0f, -0.3f * target.length()};
    const float heightOptions[] = {0.35f * target.height, target.height};
    const bool quick = !part;
    const int a = part.value_or(0) / 2, h = part.value_or(0) % 2;
    const float step = glm::radians(quick ? 3.0f : 1.5f);

    // With no shot that does damage, the one landing nearest that does not hurt itself.
    TacticalPlan best;
    best.aimHeight = heightOptions[0];
    best.worldElevation = highest;
    glm::vec2 aimXZ = targetXZ + target.axis * alongOptions[a];
    float aimY = target.position.y + heightOptions[h];
    glm::vec2 aimBearing = aimXZ - pivotXZ;
    float aimDistance = glm::length(aimBearing);
    if (aimDistance < 1e-3f) return best;
    aimBearing /= aimDistance;
    // Where the muzzle will be once the turret has swung onto this
    // bearing (height held -- the pre-fire re-check covers the rest).
    glm::vec2 muzzleXZ = pivotXZ + aimBearing * muzzleReach;
    glm::vec3 muzzle(muzzleXZ.x, muzzleY, muzzleXZ.y);
    float horizontal = glm::length(aimXZ - muzzleXZ);
    for (float elevation = lowest; elevation <= highest + 1e-4f; elevation += step) {
        SimulatedShot shot;
        auto scoreAt = [&](float e, float powerOffset) {
            float power = OpponentAI::solvePowerForDistance(horizontal, muzzleY - aimY, e, Projectile::kGravity,
                                                            Tank::kMinShotSpeed, Tank::kMaxShotSpeed);
            float speed = glm::mix(Tank::kMinShotSpeed, Tank::kMaxShotSpeed,
                                   glm::clamp(power + powerOffset, 0.0f, 1.0f));
            glm::vec3 direction(aimBearing.x * std::cos(e), std::sin(e), aimBearing.y * std::cos(e));
            shot = simulateShot(muzzle, direction * speed, hulls, selfId, corridorTrees, corridorRocks);
            return shot.targetDamage - kSelfDamageWeight * shot.selfDamage;
        };
        float centre = scoreAt(elevation, 0.0f);
        if (centre <= 0.0f) {
            if (best.score <= 0.0f && shot.selfDamage <= 0.0f && shot.miss < best.miss) {
                best = {alongOptions[a], heightOptions[h], elevation, 0.0f, 0.0f, shot.miss};
            }
            continue;
        }
        float score = centre;
        if (!quick) {
            score = 0.4f * centre + 0.15f * (scoreAt(elevation, -kPowerJitter) + scoreAt(elevation, kPowerJitter) +
                                             scoreAt(elevation - kElevationJitter, 0.0f) +
                                             scoreAt(elevation + kElevationJitter, 0.0f));
        }
        // Slight preference for flatter (shorter, less wind-up) shots
        // between otherwise equal candidates.
        score -= 0.001f * std::abs(glm::degrees(elevation));
        if (score > best.score) {
            best = {alongOptions[a], heightOptions[h], elevation, centre, score, 0.0f};
        }
    }
    return best;
}

#include "Application.h"

#include "../scene/Mortar.h"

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

Projectile gunShell(glm::vec3 muzzle, float yaw, float elevation) {
    Projectile shell;
    shell.position = shell.previousPosition = muzzle;
    shell.velocity = Tank::kShotSpeed * glm::vec3(std::sin(yaw) * std::cos(elevation), std::sin(elevation), std::cos(yaw) * std::cos(elevation));
    return shell;
}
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
    for (CombatantId id : {CombatantId::Player, CombatantId::Opponent})
        sightings_[static_cast<size_t>(id)].fadeMark(id == matchState_.activeCombatant() && viewReady(id), deltaTime);
    for (CombatantId id : {CombatantId::Player, CombatantId::Opponent})
        if (const auto& known = sightings_[static_cast<size_t>(id)].known(); known && known->inView) forgetALittle(id);
    const auto& watching = sightings_[matchState_.activeCombatant() == CombatantId::Player ? 1 : 0].known();
    if (watching && watching->inView) matchState_.spotted();
}

void Application::forgetALittle(CombatantId id, float most) {
    std::uniform_real_distribution<float> turn(0.0f, kTwoPi), share(0.0f, 1.0f);
    const float angle = turn(powerUpRng_);
    memoryError_[static_cast<size_t>(id)] = most * std::sqrt(share(powerUpRng_)) * glm::vec2(std::sin(angle), std::cos(angle));
}

float Application::rememberedWithin(CombatantId id) const {
    constexpr float kOfDistance = 0.08f, kLeast = 2.0f, kMost = 8.0f;
    const auto& known = sightings_[static_cast<size_t>(id)].known();
    if (!known) return kMost;
    return glm::clamp(kOfDistance * glm::distance(tankOf(id).position(), known->position), kLeast, kMost);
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
    else if (!(known && known->inView)) {
        const glm::vec2 at = glm::vec2(target.position.x, target.position.z) + rememberedWithin(selfId) * memoryError_[static_cast<size_t>(selfId)];
        target.position = {at.x, terrain_->heightAt(at.x, at.y), at.y};
    }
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
        if (tooDeepToDrive(p.x, p.y)) return false;
    }
    return !tooDeepToDrive(to.x, to.y);
}

bool Application::roomAt(glm::vec2 at, float clearance) const {
    return clearDrive(at, at, clearance) && std::none_of(obstacles_.begin(), obstacles_.end(), [&](const auto& obstacle) {
        return glm::length(obstacle.center - at) < obstacle.radius + clearance; });
}

void Application::guessWhereTargetWent(const Tank& self, CombatantId selfId) {
    AiTurnState& turn = aiTurnState_[static_cast<size_t>(selfId)];
    const auto& known = sightings_[static_cast<size_t>(selfId)].known();
    const int hunting = std::max(0, aiGunnery_[static_cast<size_t>(selfId)].quietTurns - kTurnsToHunt + 1);
    if (turn.guess || (known && known->inView) || (hunting == 0 && !aiDifficulty_[static_cast<size_t>(selfId)].searches)) return;
    const ArmourHit::Hull me = hullOf(self), last = believedTarget(selfId);
    if (hunting == 0 && !clearLine(me, last)) return;  // it may well still be there
    // In plain view and empty: somewhere close by that it could have reached and that
    // cannot be seen from here.
    const glm::vec2 left(last.position.x, last.position.z);
    std::uniform_real_distribution<float> turnDist(0.0f, kTwoPi), awayDist(5.0f, 16.0f + 20.0f * static_cast<float>(hunting));
    for (int i = 0; i < 24; ++i) {
        const float angle = turnDist(powerUpRng_), away = awayDist(powerUpRng_);
        const glm::vec2 at = left + away * glm::vec2(std::sin(angle), std::cos(angle));
        if (isUnderwater(at.x, at.y) || (hunting == 0 ? !clearDrive(left, at, last.radius) : !roomAt(at, last.radius))) continue;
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
    turn.bestShot = 0.0f;
    const glm::vec2 here(self.position().x, self.position().z);
    turn.moveTarget = here;
    turn.route.clear();
    turn.fetching.reset();
    turn.candidates.push_back({here, {}, {}});
    const glm::vec3 believed = believedTarget(selfId).position;
    const glm::vec2 target(believed.x, believed.z);
    // Turning costs fuel as well as driving.
    const float fuel = matchState_.combatant(selfId).fuelRemaining;
    const float reach = turn.retreating ? std::min(fuel - 2.0f, 14.0f) : fuel - 5.0f;
    float clearance = self.hullCapsule().radius + 0.6f;
    const float crateReach = turn.retreating ? std::min(fuel - 2.0f, 14.0f) : fuel - 3.0f;
    const auto look = [&] {
        return Routes(here, std::max(reach, crateReach), [&](glm::vec2 from, glm::vec2 to) { return clearDrive(from, to, clearance); },
                      [&](glm::vec2 at) { return roomAt(at, clearance); });
    };
    Routes routes = look();
    if (routes.none()) {  // among trees: squeeze out
        clearance = self.hullCapsule().radius + 0.1f;
        routes = look();
    }
    routes.each(turn.retreating ? 2 : 3, [&](glm::vec2 at, Routes::Route route) {
        // Through a ford, but never stopping in one.
        if (route.length <= reach && glm::length(at - target) >= kNearestToTarget && !isUnderwater(at.x, at.y)) turn.candidates.push_back({at, {}, std::move(route)});
    });
    // Last, so that they are weighed against the best spot. After firing there is only time
    // for one close by, which is well worth it for another shell.
    // Touching one with the nose collects it, so it can be right beside a tree.
    const auto reachable = [&](glm::vec2 from, glm::vec2 crate, float size) {
        const glm::vec2 way = crate - from;
        const float distance = glm::length(way), nose = size * 0.5f + self.hullCapsule().radius;
        return clearDrive(from, distance > nose ? from + way * ((distance - nose) / distance) : from, clearance);
    };
    for (const auto& box : boxes_) {
        const glm::vec2 at(box.position.x, box.position.z);
        if (!box.alive || glm::length(at - here) > crateReach || glm::length(at - target) < kNearestToTarget) continue;
        Routes::Route route;
        if (reachable(here, at, box.size)) route = {{at}, glm::length(at - here)};
        else route = routes.toward(at, 6.0f, [&](glm::vec2 from, glm::vec2 to) { return reachable(from, to, box.size); });
        if (!route.points.empty() && route.length <= crateReach) turn.candidates.push_back({at, box.powerUp, std::move(route)});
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
    std::uniform_real_distribution<float> opinion(-difficulty.misjudgement, difficulty.misjudgement);
    // Each takes many simulated shots, so a few a frame keep the picture smooth without a long
    // wait. Looking for cover takes none, and there are only seconds to reach it.
    constexpr size_t kFramesToThink = 45;
    const size_t some = (turn.candidates.size() + kFramesToThink - 1) / kFramesToThink;
    const size_t until = turn.retreating ? turn.candidates.size() : std::min(turn.judged + some, turn.candidates.size());
    while (turn.judged < until) {
        const AiTurnState::Candidate& candidate = turn.candidates[turn.judged++];
        ArmourHit::Hull there = me;
        there.position = {candidate.at.x, terrain_->heightAt(candidate.at.x, candidate.at.y), candidate.at.y};
        OpponentAI::Spot spot;
        spot.drive = candidate.route.length;
        spot.fuelAfterwards = matchState_.combatant(selfId).fuelRemaining - spot.drive;
        spot.targetDistance = glm::length(candidate.at - glm::vec2(target.position.x, target.position.z));
        spot.hidden = !clearLine(target, there);
        float score;
        if (turn.retreating) {
            score = (spot.hidden ? 1.0f : 0.0f) - 0.02f * spot.drive;
            if (candidate.crate) score += 0.5f;
        } else {
            spot.shotWorth = planTacticalShot(candidate.at, there.position.y + muzzleUp, muzzleReach, target, selfId, {}).score;
            turn.bestShot = std::max(turn.bestShot, spot.shotWorth);
            score = OpponentAI::scoreSpot(spot, difficulty, inView) + opinion(powerUpRng_);
            if (candidate.crate)
                score = OpponentAI::scoreCrate(*candidate.crate, score, turn.bestSpot, spot.drive,
                                               matchState_.combatant(selfId).fuelRemaining - spot.drive - 4.0f);
        }
        // Crates are weighed against this alone, or each would borrow the worth of the one before.
        if (!candidate.crate) turn.bestSpot = std::max(turn.bestSpot, score);
        if (score <= turn.bestScore) continue;
        turn.bestScore = score;
        turn.moveTarget = candidate.at;
        turn.route = candidate.route.points;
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
    const glm::vec2 here(self.position().x, self.position().z), next = turn.route.empty() ? turn.moveTarget : turn.route.front();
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

    if (matchState_.mayResupply(selfId)) {
        const auto& known = sightings_[static_cast<size_t>(selfId)].known();
        matchState_.resupply(OpponentAI::chooseSupply(me.powerUps, matchState_.hasMortar(selfId), known && known->inView));
    }
    AiGunnery& gunnery = aiGunnery_[static_cast<size_t>(selfId)];
    if (turn.stage == Stage::Begin) beginChoosing(self, selfId);
    if (turn.stage == Stage::Choose && !keepChoosing(self, selfId)) {
        // No shot from anywhere, and nobody watching: better to stay hidden and take something
        // useful. Not twice running, or two could sit it out for ever.
        constexpr float kNoShot = 0.1f;
        const auto& known = sightings_[static_cast<size_t>(selfId)].known();
        if (turn.moves == 0 && turn.bestShot < kNoShot && !turn.fetching && !gunnery.held && gunnery.quietTurns < kTurnsToHunt && !(known && known->inView) &&
            matchState_.mayHoldGround()) {
            gunnery.held = true;
            ++gunnery.quietTurns;
            endTurnNow();
            return;
        }
        turn.stage = Stage::Drive;
        turn.movementSeconds = turn.stationarySeconds = turn.backOffSeconds = 0.0f;
        ++turn.moves;
        const glm::vec2 way = (turn.route.empty() ? turn.moveTarget : turn.route.front()) - here;
        constexpr float kBehind = 2.0f, kFarthestBackwards = 15.0f;
        turn.backwards = glm::length(way) < kFarthestBackwards && turn.route.size() <= 1 &&
                         std::abs(std::remainder(yawOf(way) - yawOf({self.forward().x, self.forward().z}), kTwoPi)) > kBehind;
    }
    if (turn.stage == Stage::Drive) {
        turn.movementSeconds += deltaTime;
        constexpr float kArrived = 2.0f, kMaxMovementSeconds = 25.0f, kMaxFacingSeconds = 6.0f;
        // Closer to a corner than to the end, or it would cut it.
        constexpr float kCorner = 1.2f;
        if (turn.route.size() > 1 && glm::length(turn.route.front() - here) < kCorner) turn.route.erase(turn.route.begin());
        // Reaching any part of a crate collects it, and another appears elsewhere.
        const bool collected = turn.fetching && std::none_of(boxes_.begin(), boxes_.end(), [&](const Box& box) {
            return box.alive && glm::distance(glm::vec2(box.position.x, box.position.z), *turn.fetching) < 0.1f; });
        const bool there = collected || (turn.route.size() <= 1 && glm::length(turn.moveTarget - here) <= kArrived);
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
            constexpr float kFuelToRelocate = 10.0f;
            if (turn.plan.damage <= 0.0f && me.fuelRemaining >= kFuelToRelocate && turn.moves < kMostMoves) {
                turn.stage = Stage::Begin;  // no shot from here after all
                turn.partsPlanned = 0;
            } else if (turn.plan.damage <= 0.0f) {
                gunnery.held = false;
                ++gunnery.quietTurns;
                endTurnNow();  // firing at nothing would only say where it is
                return;
            } else {
                for (PowerUpType held : {PowerUpType::IncreasedDamage, PowerUpType::LargerSplash, PowerUpType::ExtraShell}) matchState_.armPowerUp(held);
                // Rolled once a shot, or the gun would never settle.
                const float spread = spreadFor(selfId);
                std::uniform_real_distribution<float> error(-spread, spread);
                turn.yawError = error(powerUpRng_);
                turn.pitchError = 0.5f * error(powerUpRng_);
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
    if (turn.replans < kMaxReplans && !turn.plan.mortar) {
        Hulls hulls;
        const size_t selfIndex = static_cast<size_t>(selfId);
        hulls[selfIndex] = hullOf(self);
        hulls[1 - selfIndex] = believedTarget(selfId);
        const glm::vec3 barrel = self.aimDirection();
        const float yaw = yawOf({barrel.x, barrel.z}) - turn.yawError, pitch = std::asin(glm::clamp(barrel.y, -1.0f, 1.0f)) - turn.pitchError;
        const SimulatedShot check = simulateShot(gunShell(self.muzzleWorldPosition(), yaw, pitch), hulls, selfId, trees_, rocks_);
        if (check.targetDamage - kSelfDamageWeight * check.selfDamage < 0.8f * turn.plan.damage - 0.05f) {
            turn.partsPlanned = 0;
            ++turn.replans;
            return;
        }
    }
    gunnery.held = false;
    gunnery.quietTurns = 0;
    const glm::vec3 at = believedTarget(selfId).position;
    gunnery.shots = glm::distance(gunnery.firedAt, at) < 4.0f ? gunnery.shots + 1 : 1;
    gunnery.firedAt = at;
    std::optional<glm::vec3> mortarAt;
    if (turn.plan.mortar) {
        // The same error as with the gun, but along the ground, where being out in range costs more.
        const glm::vec2 from(self.position().x, self.position().z), way = glm::vec2(at.x, at.z) - from;
        const glm::vec2 to = glm::vec2(at.x, at.z) + glm::vec2(way.y, -way.x) * turn.yawError + way * (2.0f * turn.pitchError);
        mortarAt = glm::vec3(to.x, terrain_->heightAt(to.x, to.y), to.y);
    }
    fireProjectile(self, selfId, mortarAt);
    turn.aimSolved = false;
    turn.partsPlanned = 0;
    if (matchState_.combatant(selfId).shellsRemaining > 0) return;  // another shot from here
    turn.retreating = true;
    turn.guess.reset();
    turn.stage = aiDifficulty_[static_cast<size_t>(selfId)].takesCover ? Stage::Begin : Stage::Done;
}

float Application::traverseTowards(const Tank& tank, glm::vec2 at, float deltaTime) {
    const glm::vec2 way = at - glm::vec2(tank.position().x, tank.position().z);
    if (glm::length(way) < 0.1f) return 0.0f;
    const glm::vec3 barrel = tank.aimDirection();
    const float error = std::remainder(yawOf(way) - yawOf({barrel.x, barrel.z}), kTwoPi);
    return glm::clamp(error / (tank.turretTurnSpeed() * std::max(deltaTime, 1e-4f)), -1.0f, 1.0f);
}

bool Application::aimAt(const Tank& self, const ArmourHit::Hull& target, AiTurnState& turn, float deltaTime,
                        Tank::Controls& controls) const {
    // Worked out afresh every frame from where the barrel is, in the world: the gun pitches
    // with the hull, and either tank may still be sliding to a stop.
    if (turn.plan.mortar) {
        // The mortar is on the turret, which faces the way it is to fire.
        constexpr float kLayingSeconds = 1.2f, kMostSeconds = 10.0f;
        turn.aimSeconds += deltaTime;
        controls.traverse = traverseTowards(self, {target.position.x, target.position.z}, deltaTime);
        return turn.aimSeconds > kMostSeconds || (turn.aimSeconds > kLayingSeconds && std::abs(controls.traverse) < 1.0f);
    }
    const glm::vec2 at = glm::vec2(target.position.x, target.position.z) + target.axis * turn.plan.aimAlong;
    const glm::vec3 muzzle = self.muzzleWorldPosition(), barrel = self.aimDirection();
    const glm::vec2 toAim = at - glm::vec2(muzzle.x, muzzle.z);
    const float level = OpponentAI::elevationFor(glm::length(toAim), target.position.y + turn.plan.aimHeight - muzzle.y,
                                                 Projectile::kGravity, Tank::kShotSpeed).value_or(0.0f);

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
    const float elevation = level + turn.pitchError - std::asin(glm::clamp(barrel.y, -1.0f, 1.0f));
    const bool traversed = settle(yaw, self.turretTurnSpeed(), 0.001f, false, false, controls.traverse);
    const bool elevated = settle(elevation, Tank::kGunElevationSpeedRadians, 0.0007f, self.gunElevation() >= Tank::kMaximumGunElevation - 1e-4f,
                                 self.gunElevation() <= Tank::kMinimumGunElevation + 1e-4f, controls.elevate);
    // A turn only ends with a shot, so it always fires in the end.
    constexpr float kMostAimingSeconds = 20.0f;
    turn.aimSeconds += deltaTime;
    return (traversed && elevated) || turn.aimSeconds > kMostAimingSeconds;
}

Application::SimulatedShot Application::simulateShot(Projectile shell, const Hulls& hulls, CombatantId shooter,
                                                     std::span<const TreeInstance> trees, std::span<const RockInstance> rocks) const {
    SimulatedShot result;
    const auto& self = hulls[static_cast<size_t>(shooter)];
    const auto& target = hulls[1 - static_cast<size_t>(shooter)];
    if (!self || !target) return result;
    while (shell.alive) {
        shell.update(Projectile::kStep);
        if (std::abs(shell.position.x) > boundaryHalfExtent_ || std::abs(shell.position.z) > boundaryHalfExtent_) break;
        auto impact = findShellImpact(shell, hulls, trees, rocks);
        if (!impact) continue;
        result.miss = ArmourHit::distance(*target, {impact->point.x, impact->point.z});
        if (impact->kind != ShellImpact::Kind::Water) {
            result.targetDamage = hitBy(shell, *target, impact->point, 1.0f, 1.0f).damage;
            result.selfDamage = hitBy(shell, *self, impact->point, 1.0f, 1.0f).damage;
        }
        break;
    }
    return result;
}

Application::TacticalPlan Application::planTacticalShot(glm::vec2 pivotXZ, float muzzleY, float muzzleReach,
                                                       const ArmourHit::Hull& target, CombatantId selfId, std::optional<int> part) const {
    // Scored as a blend of the exact aim and a little either side, so a shot that only works on
    // a knife edge (a gap in the canopy, a crest the shell barely skims) loses to a robust one.
    constexpr float kJitter = 0.004f;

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

    const float spread = spreadFor(selfId);
    const auto& known = sightings_[selfIndex].known();
    // Out of sight, it may well have moved since.
    const float sure = known && known->inView ? 1.0f : 0.6f;
    const bool quick = !part;
    TacticalPlan best;

    // The gun's travel is hull-relative, so which world elevations are
    // reachable depends on how the hull is pitched along the firing line
    // (it faces the target before firing, so the hull lies along it).
    constexpr float kSlopeProbe = 2.0f;
    glm::vec2 ahead = pivotXZ + bearing * kSlopeProbe, behind = pivotXZ - bearing * kSlopeProbe;
    float hullPitch = std::atan((terrain_->heightAt(ahead.x, ahead.y) - terrain_->heightAt(behind.x, behind.y)) /
                                (2.0f * kSlopeProbe));
    constexpr float kElevationMargin = 0.02f;
    const float lowest = Tank::kMinimumGunElevation + hullPitch + kElevationMargin;
    const float highest = Tank::kMaximumGunElevation + hullPitch - kElevationMargin;

    // Aim points in the target's own frame: the middle and the rear half, each low on the hull
    // and at the turret, which may be all that shows over a crest. Then the mortar.
    constexpr int kGunAims = 4;
    static_assert(kPlanParts == kGunAims + 1);
    for (int aim = part.value_or(0); aim < kGunAims; aim += quick ? 1 : kPlanParts) {
        if (quick && aim >= 2) break;
        TacticalPlan plan;
        plan.aimAlong = aim / 2 == 0 ? 0.0f : -0.3f * target.length();
        plan.aimHeight = (aim % 2 == 0 ? 0.35f : 0.8f) * target.height;
        const glm::vec2 aimXZ = targetXZ + target.axis * plan.aimAlong, way = aimXZ - pivotXZ;
        const float distance = glm::length(way);
        if (distance < 1e-3f) continue;
        // Where the muzzle will be once the turret has swung onto this
        // bearing (height held -- the pre-fire re-check covers the rest).
        const glm::vec2 muzzleXZ = pivotXZ + way / distance * muzzleReach;
        const auto elevation = OpponentAI::elevationFor(glm::length(aimXZ - muzzleXZ), target.position.y + plan.aimHeight - muzzleY,
                                                        Projectile::kGravity, Tank::kShotSpeed);
        if (!elevation || *elevation < lowest || *elevation > highest) continue;
        SimulatedShot shot;
        auto scoreAt = [&](float up, float across) {
            shot = simulateShot(gunShell({muzzleXZ.x, muzzleY, muzzleXZ.y}, yawOf(way) + across, *elevation + up), hulls, selfId,
                                corridorTrees, corridorRocks);
            return shot.targetDamage - kSelfDamageWeight * shot.selfDamage;
        };
        const float centre = scoreAt(0.0f, 0.0f);
        plan.miss = shot.miss;
        if (centre > 0.0f) {
            plan.damage = centre;
            plan.score = centre;
            if (!quick) plan.score = 0.4f * centre + 0.15f * (scoreAt(kJitter, 0) + scoreAt(-kJitter, 0) + scoreAt(0, kJitter) + scoreAt(0, -kJitter));
            plan.score = sure * OpponentAI::gunWorth(plan.score, spread, distance);
        } else if (shot.selfDamage > 0.0f) {
            continue;
        }
        if (plan.score > best.score || (plan.score == best.score && plan.miss < best.miss)) best = plan;
    }
    if ((quick || *part == kGunAims) && matchState_.hasMortar(selfId) && targetDistance >= Mortar::kNearest) {
        TacticalPlan plan;
        plan.mortar = true;
        const glm::vec3 from = hulls[selfIndex]->position + glm::vec3(0, hulls[selfIndex]->height + 0.6f, 0);
        const SimulatedShot shot = simulateShot(Mortar::launch(from, target.position), hulls, selfId, corridorTrees, corridorRocks);
        plan.damage = shot.targetDamage;
        plan.miss = shot.miss;
        const float scatter = Mortar::scatter(targetDistance, matchState_.combatant(selfId).accuracyBonus);
        // One it can see it would sooner shoot at.
        const float reluctance = known && known->inView ? 0.6f : 1.0f;
        plan.score = reluctance * sure * OpponentAI::mortarWorth(shot.targetDamage, spread, scatter, targetDistance);
        if (plan.score > best.score || (plan.score == best.score && plan.miss < best.miss)) best = plan;
    }
    return best;
}

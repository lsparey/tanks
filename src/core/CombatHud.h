#pragma once

#include <optional>
#include <span>
#include <string_view>
#include <glm/glm.hpp>
#include "InputDevice.h"
#include "../render/HudGeometry.h"
#include "../scene/Box.h"
#include "../scene/Sighting.h"

namespace CombatHud {
struct State {
    glm::vec3 position{0}, forward{0,0,1}, aimDirection{0,0,1};
    glm::vec4 aimClip{0,0,0,1};
    float speed = 0, turretYaw = 0, gunElevation = 0;
    float boundaryHalfExtent = 1, fps = 0, gpuMs = 0;
    std::span<const Box> targets;
    std::optional<Sighting::Known> opponent;  // on the map: solid in view, an outline where last seen
    // The action bar, in order: what can be turned on or off, each with its own key, then
    // what applies by itself. One with a count of 0 keeps its place, dimmed.
    struct Item { PowerUpType type; int count = 0; bool active = false, passive = false; };
    std::span<const Item> items;
    // A power-up just collected, which the scene shows floating: where its name goes on
    // screen, and whether it is far enough out of its crate to have one.
    struct Pickup { PowerUpType type; glm::vec4 clip; bool named; };
    std::optional<Pickup> pickup;
    std::string_view camera;  // named only when it is not one of the two driving views
    // Gunner's sight, drawn around aimClip only while the player is
    // actually looking down the gun (GUN AIM camera, no away view) --
    // otherwise no reticle at all. rangeMeters is the laser rangefinder's
    // return along the bore (negative: nothing within range), with
    // rangeOnTarget set when it's the opponent's hull. focalLength is the
    // projection's [1][1] (1/tan(fovY/2)), which sizes the mil scale.
    bool gunSight = false;
    float rangeMeters = -1.0f;
    bool rangeOnTarget = false;
    float focalLength = 0.0f;
    float gunLowest = -.17f, gunHighest = .35f;  // the ends of the elevation scale
    // Looking down to choose where the mortar lands: somewhere inside the first ring, with its
    // blast reaching as far as the second. Each goes round the ground, in clip space.
    struct MortarSight {
        glm::vec3 at{0};
        glm::vec4 clip{0,0,0,1};
        std::span<const glm::vec4> scatterRing, blastRing;
        float distance = 0, seconds = 0, scatter = 0;
        bool tooClose = false;
        std::optional<glm::vec4> lastSeen;  // the opponent, when out of view
    };
    std::optional<MortarSight> mortar;
    InputDevice device = InputDevice::Keyboard;  // whose buttons the hints name
    bool help = false, diagnostics = false, treeLod = true, reflectionRays = true;

    // Per-combatant match stats -- plain data, not typed on MatchState's own
    // CombatantState, so that
    // CombatHud stays a dumb renderer with no MatchState dependency.
    struct CombatantHud {
        bool alive = true;
        float health = 3.0f, healthMax = 3.0f;
        float fuelRemaining = 20.0f, fuelCapacity = 20.0f;
        int shellsRemaining = 1, shellsPerTurn = 1;
    };
    bool matchActive = false;      // hides the whole turn/combat panel outside --match
    bool opponentPresent = false;  // guards the opponent panel independent of matchActive
    CombatantHud playerCombat, opponentCombat;
    // Pre-formatted by the caller (e.g. "YOUR TURN", "OPPONENT'S TURN",
    // "SHELL IN FLIGHT", "YOU WIN"), for the same reason.
    std::string_view turnLabel;
    std::string_view playerName = "YOU", opponentName = "OPPONENT";
    // Between two players' turns: whose is next. Nothing else is drawn, and the whole window
    // is covered, so neither sees where the other is. hitText and scoreText go on it.
    std::string_view curtain;
    // The turn can be ended early: whether that would hold ground, or being seen
    // is what stops it, and how much of the hold is done.
    struct EndTurn { bool holdsGround = false, spotted = false; float progress = 0; };
    std::optional<EndTurn> endTurn;
    std::optional<int> supplyFocus;  // choosing a power-up after holding ground: the one marked
    bool mustFire = false;  // no fuel left, and the turn lasts until every shell is fired

    // Big center-screen banner, distinct from the small persistent
    // turnLabel chip above -- shown briefly at the start of a match/after
    // a restart, or persistently once the match ends. Mutually exclusive
    // in practice (Application never sets both). The captions themselves
    // ("MATCH START", "PRESS N TO RESTART") are hardcoded in CombatHud,
    // same precedent as "H CONTROLS" -- only the winner
    // announcement is caller-supplied text, reusing turnLabel's own value.
    bool showMatchStartBanner = false;
    bool showMatchOverBanner = false;
    std::string_view matchOverText;
    std::string_view scoreText;  // under either banner, e.g. "MEDIUM: 4 WON, 2 LOST"

    // The latest hit on either tank, for a few seconds, e.g. "OPPONENT: REAR HIT  -50%".
    std::string_view hitText;
    bool hitOnPlayer = false, tracksHit = false;
};

// Full-area map seen from above: -Z is north and +X east, which puts the sun in
// the south. Facing north, east must be on the right as Camera sees it, or the
// map is a mirror image. Coordinates outside the boundary clamp to the border.
glm::vec2 mapPosition(glm::vec3 position, float boundaryHalfExtent);
// Unit direction on the map, x right and y down.
glm::vec2 mapDirection(glm::vec3 direction);
// Compass bearing: 0 north, growing clockwise.
float headingDegrees(glm::vec3 direction);
void draw(HudGeometry& hud, glm::vec2 viewportPixels, const State& state);
}

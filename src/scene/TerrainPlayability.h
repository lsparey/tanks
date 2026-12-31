#pragma once

#include <functional>
#include <optional>
#include <random>
#include <span>
#include <utility>
#include "TerrainWater.h"
#include "CollisionSystem.h"

namespace TerrainPlayability {
inline constexpr uint32_t kVersion = 1;
struct Settings {
    // Current authored hull dimensions; runtime integration must supply the
    // loaded model's bounds if another model is selected. Handling is unchanged.
    float hullWidth = 2.222f, hullLength = 4.48f, clearance = .25f;
    float boundaryInsetFraction = .1f; // matches the current wall of light
    float maximumSlopeDegrees = 30, spawnSlopeDegrees = 12;
    double minimumConnectedArea = 400, minimumRouteSpan = 30;
    // Water no deeper than this may be driven through but not started in. Zero
    // keeps routes dry.
    float fordDepth = 0;
};
// SpawnSteep also marks a ford: a way through, but no place to start.
enum Flag : uint8_t { Water = 1, Steep = 2, SpawnSteep = 4, Obstacle = 8, Boundary = 16 };
inline constexpr uint8_t kRouteBlocked = Water | Steep | Obstacle | Boundary;
enum class Status { Ready, NoTraversableRegion, InsufficientArea, NoDrySpawn, InsufficientRouteSpan };
const char* statusName(Status);
struct Component {
    uint32_t first = 0, cells = 0;
    double area = 0; // area available to tank centres, after footprint exclusion
};
struct Spawn {
    uint32_t cell = 0, component = 0;
    glm::vec3 position{0};
    glm::vec2 forward{0, 1};
};
struct Result {
    int resolution = 0; // one navigation cell per playable terrain quad
    double footprintRadius = 0, boundaryHalfExtent = 0;
    std::vector<uint8_t> terrainFlags, flags; // raw quads, then expanded whole-cell footprint
    std::vector<int32_t> component; // -1 for unsafe cells
    std::vector<Component> components;
    std::optional<Spawn> spawn;
    std::vector<uint32_t> route; // cell centres, spawn first; four-neighbour path
    double routeLength = 0, routeSpan = 0;
    Status status = Status::NoTraversableRegion;
    double elapsedMs = 0;
    size_t workingBytes = 0; // temporary vector capacities, excluding the result
    size_t payloadBytes() const;
};

// Read-only conservative analysis of any ground surface's own FINAL shape.
// Every accepted whole navigation cell, expanded by the tank's rotational
// envelope, is dry (per triangleHasWater), within the boundary, slope-safe
// and clear of supplied obstacle circles. Adjacent accepted cells give a
// continuous swept corridor. No terrain grading, hidden fallback,
// regeneration loop or scenery placement. Generalized over any water test
// so terrain presets without a TerrainWater::Surface (see the overload
// below) can still be analyzed -- e.g. legacy terrain's own bare heightmap
// plus HeightmapFlood as its water test.
Result analyze(const TerrainSurface& ground, const std::function<bool(uint32_t triangle)>& triangleHasWater,
               const Settings& = {}, std::span<const CollisionSystem::CircleObstacle> obstacles = {},
               const std::function<bool(uint32_t triangle)>& triangleIsFord = {});

// Convenience overload for the combined-water (drained-valley) pipeline;
// forwards to the overload above using water's own triangleHasWater, and its
// depth where Settings::fordDepth allows fords.
Result analyze(const TerrainWater::Surface& water, const Settings& = {},
               std::span<const CollisionSystem::CircleObstacle> obstacles = {});
void validate(const Settings&);

// Derives a second combatant's spawn from an already-Ready result's route:
// the route's far end is already guaranteed connected, dry, flat-enough and
// >= Settings::minimumRouteSpan from the primary spawn (see routeSpan), but
// kRouteBlocked doesn't exclude SpawnSteep the way the primary spawn
// candidate's flags==0 check does, so it isn't automatically spawn-safe.
// Walks the route backward from its far end to the first fully-clear
// (flags==0) cell distinct from the primary spawn. Returns nullopt only if
// no such cell exists. Throws if `result` isn't an accepted route (the same
// precondition Reservation's constructor enforces).
std::optional<Spawn> secondarySpawn(const Result& result, const TerrainSurface& ground);

// Picks two spawns uniformly at random from the accepted result's component
// (among its fully-clear, i.e. flags==0, cells), at least `minimumSeparation`
// apart -- unlike analyze()'s own single deterministic centroid-nearest
// candidate and secondarySpawn()'s single deterministic route-far-end
// candidate, both always the same for a given terrain shape, this is for
// callers that want spawn placement to vary between matches on the same
// terrain. Each returned Spawn faces the other. Bounded random sampling
// (maxAttempts pairs), not exhaustive over all pairs, so this can return
// nullopt even when a valid pair technically exists but wasn't hit within
// the attempt budget -- fine for its purpose (spawn variety, not a hard
// guarantee); callers should fall back to analyze()'s own spawn +
// secondarySpawn() in that case, both unaffected by this function. Also
// nullopt if `result` isn't an accepted route or its component has fewer
// than two clear cells.
std::optional<std::pair<Spawn, Spawn>> randomSpawnPair(const Result& result, const TerrainSurface& ground,
                                                        std::mt19937& rng, double minimumSeparation,
                                                        int maxAttempts = 200);
} // namespace TerrainPlayability

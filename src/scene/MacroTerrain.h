#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

#include <glm/glm.hpp>

#include "HeightmapGenerator.h"

namespace MacroTerrain {

// Mixed selects a family per seed; the original Valley recipe stays available
// unchanged for comparison. These describe geometry, not climate or biomes.
enum class Landform { Valley, Hills, Ridges, Plain, Basin, Mixed };
const char* landformName(Landform);
Landform parseLandform(std::string_view);
Landform resolveLandform(Landform, uint32_t seed);
inline constexpr uint32_t kLandformVersion = 1;

struct Settings {
    // All lengths are world units, independent of sampling resolution.
    float relief = 12.0f;
    float valleyWidth = 32.0f;
    float featureScale = 64.0f;
    float soilDepth = 0.9f;
    float apronWidth = 12.0f; // rounded UP to a whole number of sample intervals
    Landform landform = Landform::Valley;
    float warpStrength = 18.0f; // world units; new families only, zero disables
    float drainageBend = 0; // world units; shorter bends in the terrain guiding waterways
    // Shape the land around a river that crosses the whole map (see River).
    // A basin keeps its lake instead.
    bool river = false;
    float riverDepth = .82f; // in its pools; the fords between are far shallower
};

// A level lowland river, from beyond one edge of the map to beyond the other,
// so it has no visible start or end. Its line depends only on the seed and the
// landform, never on the grid. The land is graded to it before erosion; carve()
// then restores its bed and banks on the finished ground.
class River {
public:
    struct Place {
        float along = 0, distance = 0; // of the nearest point of the stream, and from it
        float half = 0;                // half the width of the water there
        float straight = 0;            // how far along its general line, which unlike the nearest
                                       // point cannot jump on the inside of a bend
    };
    float level() const { return level_; }
    // Exact within kReach of the stream, and at least kReach beyond that.
    static constexpr float kReach = 72;
    Place at(glm::vec2 position) const;
    // Depth in the middle, at this distance along.
    float depth(float along) const;
    // The highest and lowest the ground may stand here.
    float ceiling(const Place&) const;
    // How far that is above the water, this far from its edge.
    static float bank(float past);
    float floor(const Place&) const;
    // The land graded to the river: its long fall taken out and a valley opened.
    float graded(float height, const Place&) const;

private:
    friend std::optional<River> river(uint32_t seed, const Settings&, float worldSize);
    static constexpr float kStep = 2, kLength = 700;
    float table(const std::vector<float>&, float along) const;
    glm::vec2 along_{1, 0}, across_{0, 1};
    std::vector<float> centre_, fall_; // every kStep from -kLength
    float level_ = 0, deepest_ = 0;
    glm::vec2 phase_{0};
};

enum OpenFace : uint8_t { NegativeX = 1, PositiveX = 2, NegativeZ = 4, PositiveZ = 8 };

// Mutable generation domain, including apron. Keep this whole domain through
// erosion and drainage; crop only the final render/contact surface. Vertex
// fields use z * heightmap.resolution + x. Bedrock is top elevation (not depth),
// soil is thickness, and height = bedrock + soil, all in world units.
struct Fields {
    HeightmapGenerator::Heightmap heightmap;
    int playableResolution = 0;
    float playableWorldSize = 0;
    int apronCells = 0;
    float spacing = 0;
    std::vector<float> bedrock;
    std::vector<float> soil;
    std::vector<float> erodibility; // dimensionless [0,1]; larger = less resistant
    // Outward-facing boundary flags only; all exterior faces are open.
    // No interior drain, edge wall, forced water level or carved outlet.
    // The solver must account for water/solid exports across these faces.
    std::vector<uint8_t> openFaces;

    HeightmapGenerator::Heightmap crop() const;
    size_t payloadBytes() const;
};

Fields generate(int playableResolution, float worldSize, uint32_t seed, const Settings& settings);

// The river of this map, if its settings and landform give it one. worldSize is
// the playable size, which decides where the river leaves the map.
std::optional<River> river(uint32_t seed, const Settings& settings, float worldSize);

// Cuts the bed and firms the banks on finished ground, at any resolution. A sill
// across each end of the domain, out in the apron, holds the water level, so
// drainage finds one long lake from edge to edge.
void carve(Fields& fields, const River& river);

} // namespace MacroTerrain

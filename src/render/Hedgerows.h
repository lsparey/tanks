#pragma once

#include <cstdint>
#include <functional>
#include <vector>

#include <glm/glm.hpp>

#include "Countryside.h"

// The field hedge inside the map: just one, since a whole pattern of fields looks
// out of place with nothing else man-made there. It follows a boundary that
// Countryside lays out, so it carries on past the edge.
//
// A hedge is a row of pieces (PlantGeometry::hedge). It is not solid: tanks and
// shells go through, and a tank leaves the pieces it drives over flattened.
namespace Hedgerows {
constexpr float kSpacing = 1.5f;     // between pieces, which are a little longer
constexpr float kHalfWidth = 0.55f;  // of a piece, at its foot

struct Piece {
    glm::vec3 position{0.0f};     // on the ground
    glm::vec3 along{1, 0, 0};     // a unit step along the hedge, following the slope
    float height = 1.0f;
    float turned = 1.0f;          // 1 or -1, so that neighbours differ
    int meshVariant = 0;
    int lod = 0;                  // level of detail last drawn, for hysteresis
    float crushed = 0.0f;         // 0 standing, 1 flat
    bool crushing = false;        // a tank has been over it, and it is going down

    glm::mat4 worldMatrix() const;
};

// Where the hedge stands: the longest there is room for. free(p) is false where something else is in the way,
// or where nothing should grow. Short leftovers between obstacles are dropped.
// joins are the places it could carry on to outside the map.
std::vector<Piece> plan(uint32_t seed, float halfMap, const std::function<float(glm::vec2)>& heightAt,
                        const std::function<bool(glm::vec2)>& free,
                        const std::vector<Countryside::Land::Join>& joins = {});

// Flattens what a tank stands on. forward is level and of unit length.
void drive(std::vector<Piece>& hedges, glm::vec2 center, glm::vec2 forward, float halfWidth, float halfLength);
void update(std::vector<Piece>& hedges, float deltaTime);
}  // namespace Hedgerows

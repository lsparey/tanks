#pragma once

#include <cstdint>
#include <functional>
#include <span>
#include <vector>

#include <glm/glm.hpp>

#include "Mesh.h"

// What is left of one old dry stone wall: a short length on a field boundary not far
// from the hedge (see Hedgerows), fallen in at its ends and in one place between. It stops
// a shell once, and a tank's hull behind it is covered. A length that is hit or driven over
// falls into rubble, so nothing is ever shut in by it.
namespace StoneWall {
constexpr float kLength = 1.5f, kHeight = 0.86f, kHalfWidth = 0.27f;  // of a piece; kHeight with its coping

// Whole, whole, broken down in the middle, falling away towards +x and -x, then rubble.
enum Variant { kWhole = 0, kBroken = 2, kFallsAhead = 3, kFallsBehind = 4, kRubble = 5 };
constexpr int kVariants = 7;
constexpr int kLodCount = 3, kProxyLod = 3;  // the proxy, for rays, stays inside the others
// Vertex colours and texture coordinates as RockGeometry's.
Mesh::Geometry piece(int variant, int lod);

struct Piece {
    glm::vec3 position{0.0f};  // on the ground
    glm::vec3 along{1, 0, 0};  // level length 1, following the slope
    int meshVariant = 0;
    int lod = 0;  // last drawn, for hysteresis
    bool fallen = false;

    int drawn() const { return fallen && meshVariant < kRubble ? kRubble + meshVariant % 2 : meshVariant; }
    bool standing() const { return drawn() < kRubble; }
    glm::mat4 worldMatrix() const;
    // Whether what still stands is in the way, and how far along from 0 to 1.
    bool blocks(glm::vec3 from, glm::vec3 to, float* t = nullptr) const;
};

// free(p) is false where something else is, or where no wall would be built. hedge: where its pieces stand.
std::vector<Piece> plan(uint32_t seed, float halfMap, const std::function<float(glm::vec2)>& heightAt,
                        const std::function<bool(glm::vec2)>& free, std::span<const glm::vec2> hedge);

// Knocks down what a tank stands on, or what is within reach of a blast. Returns the pieces that fell.
// forward is level and of unit length.
std::vector<size_t> drive(std::vector<Piece>& wall, glm::vec2 center, glm::vec2 forward, float halfWidth, float halfLength);
std::vector<size_t> blast(std::vector<Piece>& wall, glm::vec3 point, float reach);
}  // namespace StoneWall

#pragma once

#include <cstdint>
#include <functional>
#include <vector>

#include <glm/glm.hpp>

// Where something solid could stop the sun's light, or lies close enough to
// darken what it touches. basic.frag traces a ray for each of those, and over most
// open ground none can hit anything: this map, made once while loading, lets it
// leave them out. It may only err towards tracing; a place wrongly left out would
// lose its shadow. Tanks, crates and shells move, so they are not in it.
class SolidReach {
public:
    static constexpr int kSide = 512;
    // Metres; wider than the terrain, whose hills shade the land beyond it.
    // Keep in step with basic.frag.
    static constexpr float kWidth = 256.0f;
    static constexpr float kContact = 0.35f;  // basic.frag's kAORadius

    // ground: terrain height, asked only within halfMap of the centre.
    // toSun: direction to the sun. sunRadius: half the angle it fills, in radians.
    SolidReach(float halfMap, const std::function<float(float x, float z)>& ground, glm::vec3 toSun, float sunRadius = 0.006f);

    // An upright solid that reaches from the ground to `top`.
    void addSolid(glm::vec2 centre, float radius, float top);
    void addTriangle(glm::vec3 a, glm::vec3 b, glm::vec3 c);
    // Something whose shadow is drawn by other means, such as a trunk.
    void addContact(glm::vec2 centre, float radius);

    // RGBA rows along x: red where the sun may be blocked, green near a solid.
    std::vector<uint8_t> pixels() const;

private:
    static constexpr float kCell = kWidth / kSide;
    static float centre(int cell) { return (float(cell) + 0.5f) * kCell - 0.5f * kWidth; }
    template <class Visit> static void cellsNear(glm::vec2 low, glm::vec2 high, Visit&& visit);

    float penumbra(float height) const;

    glm::vec3 toSun_;
    float sunRadius_;
    std::vector<float> ground_, top_;  // far below everything where there is none
    std::vector<uint8_t> contact_;
    float lowest_, highest_;
};

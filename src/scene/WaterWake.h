#pragma once

#include <array>
#include <cmath>

#include <glm/glm.hpp>

// The path a tank has taken through water, for basic.frag to draw its wake along:
// a bow wave, two arms spreading from it, and the churned strip between them. The
// arms open out with the age of each point, so they make a V when the tank drives
// straight and curve with it when it turns.
class WaterWake {
public:
    static constexpr size_t kPoints = 12;
    static constexpr float kSpacing = 1.0f, kLife = 5.0f;
    struct Point {
        glm::vec2 position{0};
        float age = 0, strength = 0; // strength 0: dry, or never used
    };

    // bow: where the front of the tank meets the water. strength: 0 still or dry, 1 at speed.
    void update(float dt, glm::vec2 bow, float strength) {
        for (Point& p : points_) p.age += dt;
        // It dies away with the tank's speed, rather than stopping dead.
        const float eased = points_[0].strength + (strength - points_[0].strength) * (1 - std::exp(-5 * dt));
        // After a jump, such as a new match, there is no path to join up.
        if (glm::distance(points_[0].position, bow) > 4 * kSpacing) points_.fill({bow, 0, 0});
        if (glm::distance(points_[1].position, bow) >= kSpacing) {
            for (size_t i = kPoints - 1; i > 0; --i) points_[i] = points_[i - 1];
            points_[1] = {bow, 0, eased};
        }
        points_[0] = {bow, 0, eased < 0.01f ? 0.0f : eased};
    }
    // xy: position, z: age, w: strength now.
    std::array<glm::vec4, kPoints> packed() const {
        std::array<glm::vec4, kPoints> out;
        for (size_t i = 0; i < kPoints; ++i) {
            const Point& p = points_[i];
            const float fade = (1 - glm::smoothstep(0.5f, 1.0f, p.age / kLife)) * (1 - glm::smoothstep(0.6f, 1.0f, float(i) / float(kPoints - 1)));
            out[i] = {p.position, p.age, p.strength * fade};
        }
        return out;
    }
    // xy: centre, z: radius the wake stays inside, 0 when there is none.
    glm::vec4 bounds(float halfWidth) const {
        glm::vec2 low(1e9f), high(-1e9f);
        for (const glm::vec4& p : packed()) {
            if (p.w <= 0) continue;
            low = glm::min(low, glm::vec2(p));
            high = glm::max(high, glm::vec2(p));
        }
        if (low.x > high.x) return glm::vec4(0);
        return {(low + high) * 0.5f, glm::distance(low, high) * 0.5f + halfWidth + 6.0f, halfWidth};
    }

private:
    std::array<Point, kPoints> points_{};
};

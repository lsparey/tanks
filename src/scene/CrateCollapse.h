#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <random>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

// A crate coming apart when a tank drives into it. The side it hits is pushed in,
// the other three fall outwards from their bottom edges, and the lid drops between
// them. Each is three planks that part as they land. They lie flat for a while,
// then sink away. Shot crates explode instead.
struct CrateCollapse {
    static constexpr int kPanels = 5, kRows = 3;
    static constexpr float kThickness = 0.05f, kLying = 8.0f, kSinking = 1.5f;

    struct Panel {
        glm::vec3 across{1, 0, 0}, up{0, 1, 0}, out{0, 0, 1}; // in the crate's own unit space
        float way = 1;       // which way a side falls: 1 outwards, -1 inwards
        float delay = 0;
        float angle = 0, spin = 0;    // sides
        float height = 1, fall = 0;   // lid
        bool lid = false;
        std::array<float, kRows> slip{}, slew{}, side{};
    };
    glm::mat4 crate{1.0f};
    int material = 0;
    float age = 0;
    glm::vec3 push{0};
    std::array<Panel, kPanels> panels;

    // towards: the way the tank is moving, in the world.
    CrateCollapse(const glm::mat4& crateMatrix, int crateMaterial, glm::vec3 towards, std::mt19937& rng)
        : crate(crateMatrix), material(crateMaterial) {
        auto between = [&](float low, float high) { return std::uniform_real_distribution<float>(low, high)(rng); };
        push = glm::transpose(glm::mat3(crate)) * towards;
        push.y = 0;
        push = glm::length(push) > 1e-4f ? glm::normalize(push) : glm::vec3(0, 0, 1);
        const glm::vec3 outs[] = {{1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}};
        int struck = 0;
        for (int i = 1; i < 4; ++i) if (glm::dot(outs[i], push) < glm::dot(outs[struck], push)) struck = i;
        for (int i = 0; i < kPanels; ++i) {
            Panel& p = panels[i];
            p.lid = i == 4;
            if (p.lid) {
                p.up = {0, 0, -1};
                p.out = {0, 1, 0};
            } else {
                p.out = outs[i];
                p.across = glm::cross(p.up, p.out);
                p.way = i == struck ? -1.0f : 1.0f;
                p.delay = i == struck ? 0.0f : between(0.02f, 0.12f);
                p.spin = i == struck ? 3.5f : between(1.2f, 2.2f);
            }
            for (int r = 0; r < kRows; ++r) {
                p.slip[r] = between(0.0f, 0.10f) + 0.06f * float(r);
                p.slew[r] = between(-0.22f, 0.22f);
                p.side[r] = between(-0.10f, 0.10f);
            }
        }
    }

    bool finished() const { return age > kLying + kSinking; }

    void update(float dt) {
        age += dt;
        const float gravity = 9.8f / std::max(glm::length(glm::vec3(crate[1])), 0.1f); // in crate heights
        for (float left = dt; left > 1e-6f;) {
            const float step = std::min(left, 1.0f / 240.0f);
            left -= step;
            for (Panel& p : panels) {
                if ((p.delay -= step) > 0) continue;
                if (p.lid) {
                    p.fall += gravity * step;
                    p.height -= p.fall * step;
                    if (p.height < 0) p.height = 0, p.fall = p.fall > 1.0f ? -0.15f * p.fall : 0.0f;
                } else {
                    p.spin += 1.5f * gravity * std::sin(p.angle) * step;
                    p.angle += p.spin * step;
                    if (p.angle > kFlat) p.angle = kFlat, p.spin = p.spin > 0.8f ? -0.18f * p.spin : 0.0f;
                }
            }
        }
    }

    // Places a unit plank: x along it, y across it (already offset to its row), z its face.
    glm::mat4 plank(int panel, int row) const {
        const Panel& p = panels[panel];
        const float landed = p.lid ? 1 - glm::clamp(p.height, 0.0f, 1.0f) : p.angle / kFlat;
        const float loose = landed * landed;
        const float middle = 0.5f - (float(row) + 0.5f) / float(kRows); // row 0 is the top
        glm::mat4 m(1.0f);
        if (p.lid) {
            // Tips as it goes, and comes to rest across whatever fell in first.
            const float tip = 0.30f * std::sin(landed * 3.14159265f);
            m = glm::translate(m, glm::vec3(0, -0.5f + 0.16f + p.height * 0.84f - kThickness * 0.5f, 0) + push * 0.35f * loose);
            m = glm::rotate(m, tip, glm::normalize(glm::cross(glm::vec3(0, 1, 0), push)));
        } else {
            const float layer = p.way < 0 ? 0.08f : 0.0f;
            m = glm::translate(m, p.out * 0.5f + glm::vec3(0, -0.5f + layer * loose, 0));
            m = glm::rotate(m, p.angle * p.way, p.across);
            m = glm::translate(m, p.up * 0.5f - p.out * kThickness * 0.5f);
        }
        m = m * glm::mat4(glm::vec4(p.across, 0), glm::vec4(p.up, 0), glm::vec4(p.out, 0), glm::vec4(0, 0, 0, 1));
        m = glm::translate(m, glm::vec3(p.side[row] * loose, middle + (p.slip[kRows - 1 - row] - (p.lid ? 0.11f : 0.0f)) * loose,
                                       0.004f * float(row)));
        m = glm::rotate(m, p.slew[row] * loose, glm::vec3(0, 0, 1));
        const float sunk = glm::smoothstep(kLying, kLying + kSinking, age) * 0.35f;
        return glm::translate(glm::mat4(1.0f), -glm::normalize(glm::vec3(crate[1])) * sunk) * crate * m;
    }

private:
    static constexpr float kFlat = 1.57079633f;
};

#include "Buildings.h"

#include <algorithm>
#include <cmath>

namespace {
const glm::vec3 kPane(0.018f, 0.021f, 0.026f), kDoor(0.035f, 0.040f, 0.030f);
constexpr float kFooting = 0.9f;  // walls run on down, for sloping ground

struct Builder {
    Mesh::Geometry& mesh;
    std::vector<Buildings::Block>& blocks;
    glm::vec3 foot, along, across;

    // Local x runs along the building, y up and z across it.
    glm::vec3 at(glm::vec3 p) const { return foot + along * p.x + glm::vec3(0.0f, p.y, 0.0f) + across * p.z; }

    void face(std::initializer_list<glm::vec3> corners, glm::vec3 outward, glm::vec3 color) {
        std::vector<glm::vec3> p(corners);
        glm::vec3 n = glm::cross(p[1] - p[0], p[2] - p[0]);
        if (glm::dot(n, outward) < 0.0f) std::reverse(p.begin(), p.end());
        n = glm::normalize(glm::dot(n, outward) < 0.0f ? -n : n);
        const glm::vec3 normal = along * n.x + glm::vec3(0.0f, n.y, 0.0f) + across * n.z;
        const uint32_t first = uint32_t(mesh.vertices.size());
        // A little darker at the foot, where rain splashes and less sky is seen.
        for (glm::vec3 corner : p)
            mesh.vertices.push_back({at(corner), normal, color, {corner.y < 0.1f ? 0.78f : 1.0f, Buildings::kMasonry}});
        for (uint32_t i = 1; i + 1 < uint32_t(p.size()); ++i)
            mesh.indices.insert(mesh.indices.end(), {first, first + i, first + i + 1});
    }

    // Four walls and, if asked, a flat top.
    void box(glm::vec3 low, glm::vec3 high, glm::vec3 color, bool top = true) {
        face({{low.x, low.y, high.z}, {high.x, low.y, high.z}, {high.x, high.y, high.z}, {low.x, high.y, high.z}}, {0, 0, 1}, color);
        face({{low.x, low.y, low.z}, {high.x, low.y, low.z}, {high.x, high.y, low.z}, {low.x, high.y, low.z}}, {0, 0, -1}, color);
        face({{high.x, low.y, low.z}, {high.x, low.y, high.z}, {high.x, high.y, high.z}, {high.x, high.y, low.z}}, {1, 0, 0}, color);
        face({{low.x, low.y, low.z}, {low.x, low.y, high.z}, {low.x, high.y, high.z}, {low.x, high.y, low.z}}, {-1, 0, 0}, color);
        if (top) face({{low.x, high.y, low.z}, {high.x, high.y, low.z}, {high.x, high.y, high.z}, {low.x, high.y, high.z}}, {0, 1, 0}, color);
    }
    void shade(glm::vec3 low, glm::vec3 high) { blocks.push_back({at((low + high) * 0.5f), (high - low) * 0.5f, along}); }

    // Walls under a pitched roof whose ridge runs along x.
    void range(float left, float right, float halfWidth, float eaves, float ridge, glm::vec3 wall, glm::vec3 roof,
               float middle = 0.0f) {
        const float w = halfWidth, m = middle;
        box({left, -kFooting, m - w}, {right, eaves, m + w}, wall, false);
        face({{right, eaves, m - w}, {right, eaves, m + w}, {right, ridge, m}}, {1, 0, 0}, wall);
        face({{left, eaves, m - w}, {left, eaves, m + w}, {left, ridge, m}}, {-1, 0, 0}, wall);
        // The roof stands proud of the walls all round.
        const float over = 0.14f, drop = (ridge - eaves) / w * over, lift = 0.05f;
        for (float side : {-1.0f, 1.0f}) {
            const float edge = m + side * (w + over);
            face({{left - over, eaves - drop + lift, edge}, {right + over, eaves - drop + lift, edge},
                  {right + over, ridge + lift, m}, {left - over, ridge + lift, m}}, {0, w, side * (ridge - eaves)}, roof);
            face({{left - over, eaves - drop - 0.05f, edge}, {right + over, eaves - drop - 0.05f, edge},
                  {right + over, eaves - drop + lift, edge}, {left - over, eaves - drop + lift, edge}}, {0, 0, side}, roof * 0.45f);
        }
        shade({left, -kFooting, m - w}, {right, eaves, m + w});
        shade({left, eaves, m - w * 0.5f}, {right, glm::mix(eaves, ridge, 0.75f), m + w * 0.5f});
    }

    // A dark opening on a long wall (side is -1 or 1) or an end wall.
    void openingOnSide(float x, float y, float width, float height, float wall, float side, glm::vec3 color) {
        const float z = wall + side * 0.03f, w = width * 0.5f;
        face({{x - w, y, z}, {x + w, y, z}, {x + w, y + height, z}, {x - w, y + height, z}}, {0, 0, side}, color);
    }
    void openingOnEnd(float z, float y, float width, float height, float wall, float side, glm::vec3 color) {
        const float x = wall + side * 0.03f, w = width * 0.5f;
        face({{x, y, z - w}, {x, y, z + w}, {x, y + height, z + w}, {x, y + height, z - w}}, {side, 0, 0}, color);
    }
};
}  // namespace

float Buildings::reach(Kind kind) {
    return kind == Kind::House ? 3.0f : kind == Kind::Barn ? 4.6f : kind == Kind::Shed ? 3.2f : 7.0f;
}

void Buildings::add(Mesh::Geometry& mesh, std::vector<Block>& blocks, Kind kind, glm::vec3 foot, glm::vec2 along,
                    std::mt19937& rng) {
    auto between = [&](float low, float high) { return std::uniform_real_distribution<float>(low, high)(rng); };
    auto pick = [&](std::initializer_list<glm::vec3> colors) {
        return colors.begin()[std::min(size_t(between(0.0f, float(colors.size()))), colors.size() - 1)] * between(0.92f, 1.08f);
    };
    Builder b{mesh, blocks, foot, {along.x, 0.0f, along.y}, {-along.y, 0.0f, along.x}};
    const glm::vec3 brick(0.20f, 0.085f, 0.052f), stone(0.190f, 0.165f, 0.118f), lime(0.36f, 0.34f, 0.285f), flint(0.150f, 0.143f, 0.122f);
    const glm::vec3 slate(0.075f, 0.082f, 0.095f), tile(0.17f, 0.066f, 0.038f);

    if (kind == Kind::House) {
        const float half = between(1.55f, 2.15f), wide = between(1.0f, 1.2f), eaves = between(1.75f, 2.0f), ridge = eaves + wide * between(0.85f, 1.05f);
        const glm::vec3 wall = pick({brick, stone, lime, stone, brick}), roof = pick({slate, tile, tile});
        b.range(-half, half, wide, eaves, ridge, wall, roof);
        // Chimneys on the gables.
        for (float end : {-1.0f, 1.0f}) {
            if (end > 0.0f && between(0.0f, 1.0f) < 0.4f) continue;
            const float x = end * (half - 0.22f);
            b.box({x - 0.17f, ridge - 0.35f, -0.24f}, {x + 0.17f, ridge + 0.55f, 0.24f}, brick * 0.85f);
        }
        const int bays = half > 1.8f ? 4 : 3;
        for (float side : {-1.0f, 1.0f})
            for (int i = 0; i < bays; ++i) {
                const float x = (i + 0.5f) / bays * 2.0f * half - half;
                b.openingOnSide(x, 1.18f, 0.34f, 0.42f, side * wide, side, kPane);
                if (i == bays / 2) b.openingOnSide(x, 0.0f, 0.34f, 0.74f, side * wide, side, kDoor);
                else b.openingOnSide(x, 0.32f, 0.38f, 0.46f, side * wide, side, kPane);
            }
        // Some have a lower wing at one end.
        if (between(0.0f, 1.0f) < 0.45f) b.range(half, half + between(0.8f, 1.1f), wide * 0.8f, eaves * 0.62f, eaves * 0.62f + wide * 0.75f, wall, roof);
    } else if (kind == Kind::Barn) {
        const float half = between(2.9f, 3.7f), wide = between(1.5f, 1.8f), eaves = between(1.7f, 2.0f), ridge = eaves + wide * between(0.75f, 0.95f);
        const glm::vec3 wall = pick({stone, brick, glm::vec3(0.055f, 0.045f, 0.035f)}), roof = pick({tile, slate, glm::vec3(0.16f, 0.085f, 0.055f)});
        b.range(-half, half, wide, eaves, ridge, wall, roof);
        for (float side : {-1.0f, 1.0f}) {
            b.openingOnSide(0.0f, 0.0f, 1.15f, eaves * 0.86f, side * wide, side, kPane * 0.8f);
            for (float x : {-0.62f, 0.62f}) b.openingOnSide(x * half, 0.75f, 0.12f, 0.55f, side * wide, side, kPane);
            b.openingOnEnd(0.0f, eaves * 0.95f, 0.36f, 0.42f, side * half, side, kPane);
        }
    } else if (kind == Kind::Shed) {
        // A plain modern shed, open along its lower side.
        const float half = between(2.0f, 2.6f), wide = between(1.2f, 1.4f), eaves = between(1.35f, 1.6f);
        const glm::vec3 sheet = pick({glm::vec3(0.12f, 0.15f, 0.125f), glm::vec3(0.19f, 0.195f, 0.19f)});
        b.range(-half, half, wide, eaves, eaves + wide * 0.36f, sheet, glm::vec3(0.23f, 0.235f, 0.235f) * between(0.85f, 1.05f));
        for (int i = 0; i < 3; ++i)
            b.openingOnSide(((i + 0.5f) / 3.0f * 2.0f - 1.0f) * half, 0.0f, half * 0.58f, eaves * 0.86f, wide, 1.0f, kPane * 0.8f);
    } else {
        const glm::vec3 wall = pick({flint, stone});
        const float ridge = 3.7f;
        b.range(-1.6f, 3.4f, 1.35f, 2.2f, ridge, wall, slate);              // nave
        b.range(3.4f, 5.6f, 1.0f, 1.7f, 2.8f, wall, slate);                 // chancel
        for (float side : {-1.0f, 1.0f}) {
            for (float x : {-0.8f, 0.5f, 1.8f, 2.9f}) {
                b.openingOnSide(x, 0.75f, 0.32f, 0.85f, side * 1.35f, side, kPane);
                const float z = side * 1.38f;
                b.face({{x - 0.16f, 1.6f, z}, {x + 0.16f, 1.6f, z}, {x, 1.86f, z}}, {0, 0, side}, kPane);
                b.box({x + 0.52f, -kFooting, std::min(side * 1.35f, side * 1.62f)}, {x + 0.70f, 1.75f, std::max(side * 1.35f, side * 1.62f)}, wall);
            }
        }
        b.openingOnEnd(0.0f, 0.6f, 0.6f, 1.0f, 5.6f, 1.0f, kPane);
        // The tower, with battlements and pinnacles.
        const float w = 1.12f, top = 6.6f, x = -2.7f;
        b.box({x - w, -kFooting, -w}, {x + w, top, w}, wall);
        b.shade({x - w, -kFooting, -w}, {x + w, top + 0.2f, w});
        for (float y : {2.1f, 4.4f}) b.box({x - w - 0.06f, y, -w - 0.06f}, {x + w + 0.06f, y + 0.12f, w + 0.06f}, wall * 1.08f);
        for (int i = -2; i <= 2; ++i)
            for (float side : {-1.0f, 1.0f}) {
                const float at = i * w * 0.44f, tall = std::abs(i) == 2 ? 0.75f : 0.32f, r = 0.13f, out = side * (w - r + 0.03f);
                b.box({x + at - r, top, out - r}, {x + at + r, top + tall, out + r}, wall);
                if (std::abs(i) < 2) b.box({x + out - r, top, at - r}, {x + out + r, top + tall, at + r}, wall);
            }
        for (float side : {-1.0f, 1.0f}) {
            b.openingOnSide(x, 4.85f, 0.5f, 1.0f, side * w, side, kPane);
            b.openingOnEnd(0.0f, 4.85f, 0.5f, 1.0f, x + side * w, side, kPane);
        }
        b.openingOnEnd(0.0f, 0.0f, 0.62f, 1.15f, x - w, -1.0f, kDoor);
    }
}

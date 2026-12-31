#include "StoneWall.h"

#include "../scene/CollisionSystem.h"
#include "Countryside.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <random>
#include <utility>

namespace StoneWall {
namespace {
constexpr float kCourses = 0.70f;  // top of the laid stones; the coping stands on them

struct Builder {
    Mesh::Geometry mesh;
    std::mt19937 rng;
    bool worn;  // bevelled edges, for close up
    float between(float low, float high) { return std::uniform_real_distribution<float>(low, high)(rng); }

    void face(std::initializer_list<uint32_t> corners, glm::vec3 outward) {
        std::vector<uint32_t> c(corners);
        const auto at = [&](size_t i) { return mesh.vertices[c[i]].position; };
        if (glm::dot(glm::cross(at(1) - at(0), at(2) - at(0)), outward) < 0.0f) std::reverse(c.begin(), c.end());
        for (size_t i = 2; i < c.size(); ++i) mesh.indices.insert(mesh.indices.end(), {c[0], c[i - 1], c[i]});
    }

    // A roughly squared stone. axes: its own directions, of unit length.
    void stone(glm::vec3 centre, glm::vec3 half, const glm::mat3& axes, glm::vec3 color, float open, float moss) {
        const float bevel = worn ? std::min({half.x, half.y, half.z}) * 0.34f : 0.0f;
        const uint32_t first = static_cast<uint32_t>(mesh.vertices.size());
        auto id = [&](int corner, int axis) { return first + uint32_t(corner * 3 + axis); };
        auto sign = [](int corner, int axis) { return corner >> axis & 1 ? 1.0f : -1.0f; };
        for (int corner = 0; corner < 8; ++corner) {
            glm::vec3 at;
            for (int axis = 0; axis < 3; ++axis) at[axis] = sign(corner, axis) * half[axis] * between(0.88f, 1.0f);
            // One vertex for each face that meets here, drawn in from the edges of that face.
            for (int axis = 0; axis < 3; ++axis) {
                glm::vec3 p = at, n(0.0f);
                for (int other = 0; other < 3; ++other)
                    if (other != axis) p[other] -= sign(corner, other) * bevel;
                    else n[axis] = sign(corner, axis);
                const glm::vec3 world = centre + axes * p;
                // Darker down between the stones.
                mesh.vertices.push_back({world, axes * glm::normalize(n + at * 0.8f), color, {open * (axis == 2 || n.y > 0.5f ? 1.0f : 0.6f), moss}});
            }
        }
        for (int axis = 0; axis < 3; ++axis)
            for (int side = 0; side < 2; ++side) {
                const int a = (axis + 1) % 3, b = (axis + 2) % 3, base = side << axis;
                face({id(base, axis), id(base | 1 << a, axis), id(base | 1 << a | 1 << b, axis), id(base | 1 << b, axis)},
                     axes[axis] * (side ? 1.0f : -1.0f));
            }
        if (!worn) return;
        for (int axis = 0; axis < 3; ++axis)
            for (int k = 0; k < 4; ++k) {
                const int a = (axis + 1) % 3, b = (axis + 2) % 3, from = (k & 1) << a | (k >> 1) << b, to = from | 1 << axis;
                face({id(from, a), id(to, a), id(to, b), id(from, b)}, axes[a] * sign(from, a) + axes[b] * sign(from, b));
            }
        for (int corner = 0; corner < 8; ++corner)
            face({id(corner, 0), id(corner, 1), id(corner, 2)}, axes * glm::vec3(sign(corner, 0), sign(corner, 1), sign(corner, 2)));
    }

    glm::vec3 tint() {
        // Weathered gritstone, with a warmer or a darker stone here and there.
        const float pick = between(0.0f, 1.0f);
        const glm::vec3 color = pick < 0.62f ? glm::vec3(1.34f, 1.31f, 1.24f) : pick < 0.85f ? glm::vec3(1.42f, 1.29f, 1.08f) : glm::vec3(1.02f, 1.02f, 1.00f);
        return color * between(0.80f, 1.14f);
    }
    glm::mat3 turned(float yaw, float pitch, float roll) {
        const glm::mat3 y(glm::vec3(std::cos(yaw), 0, -std::sin(yaw)), glm::vec3(0, 1, 0), glm::vec3(std::sin(yaw), 0, std::cos(yaw)));
        const glm::mat3 x(glm::vec3(1, 0, 0), glm::vec3(0, std::cos(pitch), std::sin(pitch)), glm::vec3(0, -std::sin(pitch), std::cos(pitch)));
        const glm::mat3 z(glm::vec3(std::cos(roll), std::sin(roll), 0), glm::vec3(-std::sin(roll), std::cos(roll), 0), glm::vec3(0, 0, 1));
        return y * x * z;
    }
};

// How high it still stands at x along the piece, as a share of what it was.
float left(int variant, float x) {
    const float along = x / kLength + 0.5f;
    if (variant == kBroken) return 1.0f - 0.55f * std::pow(std::sin(3.14159f * glm::clamp(along, 0.0f, 1.0f)), 2.0f);
    if (variant == kFallsAhead) return 1.0f - glm::smoothstep(0.15f, 1.0f, along) * 0.88f;
    if (variant == kFallsBehind) return 1.0f - glm::smoothstep(0.15f, 1.0f, 1.0f - along) * 0.88f;
    return 1.0f;
}
float halfWidthAt(float y) { return glm::mix(kHalfWidth, 0.17f, glm::clamp(y / kCourses, 0.0f, 1.0f)); }

void lay(Builder& b, int variant, int lod) {
    // Something dark behind the gaps.
    const int parts = 6;
    for (int i = 0; i < parts; ++i) {
        const float wide = kLength / parts, x = -0.5f * kLength + (i + 0.5f) * wide;
        const float top = kCourses * std::min(left(variant, x - 0.5f * wide), left(variant, x + 0.5f * wide)) - 0.08f;
        if (top < 0.06f) continue;
        const bool wasWorn = std::exchange(b.worn, false);
        b.stone({x, 0.5f * top, 0}, {0.56f * wide, 0.5f * top, 0.13f}, glm::mat3(1.0f), glm::vec3(0.5f), 0.25f, 0.0f);
        b.worn = wasWorn;
    }
    float y = -0.10f;  // the footing is in the ground
    for (int course = 0; y < kCourses - 0.03f; ++course) {
        const float high = std::min(glm::mix(0.150f, 0.095f, glm::clamp(y / kCourses, 0.0f, 1.0f)) * b.between(0.92f, 1.08f), kCourses - y);
        // Courses end by turns short of the joint and past it, so that no straight seam shows.
        const float shift = course % 2 ? 0.09f : -0.09f;
        for (float side : {-1.0f, 1.0f}) {
            float x = -0.5f * kLength + shift;
            const float end = 0.5f * kLength + shift;
            while (x < end - 0.02f) {
                float wide = b.between(0.15f, 0.36f) * (lod == 2 ? 1.7f : 1.0f);
                if (end - x - wide < 0.13f) wide = end - x;
                const float middle = x + 0.5f * wide, half = halfWidthAt(y + 0.5f * high);
                const float proud = b.between(-0.012f, 0.018f), lean = b.between(-0.035f, 0.035f), slack = b.between(-0.05f, 0.03f);
                const glm::vec3 color = b.tint();
                const float moss = 0.08f + 0.42f * b.between(0.0f, 1.0f) * b.between(0.3f, 1.0f);
                if (const float stands = left(variant, middle); stands > 0.97f || y + high <= kCourses * stands + 0.02f + slack || y < 0.0f)
                    b.stone({middle, y + 0.5f * high, side * (0.5f * half + proud)}, {0.5f * wide - 0.004f, 0.5f * high - 0.003f, 0.5f * half},
                            b.turned(0.0f, 0.0f, lean), color, 0.92f, moss);
                x += wide;
            }
        }
        y += high;
    }
    // The coping: slabs on edge, all leaning the same way.
    for (float x = -0.5f * kLength; x < 0.5f * kLength - 0.02f;) {
        const float thick = b.between(0.075f, 0.125f) * (lod == 2 ? 2.0f : 1.0f), tall = b.between(0.13f, 0.18f), lean = b.between(0.10f, 0.26f);
        const float half = b.between(0.19f, 0.225f), twist = b.between(-0.06f, 0.06f);
        const glm::vec3 color = b.tint();
        const float moss = b.between(0.25f, 0.62f);
        if (left(variant, x + 0.5f * thick) > 0.97f)
            b.stone({x + 0.5f * thick, kCourses + 0.5f * tall - 0.012f, 0}, {0.5f * thick, 0.5f * tall, half}, b.turned(twist, 0.0f, -lean), color, 1.0f, moss);
        x += thick * 0.98f;
    }
}

void scatter(Builder& b, int stones, float fromX, float toX, float wide, float heap) {
    for (int i = 0; i < stones; ++i) {
        const float x = b.between(fromX, toX), z = wide * 0.55f * (b.between(-1.0f, 1.0f) + b.between(-1.0f, 1.0f));
        const float under = heap * std::max(0.0f, 1.0f - std::abs(z) / (wide * 0.8f));
        const glm::vec3 half(b.between(0.06f, 0.15f), b.between(0.035f, 0.070f), b.between(0.05f, 0.11f));
        const float yaw = b.between(0.0f, 6.28f), pitch = b.between(-0.45f, 0.45f), roll = b.between(-0.45f, 0.45f), y = under * b.between(0.15f, 1.0f);
        const glm::vec3 color = b.tint();
        const float moss = b.between(0.05f, 0.45f);
        b.stone({x, y + 0.02f, z}, half, b.turned(yaw, pitch, roll), color, 0.85f, moss);
    }
}
}  // namespace

Mesh::Geometry piece(int variant, int lod) {
    Builder b{{}, std::mt19937(0x57A11u + unsigned(variant) * 7919u), lod == 0};
    const float ends = 0.5f * kLength;
    if (lod == kProxyLod) {
        constexpr int kParts = 5;
        for (int i = 0; i < kParts; ++i) {
            const float wide = kLength / kParts, x = -ends + (i + 0.5f) * wide;
            const bool rubble = variant >= kRubble;
            const float share = std::min(left(variant, x - 0.5f * wide), left(variant, x + 0.5f * wide));
            const float top = rubble ? 0.10f : kCourses * share + (share > 0.97f ? 0.08f : -0.10f);
            if (top < 0.05f) continue;
            b.stone({x, 0.5f * top, 0}, {0.55f * wide, 0.5f * top, rubble ? 0.22f : 0.15f}, glm::mat3(1.0f), glm::vec3(1), 1, 0);
        }
        return std::move(b.mesh);
    }
    if (variant >= kRubble) scatter(b, lod == 2 ? 40 : 62, -ends, ends, 0.46f, 0.26f);
    else lay(b, variant, lod);
    if (variant == kBroken) scatter(b, 12, -0.4f, 0.4f, 0.62f, 0.04f);
    if (variant == kFallsAhead) scatter(b, 18, 0.0f, ends + 0.3f, 0.52f, 0.10f);
    if (variant == kFallsBehind) scatter(b, 18, -ends - 0.3f, 0.0f, 0.52f, 0.10f);
    return std::move(b.mesh);
}

glm::mat4 Piece::worldMatrix() const {
    // Sheared to the slope: each stone is still laid upright.
    const glm::vec3 across(-along.z, 0.0f, along.x);
    return glm::mat4(glm::vec4(along, 0), glm::vec4(0, 1, 0, 0), glm::vec4(across, 0), glm::vec4(position, 1));
}

bool Piece::blocks(glm::vec3 from, glm::vec3 to, float* t) const {
    if (!standing()) return false;
    auto local = [&](glm::vec3 p) {
        p -= position;
        const float x = p.x * along.x + p.z * along.z;
        return glm::vec3(x, p.y - x * along.y, p.z * along.x - p.x * along.z);
    };
    const float ends = 0.5f * kLength;
    glm::vec3 low(-ends, -0.3f, -0.22f), high(ends, kHeight - 0.03f, 0.22f);
    if (meshVariant == kBroken) high.y = 0.5f * kHeight;
    if (meshVariant == kFallsAhead) high.x = 0.1f, high.y *= 0.8f;
    if (meshVariant == kFallsBehind) low.x = -0.1f, high.y *= 0.8f;
    return CollisionSystem::segmentIntersectsAABB(local(from), local(to), low, high, t);
}

std::vector<Piece> plan(uint32_t seed, float halfMap, const std::function<float(glm::vec2)>& heightAt,
                        const std::function<bool(glm::vec2)>& free, std::span<const glm::vec2> hedge) {
    constexpr float kSteepest = 0.34f;  // rise over run
    const float offset = Countryside::layoutOffset(seed);
    std::mt19937 rng(seed ^ 0x57A1Eu);
    auto between = [&](float low, float high) { return std::uniform_real_distribution<float>(low, high)(rng); };
    const size_t wanted = 8 + size_t(between(0.0f, 5.99f));
    auto toHedge = [&](glm::vec2 p) {
        float nearest = 1e9f;
        for (glm::vec2 h : hedge) nearest = std::min(nearest, glm::distance(p, h));
        return nearest;
    };
    std::vector<Piece> best;
    float bestScore = 1e9f;
    for (const auto& boundary : Countryside::boundaries(offset, halfMap)) {
        const int count = int(glm::distance(boundary.from, boundary.to) / kLength);
        std::vector<Piece> run;
        for (int i = 0; i < count; ++i) {
            auto at = [&](float k) { return Countryside::world(glm::mix(boundary.from, boundary.to, k / count), offset); };
            const glm::vec2 p = at(i + 0.5f), way = glm::normalize(at(i + 1.0f) - at(float(i))), side(-way.y, way.x);
            bool good = std::max(std::abs(p.x), std::abs(p.y)) < halfMap * 0.72f && toHedge(p) > 2.4f && free(p);
            if (good) {
                const float rise = (heightAt(p + way * 0.75f) - heightAt(p - way * 0.75f)) / 1.5f;
                const float fall = (heightAt(p + side * 0.5f) - heightAt(p - side * 0.5f));
                good = std::hypot(rise, fall) < kSteepest;
                Piece piece;
                piece.position = {p.x, heightAt(p) - std::abs(fall) * 0.2f, p.y};
                piece.along = {way.x, rise, way.y};
                if (good) run.push_back(piece);
            }
            if (!good) run.clear();
            if (run.size() < wanted) continue;
            // Where matches are fought, and near enough to the hedge to belong with it.
            const std::vector<Piece> last(run.end() - long(wanted), run.end());
            const glm::vec3 middle = last[wanted / 2].position;
            const float score = glm::length(glm::vec2(middle.x, middle.z)) + (hedge.empty() ? 0.0f : 0.8f * toHedge({middle.x, middle.z}));
            if (score < bestScore) bestScore = score, best = last;
        }
    }
    if (best.empty()) return best;
    const size_t gap = 3 + size_t(between(0.0f, float(wanted - 6) - 0.01f));
    for (size_t i = 0; i < wanted; ++i)
        best[i].meshVariant = i == gap                                ? kRubble + int(between(0.0f, 1.99f))
                              : i == 0 || i == gap + 1                ? kFallsBehind
                              : i + 1 == wanted || i + 1 == gap       ? kFallsAhead
                              : between(0.0f, 1.0f) < 0.2f            ? kBroken
                                                                      : kWhole + int(i % 2);
    return best;
}

std::vector<size_t> drive(std::vector<Piece>& wall, glm::vec2 center, glm::vec2 forward, float halfWidth, float halfLength) {
    std::vector<size_t> fell;
    for (size_t i = 0; i < wall.size(); ++i) {
        if (!wall[i].standing()) continue;
        const glm::vec2 way(wall[i].along.x, wall[i].along.z), from = glm::vec2(wall[i].position.x, wall[i].position.z) - center;
        for (float step : {-0.6f, -0.2f, 0.2f, 0.6f}) {
            const glm::vec2 at = from + way * step;
            if (std::abs(glm::dot(at, forward)) > halfLength + 0.1f || std::abs(at.x * forward.y - at.y * forward.x) > halfWidth) continue;
            wall[i].fallen = true;
            fell.push_back(i);
            break;
        }
    }
    return fell;
}

std::vector<size_t> blast(std::vector<Piece>& wall, glm::vec3 point, float reach) {
    std::vector<size_t> fell;
    for (size_t i = 0; i < wall.size(); ++i) {
        if (!wall[i].standing()) continue;
        const glm::vec3 from = point - wall[i].position;
        const float x = glm::clamp(from.x * wall[i].along.x + from.z * wall[i].along.z, -0.5f * kLength, 0.5f * kLength);
        if (glm::distance(from, wall[i].along * x + glm::vec3(0, glm::clamp(from.y - x * wall[i].along.y, 0.0f, kHeight), 0)) > reach) continue;
        wall[i].fallen = true;
        fell.push_back(i);
    }
    return fell;
}
}  // namespace StoneWall

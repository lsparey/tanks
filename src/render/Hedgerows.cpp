#include "Hedgerows.h"

#include "PlantGeometry.h"

#include <algorithm>
#include <cmath>
#include <random>

namespace Hedgerows {
glm::mat4 Piece::worldMatrix() const {
    // Sheared to the slope rather than tilted: hedges grow straight up.
    const glm::vec3 level = glm::normalize(glm::vec3(along.x, 0.0f, along.z));
    const float down = glm::smoothstep(0.0f, 1.0f, crushed);
    const float wide = glm::mix(1.0f, 1.35f, down), tall = height * glm::mix(1.0f, 0.16f, down);
    const glm::vec3 across = glm::cross(level, glm::vec3(0, 1, 0));
    return glm::mat4(glm::vec4(along * turned, 0), glm::vec4(0, tall, 0, 0),
                     glm::vec4(across * turned * wide, 0), glm::vec4(position, 1));
}

std::vector<Piece> plan(uint32_t seed, float halfMap, const std::function<float(glm::vec2)>& heightAt,
                        const std::function<bool(glm::vec2)>& free,
                        const std::vector<Countryside::Land::Join>& joins) {
    constexpr float kSteepest = 0.42f;  // rise over run
    constexpr size_t kShortest = 7;     // pieces
    const float offset = Countryside::layoutOffset(seed);
    std::mt19937 rng(seed ^ 0x4ED6Eu);
    auto between = [&](float low, float high) { return std::uniform_real_distribution<float>(low, high)(rng); };
    std::vector<Piece> hedge, longest, run;
    std::optional<int> line, longestLine;
    float most = 0.0f;
    auto endRun = [&] {
        if (run.size() >= kShortest) {
            // Gateways do not end a hedge; wider gaps do.
            if (!hedge.empty() && glm::distance(hedge.back().position, run.front().position) > 2.0f * Countryside::kGateway + 3.0f * kSpacing)
                hedge.clear();
            hedge.insert(hedge.end(), run.begin(), run.end());
            // Counted where tanks can go, not in the margin round the play area.
            float length = 0.0f;
            for (const Piece& piece : hedge)
                length += std::max(std::abs(piece.position.x), std::abs(piece.position.z)) < halfMap * 0.8f ? 1.0f : 0.1f;
            if (length > most) most = length, longest = hedge, longestLine = line;
        }
        run.clear();
    };
    const auto boundaries = Countryside::boundaries(offset, halfMap);
    std::vector<glm::vec2> gates;
    for (const auto& boundary : boundaries)
        gates.push_back(Countryside::world(glm::mix(boundary.from, boundary.to, boundary.gate), offset));
    for (const auto& boundary : boundaries) {
        if (!boundary.line) continue;
        if (line != boundary.line) hedge.clear();
        line = boundary.line;
        const float length = glm::distance(boundary.from, boundary.to);
        const int count = int(length / kSpacing);
        for (int i = 0; i < count; ++i) {
            // Drawn for every place, so one obstacle does not change the rest.
            Piece piece;
            piece.height = boundary.height * between(0.90f, 1.12f);
            piece.turned = between(0.0f, 1.0f) < 0.5f ? -1.0f : 1.0f;
            piece.meshVariant = int(between(0.0f, PlantGeometry::kHedgeVariants - 0.001f));
            const float t = (i + 0.5f) / count;
            const glm::vec2 p = Countryside::world(glm::mix(boundary.from, boundary.to, t), offset);
            const glm::vec2 way = glm::normalize(
                Countryside::world(glm::mix(boundary.from, boundary.to, (i + 1.0f) / count), offset) -
                Countryside::world(glm::mix(boundary.from, boundary.to, float(i) / count), offset));
            if (std::max(std::abs(p.x), std::abs(p.y)) > halfMap - 0.4f || !free(p) ||
                // Any gate, not just its own: hedges meet anywhere along each other.
                std::any_of(gates.begin(), gates.end(), [&](glm::vec2 gate) {
                    return glm::distance(p, gate) < Countryside::kGateway;
                })) {
                endRun();
                continue;
            }
            auto ground = [&](glm::vec2 at) { return heightAt(glm::clamp(at, glm::vec2(-halfMap), glm::vec2(halfMap))); };
            const float rise = (ground(p + way * 0.75f) - ground(p - way * 0.75f)) / 1.5f;
            const glm::vec2 side(-way.y, way.x);
            const float fall = (ground(p + side * 0.75f) - ground(p - side * 0.75f)) / 1.5f;
            if (std::hypot(rise, fall) > kSteepest) {
                endRun();
                continue;
            }
            // Sunk to the lower side, so no gap shows under it across a slope.
            piece.position = {p.x, ground(p) - std::abs(fall) * 0.4f - 0.03f, p.y};
            piece.along = {way.x, rise, way.y};
            run.push_back(piece);
        }
        endRun();
    }
    // On across the edge of the map, a step at a time from what is there.
    std::vector<Countryside::Land::Join> left;
    for (const auto& join : joins)
        if (join.line == longestLine) left.push_back(join);
    for (bool found = !longest.empty(); found;) {
        found = false;
        for (size_t i = 0; i < left.size(); ++i) {
            const auto join = left[i];
            if (std::none_of(longest.begin(), longest.end(), [&](const Piece& piece) {
                    return glm::distance(piece.position, join.foot) < 2.6f;
                }))
                continue;
            Piece piece;
            piece.position = join.foot;
            piece.along = join.along;
            piece.height = join.height * between(0.95f, 1.10f);
            piece.turned = between(0.0f, 1.0f) < 0.5f ? -1.0f : 1.0f;
            piece.meshVariant = int(between(0.0f, PlantGeometry::kHedgeVariants - 0.001f));
            longest.push_back(piece);
            left.erase(left.begin() + i);
            found = true;
            break;
        }
    }
    return longest;
}

void drive(std::vector<Piece>& hedges, glm::vec2 center, glm::vec2 forward, float halfWidth, float halfLength) {
    for (Piece& piece : hedges) {
        if (piece.crushing) continue;
        const glm::vec2 way(piece.along.x, piece.along.z), from = glm::vec2(piece.position.x, piece.position.z) - center;
        // The piece as three points along it, against the hull's outline.
        for (float step : {-0.45f, 0.0f, 0.45f}) {
            const glm::vec2 at = from + way * step;
            if (std::abs(glm::dot(at, forward)) > halfLength + kHalfWidth * 0.6f ||
                std::abs(at.x * forward.y - at.y * forward.x) > halfWidth)
                continue;
            piece.crushing = true;
            break;
        }
    }
}

void update(std::vector<Piece>& hedges, float deltaTime) {
    for (Piece& piece : hedges)
        if (piece.crushing && piece.crushed < 1.0f) piece.crushed = std::min(piece.crushed + deltaTime * 3.5f, 1.0f);
}
}  // namespace Hedgerows

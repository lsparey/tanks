#include "render/Countryside.h"
#include "render/Hedgerows.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
glm::vec2 flat(glm::vec3 p) { return {p.x, p.z}; }
}  // namespace

int main() {
    constexpr float kHalf = 90.0f;
    auto hills = [](glm::vec2 p) { return 1.5f * std::sin(p.x * 0.09f) * std::cos(p.y * 0.07f); };
    auto anywhere = [](glm::vec2) { return true; };
    for (uint32_t seed : {7331u, 42u, 1234u, 7u}) {
        const auto hedges = Hedgerows::plan(seed, kHalf, hills, anywhere), again = Hedgerows::plan(seed, kHalf, hills, anywhere);
        const float length = hedges.size() * Hedgerows::kSpacing;
        std::cout << "seed " << seed << ": " << length << " units\n";
        require(length > 60 && length < 230, "one good hedge");
        for (size_t i = 1; i < hedges.size(); ++i)
            require(glm::distance(hedges[i].position, hedges[i - 1].position) < 9.0f, "all one hedge, but for gateways");
        require(hedges.size() == again.size() && hedges.back().position == again.back().position, "the same seed, the same hedges");
        const float offset = Countryside::layoutOffset(seed);
        for (const auto& piece : hedges) {
            require(std::max(std::abs(piece.position.x), std::abs(piece.position.z)) <= kHalf, "inside the map");
            const float ground = hills(flat(piece.position));
            require(piece.position.y <= ground && piece.position.y > ground - 0.3f, "rooted in the ground");
            require(std::abs(piece.along.y) < 0.43f, "not on a steep slope");
            const glm::mat4 m = piece.worldMatrix();
            require(glm::determinant(m) > 0.3f, "drawn the right way round");
            // On a side of a field: the fields differ across it. This is what
            // makes the hedges outside the map carry on from these.
            const glm::vec2 side = glm::vec2(-piece.along.z, piece.along.x) * 1.5f;
            require(Countryside::fieldAt(Countryside::layout(flat(piece.position) + side, offset)) !=
                        Countryside::fieldAt(Countryside::layout(flat(piece.position) - side, offset)),
                    "between two fields");
        }
        // Every hedge has its gateway.
        for (const auto& boundary : Countryside::boundaries(offset, kHalf)) {
            const glm::vec2 gate = Countryside::world(glm::mix(boundary.from, boundary.to, boundary.gate), offset);
            for (const auto& piece : hedges)
                require(glm::distance(flat(piece.position), gate) > 1.2f, "gateways are open");
        }
    }

    // Kept out of a pond, with no short scraps left round it.
    auto dry = [](glm::vec2 p) { return glm::length(p) > 40.0f; };
    const auto round = Hedgerows::plan(7331, kHalf, hills, dry);
    require(!round.empty(), "hedges stand clear of the pond");
    for (const auto& piece : round) {
        require(dry(flat(piece.position)), "none in the pond");
        int near = 0;
        for (const auto& other : round) near += glm::distance(piece.position, other.position) < 10.0f;
        require(near >= 5, "no scraps");
    }

    // A tank crossing a hedge flattens what it covers, and only that.
    auto hedges = Hedgerows::plan(42, kHalf, hills, anywhere);
    const auto crossed = hedges[hedges.size() / 2];
    const glm::vec2 way = glm::normalize(glm::vec2(crossed.along.x, crossed.along.z)), forward(-way.y, way.x);
    const glm::vec2 middle = flat(crossed.position);
    Hedgerows::drive(hedges, middle - forward * 4.0f, forward, 1.1f, 2.24f);
    Hedgerows::update(hedges, 1.0f);
    for (const auto& piece : hedges)
        require(piece.crushed == 0.0f || glm::distance(flat(piece.position), middle) > 1.5f, "not before the tank gets there");
    Hedgerows::drive(hedges, middle, forward, 1.1f, 2.24f);
    Hedgerows::update(hedges, 0.1f);
    require(std::abs(hedges[hedges.size() / 2].crushed - 0.35f) < 0.01f, "it takes a moment to go down");
    Hedgerows::update(hedges, 1.0f);
    int down = 0;
    for (const auto& piece : hedges) {
        if (piece.crushed == 0.0f) continue;
        ++down;
        require(piece.crushed == 1.0f && glm::distance(flat(piece.position), middle) < 4.5f, "only under the tank");
        require(piece.worldMatrix()[1].y < 0.25f, "flat enough to see over");
    }
    require(down >= 1 && down <= 8, "a gap about as wide as the tank");
}

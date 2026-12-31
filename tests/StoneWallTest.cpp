#include "render/Countryside.h"
#include "render/StoneWall.h"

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
    using namespace StoneWall;
    for (int variant = 0; variant < kVariants; ++variant) {
        size_t last = 100000;
        for (int lod = 0; lod <= kProxyLod; ++lod) {
            const Mesh::Geometry mesh = piece(variant, lod);
            const size_t triangles = mesh.indices.size() / 3;
            float top = 0, wide = 0;
            for (const Vertex& v : mesh.vertices) {
                require(std::isfinite(v.position.x + v.position.y + v.position.z) && std::abs(glm::length(v.normal) - 1) < 1e-3f, "sound vertices");
                top = std::max(top, v.position.y), wide = std::max(wide, std::abs(v.position.z));
            }
            for (size_t i = 0; i < mesh.indices.size(); i += 3) {
                const Vertex &a = mesh.vertices[mesh.indices[i]], &b = mesh.vertices[mesh.indices[i + 1]], &c = mesh.vertices[mesh.indices[i + 2]];
                require(glm::dot(glm::cross(b.position - a.position, c.position - a.position), a.normal + b.normal + c.normal) > -1e-7f, "facing out");
            }
            std::cout << "piece " << variant << " level " << lod << ": " << triangles << " triangles, height " << top << ", half width " << wide << std::endl;
            require(triangles > 0 && triangles < last && triangles < 7000, "cheaper with distance");
            require(variant >= kRubble ? top < 0.5f : top > (lod == kProxyLod ? 0.4f : 0.7f) && top < 1.0f, "as high as it should be");
            require(wide < (lod == kProxyLod ? 0.25f : 0.9f), "keeps to its line");
            last = triangles;
        }
    }

    constexpr float kHalf = 90.0f;
    auto hills = [](glm::vec2 p) { return 1.5f * std::sin(p.x * 0.09f) * std::cos(p.y * 0.07f); };
    auto anywhere = [](glm::vec2) { return true; };
    const std::vector<glm::vec2> hedge = {{10, 5}, {11, 6}, {12, 7}};
    for (uint32_t seed : {7331u, 42u, 1234u, 7u, 65535u}) {
        auto wall = plan(seed, kHalf, hills, anywhere, hedge);
        const auto again = plan(seed, kHalf, hills, anywhere, hedge);
        std::cout << "seed " << seed << ": " << wall.size() * kLength << " units\n";
        require(wall.size() >= 8 && wall.size() <= 13, "one short wall");
        require(wall.size() == again.size() && wall.back().position == again.back().position, "the same seed, the same wall");
        int gaps = 0;
        const float offset = Countryside::layoutOffset(seed);
        for (size_t i = 0; i < wall.size(); ++i) {
            const auto& p = wall[i];
            gaps += !p.standing();
            if (i) require(glm::distance(p.position, wall[i - 1].position) < kLength * 1.4f, "all in one line");
            for (glm::vec2 h : hedge) require(glm::distance(flat(p.position), h) > 2.4f, "clear of the hedge");
            require(glm::determinant(p.worldMatrix()) > 0.9f, "drawn the right way round");
            const glm::vec2 side = glm::vec2(-p.along.z, p.along.x) * 1.5f;
            require(Countryside::fieldAt(Countryside::layout(flat(p.position) + side, offset)) !=
                        Countryside::fieldAt(Countryside::layout(flat(p.position) - side, offset)), "between two fields");
        }
        require(gaps == 1 && wall.front().meshVariant == kFallsBehind && wall.back().meshVariant == kFallsAhead, "fallen in at one place, and at its ends");

        // It stops a shell at hull height, but not one over the top, until it is hit.
        const auto whole = std::find_if(wall.begin(), wall.end(), [](const Piece& p) { return p.meshVariant < kBroken; });
        require(whole != wall.end(), "some of it still stands whole");
        const glm::vec3 across(-whole->along.z, 0, whole->along.x), chest = whole->position + glm::vec3(0, 0.5f, 0);
        float t = 0;
        require(whole->blocks(chest - across * 4.0f, chest + across * 4.0f, &t) && t > 0.4f && t < 0.5f, "stops a shell at its face");
        require(!whole->blocks(chest - across * 4.0f + glm::vec3(0, 0.6f, 0), chest + across * 4.0f + glm::vec3(0, 0.6f, 0)), "but not one over the top");
        const size_t hit = size_t(whole - wall.begin());
        require(blast(wall, chest - across * 2.0f, 0.8f).empty(), "out of reach");
        const auto fell = blast(wall, chest - across * 0.25f, 0.8f);
        require(!fell.empty() && fell.size() <= 3 && !wall[hit].standing(), "falls where it is hit");
        require(!wall[hit].blocks(chest - across * 4.0f, chest + across * 4.0f), "and the next shell goes through");

        // Driven across, it goes down under the tank and nowhere else.
        for (Piece& p : wall) p.fallen = false;
        const auto crushed = drive(wall, flat(whole->position), flat(across), 1.1f, 2.25f);
        require(!crushed.empty() && crushed.size() <= 4, "a gap as wide as the tank");
        require(drive(wall, flat(whole->position), flat(across), 1.1f, 2.25f).empty(), "only once");
    }
    require(plan(7331, kHalf, hills, [](glm::vec2) { return false; }, {}).empty(), "none where there is no room");
}

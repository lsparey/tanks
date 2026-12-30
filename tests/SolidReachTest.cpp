#include "scene/SolidReach.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

struct Reach {
    explicit Reach(const SolidReach& map) : pixels(map.pixels()) {}
    int at(float x, float z, int channel) const {
        auto cell = [](float v) { return size_t((v / SolidReach::kWidth + 0.5f) * SolidReach::kSide); };
        return pixels[(cell(z) * SolidReach::kSide + cell(x)) * 4 + size_t(channel)];
    }
    bool sun(float x, float z) const { return at(x, z, 0) > 0; }
    bool contact(float x, float z) const { return at(x, z, 1) > 0; }
    std::vector<uint8_t> pixels;
};
}

int main() {
    const glm::vec3 toSun(1, 0.5f, 0);  // shadows fall towards -x, twice as long as things are high
    auto flat = [](float, float) { return 0.0f; };

    const Reach empty{SolidReach(90, flat, toSun)};
    for (float x = -120; x < 120; x += 3.7f)
        for (float z = -120; z < 120; z += 3.7f)
            require(empty.contact(x, z) == false && (std::max(std::abs(x), std::abs(z)) > 85 || !empty.sun(x, z)),
                    "open flat ground needs no rays");

    const Reach evening{SolidReach(90, flat, {1, 0.2f, 0})};
    require(!evening.sun(0, 0) && !evening.sun(-40, 30), "nor does it under a low sun");

    SolidReach withRock(90, flat, toSun);
    withRock.addSolid({10, 5}, 1, 3);
    withRock.addContact({-40, -40}, 0.3f);
    const Reach rock(withRock);
    for (float x = 3.1f; x < 11; x += 0.3f) require(rock.sun(x, 5), "a rock and its whole shadow are traced");
    require(!rock.sun(0, 5) && !rock.sun(13, 5) && !rock.sun(6, 8.5f), "ground beyond the shadow is not");
    require(rock.contact(11.3f, 5) && rock.contact(10, 3.7f) && !rock.contact(12.5f, 5), "only ground beside the rock is touched");
    require(rock.contact(-40, -39.4f) && !rock.sun(-40, -40) && !rock.contact(-40, -38), "a trunk touches the ground without a solid shadow");

    // Overcast's sun is wide, so shadows start sooner and end later, the more the higher the thing.
    SolidReach wide(90, flat, toSun, 0.12f);
    wide.addSolid({10, 5}, 1, 6);
    const Reach soft(wide);
    require(soft.sun(-3.5f, 5) && soft.sun(4, 6.9f) && !soft.sun(-20, 5), "a wide sun's soft edges are traced");

    // A cliff 4 m high along x = 20 shades 8 m of the ground below it.
    const Reach cliff{SolidReach(90, [](float x, float) { return x > 20 ? 4.0f : 0.0f; }, toSun)};
    for (float x = 12.3f; x < 19.5f; x += 0.4f) require(cliff.sun(x, -30), "high ground shades what lies below it");
    require(!cliff.sun(9, -30) && !cliff.sun(24, -30), "but not beyond its shadow, nor its own top");

    // Hills at the edge shade the land outside, which the map covers too.
    const Reach edge{SolidReach(90, [](float x, float) { return x < -80 ? 6.0f : 0.0f; }, toSun)};
    require(edge.sun(-95, 0) && !edge.sun(-124, 0), "a hill shades the land beyond the map");

    SolidReach withLedge(90, flat, toSun);
    withLedge.addTriangle({0, 2, 0}, {2, 2, 0}, {0, 2, 2});
    const Reach ledge(withLedge);
    require(ledge.sun(-3.5f, 0.5f) && ledge.sun(0.5f, 0.5f) && !ledge.sun(-6, 0.5f) && ledge.contact(1, 1), "a ledge is solid to the ground");
    std::cout << "solid reach test passed\n";
}

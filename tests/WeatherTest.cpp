#include "scene/Weather.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cmath>
#include <cstdlib>
#include <iostream>

namespace {
void require(bool ok, const char* what) {
    if (!ok) { std::cerr << what << '\n'; std::exit(1); }
}
}

int main() {
    for (int i = 0; i < Weather::Count; ++i) {
        const Weather& w = Weather::of(Weather::Kind(i));
        require(Weather::parse(w.name) == Weather::Kind(i), "Each weather is found by its name");
        // basic.frag's cloudShadow and the baked shade both assume a sun well clear of the horizon.
        require(-glm::normalize(w.sunlight).y > 0.18f, "The sun is at least ten degrees up");
        // An opponent on the far side of the map must not be lost in the haze.
        const float haze = 1.0f - std::exp(-std::max(150.0f - w.atmosphere.x, 0.0f) * w.atmosphere.y);
        require(haze < 0.75f, "Haze leaves the far side of the map in sight");
        require(w.skyHorizon.w >= 0.0f && w.skyHorizon.w <= 1.0f, "Cloud covers a share of the sky");
    }
    std::array<int, Weather::Count> drawn{};
    for (uint32_t seed = 0; seed < 5000; ++seed) ++drawn.at(Weather::bySeed(seed));
    require(*std::min_element(drawn.begin(), drawn.end()) > 850, "Random weather draws each about as often");
    require(!Weather::parse("snow"), "Unknown weather is refused");
    require(Weather::of(Weather::Clear).rain == 0.0f && Weather::of(Weather::Rain).rain > 0.0f, "It rains only when it should");
}

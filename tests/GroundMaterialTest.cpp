#include "scene/GroundMaterials.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <stdexcept>
#include <string>

using namespace GroundMaterials;

namespace {
void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

double linear(uint8_t byte) {
    double v = byte / 255.0;
    return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
}

glm::dvec3 average(const Maps& maps) {
    glm::dvec3 sum(0);
    for (size_t p = 0; p < maps.colour.size(); p += 4)
        sum += glm::dvec3(linear(maps.colour[p]), linear(maps.colour[p + 1]), linear(maps.colour[p + 2]));
    return sum / double(maps.colour.size() / 4);
}

// The step across the wrapped edge must look like any other step in the map.
void checkSeam(const std::vector<uint8_t>& map, int size, int channel, const std::string& name) {
    auto at = [&](int x, int y) { return int(map[(size_t(y) * size + x) * 4 + channel]); };
    double inside = 0, seamU = 0, seamV = 0;
    for (int i = 0; i < size; ++i) {
        for (int k = 1; k < size; ++k) inside += std::abs(at(k, i) - at(k - 1, i)) + std::abs(at(i, k) - at(i, k - 1));
        seamU += std::abs(at(0, i) - at(size - 1, i));
        seamV += std::abs(at(i, 0) - at(i, size - 1));
    }
    inside /= 2.0 * size * (size - 1);
    require(seamU / size < inside * 1.6 + 1 && seamV / size < inside * 1.6 + 1, name + " does not tile");
}
}  // namespace

int main() {
    const std::string directory = std::string(ASSET_ROOT) + "/assets/ground";
    auto layers = loadAll(directory);
    for (uint32_t i = 0; i < kLayerCount; ++i) {
        const Maps& maps = layers[i];
        const std::string name = kNames[i];
        require(maps.colour.size() == size_t(kSize) * kSize * 4 && maps.surface.size() == maps.colour.size(),
                name + " has the wrong size");
        glm::dvec3 mean = average(maps), want = meanColour(Layer(i));
        for (int k = 0; k < 3; ++k)
            require(std::abs(mean[k] - want[k]) < want[k] * 0.04, name + " drifted from its average colour");
        int low = 255, high = 0;
        double slopeX = 0, slopeZ = 0;
        for (size_t p = 0; p < maps.colour.size(); p += 4) {
            low = std::min(low, int(maps.colour[p + 3]));
            high = std::max(high, int(maps.colour[p + 3]));
            slopeX += maps.surface[p] - 127.5;
            slopeZ += maps.surface[p + 1] - 127.5;
        }
        require(low == 0 && high == 255, name + " does not use the full height range");
        // A tile that leans one way would shade the whole map as a slope.
        require(std::abs(slopeX) < 2.5 * kSize * kSize && std::abs(slopeZ) < 2.5 * kSize * kSize, name + " leans");
        checkSeam(maps.colour, kSize, 1, name + " colour");
        checkSeam(maps.colour, kSize, 3, name + " height");
        Maps again = load(Layer(i), directory);
        require(again.colour == maps.colour && again.surface == maps.surface, name + " is not deterministic");
    }

    // Lush British summer grass, in every world: yellow-green with little blue.
    // Straw and olive have too much red; mint has too much blue or too little red.
    auto lush = [](glm::dvec3 c, const std::string& name) {
        require(c.g / c.r > 1.55 && c.g / c.r < 2.05 && c.b / c.g < 0.24, name + " is not lush green");
    };
    lush(average(layers[Meadow]), "meadow");
    for (uint32_t seed = 0; seed < 3; ++seed) {
        Maps turf = layers[Turf];
        tint(turf, turfTint(seed));
        lush(average(turf), "turf palette " + std::to_string(seed));
    }
}

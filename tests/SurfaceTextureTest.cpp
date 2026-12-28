#include "scene/BarkTextureGenerator.h"
#include "scene/CrateTextureGenerator.h"
#include "scene/SurfaceMap.h"
#include "scene/TankWearMaps.h"

#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>

namespace {
void require(bool value, const std::string& message) {
    if (!value) throw std::runtime_error(message);
}

using Pixels = std::vector<uint8_t>;

float slope(uint8_t v) { return v / 255.0f * 2.0f - 1.0f; }

// Mean step in all channels between neighbours: inside, and across the seam.
void seamless(const Pixels& pixels, int size, const std::string& name) {
    double inside = 0, seam = 0;
    auto step = [&](int x0, int y0, int x1, int y1) {
        double sum = 0;
        for (int c = 0; c < 4; ++c)
            sum += std::abs(int(pixels[(size_t(y0) * size + x0) * 4 + c]) - int(pixels[(size_t(y1) * size + x1) * 4 + c]));
        return sum;
    };
    for (int i = 0; i < size; ++i) {
        seam += step(size - 1, i, 0, i) + step(i, size - 1, i, 0);
        for (int k = 1; k < 8; ++k) {
            const int at = size * k / 8;
            inside += (step(at - 1, i, at, i) + step(i, at - 1, i, at)) / 7.0;
        }
    }
    std::cout << name << ": step " << inside / size << " inside, " << seam / size << " across the seam\n";
    require(seam < inside * 1.35 + size * 0.5, name + ": tiles without a seam");
}

// Slopes must average out, or the whole surface would lean one way.
void level(const Pixels& surface, const std::string& name, float steepest) {
    double u = 0, v = 0, squares = 0;
    const size_t count = surface.size() / 4;
    for (size_t i = 0; i < count; ++i) {
        const float a = slope(surface[i * 4]), b = slope(surface[i * 4 + 1]);
        u += a, v += b, squares += a * a + b * b;
        require(surface[i * 4 + 3] > 0, name + ": marked as a map");
    }
    const double rough = std::sqrt(squares / count);
    std::cout << name << ": slope " << rough << "\n";
    require(std::abs(u / count) < 0.02 && std::abs(v / count) < 0.02, name + ": level on average");
    require(rough > 0.01 && rough < steepest, name + ": relief is visible but not harsh");
}
}  // namespace

int main() {
    // Packing: flat is flat, and a ramp has its own slope.
    constexpr int kSize = 16;
    std::vector<SurfaceMap::Texel> texels(kSize * kSize);
    const Pixels flat = SurfaceMap::pack(texels, kSize, true);
    require(std::abs(slope(flat[0])) < 0.01f && std::abs(slope(flat[1])) < 0.01f && flat[3] == 1, "flat stays flat");
    for (int i = 0; i < kSize * kSize; ++i) texels[i].height = 0.4f * float(i % kSize) / kSize;
    const Pixels ramp = SurfaceMap::pack(texels, kSize, false);
    const size_t middle = (kSize * 8 + 8) * 4;
    require(std::abs(slope(ramp[middle]) - 0.4f) < 0.01f && std::abs(slope(ramp[middle + 1])) < 0.01f, "a ramp slopes along U");
    require(SurfaceMap::kNone[3] == 0, "no map is told apart by its last channel");

    constexpr int kCrate = 256;
    const auto crate = CrateTextureGenerator::generate(kCrate);
    level(crate.surface, "crate", 0.6f);
    size_t metal = 0;
    for (size_t i = 0; i < crate.surface.size() / 4; ++i) {
        if (crate.surface[i * 4 + 3] < 100) continue;
        ++metal;
        const float u = float(i % kCrate) / kCrate;
        require(std::min(u, 1.0f - u) < 0.10f, "only nails are metal, and they go through the uprights");
    }
    require(metal > 100 && metal < kCrate * kCrate / 60, "a few small nails");

    using Species = TreeGenerator::Species;
    constexpr int kBark = 256;
    for (auto [species, name] : {std::pair{Species::Oak, "oak"}, {Species::Ash, "ash"}, {Species::Pine, "pine"}}) {
        const auto bark = BarkTextureGenerator::generate(kBark, species, 3);
        seamless(bark.colour, kBark, name);
        seamless(bark.surface, kBark, std::string(name) + " relief");
        level(bark.surface, name, 0.6f);
        for (size_t i = 0; i < bark.colour.size(); i += 4)
            require(bark.colour[i] < 130 && bark.colour[i + 2] <= bark.colour[i + 1], std::string(name) + ": a dull warm colour");
        require(bark.colour != BarkTextureGenerator::generate(kBark, species, 4).colour, "another tree differs");
        require(bark.colour == BarkTextureGenerator::generate(kBark, species, 3).colour, "the same tree does not");
    }

    for (auto [pixels, size, name] : {std::tuple{TankWearMaps::armour(512), 512, "armour"}, {TankWearMaps::metal(256), 256, "metal"}}) {
        seamless(pixels, size, name);
        level(pixels, name, 0.35f);
        double roughness = 0, bare = 0;
        for (size_t i = 0; i < pixels.size(); i += 4) roughness += pixels[i + 2], bare += pixels[i + 3];
        roughness /= pixels.size() / 4 * 255.0, bare /= pixels.size() / 4 * 255.0;
        std::cout << name << ": roughness " << roughness << ", bare " << bare << "\n";
        require(std::abs(roughness - 0.5) < 0.10, std::string(name) + ": keeps the part's own finish on average");
        // The shader keeps only a fifth of the armour's away from plate edges.
        require(bare < (std::string(name) == "armour" ? 0.12 : 0.55), std::string(name) + ": mostly still covered");
    }
}

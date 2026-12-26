#include "GroundMaterials.h"

#include <algorithm>
#include <cmath>
#include <future>
#include <memory>
#include <stdexcept>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STB_IMAGE_STATIC
#include <stb_image.h>

namespace GroundMaterials {

float encodeSrgb(float v) {
    v = glm::clamp(v, 0.0f, 1.0f);
    return v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1 / 2.4f) - 0.055f;
}

float decodeSrgb(float v) { return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); }

void blurTiled(std::vector<float>& map, int size, int radius) {
    radius = std::clamp(radius, 1, size / 2 - 1);
    std::vector<float> line(size);
    auto run = [&](size_t start, size_t step) {
        for (int i = 0; i < size; ++i) line[i] = map[start + i * step];
        double sum = 0;
        for (int i = -radius; i <= radius; ++i) sum += line[(i + size) % size];
        for (int i = 0; i < size; ++i) {
            map[start + i * step] = float(sum / (2 * radius + 1));
            sum += line[(i + radius + 1) % size] - line[(i - radius + size) % size];
        }
    };
    for (int pass = 0; pass < 2; ++pass)  // two box passes make a smooth, tent-shaped kernel
        for (int i = 0; i < size; ++i) {
            run(size_t(i) * size, 1);
            run(size_t(i), size_t(size));
        }
}

glm::vec3 meanColour(Layer layer) {
    // Lush British summer grass matched to a photo Luke supplied: a rich
    // yellow-green with very little blue. Lushness comes from that low blue, not
    // from starving red; straw, olive and mint all lose it. The meadow is the
    // sunniest of these, still inside the photo's range.
    switch (layer) {
        case Turf: return {0.105f, 0.180f, 0.034f};
        case Meadow: return {0.114f, 0.188f, 0.034f};
        case Mud: return {0.070f, 0.052f, 0.035f};
        case Soil: return {0.112f, 0.080f, 0.052f};
        case Gravel: return {0.150f, 0.138f, 0.118f};
        case Rock: return {0.130f, 0.125f, 0.110f};
        default: throw std::invalid_argument("unknown ground layer");
    }
}

Maps load(Layer layer, const std::string& directory) {
    const std::string path = directory + "/" + kNames[layer] + ".jpg";
    int width = 0, height = 0, channels = 0;
    std::unique_ptr<uint8_t, void (*)(void*)> pixels(stbi_load(path.c_str(), &width, &height, &channels, 4),
                                                     stbi_image_free);
    if (!pixels) throw std::runtime_error("cannot read ground texture " + path);
    if (width != kSize || height != kSize) throw std::runtime_error("ground texture has the wrong size: " + path);

    const size_t count = size_t(kSize) * kSize;
    Maps maps{std::vector<uint8_t>(pixels.get(), pixels.get() + count * 4), std::vector<uint8_t>(count * 4, 255)};

    // What stands proud catches the light, so brightness stands in for height
    // once large areas of light and dark are taken out. Coarser detail counts
    // for more: a pebble is taller than the grain on it.
    std::vector<float> fine(count);
    for (size_t p = 0; p < count; ++p)
        fine[p] = (0.30f * maps.colour[p * 4] + 0.59f * maps.colour[p * 4 + 1] + 0.11f * maps.colour[p * 4 + 2]) / 255.0f;
    std::vector<float> medium = fine;
    blurTiled(medium, kSize, 3);
    std::vector<float> coarse = medium;
    blurTiled(coarse, kSize, 9);
    std::vector<float> base = coarse;
    blurTiled(base, kSize, 40);
    std::vector<float> relief(count);
    for (size_t p = 0; p < count; ++p)
        relief[p] = 0.6f * (fine[p] - medium[p]) + 1.5f * (medium[p] - coarse[p]) + 2.0f * (coarse[p] - base[p]);

    // Scale to 0-1 by percentile, so one odd highlight cannot flatten the rest.
    std::vector<float> sorted = relief;
    auto percentile = [&](double q) {
        auto at = sorted.begin() + std::ptrdiff_t(q * double(count - 1));
        std::nth_element(sorted.begin(), at, sorted.end());
        return *at;
    };
    const float low = percentile(0.005), high = percentile(0.995);
    for (float& h : relief) h = glm::clamp((h - low) / std::max(high - low, 1e-4f), 0.0f, 1.0f);

    auto at = [&](int x, int y) { return relief[size_t((y + kSize) % kSize) * kSize + (x + kSize) % kSize]; };
    double squares = 0;
    std::vector<glm::vec2> slope(count);
    for (int y = 0; y < kSize; ++y)
        for (int x = 0; x < kSize; ++x) {
            glm::vec2& s = slope[size_t(y) * kSize + x];
            s = {at(x + 1, y) - at(x - 1, y), at(x, y + 1) - at(x, y - 1)};
            squares += glm::dot(s, s);
        }
    // Root-mean-square gradient. Gentle, as the pictures carry some shading.
    static constexpr float kRelief[kLayerCount] = {0.24f, 0.26f, 0.20f, 0.28f, 0.34f, 0.32f};
    const float slopeScale = kRelief[layer] / float(std::sqrt(squares / double(count)));

    auto byte = [](float value) { return uint8_t(std::lround(glm::clamp(value, 0.0f, 1.0f) * 255)); };
    for (size_t p = 0; p < count; ++p) {
        const float h = relief[p];
        float roughness = 0.90f - 0.12f * h;                           // grass: glossier tips
        if (layer == Mud) roughness = glm::mix(0.34f, 0.74f, glm::smoothstep(0.25f, 0.70f, h));  // wet hollows
        else if (layer == Soil) roughness = 0.92f;
        else if (layer == Gravel) roughness = glm::mix(0.90f, 0.70f, h);
        else if (layer == Rock) roughness = 0.78f;
        maps.colour[p * 4 + 3] = byte(h);
        maps.surface[p * 4] = byte(0.5f + 0.5f * slope[p].x * slopeScale);
        maps.surface[p * 4 + 1] = byte(0.5f + 0.5f * slope[p].y * slopeScale);
        maps.surface[p * 4 + 2] = byte(roughness);
    }
    return maps;
}

std::array<Maps, kLayerCount> loadAll(const std::string& directory) {
    std::array<std::future<Maps>, kLayerCount> jobs;
    for (uint32_t i = 0; i < kLayerCount; ++i) jobs[i] = std::async(std::launch::async, load, Layer(i), directory);
    std::array<Maps, kLayerCount> layers;
    for (uint32_t i = 0; i < kLayerCount; ++i) layers[i] = jobs[i].get();
    return layers;
}

glm::vec3 turfTint(uint32_t seed) {
    const glm::vec3 mean = meanColour(Turf);
    switch (seed % 3) {
        case 1: return glm::vec3(0.084f, 0.156f, 0.034f) / mean;  // deeper growth
        case 2: return glm::vec3(0.099f, 0.194f, 0.034f) / mean;  // fresh pasture
        default: return glm::vec3(1);
    }
}

void tint(Maps& maps, glm::vec3 scale) {
    for (int k = 0; k < 3; ++k) {
        std::array<uint8_t, 256> table;
        for (int i = 0; i < 256; ++i)
            table[i] = uint8_t(std::lround(encodeSrgb(decodeSrgb(i / 255.0f) * scale[k]) * 255));
        for (size_t p = k; p < maps.colour.size(); p += 4) maps.colour[p] = table[maps.colour[p]];
    }
}

}  // namespace GroundMaterials

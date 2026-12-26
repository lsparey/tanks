// Turns ground pictures into the tiles in assets/ground:
//   prepare_ground_textures <source dir> <output dir>
// Reads turf, meadow, mud, soil, gravel and rock .png (square, top-down, flat
// light) and writes a .jpg of each that tiles, has no broad shading of its own,
// and averages the colour GroundMaterials::meanColour asks for.
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image.h>
#include <stb_image_write.h>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#include "scene/GroundMaterials.h"

namespace {
using Pixels = std::vector<glm::vec3>;

struct Image {
    int width, height;
    Pixels p;
    glm::vec3& at(int x, int y) { return p[size_t(y) * width + x]; }
};

Image transpose(Image& in) {
    Image out{in.height, in.width, Pixels(in.p.size())};
    for (int y = 0; y < in.height; ++y)
        for (int x = 0; x < in.width; ++x) out.at(y, x) = in.at(x, y);
    return out;
}

// Makes the image repeat horizontally by overlapping its two ends and cutting
// between them along the path where they already match best.
Image wrapHorizontally(Image& in, int overlap, bool closedPath) {
    const int period = in.width - overlap, rows = in.height;
    std::vector<float> cost(size_t(rows) * overlap);
    auto difference = [&](int x, int y) {
        glm::vec3 d = glm::sqrt(in.at(x, y)) - glm::sqrt(in.at(x + period, y));
        return glm::dot(d, d) + 1e-4f;
    };
    // A closed path starts and ends at the same place, so the cut itself tiles.
    const int margin = 6, middle = overlap / 2;
    for (int y = 0; y < rows; ++y)
        for (int x = 0; x < overlap; ++x) {
            float best = 0;
            if (y) {
                best = 1e30f;
                for (int k = std::max(0, x - 1); k <= std::min(overlap - 1, x + 1); ++k)
                    best = std::min(best, cost[size_t(y - 1) * overlap + k]);
            } else if (closedPath && x != middle) best = 1e30f;
            if (x < margin || x >= overlap - margin) best = 1e30f;
            cost[size_t(y) * overlap + x] = best + difference(x, y);
        }
    Image out{period, rows, Pixels(size_t(period) * rows)};
    int cut = middle;
    if (!closedPath) {
        auto last = cost.end() - overlap;
        cut = int(std::min_element(last, cost.end()) - last);
    }
    for (int y = rows - 1; y >= 0; --y) {
        for (int x = 0; x < period; ++x) {
            out.at(x, y) = in.at(x, y);
            if (x < overlap)
                out.at(x, y) = glm::mix(in.at(x + period, y), in.at(x, y), glm::smoothstep(-3.0f, 3.0f, float(x - cut)));
        }
        if (!y) break;
        int next = cut;
        for (int k = std::max(0, cut - 1); k <= std::min(overlap - 1, cut + 1); ++k)
            if (cost[size_t(y - 1) * overlap + k] < cost[size_t(y - 1) * overlap + next]) next = k;
        cut = next;
    }
    return out;
}

Image resize(Image& in, int size) {
    Image out{size, size, Pixels(size_t(size) * size)};
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) {
            float sx = (x + 0.5f) * in.width / size - 0.5f, sy = (y + 0.5f) * in.height / size - 0.5f;
            int x0 = int(std::floor(sx)), y0 = int(std::floor(sy));
            auto at = [&](int i, int j) { return in.at((i + in.width) % in.width, (j + in.height) % in.height); };
            out.at(x, y) = glm::mix(glm::mix(at(x0, y0), at(x0 + 1, y0), sx - x0),
                                    glm::mix(at(x0, y0 + 1), at(x0 + 1, y0 + 1), sx - x0), sy - y0);
        }
    return out;
}

float luminance(glm::vec3 c) { return glm::dot(c, glm::vec3(0.2126f, 0.7152f, 0.0722f)); }

void prepare(const std::string& from, const std::string& to, GroundMaterials::Layer layer) {
    int w, h, channels;
    uint8_t* bytes = stbi_load(from.c_str(), &w, &h, &channels, 3);
    if (!bytes) throw std::runtime_error("cannot read " + from);
    Image image{w, h, Pixels(size_t(w) * h)};
    for (size_t i = 0; i < image.p.size(); ++i)
        for (int k = 0; k < 3; ++k) image.p[i][k] = GroundMaterials::decodeSrgb(bytes[i * 3 + k] / 255.0f);
    stbi_image_free(bytes);

    const int overlap = w / 8;
    image = wrapHorizontally(image, overlap, false);
    image = transpose(image);
    image = wrapHorizontally(image, overlap, true);
    image = transpose(image);
    const int size = GroundMaterials::kSize;
    image = resize(image, size);

    // Broad light and dark areas would show the tile repeating across a field.
    std::vector<float> broad(image.p.size());
    float average = 0;
    for (size_t i = 0; i < broad.size(); ++i) average += broad[i] = luminance(image.p[i]);
    average /= float(broad.size());
    // Tufts line up into rows more readily than anything on bare ground.
    const bool grass = layer == GroundMaterials::Turf || layer == GroundMaterials::Meadow;
    GroundMaterials::blurTiled(broad, size, size / (grass ? 30 : 16));
    for (size_t i = 0; i < broad.size(); ++i) image.p[i] *= std::pow(average / broad[i], 0.8f);

    const glm::vec3 want = GroundMaterials::meanColour(layer);
    if (grass) {
        // The pictures' greens are far too vivid, with next to no blue to scale
        // up. Keep their light and shade and some of their red variation, and
        // take the hue from the palette.
        double red = 0, green = 0;
        for (auto& c : image.p) { red += c.r; green += c.g; }
        const float ratio = float(red / green);
        for (auto& c : image.p) {
            float warmth = glm::clamp(c.r / std::max(c.g, 1e-3f) / ratio, 0.5f, 1.9f);
            c = want * (c.g + 0.004f) * glm::vec3(glm::mix(1.0f, warmth, 0.4f), 1.0f, glm::mix(1.0f, warmth, 0.2f));
        }
    }
    // Clipping and JPEG rounding move the mean a little, so settle it in passes.
    for (int pass = 0; pass < 4; ++pass) {
        glm::dvec3 sum(0);
        for (auto& c : image.p) sum += glm::dvec3(c = glm::clamp(c, 0.0f, 1.0f));
        for (auto& c : image.p) c *= want / glm::vec3(sum / double(image.p.size()));
    }
    std::vector<uint8_t> out(image.p.size() * 3);
    for (size_t i = 0; i < image.p.size(); ++i)
        for (int k = 0; k < 3; ++k) out[i * 3 + k] = uint8_t(std::lround(GroundMaterials::encodeSrgb(image.p[i][k]) * 255));
    if (!stbi_write_jpg(to.c_str(), size, size, 3, out.data(), 92)) throw std::runtime_error("cannot write " + to);
}
}  // namespace

int main(int argc, char** argv) try {
    if (argc != 3) throw std::runtime_error("usage: prepare_ground_textures <source dir> <output dir>");
    for (uint32_t i = 0; i < GroundMaterials::kLayerCount; ++i) {
        const std::string name = GroundMaterials::kNames[i];
        prepare(std::string(argv[1]) + "/" + name + ".png", std::string(argv[2]) + "/" + name + ".jpg", GroundMaterials::Layer(i));
        std::cout << name << '\n';
    }
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}

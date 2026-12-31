#include "PlantGeometry.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <random>
#include <vector>

namespace {
constexpr float kPi = 3.14159265f;
const glm::vec3 kUp(0.0f, 1.0f, 0.0f);

struct Builder {
    Mesh::Geometry mesh;

    uint32_t add(glm::vec3 position, glm::vec3 normal, glm::vec3 color, float open, float thin) {
        mesh.vertices.push_back({position, glm::normalize(normal), color, {open, thin}});
        return static_cast<uint32_t>(mesh.vertices.size() - 1);
    }
    void triangle(uint32_t a, uint32_t b, uint32_t c) {
        mesh.indices.insert(mesh.indices.end(), {a, b, c});
    }
    // Wound both ways: the pipelines cull back faces, and a leaf has two sides.
    void sheet(uint32_t a, uint32_t b, uint32_t c) {
        triangle(a, b, c);
        triangle(a, c, b);
    }
};

float between(std::mt19937& rng, float low, float high) {
    return std::uniform_real_distribution<float>(low, high)(rng);
}

glm::vec3 anyDirection(std::mt19937& rng, float lowestY) {
    float y = between(rng, lowestY, 1.0f), angle = between(rng, 0.0f, 2.0f * kPi);
    float r = std::sqrt(std::max(0.0f, 1.0f - y * y));
    return {r * std::cos(angle), y, r * std::sin(angle)};
}

glm::vec3 perpendicular(glm::vec3 direction) {
    glm::vec3 other = std::abs(direction.y) < 0.9f ? kUp : glm::vec3(1.0f, 0.0f, 0.0f);
    return glm::normalize(glm::cross(direction, other));
}

// One leaf, folded a little along its middle. outward is where the bush faces
// here: leaning the normal that way lets light flow over the whole bush.
void leaf(Builder& b, glm::vec3 base, glm::vec3 along, glm::vec3 face, glm::vec3 outward, float length,
          float width, glm::vec3 color, float open) {
    along = glm::normalize(along);
    glm::vec3 side = glm::normalize(glm::cross(along, face));
    face = glm::cross(side, along);
    glm::vec3 middle = base + along * length * 0.42f + face * width * 0.22f;
    uint32_t root = b.add(base, face + outward, color * 0.85f, open * 0.75f, 1.0f);
    uint32_t left = b.add(middle - side * width * 0.5f, face + side * 0.35f + outward, color, open, 1.0f);
    uint32_t right = b.add(middle + side * width * 0.5f, face - side * 0.35f + outward, color, open, 1.0f);
    uint32_t tip = b.add(base + along * length, face + outward, color * 1.12f, std::min(open * 1.12f, 1.0f), 1.0f);
    b.sheet(root, right, tip);
    b.sheet(root, tip, left);
}

// A closed, dark filling, so nothing is seen straight through the leaves.
void core(Builder& b, glm::vec3 center, glm::vec3 radii, glm::vec3 color) {
    constexpr int kRings = 4, kSides = 8;
    uint32_t first = static_cast<uint32_t>(b.mesh.vertices.size());
    for (int ring = 0; ring <= kRings; ++ring) {
        float v = kPi * ring / kRings;
        for (int i = 0; i < kSides; ++i) {
            float u = 2.0f * kPi * i / kSides;
            glm::vec3 n(std::sin(v) * std::cos(u), std::cos(v), std::sin(v) * std::sin(u));
            glm::vec3 p = center + n * radii;
            p.y = std::max(p.y, 0.0f);
            b.add(p, n, color, 0.10f + 0.20f * std::max(n.y, 0.0f), 0.0f);
        }
    }
    for (int ring = 0; ring < kRings; ++ring)
        for (int i = 0; i < kSides; ++i) {
            uint32_t a = first + ring * kSides + i, c = first + ring * kSides + (i + 1) % kSides;
            b.triangle(a, c, a + kSides);
            b.triangle(c, c + kSides, a + kSides);
        }
}

// A round stem or seed head: rings of a radius each, along a line.
template <size_t N>
void rod(Builder& b, glm::vec3 from, glm::vec3 to, const std::array<glm::vec2, N>& profile, int sides,
         glm::vec3 color, float openLow, float openHigh) {
    glm::vec3 axis = glm::normalize(to - from), x = perpendicular(axis), z = glm::cross(axis, x);
    uint32_t first = static_cast<uint32_t>(b.mesh.vertices.size());
    for (const glm::vec2& ring : profile)  // x: place along the line, y: radius
        for (int i = 0; i < sides; ++i) {
            float u = 2.0f * kPi * i / sides;
            glm::vec3 n = x * std::cos(u) + z * std::sin(u);
            b.add(glm::mix(from, to, ring.x) + n * ring.y, n + axis * 0.15f, color,
                  glm::mix(openLow, openHigh, ring.x), 0.0f);
        }
    for (uint32_t ring = 0; ring + 1 < N; ++ring)
        for (int i = 0; i < sides; ++i) {
            uint32_t a = first + ring * sides + i, c = first + ring * sides + (i + 1) % sides;
            b.triangle(a, c, a + sides);
            b.triangle(c, c + sides, a + sides);
        }
}
}  // namespace

Mesh::Geometry PlantGeometry::shrub(int variant, int lod) {
    // Two each of rounded, tall and sprawling: how wide and high the bush is,
    // how large its leaves are, and their colour.
    struct Kind {
        float spread, height, leaf;
        glm::vec3 color;
    };
    constexpr float kLength = 0.068f;
    static const Kind kinds[] = {
        {0.40f, 0.72f, 1.0f, {0.066f, 0.114f, 0.020f}},   // hawthorn-like
        {0.30f, 0.95f, 0.9f, {0.056f, 0.102f, 0.022f}},   // tall
        {0.52f, 0.50f, 1.25f, {0.076f, 0.124f, 0.020f}},  // bramble-like
    };
    const Kind& kind = kinds[variant % 3];
    std::mt19937 rng(static_cast<uint32_t>(variant) * 7919u + 101u);

    struct Lobe {
        glm::vec3 center, radii;
    };
    std::vector<Lobe> lobes;
    lobes.push_back({{0.0f, kind.height * 0.46f, 0.0f},
                     {kind.spread * 0.66f, kind.height * 0.48f, kind.spread * 0.66f}});
    const int lobeCount = 6;
    float turn = between(rng, 0.0f, 2.0f * kPi);
    for (int i = 0; i < lobeCount; ++i) {
        float angle = turn + 2.0f * kPi * i / lobeCount + between(rng, -0.4f, 0.4f);
        float out = kind.spread * between(rng, 0.40f, 0.72f);
        float size = kind.spread * between(rng, 0.34f, 0.52f);
        // Alternate lobes hang to the ground, so the bush stands on it.
        float rise = kind.height * (i % 2 ? between(rng, 0.40f, 0.62f) : between(rng, 0.18f, 0.30f));
        lobes.push_back({{std::cos(angle) * out, rise, std::sin(angle) * out},
                         {size, i % 2 ? size * between(rng, 0.8f, 1.1f) : rise * 1.35f, size}});
    }

    Builder b;
    for (const Lobe& lobe : lobes) core(b, lobe.center, lobe.radii * glm::vec3(0.66f, 0.74f, 0.66f), kind.color * 0.75f);

    // Twigs grow out of the lobes with leaves along each side. Every level of
    // detail walks the same twigs, keeping some of their leaves and enlarging
    // those to cover what the others did.
    constexpr int kTwigs = 483, kLeaves = 6;
    constexpr int keepTwig[] = {1, 1, 2}, keepLeaf[] = {1, 2, 3};
    constexpr float enlarge[] = {1.0f, 1.45f, 2.4f};
    for (int i = 0; i < kTwigs; ++i) {
        // Spaced evenly over each lobe in a spiral, then nudged, so that no
        // bald patch shows the filling.
        const int lobeTotal = static_cast<int>(lobes.size()), perLobe = kTwigs / lobeTotal;
        const Lobe& lobe = lobes[i % lobeTotal];
        float y = 1.0f - 1.8f * (i / lobeTotal + 0.5f) / perLobe, around = (i / lobeTotal) * 2.39996f + i % lobeTotal;
        float r = std::sqrt(std::max(0.0f, 1.0f - y * y));
        glm::vec3 outward = glm::normalize(glm::vec3(r * std::cos(around), y, r * std::sin(around)) +
                                           anyDirection(rng, -1.0f) * 0.12f);
        glm::vec3 start = lobe.center + outward * lobe.radii * 0.78f;
        glm::vec3 direction = glm::normalize(outward + kUp * 0.45f + anyDirection(rng, -1.0f) * 0.45f);
        float length = kind.leaf * between(rng, 0.10f, 0.20f);
        float shade = between(rng, 0.72f, 1.22f), hue = between(rng, -0.12f, 0.12f);
        float roll = between(rng, 0.0f, 2.0f * kPi);
        bool buried = start.y < 0.01f;
        for (const Lobe& other : lobes) {
            if (&other == &lobe) continue;
            glm::vec3 q = (start - other.center) / other.radii;
            buried = buried || glm::dot(q, q) < 0.55f;
        }
        glm::vec3 across = perpendicular(direction), over = glm::cross(direction, across);
        for (int j = 0; j < kLeaves; ++j) {
            float along = (j + 0.6f) / kLeaves;
            float angle = roll + j * 2.4f;  // spirals up the twig
            float size = kind.leaf * kLength * between(rng, 0.75f, 1.2f), droop = between(rng, -0.25f, 0.35f);
            if (buried || i % keepTwig[lod] != 0 || (j + i) % keepLeaf[lod] != 0) continue;
            glm::vec3 spoke = across * std::cos(angle) + over * std::sin(angle);
            glm::vec3 at = start + direction * length * along;
            glm::vec3 grows = spoke + direction * (0.35f + 0.8f * along) + kUp * droop;
            glm::vec3 face = kUp * 0.8f + outward * 0.7f + direction * 0.3f - spoke * 0.2f;
            // Young leaves at the tips are paler and yellower.
            glm::vec3 color = kind.color * shade * glm::vec3(1.0f + hue, 1.0f, 1.0f - hue) *
                              glm::mix(glm::vec3(0.85f), glm::vec3(1.45f, 1.30f, 1.05f), along * along);
            float height = std::clamp(at.y / kind.height, 0.0f, 1.0f);
            float open = (0.38f + 0.62f * along) * (0.50f + 0.50f * height) * (outward.y < 0.0f ? 0.85f : 1.0f);
            float length2 = size * enlarge[lod];
            leaf(b, at, grows, face, outward * 0.9f, length2, length2 * 0.58f, color, open);
            for (size_t v = b.mesh.vertices.size() - 4; v < b.mesh.vertices.size(); ++v)
                b.mesh.vertices[v].position.y = std::max(b.mesh.vertices[v].position.y, 0.0f);
        }
    }
    return b.mesh;
}

Mesh::Geometry PlantGeometry::hedge(int variant, int lod) {
    const glm::vec3 base = variant % 2 ? glm::vec3(0.054f, 0.096f, 0.020f) : glm::vec3(0.064f, 0.108f, 0.021f);
    std::mt19937 rng(static_cast<uint32_t>(variant) * 9973u + 577u);
    // Clumps in a row, squarer than a bush: hedges are cut most years.
    struct Clump {
        glm::vec3 center, radii;
    };
    std::array<Clump, 4> clumps;
    for (int i = 0; i < 4; ++i) {
        const float tall = between(rng, 0.84f, 1.02f);
        clumps[i] = {{-0.72f + 0.48f * i + between(rng, -0.06f, 0.06f), tall * 0.46f, between(rng, -0.07f, 0.07f)},
                     {between(rng, 0.36f, 0.44f), tall * 0.54f, between(rng, 0.42f, 0.54f)}};
    }
    auto square = [](glm::vec3 d) {
        auto fill = [](float v, float power) { return std::copysign(std::pow(std::abs(v), power), v); };
        return glm::vec3(d.x, fill(d.y, 0.72f), fill(d.z, 0.72f));
    };
    Builder b;
    if (lod < 4)
        for (const Clump& clump : clumps) core(b, clump.center, clump.radii * glm::vec3(1.05f, 0.80f, 0.72f), base * 0.70f);
    else  // a few pixels high: one filling to each pair
        for (int i : {0, 2})
            core(b, (clumps[i].center + clumps[i + 1].center) * 0.5f,
                 (clumps[i].radii + clumps[i + 1].radii) * 0.5f * glm::vec3(1.55f, 0.82f, 0.74f), base * 0.70f);

    constexpr int kTwigs = 640, kLeaves = 5;
    constexpr float keep[] = {1.0f, 0.40f, 0.13f, 0.045f, 0.024f}, enlarge[] = {1.0f, 1.50f, 2.55f, 4.2f, 5.4f};
    for (int i = 0; i < kTwigs; ++i) {
        const Clump& clump = clumps[i % 4];
        const float y = 1.0f - 1.75f * (i / 4 + 0.5f) / (kTwigs / 4), around = (i / 4) * 2.39996f + i % 4;
        const float r = std::sqrt(std::max(0.0f, 1.0f - y * y));
        const glm::vec3 outward = glm::normalize(glm::vec3(r * std::cos(around), y, r * std::sin(around)) +
                                                 anyDirection(rng, -1.0f) * 0.14f);
        const glm::vec3 start = clump.center + square(outward) * clump.radii * 0.86f;
        const glm::vec3 direction = glm::normalize(outward + kUp * 0.40f + anyDirection(rng, -1.0f) * 0.45f);
        // Here and there a shoot has got away since the last cut.
        const float length = between(rng, 0.0f, 1.0f) < 0.05f ? between(rng, 0.22f, 0.34f) : between(rng, 0.09f, 0.18f);
        const float shade = between(rng, 0.72f, 1.22f), hue = between(rng, -0.12f, 0.12f), roll = between(rng, 0.0f, 2.0f * kPi);
        bool buried = start.y < 0.01f;
        for (const Clump& other : clumps) {
            if (&other == &clump) continue;
            const glm::vec3 q = (start - other.center) / other.radii;
            buried = buried || glm::dot(q, q) < 0.60f;
        }
        const glm::vec3 across = perpendicular(direction), over = glm::cross(direction, across);
        for (int j = 0; j < kLeaves; ++j) {
            const float along = (j + 0.6f) / kLeaves, angle = roll + j * 2.4f;
            const float size = 0.088f * between(rng, 0.75f, 1.2f), droop = between(rng, -0.25f, 0.35f);
            // Each level keeps some of the leaves of the one before.
            if (between(rng, 0.0f, 1.0f) > keep[lod] || buried) continue;
            const glm::vec3 spoke = across * std::cos(angle) + over * std::sin(angle);
            // Larger leaves are set further in, to keep the outline.
            const glm::vec3 at = start + direction * length * along - outward * 0.028f * (enlarge[lod] - 1.0f);
            const glm::vec3 grows = spoke + direction * (0.35f + 0.8f * along) + kUp * droop;
            const glm::vec3 face = kUp * 0.8f + outward * 0.7f + direction * 0.3f - spoke * 0.2f;
            const glm::vec3 color = base * shade * glm::vec3(1.0f + hue, 1.0f, 1.0f - hue) *
                                    glm::mix(glm::vec3(0.85f), glm::vec3(1.40f, 1.28f, 1.05f), along * along);
            const float open = (0.38f + 0.62f * along) * (0.48f + 0.52f * std::clamp(at.y, 0.0f, 1.0f)) *
                               (outward.y < 0.0f ? 0.85f : 1.0f);
            const float grown = size * enlarge[lod];
            leaf(b, at, grows, face, outward * 0.9f, grown, grown * 0.58f, color, open);
            for (size_t v = b.mesh.vertices.size() - 4; v < b.mesh.vertices.size(); ++v)
                b.mesh.vertices[v].position.y = std::clamp(b.mesh.vertices[v].position.y, 0.0f, 1.22f);
        }
    }
    return b.mesh;
}

Mesh::Geometry PlantGeometry::reeds(int variant, int lod) {
    static const glm::vec3 kinds[] = {
        {0.066f, 0.118f, 0.024f}, {0.082f, 0.134f, 0.026f}, {0.098f, 0.140f, 0.034f}};
    const glm::vec3 green = kinds[variant % 3];
    const glm::vec3 straw(0.235f, 0.195f, 0.090f);
    std::mt19937 rng(static_cast<uint32_t>(variant) * 6271u + 331u);
    Builder b;

    // Blades keep about the same total width at every level of detail.
    constexpr int kBlades = 34;
    constexpr int keep[] = {1, 2, 4}, segments[] = {5, 3, 2};
    constexpr float widen[] = {1.0f, 1.9f, 3.4f};
    for (int i = 0; i < kBlades; ++i) {
        float angle = between(rng, 0.0f, 2.0f * kPi), out = 0.22f * std::sqrt(between(rng, 0.0f, 1.0f));
        glm::vec3 base(std::cos(angle) * out, 0.0f, std::sin(angle) * out);
        // The outer blades lean away from the middle, and long ones arch over.
        float tall = between(rng, 0.45f, 1.0f) * (1.08f - out * 1.2f);
        float heading = angle + between(rng, -0.9f, 0.9f);
        glm::vec3 leans(std::cos(heading), 0.0f, std::sin(heading));
        float lean = 0.05f + out * between(rng, 0.4f, 1.1f);
        float arch = between(rng, 0.0f, 1.0f);
        arch = 0.20f * arch * arch * arch;
        float width = between(rng, 0.014f, 0.024f) * widen[lod], twist = between(rng, 0.0f, kPi);
        float shade = between(rng, 0.75f, 1.25f), dry = between(rng, 0.0f, 1.0f);
        dry = dry > 0.86f ? 0.85f : dry * 0.15f;  // a few died last year
        if (i % keep[lod] != 0) continue;

        uint32_t left = 0, right = 0;
        for (int s = 0; s <= segments[lod]; ++s) {
            float t = float(s) / segments[lod];
            glm::vec3 p = base + leans * (lean * t + arch * t * t * t) +
                          kUp * (tall * (t - arch * 1.1f * t * t * t));
            glm::vec3 slope = leans * (lean + 3.0f * arch * t * t) + kUp * tall * (1.0f - 3.3f * arch * t * t);
            float turned = twist + t * 0.9f;
            glm::vec3 side(std::cos(turned), 0.0f, std::sin(turned));
            side = glm::normalize(side - slope * glm::dot(side, slope) / glm::dot(slope, slope));
            glm::vec3 normal = glm::cross(side, slope);
            float taper = t < 0.35f ? 0.75f + 0.25f * t / 0.35f : std::sqrt(std::max(0.0f, (1.0f - t) / 0.65f));
            // Straw-coloured where it leaves the water, and at some tips.
            float straws = std::clamp(dry + 0.55f * std::max(0.0f, 1.0f - t * 6.0f) +
                                      0.35f * std::max(0.0f, t * 4.0f - 3.0f), 0.0f, 1.0f);
            glm::vec3 color = glm::mix(green, straw, straws) * shade * glm::mix(0.85f, 1.2f, t);
            float open = 0.22f + 0.78f * std::min(t * 1.5f, 1.0f);
            glm::vec3 half = side * width * 0.5f * taper;
            uint32_t nextLeft = b.add(p - half, normal, color, open, 1.0f);
            uint32_t nextRight = b.add(p + half, normal, color, open, 1.0f);
            if (s > 0) {
                b.sheet(left, right, nextLeft);
                if (s < segments[lod]) b.sheet(right, nextRight, nextLeft);
            }
            left = nextLeft;
            right = nextRight;
        }
    }

    // Bulrushes: a round brown head near the top of a stem, with a thin spike
    // left above it.
    const int heads = 2 + variant % 3;
    const int sides = lod == 0 ? 7 : lod == 1 ? 5 : 3;
    const float thick = lod == 0 ? 1.0f : lod == 1 ? 1.25f : 1.7f;
    for (int i = 0; i < heads; ++i) {
        float angle = between(rng, 0.0f, 2.0f * kPi), out = between(rng, 0.02f, 0.14f);
        glm::vec3 base(std::cos(angle) * out, 0.0f, std::sin(angle) * out);
        glm::vec3 top = base * between(rng, 1.3f, 2.4f) + kUp * between(rng, 0.92f, 1.20f);
        float shade = between(rng, 0.8f, 1.2f), length = between(rng, 0.10f, 0.15f);
        glm::vec3 axis = glm::normalize(top - base);
        glm::vec3 headBase = top - axis * (length + 0.06f), headTop = top - axis * 0.06f;
        rod<2>(b, base, headBase, {{{0.0f, 0.0050f * thick}, {1.0f, 0.0036f * thick}}}, lod == 0 ? 5 : 3,
               green * 0.95f, 0.25f, 0.9f);
        rod<5>(b, headBase, headTop,
               {{{0.0f, 0.003f * thick}, {0.06f, 0.0125f * thick}, {0.5f, 0.0145f * thick},
                 {0.94f, 0.0120f * thick}, {1.0f, 0.002f * thick}}},
               sides, glm::vec3(0.165f, 0.088f, 0.040f) * shade, 0.8f, 1.0f);
        if (lod == 0) rod<2>(b, headTop, top, {{{0.0f, 0.0026f}, {1.0f, 0.0006f}}}, 3, straw * 0.7f, 1.0f, 1.0f);
    }
    return b.mesh;
}

Mesh::Geometry PlantGeometry::lilies(int variant, int lod) {
    std::mt19937 rng(static_cast<uint32_t>(variant) * 7177u + 59u);
    Builder b;
    const int sides = lod == 0 ? 14 : lod == 1 ? 8 : 5;
    std::vector<glm::vec3> pads; // centre x and z, radius
    for (int attempt = 0; attempt < 60 && pads.size() < 13; ++attempt) {
        const float angle = between(rng, 0.0f, 2.0f * kPi), radius = between(rng, 0.075f, 0.145f);
        const float out = (kLilyRadius - radius) * std::sqrt(between(rng, 0.0f, 1.0f));
        const glm::vec3 pad(std::cos(angle) * out, std::sin(angle) * out, radius);
        // Leaves jostle at their edges but do not lie on top of each other.
        bool clear = true;
        for (const glm::vec3& other : pads)
            clear = clear && glm::distance(glm::vec2(pad), glm::vec2(other)) > (pad.z + other.z) * 0.88f;
        if (clear) pads.push_back(pad);
    }
    for (size_t i = 0; i < pads.size(); ++i) {
        const float notch = between(rng, 0.0f, 2.0f * kPi), shade = between(rng, 0.8f, 1.2f), age = between(rng, 0.0f, 1.0f);
        glm::vec3 color = glm::mix(glm::vec3(0.052f, 0.118f, 0.026f), glm::vec3(0.085f, 0.140f, 0.028f), between(rng, 0.0f, 1.0f)) * shade;
        if (age > 0.90f) color = glm::vec3(0.170f, 0.135f, 0.040f) * shade; // yellowing
        // Each a touch higher than the last, so edges that meet do not flicker.
        const float height = 0.002f + 0.0012f * float(i);
        const glm::vec3 centre(pads[i].x, height, pads[i].y);
        const uint32_t middle = b.add(centre, kUp, color * 1.18f, 0.80f, 0.0f);
        // Round but for the slit from the stem to the edge.
        const float slit = 0.24f;
        uint32_t last = 0;
        for (int s = 0; s <= sides; ++s) {
            const float turn = notch + slit + (2.0f * kPi - 2.0f * slit) * float(s) / float(sides);
            const glm::vec3 way(std::cos(turn), 0.0f, std::sin(turn));
            const float edge = pads[i].z * (0.97f + 0.03f * std::sin(turn * 5.0f + float(i)));
            const uint32_t next = b.add(centre + way * edge + kUp * 0.003f, kUp - way * 0.10f,
                                        glm::mix(color, glm::vec3(0.115f, 0.075f, 0.030f), 0.25f), 0.72f, 0.0f);
            if (s > 0) b.triangle(middle, next, last);
            last = next;
        }
    }
    // White flowers just clear of the water: rings of pointed petals round a yellow middle.
    const int flowers = variant % 3;
    for (int f = 0; f < flowers; ++f) {
        const float angle = between(rng, 0.0f, 2.0f * kPi), out = between(rng, 0.1f, 0.42f), size = between(rng, 0.050f, 0.068f);
        const glm::vec3 centre(std::cos(angle) * out, 0.022f, std::sin(angle) * out);
        const int petals = lod == 0 ? 9 : lod == 1 ? 6 : 4;
        for (int ring = 0; ring < (lod == 2 ? 1 : 2); ++ring)
            for (int p = 0; p < petals; ++p) {
                const float turn = 2.0f * kPi * (float(p) + 0.5f * float(ring)) / float(petals) + angle;
                const glm::vec3 way(std::cos(turn), 0.0f, std::sin(turn));
                const glm::vec3 along = way * (ring == 0 ? 1.0f : 0.62f) + kUp * (ring == 0 ? 0.30f : 0.85f);
                leaf(b, centre, along, glm::normalize(kUp - way * 0.5f), kUp, size, size * (lod == 0 ? 0.42f : 0.75f),
                     glm::vec3(0.68f, 0.67f, 0.62f), 0.95f);
            }
        const float r = size * 0.24f;
        const uint32_t top = b.add(centre + kUp * (r + 0.004f), kUp, glm::vec3(0.62f, 0.42f, 0.05f), 1.0f, 0.0f);
        const int round = lod == 0 ? 6 : 3;
        uint32_t last = 0;
        for (int s = 0; s <= round; ++s) {
            const float turn = 2.0f * kPi * float(s) / float(round);
            const glm::vec3 way(std::cos(turn), 0.0f, std::sin(turn));
            const uint32_t next = b.add(centre + way * r + kUp * 0.006f, way + kUp, glm::vec3(0.55f, 0.34f, 0.04f), 0.9f, 0.0f);
            if (s > 0) b.triangle(top, next, last);
            last = next;
        }
    }
    return b.mesh;
}

namespace {
// Each level of detail keeps one in this many leaves, widened to match.
constexpr int kWeedKeep[] = {1, 2, 4};
constexpr float kWeedWiden[] = {1.0f, 1.55f, 2.3f};

// A long leaf that arches over, folded along its middle: docks and thistles.
void archingLeaf(Builder& b, glm::vec3 base, glm::vec3 out, float rise, float length, float width, float droop,
                 int segments, glm::vec3 color, float open) {
    const glm::vec3 side = glm::normalize(glm::cross(out, kUp));
    uint32_t last[3] = {};
    for (int s = 0; s <= segments; ++s) {
        const float t = float(s) / segments;
        const glm::vec3 p = base + length * (out * (t * std::cos(rise)) + kUp * (t * std::sin(rise) - droop * t * t));
        const glm::vec3 slope = glm::normalize(out * std::cos(rise) + kUp * (std::sin(rise) - 2.0f * droop * t));
        const glm::vec3 face = glm::normalize(glm::cross(side, slope));
        const float half = width * 0.5f * std::pow(std::max(std::sin(kPi * (0.10f + 0.90f * t)), 0.0f), 0.7f);
        const glm::vec3 fold = face * half * 0.35f, shade = color * glm::mix(0.8f, 1.12f, t);
        const float light = open * glm::mix(0.55f, 1.0f, t);
        const uint32_t now[3] = {b.add(p - side * half + fold, face + side * 0.35f, shade, light, 1.0f),
                                 b.add(p, face, shade * 1.15f, light, 1.0f),
                                 b.add(p + side * half + fold, face - side * 0.35f, shade, light, 1.0f)};
        if (s > 0)
            for (int i = 0; i < 2; ++i) {
                b.sheet(last[i], last[i + 1], now[i]);
                b.sheet(last[i + 1], now[i + 1], now[i]);
            }
        std::copy(now, now + 3, last);
    }
}

glm::vec3 around(float angle) { return {std::cos(angle), 0.0f, std::sin(angle)}; }

void nettle(Builder& b, std::mt19937& rng, int lod) {
    const glm::vec3 green(0.056f, 0.106f, 0.018f);
    constexpr int kStems = 9, kPairs = 8;
    for (int i = 0; i < kStems; ++i) {
        const float angle = i * 2.39996f, out = 0.19f * std::sqrt((i + 0.3f) / kStems);
        const glm::vec3 base = around(angle) * out;
        const float tall = between(rng, 0.38f, 0.54f) * (1.0f - out), lean = between(rng, 0.02f, 0.10f);
        const glm::vec3 top = base + around(angle + between(rng, -0.8f, 0.8f)) * lean + kUp * tall;
        const float shade = between(rng, 0.82f, 1.2f), turn = between(rng, 0.0f, kPi);
        rod<2>(b, base, top, {{{0.0f, 0.0045f}, {1.0f, 0.0020f}}}, 3, green * 0.9f, 0.2f, 0.8f);
        for (int j = 0; j < kPairs; ++j) {
            // Pairs of toothed leaves, each at right angles to the last and
            // smaller towards the top, hanging a little.
            const float up = (j + 1.0f) / kPairs, size = glm::mix(0.115f, 0.040f, up * up) * between(rng, 0.85f, 1.15f);
            const float wander = between(rng, -0.25f, 0.25f);
            if ((j + i + 1) % kWeedKeep[lod] != 0 && j + 1 != kPairs) continue;
            for (int k = 0; k < 2; ++k) {
                const glm::vec3 spoke = around(turn + j * 0.5f * kPi + k * kPi + wander);
                const float grown = size * (lod == 0 ? 1.0f : lod == 1 ? 1.30f : 1.65f);
                leaf(b, glm::mix(base, top, up), spoke + kUp * glm::mix(-0.22f, 0.45f, up), kUp + spoke * 0.3f, kUp * 0.3f,
                     grown, grown * 0.60f, green * shade * glm::mix(0.8f, 1.35f, up), 0.30f + 0.70f * up);
            }
        }
    }
}

void thistleHead(Builder& b, std::mt19937& rng, glm::vec3 at, glm::vec3 up, float size, int lod) {
    const int sides = lod == 0 ? 6 : lod == 1 ? 4 : 3;
    rod<4>(b, at, at + up * size, {{{0.0f, size * 0.12f}, {0.30f, size * 0.42f}, {0.70f, size * 0.38f}, {1.0f, size * 0.24f}}},
           sides, {0.105f, 0.150f, 0.062f}, 0.8f, 1.0f);
    // The purple brush on top.
    const int tufts = lod == 0 ? 9 : lod == 1 ? 5 : 3;
    const glm::vec3 x = perpendicular(up), z = glm::cross(up, x);
    const float turn = between(rng, 0.0f, 6.0f);
    for (int i = 0; i < tufts; ++i) {
        const float angle = turn + 2.0f * kPi * i / tufts;
        const glm::vec3 spoke = x * std::cos(angle) + z * std::sin(angle);
        leaf(b, at + up * size * 0.92f, up + spoke * 0.55f, spoke * -1.0f + up, up * 0.6f, size * 0.95f,
             size * 3.4f / tufts, {0.235f, 0.075f, 0.200f}, 1.0f);
    }
}

void thistle(Builder& b, std::mt19937& rng, int lod) {
    const glm::vec3 green(0.076f, 0.112f, 0.046f);  // greyer than the grass
    const float tall = between(rng, 0.50f, 0.62f);
    const glm::vec3 top = around(between(rng, 0.0f, 6.28f)) * 0.04f + kUp * tall;
    auto spiny = [&](glm::vec3 base, glm::vec3 out, float rise, float length, float open) {
        const float width = length * 0.17f;
        const int segments = lod == 0 ? 3 : 2;
        archingLeaf(b, base, out, rise, length, width * (lod == 0 ? 1.0f : lod == 1 ? 1.7f : 2.6f), 0.55f, segments, green, open);
        // Cut into spreading, pointed lobes along both sides.
        if (lod > 0) return;
        const glm::vec3 side = glm::normalize(glm::cross(out, kUp));
        for (int i = 0; i < 4; ++i)
            for (float s : {-1.0f, 1.0f}) {
                const float t = 0.22f + 0.17f * i;
                const glm::vec3 p = base + length * (out * (t * std::cos(rise)) + kUp * (t * std::sin(rise) - 0.55f * t * t));
                leaf(b, p, side * s + out * 0.55f + kUp * 0.35f, kUp, kUp * 0.4f, length * (0.21f - 0.025f * i), length * 0.075f,
                     green * 1.15f, open * 0.95f);
            }
    };
    rod<2>(b, {0.0f, 0.0f, 0.0f}, top, {{{0.0f, 0.0090f}, {1.0f, 0.0045f}}}, lod == 0 ? 5 : 3, green * 1.7f, 0.6f, 1.0f);
    for (int i = 0; i < 8; ++i) {  // a rosette on the ground
        const float angle = i * 2.39996f + between(rng, -0.2f, 0.2f), length = between(rng, 0.19f, 0.27f), rise = between(rng, 0.40f, 0.75f);
        if (lod < 2 || i % 2 == 0) spiny(kUp * 0.01f, around(angle), rise, length, 0.75f);
    }
    for (int i = 0; i < 10; ++i) {  // and up the stem
        const float up = 0.16f + 0.072f * i, angle = i * 2.39996f + 1.0f, length = glm::mix(0.19f, 0.07f, up) * between(rng, 0.9f, 1.1f);
        if (lod < 2 || i % 2 == 0) spiny(top * up, around(angle), 0.75f, length, 0.55f + 0.45f * up);
    }
    thistleHead(b, rng, top, glm::normalize(top + kUp), 0.052f, lod);
    for (int i = 0; i < 5; ++i) {
        const float up = between(rng, 0.60f, 0.84f), angle = i * 2.39996f + 0.4f, reach = between(rng, 0.09f, 0.15f);
        const glm::vec3 from = top * up, to = from + around(angle) * reach + kUp * reach * between(rng, 0.9f, 1.5f);
        const glm::vec3 end = {to.x, std::min(to.y, tall + 0.01f), to.z};
        rod<2>(b, from, end, {{{0.0f, 0.0045f}, {1.0f, 0.0030f}}}, 3, green * 1.7f, 0.8f, 1.0f);
        thistleHead(b, rng, end, glm::normalize(end - from + kUp * 0.1f), between(rng, 0.036f, 0.048f), lod);
    }
}

void dock(Builder& b, std::mt19937& rng, int lod) {
    const glm::vec3 green(0.062f, 0.122f, 0.022f), rust(0.128f, 0.058f, 0.025f);
    const int segments = lod == 0 ? 4 : lod == 1 ? 3 : 2;
    for (int i = 0; i < 10; ++i) {
        const float angle = i * 2.39996f + between(rng, -0.25f, 0.25f), inner = 1.0f - i / 10.0f;
        const float length = between(rng, 0.24f, 0.33f), rise = glm::mix(0.55f, 1.15f, inner);
        // Older leaves turn red at the edges.
        const glm::vec3 color = glm::mix(green, rust, between(rng, 0.0f, 1.0f) < 0.18f ? 0.55f : 0.0f) * between(rng, 0.85f, 1.2f);
        const float droop = between(rng, 0.45f, 0.75f);
        if (lod == 2 && i % 2) continue;
        archingLeaf(b, around(angle) * 0.02f, around(angle), rise, length, length * 0.30f * (lod == 2 ? 1.7f : 1.0f), droop,
                    segments, color, 0.80f);
    }
    const int spikes = 2;
    for (int i = 0; i < spikes; ++i) {
        const float tall = between(rng, 0.52f, 0.64f) * (i ? 0.82f : 1.0f);
        const glm::vec3 base = around(i * 2.6f) * 0.025f, top = base * 3.5f + kUp * tall;
        rod<2>(b, base, top, {{{0.0f, 0.0065f}, {1.0f, 0.0022f}}}, lod == 0 ? 5 : 3, glm::mix(green, rust, 0.45f), 0.3f, 1.0f);
        // Whorls of rusty seed, close together up the top half.
        constexpr int kSeeds = 60;
        for (int j = 0; j < kSeeds; ++j) {
            const float up = glm::mix(0.40f, 1.0f, (j + 0.5f) / kSeeds), angle = j * 2.39996f;
            const float size = glm::mix(0.050f, 0.020f, up) * between(rng, 0.75f, 1.2f), shade = between(rng, 0.75f, 1.25f);
            if (j % kWeedKeep[lod] != 0 && j + 1 != kSeeds) continue;
            leaf(b, glm::mix(base, top, up), around(angle) + kUp * 1.1f, around(angle) + kUp * 0.5f, around(angle) * 0.6f,
                 size * (lod == 0 ? 1.0f : lod == 1 ? 1.2f : 1.4f), size * 0.62f * kWeedWiden[lod], rust * shade, 0.60f + 0.40f * up);
        }
    }
}

void fern(Builder& b, std::mt19937& rng, int lod) {
    const glm::vec3 green(0.058f, 0.122f, 0.022f);
    constexpr int kFronds = 11, kLeaflets = 15;
    for (int i = 0; i < kFronds; ++i) {
        const float angle = i * 2.39996f, inner = 1.0f - float(i) / kFronds;
        const float length = between(rng, 0.44f, 0.58f), rise = glm::mix(0.70f, 1.25f, inner), droop = between(rng, 0.45f, 0.62f);
        const float shade = between(rng, 0.82f, 1.18f);
        const glm::vec3 out = around(angle + between(rng, -0.2f, 0.2f)), side = glm::normalize(glm::cross(out, kUp));
        auto at = [&](float t) {
            return out * 0.015f + length * (out * (t * std::cos(rise)) + kUp * (t * std::sin(rise) - droop * t * t));
        };
        // The stalk, then leaflets along both sides, longest low down.
        uint32_t last[2] = {};
        const int joints = lod == 0 ? 5 : lod == 1 ? 3 : 2;
        for (int s = 0; s <= joints; ++s) {
            const float t = float(s) / joints, half = 0.0045f * (1.0f - 0.8f * t);
            const uint32_t now[2] = {b.add(at(t) - side * half, kUp, green * 0.8f, 0.4f + 0.5f * t, 1.0f),
                                     b.add(at(t) + side * half, kUp, green * 0.8f, 0.4f + 0.5f * t, 1.0f)};
            if (s > 0) {
                b.sheet(last[0], last[1], now[0]);
                b.sheet(last[1], now[1], now[0]);
            }
            std::copy(now, now + 2, last);
        }
        for (int j = 0; j < kLeaflets; ++j) {
            const float t = 0.16f + 0.82f * j / (kLeaflets - 1);
            const float grown = length * 0.30f * std::pow(1.0f - t, 0.75f) * std::min(1.0f, 0.55f + 1.6f * (t - 0.16f)) + 0.012f;
            if ((j + i) % kWeedKeep[lod] != 0) continue;
            const glm::vec3 slope = glm::normalize(out * std::cos(rise) + kUp * (std::sin(rise) - 2.0f * droop * t));
            const glm::vec3 face = glm::normalize(glm::cross(side, slope));
            for (float s : {-1.0f, 1.0f})
                leaf(b, at(t), side * s + slope * 0.35f - face * 0.12f, face, face * 0.4f, grown,
                     length * 0.062f * (0.6f + 0.6f * (1.0f - t)) * (lod == 0 ? 1.0f : lod == 1 ? 2.0f : 3.9f),
                     green * shade * glm::mix(0.88f, 1.25f, t), (0.35f + 0.65f * t) * glm::mix(0.8f, 1.0f, inner));
        }
    }
}
// A loose, domed cluster of tiny separate flowers, for close up.
void cluster(Builder& b, std::mt19937& rng, glm::vec3 centre, glm::vec3 up, float radius, int flowers, float size, glm::vec3 color) {
    const glm::vec3 x = perpendicular(up), z = glm::cross(up, x);
    for (int i = 0; i < flowers; ++i) {
        const float out = std::sqrt((i + 0.5f) / flowers), angle = i * 2.39996f + between(rng, -0.4f, 0.4f), turn = between(rng, 0.0f, 6.28f);
        const glm::vec3 way = x * std::cos(angle) + z * std::sin(angle);
        const glm::vec3 at = centre + way * radius * out + up * radius * (0.30f * (1.0f - out * out) + between(rng, -0.08f, 0.08f));
        const glm::vec3 face = glm::normalize(up + way * out * 0.7f), u = perpendicular(face), v = glm::cross(face, u), shade = color * between(rng, 0.78f, 1.08f);
        uint32_t corner[3];
        for (int k = 0; k < 3; ++k) {
            const float a = turn + k * 2.0944f;
            corner[k] = b.add(at + (u * std::cos(a) + v * std::sin(a)) * size, face, shade, 0.95f, 1.0f);
        }
        b.sheet(corner[0], corner[1], corner[2]);
    }
}

// A flat, ragged disc of tiny flowers, seen from above and below.
void floret(Builder& b, glm::vec3 centre, glm::vec3 up, float radius, int points, float turn, glm::vec3 color) {
    const glm::vec3 x = perpendicular(up), z = glm::cross(up, x);
    const uint32_t middle = b.add(centre + up * radius * 0.25f, up, color, 1.0f, 1.0f);
    const uint32_t first = static_cast<uint32_t>(b.mesh.vertices.size());
    for (int i = 0; i < points; ++i) {
        const float angle = turn + 2.0f * kPi * i / points, r = radius * (i % 2 ? 0.62f : 1.12f);
        const glm::vec3 way = x * std::cos(angle) + z * std::sin(angle);
        b.add(centre + way * r, up + way * 0.4f, color * (i % 2 ? 0.80f : 0.95f), 0.95f, 1.0f);
    }
    for (int i = 0; i < points; ++i) b.sheet(middle, first + (i + 1) % points, first + i);
}

void cowParsley(Builder& b, std::mt19937& rng, int lod) {
    const glm::vec3 green(0.070f, 0.128f, 0.028f), white(0.46f, 0.47f, 0.40f);
    // Ferny leaves round the foot.
    constexpr int kLeaves = 7, kLeaflets = 6;
    for (int i = 0; i < kLeaves; ++i) {
        const glm::vec3 out = around(i * 2.39996f + between(rng, -0.3f, 0.3f)), side = glm::normalize(glm::cross(out, kUp));
        const float length = between(rng, 0.24f, 0.34f), rise = between(rng, 0.55f, 1.05f), shade = between(rng, 0.85f, 1.2f);
        auto at = [&](float t) { return length * (out * (t * std::cos(rise)) + kUp * (t * std::sin(rise) - 0.40f * t * t)); };
        for (int j = 0; j < kLeaflets; ++j) {
            const float t = 0.35f + 0.60f * j / (kLeaflets - 1);
            if ((i + j) % kWeedKeep[lod] != 0) continue;
            for (float s : {-1.0f, 1.0f})
                leaf(b, at(t), side * s + out * 0.7f + kUp * 0.1f, kUp, kUp * 0.4f, length * (0.46f - 0.30f * t), length * 0.14f * kWeedWiden[lod],
                     green * shade, 0.35f + 0.4f * t);
        }
    }
    // Branching stems, each branch ending in a flat head of small white clusters.
    constexpr int kStems = 3;
    for (int i = 0; i < kStems; ++i) {
        const float tall = (i == 0 ? 0.92f : between(rng, 0.66f, 0.84f)), angle = i * 2.39996f + between(rng, 0.0f, 1.0f);
        const glm::vec3 base = around(angle) * 0.03f, top = around(angle) * between(rng, 0.05f, 0.16f) + kUp * tall;
        rod<2>(b, base, top, {{{0.0f, 0.0075f}, {1.0f, 0.0032f}}}, lod == 0 ? 4 : 3, green * 1.25f, 0.3f, 0.95f);
        for (int k = 0; k < 3; ++k) {
            glm::vec3 head = top;
            const float turn = angle + k * 2.4f, size = (k == 0 ? 0.105f : 0.080f) * between(rng, 0.9f, 1.12f);
            if (k > 0) {
                const glm::vec3 fork = glm::mix(base, top, 0.50f + 0.14f * k);
                head = fork + around(turn) * between(rng, 0.11f, 0.17f) + kUp * (tall - fork.y) * between(rng, 0.70f, 0.95f);
                rod<2>(b, fork, head, {{{0.0f, 0.0040f}, {1.0f, 0.0025f}}}, 3, green * 1.25f, 0.6f, 0.95f);
            }
            const int rays = lod == 0 ? 8 : lod == 1 ? 6 : 3;
            for (int r = 0; r < rays; ++r) {
                const float out = r == 0 ? 0.0f : size * (r % 2 ? 0.95f : 0.62f), a = turn + r * 2.39996f;
                const glm::vec3 end = head + around(a) * out + kUp * (0.030f - 0.22f * out);
                if (lod == 0 && r) {
                    const glm::vec3 across = glm::normalize(glm::cross(around(a), kUp)) * 0.0012f;
                    b.sheet(b.add(head - kUp * 0.018f, kUp, green, 0.8f, 1.0f), b.add(end - across, kUp, green * 1.2f, 0.9f, 1.0f),
                            b.add(end + across, kUp, green * 1.2f, 0.9f, 1.0f));
                }
                const glm::vec3 up = glm::normalize(kUp + around(a) * out * 3.0f), tint = white * between(rng, 0.88f, 1.06f);
                if (lod == 2) floret(b, end, up, size * 0.55f, 5, a, tint * 0.85f);
                else cluster(b, rng, end, up, size * (lod == 0 ? 0.32f : 0.40f), lod == 0 ? 8 : 6, size * (lod == 0 ? 0.112f : 0.17f), tint);
            }
        }
    }
}

void foxglove(Builder& b, std::mt19937& rng, int lod) {
    const glm::vec3 green(0.066f, 0.118f, 0.034f), purple(0.300f, 0.066f, 0.185f), pale(0.340f, 0.170f, 0.250f);
    for (int i = 0; i < 9; ++i) {
        const float length = between(rng, 0.20f, 0.29f), rise = between(rng, 0.35f, 0.85f), droop = between(rng, 0.35f, 0.6f);
        if (lod == 2 && i % 2) continue;
        archingLeaf(b, around(i * 2.39996f) * 0.015f, around(i * 2.39996f), rise, length, length * 0.36f * (lod == 2 ? 1.6f : 1.0f), droop,
                    lod == 0 ? 3 : 2, green * between(rng, 0.88f, 1.15f), 0.75f);
    }
    for (int i = 0; i < 2; ++i) {
        const float tall = i ? between(rng, 0.62f, 0.76f) : between(rng, 0.96f, 1.04f), facing = between(rng, 0.0f, 6.28f);
        const glm::vec3 base = around(i * 2.6f) * 0.03f * float(i), top = base + around(facing) * 0.035f + kUp * tall;
        rod<2>(b, base, top, {{{0.0f, 0.0085f}, {1.0f, 0.0025f}}}, lod == 0 ? 5 : 3, green * 1.25f, 0.4f, 1.0f);
        // Bells hang mostly to one side, largest low down, with green buds at the tip.
        constexpr int kBells = 22;
        for (int j = 0; j < kBells; ++j) {
            const float up = glm::mix(0.40f, 0.985f, (j + 0.5f) / kBells), grown = 1.0f - (up - 0.40f) / 0.60f;
            const float angle = facing + 1.25f * std::sin(j * 2.39996f) + between(rng, -0.2f, 0.2f), shade = between(rng, 0.85f, 1.15f);
            const glm::vec3 out = around(angle), from = glm::mix(base, top, up);
            if (grown < 0.16f) {
                if (j % kWeedKeep[lod] == 0) leaf(b, from, out + kUp * 0.8f, kUp, out, 0.022f, 0.014f * kWeedWiden[lod], green * 1.5f, 1.0f);
                continue;
            }
            if (lod == 2 && j % 2) continue;
            const float length = 0.064f * (0.45f + 0.55f * grown), wide = length * 0.30f * (lod == 2 ? 1.5f : 1.0f);
            const glm::vec3 way = glm::normalize(out - kUp * (0.25f + 0.65f * grown)), x = perpendicular(way), z = glm::cross(way, x);
            const int sides = lod == 0 ? 5 : lod == 1 ? 4 : 3, rings = lod == 0 ? 3 : 2;
            const uint32_t first = static_cast<uint32_t>(b.mesh.vertices.size());
            for (int ring = 0; ring < rings; ++ring) {
                const float t = float(ring) / (rings - 1), r = wide * glm::mix(0.38f, 1.0f, std::pow(t, 0.6f));
                for (int s = 0; s < sides; ++s) {
                    const float u = 2.0f * kPi * s / sides;
                    const glm::vec3 n = x * std::cos(u) + z * std::sin(u);
                    b.add(from + out * 0.006f + way * length * t + n * r, n + kUp * 0.3f, glm::mix(purple, pale, t * t * 0.6f) * shade,
                          0.80f + 0.20f * t, 1.0f);
                }
            }
            for (int ring = 0; ring + 1 < rings; ++ring)
                for (int s = 0; s < sides; ++s) {
                    const uint32_t a = first + ring * sides + s, c = first + ring * sides + (s + 1) % sides;
                    b.sheet(a, c, a + sides);
                    b.sheet(c, c + sides, a + sides);
                }
        }
    }
}

void bramble(Builder& b, std::mt19937& rng, int lod) {
    const glm::vec3 green(0.046f, 0.096f, 0.020f), stem(0.105f, 0.052f, 0.034f), pink(0.44f, 0.36f, 0.38f);
    core(b, {0.0f, 0.05f, 0.0f}, {0.24f, 0.13f, 0.24f}, green * 0.8f);
    // Long canes that arch over and root where they land, leaves in threes along them.
    constexpr int kCanes = 13, kJoints = 7;
    for (int i = 0; i < kCanes; ++i) {
        const glm::vec3 out = around(i * 2.39996f + between(rng, -0.25f, 0.25f)), side = glm::normalize(glm::cross(out, kUp));
        const float reach = between(rng, 0.42f, 0.62f), high = between(rng, 0.34f, 0.54f) * (i % 3 ? 1.0f : 0.72f), start = between(rng, 0.0f, 0.12f);
        auto at = [&](float t) { return out * (start + (reach - start) * t) + kUp * (high * 4.0f * t * (1.0f - t) * (1.0f - 0.25f * t) + 0.02f); };
        const int parts = lod == 0 ? 5 : lod == 1 ? 3 : 2;
        uint32_t last[2] = {};
        for (int s = 0; s <= parts; ++s) {
            const float t = float(s) / parts;
            const uint32_t now[2] = {b.add(at(t) - side * 0.0045f, kUp, stem, 0.5f, 1.0f), b.add(at(t) + side * 0.0045f, kUp, stem, 0.5f, 1.0f)};
            if (s > 0) {
                b.sheet(last[0], last[1], now[0]);
                b.sheet(last[1], now[1], now[0]);
            }
            std::copy(now, now + 2, last);
        }
        for (int j = 0; j < kJoints; ++j) {
            const float t = 0.10f + 0.86f * j / (kJoints - 1), size = between(rng, 0.085f, 0.120f), shade = between(rng, 0.80f, 1.30f);
            const float lift = between(rng, 0.2f, 0.9f), s = (i + j) % 2 ? 1.0f : -1.0f;
            // A few leaves already turning red.
            const glm::vec3 color = glm::mix(green, glm::vec3(0.150f, 0.045f, 0.022f), between(rng, 0.0f, 1.0f) < 0.05f ? 0.6f : 0.0f) * shade;
            const bool flower = between(rng, 0.0f, 1.0f) < 0.20f;
            if ((i + j) % kWeedKeep[lod] == 0) {
                const glm::vec3 way = glm::normalize(side * s + out * 0.4f + kUp * lift * 0.5f), across = glm::normalize(glm::cross(way, kUp));
                const glm::vec3 from = at(t) + way * size * 0.25f;
                const float open = 0.45f + 0.55f * glm::clamp(from.y / 0.45f, 0.0f, 1.0f);
                for (int k = -1; k <= 1; ++k)
                    leaf(b, from, way * (k ? 0.45f : 1.0f) + across * float(k) + kUp * 0.1f, kUp + way * 0.25f, kUp * 0.4f + out * 0.2f,
                         size * (k ? 0.85f : 1.0f) * (lod == 2 ? 1.25f : 1.0f), size * 0.62f * (lod == 0 ? 1.0f : lod == 1 ? 1.5f : 1.9f), color, open);
            }
            if (flower && (lod == 0 || (lod == 1 && j % 2)) && t > 0.2f && t < 0.8f)
                floret(b, at(t) + kUp * 0.045f, glm::normalize(kUp + out * 0.3f), 0.021f, lod == 0 ? 10 : 6, t * 9.0f, pink);
        }
    }
}
}  // namespace

Mesh::Geometry PlantGeometry::weed(int variant, int lod) {
    std::mt19937 rng(static_cast<uint32_t>(variant) * 5881u + 211u);
    Builder b;
    switch (static_cast<Weed>(variant / 2)) {
        case Weed::Nettle: nettle(b, rng, lod); break;
        case Weed::Thistle: thistle(b, rng, lod); break;
        case Weed::Dock: dock(b, rng, lod); break;
        case Weed::Fern: fern(b, rng, lod); break;
        case Weed::CowParsley: cowParsley(b, rng, lod); break;
        case Weed::Foxglove: foxglove(b, rng, lod); break;
        case Weed::Bramble: bramble(b, rng, lod); break;
    }
    // Drooping tips rest on the ground.
    for (Vertex& v : b.mesh.vertices) v.position.y = std::max(v.position.y, 0.0f);
    return b.mesh;
}

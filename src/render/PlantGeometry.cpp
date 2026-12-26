#include "PlantGeometry.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <random>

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

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

#include <glm/glm.hpp>

// What the sky is doing, chosen before a game and the same all through it: the
// countryside's shade and SolidReach's map are made once, for one place of the sun.
struct Weather {
    enum Kind { Clear, Evening, Overcast, Mist, Rain, Count };

    const char* name;
    glm::vec3 sunlight;      // the way it travels
    float glow;              // how far the sky round the sun takes its colour, from 0 to 1
    // The rest is in FrameUBO's terms, linear colour.
    glm::vec4 sunColor;      // rgb, intensity
    glm::vec3 skyZenith;
    glm::vec4 skyHorizon;    // rgb, share of the sky that is cloud
    glm::vec4 ambientColor;  // rgb, strength
    glm::vec4 cloudColor;    // rgb, density above which there is cloud
    glm::vec4 atmosphere;    // haze start and density, cloud scale, sun's angular radius
    float rain = 0.0f;       // 0 dry to 1 pouring: how wet everything is, and how much falls

    static const Weather& of(Kind kind) {
        static const std::array<Weather, Count> all = {{
            // Matched to photographs of summer pasture; Pipeline::FrameUBO says how.
            {"clear", {-0.45f, -0.55f, -0.8f}, 0.0f, {1.0f, 0.96f, 0.88f, 2.6f}, {0.055f, 0.175f, 0.52f},
             {0.22f, 0.34f, 0.60f, 0.20f}, {0.72f, 0.81f, 0.89f, 0.38f}, {1.12f, 1.10f, 1.06f, 0.46f},
             {75.0f, 0.0030f, 0.25f, 0.006f}},
            // The sun 13 degrees up, so level ground gets little of it and more from the sky.
            {"evening", {-0.45f, -0.21f, -0.8f}, 0.75f, {1.0f, 0.78f, 0.50f, 3.9f}, {0.06f, 0.17f, 0.44f},
             {0.34f, 0.38f, 0.48f, 0.20f}, {0.74f, 0.81f, 0.90f, 0.44f}, {1.25f, 0.95f, 0.72f, 0.46f},
             {60.0f, 0.0032f, 0.25f, 0.006f}},
            // The sky is brightest overhead, so its light is a very wide sun there. basic.frag's
            // cloudShadow takes over half of that away, as there is cloud everywhere.
            {"overcast", {-0.22f, -1.0f, -0.30f}, 0.0f, {0.97f, 0.99f, 1.0f, 2.0f}, {0.34f, 0.38f, 0.43f},
             {0.46f, 0.50f, 0.55f, 0.95f}, {0.80f, 0.84f, 0.88f, 0.46f}, {0.56f, 0.59f, 0.63f, 0.12f},
             {60.0f, 0.0034f, 0.25f, 0.12f}},
            // Early sun through ground mist. Across the map is still in sight.
            {"mist", {-0.45f, -0.36f, -0.8f}, 0.30f, {1.0f, 0.88f, 0.70f, 1.9f}, {0.22f, 0.33f, 0.50f},
             {0.62f, 0.64f, 0.65f, 0.20f}, {0.82f, 0.84f, 0.86f, 0.56f}, {1.05f, 1.00f, 0.94f, 0.52f},
             {14.0f, 0.0085f, 0.25f, 0.012f}},
            // Lit as overcast is, by a thicker cloud, and the land goes grey sooner.
            {"rain", {-0.22f, -1.0f, -0.30f}, 0.0f, {0.95f, 0.98f, 1.0f, 1.55f}, {0.25f, 0.285f, 0.33f},
             {0.38f, 0.42f, 0.46f, 0.95f}, {0.76f, 0.82f, 0.88f, 0.42f}, {0.42f, 0.45f, 0.49f, 0.12f},
             {28.0f, 0.0068f, 0.25f, 0.14f}, 1.0f},
        }};
        return all[static_cast<size_t>(kind)];
    }

    // Any of them, as likely as each other, and always the same one for a seed.
    static Kind bySeed(uint32_t seed) {
        seed = (seed ^ seed >> 16) * 0x45d9f3bu;
        seed = (seed ^ seed >> 16) * 0x45d9f3bu;
        return Kind((seed ^ seed >> 16) % uint32_t(Count));
    }

    static std::optional<Kind> parse(std::string_view name) {
        for (int i = 0; i < Count; ++i)
            if (name == of(Kind(i)).name) return Kind(i);
        return std::nullopt;
    }
};

#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include <glm/glm.hpp>

// Ground materials for the terrain. Each layer starts as a tileable picture in
// assets/ground (made by tools/PrepareGroundTextures.cpp) and becomes a pair of
// RGBA8 maps, stacked into two texture arrays:
//   colour:  sRGB-encoded albedo, linear height in alpha
//   surface: height gradient along U and V (0.5 = flat), roughness, unused
// Height, gradient and roughness are estimated from the picture. basic.frag
// picks and height-blends the layers. The bare layers are ordered so that
// neighbours blend naturally: mud, soil, gravel, rock.
namespace GroundMaterials {

enum Layer : uint32_t { Turf, Meadow, Mud, Soil, Gravel, Rock, kLayerCount };
inline constexpr const char* kNames[kLayerCount] = {"turf", "meadow", "mud", "soil", "gravel", "rock"};
inline constexpr int kSize = 1024;  // pixels a side, covering about 3 m

struct Maps {
    std::vector<uint8_t> colour, surface;
};

// The linear albedo each picture averages.
glm::vec3 meanColour(Layer layer);

Maps load(Layer layer, const std::string& directory);
// All layers, loaded in parallel.
std::array<Maps, kLayerCount> loadAll(const std::string& directory);

// Shifts the turf to one of three lush palettes for this world.
glm::vec3 turfTint(uint32_t seed);
void tint(Maps& maps, glm::vec3 scale);

float encodeSrgb(float linear);
float decodeSrgb(float encoded);
// Blurs a square, wrapping map with a soft kernel about `radius` pixels wide.
void blurTiled(std::vector<float>& map, int size, int radius);

}  // namespace GroundMaterials

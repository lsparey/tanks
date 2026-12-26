#pragma once

#include <array>
#include <functional>
#include <memory>
#include <vector>

#include <glm/glm.hpp>

#include "../scene/GrassTiles.h"
#include "Buffer.h"

class Terrain;

// Dense short grass around the camera. The GPU plants every blade (see
// grass.vert); this holds what that needs: the ground's heights, a map of where
// grass is missing or pressed flat, and the tiles to draw this frame.
class GrassField {
public:
    // barren(x, z) is true where nothing grows, such as open water.
    GrassField(VulkanContext& ctx, CommandContext& commands, const Terrain& terrain,
               const std::function<bool(float, float)>& barren);

    const Buffer& heights() const { return heights_; }
    const Buffer& pressed() const { return pressedBuffer_; }

    // Flattens the grass under a track for the rest of the match.
    void press(glm::vec3 position, float radius);

    void update(glm::vec3 eye, const std::array<glm::vec4, 6>& planes) { tiles_ = grid_.visible(eye, planes); }

    // Draws this frame's tiles with whichever pipeline is bound. pixelSize is
    // the width of a pixel one unit from the camera.
    void draw(VkCommandBuffer cmd, VkPipelineLayout layout, float pixelSize) const;

private:
    static constexpr int kPressedSide = 512;

    GrassTiles grid_;
    int heightSide_;
    float worldSize_;
    Buffer heights_, pressedBuffer_, indices_;
    std::vector<float> pressed_;
    std::vector<GrassTiles::Tile> tiles_;
};

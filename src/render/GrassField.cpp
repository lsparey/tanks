#include "GrassField.h"

#include <cmath>

#include "../scene/Terrain.h"
#include "Pipeline.h"

namespace {
constexpr int kVerticesPerBlade = 5;
constexpr int kFullIndices = 9, kSimpleIndices = 3;

// Every blade as three triangles, then every blade again as one.
std::vector<uint32_t> bladeIndices() {
    std::vector<uint32_t> indices;
    indices.reserve(GrassTiles::kBladesPerTile * (kFullIndices + kSimpleIndices));
    for (int pass = 0; pass < 2; ++pass)
        for (uint32_t blade = 0; blade < GrassTiles::kBladesPerTile; ++blade) {
            uint32_t v = blade * kVerticesPerBlade;
            if (pass == 0) indices.insert(indices.end(), {v, v + 1, v + 2, v + 2, v + 1, v + 3, v + 2, v + 3, v + 4});
            else indices.insert(indices.end(), {v, v + 1, v + 4});
        }
    return indices;
}

template <typename T>
Buffer upload(VulkanContext& ctx, CommandContext& commands, const std::vector<T>& data, VkBufferUsageFlags usage) {
    return Buffer::uploadDeviceLocal(ctx, commands, data.data(), data.size() * sizeof(T), usage);
}
}  // namespace

GrassField::GrassField(VulkanContext& ctx, CommandContext& commands, const Terrain& terrain,
                       const std::function<bool(float, float)>& barren)
    : grid_(terrain.worldSize(), [&](float x, float z) { return terrain.heightAt(x, z); }),
      heightSide_(terrain.heightmap().resolution),
      worldSize_(terrain.worldSize()),
      heights_(upload(ctx, commands, terrain.heightmap().heights, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT)),
      pressedBuffer_(ctx, sizeof(float) * kPressedSide * kPressedSide, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                     VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT),
      indices_(upload(ctx, commands, bladeIndices(), VK_BUFFER_USAGE_INDEX_BUFFER_BIT)),
      pressed_(static_cast<size_t>(kPressedSide) * kPressedSide, 0.0f) {
    for (int z = 0; z < kPressedSide; ++z)
        for (int x = 0; x < kPressedSide; ++x)
            if (barren(((x + 0.5f) / kPressedSide - 0.5f) * worldSize_,
                       ((z + 0.5f) / kPressedSide - 0.5f) * worldSize_))
                pressed_[static_cast<size_t>(z) * kPressedSide + x] = 1.0f;
    pressedBuffer_.copyData(pressed_.data(), pressedBuffer_.size());
}

void GrassField::press(glm::vec3 position, float radius) {
    auto cell = [&](float world) {
        return static_cast<int>(std::floor((world / worldSize_ + 0.5f) * kPressedSide));
    };
    int left = std::max(cell(position.x - radius), 0), right = std::min(cell(position.x + radius), kPressedSide - 1);
    int top = std::max(cell(position.z - radius), 0), bottom = std::min(cell(position.z + radius), kPressedSide - 1);
    for (int z = top; z <= bottom; ++z) {
        bool changed = false;
        for (int x = left; x <= right; ++x) {
            glm::vec2 centre((float(x) + 0.5f) / kPressedSide - 0.5f, (float(z) + 0.5f) / kPressedSide - 0.5f);
            float distance = glm::length(centre * worldSize_ - glm::vec2(position.x, position.z));
            float amount = 0.9f * (1.0f - glm::smoothstep(radius * 0.7f, radius, distance));
            float& value = pressed_[static_cast<size_t>(z) * kPressedSide + x];
            if (amount > value) value = amount, changed = true;
        }
        // Frames in flight may read a cell while it changes; either value is fine.
        size_t offset = static_cast<size_t>(z) * kPressedSide + left;
        if (changed)
            pressedBuffer_.copyData(&pressed_[offset], sizeof(float) * (right - left + 1), sizeof(float) * offset);
    }
}

void GrassField::draw(VkCommandBuffer cmd, VkPipelineLayout layout, float pixelSize) const {
    vkCmdBindIndexBuffer(cmd, indices_.handle(), 0, VK_INDEX_TYPE_UINT32);
    // grass.vert reads the matrix as tile, field and view; see its push constants.
    Pipeline::PushConstants pc{};
    pc.model = glm::mat4(0.0f);
    pc.model[1] = {heightSide_, kPressedSide, GrassTiles::kFullDensityDistance, GrassTiles::kRange};
    pc.model[2].x = pixelSize;
    for (const auto& tile : tiles_) {
        pc.model[0] = {tile.corner, GrassTiles::kTileSize, GrassTiles::kBladesPerTile};
        vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), &pc);
        if (tile.simple)
            vkCmdDrawIndexed(cmd, tile.blades * kSimpleIndices, 1, GrassTiles::kBladesPerTile * kFullIndices, 0, 0);
        else
            vkCmdDrawIndexed(cmd, tile.blades * kFullIndices, 1, 0, 0, 0);
    }
}

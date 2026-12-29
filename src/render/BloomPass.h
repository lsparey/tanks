#pragma once

#include <array>
#include <vector>

#include "CommandContext.h"
#include "VulkanContext.h"

// The glow round very bright things (bloom.frag). Reads the finished, anti-aliased
// picture in linear light and leaves the glow alone, at half its size, for TonemapPass
// to add. It must never go back into that picture, which is the next frame's history.
class BloomPass {
public:
    BloomPass(VulkanContext& ctx, VkExtent2D extent);
    ~BloomPass();

    BloomPass(const BloomPass&) = delete;
    BloomPass& operator=(const BloomPass&) = delete;

    // On a resize. Follow it with updateSourceDescriptor for every frame index, and
    // hand the new imageView() to TonemapPass.
    void recreate(VkExtent2D extent);
    void updateSourceDescriptor(size_t frameIndex, VkImageView view, VkSampler sampler);

    // Outside any rendering scope; the source must already be readable by fragment
    // shaders. The glow is too, afterwards. When not enabled it is only cleared.
    void render(VkCommandBuffer cmd, size_t frameIndex, bool enabled);

    VkImageView imageView() const { return levels_.front().view; }
    VkSampler sampler() const { return sampler_; }

private:
    static constexpr uint32_t kMaxLevels = 6;
    struct Level {
        VkImageView view = VK_NULL_HANDLE;
        VkExtent2D extent{};
        VkDescriptorSet set = VK_NULL_HANDLE;  // reads this level
    };
    void createImage(VkExtent2D extent);
    void destroyImage();
    void createPipelines();
    void draw(VkCommandBuffer cmd, const Level& target, VkDescriptorSet source, VkExtent2D sourceExtent, int step);
    void transition(VkCommandBuffer cmd, uint32_t level, uint32_t count, VkImageLayout from, VkImageLayout to);

    VulkanContext& ctx_;
    VkExtent2D sourceExtent_{};
    VkImage image_ = VK_NULL_HANDLE;
    VkDeviceMemory memory_ = VK_NULL_HANDLE;
    std::vector<Level> levels_;  // each half the one before
    VkSampler sampler_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout setLayout_ = VK_NULL_HANDLE;
    VkDescriptorPool pool_ = VK_NULL_HANDLE;
    std::array<VkDescriptorSet, kMaxLevels> levelSets_{};
    std::array<VkDescriptorSet, CommandContext::kFramesInFlight> sourceSets_{};
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkPipeline down_ = VK_NULL_HANDLE, up_ = VK_NULL_HANDLE;  // up_ adds to what is there
};

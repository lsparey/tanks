#pragma once

#include "CommandContext.h"
#include "VulkanContext.h"

// Bounced light reaching the ground, kept in a map of it (ground_light.frag). It fills in
// over the first moments that bounced light is on, and costs nothing after.
class GroundLightPass {
public:
    GroundLightPass(VulkanContext& ctx, VkDescriptorSetLayout frame, VkDescriptorSetLayout material, VkDescriptorSetLayout scene);
    ~GroundLightPass();

    GroundLightPass(const GroundLightPass&) = delete;
    GroundLightPass& operator=(const GroundLightPass&) = delete;

    bool finished() const { return passes_ == kPasses; }
    // Outside any rendering scope, with this frame's scene built. Adds one more share of
    // rays; afterwards fragment shaders may read the map.
    void render(VkCommandBuffer cmd, VkDescriptorSet frame, VkDescriptorSet scene);

    VkImageView imageView() const { return view_; }
    VkSampler sampler() const { return sampler_; }

private:
    static constexpr uint32_t kSide = 720;  // a quarter of a metre each
    static constexpr int kPasses = 48;

    VulkanContext& ctx_;
    int passes_ = 0;
    VkImage image_ = VK_NULL_HANDLE;
    VkDeviceMemory memory_ = VK_NULL_HANDLE;
    VkImageView view_ = VK_NULL_HANDLE;
    VkSampler sampler_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ = VK_NULL_HANDLE;
};

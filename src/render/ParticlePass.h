#pragma once

#include <array>
#include <optional>
#include <span>
#include <glm/glm.hpp>

#include "Buffer.h"
#include "CommandContext.h"
#include "VulkanContext.h"

// Draws fire, smoke, dust and spray over the finished scene, in one blended draw.
// It runs after the opaque scene so that it can read the depth buffer and fade out
// where smoke meets the ground or a hull; frames without particles skip it.
class ParticlePass {
public:
    struct Instance { // matches particle.vert
        glm::vec4 positionSize;
        glm::vec4 stretch;
        glm::vec4 colourOpacity;
        glm::vec4 ageSeedGlowLook;
    };
    // pictureFormat: the finished picture's, which rain is drawn on.
    ParticlePass(VulkanContext& ctx, VkDescriptorSetLayout sceneSetLayout, VkFormat colorFormat, VkFormat depthFormat,
                 VkFormat pictureFormat, size_t capacity);
    ~ParticlePass();
    ParticlePass(const ParticlePass&) = delete;
    ParticlePass& operator=(const ParticlePass&) = delete;

    // At startup and whenever the depth image is recreated, never per frame.
    void updateDepthDescriptor(VkImageView depth);
    // Instances are drawn in order, so furthest first. sceneSet is Pipeline's set 0.
    void render(VkCommandBuffer cmd, size_t frameIndex, VkDescriptorSet sceneSet, std::span<const Instance> instances);
    // Falling rain, in the same coordinates, over the tonemapped picture. The depth image must be
    // readable, as render() leaves it.
    void renderRain(VkCommandBuffer cmd, size_t frameIndex, VkDescriptorSet sceneSet, float amount);

private:
    VulkanContext& ctx_;
    size_t capacity_;
    std::array<std::optional<Buffer>, CommandContext::kFramesInFlight> buffers_;
    VkSampler sampler_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout setLayout_ = VK_NULL_HANDLE;
    VkDescriptorPool pool_ = VK_NULL_HANDLE;
    std::array<VkDescriptorSet, CommandContext::kFramesInFlight> sets_{};
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ = VK_NULL_HANDLE, rainPipeline_ = VK_NULL_HANDLE;
};

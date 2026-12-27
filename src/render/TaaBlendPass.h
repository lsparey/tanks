#pragma once

#include <array>

#include <glm/vec2.hpp>

#include "CommandContext.h"
#include "VulkanContext.h"

// Temporal anti-aliasing and upsampling: blends the current frame's linear
// HDR color (see ResolveTarget/HdrTarget) into last frame's result (see
// HistoryBuffer), found through the resolved velocity buffer. Writes this
// frame's blended result into the *other* ping-pong slot of that same
// HistoryBuffer, for TonemapPass to read and for next frame's blend to read
// as history in turn. taa_blend.frag describes the filter itself.
//
// Self-contained pipeline/layout, the same shape as TonemapPass, plus a
// third sampled input (history) and its own push constants.
class TaaBlendPass {
public:
    TaaBlendPass(VulkanContext& ctx, VkFormat colorFormat, VkFormat depthFormat);
    ~TaaBlendPass();

    TaaBlendPass(const TaaBlendPass&) = delete;
    TaaBlendPass& operator=(const TaaBlendPass&) = delete;

    // All descriptors are configured once at startup and again after every
    // ResolveTarget/HistoryBuffer recreate (their image views change on
    // swapchain resize) -- NEVER per frame. There is one descriptor set per
    // frame in flight: the history binding's read slot alternates with the
    // ping-pong, and rewriting a single shared set from drawFrame would
    // race the other in-flight frame's command buffer still using it on the
    // GPU (spec-illegal, and in practice the previous frame's blend can end
    // up sampling the very slot it is concurrently writing -- visible
    // intermittent glitching). Same pattern as Pipeline's per-frame history
    // descriptor sets.
    void updateSourceDescriptor(VkImageView hdrView, VkSampler hdrSampler,
                                 VkImageView velocityView, VkSampler velocitySampler);
    // Writes frameIndex's set only; call for every frame index with that
    // frame's history *read* slot view.
    void updateHistoryDescriptor(size_t frameIndex, VkImageView historyView,
                                 VkSampler historySampler);
    // jitter: how far this frame's picture is shifted, in rendered pixels,
    // right and down.
    void render(VkCommandBuffer cmd, size_t frameIndex, bool historyValid, bool taaEnabled,
                glm::vec2 jitter);

private:
    VulkanContext& ctx_;
    VkDescriptorSetLayout descriptorSetLayout_ = VK_NULL_HANDLE;
    VkDescriptorPool descriptorPool_ = VK_NULL_HANDLE;
    std::array<VkDescriptorSet, CommandContext::kFramesInFlight> descriptorSets_{};
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ = VK_NULL_HANDLE;
};

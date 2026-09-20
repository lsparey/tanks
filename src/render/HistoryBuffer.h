#pragma once

#include <array>

#include "CommandContext.h"
#include "VulkanContext.h"

// Two ping-ponged images used for temporal accumulation of the noisy
// multi-sample shadow/AO/foliage-transmission terms computed in basic.frag.
// The default four-channel (R16G16B16A16_SFLOAT: shadow value, AO value,
// view-distance, disagreement history) format holds the shadow/AO buffer;
// a second four-channel instance holds the independently (fixed-alpha)
// smoothed canopy occlusion fraction (R) and one-bounce indirect irradiance
// (GBA) -- see basic.frag's comment on why those values need their own
// history slot instead of sharing this one's adaptive blend. The view-distance channel (measured from the
// camera at write time) lets the shader reject reprojected samples whose
// stored distance doesn't match what the current fragment's world position
// should measure -- i.e. a different surface was there last frame
// (disocclusion), not the same one persisting -- instead of blending in
// stale data; both the shadow and AO channels share this one validity check
// since they're read from the same reprojected pixel. Each frame writes its
// result into slot (frameIndex % 2) as a color attachment (MRT) and reads
// the OTHER slot -- last frame's result -- as a sampled texture input,
// ping-ponging naturally in lockstep with the existing 2 frames-in-flight.
//
// Sized to the swapchain; recreate() must be called (and the sampled-image
// descriptor sets rewritten) whenever the swapchain resizes, since that
// creates new VkImage/VkImageView objects.
class HistoryBuffer {
public:
    static constexpr size_t kSlotCount = 2;

    HistoryBuffer(VulkanContext& ctx, CommandContext& commands, VkExtent2D extent,
                  VkFormat format = VK_FORMAT_R16G16B16A16_SFLOAT,
                  VkClearColorValue clearValue = {{1.0f, 1.0f, 50000.0f, 0.0f}});
    ~HistoryBuffer();

    HistoryBuffer(const HistoryBuffer&) = delete;
    HistoryBuffer& operator=(const HistoryBuffer&) = delete;

    void recreate(CommandContext& commands, VkExtent2D extent);

    VkFormat format() const { return format_; }
    VkImage image(size_t slot) const { return images_[slot]; }
    VkImageView imageView(size_t slot) const { return imageViews_[slot]; }
    VkSampler sampler() const { return sampler_; }

    // Multisampled scratch write target (see ResolveTarget::msaaImage() for the
    // same pattern) -- the pipeline renders history into this, and the
    // driver resolves it down into images_[frameIndex] at the end of the
    // render pass. Not ping-ponged: it's fully transient within a single
    // frame, so both frame-in-flight slots can share the one scratch image.
    VkImage msaaImage() const { return msaaImage_; }
    VkImageView msaaImageView() const { return msaaImageView_; }

private:
    void create(VkExtent2D extent);
    void destroy();

    VulkanContext& ctx_;
    VkFormat format_;
    VkClearColorValue clearValue_;
    VkSampler sampler_ = VK_NULL_HANDLE;

    std::array<VkImage, kSlotCount> images_{};
    std::array<VkDeviceMemory, kSlotCount> memory_{};
    std::array<VkImageView, kSlotCount> imageViews_{};

    VkImage msaaImage_ = VK_NULL_HANDLE;
    VkDeviceMemory msaaMemory_ = VK_NULL_HANDLE;
    VkImageView msaaImageView_ = VK_NULL_HANDLE;
};

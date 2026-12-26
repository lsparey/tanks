#pragma once

#include <cstdint>
#include <optional>
#include <vector>

#include "CommandContext.h"
#include "VulkanContext.h"

// RAII-owned sampled 2D texture (image + view + sampler), uploaded once from
// CPU-side RGBA8 pixel data via a staging buffer -- the same
// staging-then-copy pattern as Buffer::uploadDeviceLocal, just for an image
// instead of a buffer.
class Texture {
public:
    // repeatV defaults to matching `repeat` -- pass it explicitly only when a
    // texture needs to tile along U but clamp along V (or vice versa), e.g.
    // a gradient that must not wrap-bleed its opposite edge into view (see
    // the boundary wall texture in Application.cpp).
    static Texture fromPixels(VulkanContext& ctx, CommandContext& commands, uint32_t width,
                               uint32_t height, const std::vector<uint8_t>& rgba8, bool repeat,
                               std::optional<bool> repeatV = std::nullopt);

    // A tiled 2D array with one layer per entry; all layers share one size.
    // srgb: colour bytes are sRGB-encoded and sampled (and mipped) as linear.
    static Texture arrayFromPixels(VulkanContext& ctx, CommandContext& commands, uint32_t width,
                                   uint32_t height, const std::vector<const std::vector<uint8_t>*>& layers,
                                   bool srgb);

    ~Texture();
    Texture(const Texture&) = delete;
    Texture& operator=(const Texture&) = delete;
    Texture(Texture&& other) noexcept;
    Texture& operator=(Texture&& other) noexcept;

    VkImageView view() const { return view_; }
    VkSampler sampler() const { return sampler_; }

private:
    Texture() = default;
    static Texture create(VulkanContext& ctx, CommandContext& commands, uint32_t width, uint32_t height,
                          const std::vector<const std::vector<uint8_t>*>& layers, bool array, bool srgb,
                          bool repeatU, bool repeatV);
    void destroy();

    VulkanContext* ctx_ = nullptr;
    VkImage image_ = VK_NULL_HANDLE;
    VkDeviceMemory memory_ = VK_NULL_HANDLE;
    VkImageView view_ = VK_NULL_HANDLE;
    VkSampler sampler_ = VK_NULL_HANDLE;
};

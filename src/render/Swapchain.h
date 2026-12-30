#pragma once

#include <vector>

#include "VulkanContext.h"

// Owns the swapchain, its image views, and the scene's depth buffer. Handles
// resize by destroying and recreating everything against the current
// framebuffer size. The depth buffer matches renderExtent() -- the
// swapchain extent scaled by renderScale (see setRenderScale) -- since the
// 3D scene renders at that internal resolution and TAA upsamples to the
// swapchain.
class Swapchain {
public:
    Swapchain(VulkanContext& ctx, GLFWwindow* window);
    ~Swapchain();

    Swapchain(const Swapchain&) = delete;
    Swapchain& operator=(const Swapchain&) = delete;

    void recreate();
    // Off for measuring: a graphics card that waits for the screen slows itself down. Takes
    // effect at the next recreate().
    void setVsync(bool on) { vsync_ = on; }

    VkSwapchainKHR handle() const { return swapchain_; }
    VkExtent2D extent() const { return extent_; }
    // Internal 3D resolution: extent() scaled by the render scale, at least
    // 1x1. Changing the scale recreates only the depth buffer (the caller
    // must have waited for the device to go idle).
    VkExtent2D renderExtent() const;
    float renderScale() const { return renderScale_; }
    void setRenderScale(float scale);
    // Whether pictures can be copied straight onto the window.
    bool canCopyTo() const { return canCopyTo_; }
    // An exact size instead of a share, as DLSS asks for; {0, 0} goes back to the scale.
    void setRenderExtent(VkExtent2D exact);
    VkFormat imageFormat() const { return imageFormat_; }
    VkFormat depthFormat() const { return depthFormat_; }
    size_t imageCount() const { return images_.size(); }
    VkImage image(size_t i) const { return images_[i]; }
    VkImageView imageView(size_t i) const { return imageViews_[i]; }
    VkImage depthImage() const { return depthImage_; }
    VkImageView depthImageView() const { return depthImageView_; }

    // Indexed by swapchain image index, NOT frame-in-flight index: present
    // operations aren't gated by the per-frame-in-flight fence, so reusing a
    // frame-indexed semaphore here can signal it while a previous present is
    // still consuming it. See:
    // https://docs.vulkan.org/guide/latest/swapchain_semaphore_reuse.html
    VkSemaphore renderFinishedSemaphore(size_t imageIndex) const {
        return renderFinishedSemaphores_[imageIndex];
    }

private:
    void create();
    void createImageViews();
    void createDepthResources();
    void destroyDepthResources();
    void createSyncObjects();
    void destroy();

    VulkanContext& ctx_;
    GLFWwindow* window_;

    bool vsync_ = true;
    VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
    std::vector<VkImage> images_;
    std::vector<VkImageView> imageViews_;
    VkFormat imageFormat_ = VK_FORMAT_UNDEFINED;
    VkExtent2D extent_{};
    float renderScale_ = 1.0f;
    VkExtent2D exactRenderExtent_{};
    bool canCopyTo_ = false;

    VkFormat depthFormat_ = VK_FORMAT_D32_SFLOAT;
    VkImage depthImage_ = VK_NULL_HANDLE;
    VkDeviceMemory depthImageMemory_ = VK_NULL_HANDLE;
    VkImageView depthImageView_ = VK_NULL_HANDLE;

    std::vector<VkSemaphore> renderFinishedSemaphores_;
};

#pragma once

#include <string>

#include "CommandContext.h"
#include "VulkanContext.h"

// A picture filling the window behind the splash screen, start menu and loading screen. Copied
// straight onto the window's image, cut to its shape, so it needs no pipeline.
class Backdrop {
public:
    // A JPEG. Throws if it cannot be read.
    Backdrop(VulkanContext& ctx, CommandContext& commands, const std::string& path);
    ~Backdrop();
    Backdrop(const Backdrop&) = delete;
    Backdrop& operator=(const Backdrop&) = delete;

    // The window's image must be ready to be copied to.
    void draw(VkCommandBuffer cmd, VkImage window, VkExtent2D size) const;

private:
    VulkanContext& ctx_;
    VkExtent2D size_{};
    VkImage image_ = VK_NULL_HANDLE;
    VkDeviceMemory memory_ = VK_NULL_HANDLE;
};

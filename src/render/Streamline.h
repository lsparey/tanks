#pragma once

#include <string>
#include <vector>

#include <vulkan/vulkan.h>

// NVIDIA Streamline, which is how the game reaches their DLSS. Its libraries are never part of the
// game: this loads them from where DlssFiles put them if a player asked for them, and otherwise does
// nothing, and Vulkan is used as it always was. One is loaded for each VulkanContext.
namespace Streamline {
// Before Vulkan starts. Afterwards loaded() says whether it is there, and status() why not.
void load();
bool loaded();
const std::string& status();
// After everything made on the device is gone but before the device is.
void unload();

// It could not be trusted to start last time, as the game ended while it did. It is left alone until
// told that the player wants to try again.
bool endedBadly();
// Whether all that keeps it from being tried is that, or that the files are not there.
bool missing();
// Whether it is worth offering: an RTX card, on Windows.
bool couldUse(VkPhysicalDevice card);
void tryAgain();
// The player has just been given the files: they are looked at again.
void filesChanged();

// What it needs switched on, of what there is.
std::vector<std::string> instanceExtensions();
std::vector<std::string> deviceExtensions(VkPhysicalDevice card);
// Adds to what is wanted. False if it needs something the game knows nothing of.
bool addFeatures(VkPhysicalDevice card, VkPhysicalDeviceVulkan12Features& wanted);
// Hands it the device. If it will not have it, it is unloaded again.
void connect(VkInstance instance, VkPhysicalDevice card, VkDevice device, uint32_t queueFamily);

// The calls it has to be told about. Vulkan's own when it is not there.
struct Calls {
    PFN_vkCreateSwapchainKHR createSwapchain;
    PFN_vkDestroySwapchainKHR destroySwapchain;
    PFN_vkGetSwapchainImagesKHR getSwapchainImages;
    PFN_vkAcquireNextImageKHR acquireNextImage;
    PFN_vkQueuePresentKHR queuePresent;
};
const Calls& calls();

// One of its functions, and one of its DLSS part's, once connected. For Dlss.cpp.
void* function(const char* name);
void* dlssFunction(const char* name);

// Around the first use of anything that has not yet been seen to work on this computer.
void beginTrying();
void worked();
}

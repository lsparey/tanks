#include "Backdrop.h"

#include <algorithm>
#include <memory>
#include <stdexcept>

#include "Buffer.h"
#include "SingleTimeCommands.h"
#include "VulkanCheck.h"
#include "VulkanUtils.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STB_IMAGE_STATIC
#include <stb_image.h>

namespace {
void move(VkCommandBuffer cmd, VkImage image, VkImageLayout from, VkImageLayout to, VkAccessFlags2 before, VkAccessFlags2 after) {
    VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    barrier.srcStageMask = barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
    barrier.srcAccessMask = before;
    barrier.dstAccessMask = after;
    barrier.oldLayout = from;
    barrier.newLayout = to;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkDependencyInfo info{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    info.imageMemoryBarrierCount = 1;
    info.pImageMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(cmd, &info);
}
}  // namespace

Backdrop::Backdrop(VulkanContext& ctx, CommandContext& commands, const std::string& path) : ctx_(ctx) {
    int width = 0, height = 0, channels = 0;
    std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(stbi_load(path.c_str(), &width, &height, &channels, 4), stbi_image_free);
    if (!pixels) throw std::runtime_error("could not read " + path);
    size_ = {uint32_t(width), uint32_t(height)};
    const VkDeviceSize bytes = VkDeviceSize(width) * height * 4;
    Buffer staging(ctx, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    staging.copyData(pixels.get(), bytes);

    VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    image.imageType = VK_IMAGE_TYPE_2D;
    image.format = VK_FORMAT_R8G8B8A8_SRGB;
    image.extent = {size_.width, size_.height, 1};
    image.mipLevels = image.arrayLayers = 1;
    image.samples = VK_SAMPLE_COUNT_1_BIT;
    image.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    VK_CHECK(vkCreateImage(ctx.device(), &image, nullptr, &image_));
    VkMemoryRequirements needs;
    vkGetImageMemoryRequirements(ctx.device(), image_, &needs);
    VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocation.allocationSize = needs.size;
    allocation.memoryTypeIndex = findMemoryType(ctx.physicalDevice(), needs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VK_CHECK(vkAllocateMemory(ctx.device(), &allocation, nullptr, &memory_));
    VK_CHECK(vkBindImageMemory(ctx.device(), image_, memory_, 0));

    VkCommandBuffer cmd = beginSingleTimeCommands(ctx, commands);
    move(cmd, image_, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = image.extent;
    vkCmdCopyBufferToImage(cmd, staging.handle(), image_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    move(cmd, image_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_2_TRANSFER_WRITE_BIT,
         VK_ACCESS_2_TRANSFER_READ_BIT);
    endSingleTimeCommands(ctx, commands, cmd);
}

Backdrop::~Backdrop() {
    vkDestroyImage(ctx_.device(), image_, nullptr);
    vkFreeMemory(ctx_.device(), memory_, nullptr);
}

void Backdrop::draw(VkCommandBuffer cmd, VkImage window, VkExtent2D size) const {
    // As much of the picture as fits the window's shape. What is lost comes off the left and
    // top more than the right and bottom, where the tank is.
    const double scale = std::min(double(size_.width) / size.width, double(size_.height) / size.height);
    const int w = std::clamp(int(size.width * scale), 1, int(size_.width)), h = std::clamp(int(size.height * scale), 1, int(size_.height));
    const int x = int((size_.width - w) * 0.75), y = int((size_.height - h) * 0.75);
    VkImageBlit part{};
    part.srcSubresource = part.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    part.srcOffsets[0] = {x, y, 0};
    part.srcOffsets[1] = {x + w, y + h, 1};
    part.dstOffsets[1] = {int32_t(size.width), int32_t(size.height), 1};
    vkCmdBlitImage(cmd, image_, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, window, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &part, VK_FILTER_LINEAR);
}

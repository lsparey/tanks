#include "Fsr.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <utility>

#include "CommandContext.h"
#include "Dlss.h"
#include "SingleTimeCommands.h"
#include "VulkanCheck.h"
#include "VulkanContext.h"
#include "VulkanUtils.h"
#include "../io/GameFiles.h"

Fsr::Trial Fsr::trial;

namespace {
// The frames in flight must not outnumber the two sets of constants and descriptors.
static_assert(CommandContext::kFramesInFlight <= 2);

constexpr VkDeviceSize kBlock = 256;  // room for each block of constants; the most any card aligns to
enum Block : int { Main, Pyramid, BlockCount };
constexpr VkDeviceSize kFrameBlocks = kBlock * BlockCount;
constexpr VkFormat kPicture = VK_FORMAT_R16G16B16A16_SFLOAT;

struct PyramidConstants {
    uint32_t mips, groups;
    glm::uvec2 offset, render;
};

VkPipeline makePipeline(VkDevice device, VkPipelineLayout layout, const char* pass) {
    const std::string path = gameFile("/shaders/fsr_" + std::string(pass) + ".comp.spv");
    std::ifstream file(path, std::ios::ate | std::ios::binary);
    if (!file) throw std::runtime_error("failed to open file: " + path);
    std::vector<uint32_t> code(size_t(file.tellg()) / 4);
    file.seekg(0);
    file.read(reinterpret_cast<char*>(code.data()), std::streamsize(code.size() * 4));
    VkShaderModuleCreateInfo module{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    module.codeSize = code.size() * 4;
    module.pCode = code.data();
    VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    info.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    info.stage.pName = "main";
    info.layout = layout;
    VK_CHECK(vkCreateShaderModule(device, &module, nullptr, &info.stage.module));
    VkPipeline pipeline = VK_NULL_HANDLE;
    const VkResult result = vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline);
    vkDestroyShaderModule(device, info.stage.module, nullptr);
    VK_CHECK(result);
    return pipeline;
}

// Everything written so far is there for what follows.
void barrier(VkCommandBuffer cmd, VkPipelineStageFlags2 from, VkPipelineStageFlags2 to) {
    VkMemoryBarrier2 memory{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    memory.srcStageMask = from;
    memory.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
    memory.dstStageMask = to;
    memory.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    VkDependencyInfo info{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    info.memoryBarrierCount = 1;
    info.pMemoryBarriers = &memory;
    vkCmdPipelineBarrier2(cmd, &info);
}

void moveImage(VkCommandBuffer cmd, VkImage image, VkImageLayout from, VkImageLayout to, VkPipelineStageFlags2 after,
               VkAccessFlags2 written, VkPipelineStageFlags2 before, VkAccessFlags2 used) {
    VkImageMemoryBarrier2 move{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    move.srcStageMask = after;
    move.srcAccessMask = written;
    move.dstStageMask = before;
    move.dstAccessMask = used;
    move.oldLayout = from;
    move.newLayout = to;
    move.srcQueueFamilyIndex = move.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    move.image = image;
    move.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0, 1};
    VkDependencyInfo info{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    info.imageMemoryBarrierCount = 1;
    info.pImageMemoryBarriers = &move;
    vkCmdPipelineBarrier2(cmd, &info);
}

uint32_t groups(uint32_t pixels, uint32_t size) { return (pixels + size - 1) / size; }
}  // namespace

Fsr::Fsr(VulkanContext& ctx) : ctx_(ctx) {
    available_ = ctx.storageImageFormats();
    status_ = available_ ? "available" : "needs storage images of every format, which this card lacks";
}

Fsr::~Fsr() {
    stop();
    const VkDevice device = ctx_.device();
    for (int i = 0; i < kPasses; ++i) {
        vkDestroyPipeline(device, pipelines_[i], nullptr);
        vkDestroyPipelineLayout(device, layouts_[i], nullptr);
        vkDestroyDescriptorSetLayout(device, setLayouts_[i], nullptr);
    }
    vkDestroyDescriptorPool(device, pool_, nullptr);
    vkDestroySampler(device, nearest_, nullptr);
    vkDestroySampler(device, linear_, nullptr);
    vkDestroyBuffer(device, constantsBuffer_, nullptr);
    vkFreeMemory(device, constantsMemory_, nullptr);
}

std::optional<VkExtent2D> Fsr::renderExtent(int mode, VkExtent2D output) const {
    constexpr float kRatios[ModeCount] = {0, 1.5f, 1.7f, 2.0f, 3.0f, 1.0f};
    // The pyramid of half-size pictures needs six levels.
    if (!available_ || mode <= Off || mode >= ModeCount || output.width < 256 || output.height < 256) return {};
    return VkExtent2D{uint32_t(output.width / kRatios[mode]), uint32_t(output.height / kRatios[mode])};
}

uint32_t Fsr::modes(VkExtent2D output) const {
    uint32_t found = 0;
    for (int mode = Quality; mode < ModeCount; ++mode)
        if (renderExtent(mode, output)) found |= 1u << mode;
    return found;
}

void Fsr::createImage(ImageId id, VkFormat format, uint32_t width, uint32_t height, uint32_t levels) {
    Image& made = images_[id];
    VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    image.imageType = VK_IMAGE_TYPE_2D;
    image.format = format;
    image.extent = {width, height, 1};
    image.mipLevels = levels;
    image.arrayLayers = 1;
    image.samples = VK_SAMPLE_COUNT_1_BIT;
    image.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    VK_CHECK(vkCreateImage(ctx_.device(), &image, nullptr, &made.image));
    VkMemoryRequirements needs;
    vkGetImageMemoryRequirements(ctx_.device(), made.image, &needs);
    VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocation.allocationSize = needs.size;
    allocation.memoryTypeIndex = findMemoryType(ctx_.physicalDevice(), needs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VK_CHECK(vkAllocateMemory(ctx_.device(), &allocation, nullptr, &made.memory));
    VK_CHECK(vkBindImageMemory(ctx_.device(), made.image, made.memory, 0));
    VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view.image = made.image;
    view.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view.format = format;
    view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, 1};
    VK_CHECK(vkCreateImageView(ctx_.device(), &view, nullptr, &made.view));
    if (id != Mips) return;
    for (uint32_t level = 0; level < made.levels.size(); ++level) {
        view.subresourceRange.baseMipLevel = level;
        view.subresourceRange.levelCount = 1;
        VK_CHECK(vkCreateImageView(ctx_.device(), &view, nullptr, &made.levels[level]));
    }
}

namespace {
constexpr const char* kPassNames[] = {"prepare_inputs", "luma_pyramid", "shading_change_pyramid", "shading_change",
                                      "prepare_reactivity", "luma_instability", "accumulate"};
// Where each pass's shader looks for things: binding numbers from its file in third_party/fsr3.
// First come the pictures it reads, then those it writes, then its blocks of constants.
struct PassShape {
    int read, written, blocks;
};
constexpr PassShape kShapes[] = {{3, 5, 1}, {2, 9, 2}, {4, 7, 2}, {1, 1, 1}, {9, 3, 1}, {7, 2, 1}, {9, 3, 1}};
constexpr uint32_t kNearestBinding = 1000, kLinearBinding = 1001;
}  // namespace

// Made when first used: most people never will.
void Fsr::createPipelines() {
    const VkDevice device = ctx_.device();
    VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler.maxLod = VK_LOD_CLAMP_NONE;
    VK_CHECK(vkCreateSampler(device, &sampler, nullptr, &nearest_));
    sampler.magFilter = sampler.minFilter = VK_FILTER_LINEAR;
    sampler.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    VK_CHECK(vkCreateSampler(device, &sampler, nullptr, &linear_));

    uint32_t read = 0, written = 0, blocks = 0;
    for (int i = 0; i < kPasses; ++i) {
        const PassShape& shape = kShapes[i];
        std::vector<VkDescriptorSetLayoutBinding> bindings;
        const auto add = [&](uint32_t binding, VkDescriptorType type) {
            bindings.push_back({binding, type, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr});
        };
        uint32_t next = 0;
        for (int n = 0; n < shape.read; ++n) add(next++, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE);
        for (int n = 0; n < shape.written; ++n) add(next++, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE);
        for (int n = 0; n < shape.blocks; ++n) add(next++, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
        add(kNearestBinding, VK_DESCRIPTOR_TYPE_SAMPLER);
        add(kLinearBinding, VK_DESCRIPTOR_TYPE_SAMPLER);
        read += shape.read;
        written += shape.written;
        blocks += shape.blocks;
        VkDescriptorSetLayoutCreateInfo set{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        set.bindingCount = uint32_t(bindings.size());
        set.pBindings = bindings.data();
        VK_CHECK(vkCreateDescriptorSetLayout(device, &set, nullptr, &setLayouts_[i]));
        VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layout.setLayoutCount = 1;
        layout.pSetLayouts = &setLayouts_[i];
        VK_CHECK(vkCreatePipelineLayout(device, &layout, nullptr, &layouts_[i]));
        pipelines_[i] = makePipeline(device, layouts_[i], kPassNames[i]);
    }

    const VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 2 * read},
                                          {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 2 * written},
                                          {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 2 * blocks},
                                          {VK_DESCRIPTOR_TYPE_SAMPLER, 2 * 2 * kPasses}};
    VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool.maxSets = 2 * kPasses;
    pool.poolSizeCount = uint32_t(std::size(sizes));
    pool.pPoolSizes = sizes;
    VK_CHECK(vkCreateDescriptorPool(device, &pool, nullptr, &pool_));
    for (auto& sets : sets_) {
        VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        allocate.descriptorPool = pool_;
        allocate.descriptorSetCount = kPasses;
        allocate.pSetLayouts = setLayouts_.data();
        VK_CHECK(vkAllocateDescriptorSets(device, &allocate, sets.data()));
    }

    VkBufferCreateInfo buffer{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    buffer.size = 2 * kFrameBlocks;
    buffer.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
    VK_CHECK(vkCreateBuffer(device, &buffer, nullptr, &constantsBuffer_));
    VkMemoryRequirements needs;
    vkGetBufferMemoryRequirements(device, constantsBuffer_, &needs);
    VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocation.allocationSize = needs.size;
    allocation.memoryTypeIndex = findMemoryType(ctx_.physicalDevice(), needs.memoryTypeBits,
                                                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    VK_CHECK(vkAllocateMemory(device, &allocation, nullptr, &constantsMemory_));
    VK_CHECK(vkBindBufferMemory(device, constantsBuffer_, constantsMemory_, 0));
    void* mapped = nullptr;
    VK_CHECK(vkMapMemory(device, constantsMemory_, 0, VK_WHOLE_SIZE, 0, &mapped));
    mapped_ = static_cast<char*>(mapped);
}

void Fsr::clear(VkCommandBuffer cmd, ImageId id, VkClearColorValue value) {
    const VkImageSubresourceRange all{VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0, 1};
    vkCmdClearColorImage(cmd, images_[id].image, VK_IMAGE_LAYOUT_GENERAL, &value, 1, &all);
}

bool Fsr::start(CommandContext& commands, VkExtent2D render, VkExtent2D output) {
    stop();
    if (!available_) return false;
    if (!mapped_) createPipelines();
    render_ = render;
    size_ = output;
    const uint32_t w = render.width, h = render.height, halfW = w / 2, halfH = h / 2;
    mipLevels_ = uint32_t(std::floor(std::log2(double(std::max(halfW, halfH))))) + 1;
    for (int one : {0, 1}) {
        createImage(ImageId(Accumulation + one), VK_FORMAT_R8_UNORM, w, h);
        createImage(ImageId(Luma + one), VK_FORMAT_R16_SFLOAT, w, h);
        createImage(ImageId(Upscaled + one), kPicture, output.width, output.height);
        createImage(ImageId(LumaHistory + one), kPicture, w, h);
    }
    createImage(Intermediate, VK_FORMAT_R16_SFLOAT, w, h);
    createImage(ShadingChange, VK_FORMAT_R8_UNORM, halfW, halfH);
    createImage(NewLocks, VK_FORMAT_R8_UNORM, output.width, output.height);
    createImage(Mips, VK_FORMAT_R16G16_SFLOAT, halfW, halfH, mipLevels_);
    createImage(FarthestHalf, VK_FORMAT_R16_SFLOAT, halfW, halfH);
    createImage(MipCounter, VK_FORMAT_R32_UINT, 1, 1);
    createImage(ReactiveMasks, VK_FORMAT_R8G8B8A8_UNORM, w, h);
    createImage(NoMask, VK_FORMAT_R8_UNORM, 1, 1);
    createImage(FrameInfo, VK_FORMAT_R32G32B32A32_SFLOAT, 1, 1);
    createImage(DilatedDepth, VK_FORMAT_R32_SFLOAT, w, h);
    createImage(DilatedMotion, VK_FORMAT_R16G16_SFLOAT, w, h);
    createImage(PreviousDepth, VK_FORMAT_R32_UINT, w, h);
    createImage(Output, kPicture, output.width, output.height);

    // Whatever was in this memory before must never show, so all of it starts at nothing.
    VkCommandBuffer cmd = beginSingleTimeCommands(ctx_, commands);
    for (int id = 0; id < ImageCount; ++id) {
        moveImage(cmd, images_[id].image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_NONE, 0,
                  VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
        clear(cmd, ImageId(id), {});
    }
    endSingleTimeCommands(ctx_, commands, cmd);
    constants_ = {};
    frame_ = 0;
    running_ = true;
    return true;
}

void Fsr::setInputs(VkImageView colour, VkImageView motion, VkImageView depth) {
    if (!running_) return;
    for (int odd : {0, 1}) {
        const auto before = [&](ImageId pair) { return ImageId(pair + odd); };
        const auto now = [&](ImageId pair) { return ImageId(pair + 1 - odd); };
        // Unlike the other pairs, this one is read in the frame it is written.
        const ImageId luma = before(Luma), lumaBefore = now(Luma);
        // In the order of the bindings: see kShapes.
        const std::vector<ImageId> uses[kPasses] = {
            {InMotion, InDepth, InColour, DilatedMotion, DilatedDepth, PreviousDepth, Intermediate, luma},
            {luma, Intermediate, MipCounter, FrameInfo, Mips, Mips, Mips, Mips, Mips, Mips, FarthestHalf},
            {luma, lumaBefore, DilatedMotion, FrameInfo, MipCounter, Mips, Mips, Mips, Mips, Mips, Mips},
            {Mips, ShadingChange},
            {PreviousDepth, DilatedMotion, DilatedDepth, NoMask, NoMask, before(Accumulation), ShadingChange, luma, FrameInfo,
             ReactiveMasks, NewLocks, now(Accumulation)},
            {FrameInfo, ReactiveMasks, DilatedMotion, FrameInfo, before(LumaHistory), FarthestHalf, luma, now(LumaHistory), Intermediate},
            // The fifth is a table for a way of sampling that this build does not use.
            {FrameInfo, ReactiveMasks, DilatedMotion, before(Upscaled), NoMask, FarthestHalf, luma, Intermediate, InColour,
             now(Upscaled), Output, NewLocks},
        };
        for (int i = 0; i < kPasses; ++i) {
            const PassShape& shape = kShapes[i];
            if (int(uses[i].size()) != shape.read + shape.written) throw std::logic_error("an FSR pass has the wrong number of pictures");
            std::vector<VkDescriptorImageInfo> pictures;
            uint32_t level = 0;
            for (int n = 0; n < shape.read + shape.written; ++n) {
                const ImageId id = uses[i][n];
                if (id == InColour || id == InMotion || id == InDepth)
                    pictures.push_back({VK_NULL_HANDLE, id == InColour ? colour : id == InMotion ? motion : depth, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL});
                else
                    pictures.push_back({VK_NULL_HANDLE, id == Mips && n >= shape.read ? images_[id].levels[level++] : images_[id].view, VK_IMAGE_LAYOUT_GENERAL});
            }
            const VkDescriptorImageInfo samplers[] = {{nearest_, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED},
                                                      {linear_, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED}};
            const VkDescriptorBufferInfo blocks[] = {{constantsBuffer_, odd * kFrameBlocks + Main * kBlock, kBlock},
                                                     {constantsBuffer_, odd * kFrameBlocks + Pyramid * kBlock, kBlock}};
            std::vector<VkWriteDescriptorSet> writes;
            const auto write = [&](uint32_t binding, VkDescriptorType type) -> VkWriteDescriptorSet& {
                VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
                w.dstSet = sets_[odd][i];
                w.dstBinding = binding;
                w.descriptorCount = 1;
                w.descriptorType = type;
                writes.push_back(w);
                return writes.back();
            };
            uint32_t next = 0;
            for (const VkDescriptorImageInfo& picture : pictures) {
                write(next, int(next) < shape.read ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE).pImageInfo = &picture;
                ++next;
            }
            for (int n = 0; n < shape.blocks; ++n) write(next++, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER).pBufferInfo = &blocks[n];
            write(kNearestBinding, VK_DESCRIPTOR_TYPE_SAMPLER).pImageInfo = &samplers[0];
            write(kLinearBinding, VK_DESCRIPTOR_TYPE_SAMPLER).pImageInfo = &samplers[1];
            vkUpdateDescriptorSets(ctx_.device(), uint32_t(writes.size()), writes.data(), 0, nullptr);
        }
    }
}

void Fsr::stop() {
    for (Image& image : images_) {
        for (VkImageView level : image.levels) vkDestroyImageView(ctx_.device(), level, nullptr);
        vkDestroyImageView(ctx_.device(), image.view, nullptr);
        vkDestroyImage(ctx_.device(), image.image, nullptr);
        vkFreeMemory(ctx_.device(), image.memory, nullptr);
        image = {};
    }
    running_ = false;
}

void Fsr::evaluate(VkCommandBuffer cmd, const Input& in) {
    const uint32_t odd = frame_ & 1u;
    const bool reset = in.reset || frame_ == 0;
    ++frame_;

    Constants& c = constants_;
    c.previousRender = c.render;
    c.previousOutput = c.output;
    c.render = c.mostRender = {int(render_.width), int(render_.height)};
    c.output = c.mostOutput = {int(size_.width), int(size_.height)};
    // The terms that turn a depth in the picture back into a distance, and a place in it into a direction.
    c.deviceToViewDepth = {-in.projection[2][2], in.projection[3][2], 1.0f / in.projection[0][0], 1.0f / std::abs(in.projection[1][1])};
    c.tanHalfWidth = 1.0f / in.projection[0][0];
    c.previousJitter = c.jitter;
    c.jitter = in.jitter * trial.jitterSign;
    // Ours say how far things came, as a share of the picture; it wants the way back.
    c.motionScale = -trial.motionSign;
    c.downscale = glm::vec2(c.render) / glm::vec2(c.output);
    c.motionJitter = {};
    c.jitterPhases = float(Dlss::jitterPhases(render_, size_));
    c.seconds = std::clamp(in.milliseconds / 1000.0f, 0.0f, 1.0f);
    c.exposureChange = 1.0f;
    c.viewToMetres = 1.0f;
    c.frame = reset ? 0.0f : c.frame + 1.0f;
    c.velocityFactor = c.reactiveness = c.shadingChange = 1.0f;
    c.accumulationPerFrame = 1.0f / 3.0f;
    c.leastAccumulation = -1.0f / 3.0f;

    // The pyramid is made in tiles of 64.
    const glm::uvec2 tiles(groups(render_.width, 64), groups(render_.height, 64));
    const PyramidConstants pyramid{uint32_t(std::min(std::floor(std::log2(double(std::max(render_.width, render_.height)))), 12.0)),
                                   tiles.x * tiles.y, {0, 0}, {render_.width, render_.height}};
    char* const blocks = mapped_ + odd * kFrameBlocks;
    static_assert(sizeof(Constants) <= kBlock);
    std::memcpy(blocks + Main * kBlock, &c, sizeof(c));
    std::memcpy(blocks + Pyramid * kBlock, &pyramid, sizeof(pyramid));

    // The last frame may still be using all this.
    moveImage(cmd, images_[Output].image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, 0,
              VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    barrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_2_CLEAR_BIT);
    if (reset) {
        clear(cmd, ImageId(Accumulation + odd), {});
        clear(cmd, FrameInfo, {{-1.0f, 1.0f, 0.0f, 0.0f}});
    }
    clear(cmd, MipCounter, {});
    clear(cmd, Mips, {});
    VkClearColorValue farthest{};
    farthest.uint32[0] = glm::floatBitsToUint(1.0f);  // a depth, held as whole numbers so the least can be kept
    clear(cmd, PreviousDepth, farthest);

    const glm::uvec2 drawn(groups(render_.width, 8), groups(render_.height, 8));
    const glm::uvec2 sizes[kPasses] = {drawn, tiles, tiles, {groups(render_.width / 2, 8), groups(render_.height / 2, 8)}, drawn, drawn,
                                       {groups(size_.width, 8), groups(size_.height, 8)}};
    for (int i = 0; i < kPasses; ++i) {
        barrier(cmd, i ? VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT : VK_PIPELINE_STAGE_2_CLEAR_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipelines_[i]);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layouts_[i], 0, 1, &sets_[odd][i], 0, nullptr);
        vkCmdDispatch(cmd, sizes[i].x, sizes[i].y, 1);
    }
    moveImage(cmd, images_[Output].image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
              VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}

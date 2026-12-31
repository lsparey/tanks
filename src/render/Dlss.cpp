#include "Dlss.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <iterator>

#include <sl.h>
#include <sl_dlss.h>

#include "Streamline.h"
#include "VulkanCheck.h"
#include "VulkanUtils.h"

Dlss::Trial Dlss::trial;

// NVIDIA's own table, from their RTX UI Developer Guidelines.
Dlss::Mode Dlss::automatic(VkExtent2D output) {
    const double pixels = double(output.width) * output.height;
    if (pixels <= 3.69e6) return Quality;
    if (pixels <= 8.3e6) return Performance;
    return UltraPerformance;
}

uint32_t Dlss::jitterPhases(VkExtent2D render, VkExtent2D output) {
    if (!render.width) return 8;
    const double ratio = double(output.width) / render.width;
    return std::max(8u, uint32_t(std::ceil(8.0 * ratio * ratio - 0.01)));
}

float Dlss::textureBias(VkExtent2D render, VkExtent2D output) {
    if (trial.textureBias) return *trial.textureBias;
    if (!render.width || !output.width) return 0.0f;
    return std::min(0.0f, float(std::log2(double(render.width) / output.width)) - 1.0f);
}

namespace {
const sl::ViewportHandle kPicture{0u};  // there is only ever the one

template <typename Function>
Function* core(const char* name) { return reinterpret_cast<Function*>(Streamline::function(name)); }

std::string describe(sl::Result result) { return "error " + std::to_string(int(result)); }

sl::DLSSMode quality(int mode) {
    switch (mode) {
        case Dlss::Quality: return sl::DLSSMode::eMaxQuality;
        case Dlss::Balanced: return sl::DLSSMode::eBalanced;
        case Dlss::UltraPerformance: return sl::DLSSMode::eUltraPerformance;
        case Dlss::Dlaa: return sl::DLSSMode::eDLAA;
        default: return sl::DLSSMode::eMaxPerformance;
    }
}

// The scene's own linear light, before exposure and tone.
sl::DLSSOptions options(int mode, VkExtent2D output) {
    sl::DLSSOptions o;
    o.mode = quality(mode);
    o.outputWidth = output.width;
    o.outputHeight = output.height;
    o.colorBuffersHDR = sl::Boolean::eTrue;
    o.useAutoExposure = sl::Boolean::eTrue;
    return o;
}

void moveOutput(VkCommandBuffer cmd, VkImage image, VkImageLayout from, VkImageLayout to, VkPipelineStageFlags2 after,
                VkAccessFlags2 written, VkPipelineStageFlags2 before, VkAccessFlags2 used) {
    VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    barrier.srcStageMask = after;
    barrier.srcAccessMask = written;
    barrier.dstStageMask = before;
    barrier.dstAccessMask = used;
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

Dlss::Dlss(VulkanContext& ctx) : ctx_(ctx), status_(Streamline::status()) {
    if (!Streamline::loaded()) return;
    sizes_ = Streamline::dlssFunction("slDLSSGetOptimalSettings");
    choose_ = Streamline::dlssFunction("slDLSSSetOptions");
    available_ = sizes_ && choose_ && Streamline::function("slGetNewFrameToken") && Streamline::function("slSetConstants") &&
                 Streamline::function("slEvaluateFeature") && Streamline::function("slFreeResources");
    if (!available_) status_ = "its library is not the one expected";
}

Dlss::~Dlss() { stop(); }

std::optional<VkExtent2D> Dlss::renderExtent(int mode, VkExtent2D output) const {
    if (mode == Auto) mode = automatic(output);
    if (!available_ || mode <= Off || mode >= ModeCount || output.width < 64 || output.height < 32) return {};
    // The menu asks several times a frame.
    if (output.width != asked_.width || output.height != asked_.height) {
        asked_ = output;
        answers_.fill({});
    }
    auto& answer = answers_[size_t(mode)];
    if (!answer) {
        sl::DLSSOptimalSettings best;
        const sl::Result result = reinterpret_cast<PFun_slDLSSGetOptimalSettings*>(sizes_)(options(mode, output), best);
        answer = result == sl::Result::eOk ? VkExtent2D{best.optimalRenderWidth, best.optimalRenderHeight} : VkExtent2D{};
    }
    if (!answer->width || !answer->height) return {};
    return *answer;
}

bool Dlss::start(int mode, VkExtent2D render, VkExtent2D output) {
    stop();
    if (!available_) return false;
    if (mode == Auto) mode = automatic(output);
    render_ = render;
    size_ = output;

    VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    image.imageType = VK_IMAGE_TYPE_2D;
    image.format = kOutputFormat;
    image.extent = {output.width, output.height, 1};
    image.mipLevels = image.arrayLayers = 1;
    image.samples = VK_SAMPLE_COUNT_1_BIT;
    image.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    VK_CHECK(vkCreateImage(ctx_.device(), &image, nullptr, &output_));
    VkMemoryRequirements needs;
    vkGetImageMemoryRequirements(ctx_.device(), output_, &needs);
    VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocation.allocationSize = needs.size;
    allocation.memoryTypeIndex = findMemoryType(ctx_.physicalDevice(), needs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VK_CHECK(vkAllocateMemory(ctx_.device(), &allocation, nullptr, &memory_));
    VK_CHECK(vkBindImageMemory(ctx_.device(), output_, memory_, 0));
    VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view.image = output_;
    view.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view.format = kOutputFormat;
    view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VK_CHECK(vkCreateImageView(ctx_.device(), &view, nullptr, &outputView_));

    const sl::Result result = reinterpret_cast<PFun_slDLSSSetOptions*>(choose_)(kPicture, options(mode, output));
    if (result != sl::Result::eOk) {
        status_ = "could not be set up: " + describe(result);
        std::cerr << "DLSS " << status_ << '\n';
        available_ = false;
        destroyOutput();
        return false;
    }
    running_ = true;
    if (!proven_) Streamline::beginTrying();
    return true;
}

void Dlss::stop() {
    // It keeps what it made for the last size until told otherwise.
    if (running_ && used_) core<PFun_slFreeResources>("slFreeResources")(sl::kFeatureDLSS, kPicture);
    if (running_ && !proven_) Streamline::worked();
    running_ = false;
    used_ = 0;
    destroyOutput();
}

bool Dlss::evaluate(VkCommandBuffer cmd, const Input& in) {
    // Kept until it has drawn a few and the card has finished with them.
    if (!proven_ && used_ == 10) {
        proven_ = true;
        Streamline::worked();
    }
    const auto picture = [&](VkImage image, VkImageView view, VkFormat format, VkExtent2D extent, VkImageLayout layout, VkImageUsageFlags usage) {
        sl::Resource r(sl::ResourceType::eTex2d, image, nullptr, view, uint32_t(layout));
        r.width = extent.width;
        r.height = extent.height;
        r.nativeFormat = format;
        r.mipLevels = r.arrayLayers = 1;
        r.flags = 0;
        r.usage = usage;
        return r;
    };
    constexpr VkImageLayout kRead = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    constexpr VkImageUsageFlags kDrawn = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    sl::Resource colour = picture(in.colour, in.colourView, in.colourFormat, render_, kRead, kDrawn);
    sl::Resource motion = picture(in.motion, in.motionView, in.motionFormat, render_, kRead, kDrawn);
    sl::Resource depth = picture(in.depth, in.depthView, in.depthFormat, render_, kRead, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    sl::Resource out = picture(output_, outputView_, kOutputFormat, size_, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT);
    const sl::Extent drawn{0, 0, render_.width, render_.height}, shown{0, 0, size_.width, size_.height};
    const sl::ResourceTag tags[] = {
        {&colour, sl::kBufferTypeScalingInputColor, sl::ResourceLifecycle::eValidUntilEvaluate, &drawn},
        {&motion, sl::kBufferTypeMotionVectors, sl::ResourceLifecycle::eValidUntilEvaluate, &drawn},
        {&depth, sl::kBufferTypeDepth, sl::ResourceLifecycle::eValidUntilEvaluate, &drawn},
        {&out, sl::kBufferTypeScalingOutputColor, sl::ResourceLifecycle::eValidUntilEvaluate, &shown},
    };

    sl::Constants frame;
    // Ours say how far things came, as a share of the picture; it wants the way back.
    frame.mvecScale = {-trial.motionSign.x, -trial.motionSign.y};
    frame.jitterOffset = {in.jitter.x * trial.jitterSign.x, in.jitter.y * trial.jitterSign.y};
    frame.reset = in.reset ? sl::Boolean::eTrue : sl::Boolean::eFalse;
    frame.depthInverted = frame.motionVectors3D = frame.motionVectorsJittered = sl::Boolean::eFalse;
    frame.cameraMotionIncluded = sl::Boolean::eTrue;
    // Where the camera is matters only to what is made without motion or to extra frames, neither
    // of which this does. It is only looked at for having been filled in.
    for (sl::float4x4* m : {&frame.cameraViewToClip, &frame.clipToCameraView, &frame.clipToLensClip, &frame.clipToPrevClip, &frame.prevClipToClip})
        for (uint32_t i = 0; i < 4; ++i) m->setRow(i, {i == 0 ? 1.0f : 0.0f, i == 1 ? 1.0f : 0.0f, i == 2 ? 1.0f : 0.0f, i == 3 ? 1.0f : 0.0f});
    frame.cameraPinholeOffset = {0.0f, 0.0f};
    frame.cameraPos = {0.0f, 0.0f, 0.0f};
    frame.cameraRight = {1.0f, 0.0f, 0.0f};
    frame.cameraUp = {0.0f, 1.0f, 0.0f};
    frame.cameraFwd = {0.0f, 0.0f, 1.0f};
    frame.cameraNear = 0.1f;
    frame.cameraFar = 1000.0f;
    frame.cameraFOV = 1.0f;
    frame.cameraAspectRatio = float(size_.width) / float(size_.height);

    // One image for every frame: the last one's reading of it comes first.
    moveOutput(cmd, output_, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, 0,
               VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    sl::FrameToken* token = nullptr;
    sl::Result result = core<PFun_slGetNewFrameToken>("slGetNewFrameToken")(token, nullptr);
    if (result == sl::Result::eOk) result = core<PFun_slSetConstants>("slSetConstants")(frame, *token, kPicture);
    if (result == sl::Result::eOk) {
        const sl::BaseStructure* inputs[] = {&kPicture, &tags[0], &tags[1], &tags[2], &tags[3]};
        ++used_;
        result = core<PFun_slEvaluateFeature>("slEvaluateFeature")(sl::kFeatureDLSS, *token, inputs, uint32_t(std::size(inputs)), cmd);
    }
    moveOutput(cmd, output_, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
               VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    if (result == sl::Result::eOk) return true;
    status_ = "stopped working: " + describe(result);
    std::cerr << "DLSS " << status_ << '\n';
    available_ = false;
    return false;
}

uint32_t Dlss::modes(VkExtent2D output) const {
    if (output.width < 1920 || output.height < 1080) return 0;  // NVIDIA's least
    uint32_t found = 0;
    for (int mode = Auto; mode < ModeCount; ++mode)
        if (renderExtent(mode, output)) found |= 1u << mode;
    return found;
}

void Dlss::destroyOutput() {
    if (outputView_) vkDestroyImageView(ctx_.device(), outputView_, nullptr);
    if (output_) vkDestroyImage(ctx_.device(), output_, nullptr);
    if (memory_) vkFreeMemory(ctx_.device(), memory_, nullptr);
    outputView_ = VK_NULL_HANDLE;
    output_ = VK_NULL_HANDLE;
    memory_ = VK_NULL_HANDLE;
}

#include "Dlss.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iostream>
#include <sstream>
#include <system_error>

#include "SingleTimeCommands.h"
#include "VulkanCheck.h"
#include "VulkanUtils.h"
#include "../core/SavedSettings.h"
#include "../io/GameFiles.h"

#ifdef TANKS_DLSS
#include <nvsdk_ngx_helpers.h>
#include <nvsdk_ngx_helpers_vk.h>
#endif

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

#ifdef TANKS_DLSS

namespace {
constexpr uint32_t kNvidia = 0x10DE;
// Tells NVIDIA's driver this game from others. Never change it.
constexpr const char* kProject = "b3f0a6de-7c1b-4d0e-9a4c-2f8e6b51d7a3";
constexpr const char* kEngineVersion = "1.0";

// A place it may write its logs, and where its library is besides the program's own folder.
struct Places {
    std::wstring data;
    std::wstring library;
    const wchar_t* list[1];
    NVSDK_NGX_FeatureCommonInfo common{};
    NVSDK_NGX_FeatureDiscoveryInfo discovery{};

    Places() {
        std::error_code error;
        std::filesystem::path folder = SavedSettings::file(isPackagedGame()).parent_path();
        if (folder.empty()) folder = std::filesystem::temp_directory_path(error);
        std::filesystem::create_directories(folder, error);
        data = folder.wstring();
        library = programFolder().wstring();
        list[0] = library.c_str();
        common.PathListInfo.Path = list;
        common.PathListInfo.Length = 1;
        discovery.SDKVersion = NVSDK_NGX_Version_API;
        discovery.FeatureID = NVSDK_NGX_Feature_SuperSampling;
        discovery.Identifier.IdentifierType = NVSDK_NGX_Application_Identifier_Type_Project_Id;
        discovery.Identifier.v.ProjectDesc.ProjectId = kProject;
        discovery.Identifier.v.ProjectDesc.EngineType = NVSDK_NGX_ENGINE_TYPE_CUSTOM;
        discovery.Identifier.v.ProjectDesc.EngineVersion = kEngineVersion;
        discovery.ApplicationDataPath = data.c_str();
        discovery.FeatureInfo = &common;
    }
};
Places& places() {
    static Places p;
    return p;
}

std::string describe(NVSDK_NGX_Result result) {
    std::string text;
    for (const wchar_t* c = GetNGXResultAsString(result); c && *c; ++c) text += *c < 128 ? char(*c) : '?';
    std::ostringstream code;
    code << text << " (0x" << std::hex << uint32_t(result) << ')';
    return code.str();
}

bool isNvidia(VkPhysicalDevice card) {
    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(card, &properties);
    return properties.vendorID == kNvidia;
}

std::vector<std::string> ofThose(const VkExtensionProperties* wanted, uint32_t count, const std::vector<VkExtensionProperties>& had) {
    std::vector<std::string> names;
    for (uint32_t i = 0; i < count; ++i) {
        // Part of Vulkan itself since 1.2, which the game asks for; the two may not be mixed.
        if (std::strcmp(wanted[i].extensionName, "VK_EXT_buffer_device_address") == 0) continue;
        const bool there = std::any_of(had.begin(), had.end(), [&](const auto& e) { return std::strcmp(e.extensionName, wanted[i].extensionName) == 0; });
        if (there) names.emplace_back(wanted[i].extensionName);
        else std::cerr << "DLSS asks for " << wanted[i].extensionName << ", which is missing\n";
    }
    return names;
}

NVSDK_NGX_PerfQuality_Value quality(int mode) {
    switch (mode) {
        case Dlss::Quality: return NVSDK_NGX_PerfQuality_Value_MaxQuality;
        case Dlss::Balanced: return NVSDK_NGX_PerfQuality_Value_Balanced;
        case Dlss::UltraPerformance: return NVSDK_NGX_PerfQuality_Value_UltraPerformance;
        case Dlss::Dlaa: return NVSDK_NGX_PerfQuality_Value_DLAA;
        default: return NVSDK_NGX_PerfQuality_Value_MaxPerf;
    }
}

NVSDK_NGX_Parameter* parameters(void* p) { return static_cast<NVSDK_NGX_Parameter*>(p); }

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

bool Dlss::inBuild() { return true; }

// Asked before any card is known. The SDK answers this from a list of its own.
std::vector<std::string> Dlss::instanceExtensions() {
    uint32_t count = 0;
    VkExtensionProperties* wanted = nullptr;
    if (NVSDK_NGX_FAILED(NVSDK_NGX_VULKAN_GetFeatureInstanceExtensionRequirements(&places().discovery, &count, &wanted)) || !wanted) return {};
    uint32_t total = 0;
    vkEnumerateInstanceExtensionProperties(nullptr, &total, nullptr);
    std::vector<VkExtensionProperties> had(total);
    vkEnumerateInstanceExtensionProperties(nullptr, &total, had.data());
    return ofThose(wanted, count, had);
}

std::vector<std::string> Dlss::deviceExtensions(VkInstance instance, VkPhysicalDevice card) {
    if (!isNvidia(card)) return {};
    uint32_t count = 0;
    VkExtensionProperties* wanted = nullptr;
    if (NVSDK_NGX_FAILED(NVSDK_NGX_VULKAN_GetFeatureDeviceExtensionRequirements(instance, card, &places().discovery, &count, &wanted)) || !wanted) return {};
    uint32_t total = 0;
    vkEnumerateDeviceExtensionProperties(card, nullptr, &total, nullptr);
    std::vector<VkExtensionProperties> had(total);
    vkEnumerateDeviceExtensionProperties(card, nullptr, &total, had.data());
    return ofThose(wanted, count, had);
}

Dlss::Dlss(VulkanContext& ctx) : ctx_(ctx) {
    if (!isNvidia(ctx.physicalDevice())) {
        status_ = "not an NVIDIA card";
        return;
    }
    NVSDK_NGX_Result result = NVSDK_NGX_VULKAN_Init_with_ProjectID(
        kProject, NVSDK_NGX_ENGINE_TYPE_CUSTOM, kEngineVersion, places().data.c_str(), ctx.instance(), ctx.physicalDevice(), ctx.device(),
        vkGetInstanceProcAddr, vkGetDeviceProcAddr, &places().common);
    if (NVSDK_NGX_FAILED(result)) {
        status_ = "did not start: " + describe(result);
        return;
    }
    initialised_ = true;
    NVSDK_NGX_Parameter* found = nullptr;
    result = NVSDK_NGX_VULKAN_GetCapabilityParameters(&found);
    if (NVSDK_NGX_FAILED(result)) {
        status_ = "did not say what it can do: " + describe(result);
        return;
    }
    capabilities_ = found;
    int oldDriver = 0, there = 0, allowed = 0;
    unsigned int major = 0, minor = 0;
    found->Get(NVSDK_NGX_Parameter_SuperSampling_NeedsUpdatedDriver, &oldDriver);
    found->Get(NVSDK_NGX_Parameter_SuperSampling_MinDriverVersionMajor, &major);
    found->Get(NVSDK_NGX_Parameter_SuperSampling_MinDriverVersionMinor, &minor);
    found->Get(NVSDK_NGX_Parameter_SuperSampling_Available, &there);
    const NVSDK_NGX_Result asked = found->Get(NVSDK_NGX_Parameter_SuperSampling_FeatureInitResult, &allowed);
    if (oldDriver) status_ = "needs driver " + std::to_string(major) + '.' + std::to_string(minor) + " or later";
    else if (!there) status_ = "not available on this card or driver: " + describe(NVSDK_NGX_Result(allowed));
    else if (NVSDK_NGX_SUCCEED(asked) && !allowed) status_ = "refused for this game";
    else {
        available_ = true;
        status_ = "available";
    }
}

Dlss::~Dlss() {
    stop();
    if (capabilities_) NVSDK_NGX_VULKAN_DestroyParameters(parameters(capabilities_));
    if (initialised_) NVSDK_NGX_VULKAN_Shutdown1(ctx_.device());
}

std::optional<VkExtent2D> Dlss::renderExtent(int mode, VkExtent2D output) const {
    if (mode == Auto) mode = automatic(output);
    if (!available_ || mode <= Off || mode >= ModeCount || output.width < 64 || output.height < 32) return {};
    unsigned int w = 0, h = 0, mostW = 0, mostH = 0, leastW = 0, leastH = 0;
    float sharpness = 0.0f;
    const NVSDK_NGX_Result result = NGX_DLSS_GET_OPTIMAL_SETTINGS(parameters(capabilities_), output.width, output.height, quality(mode), &w, &h,
                                                                  &mostW, &mostH, &leastW, &leastH, &sharpness);
    if (NVSDK_NGX_FAILED(result) || !w || !h) return {};
    return VkExtent2D{w, h};
}

bool Dlss::start(CommandContext& commands, int mode, VkExtent2D render, VkExtent2D output) {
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

    NVSDK_NGX_DLSS_Create_Params create{};
    create.Feature.InWidth = render.width;
    create.Feature.InHeight = render.height;
    create.Feature.InTargetWidth = output.width;
    create.Feature.InTargetHeight = output.height;
    create.Feature.InPerfQualityValue = quality(mode);
    // The scene's own linear light, before exposure and tone; motion at the drawn size.
    create.InFeatureCreateFlags = NVSDK_NGX_DLSS_Feature_Flags_IsHDR | NVSDK_NGX_DLSS_Feature_Flags_MVLowRes |
                                  (trial.fixedExposure ? 0 : NVSDK_NGX_DLSS_Feature_Flags_AutoExposure);
    NVSDK_NGX_Handle* handle = nullptr;
    VkCommandBuffer cmd = beginSingleTimeCommands(ctx_, commands);
    const NVSDK_NGX_Result result = NGX_VULKAN_CREATE_DLSS_EXT1(ctx_.device(), cmd, 1, 1, &handle, parameters(capabilities_), &create);
    endSingleTimeCommands(ctx_, commands, cmd);
    if (NVSDK_NGX_FAILED(result) || !handle) {
        status_ = "could not be set up: " + describe(result);
        std::cerr << "DLSS " << status_ << '\n';
        available_ = false;
        destroyOutput();
        return false;
    }
    feature_ = handle;
    return true;
}

void Dlss::stop() {
    if (feature_) NVSDK_NGX_VULKAN_ReleaseFeature(static_cast<NVSDK_NGX_Handle*>(feature_));
    feature_ = nullptr;
    destroyOutput();
}

bool Dlss::evaluate(VkCommandBuffer cmd, const Input& in) {
    constexpr VkImageSubresourceRange kColour{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}, kDepth{VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
    auto colour = NVSDK_NGX_Create_ImageView_Resource_VK(in.colourView, in.colour, kColour, in.colourFormat, render_.width, render_.height, false);
    auto motion = NVSDK_NGX_Create_ImageView_Resource_VK(in.motionView, in.motion, kColour, in.motionFormat, render_.width, render_.height, false);
    auto depth = NVSDK_NGX_Create_ImageView_Resource_VK(in.depthView, in.depth, kDepth, in.depthFormat, render_.width, render_.height, false);
    auto out = NVSDK_NGX_Create_ImageView_Resource_VK(outputView_, output_, kColour, kOutputFormat, size_.width, size_.height, true);

    // One image for every frame: the last one's reading of it comes first.
    moveOutput(cmd, output_, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, 0,
               VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    NVSDK_NGX_VK_DLSS_Eval_Params eval{};
    eval.Feature.pInColor = &colour;
    eval.Feature.pInOutput = &out;
    eval.pInDepth = &depth;
    eval.pInMotionVectors = &motion;
    eval.InJitterOffsetX = in.jitter.x * trial.jitterSign.x;
    eval.InJitterOffsetY = in.jitter.y * trial.jitterSign.y;
    eval.InRenderSubrectDimensions = {render_.width, render_.height};
    eval.InReset = in.reset ? 1 : 0;
    // Ours say how far things came, as a share of the picture; it wants the way back, in pixels.
    eval.InMVScaleX = -float(render_.width) * trial.motionSign.x;
    eval.InMVScaleY = -float(render_.height) * trial.motionSign.y;
    eval.InPreExposure = 1.0f;
    eval.InExposureScale = 1.0f;
    eval.InFrameTimeDeltaInMsec = in.milliseconds;
    const NVSDK_NGX_Result result = NGX_VULKAN_EVALUATE_DLSS_EXT(cmd, static_cast<NVSDK_NGX_Handle*>(feature_), parameters(capabilities_), &eval);
    moveOutput(cmd, output_, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
               VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    if (NVSDK_NGX_SUCCEED(result)) return true;
    status_ = "stopped working: " + describe(result);
    std::cerr << "DLSS " << status_ << '\n';
    available_ = false;
    return false;
}

#else

bool Dlss::inBuild() { return false; }
std::vector<std::string> Dlss::instanceExtensions() { return {}; }
std::vector<std::string> Dlss::deviceExtensions(VkInstance, VkPhysicalDevice) { return {}; }
Dlss::Dlss(VulkanContext& ctx) : ctx_(ctx), status_("not in this build") {}
Dlss::~Dlss() = default;
std::optional<VkExtent2D> Dlss::renderExtent(int, VkExtent2D) const { return {}; }
bool Dlss::start(CommandContext&, int, VkExtent2D, VkExtent2D) { return false; }
void Dlss::stop() {}
bool Dlss::evaluate(VkCommandBuffer, const Input&) { return false; }

#endif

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

// Stands in for NVIDIA's sl.interposer.dll on a computer without one of their cards, so that all of
// the game's own side of DLSS can be run and looked at with Vulkan's checks on:
//   TANKS_STREAMLINE=build/libstreamline_stand_in.so ./build/tanks --windowed --dlss quality
// It stretches the picture plainly, and complains about anything done out of turn. With
// STAND_IN_FAILS=init, connect, support, options or evaluate, that is where it fails.
#include <array>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <iterator>
#include <string>

#include <dlfcn.h>

#include <vulkan/vulkan.h>

#include <sl.h>
#include <sl_dlss.h>
#include <sl_helpers_vk.h>

namespace {
constexpr uint32_t kShader[] =
#include "stand_in_upscale.comp.inc"
;

bool initialised = false, connected = false;
sl::VulkanInfo vk;
sl::DLSSOptions chosen;
uint32_t frameIndex = 0, constantsFor = 0, presents = 0, evaluated = 0, swapchains = 0;
sl::float2 jitter{};
VkDescriptorSetLayout setLayout;
VkPipelineLayout layout;
VkPipeline pipeline;
VkDescriptorPool pool;
VkSampler sampler;
std::array<VkDescriptorSet, 4> sets{};

struct Token : sl::FrameToken {
    uint32_t index = 0;
    operator uint32_t() const override { return index; }
} token;

void complain(const char* what) { std::cerr << "[stand-in] " << what << std::endl; }
bool fails(const char* where) {
    const char* wanted = std::getenv("STAND_IN_FAILS");
    return wanted && std::strcmp(wanted, where) == 0;
}

void makePipeline() {
    if (pipeline) return;
    const VkDescriptorSetLayoutBinding bindings[] = {{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
                                                     {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}};
    VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    setInfo.bindingCount = 2;
    setInfo.pBindings = bindings;
    vkCreateDescriptorSetLayout(vk.device, &setInfo, nullptr, &setLayout);
    const VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, 8};
    VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layoutInfo.setLayoutCount = 1;
    layoutInfo.pSetLayouts = &setLayout;
    layoutInfo.pushConstantRangeCount = 1;
    layoutInfo.pPushConstantRanges = &push;
    vkCreatePipelineLayout(vk.device, &layoutInfo, nullptr, &layout);
    VkShaderModuleCreateInfo moduleInfo{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    moduleInfo.codeSize = sizeof(kShader);
    moduleInfo.pCode = kShader;
    VkShaderModule module;
    vkCreateShaderModule(vk.device, &moduleInfo, nullptr, &module);
    VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    info.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, module, "main", nullptr};
    info.layout = layout;
    vkCreateComputePipelines(vk.device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline);
    vkDestroyShaderModule(vk.device, module, nullptr);
    const VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 4}};
    VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    poolInfo.maxSets = 4;
    poolInfo.poolSizeCount = 2;
    poolInfo.pPoolSizes = sizes;
    vkCreateDescriptorPool(vk.device, &poolInfo, nullptr, &pool);
    std::array<VkDescriptorSetLayout, 4> layouts;
    layouts.fill(setLayout);
    VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, pool, 4, layouts.data()};
    vkAllocateDescriptorSets(vk.device, &allocate, sets.data());
    VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    samplerInfo.magFilter = samplerInfo.minFilter = VK_FILTER_LINEAR;
    samplerInfo.addressModeU = samplerInfo.addressModeV = samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    vkCreateSampler(vk.device, &samplerInfo, nullptr, &sampler);
}

sl::Result optimalSettings(const sl::DLSSOptions& options, sl::DLSSOptimalSettings& best) {
    float scale = 0.5f;
    switch (options.mode) {
        case sl::DLSSMode::eMaxQuality: scale = 0.667f; break;
        case sl::DLSSMode::eBalanced: scale = 0.58f; break;
        case sl::DLSSMode::eUltraPerformance: scale = 0.333f; break;
        case sl::DLSSMode::eDLAA: scale = 1.0f; break;
        default: break;
    }
    best.optimalRenderWidth = uint32_t(float(options.outputWidth) * scale + 0.5f);
    best.optimalRenderHeight = uint32_t(float(options.outputHeight) * scale + 0.5f);
    return sl::Result::eOk;
}
sl::Result setOptions(const sl::ViewportHandle&, const sl::DLSSOptions& options) {
    chosen = options;
    return fails("options") ? sl::Result::eErrorNGXFailed : sl::Result::eOk;
}

VKAPI_ATTR VkResult VKAPI_CALL createSwapchain(VkDevice d, const VkSwapchainCreateInfoKHR* i, const VkAllocationCallbacks* a, VkSwapchainKHR* s) {
    ++swapchains;
    return vkCreateSwapchainKHR(d, i, a, s);
}
VKAPI_ATTR void VKAPI_CALL destroySwapchain(VkDevice d, VkSwapchainKHR s, const VkAllocationCallbacks* a) {
    --swapchains;
    vkDestroySwapchainKHR(d, s, a);
}
VKAPI_ATTR VkResult VKAPI_CALL present(VkQueue q, const VkPresentInfoKHR* i) {
    ++presents;
    return vkQueuePresentKHR(q, i);
}
}  // namespace

sl::Result slInit(const sl::Preferences& p, uint64_t version) {
    if (initialised) complain("started twice");
    if (version != sl::kSDKVersion) complain("the wrong version");
    if (p.renderAPI != sl::RenderAPI::eVulkan || !(p.flags & sl::PreferenceFlags::eUseManualHooking)) complain("not started for Vulkan by hand");
    if (p.flags & (sl::PreferenceFlags::eAllowOTA | sl::PreferenceFlags::eLoadDownloadedPlugins)) complain("allowed to fetch things by itself");
    if (p.numFeaturesToLoad != 1 || p.featuresToLoad[0] != sl::kFeatureDLSS || p.numPathsToPlugins != 1) complain("asked for the wrong things");
    initialised = true;  // as the real one is, even when it fails
    if (fails("init")) return sl::Result::eErrorNoPlugins;
    std::cerr << "[stand-in] started" << std::endl;
    return sl::Result::eOk;
}
sl::Result slShutdown() {
    if (!initialised) complain("stopped without being started");
    if (swapchains) complain("stopped while a swapchain is left");
    if (pipeline) {
        vkDestroySampler(vk.device, sampler, nullptr);
        vkDestroyDescriptorPool(vk.device, pool, nullptr);
        vkDestroyPipeline(vk.device, pipeline, nullptr);
        vkDestroyPipelineLayout(vk.device, layout, nullptr);
        vkDestroyDescriptorSetLayout(vk.device, setLayout, nullptr);
        pipeline = VK_NULL_HANDLE;
    }
    std::cerr << "[stand-in] stopped after " << evaluated << " pictures and " << presents << " presents" << std::endl;
    initialised = connected = false;
    presents = evaluated = 0;
    return sl::Result::eOk;
}
sl::Result slGetFeatureRequirements(sl::Feature, sl::FeatureRequirements& r) {
    static const char* instance[] = {"VK_KHR_get_physical_device_properties2", "VK_KHR_external_memory_capabilities"};
    static const char* device[] = {"VK_NVX_binary_import", "VK_EXT_buffer_device_address", "VK_KHR_push_descriptor"};
    static const char* features[] = {"timelineSemaphore", "descriptorIndexing", "bufferDeviceAddress"};
    r.vkInstanceExtensions = instance;
    r.vkNumInstanceExtensions = 2;
    r.vkDeviceExtensions = device;
    r.vkNumDeviceExtensions = 3;
    r.vkFeatures12 = features;
    r.vkNumFeatures12 = 3;
    return initialised ? sl::Result::eOk : sl::Result::eErrorNotInitialized;
}
sl::Result slSetVulkanInfo(const sl::VulkanInfo& info) {
    if (!initialised) complain("given a device before being started");
    vk = info;
    connected = info.device && info.instance && info.physicalDevice;
    return fails("connect") || !connected ? sl::Result::eErrorVulkanAPI : sl::Result::eOk;
}
sl::Result slIsFeatureSupported(sl::Feature, const sl::AdapterInfo&) {
    return fails("support") ? sl::Result::eErrorDriverOutOfDate : sl::Result::eOk;
}
sl::Result slGetFeatureFunction(sl::Feature, const char* name, void*& function) {
    if (!connected) complain("asked for functions too early");
    function = std::strcmp(name, "slDLSSGetOptimalSettings") == 0 ? reinterpret_cast<void*>(optimalSettings)
               : std::strcmp(name, "slDLSSSetOptions") == 0       ? reinterpret_cast<void*>(setOptions)
                                                                  : nullptr;
    return function ? sl::Result::eOk : sl::Result::eErrorMissingOrInvalidAPI;
}
sl::Result slGetNewFrameToken(sl::FrameToken*& out, const uint32_t* index) {
    token.index = index ? *index : ++frameIndex;
    out = &token;
    return sl::Result::eOk;
}
sl::Result slSetConstants(const sl::Constants& c, const sl::FrameToken& frame, const sl::ViewportHandle&) {
    if (c.jitterOffset.x == sl::INVALID_FLOAT || c.mvecScale.x == sl::INVALID_FLOAT || c.reset == sl::Boolean::eInvalid ||
        c.cameraViewToClip[0].x == sl::INVALID_FLOAT || c.cameraNear == sl::INVALID_FLOAT) complain("something about the frame was left out");
    if (c.jitterOffset.x < -0.5f || c.jitterOffset.x > 0.5f) complain("a shift of more than half a pixel");
    jitter = c.jitterOffset;
    constantsFor = frame;
    return sl::Result::eOk;
}
sl::Result slEvaluateFeature(sl::Feature, const sl::FrameToken& frame, const sl::BaseStructure** inputs, uint32_t count, sl::CommandBuffer* commands) {
    if (constantsFor != frame) complain("nothing said about this frame");
    if (evaluated && !presents) complain("never told that a picture was shown");
    if (fails("evaluate") && evaluated == 5) return sl::Result::eErrorNGXFailed;
    const sl::ResourceTag *colour = nullptr, *motion = nullptr, *depth = nullptr, *result = nullptr;
    bool viewport = false;
    for (uint32_t i = 0; i < count; ++i) {
        if (inputs[i]->structType == sl::ViewportHandle::s_structType) viewport = true;
        if (inputs[i]->structType != sl::ResourceTag::s_structType) continue;
        const auto* tag = static_cast<const sl::ResourceTag*>(inputs[i]);
        if (tag->type == sl::kBufferTypeScalingInputColor) colour = tag;
        if (tag->type == sl::kBufferTypeMotionVectors) motion = tag;
        if (tag->type == sl::kBufferTypeDepth) depth = tag;
        if (tag->type == sl::kBufferTypeScalingOutputColor) result = tag;
    }
    if (!viewport || !colour || !motion || !depth || !result) {
        complain("an image is missing");
        return sl::Result::eErrorMissingInputParameter;
    }
    if (result->extent.width != chosen.outputWidth || result->resource->height != chosen.outputHeight) complain("not the size that was chosen");
    makePipeline();
    const VkDescriptorSet set = sets[evaluated++ % sets.size()];
    const VkDescriptorImageInfo from{sampler, VkImageView(colour->resource->view), VkImageLayout(colour->resource->state)};
    const VkDescriptorImageInfo to{VK_NULL_HANDLE, VkImageView(result->resource->view), VkImageLayout(result->resource->state)};
    VkWriteDescriptorSet writes[2]{{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}, {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
    writes[0].dstSet = writes[1].dstSet = set;
    writes[0].descriptorCount = writes[1].descriptorCount = 1;
    writes[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[0].pImageInfo = &from;
    writes[1].dstBinding = 1;
    writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    writes[1].pImageInfo = &to;
    vkUpdateDescriptorSets(vk.device, 2, writes, 0, nullptr);
    const auto cmd = static_cast<VkCommandBuffer>(static_cast<void*>(commands));
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, nullptr);
    vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 8, &jitter);
    vkCmdDispatch(cmd, (chosen.outputWidth + 7) / 8, (chosen.outputHeight + 7) / 8, 1);
    return sl::Result::eOk;
}
sl::Result slFreeResources(sl::Feature, const sl::ViewportHandle&) {
    std::cerr << "[stand-in] freed after " << evaluated << " pictures" << std::endl;
    return sl::Result::eOk;
}
// The real one gives its own of these and the driver's of everything else. Only the game's loader
// asks this library for it by name; the game's own calls to Vulkan go straight there.
extern "C" VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice device, const char* name) {
    if (std::strcmp(name, "vkCreateSwapchainKHR") == 0) return reinterpret_cast<PFN_vkVoidFunction>(createSwapchain);
    if (std::strcmp(name, "vkDestroySwapchainKHR") == 0) return reinterpret_cast<PFN_vkVoidFunction>(destroySwapchain);
    if (std::strcmp(name, "vkQueuePresentKHR") == 0) return reinterpret_cast<PFN_vkVoidFunction>(present);
    static const auto real = reinterpret_cast<PFN_vkGetDeviceProcAddr>(dlsym(dlopen("libvulkan.so.1", RTLD_NOW), "vkGetDeviceProcAddr"));
    return real(device, name);
}

#include "ParticlePass.h"
#include "DrawStatistics.h"

#include <algorithm>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "VulkanCheck.h"
#include "../io/GameFiles.h"

namespace {
VkShaderModule loadShaderModule(VkDevice device, const char* name) {
    const std::string path = gameFile("/shaders/" + std::string(name));
    std::ifstream file(path, std::ios::ate | std::ios::binary);
    if (!file) throw std::runtime_error("failed to open file: " + path);
    std::vector<uint32_t> code(static_cast<size_t>(file.tellg()) / sizeof(uint32_t));
    file.seekg(0);
    file.read(reinterpret_cast<char*>(code.data()), static_cast<std::streamsize>(code.size() * sizeof(uint32_t)));
    VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    info.codeSize = code.size() * sizeof(uint32_t);
    info.pCode = code.data();
    VkShaderModule module;
    VK_CHECK(vkCreateShaderModule(device, &info, nullptr, &module));
    return module;
}
}  // namespace

ParticlePass::ParticlePass(VulkanContext& ctx, VkDescriptorSetLayout sceneSetLayout, VkFormat colorFormat,
                           VkFormat depthFormat, VkFormat pictureFormat, size_t capacity)
    : ctx_(ctx), capacity_(capacity) {
    VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    samplerInfo.addressModeU = samplerInfo.addressModeV = samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VK_CHECK(vkCreateSampler(ctx_.device(), &samplerInfo, nullptr, &sampler_));

    const VkDescriptorSetLayoutBinding bindings[] = {
        {0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr},
    };
    VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    setInfo.bindingCount = 2;
    setInfo.pBindings = bindings;
    VK_CHECK(vkCreateDescriptorSetLayout(ctx_.device(), &setInfo, nullptr, &setLayout_));

    constexpr uint32_t kSets = CommandContext::kFramesInFlight;
    const VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kSets},
                                          {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kSets}};
    VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    poolInfo.maxSets = kSets;
    poolInfo.poolSizeCount = 2;
    poolInfo.pPoolSizes = sizes;
    VK_CHECK(vkCreateDescriptorPool(ctx_.device(), &poolInfo, nullptr, &pool_));
    std::array<VkDescriptorSetLayout, kSets> layouts;
    layouts.fill(setLayout_);
    VkDescriptorSetAllocateInfo allocInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    allocInfo.descriptorPool = pool_;
    allocInfo.descriptorSetCount = kSets;
    allocInfo.pSetLayouts = layouts.data();
    VK_CHECK(vkAllocateDescriptorSets(ctx_.device(), &allocInfo, sets_.data()));
    for (size_t i = 0; i < kSets; ++i) {
        buffers_[i].emplace(ctx_, capacity_ * sizeof(Instance), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        const VkDescriptorBufferInfo buffer{buffers_[i]->handle(), 0, VK_WHOLE_SIZE};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = sets_[i];
        write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        write.descriptorCount = 1;
        write.pBufferInfo = &buffer;
        vkUpdateDescriptorSets(ctx_.device(), 1, &write, 0, nullptr);
    }

    const VkDescriptorSetLayout setLayouts[] = {sceneSetLayout, setLayout_};
    VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layoutInfo.setLayoutCount = 2;
    layoutInfo.pSetLayouts = setLayouts;
    VK_CHECK(vkCreatePipelineLayout(ctx_.device(), &layoutInfo, nullptr, &layout_));

    VkPipelineShaderStageCreateInfo stages[2]{};
    for (auto& stage : stages) {
        stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stage.pName = "main";
    }
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = loadShaderModule(ctx_.device(), "particle.vert.spv");
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = loadShaderModule(ctx_.device(), "particle.frag.spv");

    VkPipelineVertexInputStateCreateInfo vertexInput{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewport.viewportCount = viewport.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rasterizer{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rasterizer.lineWidth = 1;
    rasterizer.cullMode = VK_CULL_MODE_NONE;
    VkPipelineMultisampleStateCreateInfo multisampling{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    depth.depthTestEnable = VK_TRUE;
    depth.depthCompareOp = VK_COMPARE_OP_LESS;
    VkPipelineColorBlendAttachmentState blend{};
    blend.blendEnable = VK_TRUE;
    blend.srcColorBlendFactor = blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    blend.dstColorBlendFactor = blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT;
    VkPipelineColorBlendStateCreateInfo blending{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    blending.attachmentCount = 1;
    blending.pAttachments = &blend;
    const VkDynamicState dynamicStates[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = dynamicStates;
    VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachmentFormats = &colorFormat;
    rendering.depthAttachmentFormat = depthFormat;

    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    info.pNext = &rendering;
    info.stageCount = 2;
    info.pStages = stages;
    info.pVertexInputState = &vertexInput;
    info.pInputAssemblyState = &assembly;
    info.pViewportState = &viewport;
    info.pRasterizationState = &rasterizer;
    info.pMultisampleState = &multisampling;
    info.pDepthStencilState = &depth;
    info.pColorBlendState = &blending;
    info.pDynamicState = &dynamic;
    info.layout = layout_;
    VK_CHECK(vkCreateGraphicsPipelines(ctx_.device(), VK_NULL_HANDLE, 1, &info, nullptr, &pipeline_));
    for (const auto& stage : stages) vkDestroyShaderModule(ctx_.device(), stage.module, nullptr);

    // Rain compares its own depth, as there is no depth attachment where it is drawn.
    stages[0].module = loadShaderModule(ctx_.device(), "rain.vert.spv");
    stages[1].module = loadShaderModule(ctx_.device(), "rain.frag.spv");
    depth.depthTestEnable = VK_FALSE;
    rendering.pColorAttachmentFormats = &pictureFormat;
    rendering.depthAttachmentFormat = VK_FORMAT_UNDEFINED;
    VK_CHECK(vkCreateGraphicsPipelines(ctx_.device(), VK_NULL_HANDLE, 1, &info, nullptr, &rainPipeline_));
    for (const auto& stage : stages) vkDestroyShaderModule(ctx_.device(), stage.module, nullptr);
}

ParticlePass::~ParticlePass() {
    vkDestroyPipeline(ctx_.device(), rainPipeline_, nullptr);
    vkDestroyPipeline(ctx_.device(), pipeline_, nullptr);
    vkDestroyPipelineLayout(ctx_.device(), layout_, nullptr);
    vkDestroyDescriptorPool(ctx_.device(), pool_, nullptr);
    vkDestroyDescriptorSetLayout(ctx_.device(), setLayout_, nullptr);
    vkDestroySampler(ctx_.device(), sampler_, nullptr);
}

void ParticlePass::updateDepthDescriptor(VkImageView depth) {
    const VkDescriptorImageInfo image{sampler_, depth, VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL};
    for (VkDescriptorSet set : sets_) {
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = set;
        write.dstBinding = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        write.descriptorCount = 1;
        write.pImageInfo = &image;
        vkUpdateDescriptorSets(ctx_.device(), 1, &write, 0, nullptr);
    }
}

void ParticlePass::render(VkCommandBuffer cmd, size_t frameIndex, VkDescriptorSet sceneSet,
                          std::span<const Instance> instances) {
    const size_t count = std::min(instances.size(), capacity_);
    if (count == 0) return;
    buffers_[frameIndex]->copyData(instances.data(), count * sizeof(Instance));
    const VkDescriptorSet sets[] = {sceneSet, sets_[frameIndex]};
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, 2, sets, 0, nullptr);
    vkCmdDraw(cmd, 6, static_cast<uint32_t>(count), 0, 0);
    ++DrawStatistics::calls;
}

void ParticlePass::renderRain(VkCommandBuffer cmd, size_t frameIndex, VkDescriptorSet sceneSet, float amount) {
    constexpr float kDrops = 21000.0f;
    const VkDescriptorSet sets[] = {sceneSet, sets_[frameIndex]};
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, rainPipeline_);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, 2, sets, 0, nullptr);
    vkCmdDraw(cmd, 6, static_cast<uint32_t>(kDrops * amount), 0, 0);
    ++DrawStatistics::calls;
}

#include "Pipeline.h"

#include <future>
#include <initializer_list>
#include <fstream>
#include <stdexcept>
#include <vector>

#include "Vertex.h"
#include "VulkanCheck.h"
#include "../io/GameFiles.h"

namespace {
constexpr uint32_t kMaterialBindings = 3;  // per material set, see createMaterialSetLayout

std::vector<char> readFile(const std::string& path) {
    std::ifstream file(path, std::ios::ate | std::ios::binary);
    if (!file.is_open()) {
        throw std::runtime_error("failed to open file: " + path);
    }
    size_t size = static_cast<size_t>(file.tellg());
    std::vector<char> buffer(size);
    file.seekg(0);
    file.read(buffer.data(), static_cast<std::streamsize>(size));
    return buffer;
}

}  // namespace

Pipeline::Pipeline(VulkanContext& ctx, VkFormat colorFormat, VkFormat depthFormat,
                   VkFormat historyFormat, VkFormat foliageHistoryFormat, VkFormat velocityFormat)
    : ctx_(ctx) {
    constexpr VkMemoryPropertyFlags kHostVisible =
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    for (auto& slot : frameBuffers_) {
        slot.uniform = std::make_unique<Buffer>(ctx, sizeof(FrameUBO), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                                                kHostVisible);
        slot.instances = std::make_unique<Buffer>(ctx, sizeof(RasterInstance) * kMaxRasterInstances,
                                                  VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, kHostVisible);
        slot.foliageDraws = std::make_unique<Buffer>(
            ctx, sizeof(VkDrawIndexedIndirectCommand) * kMaxRasterInstances, VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,
            kHostVisible);
    }
    createDescriptorSetLayout();
    createMaterialSetLayout();
    createTLASSetLayout();
    createHistorySetLayout();
    createDescriptorPoolAndSet();
    createPipelineLayout();
    createPipeline(colorFormat, depthFormat, historyFormat, foliageHistoryFormat, velocityFormat);
}

Pipeline::~Pipeline() {
    if (treeShadowPipeline_) vkDestroyPipeline(ctx_.device(), treeShadowPipeline_, nullptr);
    if (foliageDepthPipeline_ != VK_NULL_HANDLE) vkDestroyPipeline(ctx_.device(), foliageDepthPipeline_, nullptr);
    if (leafCutoutPipeline_ != VK_NULL_HANDLE) vkDestroyPipeline(ctx_.device(), leafCutoutPipeline_, nullptr);
    if (foliageShadowPipeline_ != VK_NULL_HANDLE) vkDestroyPipeline(ctx_.device(), foliageShadowPipeline_, nullptr);
    if (grassDepthPipeline_ != VK_NULL_HANDLE) vkDestroyPipeline(ctx_.device(), grassDepthPipeline_, nullptr);
    for (const auto& variants : surfacePipelines_)
        for (VkPipeline pipeline : variants)
            if (pipeline != VK_NULL_HANDLE) vkDestroyPipeline(ctx_.device(), pipeline, nullptr);
    if (pipelineLayout_ != VK_NULL_HANDLE)
        vkDestroyPipelineLayout(ctx_.device(), pipelineLayout_, nullptr);
    if (descriptorPool_ != VK_NULL_HANDLE)
        vkDestroyDescriptorPool(ctx_.device(), descriptorPool_, nullptr);
    if (historySetLayout_ != VK_NULL_HANDLE)
        vkDestroyDescriptorSetLayout(ctx_.device(), historySetLayout_, nullptr);
    if (tlasSetLayout_ != VK_NULL_HANDLE)
        vkDestroyDescriptorSetLayout(ctx_.device(), tlasSetLayout_, nullptr);
    if (materialSetLayout_ != VK_NULL_HANDLE)
        vkDestroyDescriptorSetLayout(ctx_.device(), materialSetLayout_, nullptr);
    if (descriptorSetLayout_ != VK_NULL_HANDLE)
        vkDestroyDescriptorSetLayout(ctx_.device(), descriptorSetLayout_, nullptr);
}

void Pipeline::updateFrameUBO(size_t frameIndex, const FrameUBO& ubo) {
    frameBuffers_[frameIndex].uniform->copyData(&ubo, sizeof(ubo));
}

void Pipeline::updateInstances(size_t frameIndex, const std::vector<RasterInstance>& instances) {
    if (instances.size() > kMaxRasterInstances) {
        throw std::runtime_error("raster instance transform capacity exceeded");
    }
    if (!instances.empty()) {
        frameBuffers_[frameIndex].instances->copyData(instances.data(), sizeof(RasterInstance) * instances.size());
    }
}
void Pipeline::updateFoliageDraws(size_t frameIndex, const std::vector<VkDrawIndexedIndirectCommand>& draws) {
    if (draws.size() > kMaxRasterInstances) throw std::runtime_error("foliage draw capacity exceeded");
    if (!draws.empty()) frameBuffers_[frameIndex].foliageDraws->copyData(draws.data(), draws.size()*sizeof(draws[0]));
}

void Pipeline::createDescriptorSetLayout() {
    VkDescriptorSetLayoutBinding bindings[11]{};
    bindings[0].binding = 0;
    bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    bindings[0].descriptorCount = 1;
    bindings[0].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    bindings[1].binding = 1;
    bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    bindings[1].descriptorCount = 1;
    bindings[1].stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    bindings[2].binding = 2;
    bindings[2].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    bindings[2].descriptorCount = 1;
    bindings[2].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

    VkDescriptorSetLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    // Sampled images: 2 clouds, 3 tree shadow cascades, 4 and 5 the ground
    // material arrays (colour and surface).
    for (uint32_t i = 3; i < 6; ++i) {
        bindings[i] = bindings[2];
        bindings[i].binding = i;
    }
    // Particles look their shade up once each.
    bindings[3].stageFlags |= VK_SHADER_STAGE_VERTEX_BIT;
    // Grass takes its colour from the ground's while planting blades.
    bindings[4].stageFlags |= VK_SHADER_STAGE_VERTEX_BIT;
    // 6 terrain heights and 7 pressed grass, for grass.vert.
    for (uint32_t i = 6; i < 8; ++i) {
        bindings[i] = bindings[1];
        bindings[i].binding = i;
    }
    // 8 the shade of the woods and hedges beyond the map, 9 where rays can hit
    // anything solid (see SolidReach), 10 the ground's bounced light.
    for (uint32_t i = 8; i < 11; ++i) {
        bindings[i] = bindings[2];
        bindings[i].binding = i;
    }
    layoutInfo.bindingCount = 11;
    layoutInfo.pBindings = bindings;

    VK_CHECK(
        vkCreateDescriptorSetLayout(ctx_.device(), &layoutInfo, nullptr, &descriptorSetLayout_));
}

void Pipeline::createMaterialSetLayout() {
    // Binding 0 is the draw's own texture. Bindings 1 and 2 are the terrain
    // control and field maps, sampled only when heightBlend is nonzero; other
    // draws still need a valid descriptor there, so they repeat binding 0.
    VkDescriptorSetLayoutBinding bindings[kMaterialBindings]{};
    for (uint32_t i = 0; i < kMaterialBindings; ++i) {
        bindings[i].binding = i;
        bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        bindings[i].descriptorCount = 1;
        bindings[i].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    }

    VkDescriptorSetLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    layoutInfo.bindingCount = kMaterialBindings;
    layoutInfo.pBindings = bindings;

    VK_CHECK(vkCreateDescriptorSetLayout(ctx_.device(), &layoutInfo, nullptr, &materialSetLayout_));
}

void Pipeline::createTLASSetLayout() {
    VkDescriptorSetLayoutBinding binding{};
    binding.binding = 0;
    binding.descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
    binding.descriptorCount = 1;
    binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

    VkDescriptorSetLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    layoutInfo.bindingCount = 1;
    layoutInfo.pBindings = &binding;

    VK_CHECK(vkCreateDescriptorSetLayout(ctx_.device(), &layoutInfo, nullptr, &tlasSetLayout_));
}

void Pipeline::createHistorySetLayout() {
    // Binding 0: the shadow/AO/distance/disagreement buffer. Binding 1: the
    // independently (fixed-alpha) smoothed foliage-transmission buffer --
    // see HistoryBuffer's comment for why that value needs its own texture
    // instead of a fifth channel on binding 0.
    VkDescriptorSetLayoutBinding bindings[2]{};
    bindings[0].binding = 0;
    bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    bindings[0].descriptorCount = 1;
    bindings[0].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    bindings[1].binding = 1;
    bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    bindings[1].descriptorCount = 1;
    bindings[1].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

    VkDescriptorSetLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    layoutInfo.bindingCount = 2;
    layoutInfo.pBindings = bindings;

    VK_CHECK(vkCreateDescriptorSetLayout(ctx_.device(), &layoutInfo, nullptr, &historySetLayout_));
}

void Pipeline::createDescriptorPoolAndSet() {
    // The shared materials and twelve bark/foliage sets for the six tree forms; retain some
    // room for further materials.
    constexpr uint32_t kMaxMaterialSets = 40;
    constexpr uint32_t kTLASSets = CommandContext::kFramesInFlight;
    constexpr uint32_t kHistorySets = CommandContext::kFramesInFlight;

    constexpr uint32_t kFrameSets = CommandContext::kFramesInFlight;

    VkDescriptorPoolSize poolSizes[4]{};
    poolSizes[0].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    poolSizes[0].descriptorCount = kFrameSets;
    poolSizes[1].type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    // Each history set carries two bindings (shadow/AO buffer,
    // foliage-transmission) and each frame set five (createDescriptorSetLayout).
    poolSizes[1].descriptorCount = kMaxMaterialSets * kMaterialBindings + kHistorySets * 2 + 7 * kFrameSets;
    poolSizes[2].type = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
    poolSizes[2].descriptorCount = kTLASSets;
    poolSizes[3].type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    poolSizes[3].descriptorCount = kFrameSets * 3;

    VkDescriptorPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolInfo.poolSizeCount = 4;
    poolInfo.pPoolSizes = poolSizes;
    poolInfo.maxSets = kFrameSets + kMaxMaterialSets + kTLASSets + kHistorySets;

    VK_CHECK(vkCreateDescriptorPool(ctx_.device(), &poolInfo, nullptr, &descriptorPool_));

    // One frame set per frame-in-flight slot, each pointing at that slot's
    // own uniform/instance buffers, so recording the next frame never
    // overwrites data the GPU may still be reading for the previous one.
    for (size_t i = 0; i < frameBuffers_.size(); ++i) {
        VkDescriptorSetAllocateInfo allocInfo{};
        allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        allocInfo.descriptorPool = descriptorPool_;
        allocInfo.descriptorSetCount = 1;
        allocInfo.pSetLayouts = &descriptorSetLayout_;
        VK_CHECK(vkAllocateDescriptorSets(ctx_.device(), &allocInfo, &descriptorSets_[i]));

        VkDescriptorBufferInfo bufferInfos[2]{};
        bufferInfos[0].buffer = frameBuffers_[i].uniform->handle();
        bufferInfos[0].offset = 0;
        bufferInfos[0].range = sizeof(FrameUBO);
        bufferInfos[1].buffer = frameBuffers_[i].instances->handle();
        bufferInfos[1].offset = 0;
        bufferInfos[1].range = frameBuffers_[i].instances->size();

        VkWriteDescriptorSet writes[2]{};
        writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[0].dstSet = descriptorSets_[i];
        writes[0].dstBinding = 0;
        writes[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        writes[0].descriptorCount = 1;
        writes[0].pBufferInfo = &bufferInfos[0];
        writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[1].dstSet = descriptorSets_[i];
        writes[1].dstBinding = 1;
        writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        writes[1].descriptorCount = 1;
        writes[1].pBufferInfo = &bufferInfos[1];

        vkUpdateDescriptorSets(ctx_.device(), 2, writes, 0, nullptr);
    }

    // TLAS sets are allocated now but not written -- the TLAS doesn't exist
    // yet at Pipeline construction time. Application writes the current
    // frame's TLAS handle into its slot every frame via updateTLASDescriptor.
    for (auto& set : tlasDescriptorSets_) {
        VkDescriptorSetAllocateInfo tlasAllocInfo{};
        tlasAllocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        tlasAllocInfo.descriptorPool = descriptorPool_;
        tlasAllocInfo.descriptorSetCount = 1;
        tlasAllocInfo.pSetLayouts = &tlasSetLayout_;
        VK_CHECK(vkAllocateDescriptorSets(ctx_.device(), &tlasAllocInfo, &set));
    }

    // Same story: allocated now, written later once HistoryBuffer exists
    // (and rewritten whenever it's recreated on resize).
    for (auto& set : historyDescriptorSets_) {
        VkDescriptorSetAllocateInfo historyAllocInfo{};
        historyAllocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        historyAllocInfo.descriptorPool = descriptorPool_;
        historyAllocInfo.descriptorSetCount = 1;
        historyAllocInfo.pSetLayouts = &historySetLayout_;
        VK_CHECK(vkAllocateDescriptorSets(ctx_.device(), &historyAllocInfo, &set));
    }
}

void Pipeline::updateTLASDescriptor(size_t frameIndex, VkAccelerationStructureKHR tlas) {
    VkWriteDescriptorSetAccelerationStructureKHR asWrite{};
    asWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR;
    asWrite.accelerationStructureCount = 1;
    asWrite.pAccelerationStructures = &tlas;

    VkWriteDescriptorSet write{};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.pNext = &asWrite;
    write.dstSet = tlasDescriptorSets_[frameIndex];
    write.dstBinding = 0;
    write.dstArrayElement = 0;
    write.descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
    write.descriptorCount = 1;

    vkUpdateDescriptorSets(ctx_.device(), 1, &write, 0, nullptr);
}

void Pipeline::updateHistoryDescriptor(size_t frameIndex, VkImageView historyView,
                                        VkSampler historySampler, VkImageView foliageHistoryView,
                                        VkSampler foliageHistorySampler) {
    VkDescriptorImageInfo imageInfos[2]{};
    imageInfos[0].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    imageInfos[0].imageView = historyView;
    imageInfos[0].sampler = historySampler;
    imageInfos[1].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    imageInfos[1].imageView = foliageHistoryView;
    imageInfos[1].sampler = foliageHistorySampler;

    VkWriteDescriptorSet writes[2]{};
    writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[0].dstSet = historyDescriptorSets_[frameIndex];
    writes[0].dstBinding = 0;
    writes[0].dstArrayElement = 0;
    writes[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[0].descriptorCount = 1;
    writes[0].pImageInfo = &imageInfos[0];
    writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[1].dstSet = historyDescriptorSets_[frameIndex];
    writes[1].dstBinding = 1;
    writes[1].dstArrayElement = 0;
    writes[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[1].descriptorCount = 1;
    writes[1].pImageInfo = &imageInfos[1];

    vkUpdateDescriptorSets(ctx_.device(), 2, writes, 0, nullptr);
}

void Pipeline::updateEnvironmentDescriptor(const Texture& clouds) {
    VkDescriptorImageInfo imageInfo{};
    imageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    imageInfo.imageView = clouds.view();
    imageInfo.sampler = clouds.sampler();
    for (VkDescriptorSet set : descriptorSets_) {
        VkWriteDescriptorSet write{};
        write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstSet = set;
        write.dstBinding = 2;
        write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        write.descriptorCount = 1;
        write.pImageInfo = &imageInfo;
        vkUpdateDescriptorSets(ctx_.device(), 1, &write, 0, nullptr);
    }
}

void Pipeline::updateGroundDescriptor(const Texture& colour, const Texture& surface) {
    const Texture* textures[2] = {&colour, &surface};
    for (VkDescriptorSet set : descriptorSets_) {
        for (uint32_t i = 0; i < 2; ++i) {
            VkDescriptorImageInfo image{textures[i]->sampler(), textures[i]->view(),
                                        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            write.dstSet = set;
            write.dstBinding = 4 + i;
            write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            write.descriptorCount = 1;
            write.pImageInfo = &image;
            vkUpdateDescriptorSets(ctx_.device(), 1, &write, 0, nullptr);
        }
    }
}

void Pipeline::updateFrameTexture(uint32_t binding, VkImageView view, VkSampler sampler) {
    VkDescriptorImageInfo image{sampler, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    for (VkDescriptorSet set : descriptorSets_) {
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = set;
        write.dstBinding = binding;
        write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        write.descriptorCount = 1;
        write.pImageInfo = &image;
        vkUpdateDescriptorSets(ctx_.device(), 1, &write, 0, nullptr);
    }
}

void Pipeline::updateGrassDescriptor(const Buffer& heights, const Buffer& pressed) {
    const Buffer* buffers[2] = {&heights, &pressed};
    for (VkDescriptorSet set : descriptorSets_) {
        for (uint32_t i = 0; i < 2; ++i) {
            VkDescriptorBufferInfo buffer{buffers[i]->handle(), 0, buffers[i]->size()};
            VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            write.dstSet = set;
            write.dstBinding = 6 + i;
            write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            write.descriptorCount = 1;
            write.pBufferInfo = &buffer;
            vkUpdateDescriptorSets(ctx_.device(), 1, &write, 0, nullptr);
        }
    }
}

VkDescriptorSet Pipeline::allocateMaterialDescriptorSet(const Texture& material,
                                                          const Texture* terrainControl,
                                                          const Texture* terrainFields) {
    VkDescriptorSetAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    allocInfo.descriptorPool = descriptorPool_;
    allocInfo.descriptorSetCount = 1;
    allocInfo.pSetLayouts = &materialSetLayout_;

    VkDescriptorSet set;
    VK_CHECK(vkAllocateDescriptorSets(ctx_.device(), &allocInfo, &set));

    const Texture* textures[kMaterialBindings] = {&material, terrainControl ? terrainControl : &material,
                                                  terrainFields ? terrainFields : &material};
    VkDescriptorImageInfo imageInfos[kMaterialBindings]{};
    VkWriteDescriptorSet writes[kMaterialBindings]{};
    for (uint32_t i = 0; i < kMaterialBindings; ++i) {
        imageInfos[i].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        imageInfos[i].imageView = textures[i]->view();
        imageInfos[i].sampler = textures[i]->sampler();

        writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[i].dstSet = set;
        writes[i].dstBinding = i;
        writes[i].dstArrayElement = 0;
        writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        writes[i].descriptorCount = 1;
        writes[i].pImageInfo = &imageInfos[i];
    }

    vkUpdateDescriptorSets(ctx_.device(), kMaterialBindings, writes, 0, nullptr);
    return set;
}

void Pipeline::createPipelineLayout() {
    VkPushConstantRange pushConstantRange{};
    pushConstantRange.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    pushConstantRange.offset = 0;
    pushConstantRange.size = sizeof(PushConstants);

    VkDescriptorSetLayout setLayouts[] = {descriptorSetLayout_, materialSetLayout_, tlasSetLayout_,
                                           historySetLayout_};

    VkPipelineLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layoutInfo.setLayoutCount = 4;
    layoutInfo.pSetLayouts = setLayouts;
    layoutInfo.pushConstantRangeCount = 1;
    layoutInfo.pPushConstantRanges = &pushConstantRange;

    VK_CHECK(vkCreatePipelineLayout(ctx_.device(), &layoutInfo, nullptr, &pipelineLayout_));
}

VkShaderModule Pipeline::loadShaderModule(const char* relativePath) {
    std::string path = gameFile("/shaders/" + std::string(relativePath));
    std::vector<char> code = readFile(path);

    VkShaderModuleCreateInfo createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    createInfo.codeSize = code.size();
    createInfo.pCode = reinterpret_cast<const uint32_t*>(code.data());

    VkShaderModule module;
    VK_CHECK(vkCreateShaderModule(ctx_.device(), &createInfo, nullptr, &module));
    return module;
}

void Pipeline::createPipeline(VkFormat colorFormat, VkFormat depthFormat, VkFormat historyFormat,
                               VkFormat foliageHistoryFormat, VkFormat velocityFormat) {
    VkShaderModule vertModule = loadShaderModule("basic.vert.spv");
    VkShaderModule fragModule = loadShaderModule("basic.frag.spv");
    // Same source preprocessed with GLOBAL_ILLUMINATION -- see basic.frag's
    // kGlobalIllumination for why this is a separate module and not a
    // specialization constant.
    VkShaderModule giFragModule = loadShaderModule("basic_gi.frag.spv");
    VkShaderModule fullGiFragModule = loadShaderModule("basic_gi_full.frag.spv");

    VkPipelineShaderStageCreateInfo vertStage{};
    vertStage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    vertStage.stage = VK_SHADER_STAGE_VERTEX_BIT;
    vertStage.module = vertModule;
    vertStage.pName = "main";

    VkPipelineShaderStageCreateInfo fragStage{};
    fragStage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    fragStage.stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    fragStage.module = fragModule;
    fragStage.pName = "main";

    VkPipelineShaderStageCreateInfo stages[] = {vertStage, fragStage};

    auto bindingDescription = Vertex::bindingDescription();
    auto attributeDescriptions = Vertex::attributeDescriptions();

    VkPipelineVertexInputStateCreateInfo vertexInput{};
    vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertexInput.vertexBindingDescriptionCount = 1;
    vertexInput.pVertexBindingDescriptions = &bindingDescription;
    vertexInput.vertexAttributeDescriptionCount =
        static_cast<uint32_t>(attributeDescriptions.size());
    vertexInput.pVertexAttributeDescriptions = attributeDescriptions.data();

    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    VkPipelineViewportStateCreateInfo viewportState{};
    viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewportState.viewportCount = 1;
    viewportState.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo rasterizer{};
    rasterizer.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
    rasterizer.lineWidth = 1.0f;
    rasterizer.cullMode = VK_CULL_MODE_BACK_BIT;
    // Front face is CCW as seen from outside a mesh; combined with the
    // negative-viewport-height trick used at draw time to correct Vulkan's
    // flipped-Y NDC without needing to also flip winding here.
    rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;

    VkPipelineMultisampleStateCreateInfo multisampling{};
    multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisampling.rasterizationSamples = ctx_.msaaSamples();

    VkPipelineDepthStencilStateCreateInfo depthStencil{};
    depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depthStencil.depthTestEnable = VK_TRUE;
    depthStencil.depthWriteEnable = VK_TRUE;
    depthStencil.depthCompareOp = VK_COMPARE_OP_LESS;

    // Standard alpha blending -- a no-op for every draw that outputs alpha=1
    // (everything except fading ground decals like TrackMark, see
    // PushConstants::opacity), so this doesn't change how existing opaque
    // geometry looks: result = src*1 + dst*0 = src, same as no blending.
    // The alpha channel itself uses the same over-operator (src + dst*(1-srcA))
    // rather than a flat overwrite, so a translucent draw over already-opaque
    // background leaves alpha at 1 instead of stamping in its own low alpha --
    // the swapchain's composite mode ignores alpha either way, but the
    // GPU-readback screenshot path (see ScreenshotRequest) exposes it directly.
    VkPipelineColorBlendAttachmentState colorBlendAttachment{};
    colorBlendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                           VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    colorBlendAttachment.blendEnable = VK_TRUE;
    colorBlendAttachment.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    colorBlendAttachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    colorBlendAttachment.colorBlendOp = VK_BLEND_OP_ADD;
    colorBlendAttachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    colorBlendAttachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    colorBlendAttachment.alphaBlendOp = VK_BLEND_OP_ADD;

    // Second color attachment: this frame's blended shadow value (R), AO
    // value (G), and a view-distance proxy (B, for next frame's
    // disocclusion check), written alongside the final lit color so next
    // frame's temporal-accumulation read has something fresh to sample.
    VkPipelineColorBlendAttachmentState historyBlendAttachment{};
    historyBlendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                             VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    historyBlendAttachment.blendEnable = VK_FALSE;

    // Third color attachment: R is the canopy occlusion fraction, GBA the
    // one-bounce indirect irradiance -- both smoothed with their own fixed-
    // alpha blends independent of the adaptive shadow/AO one (see
    // basic.frag's outRayHistory).
    VkPipelineColorBlendAttachmentState foliageHistoryBlendAttachment{};
    foliageHistoryBlendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                                    VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    foliageHistoryBlendAttachment.blendEnable = VK_FALSE;

    // Fourth color attachment: the resolved UV-space (current minus
    // previous) motion vector -- see basic.frag/shaders/tonemap.frag. Only
    // R/G are meaningful (x/y delta).
    VkPipelineColorBlendAttachmentState velocityBlendAttachment{};
    velocityBlendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT;
    velocityBlendAttachment.blendEnable = VK_FALSE;

    VkPipelineColorBlendAttachmentState colorBlendAttachments[] = {
        colorBlendAttachment, historyBlendAttachment, foliageHistoryBlendAttachment,
        velocityBlendAttachment};

    VkPipelineColorBlendStateCreateInfo colorBlending{};
    colorBlending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    colorBlending.attachmentCount = 4;
    colorBlending.pAttachments = colorBlendAttachments;

    VkDynamicState dynamicStates[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamicState{};
    dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamicState.dynamicStateCount = 2;
    dynamicState.pDynamicStates = dynamicStates;

    VkFormat colorAttachmentFormats[] = {colorFormat, historyFormat, foliageHistoryFormat,
                                          velocityFormat};
    VkPipelineRenderingCreateInfo renderingInfo{};
    renderingInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    renderingInfo.colorAttachmentCount = 4;
    renderingInfo.pColorAttachmentFormats = colorAttachmentFormats;
    renderingInfo.depthAttachmentFormat = depthFormat;

    VkGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipelineInfo.pNext = &renderingInfo;
    pipelineInfo.stageCount = 2;
    pipelineInfo.pStages = stages;
    pipelineInfo.pVertexInputState = &vertexInput;
    pipelineInfo.pInputAssemblyState = &inputAssembly;
    pipelineInfo.pViewportState = &viewportState;
    pipelineInfo.pRasterizationState = &rasterizer;
    pipelineInfo.pMultisampleState = &multisampling;
    pipelineInfo.pDepthStencilState = &depthStencil;
    pipelineInfo.pColorBlendState = &colorBlending;
    pipelineInfo.pDynamicState = &dynamicState;
    pipelineInfo.layout = pipelineLayout_;

    // One pipeline per surface (see Surface), 6-12% faster per frame on the Arc
    // A370M than one shader covering every material.
    //
    // The indirect-lighting variants use the GI fragment module: merely having
    // the gather code present in the default shader (behind a branch that
    // never ran, or behind a specialization constant fixed to false) doubled
    // the cost of every fragment, so it is preprocessed out instead.
    //
    // They are the slowest part of a first start, before the driver has cached them, so
    // they are made on several threads. Everything pipelineInfo points to must stay as
    // it is until this returns.
    auto createSurfaces = [&](std::initializer_list<Surface> surfaces, int mostBounces) {
        std::vector<std::future<VkResult>> made;
        for (Surface surface : surfaces)
            for (int bounces = 0; bounces <= mostBounces; ++bounces)
                made.push_back(std::async(std::launch::async, [&, surface, bounces] {
                    const int32_t surfaceId = static_cast<int32_t>(surface);
                    const VkSpecializationMapEntry entry{0, 0, sizeof(surfaceId)};
                    const VkSpecializationInfo specialization{1, &entry, sizeof(surfaceId), &surfaceId};
                    VkPipelineShaderStageCreateInfo ownStages[] = {pipelineInfo.pStages[0], pipelineInfo.pStages[1]};
                    ownStages[1].module = bounces == 2 ? fullGiFragModule : bounces == 1 ? giFragModule : fragModule;
                    ownStages[1].pSpecializationInfo = &specialization;
                    VkGraphicsPipelineCreateInfo info = pipelineInfo;
                    info.pStages = ownStages;
                    return vkCreateGraphicsPipelines(ctx_.device(), VK_NULL_HANDLE, 1, &info, nullptr,
                                                     &surfacePipelines_[bounces][static_cast<size_t>(surface)]);
                }));
        VkResult worst = VK_SUCCESS;
        for (auto& one : made)
            if (const VkResult result = one.get(); result != VK_SUCCESS) worst = result;
        VK_CHECK(worst);
    };
    createSurfaces({Surface::Sky}, 0);
    createSurfaces({Surface::Terrain, Surface::Water, Surface::Tank, Surface::Bark, Surface::Rock, Surface::Plant, Surface::Prop}, 2);

    // Resolve the complementary LOD masks with a tiny depth-only shader.
    // Keeping discard out of the lighting shader preserves early depth rejection
    // before its expensive ray queries, including for leaves hidden by other boughs.
    VkShaderModule foliageDepthModule = loadShaderModule("foliage_depth.frag.spv");
    VkShaderModule foliageDepthVertModule = loadShaderModule("foliage_depth.vert.spv");
    const VkVertexInputBindingDescription positionBinding{0, sizeof(glm::vec3), VK_VERTEX_INPUT_RATE_VERTEX};
    const VkVertexInputAttributeDescription positionAttribute{0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0};
    VkPipelineVertexInputStateCreateInfo positionsOnly{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    positionsOnly.vertexBindingDescriptionCount = 1;
    positionsOnly.pVertexBindingDescriptions = &positionBinding;
    positionsOnly.vertexAttributeDescriptionCount = 1;
    positionsOnly.pVertexAttributeDescriptions = &positionAttribute;
    stages[0].module = foliageDepthVertModule;
    stages[1].module = foliageDepthModule;
    pipelineInfo.pVertexInputState = &positionsOnly;
    colorBlendAttachments[0].colorWriteMask = 0;
    colorBlendAttachments[1].colorWriteMask = 0;
    colorBlendAttachments[2].colorWriteMask = 0;
    colorBlendAttachments[3].colorWriteMask = 0;
    VK_CHECK(vkCreateGraphicsPipelines(ctx_.device(), VK_NULL_HANDLE, 1, &pipelineInfo, nullptr,
                                      &foliageDepthPipeline_));
    vkDestroyShaderModule(ctx_.device(), foliageDepthVertModule, nullptr);
    stages[0].module = vertModule;
    pipelineInfo.pVertexInputState = &vertexInput;
    // The closest leaves need their UVs too, to be cut to shape.
    VkShaderModule leafCutoutModule = loadShaderModule("leaf_cutout.frag.spv");
    stages[1].module = leafCutoutModule;
    VK_CHECK(vkCreateGraphicsPipelines(ctx_.device(), VK_NULL_HANDLE, 1, &pipelineInfo, nullptr,
                                      &leafCutoutPipeline_));
    vkDestroyShaderModule(ctx_.device(), leafCutoutModule, nullptr);
    stages[1].module = fragModule;
    colorBlendAttachments[0] = colorBlendAttachment;
    colorBlendAttachments[1] = historyBlendAttachment;
    colorBlendAttachments[2] = foliageHistoryBlendAttachment;
    colorBlendAttachments[3] = velocityBlendAttachment;
    depthStencil.depthWriteEnable = VK_FALSE;
    depthStencil.depthCompareOp = VK_COMPARE_OP_EQUAL;
    createSurfaces({Surface::TreeFoliage}, 0);

    // Grass works the same way, from blades generated in its own vertex
    // shader and visible from both sides.
    VkShaderModule grassModule = loadShaderModule("grass.vert.spv");
    VkPipelineVertexInputStateCreateInfo noVertices{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    stages[0].module = grassModule;
    pipelineInfo.pVertexInputState = &noVertices;
    rasterizer.cullMode = VK_CULL_MODE_NONE;
    createSurfaces({Surface::Grass}, 2);
    depthStencil.depthWriteEnable = VK_TRUE;
    depthStencil.depthCompareOp = VK_COMPARE_OP_LESS;
    stages[1].module = foliageDepthModule;
    for (auto& attachment : colorBlendAttachments) attachment.colorWriteMask = 0;
    VK_CHECK(vkCreateGraphicsPipelines(ctx_.device(), VK_NULL_HANDLE, 1, &pipelineInfo, nullptr,
                                      &grassDepthPipeline_));
    colorBlendAttachments[0] = colorBlendAttachment;
    colorBlendAttachments[1] = historyBlendAttachment;
    colorBlendAttachments[2] = foliageHistoryBlendAttachment;
    colorBlendAttachments[3] = velocityBlendAttachment;
    stages[0].module = vertModule;
    stages[1].module = fragModule;
    pipelineInfo.pVertexInputState = &vertexInput;
    rasterizer.cullMode = VK_CULL_MODE_BACK_BIT;
    vkDestroyShaderModule(ctx_.device(), grassModule, nullptr);
    vkDestroyShaderModule(ctx_.device(), foliageDepthModule, nullptr);

    VkShaderModule shadowModule = loadShaderModule("tree_shadow.vert.spv");
    stages[0].module = shadowModule;
    pipelineInfo.stageCount = 1; // opaque geometry: no fragment shader needed
    vertexInput.vertexAttributeDescriptionCount = 1;
    multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    depthStencil.depthWriteEnable = VK_TRUE;
    depthStencil.depthCompareOp = VK_COMPARE_OP_LESS;
    rasterizer.cullMode = VK_CULL_MODE_NONE; // thin leaves cast from either side
    rasterizer.depthBiasEnable = VK_TRUE;
    rasterizer.depthBiasConstantFactor = 1.25f;
    rasterizer.depthBiasSlopeFactor = 1.5f;
    colorBlending.attachmentCount = 0;
    renderingInfo.colorAttachmentCount = 0;
    renderingInfo.depthAttachmentFormat = VK_FORMAT_D32_SFLOAT;
    VK_CHECK(vkCreateGraphicsPipelines(ctx_.device(), VK_NULL_HANDLE, 1, &pipelineInfo, nullptr,
                                      &treeShadowPipeline_));
    pipelineInfo.pVertexInputState = &positionsOnly;
    VK_CHECK(vkCreateGraphicsPipelines(ctx_.device(), VK_NULL_HANDLE, 1, &pipelineInfo, nullptr,
                                      &foliageShadowPipeline_));
    vkDestroyShaderModule(ctx_.device(), shadowModule, nullptr);
    vkDestroyShaderModule(ctx_.device(), vertModule, nullptr);
    vkDestroyShaderModule(ctx_.device(), fragModule, nullptr);
    vkDestroyShaderModule(ctx_.device(), giFragModule, nullptr);
    vkDestroyShaderModule(ctx_.device(), fullGiFragModule, nullptr);
}

void Pipeline::updateTreeShadowDescriptor(VkImageView view, VkSampler sampler) {
    VkDescriptorImageInfo image{sampler, view, VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL};
    for (VkDescriptorSet set : descriptorSets_) {
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = set;
        write.dstBinding = 3;
        write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        write.descriptorCount = 1;
        write.pImageInfo = &image;
        vkUpdateDescriptorSets(ctx_.device(),1,&write,0,nullptr);
    }
}

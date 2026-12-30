#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <vulkan/vulkan.h>

class VulkanContext;
class CommandContext;

// AMD's FSR 3.1: draws fewer pixels and makes a full-size picture of them from several frames, on
// any make of card. The shaders are AMD's own (third_party/fsr3); this runs them as AMD's
// ffx_fsr3upscaler.cpp does, but for its sharpening, which tonemap.frag does for every picture.
// Used as Dlss is.
class Fsr {
public:
    enum Mode : int { Off, Quality, Balanced, Performance, UltraPerformance, NativeAa, ModeCount };

    // For finding faults: --fsr-try.
    struct Trial {
        glm::vec2 jitterSign{1.0f}, motionSign{1.0f};
    };
    static Trial trial;

    explicit Fsr(VulkanContext& ctx);
    ~Fsr();
    Fsr(const Fsr&) = delete;
    Fsr& operator=(const Fsr&) = delete;

    const std::string& status() const { return status_; }
    // Bit n: mode n can be chosen for a screen of this size.
    uint32_t modes(VkExtent2D output) const;
    // What to draw at. Empty if the mode cannot be used.
    std::optional<VkExtent2D> renderExtent(int mode, VkExtent2D output) const;

    // The graphics card must be idle for these three.
    bool start(CommandContext& commands, VkExtent2D render, VkExtent2D output);
    // Whenever the pictures it reads are made anew, and once after start.
    void setInputs(VkImageView colour, VkImageView motion, VkImageView depth);
    void stop();
    bool running() const { return running_; }

    struct Input {
        glm::vec2 jitter;  // how far the picture is shifted, in rendered pixels, right and down
        glm::mat4 projection;  // without the shift
        bool reset;        // nothing before this frame belongs with it
        float milliseconds;
    };
    // The pictures it reads must be readable by compute shaders. What comes out is readable by
    // fragment shaders.
    void evaluate(VkCommandBuffer cmd, const Input& input);
    VkImageView output() const { return images_[Output].view; }

private:
    // Those in pairs swap over every frame.
    enum ImageId : int {
        Accumulation, Accumulation1, Luma, Luma1, Upscaled, Upscaled1, LumaHistory, LumaHistory1,
        Intermediate, ShadingChange, NewLocks, Mips, FarthestHalf, MipCounter, ReactiveMasks, NoMask,
        FrameInfo, DilatedDepth, DilatedMotion, PreviousDepth, Output, ImageCount,
        InColour, InMotion, InDepth
    };
    struct Image {
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        std::array<VkImageView, 6> levels{};  // of Mips only
    };
    struct Constants {
        glm::ivec2 render, previousRender, output, previousOutput, mostRender, mostOutput;
        glm::vec4 deviceToViewDepth;
        glm::vec2 jitter, previousJitter, motionScale, downscale, motionJitter;
        float tanHalfWidth, jitterPhases;
        float seconds, exposureChange, viewToMetres, frame;
        float velocityFactor, reactiveness, shadingChange, accumulationPerFrame, leastAccumulation;
    };
    static constexpr int kPasses = 7;

    void createImage(ImageId id, VkFormat format, uint32_t width, uint32_t height, uint32_t levels = 1);
    void createPipelines();
    void clear(VkCommandBuffer cmd, ImageId id, VkClearColorValue value);

    VulkanContext& ctx_;
    bool available_ = false, running_ = false;
    std::string status_;
    VkExtent2D render_{}, size_{};
    uint32_t mipLevels_ = 0;
    std::array<Image, ImageCount> images_{};
    VkSampler nearest_ = VK_NULL_HANDLE, linear_ = VK_NULL_HANDLE;
    std::array<VkDescriptorSetLayout, kPasses> setLayouts_{};
    std::array<VkPipelineLayout, kPasses> layouts_{};
    std::array<VkPipeline, kPasses> pipelines_{};
    VkDescriptorPool pool_ = VK_NULL_HANDLE;
    std::array<std::array<VkDescriptorSet, kPasses>, 2> sets_{};  // for even and odd frames
    VkBuffer constantsBuffer_ = VK_NULL_HANDLE;
    VkDeviceMemory constantsMemory_ = VK_NULL_HANDLE;
    char* mapped_ = nullptr;
    Constants constants_{};
    uint32_t frame_ = 0;
};

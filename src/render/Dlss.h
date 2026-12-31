#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>

#include <glm/vec2.hpp>

#include "VulkanContext.h"

// NVIDIA DLSS: takes the place of TaaBlendPass, making a full-size picture out of a smaller
// one. Only on their RTX cards on Windows, once a player has had the game download NVIDIA's files
// (io/DlssFiles.h), which Streamline.h loads. Everywhere else it only says it is not available.
class Dlss {
public:
    // In the menu's order. Auto picks one of the others to suit the screen.
    enum Mode : int { Off, Auto, Quality, Balanced, Performance, UltraPerformance, Dlaa, ModeCount };
    // What Auto stands for on a screen of this size.
    static Mode automatic(VkExtent2D output);
    // Frames before the camera's shifts repeat: enough that every pixel shown is sampled eight times.
    static uint32_t jitterPhases(VkExtent2D render, VkExtent2D output);
    // How much finer than usual textures are read, in mip levels; negative.
    static float textureBias(VkExtent2D render, VkExtent2D output);

    // For trying the other way round on a card we cannot sit in front of. See --dlss-try.
    struct Trial {
        glm::vec2 jitterSign{1.0f}, motionSign{1.0f};
        std::optional<float> textureBias;
    };
    static Trial trial;

    explicit Dlss(VulkanContext& ctx);
    ~Dlss();
    Dlss(const Dlss&) = delete;
    Dlss& operator=(const Dlss&) = delete;

    bool available() const { return available_; }
    // Why it is or is not available, for reports.
    const std::string& status() const { return status_; }
    // Bit n: mode n can be chosen for a screen of this size.
    uint32_t modes(VkExtent2D output) const;
    // What to draw at. Empty if the mode cannot be used.
    std::optional<VkExtent2D> renderExtent(int mode, VkExtent2D output) const;

    // The graphics card must be idle for these. False if it could not be set up.
    bool start(int mode, VkExtent2D render, VkExtent2D output);
    void stop();
    bool running() const { return running_; }

    struct Input {
        VkImage colour, motion, depth;
        VkImageView colourView, motionView, depthView;
        VkFormat colourFormat, motionFormat, depthFormat;
        glm::vec2 jitter;  // how far the picture is shifted, in rendered pixels, right and down
        bool reset;        // nothing before this frame belongs with it
    };
    // The images in must be readable by compute shaders. What comes out is readable by fragment
    // shaders. False if it failed, when it holds nothing.
    bool evaluate(VkCommandBuffer cmd, const Input& input);
    VkImageView output() const { return outputView_; }
    static constexpr VkFormat kOutputFormat = VK_FORMAT_R16G16B16A16_SFLOAT;

private:
    void destroyOutput();

    VulkanContext& ctx_;
    bool available_ = false, running_ = false;
    bool proven_ = false;  // has drawn several frames without ending the game
    uint32_t used_ = 0;    // frames since it was started
    std::string status_;
    void* sizes_ = nullptr;   // slDLSSGetOptimalSettings
    void* choose_ = nullptr;  // slDLSSSetOptions
    mutable VkExtent2D asked_{};
    mutable std::array<std::optional<VkExtent2D>, ModeCount> answers_;  // for a screen of that size
    VkExtent2D render_{}, size_{};
    VkImage output_ = VK_NULL_HANDLE;
    VkDeviceMemory memory_ = VK_NULL_HANDLE;
    VkImageView outputView_ = VK_NULL_HANDLE;
};

#include "Streamline.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <system_error>
#include <type_traits>

#include <sl.h>
#include <sl_dlss.h>
#include <sl_helpers_vk.h>

#include "../io/DlssFiles.h"
#include "../io/GameFiles.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace Streamline {
namespace {
constexpr uint32_t kNvidia = 0x10DE;
// Tells NVIDIA's driver this game from others. Never change it.
constexpr const char* kProject = "b3f0a6de-7c1b-4d0e-9a4c-2f8e6b51d7a3";
constexpr const char* kEngineVersion = "1.0";

void* library = nullptr;
bool started = false;
bool toStop = false;  // even a start that failed has to be, or the next one is told that all is well
bool filesGood = false;  // so that they are read through only once
std::string state = "NVIDIA's files have not been downloaded";
sl::FeatureRequirements needs;
bool absent = true;

const Calls kPlain{vkCreateSwapchainKHR, vkDestroySwapchainKHR, vkGetSwapchainImagesKHR, vkAcquireNextImageKHR, vkQueuePresentKHR};
Calls current = kPlain;

#ifdef _WIN32
void* open(const std::filesystem::path& file) {
    // What it needs in turn comes from beside it or from Windows, and nowhere else.
    return LoadLibraryExW(file.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
}
void* find(void* from, const char* name) { return reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(from), name)); }
void close(void* which) { FreeLibrary(static_cast<HMODULE>(which)); }
#else
void* open(const std::filesystem::path& file) { return dlopen(file.c_str(), RTLD_NOW | RTLD_LOCAL); }
void* find(void* from, const char* name) { return dlsym(from, name); }
void close(void* which) { dlclose(which); }
#endif

// For working on this without one of their cards: a library that stands in for theirs
// (tests/StreamlineStandIn.cpp). Never looked at in a released game.
const char* standIn() {
#ifdef _WIN32
    return nullptr;
#else
    return isPackagedGame() ? nullptr : std::getenv("TANKS_STREAMLINE");
#endif
}

std::filesystem::path marker() { return DlssFiles::folder() / "starting"; }

std::string failure(sl::Result result) { return "error " + std::to_string(int(result)); }

bool isNvidia(VkPhysicalDevice card) {
    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(card, &properties);
    return properties.vendorID == kNvidia || standIn();
}

std::vector<std::string> ofThose(const char** wanted, uint32_t count, const std::vector<VkExtensionProperties>& had) {
    std::vector<std::string> names;
    for (uint32_t i = 0; i < count; ++i) {
        // Part of Vulkan itself since 1.2, which the game asks for; the two may not be mixed.
        if (std::strcmp(wanted[i], "VK_EXT_buffer_device_address") == 0) continue;
        if (std::any_of(had.begin(), had.end(), [&](const auto& e) { return std::strcmp(e.extensionName, wanted[i]) == 0; }))
            names.emplace_back(wanted[i]);
        else std::cerr << "DLSS asks for " << wanted[i] << ", which is missing\n";
    }
    return names;
}

template <typename Function>
Function* get(const char* name) { return reinterpret_cast<Function*>(function(name)); }
}  // namespace

bool loaded() { return started; }
const std::string& status() { return state; }
void* function(const char* name) { return library ? find(library, name) : nullptr; }
const Calls& calls() { return current; }

bool missing() { return absent; }
bool couldUse(VkPhysicalDevice card) {
    if (standIn()) return true;
#ifdef _WIN32
    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(card, &properties);
    return properties.vendorID == kNvidia && std::strstr(properties.deviceName, "RTX");
#else
    (void)card;
    return false;
#endif
}

bool endedBadly() {
    std::error_code error;
    return std::filesystem::exists(marker(), error);
}
void tryAgain() {
    std::error_code error;
    std::filesystem::remove(marker(), error);
}
void beginTrying() { std::ofstream(marker()) << "If this is here when the game starts, DLSS ended it last time.\n"; }
void worked() { tryAgain(); }
void filesChanged() { filesGood = false; }

void load() {
    unload();
    absent = true;
    const char* instead = standIn();
    const std::filesystem::path folder = DlssFiles::folder();
#ifndef _WIN32
    if (!instead) {
        state = "only on Windows";
        return;
    }
    std::error_code error;
    std::filesystem::create_directories(folder, error);
#endif
    if (!instead && !filesGood && !(filesGood = DlssFiles::installed(folder))) {
        state = "NVIDIA's files have not been downloaded";
        return;
    }
    if (endedBadly()) {
        state = "the game ended while it was starting last time";
        return;
    }
    absent = false;
    beginTrying();
    library = open(instead ? std::filesystem::path(instead) : folder / "sl.interposer.dll");
    const auto init = get<PFun_slInit>("slInit");
    if (!init || !get<PFun_slShutdown>("slShutdown")) {
        state = "its library could not be loaded";
        unload();
        worked();
        return;
    }
    const std::wstring from = folder.wstring(), logs = folder.parent_path().wstring();
    const wchar_t* places[] = {from.c_str()};
    const sl::Feature features[] = {sl::kFeatureDLSS};
    sl::Preferences preferences;
    preferences.pathsToPlugins = places;
    preferences.numPathsToPlugins = 1;
    preferences.pathToLogsAndData = logs.c_str();
    // The files the player agreed to and nothing newer: it is not to fetch or load others by itself.
    preferences.flags = sl::PreferenceFlags::eDisableCLStateTracking | sl::PreferenceFlags::eUseManualHooking;
    preferences.featuresToLoad = features;
    preferences.numFeaturesToLoad = 1;
    preferences.engine = sl::EngineType::eCustom;
    preferences.engineVersion = kEngineVersion;
    preferences.projectId = kProject;
    preferences.renderAPI = sl::RenderAPI::eVulkan;
    toStop = true;
    sl::Result result = init(preferences, sl::kSDKVersion);
    started = result == sl::Result::eOk;
    needs = {};
    const auto ask = get<PFun_slGetFeatureRequirements>("slGetFeatureRequirements");
    if (started) result = ask ? ask(sl::kFeatureDLSS, needs) : sl::Result::eErrorMissingOrInvalidAPI;
    if (result != sl::Result::eOk) {
        state = "did not start: " + failure(result);
        std::cerr << "DLSS " << state << '\n';
        unload();
        worked();
        return;
    }
    state = "started";
}

void unload() {
    if (toStop) get<PFun_slShutdown>("slShutdown")();
    started = toStop = false;
    current = kPlain;
    needs = {};
    if (library) close(library);
    library = nullptr;
}

std::vector<std::string> instanceExtensions() {
    if (!started) return {};
    uint32_t total = 0;
    vkEnumerateInstanceExtensionProperties(nullptr, &total, nullptr);
    std::vector<VkExtensionProperties> had(total);
    vkEnumerateInstanceExtensionProperties(nullptr, &total, had.data());
    return ofThose(needs.vkInstanceExtensions, needs.vkNumInstanceExtensions, had);
}

std::vector<std::string> deviceExtensions(VkPhysicalDevice card) {
    if (!started) return {};
    uint32_t total = 0;
    vkEnumerateDeviceExtensionProperties(card, nullptr, &total, nullptr);
    std::vector<VkExtensionProperties> had(total);
    vkEnumerateDeviceExtensionProperties(card, nullptr, &total, had.data());
    return ofThose(needs.vkDeviceExtensions, needs.vkNumDeviceExtensions, had);
}

bool addFeatures(VkPhysicalDevice card, VkPhysicalDeviceVulkan12Features& wanted) {
    if (!started) return false;
    std::string unknown;
    if (!isNvidia(card)) unknown = "a card by NVIDIA";
    // The game has one queue, and shares it.
    if (needs.vkNumComputeQueuesRequired || needs.vkNumGraphicsQueuesRequired || needs.vkNumOpticalFlowQueuesRequired) unknown = "queues of its own";
    VkPhysicalDeviceVulkan12Features had{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    VkPhysicalDeviceFeatures2 all{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &had};
    vkGetPhysicalDeviceFeatures2(card, &all);
    constexpr struct { const char* name; VkBool32 VkPhysicalDeviceVulkan12Features::*feature; } kKnown[] = {
        {"timelineSemaphore", &VkPhysicalDeviceVulkan12Features::timelineSemaphore},
        {"descriptorIndexing", &VkPhysicalDeviceVulkan12Features::descriptorIndexing},
        {"bufferDeviceAddress", &VkPhysicalDeviceVulkan12Features::bufferDeviceAddress},
    };
    for (uint32_t i = 0; i < needs.vkNumFeatures12; ++i) {
        const auto known = std::find_if(std::begin(kKnown), std::end(kKnown), [&](const auto& k) { return std::strcmp(k.name, needs.vkFeatures12[i]) == 0; });
        if (known != std::end(kKnown) && had.*known->feature) wanted.*known->feature = VK_TRUE;
        else unknown = needs.vkFeatures12[i];
    }
    for (uint32_t i = 0; i < needs.vkNumFeatures13; ++i)  // the two the game always has on
        if (std::strcmp(needs.vkFeatures13[i], "synchronization2") && std::strcmp(needs.vkFeatures13[i], "dynamicRendering")) unknown = needs.vkFeatures13[i];
    if (unknown.empty()) return true;
    state = "needs " + unknown;
    unload();
    worked();
    return false;
}

void connect(VkInstance instance, VkPhysicalDevice card, VkDevice device, uint32_t queueFamily) {
    if (!started) return;
    sl::VulkanInfo info;
    info.instance = instance;
    info.physicalDevice = card;
    info.device = device;
    info.graphicsQueueFamily = info.computeQueueFamily = queueFamily;
    const auto give = get<PFun_slSetVulkanInfo>("slSetVulkanInfo");
    sl::Result result = give ? give(info) : sl::Result::eErrorMissingOrInvalidAPI;
    if (result == sl::Result::eOk) {
        VkPhysicalDeviceIDProperties id{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
        VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &id};
        vkGetPhysicalDeviceProperties2(card, &properties);
        sl::AdapterInfo adapter;
        if (id.deviceLUIDValid) {
            adapter.deviceLUID = id.deviceLUID;
            adapter.deviceLUIDSizeInBytes = VK_LUID_SIZE;
        }
        adapter.vkPhysicalDevice = card;
        const auto supported = get<PFun_slIsFeatureSupported>("slIsFeatureSupported");
        result = supported ? supported(sl::kFeatureDLSS, adapter) : sl::Result::eErrorMissingOrInvalidAPI;
    }
    const auto address = get<std::remove_pointer_t<PFN_vkGetDeviceProcAddr>>("vkGetDeviceProcAddr");
    if (result == sl::Result::eOk && address) {
        Calls theirs{reinterpret_cast<PFN_vkCreateSwapchainKHR>(address(device, "vkCreateSwapchainKHR")),
                     reinterpret_cast<PFN_vkDestroySwapchainKHR>(address(device, "vkDestroySwapchainKHR")),
                     reinterpret_cast<PFN_vkGetSwapchainImagesKHR>(address(device, "vkGetSwapchainImagesKHR")),
                     reinterpret_cast<PFN_vkAcquireNextImageKHR>(address(device, "vkAcquireNextImageKHR")),
                     reinterpret_cast<PFN_vkQueuePresentKHR>(address(device, "vkQueuePresentKHR"))};
        if (theirs.createSwapchain && theirs.destroySwapchain && theirs.getSwapchainImages && theirs.acquireNextImage && theirs.queuePresent) {
            current = theirs;
            state = "available";
            worked();
            return;
        }
    }
    switch (result) {
        case sl::Result::eErrorDriverOutOfDate: state = "needs a newer NVIDIA driver"; break;
        case sl::Result::eErrorOSOutOfDate: state = "needs a newer Windows"; break;
        case sl::Result::eErrorAdapterNotSupported:
        case sl::Result::eErrorNoSupportedAdapterFound: state = "not available on this card"; break;
        default: state = "not available: " + failure(result);
    }
    std::cerr << "DLSS " << state << '\n';
    unload();
    worked();
}

void* dlssFunction(const char* name) {
    const auto ask = get<PFun_slGetFeatureFunction>("slGetFeatureFunction");
    void* found = nullptr;
    return ask && started && ask(sl::kFeatureDLSS, name, found) == sl::Result::eOk ? found : nullptr;
}
}

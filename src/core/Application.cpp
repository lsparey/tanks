#include "Application.h"
#include "SavedSettings.h"
#include "../scene/PowerUpShape.h"
#include "PowerUpIcon.h"

#include "../io/GameFiles.h"

#include "../scene/SolidReach.h"

#include "HudCanvas.h"
#include "CombatHud.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <future>
#include <iterator>
#include <thread>
#include <type_traits>
#include <cstdio>
#include <iomanip>
#include <iostream>
#include <limits>
#include <random>
#include <sstream>
#include <string>
#include <utility>

#include <glm/gtc/matrix_transform.hpp>

#include "../render/PlantGeometry.h"
#include "../render/RockGeometry.h"
#include "../render/CragGeometry.h"
#include "../render/Buffer.h"
#include "../render/DrawStatistics.h"
#include "../render/ScreenshotWriter.h"
#include "../render/VulkanCheck.h"
#include "../scene/BarkTextureGenerator.h"
#include "../scene/BoundaryGenerator.h"
#include "../scene/BoundaryTextureGenerator.h"
#include "../scene/CamoTextureGenerator.h"
#include "../scene/CloudTextureGenerator.h"
#include "../scene/CollisionSystem.h"
#include "../scene/CrateTextureGenerator.h"
#include "../scene/GroundMaterials.h"
#include "../scene/LeafTextureGenerator.h"
#include "../scene/TreeGenerator.h"
#include "../scene/MetalTextureGenerator.h"
#include "../scene/SurfaceMap.h"
#include "../scene/TankWearMaps.h"
#include "../scene/TrackTextureGenerator.h"
#include "../scene/WaterGenerator.h"
#include "../scene/TerrainSurround.h"
#include "../scene/TerrainSelection.h"

namespace {
// The direction sunlight travels. Fixed: Countryside bakes its shade from it.
const glm::vec3 kSunlight(-0.45f, -0.55f, -0.8f);


constexpr uint32_t kWindowWidth = 1280;
constexpr uint32_t kWindowHeight = 720;
// Slots 0–7 retain the broad frame phases. Slots 8–10 subdivide scenery
// chronologically as 3 -> 8 (bark) -> 9 (depth) -> 10 (leaves) -> 4 (props).
constexpr uint32_t kGpuTimestampsPerFrame = 12;
constexpr float kAimProjectionDistance = 25.0f;
// Roughly one hull length -- see MatchState::splashDamage and Tank::distanceToHull.
constexpr float kSplashRadius = 4.5f;
// Front armor: a hit landing within this cone of the hull's forward axis
// (see Tank::HullCapsule::axis) takes half damage, modeling a thicker/
// sloped frontal plate -- 60 degrees half-angle each side of dead-ahead
// (cos(60 deg) = 0.5), a generously wide "front" given this game's already
// approximate aiming/hit model. Applies identically to a direct hit or a
// nearby splash, using the same impact-point-vs-hull geometry either way.
constexpr float kFrontArmorCosine = 0.5f;
constexpr float kFrontArmorDamageMultiplier = 0.5f;
// Hard's shot scoring (planTacticalShot and its pre-fire re-check): damage
// dealt minus this times self-damage -- in a race to zero health, a hit
// that also costs the shooter is worth less than a clean one.
constexpr float kSelfDamageWeight = 1.5f;
constexpr std::array<Application::TreeLodMode,8> kTreeLodBenchmarkModes = {
    Application::TreeLodMode::Previous, Application::TreeLodMode::Reduced,
    Application::TreeLodMode::Far, Application::TreeLodMode::Hidden,
    Application::TreeLodMode::Hidden, Application::TreeLodMode::Far,
    Application::TreeLodMode::Reduced, Application::TreeLodMode::Previous};
const char* treeLodName(Application::TreeLodMode mode) {
    switch (mode) {
        case Application::TreeLodMode::Previous: return "previous";
        case Application::TreeLodMode::Far: return "far";
        case Application::TreeLodMode::Hidden: return "hidden";
        case Application::TreeLodMode::Full: return "off - full detail";
        default: return "reduced";
    }
}

std::array<glm::vec4,6> frustumPlanes(const glm::mat4& viewProjection) {
    auto row = [&](int r) {
        return glm::vec4(viewProjection[0][r], viewProjection[1][r],
                         viewProjection[2][r], viewProjection[3][r]);
    };
    glm::vec4 r0 = row(0), r1 = row(1), r2 = row(2), r3 = row(3);
    // Vulkan clip depth is [0,w]. Normalize once per frame, not per bough.
    std::array<glm::vec4,6> planes{r3+r0, r3-r0, r3+r1, r3-r1, r2, r3-r2};
    for (auto& plane : planes) plane /= glm::length(glm::vec3(plane));
    return planes;
}
bool sphereIntersectsFrustum(const std::array<glm::vec4,6>& planes, glm::vec3 center, float radius) {
    for (const auto& plane : planes)
        if (glm::dot(glm::vec3(plane), center) + plane.w < -radius) return false;
    return true;
}

float projectedRadiusPixels(const glm::mat4& view, const glm::mat4& projection,
                            float viewportHeight, glm::vec3 center, float radius) {
    glm::vec4 viewCenter = view * glm::vec4(center, 1.0f);
    float depth = -viewCenter.z;
    if (depth <= 0.001f) return std::numeric_limits<float>::max();
    return std::abs(projection[1][1]) * viewportHeight * 0.5f * radius / depth;
}

int selectLodWithHysteresis(int currentLod, float projectedRadius, float nearThreshold,
                            float farThreshold) {
    constexpr float kDownshiftScale = 0.88f;
    constexpr float kUpshiftScale = 1.12f;
    currentLod = std::clamp(currentLod, 0, 2);
    if (currentLod == 0) {
        if (projectedRadius < farThreshold * kDownshiftScale) return 2;
        if (projectedRadius < nearThreshold * kDownshiftScale) return 1;
        return 0;
    }
    if (currentLod == 1) {
        if (projectedRadius > nearThreshold * kUpshiftScale) return 0;
        if (projectedRadius < farThreshold * kDownshiftScale) return 2;
        return 1;
    }
    if (projectedRadius > nearThreshold * kUpshiftScale) return 0;
    if (projectedRadius > farThreshold * kUpshiftScale) return 1;
    return 2;
}

using HeightmapFlood::kWaterMaxDepth;
using HeightmapFlood::kWaterThreshold;

// How far in from the terrain's actual edge the play-area boundary sits,
// as a fraction of the terrain's total width (see BoundaryGenerator).
constexpr float kBoundaryInsetFraction = 0.1f;
// A low glow band hugging the ground line rather than a wall: it started
// at 7.0 (clearing every tree, ~2-5 units tall -- see spawnTrees), but with
// the laser-red HDR boost anything tall read as a dominant glowing curtain
// on distant ridge lines. Stepped down to 4.5 and then again to 2.5 on
// review; the ground line itself is the boundary's anchor.
constexpr float kBoundaryWallHeight = 2.5f;

// CPU counterpart to basic.frag's terrain value noise. Keeping this in
// lockstep with the shader lets decorative pebbles use the same wandering
// gravel boundary that is actually visible on the ground.
float terrainHash(glm::vec2 p) {
    p = glm::fract(p * glm::vec2(123.34f, 456.21f));
    p += glm::dot(p, p + 45.32f);
    return glm::fract(p.x * p.y);
}

float terrainValueNoise(glm::vec2 p) {
    glm::vec2 i = glm::floor(p);
    glm::vec2 f = glm::fract(p);
    float a = terrainHash(i);
    float b = terrainHash(i + glm::vec2(1.0f, 0.0f));
    float c = terrainHash(i + glm::vec2(0.0f, 1.0f));
    float d = terrainHash(i + glm::vec2(1.0f, 1.0f));
    glm::vec2 u = f * f * (3.0f - 2.0f * f);
    return glm::mix(glm::mix(a, b, u.x), glm::mix(c, d, u.x), u.y);
}

std::vector<uint8_t> generateTerrainControlPixels(uint32_t size, float worldSize) {
    std::vector<uint8_t> pixels(static_cast<size_t>(size) * size * 4);
    auto encodeUNorm = [](float value) {
        return static_cast<uint8_t>(
            std::lround(glm::clamp(value, 0.0f, 1.0f) * 255.0f));
    };

    // Texel centres span the terrain's exact [-worldSize/2, worldSize/2]
    // range. basic.frag applies the matching half-texel UV inset when it
    // samples this clamped texture.
    for (uint32_t y = 0; y < size; ++y) {
        float worldZ = (static_cast<float>(y) / static_cast<float>(size - 1) - 0.5f) * worldSize;
        for (uint32_t x = 0; x < size; ++x) {
            float worldX =
                (static_cast<float>(x) / static_cast<float>(size - 1) - 0.5f) * worldSize;
            glm::vec2 worldXZ(worldX, worldZ);
            float warpX = terrainValueNoise(worldXZ * 0.015f + glm::vec2(5.2f, 88.1f));
            float warpY = terrainValueNoise(worldXZ * 0.017f + glm::vec2(41.7f, 12.3f));
            float grassPatch =
                terrainValueNoise(worldXZ * 0.06f + glm::vec2(19.3f, 4.7f)) * 0.7f +
                terrainValueNoise(worldXZ * 0.15f + glm::vec2(58.1f, 91.4f)) * 0.3f;
            float gravelPatch =
                terrainValueNoise(worldXZ * 0.08f + glm::vec2(71.2f, 33.6f)) * 0.7f +
                terrainValueNoise(worldXZ * 0.2f + glm::vec2(12.9f, 47.5f)) * 0.3f;

            size_t offset = (static_cast<size_t>(y) * size + x) * 4;
            pixels[offset] = encodeUNorm(warpX);
            pixels[offset + 1] = encodeUNorm(warpY);
            pixels[offset + 2] = encodeUNorm(grassPatch);
            pixels[offset + 3] = encodeUNorm(gravelPatch);
        }
    }
    return pixels;
}

float terrainGravelAmount(const Terrain& terrain, float x, float z) {
    constexpr float kRockyBaseHeight = -1.7f;  // matches basic.frag
    glm::vec2 worldXZ(x, z);
    float grassPatch = terrainValueNoise(worldXZ * 0.06f + glm::vec2(19.3f, 4.7f)) * 0.7f +
                       terrainValueNoise(worldXZ * 0.15f + glm::vec2(58.1f, 91.4f)) * 0.3f;
    float gravelPatch = terrainValueNoise(worldXZ * 0.08f + glm::vec2(71.2f, 33.6f)) * 0.7f +
                        terrainValueNoise(worldXZ * 0.2f + glm::vec2(12.9f, 47.5f)) * 0.3f;
    float boundaryBreakup = (grassPatch - gravelPatch) * 0.28f;
    glm::vec3 terrainNormal = terrain.normalAt(x, z);
    float terrainSlope = glm::length(glm::vec2(terrainNormal.x, terrainNormal.z)) /
                         std::max(std::abs(terrainNormal.y), 0.15f);
    float blendCoverage;
    float bankMud = 0;
    if (const auto& materials = terrain.state().materials) {
        // Mirror basic.frag's field-driven exposure: generated rock plus
        // bank-side deposition bars and the bare mud margin at the waterline,
        // broken up by the same patch masks.
        float moisture = materials->moistureAt(x, z);
        float sedimentBar = std::max(materials->sedimentAt(x, z) - 0.5f, 0.0f) * 2.0f *
                            glm::smoothstep(0.55f, 0.85f, moisture);
        bankMud = glm::smoothstep(0.82f, 0.97f, moisture);
        blendCoverage = glm::clamp(materials->rockAt(x, z) + sedimentBar + bankMud * 0.85f +
                                       boundaryBreakup * 0.5f,
                                   0.0f, 1.0f);
    } else {
        float threshold = kRockyBaseHeight +
                          (terrainValueNoise(worldXZ * 0.05f + glm::vec2(153.2f, 88.7f)) -
                           0.5f) *
                              1.05f;
        float rockyBoundary = threshold - (terrain.heightAt(x, z) + boundaryBreakup);
        float physicalBlendWidth = glm::clamp(terrainSlope * 0.9f, 0.035f, 0.14f);
        blendCoverage = glm::smoothstep(-physicalBlendWidth, physicalBlendWidth, rockyBoundary);
    }
    float materialPattern =
        0.1f + terrainValueNoise(worldXZ * 0.9f + glm::vec2(37.1f, 214.6f)) * 0.8f;
    float heightRockiness =
        glm::smoothstep(materialPattern - 0.025f, materialPattern + 0.025f, blendCoverage);
    float steepness = 1.0f - terrainNormal.y;
    float slopeRockiness = glm::smoothstep(0.32f, 0.62f, steepness);
    return std::max({heightRockiness, slopeRockiness, bankMud});
}

VkImageMemoryBarrier2 imageBarrier(VkImage image, VkImageAspectFlags aspect,
                                    VkImageLayout oldLayout, VkImageLayout newLayout,
                                    VkPipelineStageFlags2 srcStage, VkAccessFlags2 srcAccess,
                                    VkPipelineStageFlags2 dstStage, VkAccessFlags2 dstAccess) {
    VkImageMemoryBarrier2 barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    barrier.srcStageMask = srcStage;
    barrier.srcAccessMask = srcAccess;
    barrier.dstStageMask = dstStage;
    barrier.dstAccessMask = dstAccess;
    barrier.oldLayout = oldLayout;
    barrier.newLayout = newLayout;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange = {aspect, 0, 1, 0, 1};
    return barrier;
}

// Radical-inverse in the given base -- the standard building block for a
// Halton low-discrepancy sequence.
float haltonRadicalInverse(uint32_t index, uint32_t base) {
    float result = 0.0f;
    float f = 1.0f;
    while (index > 0) {
        f /= static_cast<float>(base);
        result += f * static_cast<float>(index % base);
        index /= base;
    }
    return result;
}

// Halton(2,3), an 8-sample cycle -- a standard TAA camera-jitter sequence.
// Returns a unit-square sample; the caller centers and scales it to a
// sub-pixel NDC offset.
glm::vec2 haltonJitter(uint32_t frameIndex) {
    uint32_t i = (frameIndex % 8) + 1;  // Halton(*, base) is undefined at index 0
    return glm::vec2(haltonRadicalInverse(i, 2), haltonRadicalInverse(i, 3));
}

}  // namespace

Application::Application(std::optional<ScreenshotRequest> screenshotRequest, bool performanceReporting,
                         std::optional<uint32_t> worldSeed, std::string referenceView,
                         bool originalTankModel, bool animateTracks, bool weaponPreview,
                         bool valleyTerrain, uint32_t terrainAttempts, MacroTerrain::Landform landform, int terrainResolution, int refinementPasses, bool showTerrainMenu,
                         bool matchEnabled, OpponentAI::Difficulty aiDifficulty, bool fullScreen)
    : worldSeed_(worldSeed ? *worldSeed : std::random_device{}()),
      referenceView_(std::move(referenceView)), performanceReporting_(performanceReporting),
      screenshotRequest_(std::move(screenshotRequest)) {
    startFullScreen_ = fullScreen;
    try {
        initialize(originalTankModel, animateTracks, weaponPreview, valleyTerrain, terrainAttempts, landform, terrainResolution, refinementPasses, showTerrainMenu, matchEnabled, aiDifficulty);
    } catch (...) {
        cleanup();
        throw;
    }
}

std::pair<TerrainPlayability::Spawn, TerrainPlayability::Spawn> Application::choosePairedSpawns(
    const TerrainPlayability::Result& navigation, const TerrainSurface& ground) {
    // Half the map's own world size, not half of boundaryHalfExtent's
    // already-inset playable area -- "half a map width apart" as asked,
    // a bit more generous than the inset boundary would give.
    double minimumSeparation = double(ground.heightmap().worldSize) * 0.5;
    std::mt19937 spawnRng(worldSeed_ ^ 0x5fa17u);
    if (auto pair = TerrainPlayability::randomSpawnPair(navigation, ground, spawnRng, minimumSeparation))
        return *pair;
    // Fell back: no random pair at least half the map width apart was found
    // within the attempt budget (e.g. a small or oddly-shaped playable
    // component) -- the original deterministic pair remains valid.
    std::cout << "Random spawn placement missed its separation target; using the default spawn pair\n";
    auto opponentSpawn = TerrainPlayability::secondarySpawn(navigation, ground);
    if (!opponentSpawn) throw std::runtime_error("accepted terrain route has no valid opponent spawn");
    return {*navigation.spawn, *opponentSpawn};
}

void Application::initialize(bool originalTankModel, bool animateTracks, bool weaponPreview,
                             bool valleyTerrain, uint32_t terrainAttempts, MacroTerrain::Landform landform, int terrainResolution, int refinementPasses, bool showTerrainMenu,
                             bool matchEnabled, OpponentAI::Difficulty aiDifficulty) {
    loadingStart_ = std::chrono::steady_clock::now();
    weaponPreview_ = weaponPreview;
    initWindow();
    // Constructed before the terrain menu so its SOUND toggle can enable
    // playback immediately. Construction only synthesizes the clips; the OS
    // audio device stays untouched until the toggle actually enables sound.
    audio_ = std::make_unique<AudioEngine>();
    context_ = std::make_unique<VulkanContext>(window_);

    VkPhysicalDeviceProperties physicalDeviceProperties{};
    vkGetPhysicalDeviceProperties(context_->physicalDevice(), &physicalDeviceProperties);
    gpuTimestampPeriodNs_ = physicalDeviceProperties.limits.timestampPeriod;
    VkQueryPoolCreateInfo timestampPoolInfo{};
    timestampPoolInfo.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
    timestampPoolInfo.queryType = VK_QUERY_TYPE_TIMESTAMP;
    timestampPoolInfo.queryCount =
        kGpuTimestampsPerFrame * CommandContext::kFramesInFlight;
    VK_CHECK(vkCreateQueryPool(context_->device(), &timestampPoolInfo, nullptr,
                               &gpuTimestampPool_));

    swapchain_ = std::make_unique<Swapchain>(*context_, window_);
    commands_ = std::make_unique<CommandContext>(*context_);
    // Everything the 3D scene pass writes lives at the internal render
    // resolution (see Swapchain::renderExtent and renderScale_); only the
    // TAA history -- which upsamples into it -- and what follows run at the
    // swapchain's own size.
    swapchain_->setRenderScale(renderScale_);
    historyBuffer_ = std::make_unique<HistoryBuffer>(*context_, *commands_, swapchain_->renderExtent());
    // R holds basic.frag's canopy occlusion FRACTION (0 = open sky, 1 =
    // every leaf ray blocked), not a light transmission, so "nothing sampled
    // yet" is zero -- same safe-default reasoning as historyBuffer_'s clear
    // value, opposite polarity. See foliageTransmission() in basic.frag for
    // why the accumulated quantity is the linear fraction rather than the
    // shaped transmission. GBA hold the accumulated one-bounce indirect
    // irradiance (linear HDR RGB, see traceIndirect); zero there is likewise
    // "no light gathered yet". Four channels rather than a fifth history
    // image: both terms use a small fixed blend alpha and share the same
    // reprojection/validity taps, so they filter identically.
    foliageHistoryBuffer_ = std::make_unique<HistoryBuffer>(
        *context_, *commands_, swapchain_->renderExtent(), VK_FORMAT_R16G16B16A16_SFLOAT,
        VkClearColorValue{{0.0f, 0.0f, 0.0f, 0.0f}});
    hdrTarget_ = std::make_unique<ResolveTarget>(*context_, swapchain_->renderExtent(),
                                                  VK_FORMAT_R16G16B16A16_SFLOAT);
    velocityTarget_ =
        std::make_unique<ResolveTarget>(*context_, swapchain_->renderExtent(), VK_FORMAT_R16G16_SFLOAT);
    // Ping-ponged TAA color history -- same format as hdrTarget_ since it
    // holds a blended copy of that same linear HDR color. See TaaBlendPass's
    // comment for why HistoryBuffer's unused MSAA scratch here is an
    // accepted tradeoff.
    taaHistory_ = std::make_unique<HistoryBuffer>(*context_, *commands_, swapchain_->extent(),
                                                   VK_FORMAT_R16G16B16A16_SFLOAT,
                                                   VkClearColorValue{{0.0f, 0.0f, 0.0f, 0.0f}});
    pipeline_ = std::make_unique<Pipeline>(*context_, hdrTarget_->format(),
                                            swapchain_->depthFormat(), historyBuffer_->format(),
                                            foliageHistoryBuffer_->format(), velocityTarget_->format());
    treeShadowMap_ = std::make_unique<TreeShadowMap>(*context_);
    pipeline_->updateTreeShadowDescriptor(treeShadowMap_->view(), treeShadowMap_->sampler());
    particlePass_ = std::make_unique<ParticlePass>(*context_, pipeline_->sceneSetLayout(), hdrTarget_->format(),
                                                   swapchain_->depthFormat(), WeaponEffects::kMaxParticles + 16);
    particlePass_->updateDepthDescriptor(swapchain_->depthImageView());
    hud_ = std::make_unique<HudRenderer>(*context_, swapchain_->imageFormat(),
                                          swapchain_->depthFormat());
    taaBlendPass_ = std::make_unique<TaaBlendPass>(*context_, taaHistory_->format(),
                                                    swapchain_->depthFormat());
    taaBlendPass_->updateSourceDescriptor(hdrTarget_->imageView(), hdrTarget_->sampler(),
                                          velocityTarget_->imageView(), velocityTarget_->sampler());
    tonemapPass_ = std::make_unique<TonemapPass>(*context_, swapchain_->imageFormat(),
                                                  swapchain_->depthFormat());
    tonemapPass_->updateVelocityDescriptor(velocityTarget_->imageView(), velocityTarget_->sampler());
    bloomPass_ = std::make_unique<BloomPass>(*context_, swapchain_->extent());
    tonemapPass_->updateGlowDescriptor(bloomPass_->imageView(), bloomPass_->sampler());
    // Per-frame-in-flight sets, written once here (and on resize), never
    // from drawFrame -- see TaaBlendPass's header comment. Frame i's blend
    // writes taaHistory_ slot i and reads slot 1-i (last frame's result);
    // tonemap then reads the freshly-written slot i.
    for (size_t i = 0; i < CommandContext::kFramesInFlight; ++i) {
        taaBlendPass_->updateHistoryDescriptor(i, taaHistory_->imageView(1 - i),
                                               taaHistory_->sampler());
        tonemapPass_->updateSourceDescriptor(i, taaHistory_->imageView(i), taaHistory_->sampler());
        bloomPass_->updateSourceDescriptor(i, taaHistory_->imageView(i), taaHistory_->sampler());
    }
    if (showTerrainMenu) {
        if (!selectTerrain(valleyTerrain, landform, terrainResolution, refinementPasses, matchEnabled, aiDifficulty)) return;
        // Time spent choosing settings is not loading time.
        loadingStart_ = std::chrono::steady_clock::now();
    }
    // Either the menu's MATCH MODE/DIFFICULTY choice (above) or, with no
    // menu, the CLI --match/--ai-difficulty flags passed straight through
    // from main.cpp -- exactly one assignment point each, so nothing can
    // silently overwrite the other (see matchEnabled_'s own comment for why
    // this used to be a footgun).
    matchEnabled_ = matchEnabled;
    aiDifficulty_ = aiDifficulty;
    std::cout << "World seed: " << worldSeed_ << '\n';
    using Stage = LoadingScreen::Stage;
    std::string summary = valleyTerrain ? "ADVANCED TERRAIN - " : "ORIGINAL TERRAIN - ";
    if (valleyTerrain) summary += std::string(MacroTerrain::landformName(landform)) + " - ";
    summary += "SEED " + std::to_string(worldSeed_) + (matchEnabled ? " - 1V1 MATCH" : " - FREEROAM");
    std::transform(summary.begin(), summary.end(), summary.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    loadingScreen_.start(valleyTerrain, summary);
    showLoading(Stage::Tanks, 0.0f, "BUILDING YOUR TANK");

    // Each frame-in-flight slot reads the OTHER slot's history image (last
    // frame's temporally-accumulated result); like the TLAS descriptor,
    // this only needs writing once since the image views are stable until
    // a resize recreates them.
    for (size_t i = 0; i < CommandContext::kFramesInFlight; ++i) {
        size_t readSlot = 1 - i;
        pipeline_->updateHistoryDescriptor(i, historyBuffer_->imageView(readSlot),
                                            historyBuffer_->sampler(),
                                            foliageHistoryBuffer_->imageView(readSlot),
                                            foliageHistoryBuffer_->sampler());
    }

    // Seeded (not std::random_device) so power-up type/dispersion under
    // --match stay reproducible for a fixed --seed, unlike this codebase's
    // purely-visual randomness elsewhere.
    powerUpRng_.seed(worldSeed_ ^ 0x501u);

    tank_ = std::make_unique<Tank>(*context_, *commands_,
                                    gameFile(originalTankModel ? "/assets/models/tank.x"
                                                               : "/assets/models/challenger2.obj"), animateTracks);
    showLoading(Stage::Tanks, 0.5f, "BUILDING THE OTHER TANK");
    // Same model/animation choice as the player -- only its camo scheme and
    // (until later roadmap items give it AI/turn-driven input) staying put
    // set it apart. See MatchState::CombatantId::Opponent.
    opponentTank_ = std::make_unique<Tank>(*context_, *commands_,
                                    gameFile(originalTankModel ? "/assets/models/tank.x"
                                                               : "/assets/models/challenger2.obj"), animateTracks);
    showLoading(Stage::Terrain, 0.0f, "SHAPING THE HILLS AND VALLEYS");
    TerrainGenerator::Settings terrainSettings;
    terrainSettings.seed = worldSeed_;
    if (valleyTerrain) terrainSettings = TerrainRuntime::recipe(worldSeed_, tank_->hullWidth(), tank_->hullLength(), landform, terrainResolution, refinementPasses, tank_->height());
    std::cout << "Terrain playable resolution: " << (1 + (terrainSettings.resolution - 1) * (1 << refinementPasses)) << '\n';
    std::cout << "Terrain erosion resolution: " << terrainSettings.resolution
              << "; refinement: " << (refinementPasses == 2 ? "4x" : refinementPasses == 1 ? "2x" : "off") << '\n';
    // Transient legacy-terrain playability result, only produced when
    // matchEnabled_ requests a second spawn (see the terrainBuild IIFE's
    // legacy branch below). Consumed a little further down in this same
    // function, in the water/no-water block -- everything the rest of the
    // run needs from it (spawns, footprint radius) is cached into member
    // fields there, so it never needs to be a class member itself.
    std::optional<TerrainPlayability::Result> legacyPlayability;
    // Loaded alongside the terrain and tree builds; uploaded once those finish.
    constexpr uint32_t kGroundTextureRes = GroundMaterials::kSize;
    auto groundMaterials = std::async(std::launch::async, GroundMaterials::loadAll,
                                      gameFile("/assets/ground"));
    auto terrainBuild = [&] {
        if (!valleyTerrain) {
            if (!matchEnabled) return TerrainGenerator::build(terrainSettings);
            // 1v1 match on legacy terrain needs a second spawn, which
            // legacy's one-shot heightmap build never validates for --
            // search seeds the same way the advanced path does below
            // (TerrainSelection::select), but against legacy's own bare
            // heightmap + flood water instead of combined water (see
            // TerrainSelection::selectLegacy). No std::async/progress
            // polling needed here, unlike the advanced branch: legacy
            // generation is ~700x faster than erosion, so even
            // kMaximumAttempts tries cost well under 100ms.
            TerrainPlayability::Settings legacyPlayabilitySettings;
            legacyPlayabilitySettings.hullWidth = tank_->hullWidth();
            legacyPlayabilitySettings.hullLength = tank_->hullLength();
            auto selected = TerrainSelection::selectLegacy(terrainSettings, legacyPlayabilitySettings,
                kWaterThreshold, kWaterMaxDepth, {terrainAttempts}, [&](const auto& attempt) {
                    std::cout << "Legacy terrain attempt " << attempt.index + 1 << "/" << terrainAttempts
                              << ", seed " << attempt.seed << ": " << TerrainPlayability::statusName(attempt.playability)
                              << (attempt.hasSecondarySpawn ? " (2nd spawn ok)" : "") << ", "
                              << attempt.generationMs << " ms\n";
                });
            if (selected.status != TerrainSelection::Status::Accepted || !selected.accepted || !selected.playability)
                throw std::runtime_error("legacy terrain selection could not find a second spawn in " +
                                         std::to_string(terrainAttempts) + " attempt(s); choose another --seed, "
                                         "increase --terrain-attempts (maximum 8), or turn off --match");
            worldSeed_ = selected.accepted->settings.seed;
            legacyPlayability = std::move(selected.playability);
            return std::move(*selected.accepted);
        }
        std::stop_source stop;
        std::atomic<uint32_t> completed{0};
        std::atomic<TerrainGenerator::BuildStep> step{TerrainGenerator::BuildStep::Landform};
        std::atomic<double> stepFraction{0};
        auto job = std::async(std::launch::async, [&] {
            return TerrainSelection::select(terrainSettings, {terrainAttempts}, [&](const auto& attempt) {
                std::cout << "Terrain attempt " << attempt.index + 1 << "/" << terrainAttempts
                          << ", seed " << attempt.seed << ": " << TerrainPlayability::statusName(attempt.playability)
                          << ", " << attempt.generationMs << " ms\n";
                completed.store(attempt.index + 1);
            }, stop.get_token(), [&](TerrainGenerator::BuildStep now, double fraction) {
                stepFraction.store(fraction);
                step.store(now);
            });
        });
        try {
            while (job.wait_for(std::chrono::milliseconds(50)) != std::future_status::ready) {
                // Where each step starts within the stage, from timed builds.
                struct Step { const char* detail; float start; };
                constexpr Step kSteps[] = {
                    {"SHAPING THE HILLS AND VALLEYS", 0.0f}, {"SIMULATING RAIN WEARING THE LAND AWAY", 0.01f},
                    {"EXPOSING CRAGS AND ADDING FINE DETAIL", 0.80f}, {"FILLING STREAMS AND LAKES", 0.83f},
                    {"WORKING OUT WHERE MUD ROCK AND GRASS LIE", 0.92f},
                    {"CHECKING BOTH TANKS CAN REACH EACH OTHER", 0.98f}};
                const auto now = step.load();
                float fraction = kSteps[static_cast<size_t>(now)].start;
                if (now == TerrainGenerator::BuildStep::Erosion)
                    fraction += 0.79f * static_cast<float>(stepFraction.load());
                std::string detail = kSteps[static_cast<size_t>(now)].detail;
                if (uint32_t rejected = completed.load())
                    detail = "MAP " + std::to_string(rejected + 1) + " OF " + std::to_string(terrainAttempts) + ": " + detail;
                showLoading(Stage::Terrain, fraction, detail);
                if (glfwWindowShouldClose(window_)) stop.request_stop();
            }
        } catch (...) {
            stop.request_stop(); // future joins before its referenced state leaves scope
            throw;
        }
        auto selected = job.get();
        glfwPollEvents();
        if (selected.status == TerrainSelection::Status::Cancelled || glfwWindowShouldClose(window_))
            throw std::runtime_error("terrain loading cancelled");
        if (!selected.accepted)
            throw std::runtime_error("terrain selection exhausted " + std::to_string(terrainAttempts) +
                                     " attempt(s); choose another --seed or increase --terrain-attempts (maximum 8)");
        worldSeed_ = selected.accepted->settings.seed;
        std::cout << "Terrain landform v" << MacroTerrain::kLandformVersion << ": requested "
                  << MacroTerrain::landformName(landform) << ", selected "
                  << MacroTerrain::landformName(MacroTerrain::resolveLandform(landform, worldSeed_)) << '\n';
        std::cout << "Terrain requested seed " << selected.requestedSeed << ", selected seed " << worldSeed_
                  << ", total selection " << selected.elapsedMs << " ms\n";
        return std::move(*selected.accepted);
    }();
    showLoading(Stage::Textures, 0.0f, "PAINTING CLOUDS AND CRATES");
    // The slowest pictures, painted while the rest goes on.
    constexpr uint32_t kCrateRes = 512;  // nail heads are nine texels across
    constexpr int kArmourWearRes = 1024, kMetalWearRes = 512;
    auto cratePainter = std::async(std::launch::async, [] { return CrateTextureGenerator::generate(kCrateRes); });
    auto armourPainter = std::async(std::launch::async, [] { return TankWearMaps::armour(kArmourWearRes); });
    auto metalPainter = std::async(std::launch::async, [] { return TankWearMaps::metal(kMetalWearRes); });

    constexpr uint32_t kTerrainControlRes = 512;
    std::vector<uint8_t> terrainControlPixels =
        generateTerrainControlPixels(kTerrainControlRes, /*worldSize=*/180.0f);
    terrainControlTexture_ = std::make_unique<Texture>(Texture::fromPixels(
        *context_, *commands_, kTerrainControlRes, kTerrainControlRes, terrainControlPixels,
        /*repeat=*/false));
    std::vector<uint8_t> trackPixels = TrackTextureGenerator::generate(128);
    trackTexture_ = std::make_unique<Texture>(
        Texture::fromPixels(*context_, *commands_, 128, 128, trackPixels, /*repeat=*/false));
    std::vector<uint8_t> cloudPixels = CloudTextureGenerator::generate(256);
    // The dome's UV projects onto a distant horizontal plane and can run
    // well outside [0,1] near the horizon, so this needs to tile.
    cloudTexture_ = std::make_unique<Texture>(
        Texture::fromPixels(*context_, *commands_, 256, 256, cloudPixels, /*repeat=*/true));
    pipeline_->updateEnvironmentDescriptor(*cloudTexture_);
    const CrateTextureGenerator::Maps crateMaps = cratePainter.get();
    crateSurfaceTexture_ = std::make_unique<Texture>(
        Texture::fromPixels(*context_, *commands_, kCrateRes, kCrateRes, crateMaps.surface, /*repeat=*/false));
    noSurfaceTexture_ = std::make_unique<Texture>(
        Texture::fromPixels(*context_, *commands_, 1, 1, SurfaceMap::kNone, /*repeat=*/false));
    // Mapped exactly once per cube face (see Mesh::cube's UV), not tiled,
    // so CLAMP rather than REPEAT. The wood is generated once and each
    // power-up's icon is stamped onto a copy, so every variant shares the
    // exact same boards -- only the stencil differs.
    for (PowerUpType type : kAllPowerUpTypes) {
        crateTextures_[static_cast<size_t>(type)] = std::make_unique<Texture>(Texture::fromPixels(
            *context_, *commands_, kCrateRes, kCrateRes, CrateTextureGenerator::stampIcon(crateMaps.colour, kCrateRes, type),
            /*repeat=*/false));
    }
    crateTextures_[kPlainCrateMaterial] = std::make_unique<Texture>(
        Texture::fromPixels(*context_, *commands_, kCrateRes, kCrateRes, crateMaps.colour, /*repeat=*/false));
    std::vector<uint8_t> whitePixel = {255, 255, 255, 255};
    whiteTexture_ = std::make_unique<Texture>(
        Texture::fromPixels(*context_, *commands_, 1, 1, whitePixel, /*repeat=*/false));
    // Tiles since the tank model's own UV layout isn't a single clean 0..1
    // island per part -- see CamoTextureGenerator.
    // 1024, up from 256: the whole tank shares this one atlas, so at 256 a
    // hull filling half the 1280-wide window got well under one texel per
    // pixel and its painted camo edges read as out-of-focus blobs. The
    // generator keeps the blotch pattern at its 256-texture scale (see
    // CamoTextureGenerator::kPatternSize), so this only crispens the edges.
    showLoading(Stage::Textures, 0.55f, "PAINTING CAMOUFLAGE");
    std::vector<uint8_t> camoPixels = CamoTextureGenerator::generate(1024);
    camoTexture_ = std::make_unique<Texture>(
        Texture::fromPixels(*context_, *commands_, 1024, 1024, camoPixels, /*repeat=*/true));
    // Desert/OPFOR-leaning rather than another green scheme, so the
    // opponent reads as distinctly "other" at range against this game's
    // green countryside (see PLAN.md's "Opponent tank" item).
    CamoTextureGenerator::Palette opponentPalette{
        /*darkGreen slot, repurposed*/ {0.28f, 0.12f, 0.07f},  // dark reddish-brown
        /*brown*/ {0.55f, 0.42f, 0.24f},                       // sand/tan
        /*tan*/ {0.70f, 0.62f, 0.42f},                         // pale khaki
        /*black*/ {0.05f, 0.04f, 0.03f},
    };
    std::vector<uint8_t> opponentCamoPixels = CamoTextureGenerator::generate(1024, opponentPalette);
    opponentCamoTexture_ = std::make_unique<Texture>(
        Texture::fromPixels(*context_, *commands_, 1024, 1024, opponentCamoPixels, /*repeat=*/true));
    armourWearTexture_ = std::make_unique<Texture>(Texture::fromPixels(
        *context_, *commands_, kArmourWearRes, kArmourWearRes, armourPainter.get(), /*repeat=*/true));
    metalWearTexture_ = std::make_unique<Texture>(Texture::fromPixels(
        *context_, *commands_, kMetalWearRes, kMetalWearRes, metalPainter.get(), /*repeat=*/true));
    std::vector<uint8_t> metalPixels = MetalTextureGenerator::generate(128);
    metalTexture_ = std::make_unique<Texture>(
        Texture::fromPixels(*context_, *commands_, 128, 128, metalPixels, /*repeat=*/true));
    // Both boundary textures tile along the perimeter's length (see
    // BoundaryGenerator's UVs), so repeat=true.
    std::vector<uint8_t> boundaryLinePixels = BoundaryTextureGenerator::generateGroundLine(128);
    boundaryLineTexture_ = std::make_unique<Texture>(
        Texture::fromPixels(*context_, *commands_, 128, 128, boundaryLinePixels, /*repeat=*/true));
    std::vector<uint8_t> boundaryWallPixels = BoundaryTextureGenerator::generateWall(128);
    // repeatV=false: unlike the ground line, this texture's v axis is a
    // single opaque-to-transparent gradient (base to top), not a tiling
    // pattern. REPEAT on v let bilinear/mip sampling near the top edge wrap
    // around and blend in the bright, opaque base-of-wall texels, showing up
    // as a thin bright line along the top of the wall.
    boundaryWallTexture_ = std::make_unique<Texture>(Texture::fromPixels(
        *context_, *commands_, 128, 128, boundaryWallPixels, /*repeat=*/true, /*repeatV=*/false));
    trackMaterialSet_ = pipeline_->allocateMaterialDescriptorSet(*trackTexture_, noSurfaceTexture_.get());
    cloudMaterialSet_ = pipeline_->allocateMaterialDescriptorSet(*cloudTexture_);
    // Bark and leaf material sets are allocated per mesh variant instead,
    // alongside their textures -- see the tree mesh construction loop below
    // (barkMaterialSets_/leafMaterialSets_).
    for (size_t i = 0; i < crateTextures_.size(); ++i) {
        const Texture& crate = *crateTextures_[i];
        crateMaterialSets_[i] = pipeline_->allocateMaterialDescriptorSet(crate, crateSurfaceTexture_.get());
    }
    whiteMaterialSet_ = pipeline_->allocateMaterialDescriptorSet(*whiteTexture_, noSurfaceTexture_.get());
    camoMaterialSet_ = pipeline_->allocateMaterialDescriptorSet(*camoTexture_, armourWearTexture_.get());
    opponentCamoMaterialSet_ = pipeline_->allocateMaterialDescriptorSet(*opponentCamoTexture_, armourWearTexture_.get());
    metalMaterialSet_ = pipeline_->allocateMaterialDescriptorSet(*metalTexture_, metalWearTexture_.get());
    boundaryLineMaterialSet_ = pipeline_->allocateMaterialDescriptorSet(*boundaryLineTexture_, noSurfaceTexture_.get());
    boundaryWallMaterialSet_ = pipeline_->allocateMaterialDescriptorSet(*boundaryWallTexture_, noSurfaceTexture_.get());
    showLoading(Stage::Land, 0.0f, "LAYING OUT THE LAND");

    auto terrainStats = terrainBuild.statistics;
    const TerrainGenerator::Settings builtTerrain = terrainBuild.settings;  // seed may differ from the request
    auto terrainUploadStart = std::chrono::steady_clock::now();
    terrain_ = std::make_unique<Terrain>(*context_, *commands_, std::move(terrainBuild));
    double terrainUploadMs = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - terrainUploadStart).count();
    std::cout << "Terrain " << TerrainGenerator::presetName(terrainSettings.preset)
              << " v" << terrainSettings.version << ": generation " << terrainStats.totalMs
              << " ms, upload/BLAS " << terrainUploadMs << " ms\n";
    showLoading(Stage::Land, 0.2f, "ADDING WATER AND DISTANT HILLS");
    if (const auto& water = terrain_->state().water) {
        waterMesh_ = WaterGenerator::buildMesh(*context_, *commands_, water->mesh());
        // choosePairedSpawns randomizes both spawns within the certified
        // component (at least half the map width apart) instead of always
        // reusing analyze()'s single deterministic centroid-nearest
        // candidate and secondarySpawn()'s route-far-end candidate --
        // still guaranteed connected, dry and flat-enough, and still
        // protected from scenery by the existing Reservation (seeded from
        // every route cell, which covers the whole certified component's
        // connectivity, not just the original two spawn cells).
        auto [spawn, opponentSpawn] = choosePairedSpawns(*terrain_->state().navigation, terrain_->state().ground);
        spawnXZ_ = {spawn.position.x, spawn.position.z};
        playerSpawnPosition_ = spawn.position;
        playerSpawnForward_ = spawn.forward;
        tank_->placeAt(spawn.position, spawn.forward, *terrain_);
        float spawnSeparation = glm::length(glm::vec2(spawn.position.x, spawn.position.z) -
                                             glm::vec2(opponentSpawn.position.x, opponentSpawn.position.z));
        std::cout << "Terrain spawn: " << spawn.position.x << ", " << spawn.position.y << ", " << spawn.position.z
                  << "; spawns " << spawnSeparation << " m apart\n";
        opponentSpawnXZ_ = {opponentSpawn.position.x, opponentSpawn.position.z};
        opponentSpawnPosition_ = opponentSpawn.position;
        opponentSpawnForward_ = opponentSpawn.forward;
        opponentTank_->placeAt(opponentSpawn.position, opponentSpawn.forward, *terrain_);
        opponentFootprintRadius_ = float(terrain_->state().navigation->footprintRadius);
        hasOpponent_ = true;
        std::cout << "Opponent spawn: " << opponentSpawn.position.x << ", " << opponentSpawn.position.y << ", "
                  << opponentSpawn.position.z << "\n";
    } else {
        legacyWaterField_ = WaterGenerator::computeFloodField(*terrain_, kWaterThreshold, kWaterMaxDepth);
        waterMesh_ = WaterGenerator::buildMesh(*context_, *commands_, *terrain_, legacyWaterField_);
        if (matchEnabled) {
            if (!legacyPlayability) throw std::logic_error("match mode requires a resolved legacy spawn search");
            auto [spawn, opponentSpawn] = choosePairedSpawns(*legacyPlayability, terrain_->state().ground);
            spawnXZ_ = {spawn.position.x, spawn.position.z};
            playerSpawnPosition_ = spawn.position;
            playerSpawnForward_ = spawn.forward;
            tank_->placeAt(spawn.position, spawn.forward, *terrain_);
            float spawnSeparation = glm::length(glm::vec2(spawn.position.x, spawn.position.z) -
                                                 glm::vec2(opponentSpawn.position.x, opponentSpawn.position.z));
            std::cout << "Legacy terrain spawn: " << spawn.position.x << ", " << spawn.position.y << ", "
                      << spawn.position.z << "; spawns " << spawnSeparation << " m apart\n";
            opponentSpawnXZ_ = {opponentSpawn.position.x, opponentSpawn.position.z};
            opponentSpawnPosition_ = opponentSpawn.position;
            opponentSpawnForward_ = opponentSpawn.forward;
            opponentTank_->placeAt(opponentSpawn.position, opponentSpawn.forward, *terrain_);
            opponentFootprintRadius_ = float(legacyPlayability->footprintRadius);
            hasOpponent_ = true;
            std::cout << "Legacy opponent spawn: " << opponentSpawn.position.x << ", " << opponentSpawn.position.y
                      << ", " << opponentSpawn.position.z << "\n";
        }
    }
    float deepestWater = -1.0f;
    const auto& heightmap = terrain_->heightmap();
    for (int z = 1; z < heightmap.resolution - 1; ++z) {
        for (int x = 1; x < heightmap.resolution - 1; ++x) {
            float wx = (static_cast<float>(x) / (heightmap.resolution - 1) - 0.5f) * heightmap.worldSize;
            float wz = (static_cast<float>(z) / (heightmap.resolution - 1) - 0.5f) * heightmap.worldSize;
            if (std::abs(wx) > 65.0f || std::abs(wz) > 65.0f) continue;
            float level;
            if (const auto& water = terrain_->state().water) {
                auto sample = water->sampleAt(wx, wz);
                if (!sample) continue;
                level = sample->height;
            } else {
                size_t index = static_cast<size_t>(z) * heightmap.resolution + x;
                if (!legacyWaterField_.submerged[index]) continue;
                level = legacyWaterField_.waterLevel[index];
            }
            float depth = level - terrain_->heightAt(wx, wz);
            if (depth > deepestWater) {
                deepestWater = depth;
                waterReferenceTarget_ = {wx, level, wz};
            }
        }
    }
    if (referenceView_ == "water" && deepestWater < 0.0f)
        throw std::runtime_error("reference seed has no interior water; choose another --seed");
    // Drawn only: deliberately not in the ray-traced scene, collision or water.
    auto surroundStart = std::chrono::steady_clock::now();
    auto surround = TerrainSurround::build(terrain_->state().ground, builtTerrain.seed,
        builtTerrain.preset == TerrainGenerator::Preset::Legacy ? nullptr : &builtTerrain.macro,
        [this](float x, float z) { return waterLevelAt(x, z); });
    // Tells the ground shader where the fields lie (see fields.glsl).
    for (auto& vertex : surround.ground.vertices) vertex.uv.y = Countryside::layoutOffset(builtTerrain.seed);
    surroundMesh_ = std::make_unique<Mesh>(Terrain::uploadMesh(*context_, *commands_, surround.ground));
    surroundWaterMesh_ = WaterGenerator::buildMesh(*context_, *commands_, surround.water);
    auto countrysideStart = std::chrono::steady_clock::now();
    auto countryside = Countryside::build(surround, terrain_->worldSize() * 0.5f, builtTerrain.seed, kSunlight);
    countrysideMesh_ = std::make_unique<Mesh>(*context_, *commands_, countryside.mesh.vertices, countryside.mesh.indices);
    countrysideChunks_ = std::move(countryside.chunks);
    countrysideFarms_ = countryside.farms;
    hedgeJoins_ = std::move(countryside.joins);
    countrysideVillage_ = countryside.village;
    countrysideShade_ = std::make_unique<Texture>(Texture::fromPixels(
        *context_, *commands_, Countryside::kShadeSide, Countryside::kShadeSide, countryside.shade, /*repeat=*/false));
    pipeline_->updateCountrysideDescriptor(*countrysideShade_);
    std::cout << "Countryside: " << countryside.trees << " trees, " << countryside.hedge << " m of hedge, "
              << countryside.farms.size() << " farms, " << (countryside.village ? "a village, " : "no village, ")
              << countryside.mesh.indices.size() / 3 << " triangles, "
              << std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - countrysideStart).count()
              << " ms\n";
    std::cout << "Terrain surround: " << std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - surroundStart).count() << " ms\n";
    // The boundary sits kBoundaryInsetFraction of the terrain's total width
    // in from its actual edge, forming a smaller square play area.
    boundaryHalfExtent_ = terrain_->worldSize() * (0.5f - kBoundaryInsetFraction);
    boundaryLineMesh_ =
        BoundaryGenerator::buildLineMesh(*context_, *commands_, *terrain_, boundaryHalfExtent_);
    boundaryWallMesh_ = BoundaryGenerator::buildWallMesh(*context_, *commands_, *terrain_,
                                                          boundaryHalfExtent_, kBoundaryWallHeight);
    showLoading(Stage::Land, 0.5f, "CARVING ROCKS AND BOULDERS");
    // Near-white so the crate texture's own wood color/detail shows through
    // unmodified (same reasoning as the bark/leaf/rock tints).
    boxMesh_ = std::make_unique<Mesh>(Mesh::cube(*context_, *commands_, glm::vec3(1.0f)));
    // Muted brass/gunmetal, not the old placeholder cube's bright yellow --
    // reads as an actual metal shell casing under the specularStrength this
    // gets in the draw loop below.
    shellMesh_ =
        std::make_unique<Mesh>(Mesh::shell(*context_, *commands_, glm::vec3(0.58f, 0.52f, 0.4f)));
    // Explosion debris: irregular shard fragments (see Mesh::shard) --
    // normally lit, so they tumble through the scene's light/shadow like
    // real debris. Palettes are crate wood: painted/weathered exterior
    // facets with paler raw-wood fracture facets, plus one charred variant.
    // Elongated z-major proportions read as splinters rather than lumps.
    struct ShardPalette {
        glm::vec3 exterior, fracture, proportions;
    };
    const ShardPalette shardPalettes[] = {
        {{0.30f, 0.21f, 0.12f}, {0.58f, 0.45f, 0.28f}, {0.45f, 0.35f, 1.0f}},
        {{0.26f, 0.18f, 0.10f}, {0.52f, 0.40f, 0.24f}, {0.60f, 0.30f, 1.0f}},
        {{0.07f, 0.06f, 0.05f}, {0.38f, 0.27f, 0.15f}, {0.50f, 0.45f, 1.0f}},  // charred
        {{0.33f, 0.24f, 0.13f}, {0.60f, 0.48f, 0.30f}, {0.35f, 0.30f, 1.0f}},
        // Clods of earth, one with turf still on it.
        {{0.15f, 0.105f, 0.065f}, {0.20f, 0.145f, 0.09f}, {0.8f, 0.65f, 1.0f}},
        {{0.12f, 0.085f, 0.05f}, {0.17f, 0.12f, 0.075f}, {1.0f, 0.7f, 0.9f}},
        {{0.14f, 0.10f, 0.06f}, {0.10f, 0.17f, 0.04f}, {0.9f, 0.5f, 1.0f}},
    };
    for (size_t i = 0; i < sizeof(shardPalettes) / sizeof(shardPalettes[0]); ++i) {
        debrisChunkMeshes_.push_back(std::make_unique<Mesh>(
            Mesh::shard(*context_, *commands_, shardPalettes[i].exterior,
                        shardPalettes[i].fracture, static_cast<uint32_t>(i) * 31u + 7u,
                        shardPalettes[i].proportions)));
    }
    for (PowerUpType type : kAllPowerUpTypes) {
        std::vector<Vertex> vertices;
        std::vector<uint32_t> indices;
        PowerUpShape::append(type, vertices, indices);
        powerUpMeshes_.push_back(std::make_unique<Mesh>(*context_, *commands_, vertices, indices));
    }
    for (int row = 0; row < CrateCollapse::kRows; ++row)
        plankMeshes_.push_back(std::make_unique<Mesh>(Mesh::plank(*context_, *commands_, row, CrateCollapse::kRows, CrateCollapse::kThickness)));
    // White so the track texture's own baked-in brown color shows through
    // unmodified (same reasoning as terrain's kTerrainColor).
    trackMarkMesh_ = std::make_unique<Mesh>(Mesh::quad(*context_, *commands_, glm::vec3(1.0f)));
    // A pool of boulder shapes (see RockGeometry), reused by many instances:
    // worn boulders, then sharper scree. spawnRocks picks the half per cluster
    // from the generated material fields -- worn stone near deposition, fresh
    // scree on eroded scars. Legacy terrain only uses the worn half.
    for (int i = 0; i < RockGeometry::kVariants; ++i) {
        auto upload = [&](int lod, float inset = 1.0f) {
            const Mesh::Geometry mesh = RockGeometry::boulder(i, lod, inset);
            return std::make_unique<Mesh>(*context_, *commands_, mesh.vertices, mesh.indices,
                                          RockGeometry::inscribedRadius(mesh));
        };
        rockMeshes_.push_back(upload(0));
        mediumRockMeshes_.push_back(upload(1));
        farRockMeshes_.push_back(upload(2));
        smallRockMeshes_.push_back(upload(RockGeometry::kStoneLod));
        rockProxyMeshes_.push_back(upload(RockGeometry::kProxyLod, 0.86f));
    }
    // Pine, ash and oak each have two full summer crown variants. Generate
    // each skeleton once so bark, foliage and every LOD share its layout.
    constexpr int kTreeVariantCount = 6;
    constexpr uint32_t kBarkRes = 256;
    const glm::vec3 barkTint(0.95f, 0.92f, 0.88f);
    const glm::vec3 leafTint(0.92f, 1.0f, 0.88f);
    auto showTrees = [&](int grown) {
        constexpr const char* kSpecies[] = {"PINES", "ASH TREES", "OAKS"};
        showLoading(Stage::Trees, static_cast<float>(grown) / kTreeVariantCount,
                    std::string("GROWING ") + kSpecies[std::min(grown, kTreeVariantCount - 1) / 2] + " - TREE " +
                        std::to_string(std::min(grown + 1, kTreeVariantCount)) + " OF " + std::to_string(kTreeVariantCount));
    };
    showTrees(0);
    struct TreeGeometry {
        BarkTextureGenerator::Maps barkMaps;
        std::array<Mesh::Geometry,3> bark;
        Mesh::FoliageGeometry foliage;
        Mesh::Geometry proxy, distantBark;
        // Ray-traced canopy occluder: the whole crown voxelised at the
        // middle raster voxel size, without bark (the bark BLAS covers the
        // trunk separately). Unlike the per-spray octahedron proxies this
        // has the crown's real silhouette -- see the BLAS build site below.
        Mesh::Geometry leafShadow;
        std::array<Mesh::Geometry,2> reflections;
    };
    std::array<std::future<TreeGeometry>, kTreeVariantCount> treeJobs;
    // Bound both CPU contention and completed geometry waiting for upload.
    // Workers own only CPU arrays: command pools, queues and descriptors
    // remain on this thread. Futures join workers if loading throws.
    unsigned cores = std::thread::hardware_concurrency();
    int workers = static_cast<int>(std::clamp(cores > 1 ? cores - 1 : 1u, 1u, 3u));
    auto launchTree = [barkTint, leafTint](int i) {
        return std::async(std::launch::async, [i, barkTint, leafTint] {
            auto species = static_cast<TreeGenerator::Species>(i / 2);
            auto tree = TreeGenerator::generate(static_cast<uint32_t>(i) + 1, species,
                                                i % 2 == 0 ? .88f : 1.0f);
            TreeGeometry geometry;
            geometry.barkMaps = BarkTextureGenerator::generate(kBarkRes, species, uint32_t(i) * 131u + 1u);
            for (int lod = 0; lod < 3; ++lod) {
                geometry.bark[lod] = Mesh::treeBarkGeometry(barkTint, tree, lod);
            }
            geometry.foliage = Mesh::treeFoliageGeometry(leafTint, tree);
            geometry.proxy = Mesh::treeLeafGeometry(leafTint, tree, 3);
            geometry.leafShadow = Mesh::treeLeafGeometry(leafTint, tree, 1);
            geometry.distantBark = Mesh::treeDistantBarkGeometry(barkTint,tree);
            // Whole-crown meshes for reflection rays only. Merge the canopy
            // across bough boundaries and keep the original near ray proxy.
            for (int lod=0; lod<2; ++lod) {
                auto& mesh = geometry.reflections[lod];
                mesh = Mesh::treeDistantLeafGeometry(leafTint,tree,lod == 0
                    ? FoliageLod::kMiddleVoxelSize : FoliageLod::kFarVoxelSize);
                const auto& bark = lod == 0 ? geometry.bark[2] : geometry.distantBark;
                uint32_t base = static_cast<uint32_t>(mesh.vertices.size());
                for (uint32_t index : bark.indices) mesh.indices.push_back(base+index);
                mesh.vertices.insert(mesh.vertices.end(),bark.vertices.begin(),bark.vertices.end());
            }
            return geometry;
        });
    };
    for (int i = 0; i < workers; ++i) treeJobs[i] = launchTree(i);
    for (int i = 0; i < kTreeVariantCount; ++i) {
        auto species = static_cast<TreeGenerator::Species>(i / 2);
        BarkTextureGenerator::Maps barkMaps;
        while (treeJobs[i].wait_for(std::chrono::milliseconds(20)) != std::future_status::ready)
            showTrees(i);
        {
            auto geometry = treeJobs[i].get();
            barkMaps = std::move(geometry.barkMaps);
            glm::vec3 lower(std::numeric_limits<float>::max());
            glm::vec3 upper(std::numeric_limits<float>::lowest());
            auto expandBounds = [&](const Mesh::Geometry& mesh) {
                for (const auto& vertex : mesh.vertices) {
                    lower = glm::min(lower,vertex.position);
                    upper = glm::max(upper,vertex.position);
                }
            };
            for (const auto& bark : geometry.bark) expandBounds(bark);
            // Preserve the original shadow bounds; the larger far voxels
            // belong only to the visible tree representation.
            for (const auto& bough : geometry.foliage.groups)
                for (int lod=0; lod<3; ++lod) {
                    const auto& range = lod == 2 ? bough.shadowFar
                        : lod == 1 ? bough.shadowMedium : bough.levels[0];
                    for (uint32_t j=0; j<range.indexCount; ++j) {
                        const auto& v = geometry.foliage.mesh.vertices[
                            geometry.foliage.mesh.indices[range.firstIndex+j]];
                        lower = glm::min(lower,v.position);
                        upper = glm::max(upper,v.position);
                    }
                }
            treeShadowBounds_.emplace_back((lower+upper)*.5f,glm::length(upper-lower)*.5f);
            auto upload = [&](const Mesh::Geometry& mesh) {
                return std::make_unique<Mesh>(*context_, *commands_, mesh.vertices, mesh.indices);
            };
            treeBarkMeshes_.push_back(upload(geometry.bark[0]));
            mediumTreeBarkMeshes_.push_back(upload(geometry.bark[1]));
            farTreeBarkMeshes_.push_back(upload(geometry.bark[2]));
            distantTreeBarkMeshes_.push_back(upload(geometry.distantBark));
            treeFoliageMeshes_.push_back(upload(geometry.foliage.mesh));
            treeFoliageMeshes_.back()->uploadPositions(*context_, *commands_, geometry.foliage.mesh.vertices);
            float& foot = treeFootRadii_.emplace_back(0.0f);
            for (const auto* mesh : {&geometry.bark[2], &geometry.leafShadow})
                for (const auto& vertex : mesh->vertices)
                    if (vertex.position.y < 1.2f) foot = std::max(foot, glm::length(glm::vec2(vertex.position.x, vertex.position.z)));
            LeafVolume& leaves = leafVolumes_.emplace_back();
            for (const auto& bough : geometry.foliage.groups) {
                const auto& near = bough.levels[0];
                const auto& mesh = geometry.foliage.mesh;
                for (uint32_t j = near.firstIndex; j + 2 < near.firstIndex + near.indexCount; j += 3)
                    leaves.addTriangle(mesh.vertices[mesh.indices[j]].position, mesh.vertices[mesh.indices[j + 1]].position,
                                       mesh.vertices[mesh.indices[j + 2]].position);
            }
            treeFoliageGroups_.push_back(std::move(geometry.foliage.groups));
            treeLeafProxyMeshes_.push_back(upload(geometry.proxy));
            treeLeafShadowMeshes_.push_back(upload(geometry.leafShadow));
            for (int lod=0; lod<2; ++lod)
                treeReflectionMeshes_[lod].push_back(upload(geometry.reflections[lod]));
        }
        if (i + workers < kTreeVariantCount) treeJobs[i + workers] = launchTree(i + workers);

        for (const auto* pixels : {&barkMaps.colour, &barkMaps.surface})
            barkTextures_.push_back(std::make_unique<Texture>(
                Texture::fromPixels(*context_, *commands_, kBarkRes, kBarkRes, *pixels, /*repeat=*/true)));
        barkMaterialSets_.push_back(pipeline_->allocateMaterialDescriptorSet(
            *barkTextures_[barkTextures_.size() - 2], barkTextures_.back().get()));

        uint32_t leafPalette = species == TreeGenerator::Species::Pine ? 2u : 0u;
        std::vector<uint8_t> leafPixels = LeafTextureGenerator::generate(128, i * 4u + leafPalette);
        leafTextures_.push_back(std::make_unique<Texture>(
            Texture::fromPixels(*context_, *commands_, 128, 128, leafPixels, /*repeat=*/true)));
        leafMaterialSets_.push_back(pipeline_->allocateMaterialDescriptorSet(*leafTextures_.back()));
        if (i + 1 < kTreeVariantCount) showTrees(i + 1);
    }
    for (int lod = 0; lod < PlantGeometry::kLodCount; ++lod) {
        auto upload = [&](const Mesh::Geometry& mesh) {
            return std::make_unique<Mesh>(*context_, *commands_, mesh.vertices, mesh.indices);
        };
        for (int i = 0; i < PlantGeometry::kShrubVariants; ++i)
            shrubMeshes_.push_back(upload(PlantGeometry::shrub(i, lod)));
        for (int i = 0; i < PlantGeometry::kReedVariants; ++i)
            reedMeshes_.push_back(upload(PlantGeometry::reeds(i, lod)));
        for (int i = 0; i < PlantGeometry::kWeedVariants; ++i)
            weedMeshes_.push_back(upload(PlantGeometry::weed(i, lod)));
    }
    for (int lod = 0; lod < PlantGeometry::kHedgeLodCount; ++lod)
        for (int i = 0; i < PlantGeometry::kHedgeVariants; ++i) {
            const Mesh::Geometry mesh = PlantGeometry::hedge(i, lod);
            hedgeMeshes_.push_back(std::make_unique<Mesh>(*context_, *commands_, mesh.vertices, mesh.indices));
        }
    // Geometry supplies sky directions; basic.frag shares the cloud lookup
    // and palette with water reflections, independently of the mesh UVs.
    cloudDomeMesh_ =
        std::make_unique<Mesh>(Mesh::dome(*context_, *commands_, glm::vec3(1.0f), 0.25f));
    // Turf, meadow, mud, soil, gravel and rock, blended per pixel by basic.frag.
    showLoading(Stage::Ground, 0.0f, "LOADING TURF MUD GRAVEL AND ROCK");
    auto groundMaps = groundMaterials.get();
    GroundMaterials::tint(groundMaps[GroundMaterials::Turf],
                                  GroundMaterials::turfTint(worldSeed_));
    std::vector<const std::vector<uint8_t>*> groundColour, groundSurface;
    for (const auto& maps : groundMaps) {
        groundColour.push_back(&maps.colour);
        groundSurface.push_back(&maps.surface);
    }
    groundColourTexture_ = std::make_unique<Texture>(Texture::arrayFromPixels(
        *context_, *commands_, kGroundTextureRes, kGroundTextureRes, groundColour, /*srgb=*/true));
    groundSurfaceTexture_ = std::make_unique<Texture>(Texture::arrayFromPixels(
        *context_, *commands_, kGroundTextureRes, kGroundTextureRes, groundSurface, /*srgb=*/false));
    pipeline_->updateGroundDescriptor(*groundColourTexture_, *groundSurfaceTexture_);

    showLoading(Stage::Ground, 0.45f, "PLACING TREES ROCKS AND CRATES");
    auto placementStart = std::chrono::steady_clock::now();
    spawnBoxes();
    spawnTrees();
    buildGroundFields();
    spawnRocks();
    spawnShrubs();
    spawnSmallRocks();
    buildCrags();
    buildSolidReach();
    spawnReeds();
    plantHedges();  // after the rest, so that they give way to it
    spawnWeeds();
    showLoading(Stage::Ground, 0.6f, "SOWING GRASS");
    grassField_ = std::make_unique<GrassField>(*context_, *commands_, *terrain_,
                                               [this](float x, float z) { return isUnderwater(x, z); });
    pipeline_->updateGrassDescriptor(grassField_->heights(), grassField_->pressed());

    // Static collision circles for the tank's own movement (see
    // Tank::update) -- trees/rocks never move, so this is built once
    // rather than every frame. Each proxy is deliberately kept within the
    // visible ground-level shape so the hull cannot catch on empty space.
    for (const auto& tree : trees_) {
        // Only the trunk is solid at hull height. Branches and foliage must
        // not widen the collision shape beyond the visible base.
        constexpr float kTreeTrunkRadius = 0.17f;
        obstacles_.push_back(
            {glm::vec2(tree.position.x, tree.position.z), kTreeTrunkRadius * tree.scale});
    }
    for (const auto& rock : rocks_) {
        const Mesh& mesh = *rockMeshes_.at(static_cast<size_t>(rock.meshVariant));
        // Pull inward from the projected convex outline to account for
        // authored chips and the portion sunk into the terrain.
        constexpr float kRockCollisionInset = 0.82f;
        obstacles_.push_back({glm::vec2(rock.position.x, rock.position.z),
                              mesh.horizontalInscribedRadius() * kRockCollisionInset * rock.scale});
    }
    if (terrain_->state().reservation) {
        auto allObstacles = obstacles_;
        // Boxes use separate destructive AABB contact during play. Include a
        // circle enclosing the tilted visual cube for the startup certificate.
        for (const auto& box : boxes_)
            allObstacles.push_back({{box.position.x, box.position.z}, box.size * 0.866026f});
        double area = terrain_->state().verifyObstacles(allObstacles);
        std::cout << "Scenery route verified: " << area << " m2 connected; " << trees_.size() << " trees\n";
    }
    std::cout << "Scenery placement/verification: " << std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - placementStart).count() << " ms\n";
    showLoading(Stage::Lighting, 0.0f, "PREPARING LIGHT AND SHADOWS");
    buildAccelerationStructures();
    loadingScreen_.finish(std::chrono::duration<double>(std::chrono::steady_clock::now() - loadingStart_).count());
    presentOverlay([&] { loadingScreen_.draw(*hud_, {swapchain_->extent().width, swapchain_->extent().height}); });
    input_ = std::make_unique<InputManager>(window_);
    lastFrameTime_ = glfwGetTime();
    std::cout << "Loading complete: " << std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - loadingStart_).count() << " ms\n";
}

// Presents a loading bar or menu overlay, via a fully
// synchronous acquire/submit/present using frame-in-flight slot 0 -- called
// only during construction, before mainLoop's own drawFrame ever runs, so
// there's no frame pacing to preserve and no risk of racing normal
// rendering. context_/swapchain_/commands_/hud_ are all built before the
// first call site (see the constructor above); everything after them
// (terrain, water, tank model, tree/rock meshes, acceleration
// structures) can take several seconds, during which the window would
// otherwise show undefined content and read as hung to the window manager.
void Application::showLoading(LoadingScreen::Stage stage, float fraction, std::string_view detail) {
    double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - loadingStart_).count();
    if (!loadingScreen_.update(stage, fraction, detail, seconds)) {
        glfwPollEvents();  // keep the window responsive between redraws
        return;
    }
    presentOverlay([&] { loadingScreen_.draw(*hud_, {swapchain_->extent().width, swapchain_->extent().height}); });
}

void Application::presentOverlay(const std::function<void()>& draw) {
    auto& frame = commands_->frame(0);
    VK_CHECK(vkWaitForFences(context_->device(), 1, &frame.inFlight, VK_TRUE, UINT64_MAX));

    // Pump the event queue so the OS doesn't consider the window
    // unresponsive across a multi-second loading step; this is the only
    // reason to poll here, so ignore anything but a close request. If the
    // acquire below turns out stale (a resize mid-load), just skip this
    // update rather than trying to recreate swapchain-dependent resources
    // in the middle of construction.
    glfwPollEvents();

    uint32_t imageIndex = 0;
    VkResult acquireResult =
        vkAcquireNextImageKHR(context_->device(), swapchain_->handle(), 50'000'000,
                               frame.imageAvailable, VK_NULL_HANDLE, &imageIndex);
    if (acquireResult != VK_SUCCESS && acquireResult != VK_SUBOPTIMAL_KHR) return;

    VK_CHECK(vkResetFences(context_->device(), 1, &frame.inFlight));
    VK_CHECK(vkResetCommandBuffer(frame.commandBuffer, 0));

    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    VK_CHECK(vkBeginCommandBuffer(frame.commandBuffer, &beginInfo));

    VkImage colorImage = swapchain_->image(imageIndex);
    VkImageMemoryBarrier2 toAttachment =
        imageBarrier(colorImage, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                    VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, 0,
                    VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                    VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    VkDependencyInfo toAttachmentDep{};
    toAttachmentDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    toAttachmentDep.imageMemoryBarrierCount = 1;
    toAttachmentDep.pImageMemoryBarriers = &toAttachment;
    vkCmdPipelineBarrier2(frame.commandBuffer, &toAttachmentDep);

    VkExtent2D extent = swapchain_->extent();
    VkRenderingAttachmentInfo colorAttachment{};
    colorAttachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    colorAttachment.imageView = swapchain_->imageView(imageIndex);
    colorAttachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    colorAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    colorAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    colorAttachment.clearValue.color = {{0.05f, 0.05f, 0.06f, 1.0f}};

    VkRenderingInfo renderingInfo{};
    renderingInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    renderingInfo.renderArea = {{0, 0}, extent};
    renderingInfo.layerCount = 1;
    renderingInfo.colorAttachmentCount = 1;
    renderingInfo.pColorAttachments = &colorAttachment;
    vkCmdBeginRendering(frame.commandBuffer, &renderingInfo);

    // Same Y-flip as the main scene viewport (see drawFrame), so the bar's
    // NDC coordinates follow the same up/down convention as the rest of the
    // HUD and menu overlays.
    VkViewport viewport{};
    viewport.x = 0.0f;
    viewport.y = static_cast<float>(extent.height);
    viewport.width = static_cast<float>(extent.width);
    viewport.height = -static_cast<float>(extent.height);
    viewport.minDepth = 0.0f;
    viewport.maxDepth = 1.0f;
    vkCmdSetViewport(frame.commandBuffer, 0, 1, &viewport);
    VkRect2D scissor{{0, 0}, extent};
    vkCmdSetScissor(frame.commandBuffer, 0, 1, &scissor);

    hud_->begin();
    draw();
    hud_->render(frame.commandBuffer, 0);

    vkCmdEndRendering(frame.commandBuffer);

    VkImageMemoryBarrier2 toPresent = imageBarrier(
        colorImage, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, 0);
    VkDependencyInfo toPresentDep{};
    toPresentDep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    toPresentDep.imageMemoryBarrierCount = 1;
    toPresentDep.pImageMemoryBarriers = &toPresent;
    vkCmdPipelineBarrier2(frame.commandBuffer, &toPresentDep);

    VK_CHECK(vkEndCommandBuffer(frame.commandBuffer));

    VkSemaphoreSubmitInfo waitSemaphoreInfo{};
    waitSemaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
    waitSemaphoreInfo.semaphore = frame.imageAvailable;
    waitSemaphoreInfo.stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;

    VkSemaphore renderFinished = swapchain_->renderFinishedSemaphore(imageIndex);
    VkSemaphoreSubmitInfo signalSemaphoreInfo{};
    signalSemaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
    signalSemaphoreInfo.semaphore = renderFinished;
    // ALL_COMMANDS, not just colour output: the signal must also cover the
    // present layout transition recorded at the very end of the buffer.
    signalSemaphoreInfo.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;

    VkCommandBufferSubmitInfo cmdBufferInfo{};
    cmdBufferInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
    cmdBufferInfo.commandBuffer = frame.commandBuffer;

    VkSubmitInfo2 submitInfo{};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
    submitInfo.waitSemaphoreInfoCount = 1;
    submitInfo.pWaitSemaphoreInfos = &waitSemaphoreInfo;
    submitInfo.commandBufferInfoCount = 1;
    submitInfo.pCommandBufferInfos = &cmdBufferInfo;
    submitInfo.signalSemaphoreInfoCount = 1;
    submitInfo.pSignalSemaphoreInfos = &signalSemaphoreInfo;
    VK_CHECK(vkQueueSubmit2(context_->graphicsQueue(), 1, &submitInfo, frame.inFlight));

    VkPresentInfoKHR presentInfo{};
    presentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    presentInfo.waitSemaphoreCount = 1;
    presentInfo.pWaitSemaphores = &renderFinished;
    VkSwapchainKHR swapchains[] = {swapchain_->handle()};
    presentInfo.swapchainCount = 1;
    presentInfo.pSwapchains = swapchains;
    presentInfo.pImageIndices = &imageIndex;
    VkResult presentResult = vkQueuePresentKHR(context_->presentQueue(), &presentInfo);
    if (presentResult != VK_SUCCESS && presentResult != VK_SUBOPTIMAL_KHR &&
        presentResult != VK_ERROR_OUT_OF_DATE_KHR) {
        throw std::runtime_error("failed to present loading progress frame");
    }
    // Loading continues immediately with more GPU uploads on this same
    // queue/pool -- wait for this submission to actually finish rather than
    // letting it float as an extra frame-in-flight the rest of construction
    // doesn't know about.
    VK_CHECK(vkWaitForFences(context_->device(), 1, &frame.inFlight, VK_TRUE, UINT64_MAX));
}

Application::~Application() { cleanup(); }

void Application::cleanup() noexcept {
    if (context_) vkDeviceWaitIdle(context_->device());

    if (context_ && gpuTimestampPool_ != VK_NULL_HANDLE) {
        vkDestroyQueryPool(context_->device(), gpuTimestampPool_, nullptr);
        gpuTimestampPool_ = VK_NULL_HANDLE;
    }

    // Stop sound first -- its device callback runs on its own thread and
    // has no Vulkan/GLFW dependencies to wait on.
    audio_.reset();

    // Destroy in dependency order before the GLFW window disappears.
    treeShadowMap_.reset();
    historyBuffer_.reset();
    foliageHistoryBuffer_.reset();
    tonemapPass_.reset();
    bloomPass_.reset();
    particlePass_.reset();
    taaBlendPass_.reset();
    taaHistory_.reset();
    hdrTarget_.reset();
    velocityTarget_.reset();
    sceneAS_.reset();
    for (auto& meshes : treeReflectionBLAS_) meshes.clear();
    treeLeafBLAS_.clear();
    treeLeafShadowBLAS_.clear();
    treeBarkBLAS_.clear();
    rockBLAS_.clear();
    cragBLAS_.reset();
    shellBLAS_.reset();
    boxBLAS_.reset();
    whiteTexture_.reset();
    metalTexture_.reset();
    camoTexture_.reset();
    opponentCamoTexture_.reset();
    boundaryWallTexture_.reset();
    boundaryLineTexture_.reset();
    for (auto& texture : crateTextures_) texture.reset();
    crateSurfaceTexture_.reset();
    armourWearTexture_.reset();
    metalWearTexture_.reset();
    noSurfaceTexture_.reset();
    leafTextures_.clear();
    barkTextures_.clear();
    cloudTexture_.reset();
    trackTexture_.reset();
    grassField_.reset();
    terrainControlTexture_.reset();
    terrainFieldTexture_.reset();
    groundSurfaceTexture_.reset();
    groundColourTexture_.reset();
    hud_.reset();
    cloudDomeMesh_.reset();
    boundaryWallMesh_.reset();
    boundaryLineMesh_.reset();
    waterMesh_.reset();
    cragMesh_.reset();
    rockProxyMeshes_.clear();
    smallRockMeshes_.clear();
    farRockMeshes_.clear();
    mediumRockMeshes_.clear();
    rockMeshes_.clear();
    farTreeBarkMeshes_.clear();
    distantTreeBarkMeshes_.clear();
    for (auto& meshes : treeReflectionMeshes_) meshes.clear();
    treeLeafProxyMeshes_.clear();
    treeLeafShadowMeshes_.clear();
    mediumTreeBarkMeshes_.clear();
    treeFoliageMeshes_.clear();
    treeFoliageGroups_.clear();
    leafVolumes_.clear();
    treeFootRadii_.clear();
    treeShadowBounds_.clear();
    treeBarkMeshes_.clear();
    shrubMeshes_.clear();
    hedgeMeshes_.clear();
    reedMeshes_.clear();
    weedMeshes_.clear();
    trackMarkMesh_.reset();
    debrisChunkMeshes_.clear();
    plankMeshes_.clear();
    powerUpMeshes_.clear();
    shellMesh_.reset();
    boxMesh_.reset();
    tank_.reset();
    opponentTank_.reset();
    surroundWaterMesh_.reset();
    surroundMesh_.reset();
    countrysideMesh_.reset();
    countrysideShade_.reset();
    solidReach_.reset();
    terrain_.reset();
    pipeline_.reset();
    commands_.reset();
    swapchain_.reset();
    context_.reset();

    if (window_) {
        glfwDestroyWindow(window_);
        window_ = nullptr;
        glfwTerminate();
    }
}

void Application::initWindow() {
    if (!glfwInit()) throw std::runtime_error("GLFW initialization failed");
    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    GLFWmonitor* screen = startFullScreen_ ? glfwGetPrimaryMonitor() : nullptr;
    if (const GLFWvidmode* mode = screen ? glfwGetVideoMode(screen) : nullptr) {
        // The desktop's own mode, so the screen does not flicker or rearrange.
        glfwWindowHint(GLFW_RED_BITS, mode->redBits);
        glfwWindowHint(GLFW_GREEN_BITS, mode->greenBits);
        glfwWindowHint(GLFW_BLUE_BITS, mode->blueBits);
        glfwWindowHint(GLFW_REFRESH_RATE, mode->refreshRate);
        window_ = glfwCreateWindow(mode->width, mode->height, "tanks", screen, nullptr);
    }
    if (!window_) window_ = glfwCreateWindow(kWindowWidth, kWindowHeight, "tanks", nullptr, nullptr);
    if (!window_) {
        glfwTerminate();
        throw std::runtime_error("GLFW window creation failed");
    }
    glfwSetWindowUserPointer(window_, this);
    glfwSetFramebufferSizeCallback(window_, framebufferResizeCallback);
    glfwSetKeyCallback(window_, keyCallback);
    int width, height;
    glfwGetFramebufferSize(window_, &width, &height);
    std::cout << (glfwGetWindowMonitor(window_) ? "Full screen " : "Window ") << width << 'x' << height << " (Alt+Enter switches)\n";
}

void Application::keyCallback(GLFWwindow* window, int key, int, int action, int mods) {
    if ((key == GLFW_KEY_ENTER || key == GLFW_KEY_KP_ENTER) && action == GLFW_PRESS && (mods & GLFW_MOD_ALT))
        static_cast<Application*>(glfwGetWindowUserPointer(window))->fullScreenRequested_ = true;
}

bool Application::altHeld() const {
    return glfwGetKey(window_, GLFW_KEY_LEFT_ALT) == GLFW_PRESS || glfwGetKey(window_, GLFW_KEY_RIGHT_ALT) == GLFW_PRESS;
}

void Application::applyFullScreenRequest() {
    if (!std::exchange(fullScreenRequested_, false)) return;
    displayChosen_ = true;
    if (GLFWmonitor* screen = glfwGetWindowMonitor(window_)) {
        glm::ivec4 place = windowedPlace_;
        if (place.z <= 0) {
            // Two thirds of the screen, in its middle.
            const GLFWvidmode* mode = glfwGetVideoMode(screen);
            int x, y;
            glfwGetMonitorPos(screen, &x, &y);
            place = {x + mode->width / 6, y + mode->height / 6, mode->width * 2 / 3, mode->height * 2 / 3};
        }
        glfwSetWindowMonitor(window_, nullptr, place.x, place.y, place.z, place.w, GLFW_DONT_CARE);
        return;
    }
    glm::ivec4 at(0);
    glfwGetWindowPos(window_, &at.x, &at.y);
    glfwGetWindowSize(window_, &at.z, &at.w);
    // The screen holding the middle of the window. Wayland does not say where a
    // window is; the main screen will do.
    GLFWmonitor* chosen = glfwGetPrimaryMonitor();
    int count = 0;
    GLFWmonitor** screens = glfwGetMonitors(&count);
    for (int i = 0; i < count; ++i) {
        const GLFWvidmode* mode = glfwGetVideoMode(screens[i]);
        int x, y;
        glfwGetMonitorPos(screens[i], &x, &y);
        const glm::ivec2 middle(at.x + at.z / 2 - x, at.y + at.w / 2 - y);
        if (mode && middle.x >= 0 && middle.y >= 0 && middle.x < mode->width && middle.y < mode->height) chosen = screens[i];
    }
    const GLFWvidmode* mode = chosen ? glfwGetVideoMode(chosen) : nullptr;
    if (!mode) return;
    // Some desktops take the title bar's height out of the size asked for, so going
    // back and forth would shrink the window a little each time.
    if (windowedPlace_.z > 0 && std::abs(at.z - windowedPlace_.z) < 64 && std::abs(at.w - windowedPlace_.w) < 64) {
        at.z = windowedPlace_.z;
        at.w = windowedPlace_.w;
    }
    windowedPlace_ = at;
    glfwSetWindowMonitor(window_, chosen, 0, 0, mode->width, mode->height, mode->refreshRate);
}

void Application::framebufferResizeCallback(GLFWwindow* window, int /*width*/, int /*height*/) {
    auto* app = reinterpret_cast<Application*>(glfwGetWindowUserPointer(window));
    app->framebufferResized_ = true;
}

void Application::run() { if (!glfwWindowShouldClose(window_)) mainLoop(); }

void Application::setTreeLodMode(TreeLodMode mode) {
    treeLodMode_ = mode;
    fpsWindowStart_ = glfwGetTime();
    fpsWindowFrames_ = 0;
    for (auto& tree : trees_) {
        tree.lod = 0;
        tree.reflectionLod = 0;
        tree.foliageLods.clear();
    }
    profiler_.clear();
    performanceWarmup_ = 60;
    gpuTimingInitialized_ = false;
    gpuTimestampsReady_.fill(false);
    shadowHistoryReset_ = true;
    std::cout << "Tree visual LOD: " << treeLodName(mode) << " (shadow geometry unchanged)\n" << std::flush;
}

void Application::beginTreeLodBenchmark() {
    treeLodBenchmark_ = true;
    treeLodBenchmarkStage_ = treeLodBenchmarkFrames_ = 0;
    freezeWind_ = true;
    windTime_ = 0;
    performanceReporting_ = true;
    setTreeLodMode(kTreeLodBenchmarkModes[0]);
    std::cout << "TREE_LOD_HEADER,stage,mode,view,seed,width,height,samples,frame_ms,p95_ms,visibility_ms,"
                 "gpu_ms,tree_gpu_ms,shadow_gpu_ms,terrain_gpu_ms,triangles,shadow_mode,ao,tlas\n" << std::flush;
}

void Application::advanceTreeLodBenchmark() {
    if (++treeLodBenchmarkFrames_ < 360) return;
    const auto stats = profiler_.summary();
    if (stats.count != FrameProfiler::kCapacity || !gpuTimingInitialized_)
        throw std::runtime_error("Incomplete tree LOD benchmark measurement window");
    std::cout << std::fixed << std::setprecision(4)
        << "TREE_LOD_RESULT," << treeLodBenchmarkStage_ << ',' << treeLodName(treeLodMode_)
        << ',' << referenceView_ << ',' << worldSeed_ << ',' << swapchain_->extent().width
        << ',' << swapchain_->extent().height << ',' << stats.count
        << ',' << stats.mean.ms[FrameProfiler::Frame] << ',' << stats.p95
        << ',' << stats.mean.ms[FrameProfiler::Visibility] << ',' << gpuTotalMs_
        << ',' << gpuTreeBarkMs_+gpuFoliageDepthMs_+gpuFoliageLightingMs_
        << ',' << gpuTreeShadowMs_ << ',' << gpuTerrainMs_ << ',' << stats.mean.treeTriangles
        << ',' << treeShadowMode_ << ',' << aoEnabled_ << ',' << stats.mean.tlasInstances
        << '\n' << std::flush;
    treeLodBenchmarkFrames_ = 0;
    if (++treeLodBenchmarkStage_ == kTreeLodBenchmarkModes.size()) {
        std::cout << "TREE_LOD_COMPLETE\n" << std::flush;
        glfwSetWindowShouldClose(window_,GLFW_TRUE);
    } else {
        setTreeLodMode(kTreeLodBenchmarkModes[treeLodBenchmarkStage_]);
    }
}

void Application::mainLoop() {
    fpsWindowStart_ = glfwGetTime();
    fpsWindowFrames_ = 0;
    while (!glfwWindowShouldClose(window_)) {
        const auto frameStart = FrameProfiler::Clock::now();
        performanceSample_ = {};
        performanceFrameValid_ = false;
        glfwPollEvents();
        applyFullScreenRequest();
        rememberDisplay();

        const bool usingGamepad = inputDevice_ != InputDevice::Keyboard;
        updateGamepad(static_cast<float>(glfwGetTime() - lastFrameTime_));
        bool escapeKeyDown = glfwGetKey(window_, GLFW_KEY_ESCAPE) == GLFW_PRESS;
        // B only ever goes back; Menu also opens the menu, and leaves it from any page.
        const bool back = pauseMenuOpen_ && gamepad_.pressed(Gamepad::B);
        if (gamepad_.disconnected() && usingGamepad && !pauseMenuOpen_) {
            openPauseMenu();
        } else if (pauseMenuOpen_ && gamepad_.pressed(Gamepad::Menu)) {
            closePauseMenu();
        } else if ((escapeKeyDown && !prevEscapeKeyDown_) || back || gamepad_.pressed(Gamepad::Menu)) {
            if (!pauseMenuOpen_) openPauseMenu();
            else if (pauseMenu_.page != PauseMenu::Page::Root) { pauseMenu_.page = PauseMenu::Page::Root; pauseMenu_.focus = 0; }
            else closePauseMenu();
        }
        prevEscapeKeyDown_ = escapeKeyDown;

        double now = glfwGetTime();
        float deltaTime = (weaponPreview_ || shadowPreview_ || drivePreview_ || matchPreview_) ? 1.0f/60.0f : static_cast<float>(now - lastFrameTime_);
        lastFrameTime_ = now;
        if (pauseMenuOpen_) deltaTime = 0.0f;
        // Counts down once per frame regardless of which combatant is
        // driving (see its own comment in Application.h); deltaTime is
        // already zeroed above while paused, so this naturally pauses too.
        if (postFireDriveWindow_ > 0.0f) postFireDriveWindow_ = std::max(0.0f, postFireDriveWindow_ - deltaTime);
        // Bound float phase precision without a discontinuity: every wind
        // frequency (Wind.h's sway, fundamental 2*pi/128) completes
        // an integer number of cycles in 128 seconds, and therefore also in any
        // integer multiple of 128 -- so the wrap period itself can be widened
        // without touching wind sway at all. It has to be: shaders/basic.frag's
        // kCloudDrift (cloud UV scroll, driven by this same windTime.x) needs
        // 128 seconds' worth of drift to land on a whole number of texture
        // tiles too, or the sky/cloud-shadow pattern visibly snaps back at
        // every wrap. 0.0045/0.0011 UV per second don't divide evenly into
        // 128 (0.576 and 0.141 tiles) at any usable precision; 50x128 = 6400
        // gives fine enough resolution to round to within 1% of the original
        // tuned drift while landing exactly on 24 and 18 whole tiles -- see
        // kCloudDrift's comment for the matching arithmetic. The extra
        // headroom this adds to windTime.x's magnitude (ULP near 6400s is
        // still under a millisecond) is far below what any wind frequency's
        // phase could visibly show.
        constexpr double kWindTimeWrapPeriod = 6400.0;
        if (!freezeWind_)
            windTime_ = std::fmod(windTime_ + static_cast<double>(deltaTime), kWindTimeWrapPeriod);

        input_->update();
        if (pauseMenuOpen_) updatePauseMenu();

        if (!treeLodBenchmark_ && !pauseMenuOpen_) {
            bool helpKeyDown = glfwGetKey(window_, GLFW_KEY_H) == GLFW_PRESS;
            if ((helpKeyDown && !prevHudHelpKeyDown_) || gamepad_.pressed(Gamepad::View)) showHudHelp_ = !showHudHelp_;
            prevHudHelpKeyDown_ = helpKeyDown;
            bool performanceKeyDown = glfwGetKey(window_, GLFW_KEY_F3) == GLFW_PRESS;
            if (performanceKeyDown && !prevPerformanceKeyDown_) {
                performanceReporting_ = !performanceReporting_;
                gpuTimingInitialized_ = false;
                gpuTimestampsReady_.fill(false);
                lastPerformanceReport_ = 0.0;
                if (!performanceReporting_) glfwSetWindowTitle(window_, "tanks");
                std::cout << "Performance reporting " << (performanceReporting_ ? "on" : "off")
                          << " (F3 toggles, F4 resets samples)\n";
            }
            prevPerformanceKeyDown_ = performanceKeyDown;
            bool resetKeyDown = glfwGetKey(window_, GLFW_KEY_F4) == GLFW_PRESS;
            if (resetKeyDown && !prevPerformanceResetKeyDown_) {
                profiler_.clear();
                gpuTimingInitialized_ = false;
                // Discard asynchronous results belonging to the previous window.
                gpuTimestampsReady_.fill(false);
                lastPerformanceReport_ = 0.0;
                std::cout << "Performance sample window reset\n";
            }
            prevPerformanceResetKeyDown_ = resetKeyDown;

            bool velocityDebugKey = glfwGetKey(window_, GLFW_KEY_F10) == GLFW_PRESS;
            if (velocityDebugKey && !prevVelocityDebugKeyDown_) {
                showVelocityDebug_ = !showVelocityDebug_;
                std::cout << "Velocity debug view " << (showVelocityDebug_ ? "on" : "off")
                          << " (F10 toggles)\n";
            }
            prevVelocityDebugKeyDown_ = velocityDebugKey;

            bool cameraToggleDown = glfwGetKey(window_, GLFW_KEY_C) == GLFW_PRESS;
            if ((cameraToggleDown && !prevCameraToggleKeyDown_) || gamepad_.pressed(Gamepad::Y)) {
                // 1v1 Match has no free camera: it would let a player scout
                // the opponent's position (and break the turn-camera
                // choreography), so C cycles hull <-> gun only there.
                aimHeld_ = false;
                switch (cameraMode_) {
                    case CameraMode::HullFollow: changeView(CameraMode::TurretAim); break;
                    case CameraMode::TurretAim:
                        changeView(matchEnabled_ ? CameraMode::HullFollow : CameraMode::Free);
                        break;
                    case CameraMode::Free: changeView(CameraMode::HullFollow); break;
                }
            }
            // Held, the left trigger looks down the gun; let go, it is back to driving.
            if (gamepad_.pressed(Gamepad::Aim) && cameraMode_ == CameraMode::HullFollow) {
                aimHeld_ = true;
                changeView(CameraMode::TurretAim);
            } else if (aimHeld_ && !gamepad_.down(Gamepad::Aim)) {
                aimHeld_ = false;
                changeView(CameraMode::HullFollow);
            }
            prevCameraToggleKeyDown_ = cameraToggleDown;
            if (cameraToggleDown || gamepad_.pressed(Gamepad::Y)) referenceView_.clear();
        }
        // Manual screenshot capture, saved via the same GPU-readback path
        // as the --screenshot CLI flag (see drawFrame) rather than any
        // OS-level screenshot tool -- see ScreenshotRequest's comment for
        // why. Only arms a new request if one isn't already pending, so
        // holding the key doesn't queue up a burst of captures.
        bool screenshotKeyDown = !treeLodBenchmark_ && glfwGetKey(window_, GLFW_KEY_F12) == GLFW_PRESS;
        if (screenshotKeyDown && !prevScreenshotKeyDown_ && !screenshotRequest_) {
            screenshotRequest_ = ScreenshotRequest{nextScreenshotPath(), frameCounter_ + 1, false};
        }
        prevScreenshotKeyDown_ = screenshotKeyDown;

        const auto simulationStart = FrameProfiler::Clock::now();
        // Deterministic, app-local visual check: never inject desktop input.
        // The drive preview holds forward drive through the normal input
        // path for 3.5 simulated seconds, so screenshots between frames
        // ~120 and 300 catch the tank at speed for temporal-artifact
        // (ghosting/trail) inspection.
        if (drivePreview_ && frameCounter_ == 90) input_->holdKey(GLFW_KEY_W);
        if (drivePreview_ && frameCounter_ == 300) input_->releaseKey(GLFW_KEY_W);
        if (weaponPreview_ && frameCounter_ == 90) fireProjectile(*tank_, CombatantId::Player);
        // Weapon preview aimed at the water reference view: stage a shell
        // splash at the deepest-water target the camera is already looking
        // at, so splash spray/foam/wave tuning is screenshot-iterable
        // without driving to a lake and firing by hand. Staggered like the
        // fire/explosion pair above; frame choices catch young (~1s) waves
        // from the second splash and developed (~2.5s) rings from the first
        // in one --screenshot-frame 240 capture.
        if (weaponPreview_ && referenceView_ == "water") {
            if (frameCounter_ == 90 || frameCounter_ == 180) spawnWaterSplash(waterReferenceTarget_);
        }
        // At the tree or boulder in view, to see the mark it leaves.
        if (weaponPreview_ && frameCounter_ == 90 && (referenceView_ == "trees" || referenceView_ == "rocks")) {
            auto shootAt = [&](const auto& things, float height, glm::vec3 from) {
                if (things.empty()) return;
                const auto& thing = *std::min_element(things.begin(), things.end(), [&](const auto& a, const auto& b) {
                    return glm::distance(a.position, tank_->position()) < glm::distance(b.position, tank_->position());
                });
                Projectile shell;
                shell.position = shell.previousPosition = thing.position + from * thing.scale + glm::vec3(0.0f, height * thing.scale, 0.0f);
                shell.velocity = -glm::normalize(from) * 25.0f * Projectile::kPace;
                projectiles_.push_back(shell);
            };
            if (referenceView_ == "trees") shootAt(trees_, 0.7f, {-3.0f, 0.0f, -5.0f});
            else shootAt(rocks_, 0.4f, {1.8f, 1.6f, -2.3f});
        }
        if (weaponPreview_ && frameCounter_ == 180) {
            glm::vec3 point = tank_->position() + tank_->forward()*3.8f;
            point.y = terrain_->heightAt(point.x,point.z);
            spawnGroundScorch(point);
            spawnExplosion(point, WeaponEffects::Burst::Ground);
        }
        if (matchPreview_) {
            // --match-preview: the player's tank is AI-driven exactly like
            // the opponent's, reusing the same self-contained turn logic
            // (movement, fuel spend, phase transitions, aim, firing) --
            // see driveTankWithAI. The manual input/fuel/fire-key handling
            // below is entirely skipped, not just its inputs zeroed, since
            // driveTankWithAI already does the equivalent internally and
            // running both would double-spend fuel and could double-fire.
            if (!pauseMenuOpen_) driveTankWithAI(*tank_, *opponentTank_, CombatantId::Player, deltaTime);
            else tank_->rememberPose();
        } else {
            // Whether the player's own tank may act *at all* right now --
            // covers turret/elevation/power/firing, not just driving.
            // Always true in free play. In a match it additionally requires
            // the camera to have finished blending back from an away view
            // (see cameraTransitioning_ below), so control never returns
            // mid-motion (item 8's own acceptance line): a player who could
            // still traverse/fire while the camera was busy showing the
            // opponent's turn would be a real, newly-visible fairness break
            // now that the turn is actually rendered instead of
            // instantaneous.
            bool playerTurnActive = !matchEnabled_ ||
                (!cameraTransitioning_ && matchState_.activeCombatant() == CombatantId::Player &&
                 !matchState_.isGameOver());
            if (!treeLodBenchmark_) {
            // Standing-water depth at the hull centre -- wading drag inside
            // Tank::update, wake placement in updateTrackMarks.
            glm::vec3 hullPosition = tank_->position();
            float wadeDepth = 0.0f;
            if (auto level = waterLevelAt(hullPosition.x, hullPosition.z)) {
                wadeDepth = std::max(
                    0.0f, *level - terrain_->heightAt(hullPosition.x, hullPosition.z));
            }
            // Driving further requires actual fuel remaining -- reaching
            // zero no longer changes phase (firing stays available either
            // way), so this is the only thing that stops movement once
            // fuel runs out. Also allowed briefly into Resolving (see
            // postFireDriveWindow_'s own comment): a shot no longer freezes
            // the tank in place the instant it's fired.
            bool driveEnabled = playerTurnActive &&
                (!matchEnabled_ ||
                 ((matchState_.phase() == Phase::Turn ||
                   (matchState_.phase() == Phase::Resolving && postFireDriveWindow_ > 0.0f)) &&
                  matchState_.combatant(CombatantId::Player).fuelRemaining > 0.0f));
            // The opponent is a moving obstacle once item 7 gives it real
            // driving -- appended fresh each frame (unlike the static
            // trees/rocks in obstacles_) rather than folded into it.
            std::vector<CollisionSystem::CircleObstacle> playerObstacles = obstacles_;
            if (hasOpponent_) {
                playerObstacles.push_back({{opponentTank_->position().x, opponentTank_->position().z},
                                            opponentFootprintRadius_});
            }
            Tank::Controls playerControls = Tank::Controls::fromInput(*input_, driveEnabled);
            if (!playerTurnActive) playerControls.traverse = playerControls.elevate = playerControls.power = 0.0f;
            playerControls.traverse = traverseRamp_.update(playerControls.traverse, deltaTime);
            playerControls.elevate = elevateRamp_.update(playerControls.elevate, deltaTime);
            playerControls.power = powerRamp_.update(playerControls.power, deltaTime);
            // The sticks fly the free camera while it is in use; the keyboard
            // has keys enough for both.
            if (cameraMode_ != CameraMode::Free) playerControls.addGamepad(gamepad_, driveEnabled, playerTurnActive);
            tank_->update(playerControls, deltaTime, *terrain_,
                          playerObstacles, boundaryHalfExtent_, wadeDepth);
        }

        if (matchEnabled_) {
            bool wasOutOfFuel = matchState_.combatant(CombatantId::Player).fuelRemaining <= 0.0f;
            matchState_.spendFuel(MatchState::movementFuelCost(
                tank_->signedSpeed(), tank_->angularSpeed(), deltaTime));
            if (!wasOutOfFuel && matchState_.combatant(CombatantId::Player).fuelRemaining <= 0.0f)
                std::cout << "Fuel exhausted -- firing still available\n";

            // Cycle which held power-up is armed for the next shot (see
            // PLAN.md's "Power-up crates"), skipping types not currently
            // held. ExtraShell/TighterAccuracy/MoreFuel are never armed --
            // they apply immediately on collection (see
            // MatchState::collectPowerUp).
            bool armKeyDown = glfwGetKey(window_, GLFW_KEY_V) == GLFW_PRESS;
            if (((armKeyDown && !prevArmPowerUpKeyDown_) || gamepad_.pressed(Gamepad::X)) && !pauseMenuOpen_) {
                static constexpr std::array<PowerUpType, 3> kArmableTypes = {
                    PowerUpType::IncreasedDamage, PowerUpType::LargerSplash, PowerUpType::AimAssist,
                };
                const auto& player = matchState_.combatant(CombatantId::Player);
                size_t startIndex = 0;
                if (player.armedPowerUp) {
                    for (size_t i = 0; i < kArmableTypes.size(); ++i)
                        if (kArmableTypes[i] == *player.armedPowerUp) { startIndex = (i + 1) % kArmableTypes.size(); break; }
                }
                for (size_t offset = 0; offset < kArmableTypes.size(); ++offset) {
                    PowerUpType candidate = kArmableTypes[(startIndex + offset) % kArmableTypes.size()];
                    if (player.powerUps[static_cast<size_t>(candidate)] > 0) {
                        matchState_.armPowerUp(candidate);
                        break;
                    }
                }
            }
            prevArmPowerUpKeyDown_ = armKeyDown;
        }

        bool fireDown = !treeLodBenchmark_ && (glfwGetMouseButton(window_, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS ||
                        glfwGetKey(window_, GLFW_KEY_SPACE) == GLFW_PRESS || gamepad_.down(Gamepad::Fire));
        // Firing is available any time during the player's own turn --
        // driving and firing are independent (see driveEnabled's own fuel
        // check above): you can fire immediately without moving at all, or
        // drive first and fire after, in either order, any number of times
        // this turn permits (see PLAN.md's "fire at any time" design
        // change). Only excluded during Resolving (a shell of yours is
        // already in flight) or when it's not your turn at all.
        bool fireEnabled = playerTurnActive && !pauseMenuOpen_ && (!matchEnabled_ || matchState_.phase() == Phase::Turn);
        if (fireDown && !prevFireDown_ && fireEnabled) fireProjectile(*tank_, CombatantId::Player);
        prevFireDown_ = fireDown;
        }

        // Restart (see PLAN.md's "Match flow and deterministic replay"):
        // only reachable once the match has actually ended, checked
        // unconditionally of matchPreview_ (interactive restart is
        // meaningful either way, even if a preview run wouldn't normally
        // have a real key press to receive).
        bool restartKeyDown = glfwGetKey(window_, GLFW_KEY_N) == GLFW_PRESS;
        if (((restartKeyDown && !prevRestartKeyDown_) || gamepad_.pressed(Gamepad::A)) && !pauseMenuOpen_ && matchEnabled_ && hasOpponent_ && matchState_.isGameOver())
            restartMatch();
        prevRestartKeyDown_ = restartKeyDown;

        updateTrackMarks(deltaTime);

        // Engine drone follows whichever is stronger: hull speed or a pivot
        // turn (where signedSpeed is ~0 but the engine is working hard).
        // Thresholds mirror updateTrackMarks' speedAmount/turnAmount.
        auto engineSound = [&](AudioEngine::Engine engine, const Tank* tank, CombatantId id) {
            const bool running = tank && (!matchEnabled_ || matchState_.combatant(id).alive);
            float intensity = 0.0f;
            // The opponent stands frozen at speed while the pause menu is open.
            if (running && !(pauseMenuOpen_ && id == CombatantId::Opponent))
                intensity = std::max(glm::smoothstep(0.15f, 5.5f, std::abs(tank->signedSpeed())),
                                     glm::clamp(tank->angularSpeed() / 0.9f, 0.0f, 1.0f));
            audio_->updateEngineSound(engine, running, intensity,
                                      tank ? glm::distance(tank->position(), camera_.position()) : 0.0f, deltaTime);
        };
        engineSound(AudioEngine::kPlayer, tank_.get(), CombatantId::Player);
        engineSound(AudioEngine::kOpponent, matchEnabled_ && hasOpponent_ ? opponentTank_.get() : nullptr, CombatantId::Opponent);

        if (!pauseMenuOpen_) driveTankWithAI(*opponentTank_, *tank_, CombatantId::Opponent, deltaTime);
        else if (hasOpponent_) opponentTank_->rememberPose();

        updateProjectilesAndCollisions(deltaTime);

        updateWrecks(deltaTime);

        if (matchEnabled_ && hasOpponent_)
            opponentSighting_.update(opponentTank_->position(), opponentTank_->forward(), deltaTime,
                                     [this] { return playerSeesOpponent(); });

        // Turn camera: during the opponent's turn, override cameraMode_'s
        // own view to follow the opponent tank, then its fired shell, and
        // blend (rather than cut) both into and out of that view so the
        // camera is never instantaneously somewhere new -- playerTurnActive
        // above already keeps input inert while cameraTransitioning_ is
        // true, so "control never changes hands while the camera is moving"
        // holds regardless of which direction the blend is running.
        AwayCameraTarget desiredCameraTarget = AwayCameraTarget::None;
        if (matchEnabled_ && hasOpponent_ && !matchState_.isGameOver() &&
            matchState_.activeCombatant() == CombatantId::Opponent) {
            desiredCameraTarget = (matchState_.phase() == Phase::Resolving && !projectiles_.empty())
                                       ? AwayCameraTarget::Shell
                                       : AwayCameraTarget::OpponentTank;
        }
        if (desiredCameraTarget != awayCameraTarget_) {
            // Free camera has no fixed "home" pose to blend back to (it's
            // wherever live input last left it, not a scripted target) --
            // resume live free-fly immediately instead of locking input
            // against a blend that would otherwise never reach anywhere
            // (see PLAN.md's item 8 out-of-scope note on this).
            if (desiredCameraTarget == AwayCameraTarget::None && cameraMode_ == CameraMode::Free) {
                cameraTransitioning_ = false;
            } else {
                blendFromEye_ = camera_.position();
                blendFromFront_ = camera_.front();
                cameraBlend_ = 0.0f;
                cameraTransitioning_ = true;
            }
            awayCameraTarget_ = desiredCameraTarget;
        }

        glm::vec3 rawDesiredEye, rawDesiredFront;
        switch (desiredCameraTarget) {
            case AwayCameraTarget::OpponentTank:
                followTank(*opponentTank_, false, deltaTime);
                rawDesiredEye = camera_.position();
                rawDesiredFront = camera_.front();
                break;
            case AwayCameraTarget::Shell: {
                const Projectile& shell = projectiles_.front();
                glm::vec3 travelDirection = glm::length(shell.velocity) > 1e-4f
                                                 ? glm::normalize(shell.velocity)
                                                 : opponentTank_->forward();
                camera_.followTarget(shell.position, travelDirection);
                rawDesiredEye = camera_.position();
                rawDesiredEye.y = std::max(rawDesiredEye.y, terrain_->heightAt(rawDesiredEye.x, rawDesiredEye.z) + ChaseCamera::kGroundClearance);
                rawDesiredFront = camera_.front();
                break;
            }
            case AwayCameraTarget::None:
                switch (cameraMode_) {
                    case CameraMode::HullFollow:
                        followTank(*tank_, false, deltaTime);
                        break;
                    case CameraMode::TurretAim:
                        followTank(*tank_, true, deltaTime);
                        break;
                    case CameraMode::Free:
                        if (!cameraTransitioning_ && !pauseMenuOpen_) camera_.update(*input_, gamepad_, deltaTime);
                        break;
                }
                rawDesiredEye = camera_.position();
                rawDesiredFront = camera_.front();
                break;
        }

        if (cameraTransitioning_) {
            constexpr float kCameraBlendDuration = 0.6f;
            cameraBlend_ = std::min(1.0f, cameraBlend_ + deltaTime / kCameraBlendDuration);
            glm::vec3 blendedEye = glm::mix(blendFromEye_, rawDesiredEye, cameraBlend_);
            glm::vec3 blendedFront = glm::normalize(glm::mix(blendFromFront_, rawDesiredFront, cameraBlend_));
            camera_.setPose(blendedEye, blendedFront);
            if (cameraBlend_ >= 1.0f) cameraTransitioning_ = false;
        } else if (viewBlend_ < 1.0f && desiredCameraTarget == AwayCameraTarget::None && cameraMode_ != CameraMode::Free) {
            constexpr float kViewBlendDuration = 0.18f;
            viewBlend_ = std::min(1.0f, viewBlend_ + deltaTime / kViewBlendDuration);
            const float t = glm::smoothstep(0.0f, 1.0f, viewBlend_);
            camera_.setPose(glm::mix(blendFromEye_, rawDesiredEye, t), glm::normalize(glm::mix(blendFromFront_, rawDesiredFront, t)));
        }

        if (!referenceView_.empty()) applyReferenceCamera();
        performanceSample_.ms[FrameProfiler::Simulation] = FrameProfiler::elapsedMs(simulationStart);
        drawFrame();
        performanceSample_.ms[FrameProfiler::Frame] = FrameProfiler::elapsedMs(frameStart);
        if (performanceFrameValid_) {
            // Count completed frames over real elapsed time. Averaging 1/dt
            // overweights brief fast frames and also used simulated preview
            // time, producing an FPS value unrelated to actual throughput.
            ++fpsWindowFrames_;
            double fpsNow = glfwGetTime();
            double fpsSeconds = fpsNow - fpsWindowStart_;
            if (fpsSeconds >= .5) {
                displayedFps_ = static_cast<float>(fpsWindowFrames_ / fpsSeconds);
                fpsWindowStart_ = fpsNow;
                fpsWindowFrames_ = 0;
            }
            if (performanceWarmup_) --performanceWarmup_;
            else profiler_.add(performanceSample_);
        }
        if (treeLodBenchmark_ && performanceFrameValid_) advanceTreeLodBenchmark();
        // Reports and title updates are deliberately outside the measured
        // frame. This is CPU loop wall time, not display/presentation latency.
        if (performanceReporting_ && !glfwWindowShouldClose(window_) &&
            glfwGetTime() - lastPerformanceReport_ >= 1.0) {
            reportPerformance();
            lastPerformanceReport_ = glfwGetTime();
        }
    }
    if (performanceReporting_) reportPerformance();
}

void Application::updateGamepad(float deltaTime) {
    gamepad_.update(gamepadDevice_.read(window_), deltaTime);
    if (gamepad_.inUse()) {
        inputDevice_ = gamepadDevice_.isPlayStation() ? InputDevice::PlayStation : InputDevice::Xbox;
        return;
    }
    bool typing = glfwGetMouseButton(window_, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS;
    for (int key = GLFW_KEY_SPACE; key <= GLFW_KEY_LAST && !typing; ++key)
        typing = glfwGetKey(window_, key) == GLFW_PRESS;
    if (typing || gamepad_.disconnected()) inputDevice_ = InputDevice::Keyboard;
}

void Application::changeView(CameraMode mode) {
    // The free camera starts from wherever the view is, so only the others move.
    if (mode != CameraMode::Free && awayCameraTarget_ == AwayCameraTarget::None && !cameraTransitioning_) {
        blendFromEye_ = camera_.position();
        blendFromFront_ = camera_.front();
        viewBlend_ = 0.0f;
    }
    cameraMode_ = mode;
}

void Application::openPauseMenu() {
    pauseMenuOpen_ = true;
    pauseMenu_.page = PauseMenu::Page::Root;
    pauseMenu_.focus = 0;
    pauseMenu_.hovered = -1;
    glfwSetInputMode(window_, GLFW_CURSOR, GLFW_CURSOR_NORMAL);
}

void Application::closePauseMenu() {
    pauseMenuOpen_ = false;
    glfwSetInputMode(window_, GLFW_CURSOR, GLFW_CURSOR_DISABLED);
    // The cursor jumps when re-captured; don't let that read as mouse look.
    input_->resetMouse();
}

void Application::updatePauseMenu() {
    auto extent = swapchain_->extent();
    glm::vec2 viewport(extent.width, extent.height);
    pauseMenu_.matchActive = matchEnabled_;
    pauseMenu_.device = inputDevice_;
    auto buttons = PauseMenu::layout(viewport, pauseMenu_);
    if (buttons.empty()) return;
    pauseMenu_.focus = std::clamp(pauseMenu_.focus, 0, int(buttons.size()) - 1);

    // Cursor is in window coordinates; the menu lays out in logical pixels
    // of the framebuffer-sized canvas (HudStyle::canvasScale), so map
    // window -> framebuffer -> canvas.
    int windowW, windowH;
    glfwGetWindowSize(window_, &windowW, &windowH);
    double mx, my;
    glfwGetCursorPos(window_, &mx, &my);
    glm::vec2 cursor{float(mx), float(my)};
    if (windowW > 0 && windowH > 0) cursor *= viewport / glm::vec2{float(windowW), float(windowH)};
    cursor /= HudStyle::canvasScale(viewport);
    pauseMenu_.hovered = -1;
    for (size_t i = 0; i < buttons.size(); ++i) if (buttons[i].rect.contains(cursor)) pauseMenu_.hovered = int(i);

    bool up = glfwGetKey(window_, GLFW_KEY_UP) == GLFW_PRESS, down = glfwGetKey(window_, GLFW_KEY_DOWN) == GLFW_PRESS;
    bool enter = !altHeld() && (glfwGetKey(window_, GLFW_KEY_ENTER) == GLFW_PRESS || glfwGetKey(window_, GLFW_KEY_KP_ENTER) == GLFW_PRESS);
    bool mouse = glfwGetMouseButton(window_, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS;
    int count = int(buttons.size());
    if ((up && !prevMenuUpDown_) || gamepad_.step(Gamepad::Up)) pauseMenu_.focus = (pauseMenu_.focus + count - 1) % count;
    if ((down && !prevMenuDownDown_) || gamepad_.step(Gamepad::Down)) pauseMenu_.focus = (pauseMenu_.focus + 1) % count;
    int activated = -1;
    if ((enter && !prevMenuEnterDown_) || gamepad_.pressed(Gamepad::A)) activated = buttons[pauseMenu_.focus].item;
    if (mouse && !prevMenuMouseDown_ && pauseMenu_.hovered >= 0) {
        pauseMenu_.focus = pauseMenu_.hovered;
        activated = buttons[pauseMenu_.hovered].item;
    }
    prevMenuUpDown_ = up;
    prevMenuDownDown_ = down;
    prevMenuEnterDown_ = enter;
    prevMenuMouseDown_ = mouse;
    if (activated >= 0) activatePauseMenuItem(activated);
}

void Application::activatePauseMenuItem(int item) {
    auto open = [&](PauseMenu::Page page) { pauseMenu_.page = page; pauseMenu_.focus = 0; pauseMenu_.hovered = -1; };
    switch (item) {
        case PauseMenu::ItemControls: open(PauseMenu::Page::Controls); return;
        case PauseMenu::ItemGraphics: open(PauseMenu::Page::Graphics); return;
        case PauseMenu::ItemHelp: open(PauseMenu::Page::Help); return;
        case PauseMenu::ItemQuit: glfwSetWindowShouldClose(window_, GLFW_TRUE); return;
        case PauseMenu::ItemBack: open(PauseMenu::Page::Root); return;
        default: break;
    }
    const PauseMenu::Graphics before = chosenGraphics();
    switch (PauseMenu::GraphicsRow(item - PauseMenu::ItemGraphicsRow)) {
        case PauseMenu::GraphicsRow::Display: fullScreenRequested_ = true; break;
        case PauseMenu::GraphicsRow::Resolution: {
            // Steps down through the offered scales, wrapping back to native.
            static constexpr float kScales[] = {1.0f, 0.85f, 0.75f, 0.67f, 0.5f};
            size_t next = 0;
            for (size_t i = 0; i < std::size(kScales); ++i)
                if (renderScale_ >= kScales[i] - 1e-3f) { next = (i + 1) % std::size(kScales); break; }
            setRenderScale(kScales[next]);
            break;
        }
        case PauseMenu::GraphicsRow::Shadows: toggleShadows(); break;
        case PauseMenu::GraphicsRow::TreeShadows: cycleTreeShadows(); break;
        case PauseMenu::GraphicsRow::BouncedLight: setBouncedLight((bouncedLight_ + 1) % 3); break;
        case PauseMenu::GraphicsRow::RayQuality: setRayQuality((rayQualityPreset_ + 2) % 3); break;
        case PauseMenu::GraphicsRow::AmbientOcclusion: toggleAmbientOcclusion(); break;
        case PauseMenu::GraphicsRow::TreeDetail: toggleTreeDetail(); break;
        case PauseMenu::GraphicsRow::Reflections: toggleReflections(); break;
        case PauseMenu::GraphicsRow::AntiAliasing: toggleAntiAliasing(); break;
        case PauseMenu::GraphicsRow::Glow: glowEnabled_ = !glowEnabled_; break;
        case PauseMenu::GraphicsRow::Sound: toggleSound(); break;
        case PauseMenu::GraphicsRow::Count: break;
    }
    SavedSettings::keepChanges(savedGraphics_, before, chosenGraphics());
    saveGraphics();
}

void Application::useGraphics(const PauseMenu::Graphics& start, const PauseMenu::Graphics& saved, std::filesystem::path savedTo) {
    savedGraphics_ = saved;
    settingsFile_ = std::move(savedTo);
    if (start.shadows != shadowsEnabled_) toggleShadows();
    setTreeShadowMode(start.treeShadowMode);
    setRayQuality(start.rayQuality);
    if (start.renderScale != renderScale_) setRenderScale(start.renderScale);
    setBouncedLight(start.bouncedLight);
    if (start.ambientOcclusion != aoEnabled_) toggleAmbientOcclusion();
    if (start.fullTreeDetail) setTreeLodMode(TreeLodMode::Full);
    if (start.reflections != reflectionRaysEnabled_) toggleReflections();
    if (start.antiAliasing != taaEnabled_) toggleAntiAliasing();
    glowEnabled_ = start.glow;
    if (start.sound) {
        audio_->setEnabled(true);
        soundEnabled_ = audio_->enabled();
    }
    rememberDisplay();  // it can be switched from the start menu, before this
}

void Application::rememberDisplay() {
    if (!std::exchange(displayChosen_, false)) return;
    savedGraphics_.fullScreen = glfwGetWindowMonitor(window_) != nullptr;
    saveGraphics();
}

void Application::saveGraphics() {
    if (settingsFile_.empty()) return;
    if (!SavedSettings::save(settingsFile_, savedGraphics_))
        std::cerr << "Could not save the settings to " << settingsFile_ << "\n";
}

PauseMenu::Graphics Application::chosenGraphics() const {
    PauseMenu::Graphics g = graphicsOptions();
    g.bouncedLight = bouncedLight_;  // still chosen while shadows being off hides it
    return g;
}

PauseMenu::Graphics Application::graphicsOptions() const {
    PauseMenu::Graphics g;
    g.fullScreen = glfwGetWindowMonitor(window_) != nullptr;
    g.shadows = shadowsEnabled_;
    g.treeShadowMode = treeShadowMode_;
    g.bouncedLight = giPipelineActive() ? bouncedLight_ : 0;
    g.rayQuality = rayQualityPreset_;
    g.renderScale = renderScale_;
    g.ambientOcclusion = aoEnabled_;
    g.fullTreeDetail = treeLodMode_ == TreeLodMode::Full;
    g.reflections = reflectionRaysEnabled_;
    g.antiAliasing = taaEnabled_;
    g.glow = glowEnabled_;
    g.sound = soundEnabled_;
    return g;
}

void Application::toggleShadows() {
    shadowsEnabled_ = !shadowsEnabled_;
    shadowHistoryReset_ = true;
    std::cout << "Shadows " << (shadowsEnabled_ ? "on" : "off") << "\n";
}

void Application::cycleTreeShadows() {
    setTreeShadowMode((treeShadowMode_ + 1) % 2);
    if (treeShadowMode_ != 0) bouncedLight_ = 0;  // it needs the rays
    const char* names[] = {"ray traced", "shadow maps (PCSS)"};
    std::cout << "Tree shadows: " << names[treeShadowMode_] << "\n";
    profiler_.clear();
    performanceWarmup_ = 60;
    gpuTimingInitialized_ = false;
    gpuTimestampsReady_.fill(false);
}

void Application::setRayQuality(int preset) {
    rayQualityPreset_ = std::clamp(preset, 0, 2);
    shadowHistoryReset_ = true;
    const char* names[] = {"low", "medium", "high"};
    std::cout << "Ray quality: " << names[rayQualityPreset_] << "\n";
    profiler_.clear();
    performanceWarmup_ = 60;
    gpuTimingInitialized_ = false;
    gpuTimestampsReady_.fill(false);
}

void Application::toggleAmbientOcclusion() {
    aoEnabled_ = !aoEnabled_;
    shadowHistoryReset_ = true;
    std::cout << "Ambient occlusion " << (aoEnabled_ ? "on" : "off") << "\n";
}

void Application::setBouncedLight(int level) {
    bouncedLight_ = std::clamp(level, 0, 2);
    if (bouncedLight_ > 0) setTreeShadowMode(0);
    shadowHistoryReset_ = true;
    profiler_.clear();
    performanceWarmup_ = 60;
    gpuTimingInitialized_ = false;
    gpuTimestampsReady_.fill(false);
    const char* names[] = {"off", "on", "full"};
    std::cout << "Bounced light: " << names[bouncedLight_] << "\n";
}

void Application::toggleTreeDetail() {
    if (treeLodMode_ == TreeLodMode::Full) {
        setTreeLodMode(treeLodResumeMode_);
    } else {
        treeLodResumeMode_ = treeLodMode_;
        setTreeLodMode(TreeLodMode::Full);
    }
}

void Application::toggleReflections() {
    reflectionRaysEnabled_ = !reflectionRaysEnabled_;
    profiler_.clear();
    performanceWarmup_ = 60;
    gpuTimingInitialized_ = false;
    gpuTimestampsReady_.fill(false);
    fpsWindowStart_ = glfwGetTime();
    fpsWindowFrames_ = 0;
    std::cout << "Reflection rays " << (reflectionRaysEnabled_ ? "on" : "off")
              << " (sky reflection retained)\n" << std::flush;
}

void Application::toggleAntiAliasing() {
    taaEnabled_ = !taaEnabled_;
    std::cout << "TAA " << (taaEnabled_ ? "on" : "off") << "\n";
}

void Application::toggleSound() {
    // Enabling can fail (no audio device), so read the actual state back
    // rather than assuming the flip took effect -- same as the terrain menu.
    audio_->setEnabled(!soundEnabled_);
    soundEnabled_ = audio_->enabled();
    if (soundEnabled_) audio_->playShot({});
}

void Application::reportPerformance() {
    const auto stats = profiler_.summary();
    if (!stats.count) {
        glfwSetWindowTitle(window_, "tanks | performance warming up (60 frames)");
        return;
    }
    const auto& ms = stats.mean.ms;
    double waits = ms[FrameProfiler::FrameFence] + ms[FrameProfiler::HistoryFence] +
                   ms[FrameProfiler::Acquire] + ms[FrameProfiler::Present];
    double measured = 0.0;
    for (size_t phase = 1; phase < FrameProfiler::PhaseCount; ++phase) measured += ms[phase];
    std::ostringstream title;
    title << std::fixed << std::setprecision(1) << "tanks | " << 1000.0 / ms[FrameProfiler::Frame]
          << " FPS | avg " << ms[FrameProfiler::Frame] << " ms | p99 " << stats.p99
          << " | wait " << waits;
    if (gpuTimingInitialized_) title << " | GPU " << gpuTotalMs_;
    title << " | draws " << std::setprecision(0) << stats.mean.draws;
    glfwSetWindowTitle(window_, title.str().c_str());

    std::ostringstream report;
    report << std::fixed << std::setprecision(2)
           << "PERF (last " << stats.count << " frames, " << swapchain_->extent().width << 'x'
           << swapchain_->extent().height << ") frame ms: avg " << ms[FrameProfiler::Frame]
           << ", p95 " << stats.p95 << ", p99 " << stats.p99 << ", worst " << stats.worst
           << "\n  CPU ms: simulation " << ms[FrameProfiler::Simulation]
           << ", visibility/upload " << ms[FrameProfiler::Visibility]
           << ", TLAS gather " << ms[FrameProfiler::TlasGather]
           << ", recording " << ms[FrameProfiler::Recording]
           << ", submit " << ms[FrameProfiler::Submit]
           << ", other " << std::max(0.0, ms[FrameProfiler::Frame] - measured)
           << "\n  wait/API ms: slot fence " << ms[FrameProfiler::FrameFence]
           << ", history fence " << ms[FrameProfiler::HistoryFence]
           << ", acquire " << ms[FrameProfiler::Acquire]
           << ", present " << ms[FrameProfiler::Present];
    if (gpuTimingInitialized_) {
        report << "\n  GPU ms (async EMA): total " << gpuTotalMs_ << ", TLAS " << gpuTlasMs_
               << ", tree shadows " << gpuTreeShadowMs_ << ", terrain/sky " << gpuTerrainMs_ << ", foreground " << gpuForegroundMs_
               << ", scenery " << gpuSceneryMs_ << ", effects " << gpuEffectsMs_
               << ", HUD/end " << gpuHudMs_
               << "\n  scenery GPU ms (async EMA, subsets): bark " << gpuTreeBarkMs_
               << ", foliage depth " << gpuFoliageDepthMs_ << ", foliage lighting " << gpuFoliageLightingMs_
               << ", other props " << gpuOtherSceneryMs_;
    }
    report << "\n  counts (window mean): draws " << stats.mean.draws
           << ", visible props " << stats.mean.visibleProps
           << ", TLAS instances " << stats.mean.tlasInstances
           << ", TLAS rebuilds/frame " << stats.mean.tlasRebuilds
           << ", tree reflection triangles " << stats.mean.treeReflectionTriangles
           << ", tree triangles/pass " << stats.mean.treeTriangles << '\n';
    std::cout << report.str() << std::flush;
}

void Application::applyReferenceCamera() {
    glm::vec3 target;
    glm::vec3 offset;
    if (referenceView_ == "tank") {
        target = tank_->position() + glm::vec3(0.0f, 1.1f, 0.0f);
        offset = {6.2f, 2.8f, -7.5f};
    } else if (referenceView_ == "tank-side") {
        target = tank_->position() + glm::vec3(0.0f, 0.95f, 0.45f);
        offset = {7.8f, 1.0f, 0.0f};
    } else if (referenceView_ == "tank-front") {
        target = tank_->position() + glm::vec3(0.0f, 1.1f, 0.5f);
        offset = {5.5f, 2.4f, 7.5f};
    } else if (referenceView_ == "tank-rear") {
        target = tank_->position() + glm::vec3(0.0f, 0.95f, -0.5f);
        offset = {0.0f, 1.2f, -7.8f};
    } else if (referenceView_ == "tank-top") {
        target = tank_->position() + glm::vec3(0.0f, 0.8f, 0.4f);
        // Tiny horizontal offset avoids a singular world-up/look direction.
        offset = {0.01f, 5.0f, 0.0f};
    } else if (referenceView_ == "opponent" && hasOpponent_) {
        // Same close-up 3/4 framing as "tank", aimed at the opponent instead
        // -- verifies its distinct camo scheme and that it renders/shadows
        // consistently with the player tank (see PLAN.md's "Opponent tank"
        // item acceptance).
        target = opponentTank_->position() + glm::vec3(0.0f, 1.1f, 0.0f);
        offset = {6.2f, 2.8f, -7.5f};
    } else if (referenceView_ == "terrain") {
        // Fixed world pose for comparing generation settings. Spawn and water
        // selection can move between resolutions, so neither anchors this view.
        target = {0.0f, 0.0f, 0.0f};
        offset = {-28.0f, 18.0f, -38.0f};
    } else if (referenceView_ == "trees" && !trees_.empty()) {
        const auto& tree = *std::min_element(trees_.begin(),trees_.end(),[&](const auto& a,const auto& b) {
            return glm::distance(a.position,tank_->position()) < glm::distance(b.position,tank_->position());
        });
        // Look from the down-sun side to include the crown and its ground shadow.
        target = tree.position + glm::vec3(-1.2f,.8f,-2.2f)*tree.scale;
        offset = glm::vec3(-4.f,3.f,-7.f)*tree.scale;
    } else if (referenceView_ == "rocks" && !rocks_.empty()) {
        // Close-up on the boulder cluster nearest the tank -- the reference
        // framing for evaluating rock shape/material work.
        const auto& rock = *std::min_element(
            rocks_.begin(), rocks_.end(), [&](const RockInstance& a, const RockInstance& b) {
                return glm::distance(a.position, tank_->position()) <
                       glm::distance(b.position, tank_->position());
            });
        target = rock.position + glm::vec3(0.0f, 0.3f * rock.scale, 0.0f);
        offset = glm::vec3(2.2f, 1.3f, -2.8f) * std::max(rock.scale, 1.0f);
    } else if (referenceView_ == "river") {
        // Outwards along the water where it first crosses the boundary.
        const float edge = boundaryHalfExtent_ - 1.0f;
        glm::vec2 wet(edge, 0.0f), out(1.0f, 0.0f);
        float deepest = 0.0f;
        for (int side = 0; side < 4; ++side)
            for (float t = -edge; t <= edge; t += 1.0f) {
                const glm::vec2 way = side == 0 ? glm::vec2(1, 0) : side == 1 ? glm::vec2(0, 1) : side == 2 ? glm::vec2(-1, 0) : glm::vec2(0, -1);
                const glm::vec2 p = way * edge + glm::vec2(-way.y, way.x) * t;
                const auto level = waterLevelAt(p.x, p.y);
                const float depth = level ? *level - terrain_->heightAt(p.x, p.y) : 0.0f;
                if (depth > deepest) deepest = depth, wet = p, out = way;
            }
        target = glm::vec3(wet.x + out.x * 8.0f, terrain_->heightAt(wet.x, wet.y) + 1.5f, wet.y + out.y * 8.0f);
        offset = glm::vec3(-out.x * 22.0f, 5.5f, -out.y * 22.0f);
    } else if (referenceView_ == "bank") {
        // Low over the wet ground at the water's edge nearest the tank.
        const glm::vec3 from = tank_->position();
        const float edge = boundaryHalfExtent_ - 2.0f;
        auto wet = [&](glm::vec2 p) {
            const auto level = waterLevelAt(p.x, p.y);
            return level && *level > terrain_->heightAt(p.x, p.y);
        };
        glm::vec2 shore(from.x, from.z), out(1.0f, 0.0f);
        bool found = false;
        for (float reach = 1.0f; reach < 2.0f * edge && !found; reach += 0.5f)
            for (int turn = 0; turn < 64 && !found; ++turn) {
                const float angle = float(turn) * 6.2831853f / 64.0f;
                const glm::vec2 way(std::cos(angle), std::sin(angle)), p = glm::vec2(from.x, from.z) + way * reach;
                if (std::max(std::abs(p.x), std::abs(p.y)) > edge || !wet(p)) continue;
                shore = p, out = way, found = true;
            }
        target = glm::vec3(shore.x, terrain_->heightAt(shore.x, shore.y), shore.y);
        offset = glm::vec3(-out.x * 3.2f, 1.3f, -out.y * 3.2f);
    } else if (referenceView_ == "horizon") {
        // Out over the surrounding land, from just inside the boundary.
        float x = boundaryHalfExtent_ - 2.0f;
        target = {x + 10.0f, terrain_->heightAt(x, 0.0f) + 2.2f, 5.0f};
        offset = {-10.0f, 0.8f, -5.0f};
    } else if ((referenceView_ == "farm" && !countrysideFarms_.empty()) || (referenceView_ == "village" && countrysideVillage_)) {
        // From the boundary, looking across to it.
        glm::vec3 site = referenceView_ == "farm" ? countrysideFarms_.front() : *countrysideVillage_;
        const float edge = boundaryHalfExtent_ - 1.0f;
        const glm::vec2 nearest = glm::vec2(site.x, site.z) * edge / std::max(std::abs(site.x), std::abs(site.z));
        glm::vec2 from = nearest;
        float leastHidden = std::numeric_limits<float>::max();
        // The spot on that side with the least of the map in the way.
        for (int k = 0; k < 11; ++k) {
            glm::vec2 p = nearest;
            float& slide = std::abs(site.x) > std::abs(site.z) ? p.y : p.x;
            slide = glm::clamp(slide + (k % 2 ? 1.0f : -1.0f) * ((k + 1) / 2) * 12.0f, -edge, edge);
            const float eye = terrain_->heightAt(p.x, p.y) + 2.2f;
            float hidden = 0.0f;
            for (float t = 0.02f; t < 1.0f; t += 0.02f) {
                const glm::vec2 q = glm::mix(p, glm::vec2(site.x, site.z), t);
                if (std::max(std::abs(q.x), std::abs(q.y)) > 89.0f) break;
                hidden = std::max(hidden, terrain_->heightAt(q.x, q.y) - glm::mix(eye, site.y + 1.0f, t));
            }
            if (hidden < leastHidden - 0.1f) leastHidden = hidden, from = p;
        }
        target = site + glm::vec3(0.0f, 1.0f, 0.0f);
        offset = glm::vec3(from.x, terrain_->heightAt(from.x, from.y) + 2.2f, from.y) - target;
    } else if ((referenceView_ == "hedge" || referenceView_ == "hedge-edge") && !hedges_.empty()) {
        // Along a hedge near the middle of the map, or along one that crosses
        // the boundary, looking out.
        const bool edge = referenceView_ == "hedge-edge";
        auto reach = [](const auto& h) { return std::max(std::abs(h.position.x), std::abs(h.position.z)); };
        const auto& hedge = *std::min_element(hedges_.begin(), hedges_.end(), [&](const auto& a, const auto& b) {
            return edge ? std::abs(reach(a) - boundaryHalfExtent_) < std::abs(reach(b) - boundaryHalfExtent_)
                        : glm::length(a.position) < glm::length(b.position);
        });
        glm::vec3 along = glm::normalize(glm::vec3(hedge.along.x, 0.0f, hedge.along.z));
        if (glm::dot(along, hedge.position) < 0.0f) along = -along;
        const glm::vec3 side(-along.z, 0.0f, along.x);
        target = hedge.position + along * (edge ? 6.0f : 2.0f) + glm::vec3(0.0f, 0.6f, 0.0f);
        const glm::vec3 eye = hedge.position - along * 6.0f + side * 3.4f;
        offset = glm::vec3(eye.x, terrain_->heightAt(eye.x, eye.z) + 2.4f, eye.z) - target;
    } else if (referenceView_ == "meadow") {
        // Down into the grass where a commander would look, for its plants.
        glm::vec2 at = spawnXZ_ + glm::vec2(-6, 9);
        target = {at.x, terrain_->heightAt(at.x, at.y), at.y};
        offset = {-1.4f, 2.0f, -2.8f};
    } else if (referenceView_ == "crags") {
        // The most built-up rock face, from below and to one side.
        if (glm::length(cragDownhill_) > 0.5f) {
            target = cragView_;
            glm::vec2 side(-cragDownhill_.y, cragDownhill_.x), away = cragDownhill_ * 8.0f + side * 3.5f;
            offset = {away.x, 1.5f, away.y};
        }
    } else if (referenceView_ == "props" && !boxes_.empty()) {
        // Close-up on the crate nearest the tank -- the reference framing
        // for evaluating prop materials (crate texture, nearby shrubs/rocks
        // usually land in frame too at this distance).
        const auto& box = *std::min_element(
            boxes_.begin(), boxes_.end(), [&](const Box& a, const Box& b) {
                return glm::distance(a.position, tank_->position()) <
                       glm::distance(b.position, tank_->position());
            });
        target = box.position + glm::vec3(0.0f, 0.3f, 0.0f);
        offset = {2.6f, 1.5f, -3.2f};
    } else if (referenceView_ == "landscape") {
        glm::vec2 at = spawnXZ_ + glm::vec2(0, 25);
        target = {at.x, terrain_->heightAt(at.x, at.y) + 3.0f, at.y};
        offset = {-14.0f, 6.0f, -30.0f};
    } else {
        target = waterReferenceTarget_;
        offset = {3.0f, 6.0f, -5.0f};
    }
    if (terrain_->state().reservation && referenceView_.starts_with("tank")) {
        glm::vec2 forward = glm::normalize(glm::vec2(tank_->forward().x, tank_->forward().z));
        auto rotate = [&](glm::vec3 v) {
            return glm::vec3(forward.y * v.x + forward.x * v.z, v.y, -forward.x * v.x + forward.y * v.z);
        };
        target = tank_->position() + rotate(target - tank_->position());
        offset = rotate(offset);
    }
    glm::vec3 eye = target + offset;
    // The terrain view keeps its fixed XZ pose for matched comparisons, but
    // still clamps above ground: outcrop crags can rise over the historical
    // fixed height, and an underground camera compares nothing.
    eye.y = std::max(eye.y, terrain_->heightAt(eye.x, eye.z) + 2.0f);
    glm::vec3 direction = glm::normalize(target - eye);
    camera_ = Camera(eye, glm::degrees(std::atan2(direction.z, direction.x)),
                     glm::degrees(std::asin(direction.y)));
}

bool Application::isUnderwater(float x, float z) const {
    if (const auto& water = terrain_->state().water) return water->sampleAt(x, z).has_value();
    return WaterGenerator::isUnderwater(legacyWaterField_, x, z);
}

std::optional<float> Application::waterLevelAt(float x, float z) const {
    if (const auto& water = terrain_->state().water) {
        auto sample = water->sampleAt(x, z);
        if (!sample) return std::nullopt;
        return sample->height;
    }
    return WaterGenerator::waterLevelAt(legacyWaterField_, x, z);
}

bool Application::allowsScenery(glm::vec2 center, float radius) const {
    return terrain_->state().allowsScenery(center, radius);
}

bool Application::sameComponentAsSpawn(glm::vec2 xz) const {
    const auto& navigation = terrain_->state().navigation;
    if (!navigation) return true;  // --terrain legacy has no route/component data at all
    int q = navigation->resolution;
    float worldSize = terrain_->worldSize();
    // Same clamp-then-index conversion TerrainSurface::sampleAt uses for
    // world-to-cell lookups, applied to navigation's matching quad grid.
    auto axis = [&](float world) {
        float p = glm::clamp(world, -worldSize * 0.5f, worldSize * 0.5f);
        return std::min(static_cast<int>((p / worldSize + 0.5f) * q), q - 1);
    };
    int32_t component = navigation->component[static_cast<size_t>(axis(xz.y)) * q + axis(xz.x)];
    return component >= 0 && component == static_cast<int32_t>(navigation->spawn->component);
}

glm::vec2 Application::findScenerySpot(std::mt19937& rng, const std::vector<glm::vec2>& placed,
                                        float minDistanceFromSpawns, float minDistanceBetween,
                                        float allowsSceneryRadius, int maxAttempts, bool* found) {
    constexpr float kEdgeMargin = 6.0f;  // keep off the play-area boundary's wall of light
    float half = boundaryHalfExtent_ - kEdgeMargin;
    std::uniform_real_distribution<float> coordDist(-half, half);
    glm::vec2 pos{0.0f, 0.0f};
    *found = false;
    for (int attempt = 0; attempt < maxAttempts; ++attempt) {
        glm::vec2 candidate(coordDist(rng), coordDist(rng));
        pos = candidate;
        bool tooCloseToSpawn = glm::length(candidate - spawnXZ_) < minDistanceFromSpawns ||
            (hasOpponent_ && glm::length(candidate - opponentSpawnXZ_) < minDistanceFromSpawns);
        bool tooCloseToOther =
            std::any_of(placed.begin(), placed.end(), [&](glm::vec2 p) {
                return glm::length(p - candidate) < minDistanceBetween;
            });
        // A basic map has no reservation to keep things out of its river.
        bool wet = false;
        if (!terrain_->state().reservation)
            for (int k = 0; k < 8 && !wet; ++k) {
                const float angle = k * 0.7853982f;
                const glm::vec2 rim = candidate + allowsSceneryRadius * glm::vec2(std::cos(angle), std::sin(angle));
                wet = isUnderwater(rim.x, rim.y) || isUnderwater(candidate.x, candidate.y);
            }
        // A crate in a hedge could not be seen.
        const bool hidden = std::any_of(hedges_.begin(), hedges_.end(), [&](const auto& hedge) {
            return glm::distance(glm::vec2(hedge.position.x, hedge.position.z), candidate) < 1.8f;
        });
        if (tooCloseToSpawn || tooCloseToOther || wet || hidden || !allowsScenery(candidate, allowsSceneryRadius) ||
            !sameComponentAsSpawn(candidate))
            continue;
        *found = true;
        break;
    }
    return pos;
}

void Application::spawnBoxes() {
    constexpr int kBoxCount = 8;
    constexpr float kMinDistanceFromSpawn = 10.0f;
    constexpr float kMinDistanceBetweenBoxes = 6.0f;
    constexpr float kAllowsSceneryRadius = 1.732052f;
    constexpr int kMaxAttemptsPerBox = 2000;  // a map that is mostly lake needs many

    std::mt19937 rng(worldSeed_ ^ 0x201u);
    std::uniform_real_distribution<float> yawDist(0.0f, 6.2831853f);

    // Deal power-ups as a shuffled deck -- every type once, the remainder
    // random -- so a fresh match always has each icon on the field rather
    // than, say, three fuel cans and no aim assist. Only meaningful under
    // --match, but assigned unconditionally: it's the same deterministic
    // RNG stream either way, so free play's crate layout is unchanged.
    std::vector<PowerUpType> deck(kAllPowerUpTypes.begin(), kAllPowerUpTypes.end());
    std::uniform_int_distribution<size_t> typeDist(0, kAllPowerUpTypes.size() - 1);
    while (deck.size() < static_cast<size_t>(kBoxCount)) deck.push_back(kAllPowerUpTypes[typeDist(rng)]);
    std::shuffle(deck.begin(), deck.end(), rng);

    std::vector<glm::vec2> placed;
    for (int i = 0; i < kBoxCount; ++i) {
        bool found = false;
        glm::vec2 pos = findScenerySpot(rng, placed, kMinDistanceFromSpawn, kMinDistanceBetweenBoxes,
                                         kAllowsSceneryRadius, kMaxAttemptsPerBox, &found);
        if (!found && terrain_->state().reservation) throw std::runtime_error("no safe box placement for selected terrain");
        placed.push_back(pos);

        Box box;
        box.size = 2.0f;
        box.position = glm::vec3(pos.x, terrain_->heightAt(pos.x, pos.y) + box.size * 0.5f, pos.y);
        box.up = terrain_->normalAt(pos.x, pos.y);
        box.yaw = yawDist(rng);
        box.powerUp = deck[static_cast<size_t>(i)];
        boxes_.push_back(box);
    }
}

void Application::spawnTrees() {
    if (terrain_->state().reservation) {
        float radius = .17f;
        for (const auto& mesh : treeBarkMeshes_) radius = std::max(radius, mesh->horizontalBoundingRadius());
        trees_ = TerrainRuntime::placeTrees(terrain_->state(), worldSeed_, int(treeBarkMeshes_.size()), radius);
        return;
    }
    constexpr int kTreeCount = 100;
    constexpr float kEdgeMargin = 3.0f;
    constexpr float kMinDistanceFromSpawn = 8.0f;
    constexpr float kMinDistanceBetweenTrees = 3.0f;
    constexpr int kMaxAttemptsPerTree = 60;

    std::mt19937 rng(worldSeed_ ^ 0x302u);
    float half = terrain_->worldSize() * 0.5f - kEdgeMargin;
    std::uniform_real_distribution<float> coordDist(-half, half);
    std::uniform_real_distribution<float> yawDist(0.0f, 6.2831853f);
    std::uniform_real_distribution<float> unitDist(0.0f, 1.0f);
    std::uniform_int_distribution<int> variantDist(0, static_cast<int>(treeBarkMeshes_.size()) - 1);

    // Legacy twin of TerrainRuntime::placeTrees's grove clustering: tight
    // coppices sharing a dominant species and stature, loners in the clearings.
    struct Grove { glm::vec2 center; float radius, statureBias; int variant; };
    std::vector<Grove> groves;
    float totalWeight = 0.0f;
    for (int g = 0; g < 7; ++g) {
        glm::vec2 center(coordDist(rng), coordDist(rng));
        for (int attempt = 0; attempt < 24; ++attempt) {
            if (!isUnderwater(center.x, center.y) && terrain_->normalAt(center.x, center.y).y > 0.9f) break;
            center = {coordDist(rng), coordDist(rng)};
        }
        groves.push_back({center, 3.5f + 5.0f * unitDist(rng), 0.2f * unitDist(rng) - 0.1f, variantDist(rng)});
        totalWeight += groves.back().radius * groves.back().radius;
    }
    auto pickGrove = [&]() -> const Grove* {
        float pick = unitDist(rng) * totalWeight;
        for (const auto& grove : groves)
            if ((pick -= grove.radius * grove.radius) <= 0.0f) return &grove;
        return &groves.back();
    };

    std::vector<glm::vec2> placed;
    for (int i = 0; i < kTreeCount; ++i) {
        const Grove* home = unitDist(rng) < 0.88f ? pickGrove() : nullptr;
        glm::vec2 pos{0.0f, 0.0f};
        for (int attempt = 0; attempt < kMaxAttemptsPerTree; ++attempt) {
            // The last few attempts go blind uniform, matching the historical
            // permissive fallback that always yields a position.
            bool blind = attempt >= kMaxAttemptsPerTree - 8;
            glm::vec2 candidate;
            if (home && !blind) {
                float spread = home->radius * (1.0f + attempt * 0.03f);
                float away = spread * std::pow(unitDist(rng), 0.7f), angle = yawDist(rng);
                candidate = home->center + away * glm::vec2(std::cos(angle), std::sin(angle));
                if (std::abs(candidate.x) > half || std::abs(candidate.y) > half) continue;
            } else {
                candidate = {coordDist(rng), coordDist(rng)};
            }
            bool tooCloseToSpawn = glm::length(candidate - spawnXZ_) < kMinDistanceFromSpawn;
            bool tooCloseToOther = std::any_of(placed.begin(), placed.end(), [&](glm::vec2 p) {
                return glm::length(p - candidate) < kMinDistanceBetweenTrees;
            });
            bool underwater = isUnderwater(candidate.x, candidate.y);
            bool steep = terrain_->normalAt(candidate.x, candidate.y).y < 0.81f;
            pos = candidate;
            if (!tooCloseToSpawn && !tooCloseToOther && !underwater && !steep) break;
            if (blind) home = nullptr; // rescued uniformly: style it as a loner
        }
        placed.push_back(pos);

        TreeInstance tree;
        tree.position = glm::vec3(pos.x, terrain_->heightAt(pos.x, pos.y), pos.y);
        tree.yaw = yawDist(rng);
        tree.scale = home ? 1.1f + home->statureBias + 0.4f * unitDist(rng) - 0.2f
                          : 1.0f + 0.4f * unitDist(rng);
        tree.meshVariant = home && unitDist(rng) < 0.7f ? home->variant : variantDist(rng);
        trees_.push_back(tree);
    }
}

void Application::buildGroundFields() {
    // Generated rock/moisture/sediment classification in RGB. A map without
    // any binds one zero texel, which leaves basic.frag's analytic
    // height/slope rules in charge.
    std::vector<uint8_t> pixels(4, 0);
    uint32_t size = 1;
    if (const auto& fields = terrain_->state().materials) {
        size = 512;
        pixels.assign(size_t(size) * size * 4, 0);
        // What has fallen from the trees: broad leaves, and pine needles.
        std::vector<glm::vec2> bare(size_t(size) * size, glm::vec2(1.0f));
        const float cell = fields->worldSize / (size - 1);
        for (const auto& tree : trees_) {
            const bool pine = tree.meshVariant / 2 == static_cast<int>(TreeGenerator::Species::Pine);
            const float reach = (pine ? 2.8f : 3.6f) * tree.scale;
            const glm::vec2 centre = glm::vec2(tree.position.x, tree.position.z) / cell + (size - 1) * 0.5f;
            const int cells = static_cast<int>(std::ceil(reach / cell)), last = static_cast<int>(size) - 1;
            for (int y = std::max(int(centre.y) - cells, 0); y <= std::min(int(centre.y) + cells + 1, last); ++y)
                for (int x = std::max(int(centre.x) - cells, 0); x <= std::min(int(centre.x) + cells + 1, last); ++x) {
                    const float away = glm::distance(glm::vec2(x, y), centre) * cell / reach;
                    bare[size_t(y) * size + x][pine] *= 1.0f - 0.80f * (1.0f - glm::smoothstep(0.20f, 1.0f, away));
                }
        }
        auto encode = [](float value) {
            return static_cast<uint8_t>(std::lround(glm::clamp(value, 0.0f, 1.0f) * 255.0f));
        };
        for (uint32_t y = 0; y < size; ++y)
            for (uint32_t x = 0; x < size; ++x) {
                const float worldX = (static_cast<float>(x) / (size - 1) - 0.5f) * fields->worldSize;
                const float worldZ = (static_cast<float>(y) / (size - 1) - 0.5f) * fields->worldSize;
                uint8_t* pixel = &pixels[(size_t(y) * size + x) * 4];
                pixel[0] = encode(fields->rockAt(worldX, worldZ));
                pixel[1] = encode(fields->moistureAt(worldX, worldZ));
                pixel[2] = encode(fields->sedimentAt(worldX, worldZ));
                // 0.75 is none; see leafLitter in ground_cover.glsl.
                const glm::vec2 fallen = 1.0f - bare[size_t(y) * size + x];
                pixel[3] = encode(0.75f + 0.25f * (fallen.x - fallen.y));
            }
    }
    terrainFieldTexture_ = std::make_unique<Texture>(
        Texture::fromPixels(*context_, *commands_, size, size, pixels, /*repeat=*/false));
    // Terrain draws read their materials from the ground arrays instead of a
    // texture of their own.
    terrainMaterialSet_ = pipeline_->allocateMaterialDescriptorSet(*whiteTexture_, terrainControlTexture_.get(),
                                                                    terrainFieldTexture_.get());
}

void Application::spawnRocks() {
    // Cluster/rock counts kept in check against the scene's TLAS instance
    // capacity (SceneAccelerationStructure::kMaxInstances = 576): worst case
    // here is 16*6=96 rocks; combined with trees (100*3=300 instances at
    // most: bark, crown hull, and a reflection proxy for near trees) and the
    // terrain/tank/boxes/shells baseline (well under 30), plus 160 animated
    // gear instances, leaves headroom under the cap.
    constexpr int kClusterCount = 16;
    constexpr float kEdgeMargin = 3.0f;
    constexpr float kMinDistanceFromSpawn = 6.0f;
    constexpr float kMinDistanceBetweenClusters = 6.0f;
    constexpr int kMaxAttemptsPerCluster = 30;
    constexpr int kMinRocksPerCluster = 3;
    constexpr int kMaxRocksPerCluster = 6;
    constexpr float kClusterRadius = 2.2f;
    constexpr float kEmbedDepth = 0.15f;  // sinks each rock in slightly so it reads as grounded, not floating

    std::mt19937 rng(worldSeed_ ^ 0x403u);
    float half = terrain_->worldSize() * 0.5f - kEdgeMargin;
    std::uniform_real_distribution<float> coordDist(-half, half);
    std::uniform_real_distribution<float> yawDist(0.0f, 6.2831853f);
    std::uniform_real_distribution<float> scaleDist(0.5f, 1.3f);
    std::uniform_real_distribution<float> offsetDist(-kClusterRadius, kClusterRadius);
    std::uniform_int_distribution<int> countDist(kMinRocksPerCluster, kMaxRocksPerCluster);
    // The pool is rounded cobbles then angular scree twins (see initialize);
    // each cluster picks one form so it reads as a single local geology.
    const int rockForms = static_cast<int>(rockMeshes_.size()) / 2;
    std::uniform_int_distribution<int> variantDist(0, rockForms - 1);

    std::vector<glm::vec2> clusterCenters;
    for (int c = 0; c < kClusterCount; ++c) {
        glm::vec2 center{0.0f, 0.0f};
        bool found = false;
        for (int attempt = 0; attempt < kMaxAttemptsPerCluster; ++attempt) {
            glm::vec2 candidate(coordDist(rng), coordDist(rng));
            bool tooCloseToSpawn = glm::length(candidate - spawnXZ_) < kMinDistanceFromSpawn;
            bool tooCloseToOther =
                std::any_of(clusterCenters.begin(), clusterCenters.end(), [&](glm::vec2 p) {
                    return glm::length(p - candidate) < kMinDistanceBetweenClusters;
                });
            bool underwater = isUnderwater(candidate.x, candidate.y);
            center = candidate;
            if (!tooCloseToSpawn && !tooCloseToOther && !underwater && allowsScenery(candidate, 0)) {
                // Generated terrain: prefer exposed rock and deposition bars,
                // so the loose clusters agree with the material below them.
                // Late attempts accept any legal spot rather than starving.
                if (const auto& materials = terrain_->state().materials;
                    materials && attempt < kMaxAttemptsPerCluster - 6) {
                    float exposure = std::max(materials->rockAt(candidate.x, candidate.y),
                                              materials->sedimentAt(candidate.x, candidate.y));
                    std::uniform_real_distribution<float> unitDist(0.0f, 1.0f);
                    if (unitDist(rng) > 0.15f + exposure) continue;
                }
                found = true;
                break;
            }
        }
        if (!found && terrain_->state().reservation) continue;
        clusterCenters.push_back(center);

        // Fresh scree on exposed/eroded ground; rounded water-worn cobbles
        // near deposition and everywhere on legacy terrain.
        int formBase = 0;
        if (const auto& materials = terrain_->state().materials) {
            float rock = materials->rockAt(center.x, center.y);
            if (rock > 0.3f && rock >= materials->sedimentAt(center.x, center.y))
                formBase = rockForms;
        }

        int rockCount = countDist(rng);
        for (int r = 0; r < rockCount; ++r) {
            glm::vec2 pos = center + glm::vec2(offsetDist(rng), offsetDist(rng));
            // Individual rocks within a cluster can still land in water even
            // when the cluster center didn't -- just skip that one rock
            // rather than rejecting/relocating the whole cluster.
            if (isUnderwater(pos.x, pos.y)) continue;

            RockInstance rock;
            rock.position =
                glm::vec3(pos.x, terrain_->heightAt(pos.x, pos.y) - kEmbedDepth, pos.y);
            rock.yaw = yawDist(rng);
            rock.scale = scaleDist(rng);
            rock.meshVariant = formBase + variantDist(rng);
            float radius = rockMeshes_.at(rock.meshVariant)->horizontalBoundingRadius() * rock.scale;
            if (!allowsScenery(pos, radius) || (terrain_->state().reservation &&
                glm::length(pos - spawnXZ_) < kMinDistanceFromSpawn + radius)) continue;
            rocks_.push_back(rock);
        }
    }
}

void Application::buildCrags() {
    CragGeometry::Ground ground;
    ground.halfSize = terrain_->worldSize() * 0.5f;
    ground.height = [this](float x, float z) { return terrain_->heightAt(x, z); };
    ground.normal = [this](float x, float z) { return terrain_->normalAt(x, z); };
    ground.bare = [this](float x, float z) {
        // The same two causes of bare rock as ground_cover.glsl.
        const auto& materials = terrain_->state().materials;
        float steepness = glm::smoothstep(0.32f, 0.62f, 1.0f - terrain_->normalAt(x, z).y);
        return std::max(materials ? materials->rockAt(x, z) : 0.0f, steepness);
    };
    ground.allowed = [this](glm::vec2 at, float radius) {
        return !isUnderwater(at.x, at.y) && allowsScenery(at, radius) && glm::length(at - spawnXZ_) > 6.0f + radius;
    };
    CragGeometry::Crags crags = CragGeometry::build(ground, worldSeed_);
    cragView_ = crags.best;
    cragDownhill_ = crags.downhill;
    cragChunks_ = std::move(crags.chunks);
    cragTriangles_ = {};
    for (uint32_t index : crags.mesh.indices) cragTriangles_.push_back(crags.mesh.vertices[index].position);
    if (!crags.mesh.indices.empty())
        cragMesh_ = std::make_unique<Mesh>(*context_, *commands_, crags.mesh.vertices, crags.mesh.indices);

    // Fallen blocks join the boulders, and the smaller ones the loose stones,
    // so they stop tanks and shells in the same way. Only boulders are traced
    // by rays, and those have limited room.
    constexpr size_t kMostBoulders = 40;
    constexpr float kBoulderScale = 0.35f;
    const int forms = static_cast<int>(rockMeshes_.size()) / 2;
    size_t boulders = 0, stones = 0;
    for (size_t i = 0; i < crags.fallen.size(); ++i) {
        const auto& fallen = crags.fallen[i];
        const bool boulder = fallen.scale >= kBoulderScale;
        if (boulder && boulders >= kMostBoulders) continue;
        RockInstance rock;
        rock.meshVariant = forms + static_cast<int>(i % static_cast<size_t>(forms));
        rock.yaw = fallen.yaw;
        rock.scale = fallen.scale;
        rock.position = {fallen.position.x,
                         terrain_->heightAt(fallen.position.x, fallen.position.y) - 0.12f * fallen.scale,
                         fallen.position.y};
        const float radius = rockMeshes_.at(rock.meshVariant)->horizontalBoundingRadius() * rock.scale;
        if (!ground.allowed(fallen.position, radius)) continue;
        if (hasOpponent_ && glm::length(fallen.position - opponentSpawnXZ_) < 6.0f + radius) continue;
        const bool overlaps = std::any_of(rocks_.begin(), rocks_.end(), [&](const RockInstance& other) {
            return glm::length(glm::vec2(other.position.x, other.position.z) - fallen.position) <
                   0.9f * (other.scale + rock.scale);
        });
        const bool onCrate = std::any_of(boxes_.begin(), boxes_.end(), [&](const Box& box) {
            return glm::length(glm::vec2(box.position.x, box.position.z) - fallen.position) < box.size + radius;
        });
        const bool onTree = std::any_of(trees_.begin(), trees_.end(), [&](const TreeInstance& tree) {
            return glm::length(glm::vec2(tree.position.x, tree.position.z) - fallen.position) < 0.4f + radius;
        });
        if (overlaps || onCrate || onTree) continue;
        (boulder ? rocks_ : smallRocks_).push_back(rock);
        ++(boulder ? boulders : stones);
    }
    std::cout << "Crags: " << crags.ledges << " ledges, " << crags.mesh.indices.size() / 3 << " triangles in "
              << cragChunks_.size() << " chunks; " << boulders << " fallen boulders, " << stones << " stones\n";
}

void Application::plantHedges() {
    auto near = [](glm::vec2 p, glm::vec3 other, float distance) {
        return glm::distance(p, glm::vec2(other.x, other.z)) < distance;
    };
    auto free = [&](glm::vec2 p) {
        if (glm::distance(p, spawnXZ_) < 7.0f || (hasOpponent_ && glm::distance(p, opponentSpawnXZ_) < 7.0f)) return false;
        for (int k = 0; k < 8; ++k) {
            const float angle = k * 0.7853982f;
            const glm::vec2 bank = p + 1.6f * glm::vec2(std::cos(angle), std::sin(angle));
            if (isUnderwater(bank.x, bank.y)) return false;
        }
        if (const auto& materials = terrain_->state().materials; materials && materials->rockAt(p.x, p.y) > 0.35f) return false;
        // Trees may stand in a hedge, and often do.
        for (const auto& box : boxes_) if (near(p, box.position, 2.0f)) return false;
        for (const auto& rock : rocks_) if (near(p, rock.position, 0.9f + 0.7f * rock.scale)) return false;
        for (const auto& shrub : shrubs_) if (near(p, shrub.position, 0.9f)) return false;
        return true;
    };
    hedges_ = Hedgerows::plan(worldSeed_, terrain_->worldSize() * 0.5f,
                              [&](glm::vec2 p) { return terrain_->heightAt(p.x, p.y); }, free, hedgeJoins_);
    std::cout << "Hedge: " << hedges_.size() * Hedgerows::kSpacing << " units in " << hedges_.size() << " pieces\n";
}

void Application::spawnShrubs() {
    constexpr int kShrubCount = 140;
    constexpr float kEdgeMargin = 3.0f;
    constexpr float kMinDistanceFromSpawn = 6.0f;
    constexpr float kMinDistanceBetweenShrubs = 2.0f;
    constexpr int kMaxAttemptsPerShrub = 20;

    std::mt19937 rng(worldSeed_ ^ 0x605u);
    float half = terrain_->worldSize() * 0.5f - kEdgeMargin;
    std::uniform_real_distribution<float> coordDist(-half, half);
    std::uniform_real_distribution<float> yawDist(0.0f, 6.2831853f);
    std::uniform_real_distribution<float> scaleDist(0.7f, 1.3f);
    std::uniform_int_distribution<int> variantDist(0, PlantGeometry::kShrubVariants - 1);

    float shrubRadius = 0;
    for (const auto& mesh : shrubMeshes_) shrubRadius = std::max(shrubRadius, mesh->horizontalBoundingRadius());
    shrubRadius *= 1.3f;
    std::vector<glm::vec2> placed;
    for (int i = 0; i < kShrubCount; ++i) {
        glm::vec2 pos{0.0f, 0.0f};
        bool found = false;
        for (int attempt = 0; attempt < kMaxAttemptsPerShrub; ++attempt) {
            glm::vec2 candidate(coordDist(rng), coordDist(rng));
            bool tooCloseToSpawn = glm::length(candidate - spawnXZ_) < kMinDistanceFromSpawn;
            bool tooCloseToOther = std::any_of(placed.begin(), placed.end(), [&](glm::vec2 p) {
                return glm::length(p - candidate) < kMinDistanceBetweenShrubs;
            });
            bool underwater = isUnderwater(candidate.x, candidate.y);
            if (tooCloseToSpawn || tooCloseToOther || underwater || !allowsScenery(candidate, shrubRadius)) continue;
            // Generated terrain: shrubs root in soil, not exposed rock, and
            // favour damp ground. Late attempts accept any legal spot.
            if (const auto& materials = terrain_->state().materials; materials && attempt < kMaxAttemptsPerShrub - 5) {
                float rock = materials->rockAt(candidate.x, candidate.y);
                float moisture = materials->moistureAt(candidate.x, candidate.y);
                std::uniform_real_distribution<float> unitDist(0.0f, 1.0f);
                if (unitDist(rng) > 0.45f + moisture * 0.55f - rock) continue;
            }
            pos = candidate;
            found = true;
            break;
        }
        // Unlike trees/rocks (which fall back to placing wherever the last
        // attempt landed), just skip this one -- a shrub or two short of
        // kShrubCount is invisible; forcing a placement that failed every
        // rejection check isn't worth the risk of landing in water.
        if (!found) continue;
        placed.push_back(pos);

        ShrubInstance shrub;
        shrub.position = glm::vec3(pos.x, terrain_->heightAt(pos.x, pos.y), pos.y);
        shrub.yaw = yawDist(rng);
        shrub.scale = scaleDist(rng);
        shrub.meshVariant = variantDist(rng);
        shrubs_.push_back(shrub);
    }
}

void Application::spawnSmallRocks() {
    // Small decorative scree/pebbles, concentrated wherever the rendered
    // terrain is gravel -- NOT
    // added to the ray-traced TLAS (see gatherRayTracingInstances' comment
    // on debris/track marks for the same reasoning: numerous and small
    // enough that individually shadow-casting each one isn't worth the TLAS
    // churn). That's what actually lets this be "lots" without threatening
    // SceneAccelerationStructure::kMaxInstances -- the ray-traced rocks_
    // pool above is deliberately kept small for exactly that budget reason.
    //
    // Scanned over a grid rather than randomly scattered like trees/rocks/
    // shrubs above. terrainGravelAmount mirrors basic.frag's noisy low-area
    // and steep-slope blend, so the geometry follows the visible material
    // rather than merely assuming every gravel patch is a steep bank.
    constexpr float kGridStep = 2.5f;
    constexpr float kMinGravelAmount = 0.55f;
    constexpr float kEdgeMargin = 3.0f;
    constexpr float kMinDistanceFromSpawn = 5.0f;
    constexpr float kJitter = kGridStep * 0.5f;
    // Not every qualifying cell spawns rocks, and jitter jitters the
    // position within the cell -- both so this reads as scattered scree
    // rather than a visibly regular grid.
    constexpr float kSpawnChance = 0.72f;

    std::mt19937 rng(worldSeed_ ^ 0x706u);
    std::uniform_real_distribution<float> jitterDist(-kJitter, kJitter);
    std::uniform_real_distribution<float> yawDist(0.0f, 6.2831853f);
    std::uniform_real_distribution<float> scaleDist(0.08f, 0.22f);
    std::uniform_real_distribution<float> chanceDist(0.0f, 1.0f);
    std::uniform_int_distribution<int> countDist(2, 5);
    std::uniform_int_distribution<int> variantDist(0, static_cast<int>(rockMeshes_.size()) - 1);

    float half = terrain_->worldSize() * 0.5f - kEdgeMargin;
    for (float gx = -half; gx <= half; gx += kGridStep) {
        for (float gz = -half; gz <= half; gz += kGridStep) {
            if (glm::length(glm::vec2(gx, gz) - spawnXZ_) < kMinDistanceFromSpawn) continue;
            if (terrainGravelAmount(*terrain_, gx, gz) < kMinGravelAmount) continue;
            if (chanceDist(rng) > kSpawnChance) continue;

            int count = countDist(rng);
            for (int k = 0; k < count; ++k) {
                float px = gx + jitterDist(rng);
                float pz = gz + jitterDist(rng);
                if (isUnderwater(px, pz)) continue;

                RockInstance rock;
                rock.position = glm::vec3(px, terrain_->heightAt(px, pz) - 0.05f, pz);
                rock.yaw = yawDist(rng);
                rock.scale = scaleDist(rng);
                rock.meshVariant = variantDist(rng);
                float radius = smallRockMeshes_.at(rock.meshVariant)->horizontalBoundingRadius() * rock.scale;
                if (!allowsScenery({px, pz}, radius) || (terrain_->state().reservation &&
                    glm::length(glm::vec2(px, pz) - spawnXZ_) < kMinDistanceFromSpawn + radius)) continue;
                smallRocks_.push_back(rock);
            }
        }
    }
}

void Application::spawnReeds() {
    // Reeds and rushes fringe the generated shoreline: dry ground right at
    // the water's edge on gentle banks, thinned by the same moisture field
    // the ground shading uses. Reeds are drive-through vegetation with no
    // collision obstacle.
    const auto& state = terrain_->state();
    if (!state.materials) return;
    constexpr float kMinShoreDistance = 0.06f;  // dry, not standing in water
    constexpr float kMaxShoreDistance = 1.25f;  // world units of fringed bank
    constexpr float kMaxSteepness = 0.22f;
    constexpr float kMinDistanceFromSpawn = 6.0f;
    constexpr float kEdgeMargin = 3.0f;

    std::mt19937 rng(worldSeed_ ^ 0xb17u);
    std::uniform_real_distribution<float> unitDist(0.0f, 1.0f);
    std::uniform_real_distribution<float> jitterDist(-0.9f, 0.9f);
    std::uniform_real_distribution<float> yawDist(0.0f, 6.2831853f);
    std::uniform_real_distribution<float> scaleDist(0.8f, 1.3f);
    std::uniform_int_distribution<int> variantDist(0, PlantGeometry::kReedVariants - 1);
    float half = terrain_->worldSize() * 0.5f - kEdgeMargin;
    // One thinned candidate per shoreline contour segment: segment density
    // already tracks bank length, so the fringe follows the actual shore
    // instead of a grid hunting for water.
    if (!state.water) {
        // Basic maps have no shoreline to follow: try the dry ground beside
        // each flooded point, in stands with gaps between them.
        const int n = legacyWaterField_.resolution;
        const float spacing = legacyWaterField_.worldSize / static_cast<float>(n - 1);
        for (int z = 1; z < n - 1; ++z)
            for (int x = 1; x < n - 1; ++x) {
                const size_t i = static_cast<size_t>(z) * n + x;
                if (legacyWaterField_.submerged[i] ||
                    !(legacyWaterField_.submerged[i - 1] || legacyWaterField_.submerged[i + 1] ||
                      legacyWaterField_.submerged[i - n] || legacyWaterField_.submerged[i + n])) continue;
                const glm::vec2 pos = (glm::vec2(x, z) - static_cast<float>(n - 1) * 0.5f) * spacing +
                                      0.4f * glm::vec2(jitterDist(rng), jitterDist(rng));
                const float stand = terrainValueNoise(pos * 0.13f + glm::vec2(7.7f, 31.4f));
                if (unitDist(rng) > 0.75f * glm::smoothstep(0.42f, 0.68f, stand)) continue;
                if (std::max(std::abs(pos.x), std::abs(pos.y)) > half || glm::length(pos - spawnXZ_) < kMinDistanceFromSpawn ||
                    1.0f - terrain_->contactNormalAt(pos.x, pos.y).y > kMaxSteepness ||
                    state.materials->sedimentAt(pos.x, pos.y) > 0.6f) continue;
                reeds_.push_back({glm::vec3(pos.x, terrain_->heightAt(pos.x, pos.y), pos.y), yawDist(rng), scaleDist(rng), variantDist(rng)});
            }
        return;
    }
    for (const auto& shore : state.water->shores()) {
        if (unitDist(rng) > 0.35f) continue;
        glm::vec2 pos = (shore.a + shore.b) * 0.5f + glm::vec2(jitterDist(rng), jitterDist(rng));
        if (std::abs(pos.x) > half || std::abs(pos.y) > half) continue;
        if (glm::length(pos - spawnXZ_) < kMinDistanceFromSpawn) continue;
        auto shoreDistance = state.water->shorelineDistanceAt(pos.x, pos.y);
        if (!shoreDistance || *shoreDistance < kMinShoreDistance || *shoreDistance > kMaxShoreDistance)
            continue;
        if (1.0f - terrain_->contactNormalAt(pos.x, pos.y).y > kMaxSteepness) continue;
        if (unitDist(rng) > 0.35f + state.materials->moistureAt(pos.x, pos.y) * 0.65f) continue;
        ReedInstance reed;
        reed.position = glm::vec3(pos.x, terrain_->heightAt(pos.x, pos.y), pos.y);
        reed.yaw = yawDist(rng);
        reed.scale = scaleDist(rng);
        reed.meshVariant = variantDist(rng);
        // Radius 0: reeds may overhang the waterline like real rushes; the
        // wet-centre and route-reservation checks still apply.
        if (!allowsScenery(pos, 0)) continue;
        reeds_.push_back(reed);
    }
}

void Application::spawnWeeds() {
    // Each kind where it would really grow, a patch at a time: ferns in the
    // shade of trees, nettles at the edge of it and along the hedge, thistles
    // out in the open grass, and docks wherever the ground is damper. All are
    // driven straight through.
    std::mt19937 rng(worldSeed_ ^ 0x8d3u);
    std::uniform_real_distribution<float> unit(0.0f, 1.0f);
    const float half = terrain_->worldSize() * 0.5f - 2.0f;
    auto range = [&](float low, float high) { return low + (high - low) * unit(rng); };
    auto away = [&](glm::vec2 from, float low, float high) {
        const float angle = range(0.0f, 6.2831853f);
        return from + range(low, high) * glm::vec2(std::cos(angle), std::sin(angle));
    };
    auto near = [](glm::vec2 p, glm::vec3 other, float distance) {
        return glm::distance(p, glm::vec2(other.x, other.z)) < distance;
    };
    auto treeWithin = [&](glm::vec2 p, float distance) {
        return std::any_of(trees_.begin(), trees_.end(), [&](const auto& tree) { return near(p, tree.position, distance * tree.scale); });
    };
    auto plant = [&](PlantGeometry::Weed kind, glm::vec2 centre, int count, float spread) {
        for (int i = 0; i < count; ++i) {
            const glm::vec2 p = away(centre, 0.0f, spread);
            const float scale = range(0.78f, 1.22f), yaw = range(0.0f, 6.2831853f);
            const int variant = static_cast<int>(kind) * 2 + (unit(rng) < 0.5f ? 0 : 1);
            if (std::max(std::abs(p.x), std::abs(p.y)) > half || near(p, {spawnXZ_.x, 0.0f, spawnXZ_.y}, 4.0f) ||
                (hasOpponent_ && near(p, {opponentSpawnXZ_.x, 0.0f, opponentSpawnXZ_.y}, 4.0f))) continue;
            if (isUnderwater(p.x, p.y) || terrainGravelAmount(*terrain_, p.x, p.y) > 0.35f || !allowsScenery(p, 0.0f) ||
                terrain_->normalAt(p.x, p.y).y < 0.84f) continue;
            auto blocked = [&](const auto& things, float distance) {
                return std::any_of(things.begin(), things.end(), [&](const auto& t) { return near(p, t.position, distance * t.scale); });
            };
            if (treeWithin(p, 0.30f) || blocked(rocks_, 0.55f) || blocked(shrubs_, 0.50f) || blocked(weeds_, 0.26f) ||
                std::any_of(boxes_.begin(), boxes_.end(), [&](const auto& box) { return near(p, box.position, 0.8f * box.size); }) ||
                std::any_of(hedges_.begin(), hedges_.end(), [&](const auto& hedge) { return near(p, hedge.position, 0.75f); })) continue;
            weeds_.push_back({glm::vec3(p.x, terrain_->heightAt(p.x, p.y) - 0.01f, p.y), yaw, scale, variant});
        }
    };
    using PlantGeometry::Weed;
    for (const auto& tree : trees_) {
        const glm::vec2 trunk(tree.position.x, tree.position.z);
        if (unit(rng) < 0.55f) plant(Weed::Fern, away(trunk, 0.5f, 1.5f), 1 + int(range(0.0f, 3.0f)), 0.9f);
        if (unit(rng) < 0.22f) plant(Weed::Nettle, away(trunk, 1.5f, 2.6f), 3 + int(range(0.0f, 4.0f)), 0.8f);
    }
    for (const auto& hedge : hedges_)
        if (unit(rng) < 0.16f) plant(Weed::Nettle, away({hedge.position.x, hedge.position.z}, 0.8f, 1.2f), 2 + int(range(0.0f, 3.0f)), 0.6f);
    const auto& materials = terrain_->state().materials;
    for (int i = 0; i < 70; ++i) {
        const glm::vec2 centre(range(-half, half), range(-half, half));
        const float damp = materials ? materials->moistureAt(centre.x, centre.y) : 0.3f;
        if (treeWithin(centre, 2.2f)) continue;
        if (unit(rng) < 0.42f + damp) plant(Weed::Dock, centre, 1 + int(range(0.0f, 4.0f)), 1.3f);
        else plant(Weed::Thistle, centre, 2 + int(range(0.0f, 5.0f)), 1.6f);
    }
    std::array<int, PlantGeometry::kWeedVariants / 2> counts{};
    for (const auto& weed : weeds_) ++counts[weed.meshVariant / 2];
    std::cout << "Weeds: " << counts[0] << " nettles, " << counts[1] << " thistles, " << counts[2] << " docks, " << counts[3] << " ferns\n";
}

void Application::spawnDynamicLight(glm::vec3 position, glm::vec3 color, float radius,
                                     float intensity, float lifetime) {
    DynamicLight light;
    light.position = position;
    light.color = color;
    light.radius = radius;
    light.intensity = intensity;
    light.initialLifetime = light.lifetimeRemaining = lifetime;

    if (dynamicLights_.size() < static_cast<size_t>(kMaxDynamicLights)) {
        dynamicLights_.push_back(light);
        return;
    }
    // All kMaxDynamicLights slots are taken -- replace whichever existing
    // light is closest to expiring rather than dropping the new one, so a
    // fresh muzzle flash/explosion always shows up even if a burst of
    // shots/hits briefly exceeds the cap.
    auto soonest = std::min_element(
        dynamicLights_.begin(), dynamicLights_.end(),
        [](const DynamicLight& a, const DynamicLight& b) {
            return a.lifetimeRemaining < b.lifetimeRemaining;
        });
    *soonest = light;
}

WeaponEffects::Ground Application::groundAt(glm::vec3 point) const {
    const auto& materials = terrain_->state().materials;
    if (!materials) return WeaponEffects::groundAt(0.0f, 0.4f);
    return WeaponEffects::groundAt(materials->rockAt(point.x, point.z), materials->moistureAt(point.x, point.z));
}

// A shell entering standing water: no fire, no scorch, no debris. The wave
// and foam response lives in the water shader (see spawnWaterRipple below).
void Application::spawnWaterSplash(glm::vec3 point) {
    audio_->playSplash(heardFrom(point));
    WeaponEffects::splash(particles_, point, effectsRng_);
    // A sharp fast wave with a slower, longer-lived swell behind it -- the
    // shader renders each as a propagating ring of bent reflections with
    // foam riding the crest (see WaterRipple/basic.frag).
    spawnWaterRipple(point, 0.28f, 2.6f, 2.4f, /*waveAmplitude=*/0.6f);
    spawnWaterRipple(point, 0.16f, 1.4f, 1.6f, /*waveAmplitude=*/0.25f);
}

void Application::spawnWaterRipple(glm::vec3 position, float initialRadius, float growthRate,
                                   float lifetime, float waveAmplitude) {
    constexpr size_t kMaxWaterRipples = 48;
    WaterRipple ripple;
    ripple.position = position;
    ripple.initialRadius = initialRadius;
    ripple.growthRate = growthRate;
    ripple.initialLifetime = ripple.lifetimeRemaining = lifetime;
    ripple.waveAmplitude = waveAmplitude;
    WeaponEffects::addBounded(waterRipples_, ripple, kMaxWaterRipples);
}

AudioEngine::Place Application::heardFrom(glm::vec3 position) const {
    const glm::vec3 to = position - camera_.position();
    const float distance = glm::length(to);
    const glm::vec3 right = glm::normalize(glm::cross(camera_.front(), glm::vec3(0, 1, 0)) + glm::vec3(1e-5f, 0, 0));
    // Something close by is all around rather than to one side.
    return {distance, glm::dot(to, right) / std::max(distance, 5.0f)};
}

void Application::spawnExplosion(glm::vec3 position, WeaponEffects::Burst burst, WeaponEffects::Charge charge, bool onArmour) {
    // Every explosion in the game (shell impacts, crushed crates, previews)
    // funnels through here, so this one call covers them all.
    using Surface = AudioEngine::Surface;
    audio_->playExplosion(heardFrom(position), onArmour ? Surface::Armour : burst == WeaponEffects::Burst::Ground ? Surface::Earth
                          : burst == WeaponEffects::Burst::Crate ? Surface::Crate : Surface::Solid, charge.reach);

    // Lights nearby ground and smoke, unshadowed (see DynamicLight.h), for about
    // as long as the fire lasts.
    spawnDynamicLight(position + glm::vec3(0.0f, 0.6f, 0.0f), charge.fierce ? glm::vec3(1.0f, 0.62f, 0.3f) : glm::vec3(1.0f, 0.45f, 0.12f),
                      /*radius=*/11.0f * charge.reach, /*intensity=*/charge.fierce ? 12.0f : 7.0f, /*lifetime=*/0.5f);

    glm::vec3 base = position;
    if (burst != WeaponEffects::Burst::Hard) base.y = std::max(base.y, terrain_->heightAt(base.x, base.z));
    WeaponEffects::explosion(particles_, base, groundAt(base), burst, effectsRng_, charge);

    // Splinters from a crate, clods from the ground, a few charred scraps from
    // anything solid. They bounce, rest a moment, then shrink away.
    struct Debris { int count, firstMesh, meshes; float small, large, speed; };
    const Debris debris = burst == WeaponEffects::Burst::Crate ? Debris{14, 0, 4, 0.18f, 0.5f, 5.5f}
                        : burst == WeaponEffects::Burst::Ground ? Debris{16, 4, 3, 0.08f, 0.24f, 7.5f}
                                                               : Debris{6, 2, 1, 0.08f, 0.2f, 7.0f};
    auto between = [&](float low, float high) { return std::uniform_real_distribution<float>(low, high)(effectsRng_); };
    for (int i = 0; i < debris.count; ++i) {
        DebrisParticle chunk;
        chunk.position = base + glm::vec3(0.0f, 0.15f, 0.0f);
        chunk.velocity = glm::normalize(glm::vec3(between(-1, 1), between(0.5f, 1.6f), between(-1, 1))) *
                         between(0.35f, 1.0f) * debris.speed * std::sqrt(charge.reach);
        chunk.rotationAxis = glm::normalize(glm::vec3(between(-1, 1), between(-1, 1), between(0.1f, 1)));
        chunk.rotationSpeed = between(-9.0f, 9.0f);
        chunk.baseScale = between(debris.small, debris.large);
        chunk.initialLifetime = chunk.lifetimeRemaining = between(1.8f, 3.2f);
        chunk.meshVariant = debris.firstMesh + int(between(0, float(debris.meshes) - 0.01f));
        debris_.push_back(chunk);
    }
}

void Application::collapseBox(const Box& box, const Tank& tank) {
    audio_->playCrunch(heardFrom(box.position));
    const glm::vec3 towards = tank.forward() * (tank.signedSpeed() < 0.0f ? -1.0f : 1.0f);
    const int material = static_cast<int>(matchEnabled_ ? static_cast<size_t>(box.powerUp) : kPlainCrateMaterial);
    WeaponEffects::addBounded(collapses_, CrateCollapse(box.worldMatrix(), material, towards, effectsRng_), size_t(6));
    const glm::vec3 base = box.position - box.up * (box.size * 0.5f);
    WeaponEffects::crushDust(particles_, base, groundAt(base), effectsRng_);
    grassField_->press(base, box.size * 1.3f);
    // A few splinters jump clear.
    auto between = [&](float low, float high) { return std::uniform_real_distribution<float>(low, high)(effectsRng_); };
    for (int i = 0; i < 7; ++i) {
        DebrisParticle chip;
        chip.position = box.position + glm::vec3(between(-0.4f, 0.4f), between(-0.2f, 0.4f), between(-0.4f, 0.4f)) * box.size;
        chip.velocity = towards * between(0.5f, 2.0f) + glm::vec3(between(-1.5f, 1.5f), between(0.8f, 2.6f), between(-1.5f, 1.5f));
        chip.rotationAxis = glm::normalize(glm::vec3(between(-1, 1), between(-1, 1), between(0.1f, 1)));
        chip.rotationSpeed = between(-9.0f, 9.0f);
        chip.baseScale = between(0.08f, 0.2f);
        chip.initialLifetime = chip.lifetimeRemaining = between(3.0f, 6.0f);
        chip.meshVariant = i % 2;
        debris_.push_back(chip);
    }
}

void Application::updateWakes(float deltaTime) {
    const Tank* tanks[] = {tank_.get(), hasOpponent_ ? opponentTank_.get() : nullptr};
    for (size_t i = 0; i < wakes_.size(); ++i) {
        if (!tanks[i]) continue;
        const Tank& tank = *tanks[i];
        const float speed = tank.signedSpeed();
        // Whichever end leads makes the bow wave.
        const glm::vec3 lead = tank.forward() * (speed < 0.0f ? -1.0f : 1.0f);
        const glm::vec3 bow = tank.position() + lead * (tank.hullLength() * 0.5f - tank.hullWidth() * 0.35f);
        const float ground = terrain_->heightAt(bow.x, bow.z);
        const auto level = waterLevelAt(bow.x, bow.z);
        const float depth = level ? *level - ground : 0.0f;
        const float strength = glm::smoothstep(0.02f, 0.3f, depth) * glm::smoothstep(0.3f, 4.0f, std::abs(speed));
        wakes_[i].update(deltaTime, {bow.x, bow.z}, strength);
        if (strength < 0.15f) continue;
        // Water thrown up and aside where the hull's front corners meet it.
        const glm::vec3 right = glm::normalize(glm::cross(lead, glm::vec3(0, 1, 0)));
        for (float side : {-1.0f, 1.0f}) {
            if (std::uniform_real_distribution<float>(0, 1)(effectsRng_) > deltaTime * 26.0f * strength) continue;
            glm::vec3 corner = tank.position() + lead * (tank.hullLength() * 0.46f) + right * side * tank.hullWidth() * 0.46f;
            corner.y = *level;
            WeaponEffects::wadeSpray(particles_, corner, lead * std::abs(speed) * 0.55f + right * side * 1.3f, strength, effectsRng_);
        }
    }
}

void Application::collectBox(Box& box, CombatantId collector) {
    matchState_.collectPowerUp(collector, box.powerUp);
    if (collector == CombatantId::Player) {
        audio_->playPickup();
        collected_ = Collected{box.powerUp, box.position - tank_->position()};
    }

    // Top up: same crate, relocated to a fresh valid spot with a fresh
    // power-up (and so a fresh icon) -- immediately collectible again,
    // rather than staying gone. Every other current
    // crate (this one's own old position included -- harmless, it's about
    // to move away from it anyway) counts as "placed" so the new spot
    // isn't right next to another crate.
    std::vector<glm::vec2> placed;
    placed.reserve(boxes_.size());
    for (const auto& other : boxes_) placed.push_back({other.position.x, other.position.z});
    bool found = false;
    glm::vec2 pos = findScenerySpot(powerUpRng_, placed, 10.0f, 6.0f, 1.732052f, 50, &found);
    if (found) {
        box.position = glm::vec3(pos.x, terrain_->heightAt(pos.x, pos.y) + box.size * 0.5f, pos.y);
        box.up = terrain_->normalAt(pos.x, pos.y);
    } else {
        box.alive = false;  // it lies in pieces, so it cannot also stay
    }
    std::uniform_int_distribution<size_t> typeDist(0, kAllPowerUpTypes.size() - 1);
    box.powerUp = kAllPowerUpTypes[typeDist(powerUpRng_)];
}

void Application::updateTrackMarks(float deltaTime) {
    for (const Tank* tank : {tank_.get(), hasOpponent_ ? opponentTank_.get() : nullptr}) {
        if (!tank) continue;
        grassField_->press(tank->leftTrackGroundPosition(), tank->trackWidth() * 0.6f);
        grassField_->press(tank->rightTrackGroundPosition(), tank->trackWidth() * 0.6f);
    }
    for (const Tank* tank : {tank_.get(), hasOpponent_ ? opponentTank_.get() : nullptr}) {
        if (!tank) continue;
        const glm::vec2 forward(tank->forward().x, tank->forward().z);
        Hedgerows::drive(hedges_, {tank->position().x, tank->position().z}, glm::normalize(forward),
                         tank->hullWidth() * 0.5f, tank->hullLength() * 0.5f);
    }
    Hedgerows::update(hedges_, deltaTime);
    constexpr float kTrackMarkSpacing = 0.34f;
    constexpr float kDustSpacing = 0.72f;
    constexpr size_t kMaxTrackMarks = 256;
    const glm::vec3 contactPositions[] = {
        tank_->leftTrackGroundPosition(),
        tank_->rightTrackGroundPosition(),
    };
    const float contactSpeeds[] = {
        tank_->leftTrackGroundSpeed(),
        tank_->rightTrackGroundSpeed(),
    };
    const float contactAmounts[] = {
        tank_->leftTrackContactAmount(),
        tank_->rightTrackContactAmount(),
    };

    for (size_t trackIndex = 0; trackIndex < trackTrails_.size(); ++trackIndex) {
        TrackTrailState& trail = trackTrails_[trackIndex];
        glm::vec3 current = contactPositions[trackIndex];
        current.y = terrain_->heightAt(current.x, current.z);
        if (!trail.initialized) {
            trail.previousPosition = current;
            trail.initialized = true;
            continue;
        }

        glm::vec3 segment = current - trail.previousPosition;
        float segmentLength = glm::length(segment);
        if (segmentLength < 1e-5f) continue;
        glm::vec3 travelDirection = segment / segmentLength;
        float trackSpeed = contactSpeeds[trackIndex];
        float contactAmount = contactAmounts[trackIndex];
        float speedAmount = glm::smoothstep(0.25f, 6.0f, trackSpeed);
        float accelerationAmount =
            glm::clamp(std::abs(tank_->longitudinalAcceleration()) / 8.0f, 0.0f, 1.0f);
        float slipAmount = glm::clamp(tank_->lateralSlipSpeed() / 1.25f, 0.0f, 1.0f);
        float turnAmount = glm::clamp(tank_->angularSpeed() / 1.0f, 0.0f, 1.0f);
        float markIntensity = glm::clamp(0.55f + speedAmount * 0.12f +
                                             accelerationAmount * 0.18f + slipAmount * 0.12f +
                                             turnAmount * 0.12f,
                                         0.55f, 1.0f);
        float dustIntensity =
            speedAmount * (0.45f + accelerationAmount * 0.30f + slipAmount * 0.28f +
                           turnAmount * 0.28f);

        auto emitAtSpacing = [&](float& carriedDistance, float spacing, auto&& emit) {
            float traversed = 0.0f;
            float distanceToEmission = spacing - carriedDistance;
            while (traversed + distanceToEmission <= segmentLength) {
                traversed += distanceToEmission;
                emit(traversed / segmentLength);
                carriedDistance = 0.0f;
                distanceToEmission = spacing;
            }
            carriedDistance += segmentLength - traversed;
        };

        emitAtSpacing(trail.distanceSinceMark, kTrackMarkSpacing, [&](float t) {
            if (contactAmount < 0.2f) return;
            glm::vec3 point = glm::mix(trail.previousPosition, current, t);
            // No pressed-mud marks on a submerged bed -- the wading wash in
            // the dust emitter below is the wet tracks' trace instead.
            if (auto level = waterLevelAt(point.x, point.z); level && *level - point.y > 0.05f)
                return;
            glm::vec3 normal = terrain_->normalAt(point.x, point.z);
            glm::vec3 tangent = travelDirection - normal * glm::dot(travelDirection, normal);
            if (glm::length(tangent) < 1e-5f) tangent = tank_->forward();

            TrackMark mark;
            mark.position = point + normal * 0.05f;
            mark.up = normal;
            mark.forward = glm::normalize(tangent);
            mark.width = tank_->trackWidth();
            mark.length = 0.9f;
            mark.intensity = markIntensity * contactAmount;
            trackMarks_.push_back(mark);
        });

        emitAtSpacing(trail.distanceSinceDust, kDustSpacing, [&](float t) {
            glm::vec3 point = glm::mix(trail.previousPosition, current, t);
            glm::vec3 normal = terrain_->normalAt(point.x, point.z);
            glm::vec3 tangent = travelDirection - normal * glm::dot(travelDirection, normal);
            if (glm::length(tangent) < 1e-5f) tangent = tank_->forward();
            tangent = glm::normalize(tangent);
            glm::vec3 sideways = glm::normalize(glm::cross(normal, tangent));
            float noise = terrainHash(glm::vec2(point.x, point.z) * 2.7f +
                                      glm::vec2(static_cast<float>(trackIndex) * 17.0f));
            // Wading: the track runs on a submerged bed, so it throws water
            // instead of dust. Low and falling: puffs that rise over a moving
            // tank look like engine steam. Speed alone decides how much.
            if (auto level = waterLevelAt(point.x, point.z); level && *level - point.y > 0.04f) {
                float agitation = glm::smoothstep(0.3f, 3.5f, trackSpeed) * contactAmount;
                if (agitation < 0.05f) return;
                glm::vec3 surfacePoint(point.x, *level, point.z);
                // Thrown back off the tail of the track; the wake itself is WaterWake's.
                const glm::vec3 outwards = sideways * (trackIndex == 0 ? -1.0f : 1.0f);
                const float reversing = tank_->signedSpeed() < 0.0f ? -1.0f : 1.0f;
                const glm::vec3 back = -tank_->forward() * reversing;
                WeaponEffects::wadeSpray(particles_, surfacePoint + back * (tank_->hullLength() * 0.42f),
                                         back * trackSpeed * 0.25f + outwards * 0.4f, agitation, effectsRng_);
                return;
            }
            glm::vec3 velocity = normal * glm::mix(0.35f, 0.75f, noise) - tangent * 0.25f +
                                 sideways * ((noise - 0.5f) * 0.45f);
            WeaponEffects::trackDust(particles_, point + normal * 0.12f, velocity, groundAt(point),
                                     glm::clamp(dustIntensity * contactAmount, 0.0f, 1.0f), effectsRng_);
        });

        trail.previousPosition = current;
    }

    for (auto& mark : trackMarks_) mark.update(deltaTime);
    trackMarks_.erase(std::remove_if(trackMarks_.begin(), trackMarks_.end(),
                                      [](const TrackMark& m) { return !m.alive; }),
                       trackMarks_.end());
    if (trackMarks_.size() > kMaxTrackMarks) {
        trackMarks_.erase(trackMarks_.begin(),
                          trackMarks_.begin() + (trackMarks_.size() - kMaxTrackMarks));
    }
}

void Application::driveTankWithAI(Tank& self, Tank& opponent, CombatantId selfId, float deltaTime) {
    if (!matchEnabled_ || !hasOpponent_) return;
    AiTurnState& turnState = aiTurnState_[static_cast<size_t>(selfId)];

    if (matchState_.activeCombatant() != selfId || matchState_.isGameOver()) {
        // Not this combatant's turn right now -- still give it a neutral
        // update() each frame so it stays grounded/settled the same way
        // a manually-driven tank always does, and clear this turn's
        // progress flags so its next real turn starts fresh.
        self.update(Tank::Controls{}, deltaTime, *terrain_, obstacles_, boundaryHalfExtent_, 0.0f);
        turnState.moveTargetSet = false;
        turnState.arrived = false;
        turnState.aimSolved = false;
        turnState.unstuck = false;
        turnState.stationarySeconds = 0.0f;
        turnState.unstuckRecoverySeconds = 0.0f;
        turnState.relocations = 0;
        return;
    }

    glm::vec2 selfXZ(self.position().x, self.position().z);
    glm::vec2 opponentXZ(opponent.position().x, opponent.position().z);
    Tank::Controls controls;
    bool turretAligned = false, elevationAligned = false, powerAligned = false;
    constexpr float kTwoPi = 6.2831853f;

    // MatchState's Phase no longer distinguishes "still driving" from
    // "ready to aim" (see PLAN.md's "fire at any time" design change) --
    // the AI keeps its own drive-then-aim sequencing via turnState.arrived
    // rather than relying on phase() for it. Driving is also allowed
    // briefly into Resolving (see postFireDriveWindow_'s own comment): a
    // shot no longer freezes the tank in place the instant it's fired, so
    // this combatant can reposition once more before its turn actually
    // ends (see the fire branch below, which re-clears `arrived` for
    // exactly this).
    bool canDriveThisFrame = matchState_.phase() == Phase::Turn ||
        (matchState_.phase() == Phase::Resolving && postFireDriveWindow_ > 0.0f);
    if (canDriveThisFrame && !turnState.arrived) {
        if (!turnState.moveTargetSet) {
            std::vector<glm::vec2> aliveCrates;
            std::vector<PowerUpType> aliveCrateTypes;
            aliveCrates.reserve(boxes_.size());
            aliveCrateTypes.reserve(boxes_.size());
            for (const auto& box : boxes_) {
                if (box.alive) {
                    aliveCrates.push_back({box.position.x, box.position.z});
                    aliveCrateTypes.push_back(box.powerUp);
                }
            }
            const auto& selfForTargeting = matchState_.combatant(selfId);
            float selfFuelFraction = selfForTargeting.fuelCapacity > 0.0f
                                          ? selfForTargeting.fuelRemaining / selfForTargeting.fuelCapacity
                                          : 0.0f;
            turnState.moveTarget = OpponentAI::chooseMoveTarget(
                selfXZ, opponentXZ, aliveCrates, 45.0f, 40.0f, aliveCrateTypes, selfFuelFraction, 8.0f,
                aiDifficulty_.tactical);
            turnState.moveTargetSet = true;
            turnState.movementSeconds = 0.0f;
            turnState.faced = false;
        }
        glm::vec2 toTarget = turnState.moveTarget - selfXZ;
        float distanceToTarget = glm::length(toTarget);
        constexpr float kArriveThreshold = 3.0f;
        // However long stuck recovery (below) needs, this combatant isn't
        // allowed to spend the whole match maneuvering around one obstacle
        // -- past this much total time trying to reach the current target,
        // give up on repositioning and just fire from wherever it is.
        constexpr float kMaxMovementSeconds = 30.0f;
        turnState.movementSeconds += deltaTime;
        // Out of fuel replaces the old auto-phase-transition-on-exhaustion:
        // stop trying to drive and switch to aiming from wherever it is.
        bool outOfFuel = matchState_.combatant(selfId).fuelRemaining <= 0.0f;
        bool gaveUp = turnState.movementSeconds >= kMaxMovementSeconds;
        // Hard: once at its spot, pivot the hull to face the target before
        // settling -- the next thing that happens is the target's own turn,
        // and a hull pointed at it presents the half-damage front armor
        // (kFrontArmorCosine) to whatever it fires back. Turret yaw is
        // independent of the hull, so this costs nothing in aim. Bounded
        // separately from kMaxMovementSeconds so a pivot blocked by a tree
        // can't stall the turn either.
        constexpr float kMaxFacingSeconds = 8.0f;
        glm::vec2 toOpponent = opponentXZ - selfXZ;
        float facingError = 0.0f;
        if (glm::length(toOpponent) > 1e-3f) {
            glm::vec2 hullForward(self.forward().x, self.forward().z);
            facingError = std::remainder(std::atan2(toOpponent.x, toOpponent.y) -
                                             std::atan2(hullForward.x, hullForward.y), kTwoPi);
        }
        constexpr float kFacingTolerance = 0.08f;
        bool wantsFacing = aiDifficulty_.tactical && !turnState.faced && !outOfFuel &&
                           turnState.movementSeconds < kMaxMovementSeconds + kMaxFacingSeconds;
        if (wantsFacing && std::abs(facingError) <= kFacingTolerance) {
            turnState.faced = true;
            wantsFacing = false;
        }
        if (distanceToTarget > kArriveThreshold && !outOfFuel && !gaveUp) {
            // Stuck recovery: chooseMoveTarget has no obstacle/tree
            // awareness, so a straight line to the target can walk the
            // tank's nose right into one (a rock, a tree). If a full second
            // of commanded throttle hasn't produced any actual forward
            // speed, stop fighting the same blocked heading -- reverse
            // while turning a randomly chosen way for a couple of seconds
            // instead (turning alone while still pushing forward often
            // isn't enough; backing off first actually creates room to
            // turn into), then drop back to normal yaw-toward-target
            // driving and re-check from there.
            constexpr float kStuckSpeedThreshold = 0.3f;
            constexpr float kStuckSeconds = 1.0f;
            constexpr float kUnstuckRecoverySeconds = 2.0f;
            if (turnState.unstuck) {
                turnState.unstuckRecoverySeconds -= deltaTime;
                if (turnState.unstuckRecoverySeconds <= 0.0f) {
                    turnState.unstuck = false;
                    turnState.stationarySeconds = 0.0f;
                }
            } else if (std::abs(self.signedSpeed()) > kStuckSpeedThreshold) {
                turnState.stationarySeconds = 0.0f;
            } else {
                turnState.stationarySeconds += deltaTime;
                if (turnState.stationarySeconds >= kStuckSeconds) {
                    turnState.unstuck = true;
                    turnState.unstuckRecoverySeconds = kUnstuckRecoverySeconds;
                    std::uniform_real_distribution<float> sideDist(0.0f, 1.0f);
                    turnState.unstuckTurnDirection = sideDist(powerUpRng_) < 0.5f ? -1.0f : 1.0f;
                }
            }

            if (turnState.unstuck) {
                controls.turn = turnState.unstuckTurnDirection;
                controls.throttle = -1.0f;
            } else {
                glm::vec2 desiredHeading = toTarget / distanceToTarget;
                glm::vec2 hullForward(self.forward().x, self.forward().z);
                float currentYaw = std::atan2(hullForward.x, hullForward.y);
                float desiredYaw = std::atan2(desiredHeading.x, desiredHeading.y);
                float yawError = std::remainder(desiredYaw - currentYaw, kTwoPi);
                constexpr float kYawTolerance = 0.05f;
                if (yawError > kYawTolerance) controls.turn = 1.0f;
                else if (yawError < -kYawTolerance) controls.turn = -1.0f;
                // Driving at full throttle regardless of how far off the
                // desired heading is turns a large yaw error into a wide
                // arc instead of a point turn -- with the target's bearing
                // constantly shifting as it drives that arc, it can end up
                // circling indefinitely instead of ever converging on a
                // straight approach. Turn in place first when badly
                // misaligned; only drive forward once roughly facing the
                // target.
                constexpr float kMaxYawErrorToThrottle = 0.6f;  // ~34 degrees
                controls.throttle = std::abs(yawError) <= kMaxYawErrorToThrottle ? 1.0f : 0.0f;
            }
        } else if (wantsFacing) {
            controls.turn = facingError > 0.0f ? 1.0f : -1.0f;
        } else {
            turnState.arrived = true;
            turnState.unstuck = false;
            turnState.stationarySeconds = 0.0f;
            turnState.unstuckRecoverySeconds = 0.0f;
        }
    }

    if (matchState_.phase() == Phase::Turn && turnState.arrived) {
        // A small fixed elevation (not aimed/solved) clears minor terrain
        // right in front of the muzzle -- this game's design already
        // commits range to shot power, not elevation (see PLAN.md's design
        // decisions and item 4's landing-distance table), so this is a
        // terrain-clearance margin, not a second aimed axis. Declared here
        // (rather than after the aim-solve block below) so the power solve
        // can account for it -- see solvePowerForDistance's own comment for
        // why solving as if this were a level (zero-elevation) shot was a
        // large, systematic overshoot under this game's weak gravity.
        constexpr float kAiElevationTarget = 0.0523599f;  // ~3 degrees

        // The hull can still be actively turning from leftover angular
        // momentum on the very frame it "arrives" (arrival is a pure
        // distance check, not a heading/angular-velocity one -- see the
        // movement block above), and that momentum only decays
        // exponentially (Tank::update's angular drag), it isn't zeroed on
        // arrival. Solving and locking a hull-relative target turret yaw
        // while the hull is still drifting bakes in a direction that's
        // correct at that instant but stale by the time the turret finishes
        // catching up and fires -- this was the AI's "aims one way, fires
        // another" bug. Wait for the hull to actually settle before
        // solving at all, rather than solving once on arrival.
        constexpr float kMaxAngularSpeedToAim = 0.05f;  // rad/s
        bool hullSettled = self.angularSpeed() <= kMaxAngularSpeedToAim;

        if (!turnState.aimSolved && hullSettled) {
            // Arm whatever inventory power-up it's holding before solving
            // this shot, the same as the player's manual `V` cycling
            // (Application.cpp's playerControls handling) -- otherwise
            // crates the AI drives over and collects just sit unused.
            if (!matchState_.combatant(selfId).armedPowerUp) {
                static constexpr std::array<PowerUpType, 3> kArmableTypes = {
                    PowerUpType::IncreasedDamage, PowerUpType::LargerSplash, PowerUpType::AimAssist,
                };
                const auto& selfPowerUps = matchState_.combatant(selfId);
                for (PowerUpType candidate : kArmableTypes) {
                    if (selfPowerUps.powerUps[static_cast<size_t>(candidate)] > 0) {
                        matchState_.armPowerUp(candidate);
                        break;
                    }
                }
            }
            // Only the random error itself is worth freezing for the whole
            // shot (see aimErrorOffset's own comment) -- re-rolled every
            // frame it would never let the turret converge.
            float error = OpponentAI::aimErrorRadians(
                aiDifficulty_.aimSkill, matchState_.combatant(selfId).accuracyBonus);
            std::uniform_real_distribution<float> errorDist(-error, error);
            turnState.aimErrorOffset = errorDist(powerUpRng_);
            bool relocating = false;
            if (aiDifficulty_.tactical) {
                glm::vec3 muzzle = self.muzzleWorldPosition();
                turnState.plan = planTacticalShot(selfXZ, muzzle.y, glm::length(glm::vec2(muzzle.x, muzzle.z) - selfXZ),
                                                  opponent, selfId, /*quick=*/false);
                turnState.replans = 0;
                // No shot from here (a crest or the canopy is in the way of
                // every arc): drive to a nearby spot that has one instead of
                // wasting the shell, if fuel allows -- then arrive, face and
                // plan again from there.
                constexpr int kMaxRelocations = 2;
                constexpr float kMinRelocationFuel = 15.0f;
                if (turnState.plan.damage <= 0.0f && turnState.relocations < kMaxRelocations &&
                    matchState_.combatant(selfId).fuelRemaining >= kMinRelocationFuel) {
                    ++turnState.relocations;
                    if (auto spot = findTacticalFiringSpot(self, opponent, selfId)) {
                        turnState.moveTarget = *spot;
                        turnState.moveTargetSet = true;
                        turnState.movementSeconds = 0.0f;
                        turnState.faced = false;
                        turnState.arrived = false;
                        relocating = true;
                    }
                }
            }
            turnState.aimSolved = !relocating;
        }

        // Nothing to aim/fire toward yet -- controls stay neutral (the hull
        // is already stopped; it's just waiting out its own residual spin)
        // until aimSolved actually has a real error roll to aim with.
        if (turnState.aimSolved && aiDifficulty_.tactical) {
            // Hard: the same live re-derivation as below, but toward the
            // planned aim point at the planned *world* elevation, closed-loop
            // on the barrel's actual world direction (the gun pitches with a
            // tilted hull, so gun-relative elevation isn't the launch angle),
            // and with every axis converging to its nearest control step.
            Tank::HullCapsule targetHull = opponent.hullCapsule();
            glm::vec2 aimXZ = targetHull.position + targetHull.axis * turnState.plan.aimAlong;
            float aimY = opponent.position().y + turnState.plan.aimHeight;
            glm::vec3 muzzle = self.muzzleWorldPosition();
            glm::vec2 toAim = aimXZ - glm::vec2(muzzle.x, muzzle.z);
            turnState.targetPower = OpponentAI::solvePowerForDistance(
                glm::length(toAim), muzzle.y - aimY, turnState.plan.worldElevation, Projectile::kGravity,
                Tank::kMinShotSpeed, Tank::kMaxShotSpeed);
            glm::vec3 barrel = self.aimDirection();

            float yawError = std::remainder(std::atan2(toAim.x, toAim.y) + turnState.aimErrorOffset -
                                                std::atan2(barrel.x, barrel.z), kTwoPi);
            turretAligned = std::abs(yawError) <= OpponentAI::nearestStepTolerance(self.turretTurnSpeed(), deltaTime, 0.003f);
            if (!turretAligned) controls.traverse = yawError > 0.0f ? 1.0f : -1.0f;

            float elevationError = turnState.plan.worldElevation - std::asin(glm::clamp(barrel.y, -1.0f, 1.0f));
            elevationAligned = std::abs(elevationError) <=
                OpponentAI::nearestStepTolerance(Tank::kGunElevationSpeedRadians, deltaTime, 0.0015f);
            // Pinned against the gun's stop: that's as close as it gets --
            // the pre-fire re-check decides whether the shot still works.
            if ((elevationError > 0.0f && self.gunElevation() >= Tank::kMaximumGunElevation - 1e-4f) ||
                (elevationError < 0.0f && self.gunElevation() <= Tank::kMinimumGunElevation + 1e-4f))
                elevationAligned = true;
            if (!elevationAligned) controls.elevate = elevationError > 0.0f ? 1.0f : -1.0f;

            float powerError = turnState.targetPower - self.shotPower();
            powerAligned = std::abs(powerError) <=
                OpponentAI::nearestStepTolerance(Tank::kShotPowerAdjustSpeed, deltaTime, 0.002f);
            if ((powerError > 0.0f && self.shotPower() >= 1.0f) || (powerError < 0.0f && self.shotPower() <= 0.0f))
                powerAligned = true;
            if (!powerAligned) controls.power = powerError > 0.0f ? 1.0f : -1.0f;
        } else if (turnState.aimSolved) {
            // Bearing and power are recomputed every frame from LIVE
            // positions/orientation, not cached from solve time -- either
            // tank can still be sliding from residual momentum right when
            // aiming starts (the shooter just stopped, or the target just
            // finished its own turn), so caching a snapshot silently goes
            // stale by fire time even with the hull-settle wait above.
            // Continuously re-deriving both here means the shot always
            // tracks where you actually are, right up until it fires.
            glm::vec2 liveToOpponent = opponentXZ - selfXZ;
            float horizontalDistance = glm::length(liveToOpponent);
            // Vertical drop from the muzzle to the target's own ground
            // height, not just the muzzle's height above the shooter's own
            // hull -- a shooter and target sitting at different terrain
            // elevations (routine on hilly ground) otherwise get a
            // systematically wrong power solve: too little power when the
            // target is downhill, too much when it's uphill. May be
            // negative (target above the muzzle); solvePowerForDistance
            // handles that as long as kAiElevationTarget's fixed upward
            // angle alone can still cover it.
            float dropHeight = self.muzzleWorldPosition().y - opponent.position().y;
            turnState.targetPower = OpponentAI::solvePowerForDistance(
                horizontalDistance, dropHeight, kAiElevationTarget, Projectile::kGravity,
                Tank::kMinShotSpeed, Tank::kMaxShotSpeed);

            float targetWorldYaw = std::atan2(liveToOpponent.x, liveToOpponent.y) + turnState.aimErrorOffset;
            glm::vec2 hullForward(self.forward().x, self.forward().z);
            float hullYaw = std::atan2(hullForward.x, hullForward.y);
            float targetTurretYaw = std::remainder(targetWorldYaw - hullYaw, kTwoPi);
            float yawError = std::remainder(targetTurretYaw - self.turretYaw(), kTwoPi);
            constexpr float kYawTolerance = 0.02f;
            turretAligned = std::abs(yawError) <= kYawTolerance;
            if (!turretAligned) controls.traverse = yawError > 0.0f ? 1.0f : -1.0f;

            float elevationError = kAiElevationTarget - self.gunElevation();
            constexpr float kElevationTolerance = 0.01f;
            elevationAligned = std::abs(elevationError) <= kElevationTolerance;
            if (!elevationAligned) controls.elevate = elevationError > 0.0f ? 1.0f : -1.0f;

            float powerError = turnState.targetPower - self.shotPower();
            constexpr float kPowerTolerance = 0.02f;
            powerAligned = std::abs(powerError) <= kPowerTolerance;
            if (!powerAligned) controls.power = powerError > 0.0f ? 1.0f : -1.0f;
        }
    } else {
        turnState.aimSolved = false;
    }

    glm::vec3 selfHullPosition = self.position();
    float selfWadeDepth = 0.0f;
    if (auto level = waterLevelAt(selfHullPosition.x, selfHullPosition.z)) {
        selfWadeDepth = std::max(0.0f, *level - terrain_->heightAt(selfHullPosition.x, selfHullPosition.z));
    }
    // The other tank is a moving obstacle too (see the symmetric addition
    // to the player's own obstacle list in mainLoop for the manual path).
    std::vector<CollisionSystem::CircleObstacle> selfObstacles = obstacles_;
    selfObstacles.push_back({opponentXZ, opponentFootprintRadius_});
    self.update(controls, deltaTime, *terrain_, selfObstacles, boundaryHalfExtent_, selfWadeDepth);

    if (canDriveThisFrame && !turnState.arrived) {
        matchState_.spendFuel(MatchState::movementFuelCost(
            self.signedSpeed(), self.angularSpeed(), deltaTime));
    } else if (matchState_.phase() == Phase::Turn && turnState.arrived &&
               turretAligned && elevationAligned && powerAligned) {
        // Hard: fly the exact shot about to leave the barrel first. The plan
        // predicted the muzzle from before the turret swung and each axis
        // stops on a discrete step, so if the real shot now falls well short
        // of what was planned, re-plan from this (now accurate) pose rather
        // than waste the shell -- a bounded number of times.
        constexpr int kMaxReplans = 2;
        bool fire = true;
        if (aiDifficulty_.tactical && turnState.replans < kMaxReplans) {
            SimulatedShot check = simulateShot(self.muzzleWorldPosition(), self.aimDirection() * self.shotSpeed(),
                                               selfId, trees_, rocks_);
            if (check.targetDamage - kSelfDamageWeight * check.selfDamage < 0.8f * turnState.plan.damage - 0.05f) {
                glm::vec3 muzzle = self.muzzleWorldPosition();
                turnState.plan = planTacticalShot(selfXZ, muzzle.y, glm::length(glm::vec2(muzzle.x, muzzle.z) - selfXZ),
                                                  opponent, selfId, /*quick=*/false);
                ++turnState.replans;
                fire = false;
            }
        }
        if (fire) {
            fireProjectile(self, selfId);
            turnState.aimSolved = false;
            // Re-open the movement phase for the post-fire driving window (see
            // postFireDriveWindow_'s own comment) -- next frame this combatant
            // is Resolving with a fresh window, so it needs `arrived` cleared
            // to pick a new move target and drive again instead of sitting
            // idle until the shell settles.
            turnState.arrived = false;
            turnState.moveTargetSet = false;
        }
    }
}

void Application::restartMatch() {
    matchState_ = MatchState();
    tank_->placeAt(playerSpawnPosition_, playerSpawnForward_, *terrain_);
    if (hasOpponent_) opponentTank_->placeAt(opponentSpawnPosition_, opponentSpawnForward_, *terrain_);
    aiTurnState_ = {};
    opponentSighting_ = {};
    postFireDriveWindow_ = 0.0f;
    projectiles_.clear();
    boxes_.clear();
    collapses_.clear();
    collected_.reset();
    chaseCamera_.reset();
    particles_.clear();  // a wreck's smoke would hang over the new match
    spawnBoxes();
    for (auto& hedge : hedges_) hedge.crushed = 0.0f, hedge.crushing = false;
    matchStartFrame_ = frameCounter_;
}

void Application::buildSolidReach() {
    SolidReach reach(terrain_->worldSize() * 0.5f, [this](float x, float z) { return terrain_->heightAt(x, z); }, -kSunlight);
    for (size_t i = 0; i + 2 < cragTriangles_.size(); i += 3)
        reach.addTriangle(cragTriangles_[i], cragTriangles_[i + 1], cragTriangles_[i + 2]);
    cragTriangles_ = {};
    for (const auto& rock : rocks_) {
        const Mesh& mesh = *rockMeshes_.at(static_cast<size_t>(rock.meshVariant));
        reach.addSolid({rock.position.x, rock.position.z}, mesh.horizontalBoundingRadius() * rock.scale,
                       rock.position.y + mesh.highestPoint() * rock.scale);
    }
    for (const auto& tree : trees_)
        reach.addContact({tree.position.x, tree.position.z}, treeFootRadii_[tree.meshVariant] * tree.scale);
    solidReach_ = std::make_unique<Texture>(Texture::fromPixels(
        *context_, *commands_, SolidReach::kSide, SolidReach::kSide, reach.pixels(), /*repeat=*/false));
    pipeline_->updateSolidReachDescriptor(*solidReach_);
}

void Application::gatherMovingSolids(Pipeline::FrameUBO& ubo) const {
    size_t count = 0;
    auto add = [&](glm::vec3 centre, float radius) {
        if (count < ubo.movingSolids.size()) ubo.movingSolids[count] = glm::vec4(centre, radius);
        ++count;
    };
    for (CombatantId id : {CombatantId::Player, CombatantId::Opponent}) {
        if (id == CombatantId::Opponent && !hasOpponent_) continue;
        const Tank& tank = id == CombatantId::Player ? *tank_ : *opponentTank_;
        const TankWreck& wreck = wrecks_[static_cast<size_t>(id)];
        const TankWreck::Hull place = wreckHull(id);
        auto posed = [](const glm::mat4& pose, glm::vec3 at) { return glm::vec3(pose * glm::vec4(at, 1.0f)); };
        const glm::vec3 middle = tank.position() + tank.up() * (0.5f * tank.height());
        add(posed(wreck.hullPose(place), middle), 0.5f * glm::length(place.size) + 0.6f);
        // The gun reaches well past the hull, and a wreck's turret may be blown off it.
        const glm::vec3 turret = tank.position() + tank.up() * (0.75f * tank.height()), muzzle = tank.muzzleWorldPosition();
        add(posed(wreck.turretPose(place), 0.5f * (turret + muzzle)), 0.5f * glm::distance(turret, muzzle) + 0.4f * tank.hullWidth());
    }
    for (const auto& box : boxes_)
        if (box.alive) add(box.position, 0.87f * box.size);
    for (const auto& shell : projectiles_) add(shell.position, 0.6f);
    ubo.rayBudget.y = count <= ubo.movingSolids.size() ? float(count) : -1.0f;
}

void Application::buildAccelerationStructures() {
    boxBLAS_ = std::make_unique<AccelerationStructure>(
        AccelerationStructure::buildBLAS(*context_, *commands_, *boxMesh_));
    shellBLAS_ = std::make_unique<AccelerationStructure>(
        AccelerationStructure::buildBLAS(*context_, *commands_, *shellMesh_));
    // Ray queries only need a stable occlusion silhouette, not the raster
    // mesh's fine chips. Build proxy BLASes from the cheapest matching LODs;
    // visible close-up geometry remains completely independent.
    for (const auto& mesh : rockProxyMeshes_) {
        rockBLAS_.push_back(std::make_unique<AccelerationStructure>(
            AccelerationStructure::buildBLAS(*context_, *commands_, *mesh)));
    }
    if (cragMesh_)
        cragBLAS_ = std::make_unique<AccelerationStructure>(
            AccelerationStructure::buildBLAS(*context_, *commands_, *cragMesh_));
    for (const auto& mesh : farTreeBarkMeshes_) {
        treeBarkBLAS_.push_back(std::make_unique<AccelerationStructure>(
            AccelerationStructure::buildBLAS(*context_, *commands_, *mesh)));
    }
    for (const auto& mesh : treeLeafProxyMeshes_) {
        treeLeafBLAS_.push_back(std::make_unique<AccelerationStructure>(
            AccelerationStructure::buildBLAS(*context_, *commands_, *mesh)));
    }
    // Canopy occlusion (shadow, AO and indirect rays) traces the crown hull
    // rather than the spray proxies above. The proxies are built to sit
    // strictly INSIDE each spray (TreeMeshTest asserts it) so that a
    // reflection ray never finds leaf where the raster crown shows none --
    // but that same containment means they project to well under a third of
    // the crown's real outline, and no amount of shading-side compensation
    // recovers the shape the raster shadow cascades get from the true
    // geometry. The hull is the same representation the middle raster LOD
    // draws, so ray shadows now agree with what is visibly there. Roughly
    // 7-10k triangles per variant -- smaller than the proxies it replaces.
    for (const auto& mesh : treeLeafShadowMeshes_) {
        treeLeafShadowBLAS_.push_back(std::make_unique<AccelerationStructure>(
            AccelerationStructure::buildBLAS(*context_, *commands_, *mesh)));
    }

    for (int lod=0; lod<2; ++lod)
        for (const auto& mesh : treeReflectionMeshes_[lod])
            treeReflectionBLAS_[lod].push_back(std::make_unique<AccelerationStructure>(
                AccelerationStructure::buildBLAS(*context_, *commands_, *mesh)));

    auto initialInstances = gatherRayTracingInstances();
    sceneAS_ =
        std::make_unique<SceneAccelerationStructure>(*context_, *commands_, initialInstances);

    // Each frame-in-flight slot's TLAS handle never changes after this --
    // recordRebuildTLAS rebuilds changed contents in place, but
    // reuses the same VkAccelerationStructureKHR object -- so the
    // descriptor only needs writing once per slot here, not every frame.
    for (size_t i = 0; i < CommandContext::kFramesInFlight; ++i) {
        pipeline_->updateTLASDescriptor(i, sceneAS_->handle(i));
    }

    std::cout << "Ray tracing scene ready: " << initialInstances.size()
              << " initial instances (capacity " << SceneAccelerationStructure::kMaxInstances << ")"
              << std::endl;
}

void Application::followTank(const Tank& tank, bool alongGun, float deltaTime) {
    const int view = (&tank == tank_.get() ? 0 : 2) + alongGun;
    if (view != chaseView_) chaseCamera_.reset();
    chaseView_ = view;

    const glm::vec3 target = tank.position();
    const glm::vec3 aimPoint = tank.muzzleWorldPosition() + tank.aimDirection() * kAimProjectionDistance;
    glm::vec3 back = -tank.forward();
    if (alongGun) back = -glm::normalize(glm::vec3(aimPoint.x - target.x, 0.0f, aimPoint.z - target.z) + glm::vec3(1e-5f, 0, 0));
    const ChaseCamera::Place usual = alongGun ? ChaseCamera::Place{5.8f, 2.8f} : ChaseCamera::Place{8.0f, 3.5f};

    // Only what is near enough to matter.
    const float reach = usual.distance + 1.0f;
    struct NearTree { glm::mat4 toLocal; float x, z, scale, reachSquared; const LeafVolume* leaves; };
    std::vector<NearTree> trees;
    struct Ball { glm::vec3 centre; float radius; };
    std::vector<Ball> rocks;
    std::vector<const TreeInstance*> trunks;
    std::vector<const Hedgerows::Piece*> hedges;
    for (const auto& tree : trees_)
        if (const float leafy = leafVolumes_[tree.meshVariant].reach() * tree.scale; glm::distance(tree.position, target) < reach + leafy) {
            trees.push_back({glm::inverse(tree.worldMatrix()), tree.position.x, tree.position.z, tree.scale, leafy * leafy, &leafVolumes_[tree.meshVariant]});
            trunks.push_back(&tree);
        }
    for (const auto& piece : hedges_)
        if (glm::distance(piece.position, target) < reach + Hedgerows::kSpacing) hedges.push_back(&piece);
    for (const auto& rock : rocks_)
        if (rock.scale > 0.6f && glm::distance(rock.position, target) < reach + rock.scale)
            rocks.push_back({rock.position + glm::vec3(0.0f, 0.4f * rock.scale, 0.0f), 0.85f * rock.scale});
    const ChaseCamera::Surroundings world{
        [&](float x, float z) {
            const float ground = terrain_->heightAt(x, z);
            const auto water = waterLevelAt(x, z);
            return water ? std::max(ground, *water) : ground;
        },
        [&](glm::vec3 point) {
            float leaf = 0;
            // Scaling a tree spreads the same leaves over more room.
            for (const auto& tree : trees) {
                const float x = point.x - tree.x, z = point.z - tree.z;
                if (x * x + z * z < tree.reachSquared) leaf += tree.leaves->at(glm::vec3(tree.toLocal * glm::vec4(point, 1))) / tree.scale;
            }
            for (const auto* piece : hedges) {
                const glm::vec3 from = point - piece->position;
                const float along = glm::dot(from, piece->along);
                if (std::abs(along) < 0.55f * Hedgerows::kSpacing && glm::length(from - piece->along * along - glm::vec3(0, from.y, 0)) < Hedgerows::kHalfWidth &&
                    from.y < 1.1f * piece->height * (1.0f - piece->crushed))
                    leaf += 8.0f;
            }
            return leaf;
        },
        [&](glm::vec3 from, glm::vec3 to) {
            float hidden = 0.0f;
            for (const auto& rock : rocks)
                if (CollisionSystem::segmentIntersectsSphere(from, to, rock.centre, rock.radius)) return 1.0f;
            for (const auto* tree : trunks) {
                const glm::vec2 a(from.x, from.z), along = glm::vec2(to.x, to.z) - a, centre(tree->position.x, tree->position.z);
                const float t = glm::clamp(glm::dot(centre - a, along) / std::max(glm::dot(along, along), 1e-6f), 0.0f, 1.0f);
                if (glm::distance(a + along * t, centre) < 0.2f * tree->scale + 0.1f && glm::mix(from.y, to.y, t) < tree->position.y + 3.0f * tree->scale) hidden = 0.12f;
            }
            for (const auto& box : boxes_)
                if (box.alive && CollisionSystem::segmentIntersectsAABB(from, to, box.aabbMin(), box.aabbMax())) return 1.0f;
            return hidden;
        }};
    const ChaseCamera::Place place = chaseCamera_.update(world, target, back, usual, alongGun ? 2.2f : 1.2f, deltaTime);
    if (alongGun) camera_.followAimTarget(target, aimPoint, place.distance, place.height);
    else camera_.followTarget(target, tank.forward(), place.distance, place.height);
}

TankWreck::Hull Application::wreckHull(CombatantId id) const {
    const Tank& tank = id == CombatantId::Player ? *tank_ : *opponentTank_;
    return {tank.position(), tank.up(), tank.forward(), {tank.hullWidth(), tank.height(), tank.hullLength()}};
}

// Only one tank can be destroyed in a match, since that ends it.
void Application::updateWrecks(float deltaTime) {
    for (CombatantId id : {CombatantId::Player, CombatantId::Opponent}) {
        if (id == CombatantId::Opponent && !hasOpponent_) continue;
        TankWreck& wreck = wrecks_[static_cast<size_t>(id)];
        const bool blast = wreck.update(!matchEnabled_ || matchState_.combatant(id).alive, deltaTime);
        if (!wreck.wrecked()) continue;
        const TankWreck::Hull hull = wreckHull(id);
        const glm::vec3 ring = wreck.seat(hull, {0.08f, 0.62f, 0.05f}), deck = wreck.seat(hull, {0.0f, 0.62f, -0.30f});
        if (blast) {
            spawnExplosion(ring, WeaponEffects::Burst::Hard);
            WeaponEffects::cookOff(particles_, ring, hull.up, effectsRng_);
        }
        const float fire = wreck.fire();
        const glm::vec3 seats[] = {deck, ring, deck, wreck.seat(hull, {0.42f, 0.35f, 0.12f})};
        const float sizes[] = {1.0f, 0.9f, 0.8f, 0.6f};
        for (wreckFlamesDue_ += deltaTime * 44.0f * (0.4f + 0.6f * fire); wreckFlamesDue_ >= 1; wreckFlamesDue_ -= 1) {
            const int seat = std::uniform_int_distribution<int>(0, 3)(effectsRng_);
            WeaponEffects::wreckFlame(particles_, seats[seat], sizes[seat] * (0.35f + 0.65f * fire), effectsRng_);
        }
        for (wreckSmokeDue_ += deltaTime * 8.0f; wreckSmokeDue_ >= 1; wreckSmokeDue_ -= 1)
            WeaponEffects::wreckSmoke(particles_, glm::mix(deck, ring, 0.4f) + hull.up * 0.7f, 0.6f + 0.4f * fire, effectsRng_);
    }
}

// Shared by gatherRayTracingInstances() for both the player and opponent
// tank -- kept as one function rather than duplicated inline so the two
// call sites can't silently drift (each tank's static BLAS + gear batches
// contribute the same fixed small instance set).
void Application::appendTankRayInstances(CombatantId id, std::vector<AccelerationStructure::Instance>& instances) {
    const Tank& tank = id == CombatantId::Player ? *tank_ : *opponentTank_;
    // A wreck's parts must be posed here as they are drawn, or it is shadowed by
    // an intact copy of itself.
    const TankWreck& wreck = wrecks_[static_cast<size_t>(id)];
    const TankWreck::Hull place = wreckHull(id);
    const glm::mat4 hull = wreck.hullPose(place), turret = wreck.turretPose(place);
    for (const auto& part : tank.drawParts())
        instances.push_back({part.blasAddress, (part.poseGroup == Tank::PoseGroup::Hull ? hull : turret) * part.worldMatrix});
    const auto gearTransforms = tank.gearTransforms();
    for (size_t i = 0; i < gearTransforms.size(); ++i)
        for (const auto& transform : gearTransforms[i])
            instances.push_back({tank.gearBatches()[i].blas->deviceAddress(), hull * transform});
}

std::vector<AccelerationStructure::Instance> Application::gatherRayTracingInstances() {
    std::vector<AccelerationStructure::Instance> instances;
    using RayInstance = AccelerationStructure::Instance;
    instances.push_back({terrain_->blasAddress(), glm::mat4(1.0f), RayInstance::kSolidMask,
                         RayInstance::kTerrain});
    const auto extent = swapchain_->extent();
    const float pixelScale = std::abs(camera_.projMatrix(float(extent.width)/extent.height)[1][1])
        * extent.height * .5f;
    const bool treeOcclusionNeeded = shadowsEnabled_ && (aoEnabled_ || treeShadowMode_ == 0);
    performanceSample_.treeReflectionTriangles = 0;
    for (auto& tree : trees_) {
        const auto placement = tree.worldMatrix();
        const size_t variant = static_cast<size_t>(tree.meshVariant);
        if (reflectionRaysEnabled_) {
            const auto& bounds = treeShadowBounds_[variant];
            const auto center = glm::vec3(placement * glm::vec4(glm::vec3(bounds),1));
            // All trees, including off-camera ones, can be reflected. Use
            // distance to the nearest part of the crown, retaining detail
            // conservatively without scanning its boughs or doing frustum culling.
            float distance = std::max(glm::length(center-camera_.position()) - bounds.w*tree.scale,.1f);
            tree.reflectionLod = treeLodMode_ == TreeLodMode::Full || treeLodMode_ == TreeLodMode::Previous ? 0
                : treeLodMode_ == TreeLodMode::Far ? 2
                : FoliageLod::selectByFootprint(pixelScale*tree.scale/distance,tree.reflectionLod).fine;
            // Triangle reduction must be real for this species/variant;
            // retain the original proxy if a coarse bake is more expensive.
            if (tree.reflectionLod > 0 &&
                treeReflectionMeshes_[tree.reflectionLod-1][variant]->indexCount() >=
                    farTreeBarkMeshes_[variant]->indexCount() + treeLeafProxyMeshes_[variant]->indexCount())
                tree.reflectionLod = 0;
        }
        uint8_t barkMask = treeOcclusionNeeded ? RayInstance::kTreeBarkMask : 0;
        // Occlusion rays see the crown hull; reflection rays keep the
        // conservative spray proxies -- see the BLAS build comment.
        uint8_t leafShadowMask = treeOcclusionNeeded ? RayInstance::kFoliageMask : 0;
        uint8_t leafProxyMask = 0;
        if (reflectionRaysEnabled_ && tree.reflectionLod == 0) {
            barkMask |= RayInstance::kReflectionMask;
            leafProxyMask |= RayInstance::kReflectionMask;
            performanceSample_.treeReflectionTriangles += double(farTreeBarkMeshes_[variant]->indexCount()/3)
                + treeLeafProxyMeshes_[variant]->indexCount()/3;
        }
        if (barkMask) instances.push_back({treeBarkBLAS_[variant]->deviceAddress(),placement,barkMask,
                                           RayInstance::kBark});
        if (leafShadowMask) instances.push_back({treeLeafShadowBLAS_[variant]->deviceAddress(),placement,
                                                 leafShadowMask,RayInstance::kFoliage});
        if (leafProxyMask) instances.push_back({treeLeafBLAS_[variant]->deviceAddress(),placement,
                                                leafProxyMask,RayInstance::kFoliage});
        if (reflectionRaysEnabled_ && tree.reflectionLod > 0) {
            const size_t lod = static_cast<size_t>(tree.reflectionLod-1);
            instances.push_back({treeReflectionBLAS_[lod][variant]->deviceAddress(),placement,
                                 RayInstance::kReflectionMask,RayInstance::kFoliage});
            performanceSample_.treeReflectionTriangles += treeReflectionMeshes_[lod][variant]->indexCount()/3;
        }
    }
    if (cragBLAS_)
        instances.push_back({cragBLAS_->deviceAddress(), glm::mat4(1.0f), RayInstance::kSolidMask,
                             RayInstance::kRock});
    for (const auto& rock : rocks_) {
        instances.push_back({rockBLAS_[rock.meshVariant]->deviceAddress(), rock.worldMatrix(),
                             RayInstance::kSolidMask, RayInstance::kRock});
    }
    appendTankRayInstances(CombatantId::Player, instances);
    if (hasOpponent_) appendTankRayInstances(CombatantId::Opponent, instances);
    for (const auto& box : boxes_) {
        if (!box.alive) continue;
        instances.push_back({boxBLAS_->deviceAddress(), box.worldMatrix()});
    }
    for (const auto& shell : projectiles_) {
        instances.push_back({shellBLAS_->deviceAddress(), shell.worldMatrix()});
    }
    // Impact-flash effects, explosion debris, and track marks are
    // deliberately excluded -- short-lived-to-moderately-lived and numerous
    // enough (debris spawns 15 particles per explosion; a mark drops every
    // ~1.1 units of tank travel) that the added TLAS churn isn't worth it
    // just so they can cast their own (in the marks' case, essentially flat
    // and invisible anyway) shadows. Water is excluded too -- it's static
    // like terrain, but flat/thin enough that it wouldn't meaningfully
    // occlude anything; things near the shore still cast correct shadows
    // *onto* the water surface regardless, since that only depends on the
    // shadow ray's origin (the water fragment itself) and the TLAS already
    // containing the occluder, not on water being in the TLAS itself.
    return instances;
}

std::string Application::nextScreenshotPath() {
    ++screenshotCounter_;
    char suffix[16];
    std::snprintf(suffix, sizeof(suffix), "%04d", screenshotCounter_);
    return gameFile("/screenshots/screenshot_" + std::string(suffix) + ".png");
}

void Application::recreateSwapchainDependentResources() {
    swapchain_->recreate();
    recreateRenderTargets();
}

void Application::setRenderScale(float scale) {
    renderScale_ = scale;
    if (!swapchain_) return;  // initialize() applies it once the swapchain exists
    vkDeviceWaitIdle(context_->device());
    swapchain_->setRenderScale(scale);
    recreateRenderTargets();
    shadowHistoryReset_ = true;
    std::cout << "Render resolution: " << swapchain_->renderExtent().width << 'x'
              << swapchain_->renderExtent().height << " (" << std::lround(swapchain_->renderScale() * 100)
              << "%), TAA upsampled to " << swapchain_->extent().width << 'x' << swapchain_->extent().height << "\n";
    profiler_.clear();
    performanceWarmup_ = 60;
    gpuTimingInitialized_ = false;
    gpuTimestampsReady_.fill(false);
}

void Application::recreateRenderTargets() {
    const VkExtent2D sceneExtent = swapchain_->renderExtent();
    historyBuffer_->recreate(*commands_, sceneExtent);
    foliageHistoryBuffer_->recreate(*commands_, sceneExtent);
    hdrTarget_->recreate(sceneExtent);
    velocityTarget_->recreate(sceneExtent);
    particlePass_->updateDepthDescriptor(swapchain_->depthImageView());
    taaHistory_->recreate(*commands_, swapchain_->extent());
    taaHistoryPrimedFrames_ = 0;
    taaBlendPass_->updateSourceDescriptor(hdrTarget_->imageView(), hdrTarget_->sampler(),
                                          velocityTarget_->imageView(), velocityTarget_->sampler());
    tonemapPass_->updateVelocityDescriptor(velocityTarget_->imageView(), velocityTarget_->sampler());
    bloomPass_->recreate(swapchain_->extent());
    tonemapPass_->updateGlowDescriptor(bloomPass_->imageView(), bloomPass_->sampler());
    for (size_t i = 0; i < CommandContext::kFramesInFlight; ++i) {
        size_t readSlot = 1 - i;
        pipeline_->updateHistoryDescriptor(i, historyBuffer_->imageView(readSlot),
                                            historyBuffer_->sampler(),
                                            foliageHistoryBuffer_->imageView(readSlot),
                                            foliageHistoryBuffer_->sampler());
        // Same read/write slot pairing as at startup -- see initialize().
        taaBlendPass_->updateHistoryDescriptor(i, taaHistory_->imageView(readSlot),
                                               taaHistory_->sampler());
        tonemapPass_->updateSourceDescriptor(i, taaHistory_->imageView(i), taaHistory_->sampler());
        bloomPass_->updateSourceDescriptor(i, taaHistory_->imageView(i), taaHistory_->sampler());
    }
}

void Application::fireProjectile(Tank& firingTank, CombatantId firer) {
    // Only feeds MatchState's bookkeeping when it's actually firer's turn
    // to fire -- real firing below stays unconditional (item 4), so a shot
    // during a stale/locked turn still visibly happens without corrupting
    // a turn that isn't firer's. Consumed before the shell's velocity is
    // computed: an armed IncreasedDamage/LargerSplash needs to be reflected
    // in MatchState::combatant(firer) before this shot resolves (see
    // triggerHit), and dispersion below reads this turn's now-settled
    // accuracyBonus.
    bool feedsMatchState = matchEnabled_ && matchState_.activeCombatant() == firer &&
                           matchState_.phase() == Phase::Turn;
    if (feedsMatchState) matchState_.consumeArmedPowerUp();

    audio_->playShot(heardFrom(firingTank.muzzleWorldPosition()));

    // Shot dispersion (see MatchState::dispersionDegrees) -- zero outside
    // --match, so free play's exact aim (and existing --weapon-preview
    // baselines) are unaffected. Perturbed around two axes perpendicular to
    // the aim direction for a small cone of spread, not a single plane;
    // angles are small enough that adding radians directly (rather than
    // tan(angle)) before renormalizing is an adequate approximation. Skipped
    // entirely for the AI-controlled opponent: OpponentAI::aimErrorRadians
    // is its one, deliberately difficulty-scaled error model (already baked
    // into its solved aim direction before this is ever called), and its
    // shot power is solved precisely for its fixed firing elevation (see
    // OpponentAI::solvePowerForDistance) -- this generic dispersion doesn't
    // know about either, so layering it on top just adds an unscaled wobble
    // that doesn't shrink with difficulty, undermining the whole premise of
    // a "harder" opponent (Hard difficulty is meant to aim precisely, not
    // precisely-plus-random-static). The player keeps full 2-axis
    // dispersion as before -- this is specifically about the AI's own,
    // separately-modeled error.
    glm::vec3 aimDirection = firingTank.aimDirection();
    if (matchEnabled_ && firer != CombatantId::Opponent) {
        float maxDispersion = glm::radians(
            MatchState::dispersionDegrees(matchState_.combatant(firer).accuracyBonus));
        if (maxDispersion > 0.0f) {
            std::uniform_real_distribution<float> angleDist(-maxDispersion, maxDispersion);
            glm::vec3 worldUp = std::abs(aimDirection.y) < 0.999f ? glm::vec3(0.0f, 1.0f, 0.0f) : glm::vec3(1.0f, 0.0f, 0.0f);
            glm::vec3 right = glm::normalize(glm::cross(worldUp, aimDirection));
            glm::vec3 up = glm::cross(aimDirection, right);
            aimDirection = glm::normalize(aimDirection + right * angleDist(powerUpRng_) + up * angleDist(powerUpRng_));
        }
    }

    Projectile shell;
    shell.position = firingTank.muzzleWorldPosition();
    shell.previousPosition = shell.position;
    // Muzzle-velocity control (see Tank::shotPower/shotSpeed): power sets
    // range, elevation shapes the arc. See tests/ProjectileTest.cpp for the
    // (elevation, power) -> landing distance table this is tuned against.
    shell.velocity = aimDirection * firingTank.shotSpeed();
    projectiles_.push_back(shell);

    // Warm, small, very short-lived flash at the muzzle -- see
    // DynamicLight.h. Much punchier/briefer than the explosion light below
    // (0.08s vs 0.3s) so it reads as an instantaneous flash, not a glow.
    spawnDynamicLight(shell.position, glm::vec3(1.0f, 0.85f, 0.5f), /*radius=*/6.0f, /*intensity=*/9.0f,
                       /*lifetime=*/0.08f);

    const glm::vec3 direction = aimDirection;
    WeaponEffects::muzzleBlast(particles_, shell.position, direction,
                               shell.position.y - terrain_->heightAt(shell.position.x, shell.position.z), firingTank.shotPower(),
                               groundAt(shell.position), effectsRng_);

    // Spawn the shell and blast at the barrel's pre-recoil muzzle first,
    // then kick the weapon/body for this rendered frame. The camera remains
    // stable; moving it backward read as a zoom rather than firing impact.
    firingTank.applyGunRecoil(firingTank.shotPower());

    if (feedsMatchState) {
        matchState_.recordShotFired();
        postFireDriveWindow_ = kPostFireDriveWindowSeconds;
    }
}

std::optional<Application::ShellImpact> Application::findShellImpact(
    const Projectile& shell, std::span<const TreeInstance> trees, std::span<const RockInstance> rocks) const {
    // Direct tank hit: nothing else below knows about tanks, so a shot
    // flying straight at one (not near the ground/a tree/rock/box)
    // would otherwise pass through untouched. A plain per-frame point
    // check (not a swept one, unlike the box/tree/rock cases below) --
    // an occasional tunnel-through at typical shell speeds degrades to
    // a close splash hit instead of a clean miss, which is an accepted
    // tradeoff for not adding a new swept-segment-vs-capsule primitive.
    if (matchEnabled_) {
        for (const Tank* target : {tank_.get(), hasOpponent_ ? opponentTank_.get() : nullptr}) {
            if (!target) continue;
            float low = target->position().y - 0.3f;
            float high = target->position().y + target->height() + 0.3f;
            if (shell.position.y < low || shell.position.y > high) continue;
            if (target->distanceToHull(glm::vec2(shell.position.x, shell.position.z)) <= 1e-3f)
                return ShellImpact{ShellImpact::Kind::Tank, shell.position};
        }
    }

    for (size_t i = 0; i < boxes_.size(); ++i) {
        const Box& box = boxes_[i];
        if (!box.alive) continue;
        float t = 0.0f;
        if (CollisionSystem::segmentIntersectsAABB(shell.previousPosition, shell.position,
                                                     box.aabbMin(), box.aabbMax(), &t))
            return ShellImpact{ShellImpact::Kind::Box, glm::mix(shell.previousPosition, shell.position, t), i};
    }

    // Trees/rocks are static and never destroyed (unlike boxes), so
    // there's no obstacles_-style shared list to reuse here -- that one
    // only carries an XZ circle sized for the tank's ground-level trunk
    // collision, which would let a shell fly straight through a tree's
    // actual (much wider/taller) canopy untouched. These spheres are
    // sized/centered to roughly match what's actually drawn instead.
    for (const auto& tree : trees) {
        glm::vec3 canopyCenter = tree.position + glm::vec3(0.0f, 1.0f * tree.scale, 0.0f);
        float t = 0.0f;
        if (CollisionSystem::segmentIntersectsSphere(shell.previousPosition, shell.position,
                                                       canopyCenter, 1.1f * tree.scale, &t))
        {
            const glm::vec3 point = glm::mix(shell.previousPosition, shell.position, t);
            return ShellImpact{ShellImpact::Kind::Tree, point, 0,
                               WeaponEffects::trunkMark(point, shell.velocity, tree.position, tree.scale)};
        }
    }
    for (const auto& rock : rocks) {
        glm::vec3 rockCenter = rock.position + glm::vec3(0.0f, 0.4f * rock.scale, 0.0f);
        float t = 0.0f;
        if (CollisionSystem::segmentIntersectsSphere(shell.previousPosition, shell.position,
                                                       rockCenter, 0.85f * rock.scale, &t))
        {
            const glm::vec3 point = glm::mix(shell.previousPosition, shell.position, t);
            return ShellImpact{ShellImpact::Kind::Rock, point, 0, WeaponEffects::HitMark{point, 0.45f + 0.15f * rock.scale}};
        }
    }

    // Standing water before terrain: a shell dropping into a lake or
    // stream throws spray at the surface instead of flying through it
    // and blasting a fireball out of the lakebed. Same swept-segment
    // bisection as the terrain hit below, against the water surface.
    auto level = waterLevelAt(shell.position.x, shell.position.z);
    if (level && shell.position.y <= *level) {
        float low = 0, high = 1;
        for (int i = 0; i < 10; ++i) {
            float mid = (low + high) * .5f;
            glm::vec3 p = glm::mix(shell.previousPosition, shell.position, mid);
            auto l = waterLevelAt(p.x, p.z);
            if (!l || p.y > *l) low = mid; else high = mid;
        }
        glm::vec3 point = glm::mix(shell.previousPosition, shell.position, high);
        if (auto l = waterLevelAt(point.x, point.z)) point.y = *l;
        // A margin thinner than the shell itself can't swallow it --
        // let that fall through and read as an ordinary ground hit.
        if (point.y - terrain_->heightAt(point.x, point.z) > 0.15f)
            return ShellImpact{ShellImpact::Kind::Water, point};
    }

    // Terrain last -- a catch-all "the shell has embedded itself in the
    // ground" check, deliberately checked after every specific object
    // above so a shell that clips a tree/rock right at ground level
    // reads as hitting that object, not the ground under it.
    if (shell.position.y <= terrain_->heightAt(shell.position.x, shell.position.z)) {
        // Refine the terrain entry along this frame's swept segment.
        float low=0, high=1;
        for (int i=0; i<10; ++i) {
            float mid=(low+high)*.5f;
            glm::vec3 p=glm::mix(shell.previousPosition,shell.position,mid);
            if (p.y>terrain_->heightAt(p.x,p.z)) low=mid; else high=mid;
        }
        glm::vec3 point=glm::mix(shell.previousPosition,shell.position,high);
        point.y=terrain_->heightAt(point.x,point.z);
        return ShellImpact{ShellImpact::Kind::Terrain, point};
    }
    return std::nullopt;
}

float Application::firstSolidAlong(glm::vec3 from, glm::vec3 to) const {
    float nearest = 1.0f, t = 0.0f;
    for (const auto& box : boxes_)
        if (box.alive && CollisionSystem::segmentIntersectsAABB(from, to, box.aabbMin(), box.aabbMax(), &t))
            nearest = std::min(nearest, t);
    for (const auto& tree : trees_)
        if (CollisionSystem::segmentIntersectsSphere(from, to, tree.position + glm::vec3(0.0f, tree.scale, 0.0f),
                                                     1.1f * tree.scale, &t))
            nearest = std::min(nearest, t);
    for (const auto& rock : rocks_)
        if (CollisionSystem::segmentIntersectsSphere(from, to, rock.position + glm::vec3(0.0f, 0.4f * rock.scale, 0.0f),
                                                     0.85f * rock.scale, &t))
            nearest = std::min(nearest, t);
    return nearest;
}

bool Application::playerSeesOpponent() const {
    // From the turret roof to the other's turret roof, middle, bow and stern: a
    // tank with only its turret over a crest is seen.
    const Tank& target = *opponentTank_;
    const glm::vec3 eye = tank_->position() + tank_->up() * tank_->height();
    const glm::vec3 middle = target.position() + target.up() * (0.5f * target.height());
    const glm::vec3 end = target.forward() * (0.45f * target.hullLength());
    for (glm::vec3 part : {target.position() + target.up() * (0.95f * target.height()), middle, middle + end, middle - end}) {
        if (firstSolidAlong(eye, part) < 1.0f) continue;
        const int steps = std::max(1, static_cast<int>(glm::distance(eye, part) / 0.5f));
        bool clear = true;
        for (int i = 1; i < steps && clear; ++i) {
            const glm::vec3 p = glm::mix(eye, part, static_cast<float>(i) / static_cast<float>(steps));
            clear = p.y > terrain_->heightAt(p.x, p.z);
        }
        if (clear) return true;
    }
    // The gun can find a gap the commander cannot see through.
    return laserRange().onTarget;
}

Application::LaserReturn Application::laserRange() const {
    constexpr float kLaserMaxRange = 400.0f;
    constexpr float kMarchStep = 0.5f;
    glm::vec3 origin = tank_->muzzleWorldPosition();
    glm::vec3 direction = tank_->aimDirection();
    glm::vec3 end = origin + direction * kLaserMaxRange;
    LaserReturn result;
    float nearest = firstSolidAlong(origin, end) * kLaserMaxRange;
    // Ground, water and the opponent's hull: marched up to the nearest
    // object hit so far.
    const Tank* opponent = matchEnabled_ && hasOpponent_ ? opponentTank_.get() : nullptr;
    for (float d = kMarchStep; d < nearest; d += kMarchStep) {
        glm::vec3 p = origin + direction * d;
        if (std::abs(p.x) > boundaryHalfExtent_ || std::abs(p.z) > boundaryHalfExtent_) break;
        if (opponent && p.y >= opponent->position().y - 0.3f && p.y <= opponent->position().y + opponent->height() + 0.3f &&
            opponent->distanceToHull(glm::vec2(p.x, p.z)) <= 0.0f) {
            nearest = d;
            result.onTarget = true;
            break;
        }
        auto level = waterLevelAt(p.x, p.z);
        if (p.y <= terrain_->heightAt(p.x, p.z) || (level && p.y <= *level)) {
            nearest = d;
            result.onTarget = false;
            break;
        }
    }
    if (nearest < kLaserMaxRange) result.distance = nearest;
    return result;
}

float Application::shellDamageTo(const Tank& target, glm::vec2 hitXZ, float damageMultiplier,
                                 float splashRadiusMultiplier) const {
    float damage = MatchState::splashDamage(target.distanceToHull(hitXZ), kSplashRadius * splashRadiusMultiplier) *
                   damageMultiplier;
    if (damage <= 0.0f) return 0.0f;
    // Front armor (see kFrontArmorCosine): halve damage when the impact
    // point falls within the hull's forward cone, regardless of whether
    // this was a direct hit or nearby splash.
    Tank::HullCapsule capsule = target.hullCapsule();
    glm::vec2 toHit = hitXZ - capsule.position;
    if (glm::length(toHit) > 1e-4f && glm::dot(glm::normalize(toHit), capsule.axis) >= kFrontArmorCosine)
        damage *= kFrontArmorDamageMultiplier;
    return damage;
}

Application::SimulatedShot Application::simulateShot(glm::vec3 muzzle, glm::vec3 velocity, CombatantId shooter,
                                                     std::span<const TreeInstance> trees,
                                                     std::span<const RockInstance> rocks) const {
    SimulatedShot result;
    const Tank* shooterTank = shooter == CombatantId::Player ? tank_.get() : opponentTank_.get();
    const Tank* targetTank = shooter == CombatantId::Player ? opponentTank_.get() : tank_.get();
    if (!shooterTank || !targetTank) return result;
    Projectile shell;
    shell.position = shell.previousPosition = muzzle;
    shell.velocity = velocity;
    while (shell.alive) {
        shell.update(Projectile::kStep);
        if (std::abs(shell.position.x) > boundaryHalfExtent_ || std::abs(shell.position.z) > boundaryHalfExtent_) break;
        auto impact = findShellImpact(shell, trees, rocks);
        if (!impact) continue;
        if (impact->kind != ShellImpact::Kind::Water) {
            glm::vec2 hitXZ(impact->point.x, impact->point.z);
            result.targetDamage = shellDamageTo(*targetTank, hitXZ, 1.0f, 1.0f);
            result.selfDamage = shellDamageTo(*shooterTank, hitXZ, 1.0f, 1.0f);
        }
        break;
    }
    return result;
}

Application::TacticalPlan Application::planTacticalShot(glm::vec2 pivotXZ, float muzzleY, float muzzleReach,
                                                       const Tank& opponent, CombatantId selfId, bool quick) const {
    // Scored as a blend of the exact solve and a step of power/elevation
    // either side (about what control quantization and the muzzle-position
    // prediction below cost), so a shot that only works on a knife edge --
    // a gap in the canopy, a crest the shell barely skims -- loses to a
    // robust one.
    constexpr float kPowerJitter = 0.006f;
    constexpr float kElevationJitter = 0.004f;

    Tank::HullCapsule target = opponent.hullCapsule();
    glm::vec2 toTarget = target.position - pivotXZ;
    float targetDistance = glm::length(toTarget);
    glm::vec2 bearing = targetDistance > 1e-4f ? toTarget / targetDistance : glm::vec2(0.0f, 1.0f);

    // Only trees/rocks near the firing line can matter -- every candidate
    // flies in (nearly) the same vertical plane toward the target's hull.
    auto nearFiringLine = [&](glm::vec3 p, float radius) {
        glm::vec2 q(p.x, p.z);
        float along = glm::clamp(glm::dot(q - pivotXZ, bearing), 0.0f, targetDistance);
        return glm::length(q - (pivotXZ + bearing * along)) <= radius + target.halfSegmentLength + target.radius + 2.0f;
    };
    std::vector<TreeInstance> corridorTrees;
    for (const auto& tree : trees_) if (nearFiringLine(tree.position, 1.1f * tree.scale)) corridorTrees.push_back(tree);
    std::vector<RockInstance> corridorRocks;
    for (const auto& rock : rocks_) if (nearFiringLine(rock.position, 0.85f * rock.scale)) corridorRocks.push_back(rock);

    // The gun's travel is hull-relative, so which world elevations are
    // reachable depends on how the hull is pitched along the firing line
    // (Hard faces the target before firing, so the hull lies along it).
    constexpr float kSlopeProbe = 2.0f;
    glm::vec2 ahead = pivotXZ + bearing * kSlopeProbe, behind = pivotXZ - bearing * kSlopeProbe;
    float hullPitch = std::atan((terrain_->heightAt(ahead.x, ahead.y) - terrain_->heightAt(behind.x, behind.y)) /
                                (2.0f * kSlopeProbe));
    constexpr float kElevationMargin = 0.02f;
    float lowest = Tank::kMinimumGunElevation + hullPitch + kElevationMargin;
    float highest = Tank::kMaximumGunElevation + hullPitch - kElevationMargin;

    // Aim points in the target's own frame: hull centre and the rear half
    // (outside the front-armor cone however the target is facing), low on
    // the hull for flat shots and on the deck for plunging ones. A quick
    // plan (scouting a firing position) only asks "is there a shot at all".
    const float alongOptions[] = {0.0f, -0.3f * opponent.hullLength()};
    const float heightOptions[] = {0.35f * opponent.height(), opponent.height()};
    const int optionCount = quick ? 1 : 2;

    // Nothing lands: fall back to Medium's flat centre-mass shot.
    TacticalPlan best;
    best.aimHeight = heightOptions[0];
    best.worldElevation = glm::clamp(0.0523599f, lowest, highest);
    float bestScore = 0.0f;
    for (int a = 0; a < optionCount; ++a) {
        for (int h = 0; h < optionCount; ++h) {
            glm::vec2 aimXZ = target.position + target.axis * alongOptions[a];
            float aimY = opponent.position().y + heightOptions[h];
            glm::vec2 aimBearing = aimXZ - pivotXZ;
            float aimDistance = glm::length(aimBearing);
            if (aimDistance < 1e-3f) continue;
            aimBearing /= aimDistance;
            // Where the muzzle will be once the turret has swung onto this
            // bearing (height held -- the pre-fire re-check covers the rest).
            glm::vec2 muzzleXZ = pivotXZ + aimBearing * muzzleReach;
            glm::vec3 muzzle(muzzleXZ.x, muzzleY, muzzleXZ.y);
            float horizontal = glm::length(aimXZ - muzzleXZ);
            for (float elevation = lowest; elevation <= highest + 1e-4f; elevation += glm::radians(1.5f)) {
                auto scoreAt = [&](float e, float powerOffset) {
                    float power = OpponentAI::solvePowerForDistance(horizontal, muzzleY - aimY, e, Projectile::kGravity,
                                                                    Tank::kMinShotSpeed, Tank::kMaxShotSpeed);
                    float speed = glm::mix(Tank::kMinShotSpeed, Tank::kMaxShotSpeed,
                                           glm::clamp(power + powerOffset, 0.0f, 1.0f));
                    glm::vec3 direction(aimBearing.x * std::cos(e), std::sin(e), aimBearing.y * std::cos(e));
                    SimulatedShot shot = simulateShot(muzzle, direction * speed, selfId, corridorTrees, corridorRocks);
                    return shot.targetDamage - kSelfDamageWeight * shot.selfDamage;
                };
                float centre = scoreAt(elevation, 0.0f);
                if (centre <= 0.0f) continue;
                float score = centre;
                if (!quick) {
                    score = 0.4f * centre + 0.15f * (scoreAt(elevation, -kPowerJitter) + scoreAt(elevation, kPowerJitter) +
                                                     scoreAt(elevation - kElevationJitter, 0.0f) +
                                                     scoreAt(elevation + kElevationJitter, 0.0f));
                }
                // Slight preference for flatter (shorter, less wind-up) shots
                // between otherwise equal candidates.
                score -= 0.001f * std::abs(glm::degrees(elevation));
                if (score > bestScore) {
                    bestScore = score;
                    best = {alongOptions[a], heightOptions[h], elevation, centre};
                }
            }
        }
    }
    return best;
}

std::optional<glm::vec2> Application::findTacticalFiringSpot(const Tank& self, const Tank& opponent,
                                                             CombatantId selfId) const {
    // Scouts a ring of nearby spots (short enough to reach on part of a
    // tank of fuel) with a quick plan from each, estimating the muzzle at
    // the same height above ground it sits at now.
    constexpr float kScoutRadius = 12.0f;
    constexpr int kScoutDirections = 8;
    constexpr float kMinOpponentDistance = 15.0f;
    glm::vec2 selfXZ(self.position().x, self.position().z);
    glm::vec2 opponentXZ(opponent.position().x, opponent.position().z);
    glm::vec3 muzzle = self.muzzleWorldPosition();
    float muzzleAboveGround = muzzle.y - terrain_->heightAt(selfXZ.x, selfXZ.y);
    float muzzleReach = glm::length(glm::vec2(muzzle.x, muzzle.z) - selfXZ);
    std::optional<glm::vec2> bestSpot;
    float bestDamage = 0.0f;
    for (int i = 0; i < kScoutDirections; ++i) {
        float angle = 6.2831853f * static_cast<float>(i) / kScoutDirections;
        glm::vec2 spot = selfXZ + kScoutRadius * glm::vec2(std::sin(angle), std::cos(angle));
        if (std::abs(spot.x) > boundaryHalfExtent_ - 6.0f || std::abs(spot.y) > boundaryHalfExtent_ - 6.0f) continue;
        if (glm::length(spot - opponentXZ) < kMinOpponentDistance || isUnderwater(spot.x, spot.y)) continue;
        bool blocked = false;
        for (const auto& obstacle : obstacles_)
            if (glm::length(spot - obstacle.center) < obstacle.radius + 3.0f) { blocked = true; break; }
        if (blocked) continue;
        float muzzleY = terrain_->heightAt(spot.x, spot.y) + muzzleAboveGround;
        TacticalPlan plan = planTacticalShot(spot, muzzleY, muzzleReach, opponent, selfId, /*quick=*/true);
        if (plan.damage > bestDamage) {
            bestDamage = plan.damage;
            bestSpot = spot;
        }
    }
    return bestSpot;
}

void Application::spawnGroundScorch(glm::vec3 point, float reach) {
    float half=terrain_->worldSize()*.5f;
    if (std::abs(point.x)>half || std::abs(point.z)>half ||
        isUnderwater(point.x,point.z)) return;
    point.y=terrain_->heightAt(point.x,point.z);
    WeaponEffects::Scorch scorch{point};
    scorch.radius*=reach;
    WeaponEffects::addBounded(scorches_,scorch,WeaponEffects::kMaxScorches);
}

void Application::updateProjectilesAndCollisions(float deltaTime) {
    // Every kTrailSpacing units of travel, drop a small fading wisp behind
    // the shell -- distance-based rather than one per frame (same idea as
    // updateTrackMarks' spacing for the tank's own tread marks), so the
    // trail's density on screen doesn't depend on framerate and doesn't
    // drop a puff every single frame at 25 units/sec.
    constexpr float kTrailSpacing = 0.5f;
    const int steps = std::max(1, int(std::ceil(deltaTime / Projectile::kStep - 0.01f)));
    for (auto& shell : projectiles_) for (int step = 0; step < steps && shell.alive; ++step) {
        glm::vec3 prePosition = shell.position;
        shell.update(deltaTime / steps);
        // Past the orange boundary there is nothing left to hit, so the shot
        // is over the moment it crosses -- otherwise an off-map shell would
        // keep the turn in Resolving for up to its whole 12 s lifetime.
        if (std::abs(shell.position.x) > boundaryHalfExtent_ || std::abs(shell.position.z) > boundaryHalfExtent_) {
            shell.alive = false;
            continue;
        }
        shell.distanceSinceLastPuff += glm::length(shell.position - prePosition);
        const glm::vec3 flight = glm::normalize(shell.velocity);
        while (shell.distanceSinceLastPuff >= kTrailSpacing) {
            shell.distanceSinceLastPuff -= kTrailSpacing;
            WeaponEffects::shellTrail(particles_, shell.position - flight * shell.distanceSinceLastPuff, flight, effectsRng_);
        }
        // Shared by every hit case below: drop the shell, spawn the flash +
        // explosion at the actual entry point along the segment (not just
        // the shell's post-move position, which can already be well past
        // the surface it hit for a fast-moving shell). Also the single
        // place accuracy-scaled tank damage is applied -- whatever the
        // shell actually hit, both tanks' distance to that point feeds the
        // same MatchState::splashDamage curve, so a direct hit on a tank
        // (distance 0, see the dedicated check below) and splash from a
        // nearby terrain/box/tree/rock hit are the same code path, not two
        // -- and both go through the same front-armor check (kFrontArmorCosine).
        WeaponEffects::Charge charge;
        if (matchEnabled_) {
            const auto& firer = matchState_.combatant(matchState_.activeCombatant());
            charge = {firer.splashRadiusMultiplier, firer.damageMultiplier > 1.0f};
        }
        auto triggerHit = [&](glm::vec3 hitPoint, WeaponEffects::Burst burst, bool onArmour = false) {
            shell.alive = false;
            spawnExplosion(hitPoint, burst, charge, onArmour);
            if (matchEnabled_) {
                glm::vec2 hitXZ(hitPoint.x, hitPoint.z);
                // Only one shot can ever be pending resolution at a time
                // (recordShotFired only works in AimFire, which is only
                // reached again once every prior shell has settled), so
                // activeCombatant() here is still whoever fired this exact
                // shell -- safe to read their IncreasedDamage/LargerSplash
                // multipliers (see MatchState::consumeArmedPowerUp) without
                // stashing per-shell metadata on the lean Projectile struct.
                const auto& firer = matchState_.combatant(matchState_.activeCombatant());
                auto splash = [&](Tank* target, CombatantId id) {
                    if (!target) return;
                    float damage = shellDamageTo(*target, hitXZ, firer.damageMultiplier,
                                                 firer.splashRadiusMultiplier);
                    if (damage <= 0.0f) return;
                    bool wasOver = matchState_.isGameOver();
                    matchState_.applyDamage(id, damage);
                    if (!wasOver && matchState_.isGameOver()) {
                        std::cout << (matchState_.winner() == CombatantId::Player ? "Player" : "Opponent")
                                  << " wins! Match over.\n";
                    }
                };
                splash(tank_.get(), CombatantId::Player);
                splash(hasOpponent_ ? opponentTank_.get() : nullptr, CombatantId::Opponent);
            }
        };

        if (auto impact = findShellImpact(shell, trees_, rocks_)) {
            switch (impact->kind) {
            case ShellImpact::Kind::Box:
                boxes_[impact->boxIndex].alive = false;
                triggerHit(impact->point, WeaponEffects::Burst::Crate);
                break;
            case ShellImpact::Kind::Water:
                shell.alive = false;
                spawnWaterSplash(impact->point);
                break;
            case ShellImpact::Kind::Terrain:
                triggerHit(impact->point, WeaponEffects::Burst::Ground);
                spawnGroundScorch(impact->point, charge.reach);
                break;
            default:
                triggerHit(impact->point, WeaponEffects::Burst::Hard, impact->kind == ShellImpact::Kind::Tank);
                if (impact->mark) {
                    impact->mark->radius *= charge.reach;
                    WeaponEffects::addBounded(hitMarks_, *impact->mark, WeaponEffects::kMaxHitMarks);
                }
                break;
            }
        }
    }

    projectiles_.erase(
        std::remove_if(projectiles_.begin(), projectiles_.end(),
                        [](const Projectile& p) { return !p.alive; }),
        projectiles_.end());

    // Once every shell fired this turn has landed and settled, hand the
    // turn back to MatchState -- to the opponent AI if it just became
    // their turn (see driveTankWithAI), or to the player otherwise. Also
    // holds off while the post-fire drive window is still open and the
    // shooter still has fuel to use it (see postFireDriveWindow_'s own
    // comment): a fast, flat shot can physically land and settle well
    // under 3 seconds after firing, and without this check that would end
    // the whole turn (not just Resolving) the instant it did, switching
    // activeCombatant() away and cutting the promised window short --
    // driveEnabled/canDriveThisFrame gate actual movement on phase, not on
    // this notification, so this is the one place that needs to know to
    // wait for it too.
    bool driveWindowOpen = postFireDriveWindow_ > 0.0f &&
        matchState_.combatant(matchState_.activeCombatant()).fuelRemaining > 0.0f;
    if (matchEnabled_ && matchState_.phase() == Phase::Resolving && projectiles_.empty() && !driveWindowOpen) {
        matchState_.notifyProjectilesSettled();
    }

    // Tanks drive through crates rather than being blocked by them (unlike
    // trees/rocks, boxes are never added to obstacles_): one falls apart as
    // soon as the hull's own outline, seen from above, reaches it.
    struct BoxCollector { Tank* tank; CombatantId id; };
    std::array<BoxCollector, 2> boxCollectors = {
        BoxCollector{tank_.get(), CombatantId::Player},
        BoxCollector{(matchEnabled_ && hasOpponent_) ? opponentTank_.get() : nullptr, CombatantId::Opponent},
    };
    for (const auto& collector : boxCollectors) {
        if (!collector.tank) continue;
        const glm::vec2 tankPos(collector.tank->position().x, collector.tank->position().z);
        const glm::vec2 ahead = glm::normalize(glm::vec2(collector.tank->forward().x, collector.tank->forward().z));
        const glm::vec2 aside(-ahead.y, ahead.x);
        for (auto& box : boxes_) {
            if (!box.alive) continue;
            const glm::vec2 to = glm::vec2(box.position.x, box.position.z) - tankPos;
            if (std::abs(glm::dot(to, ahead)) < (collector.tank->hullLength() + box.size) * 0.5f &&
                std::abs(glm::dot(to, aside)) < (collector.tank->hullWidth() + box.size) * 0.5f) {
                collapseBox(box, *collector.tank);
                // --match also hands over its power-up and puts a new crate
                // elsewhere (see collectBox). Shot crates explode instead.
                if (matchEnabled_) collectBox(box, collector.id); else box.alive = false;
            }
        }
    }

    updateWakes(deltaTime);
    for (auto& collapse : collapses_) collapse.update(deltaTime);
    if (collected_ && (collected_->age += deltaTime) >= Collected::kSeconds) collected_.reset();
    std::erase_if(collapses_, [](const CrateCollapse& c) { return c.finished(); });
    WeaponEffects::update(particles_, deltaTime, static_cast<float>(windTime_));
    for (auto& particle : particles_) {
        const float ground = terrain_->heightAt(particle.position.x, particle.position.z);
        // Smoke rolls over rising ground; what was thrown up lands and is gone.
        if (particle.gravity == 0.0f) particle.position.y = std::max(particle.position.y, ground + particle.size() * 0.2f);
        else if (particle.position.y < ground) particle.remaining = std::min(particle.remaining, particle.lifetime * 0.15f);
    }
    WeaponEffects::update(scorches_,deltaTime);
    for (auto& particle : debris_)
        particle.update(deltaTime, terrain_->heightAt(particle.position.x, particle.position.z));
    debris_.erase(std::remove_if(debris_.begin(), debris_.end(),
                                  [](const DebrisParticle& d) { return !d.alive; }),
                  debris_.end());

    for (auto& light : dynamicLights_) light.update(deltaTime);
    dynamicLights_.erase(
        std::remove_if(dynamicLights_.begin(), dynamicLights_.end(),
                        [](const DynamicLight& l) { return !l.alive; }),
        dynamicLights_.end());

    for (auto& ripple : waterRipples_) ripple.update(deltaTime);
    waterRipples_.erase(std::remove_if(waterRipples_.begin(), waterRipples_.end(),
                                        [](const WaterRipple& r) { return !r.alive; }),
                         waterRipples_.end());
}

void Application::drawFrame() {
    auto& frame = commands_->frame(currentFrame_);

    auto phaseStart = FrameProfiler::Clock::now();
    VK_CHECK(vkWaitForFences(context_->device(), 1, &frame.inFlight, VK_TRUE, UINT64_MAX));
    performanceSample_.ms[FrameProfiler::FrameFence] = FrameProfiler::elapsedMs(phaseStart);

    // No wait on the OTHER slot's fence: that used to serialize this
    // frame's CPU preparation behind the previous frame's whole GPU run
    // (leaving the GPU idle while the CPU recorded), only to protect images
    // and buffers both slots share. Host-written buffers are now per slot
    // (Pipeline's frame buffers, the HUD's vertices, the TLAS), and every
    // shared image's first barrier this frame orders after the previous
    // frame's use of it on the queue (see toAttachments and
    // betweenScenesBarriers below). The history-fence timing stays in the
    // profiler, now always ~0.
    performanceSample_.ms[FrameProfiler::HistoryFence] = 0.0;

    // This slot's fence guarantees its previous timestamps are complete.
    // Read them before resetting/reusing the same query range below; no GPU
    // wait or pipeline bubble is introduced by the profiler.
    uint32_t timestampBase = static_cast<uint32_t>(currentFrame_) * kGpuTimestampsPerFrame;
    if (performanceReporting_ && gpuTimestampsReady_[currentFrame_]) {
        std::array<uint64_t, kGpuTimestampsPerFrame> timestamps{};
        VkResult timestampResult = vkGetQueryPoolResults(
            context_->device(), gpuTimestampPool_, timestampBase, kGpuTimestampsPerFrame,
            sizeof(timestamps), timestamps.data(), sizeof(uint64_t), VK_QUERY_RESULT_64_BIT);
        if (timestampResult == VK_SUCCESS) {
            auto elapsedMs = [&](uint32_t begin, uint32_t end) {
                return static_cast<float>(timestamps[end] - timestamps[begin]) *
                       gpuTimestampPeriodNs_ / 1'000'000.0f;
            };
            float tlasMs = elapsedMs(0, 1);
            float terrainMs = elapsedMs(9, 2);  // leaf depth comes first, and counts as scenery
            float foregroundMs = elapsedMs(2, 3);
            float sceneryMs = elapsedMs(3, 4) + elapsedMs(11, 9);
            float effectsMs = elapsedMs(4, 6);
            float hudMs = elapsedMs(6, 7);
            float totalMs = elapsedMs(0, 7);
            float blend = gpuTimingInitialized_ ? 0.1f : 1.0f;
            gpuTreeShadowMs_ = glm::mix(gpuTreeShadowMs_, elapsedMs(1,11), blend);
            gpuTlasMs_ = glm::mix(gpuTlasMs_, tlasMs, blend);
            gpuTerrainMs_ = glm::mix(gpuTerrainMs_, terrainMs, blend);
            gpuForegroundMs_ = glm::mix(gpuForegroundMs_, foregroundMs, blend);
            gpuSceneryMs_ = glm::mix(gpuSceneryMs_, sceneryMs, blend);
            gpuTreeBarkMs_ = glm::mix(gpuTreeBarkMs_, elapsedMs(3, 8), blend);
            gpuFoliageDepthMs_ = glm::mix(gpuFoliageDepthMs_, elapsedMs(11, 9), blend);
            gpuFoliageLightingMs_ = glm::mix(gpuFoliageLightingMs_, elapsedMs(8, 10), blend);
            gpuOtherSceneryMs_ = glm::mix(gpuOtherSceneryMs_, elapsedMs(10, 4), blend);
            gpuEffectsMs_ = glm::mix(gpuEffectsMs_, effectsMs, blend);
            gpuHudMs_ = glm::mix(gpuHudMs_, hudMs, blend);
            gpuTotalMs_ = glm::mix(gpuTotalMs_, totalMs, blend);
            gpuTimingInitialized_ = true;

        }
    }

    uint32_t imageIndex = 0;
    phaseStart = FrameProfiler::Clock::now();
    VkResult acquireResult =
        vkAcquireNextImageKHR(context_->device(), swapchain_->handle(), UINT64_MAX,
                               frame.imageAvailable, VK_NULL_HANDLE, &imageIndex);
    performanceSample_.ms[FrameProfiler::Acquire] = FrameProfiler::elapsedMs(phaseStart);
    if (acquireResult == VK_ERROR_OUT_OF_DATE_KHR) {
        profiler_.clear();
        performanceWarmup_ = 60;
        gpuTimingInitialized_ = false;
        gpuTimestampsReady_.fill(false);
        recreateSwapchainDependentResources();
        return;
    }
    if (acquireResult != VK_SUCCESS && acquireResult != VK_SUBOPTIMAL_KHR) {
        throw std::runtime_error("failed to acquire swapchain image");
    }

    VK_CHECK(vkResetFences(context_->device(), 1, &frame.inFlight));
    VK_CHECK(vkResetCommandBuffer(frame.commandBuffer, 0));

    VkExtent2D extent = swapchain_->extent();
    float aspect = static_cast<float>(extent.width) / static_cast<float>(extent.height);

    Pipeline::FrameUBO ubo{};
    ubo.view = camera_.viewMatrix();
    // Unjittered: used below for the crosshair/aim-point projection, which
    // must stay pixel-stable -- only ubo.proj (sent to the GPU for actual
    // rendering) gets the sub-pixel jitter.
    glm::mat4 unjitteredProj = camera_.projMatrix(aspect);
    glm::mat4 jitteredProj = unjitteredProj;
    // Sub-pixel jitter for TAA (see TaaBlendPass): a different NDC offset
    // each frame lets the history blend reconstruct detail between pixel
    // centers over several frames instead of always sampling the same
    // point. glm::perspective's symmetric frustum leaves [2][0]/[2][1] at
    // 0, so adding a small value there is a clean, depth-independent NDC
    // offset -- the standard technique, rather than a separate post-multiply.
    // In internal-resolution pixels: the jitter walks the *rendered*
    // pixel grid, which is what lets TAA reconstruct output pixels between
    // them when renderScale_ < 1.
    const VkExtent2D sceneExtent = swapchain_->renderExtent();
    // Without TAA nothing averages the offsets out, so the picture would shake.
    const glm::vec2 jitter = taaEnabled_ ? haltonJitter(frameCounter_) - glm::vec2(0.5f) : glm::vec2(0.0f);
    const glm::vec2 jitterNDC = jitter * glm::vec2(2.0f / sceneExtent.width, 2.0f / sceneExtent.height);
    jitteredProj[2][0] += jitterNDC.x;
    jitteredProj[2][1] += jitterNDC.y;
    ubo.proj = jitteredProj;
    // On the very first frame there's no real "previous" matrix yet --
    // using the leftover identity default would make reprojection treat
    // world position as if it were already clip space, which can land
    // inside the [0,1] UV bounds check near the world origin and read
    // scrambled, unrelated history-texture pixels there. Self-reproject
    // (this frame onto itself) instead, which is always valid and just
    // reads the neutral 1.0 the history buffer was cleared to.
    if (firstFrame_) {
        prevViewProj_ = unjitteredProj * ubo.view;
        prevCameraPos_ = camera_.position();
        prevWindTime_ = static_cast<float>(windTime_);
        firstFrame_ = false;
    }
    ubo.prevViewProj = prevViewProj_;
    ubo.viewProjUnjittered = unjitteredProj * ubo.view;
    ubo.prevCameraPos = glm::vec4(prevCameraPos_, 0.0f);
    // Unlike prevViewProj/prevCameraPos, no first-frame self-reprojection
    // case here -- Tank's own snapshot is already taken before the first
    // update() call's initial ground/suspension settling, so frame 1 can
    // show a brief, harmless spurious velocity in the debug view (see
    // TonemapPass) while the tank settles onto the terrain; nothing else
    // consumes this data yet.
    ubo.prevTankHullModel[0] = tank_->prevHullWorldMatrix();
    ubo.prevTankTurretModel[0] = tank_->prevTurretWorldMatrix();
    ubo.prevTankBarrelModel[0] = tank_->prevBarrelWorldMatrix();
    if (hasOpponent_) {
        ubo.prevTankHullModel[1] = opponentTank_->prevHullWorldMatrix();
        ubo.prevTankTurretModel[1] = opponentTank_->prevTurretWorldMatrix();
        ubo.prevTankBarrelModel[1] = opponentTank_->prevBarrelWorldMatrix();
    }
    for (size_t i = 0; i < wrecks_.size(); ++i) {
        if (!wrecks_[i].moving()) continue;
        const TankWreck::Hull place = wreckHull(static_cast<CombatantId>(i));
        ubo.prevTankHullModel[i] = wrecks_[i].hullPose(place, true) * ubo.prevTankHullModel[i];
        ubo.prevTankTurretModel[i] = wrecks_[i].turretPose(place, true) * ubo.prevTankTurretModel[i];
        ubo.prevTankBarrelModel[i] = wrecks_[i].turretPose(place, true) * ubo.prevTankBarrelModel[i];
    }
    ubo.windTime = glm::vec4(static_cast<float>(windTime_), prevWindTime_,
                             shadowsEnabled_ ? 1.0f : 0.0f, reflectionRaysEnabled_ ? 1.0f : 0.0f);
    ubo.lightDir = glm::vec4(glm::normalize(kSunlight), 0.0f);
    // cameraPos.w rides along as a per-frame varying seed for the shadow
    // jitter in basic.frag -- without it, the jitter is a pure function of
    // gl_FragCoord alone, so a static camera+tank gets the IDENTICAL 3
    // sample directions every frame. Temporal accumulation then has nothing
    // to actually average over time: it just converges immediately to
    // whichever single noisy 3-sample dice-roll each pixel happened to get,
    // which reads as a fixed, blotchy, overly dark pattern rather than a
    // smooth soft shadow. Varying the seed each frame is what lets many
    // frames' worth of *different* samples actually accumulate into
    // something smooth.
    ubo.cameraPos = glm::vec4(camera_.position(), static_cast<float>(frameCounter_ % 1024));
    static_assert(WeaponEffects::kMaxScorches == 16); // shader/FrameUBO capacity
    static_assert(WeaponEffects::kMaxHitMarks == 16);
    ubo.weaponEffects.y = static_cast<float>(hitMarks_.size());
    for (size_t i = 0; i < hitMarks_.size(); ++i) ubo.hitMarks[i] = glm::vec4(hitMarks_[i].position, hitMarks_[i].radius);
    ubo.weaponEffects.x = static_cast<float>(scorches_.size());
    for (size_t i=0; i<scorches_.size(); ++i) {
        ubo.scorchPositionRadius[i] = glm::vec4(scorches_[i].position,scorches_[i].radius);
        ubo.scorchParameters[i].x = scorches_[i].opacity();
    }
    // dynamicLights_ is already capped at kMaxDynamicLights (see
    // spawnDynamicLight), so this is a direct copy; the UBO arrays default-
    // initialize to all-zero (see Pipeline::FrameUBO), which basic.frag
    // reads as "inactive slot" via the w=radius/w=intensity being 0.
    for (size_t i = 0; i < dynamicLights_.size(); ++i) {
        const DynamicLight& light = dynamicLights_[i];
        ubo.dynamicLightPosRadius[i] = glm::vec4(light.position, light.radius);
        ubo.dynamicLightColorIntensity[i] = glm::vec4(light.color, light.currentIntensity());
    }
    // A power-up just collected: up out of its crate and over the tank, which it then
    // travels with. Looking down the gun, that is where the target is, so it goes to
    // one side.
    float powerUpSize = 0.0f;
    glm::vec4 powerUpMotion(0.0f);
    if (collected_ && awayCameraTarget_ == AwayCameraTarget::None) {
        const bool aiming = referenceView_.empty() && cameraMode_ == CameraMode::TurretAim;
        const float rise = 1.0f - std::pow(1.0f - std::min(collected_->age / 0.7f, 1.0f), 3.0f);
        const glm::vec3 right = glm::normalize(glm::cross(camera_.front(), glm::vec3(0, 1, 0)) + glm::vec3(1e-5f, 0, 0));
        const glm::vec3 over = aiming ? right * 2.4f + glm::vec3(0, 1.5f, 0) : glm::vec3(0, 3.3f, 0);
        const glm::vec3 at = tank_->position() + glm::mix(collected_->from, over, rise);
        const float turn = collected_->age * 3.6f;
        powerUpSize = (aiming ? 0.46f : 0.80f) * glm::smoothstep(0.0f, 0.35f, collected_->age) *
                      glm::smoothstep(0.0f, 0.25f, Collected::kSeconds - collected_->age);
        if (collected_->size > 0.0f) powerUpMotion = glm::vec4(at - collected_->position, turn - collected_->turn);
        collected_->position = at;
        collected_->turn = turn;
        collected_->size = powerUpSize;
        if (const size_t slot = dynamicLights_.size(); slot < size_t(kMaxDynamicLights)) {
            ubo.dynamicLightPosRadius[slot] = glm::vec4(at, 6.0f);
            ubo.dynamicLightColorIntensity[slot] = glm::vec4(PowerUpShape::glow(collected_->type), 5.0f * powerUpSize);
        }
    }
    // A burning wreck's own glow and blackened ground. Added here rather than to
    // the lists above, where they would expire or be pushed out by newer ones.
    for (size_t i = 0; i < wrecks_.size(); ++i) {
        if (!wrecks_[i].wrecked()) continue;
        const TankWreck::Hull place = wreckHull(static_cast<CombatantId>(i));
        if (const size_t slot = dynamicLights_.size() + (powerUpSize > 0.0f); slot < size_t(kMaxDynamicLights)) {
            ubo.dynamicLightPosRadius[slot] = glm::vec4(wrecks_[i].seat(place, {0.0f, 1.25f, -0.2f}), 9.0f);
            ubo.dynamicLightColorIntensity[slot] = glm::vec4(1.0f, 0.42f, 0.10f, 3.2f * wrecks_[i].fire() * wrecks_[i].flicker());
        }
        if (const size_t slot = scorches_.size(); slot < WeaponEffects::kMaxScorches && !isUnderwater(place.position.x, place.position.z)) {
            ubo.weaponEffects.x = static_cast<float>(slot + 1);
            ubo.scorchPositionRadius[slot] = glm::vec4(place.position, place.size.z * 1.45f);
            ubo.scorchParameters[slot].x = wrecks_[i].scorched();
        }
    }
    const Tank* wakeTanks[] = {tank_.get(), hasOpponent_ ? opponentTank_.get() : nullptr};
    for (size_t i = 0; i < wakes_.size(); ++i) {
        if (!wakeTanks[i]) continue;
        ubo.wakePoints[i] = wakes_[i].packed();
        ubo.wakeBounds[i] = wakes_[i].bounds(wakeTanks[i]->hullWidth() * 0.5f);
    }
    // Wave sources for the water shading normal (see frame.glsl's
    // waterWaves). Unlike the capped lights above, waterRipples_ routinely
    // exceeds the slot count while wading (each track drops one every 0.72
    // units of travel), so rank by current wave slope and take the
    // strongest -- dropping the faintest tail-end ripples, not the newest.
    {
        std::vector<glm::vec4> waves;
        waves.reserve(waterRipples_.size());
        for (const auto& ripple : waterRipples_) {
            float slope = ripple.waveSlope();
            // Below ~0.005 the deflection is under half a degree -- invisible.
            if (slope < 0.005f) continue;
            waves.push_back(
                glm::vec4(ripple.position.x, ripple.position.z, ripple.radius(), slope));
        }
        size_t count = std::min(waves.size(), Pipeline::kMaxWaterWaves);
        std::partial_sort(waves.begin(), waves.begin() + count, waves.end(),
                          [](const glm::vec4& a, const glm::vec4& b) { return a.w > b.w; });
        // Unfilled slots stay all-zero from ubo's default init, which the
        // shader loop reads as "inactive" via w == 0, same as the lights.
        for (size_t i = 0; i < count; ++i) ubo.waterWaves[i] = waves[i];
    }
    // Round-robin cascade refresh: cascade 0 (the 18-unit clipmap, where
    // wind sway and nearby detail actually read) re-renders every frame;
    // cascades 1 and 2 refresh every 2nd and 4th frame, on offset phases so
    // they never both land on the same frame. Their content lags wind sway
    // and camera translation by up to 1/3 frames, which is below what reads
    // at 18+/50+ units. All three refresh together whenever the map is
    // uninitialized or a mode toggle just reset shadow history. The
    // UBO carries each cascade's *rendered* matrix, so skipped cascades stay
    // self-consistent -- see treeShadowRenderedMatrices_'s comment.
    std::array<bool, TreeShadowCascades::kCount> cascadeUpdates{};
    {
        const bool forceAllCascades = shadowHistoryReset_ || !treeShadowMap_->initialized();
        const auto freshMatrices =
            TreeShadowCascades::build(camera_.position(), glm::vec3(ubo.lightDir));
        // Below the high ray-quality preset every cascade refreshes half as
        // often (every 2nd/4th/8th frame, still on non-colliding phases):
        // near leaf shadows then sway at half the frame rate, which at
        // 30-40 fps reads as a slight stepping rather than lag.
        const bool halfRate = rayQualityPreset_ < 2;
        for (uint32_t i = 0; i < TreeShadowCascades::kCount; ++i) {
            const bool scheduled = halfRate
                ? (i == 0 ? frameCounter_ % 2 == 0 : i == 1 ? frameCounter_ % 4 == 1 : frameCounter_ % 8 == 3)
                : (i == 0 || (i == 1 ? frameCounter_ % 2 == 0 : frameCounter_ % 4 == 2));
            cascadeUpdates[i] = forceAllCascades || scheduled;
            if (cascadeUpdates[i]) treeShadowRenderedMatrices_[i] = freshMatrices[i];
        }
    }
    ubo.treeShadowMatrices = treeShadowRenderedMatrices_;
    ubo.treeShadowWidths = glm::vec4(2.f*TreeShadowCascades::kHalfWidths[0],
        2.f*TreeShadowCascades::kHalfWidths[1],2.f*TreeShadowCascades::kHalfWidths[2],TreeShadowCascades::kDepthRange);
    ubo.treeShadowParams = glm::vec4(float(treeShadowMode_),float(TreeShadowCascades::kResolution),
                                    shadowHistoryReset_ ? 1.f : 0.f, aoEnabled_ ? 1.f : 0.f);
    ubo.skyZenith.w = float(bouncedLight_);
    ubo.rayBudget.x = float(rayQualityPreset_);
    gatherMovingSolids(ubo);
    pipeline_->updateFrameUBO(currentFrame_, ubo);
    shadowHistoryReset_ = false;

    // Cull repeated static props and group their transforms by shared
    // mesh/material variant and projected-size LOD. Each non-empty group is
    // submitted in batches. Bark and rocks use hysteresis; foliage boughs
    // select a single level using their individual projected sizes.
    phaseStart = FrameProfiler::Clock::now();
    glm::mat4 viewProjection = ubo.proj * ubo.view;
    const auto planes = frustumPlanes(viewProjection);
    constexpr size_t kLodCount = 3;
    const size_t treeVariantCount = treeBarkMeshes_.size();
    const size_t rockVariantCount = rockMeshes_.size();
    auto& treeGroups = treeInstanceGroups_;
    treeGroups.resize(treeVariantCount * kLodCount);
    for (auto& group : treeGroups) group.clear();
    auto& foliageGroups = foliageInstanceGroups_;
    foliageGroups.resize(treeVariantCount);
    for (size_t variant=0;variant<treeVariantCount;++variant) {
        foliageGroups[variant].resize(treeFoliageGroups_[variant].size()*4);
        for (auto& group : foliageGroups[variant]) group.clear();
    }
    std::vector<std::vector<glm::mat4>> rockGroups(rockVariantCount * kLodCount);
    std::vector<std::vector<glm::mat4>> smallRockGroups(smallRockMeshes_.size());
    std::vector<std::vector<glm::mat4>> shrubGroups(shrubMeshes_.size());
    std::vector<std::vector<glm::mat4>> reedGroups(reedMeshes_.size());
    std::vector<std::vector<glm::mat4>> weedGroups(weedMeshes_.size());
    std::vector<std::vector<glm::mat4>> hedgeGroups(hedgeMeshes_.size());
    // Projected sizes in *rendered* pixels: below full render scale, detail
    // finer than an internal pixel is lost before TAA ever upsamples it, so
    // LOD bands follow the internal resolution rather than the window's.
    float viewportHeight = static_cast<float>(swapchain_->renderExtent().height);

    for (TreeInstance& tree : trees_) {
        if (treeLodMode_ == TreeLodMode::Hidden) break;
        glm::vec3 center = tree.position + glm::vec3(0.0f, 2.4f * tree.scale, 0.0f);
        float radius = 3.5f * tree.scale;
        if (!sphereIntersectsFrustum(planes, center, radius)) continue;
        float projectedRadius =
            projectedRadiusPixels(ubo.view, ubo.proj, viewportHeight, center, radius);
        // Raised from 90/45 after profiling on the Arc A370M target: with
        // grove clustering, the old bands kept several full-detail bark
        // meshes on screen at once (~10ms of a ~47ms frame in the bark
        // pass alone). At 720p a 3.5-unit-radius tree crosses 130px of
        // projected radius only within ~14 units -- close enough that the
        // full skeleton's silhouette detail is actually resolvable.
        tree.lod = selectLodWithHysteresis(tree.lod, projectedRadius,
                                           /*nearThreshold=*/130.0f,
                                           /*farThreshold=*/70.0f);
        if (treeLodMode_ == TreeLodMode::Far) tree.lod = 2;
        if (treeLodMode_ == TreeLodMode::Full) tree.lod = 0;
        size_t group = static_cast<size_t>(tree.lod) * treeVariantCount + tree.meshVariant;
        RasterInstance placement = windInstance(tree.worldMatrix(), ubo.windTime.x, ubo.windTime.y);
        treeGroups[group].push_back(placement);
        const float bendStrength = glm::length(glm::vec3(placement.wind));
        const auto& boughs = treeFoliageGroups_[tree.meshVariant];
        bool firstSelection = tree.foliageLods.size() != boughs.size();
        tree.foliageLods.resize(boughs.size());
        for (size_t j=0;j<boughs.size();++j) {
            const auto& bough = boughs[j];
            glm::vec3 boughCenter = glm::vec3(placement.model * glm::vec4(bough.center,1));
            float cullRadius = treeLodMode_ == TreeLodMode::Previous ? bough.radius : bough.cullRadius;
            float maxHeight = std::max(bough.center.y+cullRadius,0.f);
            float windPadding = bendStrength * maxHeight * maxHeight;
            if (!sphereIntersectsFrustum(planes,boughCenter,(cullRadius+windPadding)*tree.scale)) continue;
            float pixelsPerUnit = projectedRadiusPixels(ubo.view,ubo.proj,viewportHeight,boughCenter,tree.scale);
            const auto& previous = tree.foliageLods[j];
            auto selection = treeLodMode_ == TreeLodMode::Far ? FoliageLod::Selection{2,2,1}
                : treeLodMode_ == TreeLodMode::Full ? FoliageLod::Selection{0,0,1}
                : treeLodMode_ == TreeLodMode::Previous ? FoliageLod::select(pixelsPerUnit*bough.radius)
                : FoliageLod::selectByFootprint(pixelsPerUnit,previous.fine,bough.seed);
            float reactive = firstSelection ? 1.f
                : std::min(FoliageLod::coverageChange(selection,previous)*4.f,1.f);
            tree.foliageLods[j] = selection;
            auto instance = placement;
            // Leaf detail fades in from about 30 m to 10 m, so nothing
            // jumps where the near level starts. True outlines show within 6 m,
            // or 3 m for pine needles, which are too thin to draw further off.
            const float closeness = glm::clamp((pixelsPerUnit - 20.f) / 40.f, 0.f, 1.f);
            const bool pine = tree.meshVariant / 2 == static_cast<int>(TreeGenerator::Species::Pine);
            const bool close = selection.fine == 0 && pixelsPerUnit > (pine ? 190.f : 110.f) && treeLodMode_ != TreeLodMode::Previous;
            // Further than about 17 m, flutter moves a leaf by less than a pixel.
            const float flutter = glm::clamp((pixelsPerUnit - 35.f) / 40.f, 0.f, 1.f);
            if (selection.fine == 0 && flutter > 0.f) {
                instance.wind.w = leafFlutter(boughCenter,ubo.windTime.x,flutter);
                instance.previousWind.w = leafFlutter(boughCenter,ubo.windTime.y,flutter);
            }
            instance.foliageFade = glm::vec4(1.f,selection.fine == 0 ? 1.f + closeness : 0.f,
                bough.seed + static_cast<uint32_t>(&tree-trees_.data())*127u,reactive);
            foliageGroups[tree.meshVariant][j*4+(close ? 3 : selection.fine)].push_back(instance);
        }
    }
    for (RockInstance& rock : rocks_) {
        glm::vec3 center = rock.position + glm::vec3(0.0f, 0.4f * rock.scale, 0.0f);
        float radius = 1.4f * rock.scale;
        if (!sphereIntersectsFrustum(planes, center, radius)) continue;
        float projectedRadius =
            projectedRadiusPixels(ubo.view, ubo.proj, viewportHeight, center, radius);
        rock.lod = selectLodWithHysteresis(rock.lod, projectedRadius,
                                           /*nearThreshold=*/55.0f,
                                           /*farThreshold=*/20.0f);
        size_t group = static_cast<size_t>(rock.lod) * rockVariantCount + rock.meshVariant;
        rockGroups[group].push_back(rock.worldMatrix());
    }
    for (const RockInstance& rock : smallRocks_) {
        constexpr float kSmallRockDrawDistance = 55.0f;
        if (glm::distance(camera_.position(), rock.position) > kSmallRockDrawDistance) continue;
        glm::vec3 center = rock.position + glm::vec3(0.0f, 0.15f * rock.scale, 0.0f);
        if (sphereIntersectsFrustum(planes, center, 0.4f * rock.scale))
            smallRockGroups[rock.meshVariant].push_back(rock.worldMatrix());
    }
    for (ShrubInstance& shrub : shrubs_) {
        glm::vec3 center = shrub.position + glm::vec3(0.0f, 0.45f * shrub.scale, 0.0f);
        float radius = 0.95f * shrub.scale;
        if (!sphereIntersectsFrustum(planes, center, radius)) continue;
        shrub.lod = selectLodWithHysteresis(
            shrub.lod, projectedRadiusPixels(ubo.view, ubo.proj, viewportHeight, center, radius),
            /*nearThreshold=*/42.0f, /*farThreshold=*/17.0f);
        shrubGroups[shrub.lod * PlantGeometry::kShrubVariants + shrub.meshVariant].push_back(shrub.worldMatrix());
    }
    for (Hedgerows::Piece& hedge : hedges_) {
        const glm::vec3 center = hedge.position + glm::vec3(0.0f, 0.5f * hedge.height, 0.0f);
        const float radius = 1.35f;
        if (!sphereIntersectsFrustum(planes, center, radius)) continue;
        const float size = projectedRadiusPixels(ubo.view, ubo.proj, viewportHeight, center, radius);
        // Each step down happens at a tenth smaller than the step up.
        static constexpr float kSizes[] = {95.0f, 48.0f, 25.0f, 12.0f};
        int lod = 0;
        while (lod < 4 && size < kSizes[lod] * (hedge.lod > lod ? 1.1f : 1.0f)) ++lod;
        hedge.lod = lod;
        hedgeGroups[lod * PlantGeometry::kHedgeVariants + hedge.meshVariant].push_back(hedge.worldMatrix());
    }
    for (ReedInstance& reed : reeds_) {
        // Only worth drawing where they can be made out.
        constexpr float kReedDrawDistance = 55.0f;
        if (glm::distance(camera_.position(), reed.position) > kReedDrawDistance) continue;
        glm::vec3 center = reed.position + glm::vec3(0.0f, 0.6f * reed.scale, 0.0f);
        float radius = 0.9f * reed.scale;
        if (!sphereIntersectsFrustum(planes, center, radius)) continue;
        // Blades are thinner than a pixel sooner than leaves are.
        reed.lod = selectLodWithHysteresis(
            reed.lod, projectedRadiusPixels(ubo.view, ubo.proj, viewportHeight, center, radius),
            /*nearThreshold=*/52.0f, /*farThreshold=*/24.0f);
        reedGroups[reed.lod * PlantGeometry::kReedVariants + reed.meshVariant].push_back(reed.worldMatrix());
    }
    for (WeedInstance& weed : weeds_) {
        // They shrink into the grass before they go, or they would pop up all
        // over the open ground.
        constexpr float kWeedFadeDistance = 34.0f, kWeedDrawDistance = 48.0f;
        const float distance = glm::distance(camera_.position(), weed.position);
        if (distance > kWeedDrawDistance) continue;
        const glm::vec3 center = weed.position + glm::vec3(0.0f, 0.28f * weed.scale, 0.0f);
        const float radius = 0.60f * weed.scale;
        if (!sphereIntersectsFrustum(planes, center, radius)) continue;
        weed.lod = selectLodWithHysteresis(
            weed.lod, projectedRadiusPixels(ubo.view, ubo.proj, viewportHeight, center, radius),
            /*nearThreshold=*/70.0f, /*farThreshold=*/28.0f);
        const float shown = 1.0f - glm::smoothstep(kWeedFadeDistance, kWeedDrawDistance, distance);
        weedGroups[weed.lod * PlantGeometry::kWeedVariants + weed.meshVariant].push_back(
            glm::scale(weed.worldMatrix(), glm::vec3(shown)));
    }
    struct InstanceBatch {
        uint32_t first = 0;
        uint32_t count = 0;
    };
    std::vector<RasterInstance> rasterInstances;
    // reeds_ is left out of this reserve: most of the map's are beyond
    // kReedDrawDistance in any one frame.
    rasterInstances.reserve(trees_.size()*64 + rocks_.size() + smallRocks_.size() +
                                     shrubs_.size());
    auto appendGroups = [&](const auto& groups, bool wind = false) {
        // Named out here: MSVC cannot work it out inside the loops.
        using Instance = typename std::decay_t<decltype(groups)>::value_type::value_type;
        std::vector<InstanceBatch> batches;
        batches.reserve(groups.size());
        for (const auto& group : groups) {
            batches.push_back({static_cast<uint32_t>(rasterInstances.size()), static_cast<uint32_t>(group.size())});
            for (const auto& value : group) {
                if constexpr (std::is_same_v<Instance, RasterInstance>)
                    rasterInstances.push_back(value);
                else
                    // previousModel = value (not the struct's identity
                    // default) matters here even for static rocks/crates --
                    // otherwise their motion-vector reprojection would jump
                    // from the world origin every frame.
                    rasterInstances.push_back(wind ? windInstance(value,ubo.windTime.x,ubo.windTime.y)
                                                   : RasterInstance{value, value});
            }
        }
        return batches;
    };
    std::vector<InstanceBatch> treeBatches = appendGroups(treeGroups);
    std::vector<InstanceBatch> rockBatches = appendGroups(rockGroups);
    std::vector<InstanceBatch> smallRockBatches = appendGroups(smallRockGroups);
    std::vector<InstanceBatch> shrubBatches = appendGroups(shrubGroups, true);
    std::vector<InstanceBatch> reedBatches = appendGroups(reedGroups, true);
    std::vector<InstanceBatch> weedBatches = appendGroups(weedGroups, true);
    std::vector<InstanceBatch> hedgeBatches = appendGroups(hedgeGroups, true);
    performanceSample_.visibleProps = static_cast<double>(rasterInstances.size());
    // Wheels and track shoes also carry where they were, or they smear as they turn.
    auto movingGear = [](const Tank& tank) {
        const auto now = tank.gearTransforms(), before = tank.prevGearTransforms();
        std::vector<std::vector<RasterInstance>> groups(now.size());
        for (size_t i = 0; i < now.size(); ++i)
            for (size_t j = 0; j < now[i].size(); ++j) groups[i].push_back({now[i][j], before[i][j]});
        return groups;
    };
    auto gearBatches = appendGroups(movingGear(*tank_));
    // hasOpponent_ is false whenever opponentTank_ was never placed (see
    // initialize()) -- skip it rather than draw a second tank sitting at
    // whatever default pose an unplaced Tank happens to have.
    std::vector<InstanceBatch> opponentGearBatches;
    if (hasOpponent_) opponentGearBatches = appendGroups(movingGear(*opponentTank_));

    // The running gear is drawn from baked instances, so a wreck's pose goes into
    // those; drawTankParts applies it to the rest.
    auto poseGear = [&](CombatantId id, const std::vector<InstanceBatch>& batches) {
        const TankWreck& wreck = wrecks_[static_cast<size_t>(id)];
        if (!wreck.wrecked()) return;
        const TankWreck::Hull place = wreckHull(id);
        const glm::mat4 now = wreck.hullPose(place), before = wreck.hullPose(place, true);
        for (const auto& batch : batches)
            for (uint32_t i = batch.first; i < batch.first + batch.count; ++i) {
                rasterInstances[i].model = now * rasterInstances[i].model;
                rasterInstances[i].previousModel = before * rasterInstances[i].previousModel;
            }
    };
    poseGear(CombatantId::Player, gearBatches);
    if (hasOpponent_) poseGear(CombatantId::Opponent, opponentGearBatches);
    std::vector<VkDrawIndexedIndirectCommand> foliageDraws;
    std::vector<InstanceBatch> foliageBatches(treeVariantCount);
    // The close leaves come first in each batch; this many draws of them.
    std::vector<uint32_t> closeFoliageDraws(treeVariantCount);
    for (size_t variant=0;variant<treeVariantCount;++variant) {
        foliageBatches[variant].first=static_cast<uint32_t>(foliageDraws.size());
        auto batches=appendGroups(foliageGroups[variant]);
        for (bool close : {true, false}) for (size_t j=0;j<batches.size();++j) {
            if (!batches[j].count || (j%4 == 3) != close) continue;
            closeFoliageDraws[variant] += close;
            const auto& bough = treeFoliageGroups_[variant][j/4];
            auto draw = j%4 == 3 ? bough.close : bough.levels[j%4];
            if (treeLodMode_ == TreeLodMode::Previous && j%4 != 0)
                draw = j%4 == 1 ? bough.shadowMedium : bough.shadowFar;
            draw.instanceCount=batches[j].count;
            draw.firstInstance=batches[j].first;
            foliageDraws.push_back(draw);
            performanceSample_.treeTriangles += double(draw.indexCount/3)*draw.instanceCount;
        }
        foliageBatches[variant].count=static_cast<uint32_t>(foliageDraws.size())-foliageBatches[variant].first;
    }
    // Shadow caster lists are independent of camera visibility and visual
    // LOD. A tree shares one placement across all of its bough draw ranges.
    std::array<std::vector<InstanceBatch>, TreeShadowCascades::kCount> shadowBatches;
    std::array<std::vector<InstanceBatch>, TreeShadowCascades::kCount> shadowFoliageBatches;
    if (shadowsEnabled_ && treeShadowMode_ != 0) {
        for (uint32_t cascade=0; cascade<TreeShadowCascades::kCount; ++cascade) {
            // Skipped cascades keep their previous map contents (and their
            // rendered matrix in the UBO), so they need no caster batches.
            if (!cascadeUpdates[cascade]) continue;
            std::vector<std::vector<RasterInstance>> groups(treeVariantCount);
            for (const auto& tree : trees_) {
                auto placement = windInstance(tree.worldMatrix(),ubo.windTime.x,ubo.windTime.y);
                const auto& bounds = treeShadowBounds_[tree.meshVariant];
                float height = std::max(bounds.y+bounds.w,0.f);
                float padding = glm::length(glm::vec3(placement.wind)) * height * height;
                glm::vec3 center = glm::vec3(placement.model*glm::vec4(glm::vec3(bounds),1));
                if (TreeShadowCascades::intersects(ubo.treeShadowMatrices[cascade],center,
                                                  (bounds.w+padding)*tree.scale))
                    groups[tree.meshVariant].push_back(placement);
            }
            shadowBatches[cascade] = appendGroups(groups);
            shadowFoliageBatches[cascade].resize(treeVariantCount);
            for (size_t variant=0; variant<treeVariantCount; ++variant) {
                const auto& placements = shadowBatches[cascade][variant];
                auto& batch = shadowFoliageBatches[cascade][variant];
                batch.first = static_cast<uint32_t>(foliageDraws.size());
                if (!placements.count) continue;
                for (const auto& bough : treeFoliageGroups_[variant]) {
                    // Low ray quality draws the near cascade from the
                    // medium shadow mesh too.
                    auto draw = cascade == 2 ? bough.shadowFar
                        : cascade == 1 || rayQualityPreset_ == 0 ? bough.shadowMedium : bough.shadowNear;
                    draw.firstInstance = placements.first;
                    draw.instanceCount = placements.count;
                    foliageDraws.push_back(draw);
                }
                batch.count = static_cast<uint32_t>(foliageDraws.size()) - batch.first;
            }
        }
    }
    // Bushes and reeds near enough for their shadows to show.
    std::array<std::vector<InstanceBatch>, TreeShadowCascades::kCount> shadowShrubBatches, shadowReedBatches,
        shadowHedgeBatches, shadowWeedBatches;
    if (shadowsEnabled_ && treeShadowMode_ != 0) {
        for (uint32_t cascade = 0; cascade < TreeShadowCascades::kCount; ++cascade) {
            if (!cascadeUpdates[cascade]) continue;
            auto casters = [&](const auto& plants, int variants, float radius) {
                std::vector<std::vector<glm::mat4>> groups(variants);
                for (const auto& plant : plants)
                    if (TreeShadowCascades::intersects(ubo.treeShadowMatrices[cascade],
                            plant.position + glm::vec3(0.0f, 0.5f * plant.scale, 0.0f), radius * plant.scale))
                        groups[plant.meshVariant].push_back(plant.worldMatrix());
                return appendGroups(groups, true);
            };
            shadowShrubBatches[cascade] = casters(shrubs_, PlantGeometry::kShrubVariants, 1.0f);
            std::vector<std::vector<glm::mat4>> hedges(PlantGeometry::kHedgeVariants);
            for (const auto& hedge : hedges_)
                if (TreeShadowCascades::intersects(ubo.treeShadowMatrices[cascade],
                        hedge.position + glm::vec3(0.0f, 0.5f * hedge.height, 0.0f), 1.35f))
                    hedges[hedge.meshVariant].push_back(hedge.worldMatrix());
            shadowHedgeBatches[cascade] = appendGroups(hedges, true);
            if (cascade < 2) shadowReedBatches[cascade] = casters(reeds_, PlantGeometry::kReedVariants, 1.0f);
            if (cascade < 1) shadowWeedBatches[cascade] = casters(weeds_, PlantGeometry::kWeedVariants, 0.6f);
        }
    }
    pipeline_->updateInstances(currentFrame_, rasterInstances);
    pipeline_->updateFoliageDraws(currentFrame_, foliageDraws);
    performanceSample_.ms[FrameProfiler::Visibility] = FrameProfiler::elapsedMs(phaseStart);
    // Unjittered on purpose -- see FrameUBO::viewProjUnjittered's comment.
    // Only ubo.proj (rasterization) carries the TAA jitter; every consumer
    // of prevViewProj (motion vectors, shadow/AO history reprojection)
    // needs the stable matrix, or the per-frame jitter delta leaks into
    // reprojection as a spurious sub-pixel motion.
    prevViewProj_ = unjitteredProj * ubo.view;
    prevCameraPos_ = camera_.position();
    prevWindTime_ = ubo.windTime.x;
    ++frameCounter_;

    // See ScreenshotRequest's comment: read straight from GPU memory later
    // in this same command buffer (right before the present transition,
    // once everything -- including the HUD -- has been drawn) rather than
    // relying on any OS-level screenshot tool.
    bool captureScreenshot = screenshotRequest_.has_value() && frameCounter_ == screenshotRequest_->atFrame;
    std::unique_ptr<Buffer> screenshotBuffer;

    phaseStart = FrameProfiler::Clock::now();
    const bool rayTracingNeeded = shadowsEnabled_ || reflectionRaysEnabled_;
    auto rayInstances = rayTracingNeeded ? gatherRayTracingInstances()
        : std::vector<AccelerationStructure::Instance>{};
    performanceSample_.tlasInstances = static_cast<double>(rayInstances.size());
    performanceSample_.ms[FrameProfiler::TlasGather] = FrameProfiler::elapsedMs(phaseStart);
    phaseStart = FrameProfiler::Clock::now();
    DrawStatistics::calls = 0;

    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    VK_CHECK(vkBeginCommandBuffer(frame.commandBuffer, &beginInfo));

    vkCmdResetQueryPool(frame.commandBuffer, gpuTimestampPool_, timestampBase,
                        kGpuTimestampsPerFrame);
    vkCmdWriteTimestamp2(frame.commandBuffer, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                         gpuTimestampPool_, timestampBase + 0);

    // Rebuild this slot only when its scene changes and ray queries are enabled
    // (acceleration structure builds can't happen inside a dynamic
    // rendering scope, so this must be before vkCmdBeginRendering). Read by
    // basic.frag via ray query for shadow tracing.
    if (rayTracingNeeded)
        performanceSample_.tlasRebuilds = sceneAS_->rebuild(frame.commandBuffer, currentFrame_, rayInstances) ? 1 : 0;
    vkCmdWriteTimestamp2(frame.commandBuffer, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                         gpuTimestampPool_, timestampBase + 1);

    // Initialize once in legacy/off mode too, so the bound descriptor
    // always refers to an image in its declared readable layout.
    if ((shadowsEnabled_ && treeShadowMode_ != 0) || !treeShadowMap_->initialized()) {
        treeShadowMap_->begin(frame.commandBuffer);
        VkDescriptorSet shadowFrameSet = pipeline_->descriptorSet(currentFrame_);
        vkCmdBindDescriptorSets(frame.commandBuffer,VK_PIPELINE_BIND_POINT_GRAPHICS,pipeline_->layout(),
                                0,1,&shadowFrameSet,0,nullptr);
        vkCmdBindPipeline(frame.commandBuffer,VK_PIPELINE_BIND_POINT_GRAPHICS,pipeline_->treeShadowHandle());
        for (uint32_t cascade=0; cascade<TreeShadowCascades::kCount; ++cascade) {
            // Round-robin: leave a skipped cascade's depth layer untouched
            // this frame (see cascadeUpdates above). On the forced first/
            // reset frame every cascade renders, so no layer is ever read
            // with undefined contents.
            if (!cascadeUpdates[cascade]) continue;
            treeShadowMap_->beginCascade(frame.commandBuffer,cascade);
            if (shadowsEnabled_ && treeShadowMode_ != 0) {
                Pipeline::PushConstants shadowPc{};
                shadowPc.unlit = float(cascade);
                shadowPc.isInstanced = 1.f;
                vkCmdPushConstants(frame.commandBuffer,pipeline_->layout(),
                    VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT,0,sizeof(shadowPc),&shadowPc);
                for (size_t variant=0; variant<treeVariantCount; ++variant) {
                    const auto& batch = shadowBatches[cascade][variant];
                    if (!batch.count) continue;
                    const Mesh* bark = cascade == 0 ? treeBarkMeshes_[variant].get()
                        : cascade == 1 ? mediumTreeBarkMeshes_[variant].get() : farTreeBarkMeshes_[variant].get();
                    bark->bindAndDrawInstanced(frame.commandBuffer,batch.count,batch.first);
                }
                vkCmdBindPipeline(frame.commandBuffer,VK_PIPELINE_BIND_POINT_GRAPHICS,pipeline_->foliageShadowHandle());
                for (size_t variant=0; variant<treeVariantCount; ++variant) {
                    const auto& leaves = shadowFoliageBatches[cascade][variant];
                    if (context_->multiDrawIndirect()) {
                        for (uint32_t i=0; i<leaves.count;) {
                            uint32_t count = std::min(leaves.count-i,context_->maxIndirectDrawCount());
                            treeFoliageMeshes_[variant]->bindAndDrawIndirect(frame.commandBuffer,
                                pipeline_->foliageDrawBuffer(currentFrame_),(leaves.first+i)*sizeof(VkDrawIndexedIndirectCommand),count,
                                Mesh::Stream::Positions);
                            i += count;
                        }
                    } else {
                        for (uint32_t i=0; i<leaves.count; ++i)
                            treeFoliageMeshes_[variant]->bindAndDrawRange(frame.commandBuffer,foliageDraws[leaves.first+i],
                                Mesh::Stream::Positions);
                    }
                }
                vkCmdBindPipeline(frame.commandBuffer,VK_PIPELINE_BIND_POINT_GRAPHICS,pipeline_->treeShadowHandle());
                auto drawPlants = [&](const std::vector<InstanceBatch>& batches, const auto& meshes, int lod) {
                    for (size_t variant = 0; variant < batches.size(); ++variant)
                        if (batches[variant].count)
                            meshes[lod * batches.size() + variant]->bindAndDrawInstanced(
                                frame.commandBuffer, batches[variant].count, batches[variant].first);
                };
                const int lod = cascade == 0 ? 1 : 2;
                drawPlants(shadowShrubBatches[cascade], shrubMeshes_, lod);
                drawPlants(shadowReedBatches[cascade], reedMeshes_, lod);
                drawPlants(shadowWeedBatches[cascade], weedMeshes_, lod);
                drawPlants(shadowHedgeBatches[cascade], hedgeMeshes_, cascade == 0 ? 2 : 4);
            }
            vkCmdEndRendering(frame.commandBuffer);
        }
        treeShadowMap_->end(frame.commandBuffer);
    }
    vkCmdWriteTimestamp2(frame.commandBuffer, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                         gpuTimestampPool_, timestampBase + 11);

    // The presentable swapchain image is no longer touched by the main 3D
    // pass at all -- it's now only written by the tonemap pass afterward
    // (see the between-scenes barrier block below), so its own
    // UNDEFINED -> COLOR_ATTACHMENT_OPTIMAL transition happens there instead
    // of here.
    VkImage colorImage = swapchain_->image(imageIndex);
    VkImage historyWriteImage = historyBuffer_->image(currentFrame_);
    VkImage foliageHistoryWriteImage = foliageHistoryBuffer_->image(currentFrame_);
    // With MSAA enabled, hdrTarget_'s resolve image and the persistent
    // history slot above are both single-sample and serve as MSAA *resolve
    // targets* rather than the attachments actually drawn into -- the
    // pipeline (created with rasterizationSamples = ctx_.msaaSamples())
    // renders into multisampled scratch images instead, which the driver
    // resolves (averages down) into the single-sample targets at the end of
    // the render pass. Single-sample mode (the default now that TAA covers
    // anti-aliasing) has no scratch images (see HistoryBuffer/ResolveTarget)
    // and draws straight into the single-sample targets, so their barriers
    // below are all that's needed.
    const bool msaa = context_->msaaSamples() != VK_SAMPLE_COUNT_1_BIT;

    // All attachments are fully overwritten this frame (LOAD_OP_CLEAR), so
    // treating oldLayout as UNDEFINED is correct regardless of prior layout:
    // it tells the driver not to preserve contents, matching the clear. The
    // resolve targets (hdrTarget_->image(), historyWriteImage) also need to
    // be in COLOR_ATTACHMENT_OPTIMAL up front since that's the layout the
    // resolve operation writes through. (For historyWriteImage and
    // foliageHistoryWriteImage, the slot's previous content -- from 2 frames
    // ago -- was already handed off as history input last frame, so
    // oldLayout=UNDEFINED discarding it is fine.)
    //
    // No CPU fence orders this frame after the previous one any more (see
    // the top of drawFrame), so each barrier's source scope is the previous
    // frame's last use of the image on this same queue -- a pipeline barrier
    // orders against everything submitted to the queue before it: TAA/
    // tonemap sampling of hdr/velocity, the other slot's scene pass
    // sampling this slot's history images (write-after-read), and the
    // previous frame's depth writes (write-after-write).
    std::vector<VkImageMemoryBarrier2> toAttachments = {
        imageBarrier(hdrTarget_->image(), VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                     VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                     0, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                     VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT),
        imageBarrier(velocityTarget_->image(), VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                     VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                     0, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                     VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT),
        imageBarrier(swapchain_->depthImage(), VK_IMAGE_ASPECT_DEPTH_BIT,
                     VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                     VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT |
                         VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,  // last frame's particles read it
                     VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                     VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                     VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT),
        imageBarrier(historyWriteImage, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                     VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                     0, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                     VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT),
        imageBarrier(foliageHistoryWriteImage, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                     VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                     0, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                     VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT),
    };
    if (msaa) {
        for (VkImage image : {hdrTarget_->msaaImage(), velocityTarget_->msaaImage(),
                              historyBuffer_->msaaImage(), foliageHistoryBuffer_->msaaImage()}) {
            toAttachments.push_back(imageBarrier(
                image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT));
        }
    }

    VkMemoryBarrier2 asToShaderBarrier{};
    asToShaderBarrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
    asToShaderBarrier.srcStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
    asToShaderBarrier.srcAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
    asToShaderBarrier.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    asToShaderBarrier.dstAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR;

    VkDependencyInfo depInfo{};
    depInfo.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    depInfo.memoryBarrierCount = 1;
    depInfo.pMemoryBarriers = &asToShaderBarrier;
    depInfo.imageMemoryBarrierCount = static_cast<uint32_t>(toAttachments.size());
    depInfo.pImageMemoryBarriers = toAttachments.data();
    vkCmdPipelineBarrier2(frame.commandBuffer, &depInfo);

    // With MSAA off, the "resolve" images are rendered into directly: no
    // resolve step, and the results must actually be stored. The MSAA form
    // draws into scratch and resolves, so the scratch store is DONT_CARE.
    auto sceneAttachment = [msaa](VkImageView msaaView, VkImageView resolveView) {
        VkRenderingAttachmentInfo attachment{};
        attachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
        attachment.imageView = msaa ? msaaView : resolveView;
        attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        attachment.resolveMode = msaa ? VK_RESOLVE_MODE_AVERAGE_BIT : VK_RESOLVE_MODE_NONE;
        attachment.resolveImageView = msaa ? resolveView : VK_NULL_HANDLE;
        attachment.resolveImageLayout =
            msaa ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED;
        attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        attachment.storeOp = msaa ? VK_ATTACHMENT_STORE_OP_DONT_CARE : VK_ATTACHMENT_STORE_OP_STORE;
        return attachment;
    };

    VkRenderingAttachmentInfo colorAttachment =
        sceneAttachment(hdrTarget_->msaaImageView(), hdrTarget_->imageView());
    colorAttachment.clearValue.color = {{0.45f, 0.65f, 0.85f, 1.0f}};

    VkRenderingAttachmentInfo historyAttachment =
        sceneAttachment(historyBuffer_->msaaImageView(), historyBuffer_->imageView(currentFrame_));
    historyAttachment.clearValue.color.float32[0] = 1.0f;      // neutral: "fully lit" where nothing draws
    historyAttachment.clearValue.color.float32[1] = 1.0f;      // neutral: "no AO occlusion"
    historyAttachment.clearValue.color.float32[2] = 50000.0f;  // huge distance: always fails disocclusion check

    VkRenderingAttachmentInfo foliageHistoryAttachment = sceneAttachment(
        foliageHistoryBuffer_->msaaImageView(), foliageHistoryBuffer_->imageView(currentFrame_));
    foliageHistoryAttachment.clearValue.color = {{0.0f, 0.0f, 0.0f, 0.0f}};  // zero canopy occlusion, zero indirect

    // Cleared to zero: "no motion" wherever nothing draws (sky, gaps),
    // matching the existing zero-velocity convention for static geometry.
    VkRenderingAttachmentInfo velocityAttachment =
        sceneAttachment(velocityTarget_->msaaImageView(), velocityTarget_->imageView());
    velocityAttachment.clearValue.color = {{0.0f, 0.0f, 0.0f, 0.0f}};

    VkRenderingAttachmentInfo colorAttachments[] = {colorAttachment, historyAttachment,
                                                     foliageHistoryAttachment, velocityAttachment};

    VkRenderingAttachmentInfo depthAttachment{};
    depthAttachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    depthAttachment.imageView = swapchain_->depthImageView();
    depthAttachment.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
    depthAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    const bool drawParticles = !particles_.empty() || !projectiles_.empty() || powerUpSize > 0.0f;
    depthAttachment.storeOp = drawParticles ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depthAttachment.clearValue.depthStencil = {1.0f, 0};

    VkRenderingInfo renderingInfo{};
    renderingInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    renderingInfo.renderArea = {{0, 0}, sceneExtent};
    renderingInfo.layerCount = 1;
    renderingInfo.colorAttachmentCount = 4;
    renderingInfo.pColorAttachments = colorAttachments;
    renderingInfo.pDepthAttachment = &depthAttachment;

    vkCmdBeginRendering(frame.commandBuffer, &renderingInfo);

    // Negative viewport height corrects Vulkan's flipped-Y NDC while leaving
    // winding/culling exactly as GLM's right-handed conventions expect (see
    // Pipeline's VK_FRONT_FACE_COUNTER_CLOCKWISE). The scene pass covers the
    // internal render resolution; the HUD reuses the same flip at the full
    // swapchain size (hudViewport).
    VkViewport viewport{};
    viewport.x = 0.0f;
    viewport.y = static_cast<float>(sceneExtent.height);
    viewport.width = static_cast<float>(sceneExtent.width);
    viewport.height = -static_cast<float>(sceneExtent.height);
    viewport.minDepth = 0.0f;
    viewport.maxDepth = 1.0f;
    vkCmdSetViewport(frame.commandBuffer, 0, 1, &viewport);
    VkViewport hudViewport = viewport;
    hudViewport.y = static_cast<float>(extent.height);
    hudViewport.width = static_cast<float>(extent.width);
    hudViewport.height = -static_cast<float>(extent.height);

    VkRect2D sceneScissor{{0, 0}, sceneExtent};
    vkCmdSetScissor(frame.commandBuffer, 0, 1, &sceneScissor);
    VkRect2D scissor{{0, 0}, extent};

    auto bindSurface = [&](Pipeline::Surface surface) {
        vkCmdBindPipeline(frame.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                          pipeline_->handle(surface, giPipelineActive() ? bouncedLight_ : 0));
    };
    VkDescriptorSet descriptorSet = pipeline_->descriptorSet(currentFrame_);
    vkCmdBindDescriptorSets(frame.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                             pipeline_->layout(), 0, 1, &descriptorSet, 0, nullptr);

    VkDescriptorSet tlasSet = pipeline_->tlasDescriptorSet(currentFrame_);
    vkCmdBindDescriptorSets(frame.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                             pipeline_->layout(), 2, 1, &tlasSet, 0, nullptr);

    VkDescriptorSet historySet = pipeline_->historyDescriptorSet(currentFrame_);
    vkCmdBindDescriptorSets(frame.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                             pipeline_->layout(), 3, 1, &historySet, 0, nullptr);

    // Leaves, drawn twice: depth alone before everything else, so whatever they
    // hide is never shaded, then their lighting with the rest of the trees.
    auto drawFoliage = [&](bool depthOnly) {
        const auto stream = depthOnly ? Mesh::Stream::Positions : Mesh::Stream::Full;
        vkCmdBindPipeline(frame.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                          depthOnly ? pipeline_->foliageDepthHandle()
                                    : pipeline_->handle(Pipeline::Surface::TreeFoliage, giPipelineActive() ? bouncedLight_ : 0));
        for (size_t variant = 0; variant < treeVariantCount; ++variant) {
            const auto& batch = foliageBatches[variant];
            if (!batch.count) continue;
            vkCmdBindDescriptorSets(frame.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_->layout(),
                                     1, 1, &leafMaterialSets_[variant], 0, nullptr);
            Pipeline::PushConstants leafPc{};
            // The foliage lighting pipeline specializes these material flags
            // (type 2; unlit/height blend/bump/waves/reflection/dynamic all zero).
            // Keep its basic.frag specialization in sync if this draw changes.
            leafPc.materialType = 2;
            leafPc.isInstanced = 1;
            vkCmdPushConstants(frame.commandBuffer, pipeline_->layout(),
                                VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(leafPc), &leafPc);
            auto draw = [&](uint32_t first, uint32_t end, Mesh::Stream stream) {
                if (context_->multiDrawIndirect()) {
                    for (uint32_t i = first; i < end;) {
                        uint32_t count = std::min(end - i, context_->maxIndirectDrawCount());
                        treeFoliageMeshes_[variant]->bindAndDrawIndirect(
                            frame.commandBuffer, pipeline_->foliageDrawBuffer(currentFrame_),
                            (batch.first + i) * sizeof(VkDrawIndexedIndirectCommand), count, stream);
                        i += count;
                    }
                } else {
                    for (uint32_t i = first; i < end; ++i)
                        treeFoliageMeshes_[variant]->bindAndDrawRange(frame.commandBuffer, foliageDraws[batch.first + i], stream);
                }
            };
            const uint32_t close = closeFoliageDraws[variant];
            if (!depthOnly || close == 0) {
                draw(0, batch.count, stream);
                continue;
            }
            vkCmdBindPipeline(frame.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_->leafCutoutHandle());
            draw(0, close, Mesh::Stream::Full);
            vkCmdBindPipeline(frame.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_->foliageDepthHandle());
            draw(close, batch.count, stream);
        }
    };
    drawFoliage(true);
    vkCmdWriteTimestamp2(frame.commandBuffer, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                         gpuTimestampPool_, timestampBase + 9);

    // Grass before the ground: it takes the ground's own materials and light,
    // and whatever it covers is then never shaded twice.
    {
        vkCmdBindDescriptorSets(frame.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                 pipeline_->layout(), 1, 1, &terrainMaterialSet_, 0, nullptr);
        float pixelSize = 2.0f / (std::abs(ubo.proj[1][1]) * static_cast<float>(sceneExtent.height));
        grassField_->update(camera_.position(), planes);
        vkCmdBindPipeline(frame.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_->grassDepthHandle());
        grassField_->draw(frame.commandBuffer, pipeline_->layout(), pixelSize);
        bindSurface(Pipeline::Surface::Grass);
        grassField_->draw(frame.commandBuffer, pipeline_->layout(), pixelSize);
    }

    // Rock faces are one mesh in world space, drawn a chunk at a time.
    // They go before the ground, so the hillside behind them is never shaded:
    // with ray-traced lighting that would cost several milliseconds.
    if (cragMesh_) {
        bindSurface(Pipeline::Surface::Rock);
        Pipeline::PushConstants cragPc{};
        cragPc.model = glm::mat4(1.0f);
        cragPc.materialType = 3.0f;
        vkCmdBindDescriptorSets(frame.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_->layout(),
                                 1, 1, &whiteMaterialSet_, 0, nullptr);
        vkCmdPushConstants(frame.commandBuffer, pipeline_->layout(),
                            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                            sizeof(cragPc), &cragPc);
        // Nearest first, so they hide each other before they are shaded too.
        std::sort(cragChunks_.begin(), cragChunks_.end(), [&](const auto& a, const auto& b) {
            return glm::distance(a.center, camera_.position()) < glm::distance(b.center, camera_.position());
        });
        for (const auto& chunk : cragChunks_)
            if (sphereIntersectsFrustum(planes, chunk.center, chunk.radius))
                cragMesh_->bindAndDrawRange(frame.commandBuffer, {chunk.indexCount, 1, chunk.firstIndex, 0, 0});
    }

    bindSurface(Pipeline::Surface::Terrain);
    vkCmdBindDescriptorSets(frame.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                             pipeline_->layout(), 1, 1, &terrainMaterialSet_, 0, nullptr);
    Pipeline::PushConstants terrainPc{};
    terrainPc.model = glm::mat4(1.0f);
    terrainPc.heightBlend = 1.0f;
    terrainPc.materialType = 1.0f;
    vkCmdPushConstants(frame.commandBuffer, pipeline_->layout(),
                        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                        sizeof(terrainPc), &terrainPc);
    terrain_->bindAndDraw(frame.commandBuffer);
    surroundMesh_->bindAndDraw(frame.commandBuffer);

    // Sky, after the ground, which hides much of it.
    // Centered on the camera; the vertex shader places it at far depth
    // so distant terrain cannot be hidden by the backdrop's authored radius.
    // Shaded by the shared directional environment and deliberately never
    // added to gatherRayTracingInstances: it's a fake backdrop that moves
    // with the camera, not real scene geometry, and including it would
    // make every shadow/AO/reflection ray falsely register it as an
    // occluder in every direction beyond its radius.
    constexpr float kSkyDomeRadius = 150.0f;
    bindSurface(Pipeline::Surface::Sky);
    vkCmdBindDescriptorSets(frame.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                             pipeline_->layout(), 1, 1, &cloudMaterialSet_, 0, nullptr);
    Pipeline::PushConstants skyPc{};
    skyPc.model = glm::scale(glm::translate(glm::mat4(1.0f), camera_.position()),
                              glm::vec3(kSkyDomeRadius));
    skyPc.unlit = 1.0f;
    skyPc.materialType = 4.0f;  // shared directional sky, before the general unlit path
    vkCmdPushConstants(frame.commandBuffer, pipeline_->layout(),
                        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(skyPc),
                        &skyPc);
    cloudDomeMesh_->bindAndDraw(frame.commandBuffer);
    vkCmdWriteTimestamp2(frame.commandBuffer, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                         gpuTimestampPool_, timestampBase + 2);

    // Play-area boundary line: a red decal ring painted onto the ground,
    // drawn right after terrain like track marks below. Lit (not unlit) --
    // "slightly lit" per the design brief -- so it still reads as sitting
    // on the grass under the scene's real lighting/shadow rather than
    // glowing flat regardless of time of day; its own texture alpha (see
    // BoundaryTextureGenerator::generateGroundLine) supplies the soft,
    // noise-roughened edge, so opacity stays at the default 1.0.
    bindSurface(Pipeline::Surface::Prop);
    vkCmdBindDescriptorSets(frame.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                             pipeline_->layout(), 1, 1, &boundaryLineMaterialSet_, 0, nullptr);
    Pipeline::PushConstants boundaryLinePc{};
    boundaryLinePc.model = glm::mat4(1.0f);  // already built in world space, see BoundaryGenerator
    vkCmdPushConstants(frame.commandBuffer, pipeline_->layout(),
                        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                        sizeof(boundaryLinePc), &boundaryLinePc);
    boundaryLineMesh_->bindAndDraw(frame.commandBuffer);

    // Track marks: flat, fading ground decals drawn right after terrain so
    // they composite on top of it. Lit (not unlit) so they still receive
    // the scene's real ray-traced shadow/AO like any other ground surface,
    // rather than writing a placeholder into the history buffer that would
    // otherwise interrupt terrain's temporal accumulation wherever they sit.
    vkCmdBindDescriptorSets(frame.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                             pipeline_->layout(), 1, 1, &trackMaterialSet_, 0, nullptr);
    for (const auto& mark : trackMarks_) {
        Pipeline::PushConstants markPc{};
        markPc.model = mark.worldMatrix();
        markPc.opacity = mark.opacity();
        markPc.bumpStrength = 12.0f;
        vkCmdPushConstants(frame.commandBuffer, pipeline_->layout(),
                            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                            sizeof(markPc), &markPc);
        trackMarkMesh_->bindAndDraw(frame.commandBuffer);
    }

    vkCmdBindDescriptorSets(frame.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                             pipeline_->layout(), 1, 1, &whiteMaterialSet_, 0, nullptr);

    // Water: drawn after track marks so a body of water correctly covers
    // any mark left at/under its surface. basic.frag works out reflection and
    // opacity from the depth in the vertices.
    if (waterMesh_) {
        bindSurface(Pipeline::Surface::Water);
        Pipeline::PushConstants waterPc{};
        waterPc.model = glm::mat4(1.0f);
        waterPc.specularStrength = 0.5f;
        waterPc.reflectivity = 1.0f;
        waterPc.waveStrength = 1.0f;  // marks the surface as water
        vkCmdPushConstants(frame.commandBuffer, pipeline_->layout(),
                            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                            sizeof(waterPc), &waterPc);
        waterMesh_->bindAndDraw(frame.commandBuffer);
        if (surroundWaterMesh_) surroundWaterMesh_->bindAndDraw(frame.commandBuffer);
    }

    // Tank: painted parts (hull, turret) get a camo texture; bare-metal
    // parts (tracks, barrel) get a plain gunmetal texture instead -- see
    // CamoTextureGenerator/MetalTextureGenerator and Tank::DrawPart::
    // surface. Tank vertices carry edge-distance masks in their otherwise
    // uniform colour channels; the tank shader decodes these for wear.
    // The shader supplies grain-controlled GGX highlights and a broad
    // analytic environment sheen. F0 already sets the paint/steel response,
    // so use unit specular strength rather than attenuating it a second time
    // with the old Blinn-Phong strength. No extra reflection rays are needed.
    //
    // Shared by both tanks so their draws can't silently drift apart (see
    // the isDynamicObject comment below for why they deliberately differ in
    // exactly one respect). `tankIndex` (0=player, 1=opponent) selects
    // which of FrameUBO's per-tank prevTankHullModel/Turret/Barrel slots
    // (see Pipeline.h) this tank's motion vectors read, via
    // isDynamicObject = 1+poseGroup+3*tankIndex (see Tank::DrawPart::
    // poseGroup and basic.vert's matching branch). Both tanks are
    // unconditionally "dynamic" now that item 7 gives the opponent real
    // AI-driven movement too (the player already was, even while parked --
    // see basic.frag's isTank comment for why that's the right tradeoff for
    // a genuinely controllable rigid body) -- except a wreck once it
    // has come to rest, which reverts to isDynamicObject 0: it's stationary, and
    // basic.frag's smoothed temporal shadow path is strictly better
    // quality for something that provably never moves.
    auto drawTankParts = [&](CombatantId id, VkDescriptorSet armourMaterialSet,
                              const std::vector<InstanceBatch>& tankGearBatches) {
        const int tankIndex = static_cast<int>(id);
        const Tank& tank = id == CombatantId::Player ? *tank_ : *opponentTank_;
        const TankWreck& wreck = wrecks_[tankIndex];
        const TankWreck::Hull place = wreckHull(id);
        const glm::mat4 hullPose = wreck.hullPose(place), turretPose = wreck.turretPose(place);
        const bool still = wreck.wrecked() && !wreck.moving();
        const float specularStrength = 1.0f;
        for (const auto& part : tank.drawParts()) {
            VkDescriptorSet materialSet = part.surface == Tank::Surface::Armour ? armourMaterialSet : metalMaterialSet_;
            vkCmdBindDescriptorSets(frame.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_->layout(),
                                     1, 1, &materialSet, 0, nullptr);
            Pipeline::PushConstants tankPc{};
            tankPc.model = (part.poseGroup == Tank::PoseGroup::Hull ? hullPose : turretPose) * part.worldMatrix;
            tankPc.heightBlend = wreck.burnt(); // read as such only by the tank's pipeline
            tankPc.specularStrength = specularStrength;
            tankPc.materialType = static_cast<float>(part.surface);
            tankPc.tankSurface = tank.surfaceBounds();
            tankPc.reflectivity = 0.0f;
            tankPc.isDynamicObject = still ? 0.0f
                : 1.0f + static_cast<float>(part.poseGroup) + 3.0f * static_cast<float>(tankIndex);
            vkCmdPushConstants(frame.commandBuffer, pipeline_->layout(),
                                VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                                sizeof(tankPc), &tankPc);
            part.mesh->bindAndDraw(frame.commandBuffer);
        }
        for (size_t i = 0; i < tankGearBatches.size(); ++i) {
            const auto& part = tank.gearBatches()[i];
            VkDescriptorSet material = part.surface == Tank::Surface::Armour ? armourMaterialSet : metalMaterialSet_;
            vkCmdBindDescriptorSets(frame.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    pipeline_->layout(), 1, 1, &material, 0, nullptr);
            Pipeline::PushConstants pc{};
            pc.model = tank.worldToHull() * glm::inverse(hullPose); // instanced tank shading recovers hull-space dust coordinates
            pc.isInstanced = 1;
            pc.heightBlend = wreck.burnt();
            pc.isDynamicObject = still ? 0.0f : 1.0f + 3.0f * static_cast<float>(tankIndex);
            pc.materialType = static_cast<float>(part.surface);
            pc.specularStrength = specularStrength;
            pc.tankSurface = tank.surfaceBounds();
            vkCmdPushConstants(frame.commandBuffer, pipeline_->layout(),
                                VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), &pc);
            part.mesh->bindAndDrawInstanced(frame.commandBuffer, tankGearBatches[i].count, tankGearBatches[i].first);
        }
    };
    bindSurface(Pipeline::Surface::Tank);
    drawTankParts(CombatantId::Player, camoMaterialSet_, gearBatches);
    if (hasOpponent_) drawTankParts(CombatantId::Opponent, opponentCamoMaterialSet_, opponentGearBatches);

    // Each crate binds the material carrying its own power-up icon under
    // --match; free play's crates hold nothing and stay plain.
    bindSurface(Pipeline::Surface::Prop);
    for (const auto& box : boxes_) {
        if (!box.alive) continue;
        size_t crateMaterial = matchEnabled_ ? static_cast<size_t>(box.powerUp) : kPlainCrateMaterial;
        vkCmdBindDescriptorSets(frame.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                 pipeline_->layout(), 1, 1, &crateMaterialSets_[crateMaterial], 0, nullptr);
        Pipeline::PushConstants boxPc{};
        boxPc.model = box.worldMatrix();
        vkCmdPushConstants(frame.commandBuffer, pipeline_->layout(),
                        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                            sizeof(boxPc), &boxPc);
        boxMesh_->bindAndDraw(frame.commandBuffer);
    }
    for (const auto& collapse : collapses_) {
        vkCmdBindDescriptorSets(frame.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                pipeline_->layout(), 1, 1, &crateMaterialSets_[collapse.material], 0, nullptr);
        for (int panel = 0; panel < CrateCollapse::kPanels; ++panel)
            for (int row = 0; row < CrateCollapse::kRows; ++row) {
                Pipeline::PushConstants plankPc{};
                plankPc.model = collapse.plank(panel, row);
                vkCmdPushConstants(frame.commandBuffer, pipeline_->layout(),
                                   VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(plankPc), &plankPc);
                plankMeshes_[row]->bindAndDraw(frame.commandBuffer);
            }
    }
    if (powerUpSize > 0.0f) {
        vkCmdBindDescriptorSets(frame.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_->layout(),
                                1, 1, &whiteMaterialSet_, 0, nullptr);
        Pipeline::PushConstants shapePc{};
        shapePc.model = glm::translate(glm::mat4(1.0f), collected_->position);
        shapePc.model = glm::rotate(shapePc.model, collected_->turn, glm::vec3(0, 1, 0));
        shapePc.model = glm::scale(shapePc.model, glm::vec3(powerUpSize));
        shapePc.unlit = 1.0f;
        shapePc.materialType = 11.0f;
        shapePc.tankSurface = powerUpMotion;
        vkCmdPushConstants(frame.commandBuffer, pipeline_->layout(),
                           VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(shapePc), &shapePc);
        powerUpMeshes_[static_cast<size_t>(collected_->type)]->bindAndDraw(frame.commandBuffer);
    }
    vkCmdWriteTimestamp2(frame.commandBuffer, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                         gpuTimestampPool_, timestampBase + 3);

    // Trees: bark and leaves are separate meshes/materials (see
    // Mesh::treeBark/treeLeaves), and each LOD/variant group remains one
    // instanced draw. Bark and foliage consume the same transform batch so
    // their independently generated matching meshes stay aligned.
    bindSurface(Pipeline::Surface::Bark);
    for (size_t group = 0; group < treeBatches.size(); ++group) {
        const InstanceBatch& batch = treeBatches[group];
        if (batch.count == 0) continue;
        size_t lod = group / treeVariantCount;
        size_t variant = group % treeVariantCount;
        const Mesh* barkMesh = lod == 0   ? treeBarkMeshes_[variant].get()
                               : lod == 1 ? mediumTreeBarkMeshes_[variant].get()
                                          : treeLodMode_ == TreeLodMode::Previous ? farTreeBarkMeshes_[variant].get()
                                                                                 : distantTreeBarkMeshes_[variant].get();
        vkCmdBindDescriptorSets(frame.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_->layout(),
                                 1, 1, &barkMaterialSets_[variant], 0, nullptr);
        Pipeline::PushConstants treePc{};
        treePc.isInstanced = 1.0f;
        // Shares the tree deformation, but wood stays opaque and does not
        // receive thin-leaf transmission or foliage colour tinting.
        treePc.materialType = 10.0f;
        vkCmdPushConstants(frame.commandBuffer, pipeline_->layout(),
                            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                            sizeof(treePc), &treePc);
        barkMesh->bindAndDrawInstanced(frame.commandBuffer, batch.count, batch.first);
        performanceSample_.treeTriangles += double(barkMesh->indexCount()/3)*batch.count;
    }

    vkCmdWriteTimestamp2(frame.commandBuffer, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                         gpuTimestampPool_, timestampBase + 8);
    // The leaves are already in the depth buffer (see drawFoliage(true) above),
    // so an equal test shades exactly the leaves that show.
    drawFoliage(false);
    vkCmdWriteTimestamp2(frame.commandBuffer, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                         gpuTimestampPool_, timestampBase + 10);
    bindSurface(Pipeline::Surface::Rock);

    // Rocks: one culled, instanced draw per geometry/material/LOD group.
    for (size_t group = 0; group < rockBatches.size(); ++group) {
        const InstanceBatch& batch = rockBatches[group];
        if (batch.count == 0) continue;
        size_t lod = group / rockVariantCount;
        size_t variant = group % rockVariantCount;
        const Mesh* rockMesh = lod == 0   ? rockMeshes_[variant].get()
                               : lod == 1 ? mediumRockMeshes_[variant].get()
                                          : farRockMeshes_[variant].get();
        vkCmdBindDescriptorSets(frame.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_->layout(),
                                 1, 1, &whiteMaterialSet_, 0, nullptr);
        Pipeline::PushConstants rockPc{};
        rockPc.materialType = 3.0f;
        rockPc.isInstanced = 1.0f;
        vkCmdPushConstants(frame.commandBuffer, pipeline_->layout(),
                            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                            sizeof(rockPc), &rockPc);
        rockMesh->bindAndDrawInstanced(frame.commandBuffer, batch.count, batch.first);
    }

    // Small scree/pebbles use their dedicated low-detail geometry and one
    // culled, instanced draw per material variant. They are not ray-traced.
    for (size_t variant = 0; variant < smallRockBatches.size(); ++variant) {
        const InstanceBatch& batch = smallRockBatches[variant];
        if (batch.count == 0) continue;
        vkCmdBindDescriptorSets(frame.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_->layout(),
                                 1, 1, &whiteMaterialSet_, 0, nullptr);
        Pipeline::PushConstants rockPc{};
        rockPc.materialType = 3.0f;
        rockPc.isInstanced = 1.0f;
        vkCmdPushConstants(frame.commandBuffer, pipeline_->layout(),
                            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                            sizeof(rockPc), &rockPc);
        smallRockMeshes_[variant]->bindAndDrawInstanced(frame.commandBuffer, batch.count, batch.first);
    }

    // Bushes and reeds carry their colours themselves; see PlantGeometry.
    bindSurface(Pipeline::Surface::Plant);
    vkCmdBindDescriptorSets(frame.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_->layout(),
                             1, 1, &whiteMaterialSet_, 0, nullptr);
    Pipeline::PushConstants plantPc{};
    plantPc.materialType = 2.0f;
    plantPc.isInstanced = 1.0f;
    vkCmdPushConstants(frame.commandBuffer, pipeline_->layout(),
                        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(plantPc), &plantPc);
    // Hedges and woods beyond the map: world space, a chunk at a time.
    if (countrysideMesh_) {
        Pipeline::PushConstants landPc = plantPc;
        landPc.model = glm::mat4(1.0f);
        landPc.isInstanced = 0.0f;
        vkCmdPushConstants(frame.commandBuffer, pipeline_->layout(),
                            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(landPc), &landPc);
        for (const auto& chunk : countrysideChunks_)
            if (sphereIntersectsFrustum(planes, chunk.center, chunk.radius))
                countrysideMesh_->bindAndDrawRange(frame.commandBuffer, {chunk.indexCount, 1, chunk.firstIndex, 0, 0});
        vkCmdPushConstants(frame.commandBuffer, pipeline_->layout(),
                            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(plantPc), &plantPc);
    }
    for (size_t i = 0; i < shrubBatches.size(); ++i)
        if (shrubBatches[i].count)
            shrubMeshes_[i]->bindAndDrawInstanced(frame.commandBuffer, shrubBatches[i].count, shrubBatches[i].first);
    for (size_t i = 0; i < hedgeBatches.size(); ++i)
        if (hedgeBatches[i].count)
            hedgeMeshes_[i]->bindAndDrawInstanced(frame.commandBuffer, hedgeBatches[i].count, hedgeBatches[i].first);
    for (size_t i = 0; i < reedBatches.size(); ++i)
        if (reedBatches[i].count)
            reedMeshes_[i]->bindAndDrawInstanced(frame.commandBuffer, reedBatches[i].count, reedBatches[i].first);
    for (size_t i = 0; i < weedBatches.size(); ++i)
        if (weedBatches[i].count)
            weedMeshes_[i]->bindAndDrawInstanced(frame.commandBuffer, weedBatches[i].count, weedBatches[i].first);
    vkCmdWriteTimestamp2(frame.commandBuffer, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                         gpuTimestampPool_, timestampBase + 4);

    // Play-area boundary wall: a translucent "wall of light" rising from
    // the boundary line, drawn late so it composites on top of the terrain/
    // trees/tank behind it. Unlit -- it should read as glowing energy, not
    // a lit surface -- with its own texture alpha (see
    // BoundaryTextureGenerator::generateWall) supplying both the "mostly
    // transparent" base level and the fade-to-invisible-with-height curve.
    bindSurface(Pipeline::Surface::Prop);
    vkCmdBindDescriptorSets(frame.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                             pipeline_->layout(), 1, 1, &boundaryWallMaterialSet_, 0, nullptr);
    Pipeline::PushConstants boundaryWallPc{};
    boundaryWallPc.model = glm::mat4(1.0f);  // already built in world space, see BoundaryGenerator
    boundaryWallPc.unlit = 1.0f;
    vkCmdPushConstants(frame.commandBuffer, pipeline_->layout(),
                        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                        sizeof(boundaryWallPc), &boundaryWallPc);
    boundaryWallMesh_->bindAndDraw(frame.commandBuffer);

    // Shells/effects/debris below all use vertex-color-only shading like
    // boxes did, so switch back to the plain white material.
    vkCmdBindDescriptorSets(frame.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                             pipeline_->layout(), 1, 1, &whiteMaterialSet_, 0, nullptr);
    for (const auto& shell : projectiles_) {
        Pipeline::PushConstants shellPc{};
        shellPc.model = shell.worldMatrix();
        // Metal casing highlight, same idea as the tank's own bare-metal
        // parts -- see Mesh::shell's comment on the mesh's brass/gunmetal
        // vertex color this is meant to catch a highlight on top of.
        shellPc.specularStrength = 0.4f;
        vkCmdPushConstants(frame.commandBuffer, pipeline_->layout(),
                        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                            sizeof(shellPc), &shellPc);
        shellMesh_->bindAndDraw(frame.commandBuffer);
    }

    for (const auto& particle : debris_) {
        Pipeline::PushConstants debrisPc{};
        debrisPc.model = particle.worldMatrix();
        vkCmdPushConstants(frame.commandBuffer, pipeline_->layout(),
                            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                            sizeof(debrisPc), &debrisPc);
        debrisChunkMeshes_[particle.meshVariant]->bindAndDraw(frame.commandBuffer);
    }
    if (drawParticles) {
        // Furthest first. The scene's depth becomes readable, so particles can fade
        // out where they meet it; its other targets are finished with.
        std::vector<ParticlePass::Instance> instances;
        instances.reserve(particles_.size() + projectiles_.size());
        for (const auto& p : particles_)
            instances.push_back({glm::vec4(p.position, p.size()), glm::vec4(p.velocity * p.stretch, 0.0f),
                                 glm::vec4(p.colour, p.opacity()), glm::vec4(p.age(), p.seed, p.glow(), float(p.look))});
        const glm::vec3 eye = camera_.position();
        std::sort(instances.begin(), instances.end(), [&](const auto& a, const auto& b) {
            const glm::vec3 da = glm::vec3(a.positionSize) - eye, db = glm::vec3(b.positionSize) - eye;
            return glm::dot(da, da) > glm::dot(db, db);
        });
        // The glow around a power-up just collected, from its far side so it stays solid.
        if (powerUpSize > 0.0f)
            instances.push_back({glm::vec4(collected_->position + glm::normalize(collected_->position - eye) * powerUpSize, powerUpSize * 2.4f),
                                 glm::vec4(0.0f), glm::vec4(PowerUpShape::glow(collected_->type), 0.9f),
                                 glm::vec4(0.0f, 0.0f, 0.0f, float(WeaponEffects::Look::Halo))});
        // A tracer in each shell's base, bright enough to follow through the gun's own
        // smoke, so it is drawn over that. Never smaller than a couple of pixels.
        for (const auto& shell : projectiles_) {
            const glm::vec3 base = shell.drawnPosition() - glm::normalize(shell.velocity) * 0.45f;  // clear of its body
            instances.push_back({glm::vec4(base, std::max(0.08f, 0.007f * glm::distance(base, eye))),
                                 glm::vec4(shell.velocity * 0.005f, 0.0f), glm::vec4(1.0f),
                                 glm::vec4(0.0f, 0.0f, 0.9f, float(WeaponEffects::Look::Spark))});
        }
        vkCmdEndRendering(frame.commandBuffer);
        const VkImageMemoryBarrier2 toParticles[] = {
            imageBarrier(hdrTarget_->image(), VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                         VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                         VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                         VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT),
            imageBarrier(swapchain_->depthImage(), VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                         VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL,
                         VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                         VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                         VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT |
                             VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                         VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT),
        };
        VkDependencyInfo toParticlesInfo{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        toParticlesInfo.imageMemoryBarrierCount = 2;
        toParticlesInfo.pImageMemoryBarriers = toParticles;
        vkCmdPipelineBarrier2(frame.commandBuffer, &toParticlesInfo);

        VkRenderingAttachmentInfo sceneColor = colorAttachment;
        sceneColor.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        VkRenderingAttachmentInfo sceneDepth = depthAttachment;
        sceneDepth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL;
        sceneDepth.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        sceneDepth.storeOp = VK_ATTACHMENT_STORE_OP_NONE;
        VkRenderingInfo particleInfo = renderingInfo;
        particleInfo.colorAttachmentCount = 1;
        particleInfo.pColorAttachments = &sceneColor;
        particleInfo.pDepthAttachment = &sceneDepth;
        vkCmdBeginRendering(frame.commandBuffer, &particleInfo);
        particlePass_->render(frame.commandBuffer, currentFrame_, descriptorSet, instances);
    }
    vkCmdWriteTimestamp2(frame.commandBuffer, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                         gpuTimestampPool_, timestampBase + 5);

    hud_->begin();
    CombatHud::State hudState;
    hudState.position = tank_->position();
    hudState.forward = tank_->forward();
    hudState.aimDirection = tank_->aimDirection();
    // Keep the established gun-ray projection and its unjittered camera.
    const glm::vec3 aimWorldPoint = tank_->muzzleWorldPosition() +
                                   hudState.aimDirection * kAimProjectionDistance;
    hudState.aimClip = unjitteredProj * ubo.view * glm::vec4(aimWorldPoint, 1.0f);
    hudState.speed = tank_->signedSpeed();
    hudState.turretYaw = tank_->turretYaw();
    hudState.gunElevation = tank_->gunElevation();
    hudState.shotPower = tank_->shotPower();
    hudState.boundaryHalfExtent = boundaryHalfExtent_;
    hudState.targets = boxes_;
    hudState.camera = !referenceView_.empty() ? "INSPECTION" :
        cameraMode_ == CameraMode::Free ? "FREE CAMERA" : "";
    hudState.gunSight = referenceView_.empty() && cameraMode_ == CameraMode::TurretAim &&
                        awayCameraTarget_ == AwayCameraTarget::None && !cameraTransitioning_;
    if (hudState.gunSight) {
        LaserReturn laser = laserRange();
        hudState.rangeMeters = laser.distance;
        hudState.rangeOnTarget = laser.onTarget;
        hudState.focalLength = unjitteredProj[1][1];
        hudState.gunLowest = Tank::kMinimumGunElevation;
        hudState.gunHighest = Tank::kMaximumGunElevation;
    }
    if (matchEnabled_) hudState.opponent = opponentSighting_.known();
    if (powerUpSize > 0.0f)
        hudState.pickup = CombatHud::State::Pickup{collected_->type,
            unjitteredProj * ubo.view * glm::vec4(collected_->position - glm::vec3(0, powerUpSize * 1.25f, 0), 1.0f),
            collected_->age > 0.35f && Collected::kSeconds - collected_->age > 0.25f};
    hudState.device = inputDevice_;
    hudState.help = showHudHelp_;
    hudState.diagnostics = performanceReporting_;
    hudState.fps = displayedFps_;
    hudState.gpuMs = gpuTimingInitialized_ ? gpuTotalMs_ : 0.0f;
    hudState.treeLod = treeLodMode_ != TreeLodMode::Full;
    hudState.reflectionRays = reflectionRaysEnabled_;

    // Power-up inventory text, turn-state label, and aim-assist trajectory
    // (see PLAN.md's "Power-up crates"/"Turn camera and match HUD") --
    // match-only; both stay empty/default otherwise. Declared in this scope
    // (not a member) since hudState only borrows them as a string_view/span
    // for the immediate draw call below.
    std::string inventoryTextStorage;
    std::string turnLabelStorage;
    std::vector<glm::vec4> trajectoryPoints;
    if (matchEnabled_) {
        hudState.matchActive = true;
        hudState.opponentPresent = hasOpponent_;
        if (matchState_.isGameOver()) {
            turnLabelStorage = matchState_.winner() == CombatantId::Player ? "YOU WIN" : "OPPONENT WINS";
        } else if (matchState_.activeCombatant() == CombatantId::Player) {
            turnLabelStorage = matchState_.phase() == Phase::Resolving ? "SHELL IN FLIGHT" : "YOUR TURN";
        } else {
            turnLabelStorage = matchState_.phase() == Phase::Resolving ? "SHELL IN FLIGHT" : "OPPONENT'S TURN";
        }
        // Big center-screen banner (see PLAN.md's "Match flow and
        // deterministic replay"): briefly at match start/after a restart,
        // persistently once the match ends.
        constexpr uint32_t kMatchBannerFrames = 120;  // ~2s at 60fps
        hudState.showMatchStartBanner = !matchState_.isGameOver() &&
            frameCounter_ - matchStartFrame_ < kMatchBannerFrames;
        hudState.showMatchOverBanner = matchState_.isGameOver();
        hudState.matchOverText = turnLabelStorage;
        const auto& mover = matchState_.combatant(CombatantId::Player);
        hudState.mustFire = !matchState_.isGameOver() && matchState_.activeCombatant() == CombatantId::Player &&
                            matchState_.phase() == Phase::Turn && mover.fuelRemaining <= 0.0f && mover.shellsRemaining > 0 &&
                            awayCameraTarget_ == AwayCameraTarget::None;
        const auto& playerCombatState = matchState_.combatant(CombatantId::Player);
        hudState.playerCombat = {playerCombatState.alive, playerCombatState.health, MatchState::kMaxHealth,
                                  playerCombatState.fuelRemaining, playerCombatState.fuelCapacity,
                                  playerCombatState.shellsRemaining, playerCombatState.shellsPerTurn};
        if (hasOpponent_) {
            const auto& opponentCombatState = matchState_.combatant(CombatantId::Opponent);
            hudState.opponentCombat = {opponentCombatState.alive, opponentCombatState.health, MatchState::kMaxHealth,
                                        opponentCombatState.fuelRemaining, opponentCombatState.fuelCapacity,
                                        opponentCombatState.shellsRemaining, opponentCombatState.shellsPerTurn};
        }
        const auto& player = matchState_.combatant(CombatantId::Player);
        for (PowerUpType type : {PowerUpType::IncreasedDamage, PowerUpType::LargerSplash, PowerUpType::AimAssist}) {
            int count = player.powerUps[static_cast<size_t>(type)];
            if (count <= 0) continue;
            if (!inventoryTextStorage.empty()) inventoryTextStorage += "    ";
            inventoryTextStorage += PowerUpIcon::name(type);
            if (count > 1) inventoryTextStorage += " X" + std::to_string(count);
            if (player.armedPowerUp == type) inventoryTextStorage += " (ARMED)";
        }

        // Predicted ballistic arc while AimAssist is armed -- same
        // step-integration Projectile::update uses, stepped here rather
        // than spawning a real Projectile. A loose "well below the tank's
        // own level" stop is an adequate preview cutoff; the real landing
        // point is already covered precisely by tests/ProjectileTest.cpp.
        if (player.armedPowerUp == PowerUpType::AimAssist) {
            constexpr int kTrajectorySamples = 12;
            constexpr float kTrajectoryStep = 0.15f / Projectile::kPace;
            glm::vec3 point = tank_->muzzleWorldPosition();
            glm::vec3 velocity = tank_->aimDirection() * tank_->shotSpeed();
            trajectoryPoints.reserve(kTrajectorySamples);
            for (int i = 0; i < kTrajectorySamples; ++i) {
                trajectoryPoints.push_back(unjitteredProj * ubo.view * glm::vec4(point, 1.0f));
                velocity.y -= Projectile::kGravity * kTrajectoryStep;
                point += velocity * kTrajectoryStep;
                if (point.y < tank_->position().y - 5.0f) break;
            }
        }
    }
    hudState.inventoryText = inventoryTextStorage;
    hudState.turnLabel = turnLabelStorage;
    hudState.trajectoryClip = trajectoryPoints;

    CombatHud::draw(*hud_, {extent.width, extent.height}, hudState);
    if (pauseMenuOpen_) {
        pauseMenu_.matchActive = matchEnabled_;
        pauseMenu_.device = inputDevice_;
        pauseMenu_.graphics = graphicsOptions();
        PauseMenu::draw(*hud_, {extent.width, extent.height}, pauseMenu_);
    }

    vkCmdEndRendering(frame.commandBuffer);
    vkCmdWriteTimestamp2(frame.commandBuffer, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                         gpuTimestampPool_, timestampBase + 6);

    // The 3D pass's MRT scope is done. Before the tonemap pass can run:
    // hdrTarget_'s resolved HDR image needs to move from attachment-write to
    // shader-read, and the swapchain's presentable image (untouched so far
    // this frame -- see its comment above) needs its first transition into
    // COLOR_ATTACHMENT_OPTIMAL. The history images transition to
    // SHADER_READ_ONLY_OPTIMAL here too, ready to be the *other* slot's
    // input starting next frame.
    VkImageMemoryBarrier2 betweenScenesBarriers[] = {
        // Source stage matches the acquire semaphore's wait stage, so the
        // layout transition can't run before the image is actually ours.
        imageBarrier(colorImage, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                     VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, 0,
                     VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                     VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT),
        imageBarrier(hdrTarget_->image(), VK_IMAGE_ASPECT_COLOR_BIT,
                     VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                     VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                     VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                     VK_ACCESS_2_SHADER_READ_BIT),
        // Always transitioned, even when the debug view is off -- the
        // tonemap pass's descriptor set has this bound as SHADER_READ_ONLY
        // regardless of which branch its shader takes at runtime.
        imageBarrier(velocityTarget_->image(), VK_IMAGE_ASPECT_COLOR_BIT,
                     VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                     VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                     VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                     VK_ACCESS_2_SHADER_READ_BIT),
        imageBarrier(historyWriteImage, VK_IMAGE_ASPECT_COLOR_BIT,
                     VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                     VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                     VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                     VK_ACCESS_2_SHADER_READ_BIT),
        imageBarrier(foliageHistoryWriteImage, VK_IMAGE_ASPECT_COLOR_BIT,
                     VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                     VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                     VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                     VK_ACCESS_2_SHADER_READ_BIT),
        // taaHistory_'s write slot for this frame (see TaaBlendPass below) --
        // its previous content (written 2 frames ago) was already handed
        // off as the *other* slot's history input by now, so UNDEFINED is
        // safe to discard, same reasoning as the shadow/foliage history
        // slots above.
        // Source scope: the previous frame's TAA pass, which sampled this
        // slot as its history (write-after-read across frames).
        imageBarrier(taaHistory_->image(currentFrame_), VK_IMAGE_ASPECT_COLOR_BIT,
                     VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                     VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, 0,
                     VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                     VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT),
    };
    VkDependencyInfo betweenScenesDepInfo{};
    betweenScenesDepInfo.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    betweenScenesDepInfo.imageMemoryBarrierCount = 6;
    betweenScenesDepInfo.pImageMemoryBarriers = betweenScenesBarriers;
    vkCmdPipelineBarrier2(frame.commandBuffer, &betweenScenesDepInfo);

    // Basic TAA resolve: blends this frame's HDR color with a reprojected,
    // neighborhood-clamped sample of last frame's blended result, writing
    // into taaHistory_'s *other* slot -- see TaaBlendPass. historyValid is
    // false until both ping-pong slots hold a real blended frame (unlike
    // firstFrame_'s single-frame case elsewhere).
    taaHistoryPrimedFrames_ = std::min(taaHistoryPrimedFrames_ + 1, 2u);
    bool taaHistoryValid = taaHistoryPrimedFrames_ >= 2;
    // No descriptor updates here: which history slot this frame reads is
    // baked into its own per-frame-in-flight descriptor set at startup/
    // resize. Rewriting a shared set from here raced the other in-flight
    // frame's command buffer -- see TaaBlendPass's header comment.

    VkRenderingAttachmentInfo taaColorAttachment{};
    taaColorAttachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    taaColorAttachment.imageView = taaHistory_->imageView(currentFrame_);
    taaColorAttachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    taaColorAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    taaColorAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;

    VkRenderingInfo taaRenderingInfo{};
    taaRenderingInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    taaRenderingInfo.renderArea = {{0, 0}, extent};
    taaRenderingInfo.layerCount = 1;
    taaRenderingInfo.colorAttachmentCount = 1;
    taaRenderingInfo.pColorAttachments = &taaColorAttachment;

    // Same standard (non-negated) viewport reasoning as tonemapViewport
    // below -- this is also a fullscreen triangle in plain Vulkan NDC, no
    // projection matrix involved.
    VkViewport taaViewport{};
    taaViewport.x = 0.0f;
    taaViewport.y = 0.0f;
    taaViewport.width = static_cast<float>(extent.width);
    taaViewport.height = static_cast<float>(extent.height);
    taaViewport.minDepth = 0.0f;
    taaViewport.maxDepth = 1.0f;

    vkCmdBeginRendering(frame.commandBuffer, &taaRenderingInfo);
    vkCmdSetViewport(frame.commandBuffer, 0, 1, &taaViewport);
    vkCmdSetScissor(frame.commandBuffer, 0, 1, &scissor);
    taaBlendPass_->render(frame.commandBuffer, currentFrame_, taaHistoryValid, taaEnabled_,
                          glm::vec2(-jitter.x, jitter.y));
    vkCmdEndRendering(frame.commandBuffer);

    // taaHistory_'s freshly-written slot needs to move from attachment-write
    // to shader-read before the tonemap pass samples it.
    VkImageMemoryBarrier2 taaToTonemapBarrier = imageBarrier(
        taaHistory_->image(currentFrame_), VK_IMAGE_ASPECT_COLOR_BIT,
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT);
    VkDependencyInfo taaToTonemapDepInfo{};
    taaToTonemapDepInfo.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    taaToTonemapDepInfo.imageMemoryBarrierCount = 1;
    taaToTonemapDepInfo.pImageMemoryBarriers = &taaToTonemapBarrier;
    vkCmdPipelineBarrier2(frame.commandBuffer, &taaToTonemapDepInfo);
    bloomPass_->render(frame.commandBuffer, currentFrame_, glowEnabled_ && !showVelocityDebug_);

    // Single exposure/tonemap/display-encoding pass: maps taaHistory_'s
    // TAA-blended linear HDR result down into the swapchain's sRGB image, in
    // the same position the 3D pass's MSAA resolve used to write directly --
    // see TonemapPass. Fully overwrites every pixel (LOAD_OP_DONT_CARE is safe).
    VkRenderingAttachmentInfo tonemapColorAttachment{};
    tonemapColorAttachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    tonemapColorAttachment.imageView = swapchain_->imageView(imageIndex);
    tonemapColorAttachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    tonemapColorAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    tonemapColorAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;

    VkRenderingInfo tonemapRenderingInfo{};
    tonemapRenderingInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    tonemapRenderingInfo.renderArea = {{0, 0}, extent};
    tonemapRenderingInfo.layerCount = 1;
    tonemapRenderingInfo.colorAttachmentCount = 1;
    tonemapRenderingInfo.pColorAttachments = &tonemapColorAttachment;

    // Standard (non-negated) viewport, unlike the shared `viewport` used by
    // the 3D pass and HUD above -- that one's negative height corrects
    // GLM's y-up NDC convention for geometry transformed by a projection
    // matrix. tonemap.vert builds its fullscreen triangle directly in plain
    // Vulkan NDC (no such matrix involved), so applying that same
    // correction here would flip the image a second time.
    VkViewport tonemapViewport{};
    tonemapViewport.x = 0.0f;
    tonemapViewport.y = 0.0f;
    tonemapViewport.width = static_cast<float>(extent.width);
    tonemapViewport.height = static_cast<float>(extent.height);
    tonemapViewport.minDepth = 0.0f;
    tonemapViewport.maxDepth = 1.0f;

    vkCmdBeginRendering(frame.commandBuffer, &tonemapRenderingInfo);
    vkCmdSetViewport(frame.commandBuffer, 0, 1, &tonemapViewport);
    vkCmdSetScissor(frame.commandBuffer, 0, 1, &scissor);
    tonemapPass_->render(frame.commandBuffer, currentFrame_, showVelocityDebug_);
    vkCmdEndRendering(frame.commandBuffer);

    // HudRenderer's pipeline declares a single color attachment, which is
    // incompatible with the tonemap scope above -- end that scope and start
    // a fresh one for the HUD. The color image stays in
    // COLOR_ATTACHMENT_OPTIMAL throughout (no layout change), but still
    // needs an execution/memory barrier ordering the tonemap pass's write
    // before the HUD pass's LOAD read of the same image.
    VkImageMemoryBarrier2 tonemapToHudBarrier = imageBarrier(
        colorImage, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    VkDependencyInfo tonemapToHudDepInfo{};
    tonemapToHudDepInfo.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    tonemapToHudDepInfo.imageMemoryBarrierCount = 1;
    tonemapToHudDepInfo.pImageMemoryBarriers = &tonemapToHudBarrier;
    vkCmdPipelineBarrier2(frame.commandBuffer, &tonemapToHudDepInfo);

    VkRenderingAttachmentInfo hudColorAttachment{};
    hudColorAttachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    hudColorAttachment.imageView = swapchain_->imageView(imageIndex);
    hudColorAttachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    hudColorAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    hudColorAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;

    VkRenderingInfo hudRenderingInfo{};
    hudRenderingInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    hudRenderingInfo.renderArea = {{0, 0}, extent};
    hudRenderingInfo.layerCount = 1;
    hudRenderingInfo.colorAttachmentCount = 1;
    hudRenderingInfo.pColorAttachments = &hudColorAttachment;

    vkCmdBeginRendering(frame.commandBuffer, &hudRenderingInfo);
    vkCmdSetViewport(frame.commandBuffer, 0, 1, &hudViewport);
    vkCmdSetScissor(frame.commandBuffer, 0, 1, &scissor);
    hud_->render(frame.commandBuffer, currentFrame_);

    vkCmdEndRendering(frame.commandBuffer);

    // Screenshot capture: copy the fully-composited frame (terrain, HUD,
    // everything) to a host-visible buffer while it's still ours, before
    // the present transition hands it to the presentation engine -- there's
    // no way to read it back afterward. See ScreenshotRequest's comment on
    // why this reads GPU memory directly rather than using an OS screenshot
    // tool.
    VkImageLayout colorLayoutBeforePresent = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    if (captureScreenshot) {
        VkDeviceSize byteCount = VkDeviceSize(extent.width) * extent.height * 4;
        screenshotBuffer = std::make_unique<Buffer>(*context_, byteCount, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                          VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);

        VkImageMemoryBarrier2 toTransferSrc = imageBarrier(
            colorImage, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT,
            VK_ACCESS_2_TRANSFER_READ_BIT);
        VkDependencyInfo toTransferSrcDepInfo{};
        toTransferSrcDepInfo.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
        toTransferSrcDepInfo.imageMemoryBarrierCount = 1;
        toTransferSrcDepInfo.pImageMemoryBarriers = &toTransferSrc;
        vkCmdPipelineBarrier2(frame.commandBuffer, &toTransferSrcDepInfo);

        VkBufferImageCopy region{};
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent = {extent.width, extent.height, 1};
        vkCmdCopyImageToBuffer(frame.commandBuffer, colorImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                screenshotBuffer->handle(), 1, &region);

        colorLayoutBeforePresent = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    }

    VkImageMemoryBarrier2 toPresent = imageBarrier(
        colorImage, VK_IMAGE_ASPECT_COLOR_BIT, colorLayoutBeforePresent, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
        captureScreenshot ? VK_PIPELINE_STAGE_2_TRANSFER_BIT : VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
        captureScreenshot ? VK_ACCESS_2_TRANSFER_READ_BIT : VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
        VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT, 0);

    VkDependencyInfo presentDepInfo{};
    presentDepInfo.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    presentDepInfo.imageMemoryBarrierCount = 1;
    presentDepInfo.pImageMemoryBarriers = &toPresent;
    vkCmdPipelineBarrier2(frame.commandBuffer, &presentDepInfo);

    vkCmdWriteTimestamp2(frame.commandBuffer, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                         gpuTimestampPool_, timestampBase + 7);

    VK_CHECK(vkEndCommandBuffer(frame.commandBuffer));
    performanceSample_.ms[FrameProfiler::Recording] = FrameProfiler::elapsedMs(phaseStart);
    performanceSample_.draws = DrawStatistics::calls;

    VkSemaphoreSubmitInfo waitSemaphoreInfo{};
    waitSemaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
    waitSemaphoreInfo.semaphore = frame.imageAvailable;
    waitSemaphoreInfo.stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;

    VkSemaphore renderFinished = swapchain_->renderFinishedSemaphore(imageIndex);

    VkSemaphoreSubmitInfo signalSemaphoreInfo{};
    signalSemaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
    signalSemaphoreInfo.semaphore = renderFinished;
    // ALL_COMMANDS, not just colour output: the signal must also cover the
    // present layout transition recorded at the very end of the buffer.
    signalSemaphoreInfo.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;

    VkCommandBufferSubmitInfo cmdBufferInfo{};
    cmdBufferInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
    cmdBufferInfo.commandBuffer = frame.commandBuffer;

    VkSubmitInfo2 submitInfo{};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
    submitInfo.waitSemaphoreInfoCount = 1;
    submitInfo.pWaitSemaphoreInfos = &waitSemaphoreInfo;
    submitInfo.commandBufferInfoCount = 1;
    submitInfo.pCommandBufferInfos = &cmdBufferInfo;
    submitInfo.signalSemaphoreInfoCount = 1;
    submitInfo.pSignalSemaphoreInfos = &signalSemaphoreInfo;

    phaseStart = FrameProfiler::Clock::now();
    VK_CHECK(vkQueueSubmit2(context_->graphicsQueue(), 1, &submitInfo, frame.inFlight));
    performanceSample_.ms[FrameProfiler::Submit] = FrameProfiler::elapsedMs(phaseStart);
    // Readbacks are a profiling feature, independent of the CPU sample
    // warmup. TREE DETAIL must not remove this work for 60 frames and then restore it.
    gpuTimestampsReady_[currentFrame_] = performanceReporting_ && !captureScreenshot;

    if (captureScreenshot) {
        // Screenshots are rare, explicit (CLI- or key-triggered) events, not
        // a per-frame cost -- stalling here for this one submission to
        // finish, rather than threading a multi-frame-latent readback
        // through the normal frame-pacing path, keeps the whole feature
        // contained to this one block.
        VK_CHECK(vkWaitForFences(context_->device(), 1, &frame.inFlight, VK_TRUE, UINT64_MAX));

        std::vector<uint8_t> pixels(static_cast<size_t>(extent.width) * extent.height * 4);
        screenshotBuffer->copyDataOut(pixels.data(), pixels.size());
        ScreenshotWriter::write(screenshotRequest_->path, pixels.data(), extent.width, extent.height,
                                 swapchain_->imageFormat());
        std::cout << "Saved screenshot to " << screenshotRequest_->path << std::endl;

        bool exitAfter = screenshotRequest_->exitAfter;
        screenshotRequest_.reset();
        if (exitAfter) glfwSetWindowShouldClose(window_, GLFW_TRUE);
    }

    VkPresentInfoKHR presentInfo{};
    presentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    presentInfo.waitSemaphoreCount = 1;
    presentInfo.pWaitSemaphores = &renderFinished;
    VkSwapchainKHR swapchains[] = {swapchain_->handle()};
    presentInfo.swapchainCount = 1;
    presentInfo.pSwapchains = swapchains;
    presentInfo.pImageIndices = &imageIndex;

    phaseStart = FrameProfiler::Clock::now();
    VkResult presentResult = vkQueuePresentKHR(context_->presentQueue(), &presentInfo);
    performanceSample_.ms[FrameProfiler::Present] = FrameProfiler::elapsedMs(phaseStart);
    performanceFrameValid_ = !captureScreenshot;
    if (presentResult == VK_ERROR_OUT_OF_DATE_KHR || presentResult == VK_SUBOPTIMAL_KHR ||
        framebufferResized_) {
        performanceFrameValid_ = false;
        profiler_.clear();
        performanceWarmup_ = 60;
        gpuTimingInitialized_ = false;
        gpuTimestampsReady_.fill(false);
        framebufferResized_ = false;
        recreateSwapchainDependentResources();
    } else if (presentResult != VK_SUCCESS) {
        throw std::runtime_error("failed to present swapchain image");
    }

    currentFrame_ = (currentFrame_ + 1) % CommandContext::kFramesInFlight;
}

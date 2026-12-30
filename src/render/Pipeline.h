#pragma once

#include <algorithm>
#include <array>
#include <memory>
#include <vector>

#include <glm/glm.hpp>

#include "../scene/WaterWake.h"
#include "../scene/DynamicLight.h"
#include "Buffer.h"
#include "CommandContext.h"
#include "Texture.h"
#include "VulkanContext.h"
#include "RasterInstance.h"

// Owns the single graphics pipeline used for everything in the scene
// (terrain, boxes, shells, tank), plus the per-frame uniform buffer/
// descriptor set (set 0) it's bound to. Per-object data goes through a push
// constant (including the model matrix/material flags); repeated static
// geometry instead indexes a transform SSBO in set 0. Per-frame data
// (view/proj/light) shares set 0 and is updated once per frame. Binding 2
// in set 0 holds the shared environment cloud-density sampler, 3 the tree
// shadow cascades, and 4-5 the ground material arrays that terrain blends
// between. Set 1 is the draw's own texture plus the two whole-map lookups
// only terrain reads; untextured draws bind a plain white 1x1 texture so
// their vertex colors are unaffected (see allocateMaterialDescriptorSet).
// Set 2 is a single acceleration-structure binding (the scene TLAS), read
// by basic.frag via VK_KHR_ray_query for shadow rays. Its handle changes
// every frame (SceneAccelerationStructure rebuilds in place per
// frame-in-flight slot), so there's one set 2 per frame-in-flight,
// rewritten each frame via updateTLASDescriptor.
// Set 3 is a combined-image-sampler for the *other* frame-in-flight slot's
// HistoryBuffer image (last frame's temporally-accumulated shadow term),
// read by basic.frag for reprojected blending. The pipeline itself also
// writes a second color attachment (this frame's blended result, for next
// frame's history) alongside the usual color output -- see historyFormat.
class Pipeline {
public:
    static constexpr uint32_t kMaxRasterInstances = 16384;
    // Shader/FrameUBO capacity for water wave sources -- matches
    // MAX_WATER_WAVES in frame.glsl.
    static constexpr size_t kMaxWaterWaves = 16;

    static constexpr size_t kMaxMovingSolids = 16;
    struct FrameUBO {
        glm::mat4 view;
        glm::mat4 proj;
        glm::mat4 prevViewProj;
        glm::vec4 lightDir;
        glm::vec4 cameraPos;
        glm::vec4 prevCameraPos;  // for basic.frag's depth-based disocclusion rejection
        glm::vec4 windTime{0.0f}; // x: current seconds, y: previous rendered seconds (128s period)
        // z: shadows/AO ray tracing enabled (1.0) or skipped (0.0) -- see
        // basic.frag's rawShadow/rawAO and the SHADOWS setting.
        // w: reflected-geometry ray queries enabled; sky reflections remain.
        // Muzzle-flash/explosion point lights -- see DynamicLight.h. xyz is
        // world position, w is the falloff radius (0 means "inactive slot,
        // skip" -- see basic.frag). rgb is color, w is peak intensity.
        // Application::drawFrame fills up to kMaxDynamicLights of these
        // from dynamicLights_ each frame and zeroes the rest.
        std::array<glm::vec4, kMaxDynamicLights> dynamicLightPosRadius{};
        std::array<glm::vec4, kMaxDynamicLights> dynamicLightColorIntensity{};
        // The light and sky come from Weather, and the notes here are on its clear day:
        // English countryside daylight, in linear colour. Shared by direct
        // light, sky rendering, fog, and reflection misses (basic.frag).
        //
        // Calibrated against late-afternoon reference photographs of sunlit
        // pasture (see docs/). What matters is not the raw sun:ambient ratio
        // but the ratio of the two terms as they actually land on flat
        // ground: the sun is multiplied by N.L, and at this scene's ~31
        // degree solar elevation that costs it a factor of ~0.51, so the
        // nominal 4:1 above was really about 2.7:1 on the grass. Shadowed
        // grass therefore sat at ~0.75x the brightness of sunlit grass after
        // tonemapping -- shadows you could barely find, nothing like the
        // reference photos, where shaded turf reads at roughly 0.15-0.2x the
        // linear luminance of turf in full sun.
        //
        // 2.6 puts the direct term at ~1.33 on flat ground against ~0.3 of
        // sky fill: ~4.4:1 where it counts, and it lands sunlit grass near
        // sRGB 175 in the green channel (the reference photos measure
        // 185-195) instead of the ~110 it read at 1.45. The ACES curve in
        // tonemap.frag absorbs the brighter sunlit end; the sky and clouds
        // are independent of this value, so raising it also restores the
        // reference photos' relationship where sunlit grass is *brighter*
        // than the blue sky behind it, which the old level had inverted.
        glm::vec4 sunColor{0};  // rgb, intensity
        // Sunny-day cumulus sky, matched against a Malvern-area summer
        // reference photo: a genuinely blue zenith (the old 0.18/0.29/0.43
        // tonemapped to a milky grey-blue wash), a still-blue horizon, and
        // HDR-bright cloud tops (above 1.0 so the ACES curve rolls them off
        // as sunlit white) over the blue-grey bases that skyColor() derives
        // from skyHorizon for dense-cloud cores.
        //
        // skyHorizon was the pale end of that gradient (0.46/0.56/0.68), and
        // since gameplay cameras spend most of their sky pixels in the lower
        // half of the dome, that pale tone -- not the blue zenith -- was
        // what the sky actually looked like: it tonemapped to ~(201,209,216),
        // a near-neutral wash. Deepened to match the reference photos'
        // band just above the treeline, which measures ~(150,185,220) sRGB;
        // these values tonemap to ~(155,184,214). Note the change is mostly
        // one of *saturation*, not brightness -- red and green come down,
        // blue barely moves.
        //
        // This also feeds skyAmbientTint and the fog colour, both of which
        // wanted it: a paler sky fills shadows with a greyer, flatter light
        // and hazes mid-distance ground toward near-white.
        // skyZenith.w: bounces of indirect lighting, 0 to 2 (basic.frag's
        // traceIndirect; only honoured in the ray-traced tree-shadow mode).
        glm::vec4 skyZenith{0};
        glm::vec4 skyHorizon{0};  // w: share of the sky that is cloud
        // Fill strength raised alongside sunColor's intensity, but by much
        // less than the sun (0.34 -> 0.38, vs 1.45 -> 2.6): the gap between
        // them is exactly the shadow contrast, and the old ratio had far too
        // little. Kept off zero-ish values deliberately -- reference-photo
        // shade is a rich, cool, clearly-readable green, not black.
        glm::vec4 ambientColor{0};
        // Cloud brightness just above 1.0: sunlit white against the blue
        // sky once ACES rolls it off, without losing the soft wispy shapes
        // (the original 0.82 tone read as grey haze on the bluer sky).
        glm::vec4 cloudColor{0};  // rgb, coverage threshold
        // Fog density lowered from 0.0035 now that basic.frag's aerial-
        // perspective desaturation carries part of the depth cue -- the fog
        // term only needs to finish the fade into the sky, not sell the
        // whole distance impression by itself.
        //
        // Start distance pushed out 45 -> 75. Fog blends toward the sky
        // colour, which is far brighter than grass, so every unit of it
        // lifts shadowed ground much more than lit ground and eats the
        // shadow contrast directly. At the old 45 it was already acting
        // across the middle of an ordinary gameplay framing; the reference
        // photos show no visible haze at all on turf out to ~60m.
        glm::vec4 atmosphere{0};  // fog start/density, UV scale, sun radius
        glm::vec4 weaponEffects{0}; // x: active ground scorch count, y: hit marks
        std::array<glm::vec4, 16> scorchPositionRadius{};
        std::array<glm::vec4, 16> scorchParameters{}; // x: opacity
        std::array<glm::mat4, 3> treeShadowMatrices{};
        glm::vec4 treeShadowWidths{36.f,100.f,300.f,600.f};
        glm::vec4 treeShadowParams{1.f,2048.f,1.f,1.f}; // x: 1 = shadow maps (default), 0 = ray traced
        // Last frame's tank world matrices, for the motion-vector buffer
        // (see basic.vert/frag). Each tank's pose is a stateful spring/
        // rigid-body simulation, not a pure function of time, so this can't
        // be recomputed the way wind bending's previousWind can -- Tank
        // snapshots it once per frame (see Tank::prevHullWorldMatrix()).
        // Lives here, not in PushConstants (already at Vulkan's guaranteed
        // 128-byte minimum with no room) or RasterInstance (these parts
        // aren't instanced): this is scene-wide per-frame state exactly
        // like prevViewProj/prevCameraPos above. Indexed [0]=player,
        // [1]=opponent (see basic.vert's isDynamicObject encoding) --
        // arrays since item 7 made a second tank move too; [1] stays
        // identity when there's no opponent.
        std::array<glm::mat4, 2> prevTankHullModel{glm::mat4(1.0f), glm::mat4(1.0f)};
        std::array<glm::mat4, 2> prevTankTurretModel{glm::mat4(1.0f), glm::mat4(1.0f)};
        std::array<glm::mat4, 2> prevTankBarrelModel{glm::mat4(1.0f), glm::mat4(1.0f)};
        // Current frame's view-proj WITHOUT the TAA sub-pixel jitter (proj
        // above carries the jitter for rasterization). The motion-vector
        // math must use jitter-free matrices on both ends (prevViewProj is
        // also stored unjittered): the TAA history is a converged,
        // effectively unjittered image, so a velocity that contains the
        // frame-to-frame jitter delta makes every pixel resample history
        // off texel-center every frame -- permanent bilinear blur plus a
        // visible sub-pixel wobble of the whole scene.
        glm::mat4 viewProjUnjittered{1.0f};
        // Expanding wave sources on standing water (shell splashes, the
        // tank's wading wake) -- xy: centre XZ, z: current wavefront radius,
        // w: wave-slope amplitude, pre-decayed on the CPU (see
        // WaterRipple::waveSlope); 0 = inactive slot. basic.frag's water
        // branch sums these into its rippled shading normal so reflections
        // and sun glints bend around each propagating crest. Filled
        // strongest-first from waterRipples_, which can exceed the slot
        // count while wading.
        std::array<glm::vec4, kMaxWaterWaves> waterWaves{};
        // x: ray-quality preset for the mapped-shadow modes' per-pixel
        // shadow/AO budgets -- 0 low, 1 medium, 2 high (the original
        // budgets). See basic.frag's ray-budget block.
        // y: entries used in movingSolids, or -1 to trace everywhere.
        glm::vec4 rayBudget{2.0f, 0.0f, 0.0f, 0.0f}; // z: Weather::rain, w: height of the finished picture in pixels
        // Player then opponent -- see WaterWake::packed and bounds.
        std::array<std::array<glm::vec4, WaterWake::kPoints>, 2> wakePoints{};
        std::array<glm::vec4, 2> wakeBounds{};
        // Spheres round the tanks, crates and shells: what SolidReach leaves out.
        std::array<glm::vec4, kMaxMovingSolids> movingSolids{};
        std::array<glm::vec4, 16> hitMarks{}; // xyz, radius: see WeaponEffects::HitMark
    };

    static_assert(offsetof(FrameUBO, windTime) == 240);
    static_assert(offsetof(FrameUBO, treeShadowMatrices) == 1008);
    static_assert(offsetof(FrameUBO, treeShadowParams) == 1216);
    static_assert(offsetof(FrameUBO, prevTankHullModel) == 1232);
    static_assert(offsetof(FrameUBO, viewProjUnjittered) == 1616);
    static_assert(offsetof(FrameUBO, waterWaves) == 1680);
    static_assert(offsetof(FrameUBO, rayBudget) == 1936);
    static_assert(offsetof(FrameUBO, wakePoints) == 1952);
    static_assert(sizeof(FrameUBO) == 2880);

    struct PushConstants {
        glm::mat4 model;
        float unlit = 0.0f;             // nonzero: skip lighting, draw fragColor at full brightness
        float specularStrength = 0.0f;  // 0: matte, higher: shinier/more metallic highlight
        // nonzero: blend between the material set's two textures by world-space
        // height (low points -> the second texture) instead of just sampling
        // the first -- see basic.frag. Only terrain sets this.
        float heightBlend = 0.0f;
        // Multiplies the material texture's own alpha to get the final
        // output alpha -- 1.0 (opaque) for everything except fading ground
        // decals like TrackMark. The main color attachment blends normally
        // (SRC_ALPHA/ONE_MINUS_SRC_ALPHA), which is a no-op for anything
        // that stays fully opaque, so this doesn't affect existing draws.
        float opacity = 1.0f;
        // How strongly the RT-reflection term (see traceReflection in
        // basic.frag) contributes to the final color -- separate from
        // specularStrength (which drives the Blinn-Phong highlight/Fresnel
        // "shininess" look) so a surface can be, say, only mildly shiny but
        // strongly reflective (water) or the reverse, without the two
        // effects being tied to one shared knob.
        float reflectivity = 0.0f;
        // Perturbs the shading normal used by specular/Fresnel/reflection
        // (not the real geometric normal used for diffuse/shadow rays)
        // with an animated ripple pattern -- water only; 0 elsewhere.
        float waveStrength = 0.0f;
        // Perturbs the *diffuse* normal (see basic.frag's litNormal) using
        // the material texture's own luminance as a fake heightfield, via
        // the true per-instance tangent (fragTangent) -- gives a flat decal
        // some readable surface depth under lighting instead of looking
        // like a printed-on sticker. Track marks only; 0 elsewhere. (Terrain
        // gets its own version of this gated by heightBlend instead, since
        // it can take a cheaper world-axis-aligned shortcut track marks
        // can't -- see basic.frag.)
        float bumpStrength = 0.0f;
        // Nonzero for a moving rigid body (currently just the tank) --
        // basic.frag's temporal shadow/AO history reprojection assumes a
        // fragment's world position was where it is now back in the
        // previous frame too, which is only true for static geometry; a
        // moving object needs this flagged so history is skipped for it
        // instead of ghosting/smearing. Kept as its own field rather than
        // inferred from specularStrength (which used to double as this
        // flag) so the two can vary independently -- see Application's tank
        // draw loop, which now gives the tank's camo (painted) and metal
        // parts different specularStrength values.
        float isDynamicObject = 0.0f;
        // Material-specific shading without another descriptor set. Values
        // must match basic.frag: 0 generic, 1 terrain, 2 foliage, 3 rock,
        // 4 sky, 5 armour, 6 tracks, 7 barrel, 10 opaque bark,
        // 11 collected power-up (unlit; tankSurface is its motion).
        float materialType = 0.0f;
        // Nonzero selects instances[gl_InstanceIndex] in basic.vert
        // instead of model, allowing repeated static meshes to batch.
        float isInstanced = 0.0f;
        // GLSL vec4 offset 112; the full range remains within Vulkan's
        // guaranteed 128-byte push-constant budget.
        alignas(16) glm::vec4 tankSurface{0.0f};
    };
    static_assert(offsetof(PushConstants, tankSurface) == 112);
    static_assert(sizeof(PushConstants) == 128);

    // Every scene draw binds the pipeline for its surface. basic.frag is one
    // source for all of them, fixed to a surface by specialization constant 0
    // (values must match its kSurface constants) so each compiles only its own
    // material code. Zero is the shader's unspecialised form and has no
    // pipeline here.
    enum class Surface {
        TreeFoliage = 1,
        Terrain,
        Sky,
        Water,
        Tank,
        Bark,
        Rock,
        Plant,
        Prop,
        Grass,
    };

    Pipeline(VulkanContext& ctx, VkFormat colorFormat, VkFormat depthFormat, VkFormat historyFormat,
             VkFormat foliageHistoryFormat, VkFormat velocityFormat);
    ~Pipeline();

    Pipeline(const Pipeline&) = delete;
    Pipeline& operator=(const Pipeline&) = delete;

    // Per frame-in-flight slot (see frameBuffers_): write only the slot
    // being recorded, and bind that slot's descriptorSet(frameIndex).
    void updateFrameUBO(size_t frameIndex, const FrameUBO& ubo);
    void updateInstances(size_t frameIndex, const std::vector<RasterInstance>& instances);
    void updateFoliageDraws(size_t frameIndex, const std::vector<VkDrawIndexedIndirectCommand>& draws);
    VkBuffer foliageDrawBuffer(size_t frameIndex) const { return frameBuffers_[frameIndex].foliageDraws->handle(); }
    VkPipeline treeShadowHandle() const { return treeShadowPipeline_; }
    void updateTreeShadowDescriptor(VkImageView view, VkSampler sampler);
    // The terrain's layered materials (GroundMaterials), as arrays.
    void updateGroundDescriptor(const Texture& colour, const Texture& surface);
    // What grass.vert plants blades on; see GrassField.
    void updateCountrysideDescriptor(const Texture& shade) { updateFrameTexture(8, shade.view(), shade.sampler()); }
    void updateSolidReachDescriptor(const Texture& reach) { updateFrameTexture(9, reach.view(), reach.sampler()); }
    void updateGroundLightDescriptor(VkImageView view, VkSampler sampler) { updateFrameTexture(10, view, sampler); }
    void updateGrassDescriptor(const Buffer& heights, const Buffer& pressed);
    VkPipeline grassDepthHandle() const { return grassDepthPipeline_; }
    // Both leaf depth pipelines read Mesh::Stream::Positions.
    VkPipeline foliageDepthHandle() const { return foliageDepthPipeline_; }
    VkPipeline leafCutoutHandle() const { return leafCutoutPipeline_; } // full vertex stream
    VkPipeline foliageShadowHandle() const { return foliageShadowPipeline_; }
    // terrainControl (UV warp and patch masks) and terrainFields (generated
    // rock/moisture/sediment) are only read by terrain draws.
    VkDescriptorSet allocateMaterialDescriptorSet(const Texture& material,
                                                  const Texture* terrainControl = nullptr,
                                                  const Texture* terrainFields = nullptr);
    void updateTLASDescriptor(size_t frameIndex, VkAccelerationStructureKHR tlas);
    void updateEnvironmentDescriptor(const Texture& clouds);
    void updateHistoryDescriptor(size_t frameIndex, VkImageView historyView, VkSampler historySampler,
                                  VkImageView foliageHistoryView, VkSampler foliageHistorySampler);

    // bounces (0 to 2) selects the variant built with that much bounced light -- see
    // Pipeline.cpp for why the indirect gather has to be compiled out of the
    // default variant entirely. Sky traces no rays, so every value returns the
    // same pipeline.
    // Leaves gather none: rays start inside the crown's own hull, which turned trees
    // nearly black at a greater cost than everything else together.
    VkPipeline handle(Surface surface, int bounces) const {
        return surfacePipelines_[surface == Surface::Sky || surface == Surface::TreeFoliage ? 0 : bounces]
                                [static_cast<size_t>(surface)];
    }
    VkDescriptorSetLayout sceneSetLayout() const { return descriptorSetLayout_; }
    VkDescriptorSetLayout materialSetLayout() const { return materialSetLayout_; }
    VkDescriptorSetLayout tlasSetLayout() const { return tlasSetLayout_; }
    VkPipelineLayout layout() const { return pipelineLayout_; }
    VkDescriptorSet descriptorSet(size_t frameIndex) const { return descriptorSets_[frameIndex]; }
    VkDescriptorSet tlasDescriptorSet(size_t frameIndex) const { return tlasDescriptorSets_[frameIndex]; }
    VkDescriptorSet historyDescriptorSet(size_t frameIndex) const {
        return historyDescriptorSets_[frameIndex];
    }

private:
    void createDescriptorSetLayout();
    void createMaterialSetLayout();
    void createTLASSetLayout();
    void createHistorySetLayout();
    void createDescriptorPoolAndSet();
    void createPipelineLayout();
    void createPipeline(VkFormat colorFormat, VkFormat depthFormat, VkFormat historyFormat,
                        VkFormat foliageHistoryFormat, VkFormat velocityFormat);
    void updateFrameTexture(uint32_t binding, VkImageView view, VkSampler sampler);
    VkShaderModule loadShaderModule(const char* relativePath);

    VulkanContext& ctx_;

    VkDescriptorSetLayout descriptorSetLayout_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout materialSetLayout_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout tlasSetLayout_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout historySetLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout_ = VK_NULL_HANDLE;
    VkPipeline treeShadowPipeline_ = VK_NULL_HANDLE;
    VkPipeline grassDepthPipeline_ = VK_NULL_HANDLE;

    // Host-written every frame, so one set per frame-in-flight slot: the CPU
    // can record frame N+1 while the GPU still reads frame N's copies.
    struct FrameBuffers {
        std::unique_ptr<Buffer> uniform, instances, foliageDraws;
    };
    std::array<FrameBuffers, CommandContext::kFramesInFlight> frameBuffers_;
    VkPipeline foliageDepthPipeline_ = VK_NULL_HANDLE;
    VkPipeline leafCutoutPipeline_ = VK_NULL_HANDLE;
    VkPipeline foliageShadowPipeline_ = VK_NULL_HANDLE;
    // [bounces of indirect light][Surface].
    std::array<std::array<VkPipeline, static_cast<size_t>(Surface::Grass) + 1>, 3> surfacePipelines_{};
    VkDescriptorPool descriptorPool_ = VK_NULL_HANDLE;
    std::array<VkDescriptorSet, CommandContext::kFramesInFlight> descriptorSets_{};
    std::array<VkDescriptorSet, CommandContext::kFramesInFlight> tlasDescriptorSets_{};
    std::array<VkDescriptorSet, CommandContext::kFramesInFlight> historyDescriptorSets_{};
};

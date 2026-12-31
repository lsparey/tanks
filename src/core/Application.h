#pragma once

#include <array>
#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <string_view>

#include <vector>

#include "GameSession.h"
#include "FrameProfiler.h"
#include "PauseMenu.h"

#include "../audio/AudioEngine.h"
#include "LoadingScreen.h"
#include "../render/GrassField.h"
#include "../render/AccelerationStructure.h"
#include "../render/CommandContext.h"
#include "../render/Countryside.h"
#include "../render/CragGeometry.h"
#include "../render/HistoryBuffer.h"
#include "../render/HudRenderer.h"
#include "../render/Mesh.h"
#include "../render/Pipeline.h"
#include "SettingsProfile.h"
#include "../render/BloomPass.h"
#include "../render/GroundLightPass.h"
#include "../render/ResolveTarget.h"
#include "../render/SceneAccelerationStructure.h"
#include "../render/Swapchain.h"
#include "../render/ParticlePass.h"
#include "../render/Backdrop.h"
#include "../io/DlssFiles.h"
#include "../render/Dlss.h"
#include "../render/Fsr.h"
#include "../render/TaaBlendPass.h"
#include "../render/Texture.h"
#include "../render/TonemapPass.h"
#include "../render/TreeShadowMap.h"
#include "../render/VulkanContext.h"
#include "../scene/Routes.h"
#include "../scene/Box.h"
#include "../scene/Camera.h"
#include "../scene/CollisionSystem.h"
#include "../scene/DebrisParticle.h"
#include "../scene/DynamicLight.h"
#include "../scene/GamepadDevice.h"
#include "../scene/InputMode.h"
#include "../scene/InputManager.h"
#include "../scene/KeyRamp.h"
#include "../scene/MatchState.h"
#include "../scene/OpponentAI.h"
#include "../scene/Projectile.h"
#include "../scene/RockInstance.h"
#include "../scene/ReedInstance.h"
#include "../scene/ShrubInstance.h"
#include "../render/Hedgerows.h"
#include "../render/StoneWall.h"
#include "../scene/WaterRipple.h"
#include "../scene/WaterWake.h"
#include "HandOver.h"
#include "MatchScore.h"
#include "../scene/ArmourHit.h"
#include "../scene/Sighting.h"
#include "../scene/TankDirt.h"
#include "../scene/TankWreck.h"
#include "../scene/ChaseCamera.h"
#include "../scene/LeafVolume.h"
#include "../scene/CrateCollapse.h"
#include "../scene/WeaponEffects.h"
#include "../scene/Tank.h"
#include "../scene/Terrain.h"
#include "../scene/TrackMark.h"
#include "../scene/TreeInstance.h"
#include "../scene/WaterGenerator.h"

class Application {
public:
    // Requests that the app save a screenshot and (usually) exit, rather
    // than running interactively -- see main.cpp's --screenshot flag. This
    // reads the rendered image straight out of GPU memory (see drawFrame's
    // capture block), so it works identically on any system that can run
    // the app at all, unlike an OS-level screenshot tool: those depend on
    // the window manager/compositor's own capture path, which can silently
    // return a black frame for a window it doesn't actually composite the
    // normal way (e.g. an XWayland surface under a Wayland compositor).
    struct ScreenshotRequest {
        std::string path;
        // Captured on this frameCounter_ value rather than frame 0 so ray
        // tracing's temporal accumulation (shadows/AO) has time to converge
        // past its initial noisy first frame -- see basic.frag's history
        // blending.
        uint32_t atFrame = 60;
        bool exitAfter = true;
    };

    // Plays session.setup, which the start menu may change first. Opens the session's window if
    // it has none. Throws MapRefused when the seed makes no playable map.
    explicit Application(GameSession& session,
                         std::optional<ScreenshotRequest> screenshotRequest = std::nullopt,
                         bool performanceReporting = false,
                         std::string referenceView = {},
                         bool animateTracks = true, bool weaponPreview = false,
                         uint32_t terrainAttempts = 1, bool fullScreen = false);
    ~Application();

    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;

    void run();
    enum class TreeLodMode { Reduced, Previous, Far, Hidden, Full };
    void setTreeLodMode(TreeLodMode mode);
    void beginTreeLodBenchmark();
    // Goes through SettingsProfile's steps, writes what they took to `report`, and stops.
    void beginSettingsProfile(std::filesystem::path report);
    // 0: ray traced (basic.frag traces the LOD1 leaf meshes), 1: shadow maps
    // (contact-hardening PCSS cascades). The intermediate PCF "stable maps"
    // mode was dropped on 2026-09-20: same cost as PCSS, visibly worse.
    void setTreeShadowMode(int mode) { treeShadowMode_ = mode; shadowHistoryReset_ = true; }
    void setRayQuality(int preset);
    // Internal 3D render resolution as a fraction of the window (0.25-1):
    // the scene, depth, velocity and shadow histories render at that size
    // and TAA upsamples into the full-resolution history, so everything
    // per-pixel (ray queries above all) scales with it while the HUD stays
    // native. RESOLUTION in the pause menu; --render-scale on the CLI.
    void setRenderScale(float scale);
    // One of Dlss::Mode and one of Fsr::Mode, in place of the render scale and TAA where the card
    // can. DLSS comes first where both could be used. --dlss and --fsr.
    void setUpscaling(int dlss, int fsr);
    // 0 off, 1 one bounce, 2 full: two bounces and twice the rays. Either needs shadows on.
    void setBouncedLight(int level);
    // The GI pipeline variants only do anything in the ray-traced tree
    // shadow mode (basic.frag gates on both), so don't pay for them elsewhere.
    bool giPipelineActive() const { return bouncedLight_ > 0 && shadowsEnabled_; }
    // App-local deterministic driving check (fixed timestep, forward drive
    // held between fixed frames) for inspecting temporal artifacts --
    // ghosting/trails behind the moving tank -- in automated captures,
    // where desktop key injection is unavailable/unreliable.
    void setDrivePreview(bool enabled) { drivePreview_ = enabled; }
    // Deterministic full-match check in the style of setDrivePreview/
    // weaponPreview_: both tanks are AI-driven (see driveTankWithAI) with a
    // fixed timestep, for scripted regression/reproducibility captures.
    void setMatchPreview(bool enabled) { matchPreview_ = enabled; }
    // Two people taking turns at this screen, in place of the computer. The start menu can
    // choose this too.
    void setMatchTrial(int matches, OpponentAI::Difficulty player) {
        trial_.matches = matches;
        aiDifficulty_[static_cast<size_t>(CombatantId::Player)] = player;
    }
    void setTankDirt(TankDirt dirt) { startingDirt_ = dirt; dirt_.fill(dirt); }
    void setShadowPreview(bool enabled, bool freezeWind) {
        shadowPreview_ = enabled; freezeWind_ = freezeWind;
    }

private:
    void advanceTreeLodBenchmark();
    void showSettingsProfileStep();
    void advanceSettingsProfile();
    void applyGraphics(const PauseMenu::Graphics& wanted);
    std::optional<SettingsProfile> settingsProfile_;
    std::optional<SettingsProfile::Timings> gpuFrameTimings_;  // of the frame last heard back about
    std::filesystem::path settingsReport_;
    std::string settingsReportAbout_, settingsProgress_;
    TreeLodMode treeLodMode_ = TreeLodMode::Reduced;
    TreeLodMode treeLodResumeMode_ = TreeLodMode::Reduced;
    bool treeLodBenchmark_ = false;
    uint32_t treeLodBenchmarkStage_ = 0, treeLodBenchmarkFrames_ = 0;
    enum class CameraMode {
        HullFollow,
        TurretAim,
        Mortar,  // from above, choosing where the mortar lands; only in your own turn
        Free,
    };

    void initialize(bool animateTracks, bool weaponPreview, uint32_t terrainAttempts);
    // The menus before a game. Each is false if the player went back or closed the window.
    bool showMenus(GameSetup& setup);
    bool mainMenu();
    bool selectTerrain(GameSetup& setup);
    bool newGameChosen_ = false;
    void useGraphics();   // starts with what the session says to
    void carryOver();     // leaves the session what the next Application needs
    PauseMenu::Graphics chosenGraphics() const;
    // Player/opponent spawn pair for an accepted playability result: tries
    // TerrainPlayability::randomSpawnPair first (seeded from worldSeed_) so
    // spawns vary between matches instead of always landing at the same
    // centroid-nearest/route-far-end cells for a given terrain shape, and
    // falls back to navigation.spawn + secondarySpawn(navigation, ground)
    // (throwing if that also fails, matching this codebase's convention of
    // failing loud on an invalid accepted state) if no random pair at least
    // half the map width apart was found within its attempt budget.
    std::pair<TerrainPlayability::Spawn, TerrainPlayability::Spawn> choosePairedSpawns(
        const TerrainPlayability::Result& navigation, const TerrainSurface& ground);
    std::string menuTextInput_;
    void initWindow();
    void openWindow();
    void cleanup() noexcept;
    void mainLoop();
    void drawFrame();
    void reportPerformance();
    void applyReferenceCamera();

    static void framebufferResizeCallback(GLFWwindow* window, int width, int height);

    GLFWwindow* window_ = nullptr;
    GameSession& session_;
    const Weather& weather() const { return Weather::of(session_.setup.sky()); }
    bool makingMap_ = false;  // a failure now is this seed's
    uint32_t worldSeed_ = 0;
    std::string referenceView_;
    glm::vec3 waterReferenceTarget_{0.0f};
    bool framebufferResized_ = false;
    // Alt+Enter only asks; applyFullScreenRequest() acts, between frames.
    static void keyCallback(GLFWwindow* window, int key, int scancode, int action, int mods);
    void applyFullScreenRequest();
    bool altHeld() const;
    bool startFullScreen_ = false, fullScreenRequested_ = false, displayChosen_ = false;
    glm::ivec4 windowedPlace_{0};  // position and size to go back to; none if it began full screen
    size_t currentFrame_ = 0;
    double lastFrameTime_ = 0.0;
    double windTime_ = 0.0;
    float prevWindTime_ = 0.0f;
    float displayedFps_ = 0.0f;
    double fpsWindowStart_ = 0.0;
    uint32_t fpsWindowFrames_ = 0;
    FrameProfiler profiler_;
    FrameProfiler::Sample performanceSample_{};
    bool performanceReporting_ = false;
    bool prevPerformanceKeyDown_ = false;
    bool prevPerformanceResetKeyDown_ = false;
    bool performanceFrameValid_ = false;
    uint32_t performanceWarmup_ = 60;
    double lastPerformanceReport_ = 0.0;
    CameraMode cameraMode_ = CameraMode::HullFollow;
    bool prevCameraToggleKeyDown_ = false;
    bool prevFireDown_ = false;
    // Turn camera (see mainLoop): during the opponent's turn the normal
    // cameraMode_ view is overridden to follow the opponent tank, then its
    // fired shell, blending smoothly rather than cutting so the player
    // never regains control mid-motion (cameraTransitioning_ feeds
    // playerTurnActive). AwayCameraTarget::None means "show cameraMode_'s
    // own view" -- the normal, in-turn behavior, unchanged from before this
    // item.
    enum class AwayCameraTarget { None, OpponentTank, Shell };
    AwayCameraTarget awayCameraTarget_ = AwayCameraTarget::None;
    bool cameraTransitioning_ = false;
    float cameraBlend_ = 1.0f;
    // A quick move between the hull and gun views. Unlike the one above it leaves
    // the controls alone.
    float viewBlend_ = 1.0f;
    void changeView(CameraMode mode);
    // The mortar view: where it is aimed, and the ground there, smoothed so the view does not bob.
    glm::vec2 mortarAim_{0.0f};
    float mortarGround_ = 0.0f, mortarWatched_ = 0.0f;  // seconds since its shell landed
    bool prevMortarKeyDown_ = false, leavingMortar_ = false;
    bool mayAimMortar() const;
    void openMortarView();
    void moveMortarAim(glm::vec2 move);  // metres east and north
    void updateMortarView(float deltaTime);
    glm::vec3 mortarTarget() const { return {mortarAim_.x, surfaceAt(mortarAim_.x, mortarAim_.y), mortarAim_.y}; }
    float surfaceAt(float x, float z) const;  // the ground, or the water over it
    // Looking down on the map would show a tank the viewer's own cannot see, so it is left out,
    // with its shadow and tracks.
    bool hidesOther() const;
    bool seesOther() const;
    bool aimHeld_ = false;  // the gun view lasts only while the trigger is held
    glm::vec3 blendFromEye_{0.0f};
    glm::vec3 blendFromFront_{0.0f, 0.0f, -1.0f};
    bool showHudHelp_ = false;
    bool prevHudHelpKeyDown_ = false;
    // Escape pause menu (see PauseMenu.h). While open the simulation runs
    // with a zero timestep and every dt-independent game action (toggles,
    // firing, arming, AI decisions, camera look) is gated off, so the world
    // is genuinely frozen underneath the menu rather than merely hidden.
    bool pauseMenuOpen_ = false;
    PauseMenu::State pauseMenu_;
    bool prevEscapeKeyDown_ = false;
    bool prevMenuEnterDown_ = false, prevMenuUpDown_ = false, prevMenuDownDown_ = false;
    bool prevMenuMouseDown_ = false, prevMenuLeftDown_ = false, prevMenuRightDown_ = false;
    PauseMenu::Graphics volumes_;  // only the three volumes and the vibration of it
    void useVolumes();
    void changeVolume(int PauseMenu::Graphics::*volume, int percent);
    // Reads the controller, once per frame, here and in the start menu's own loop.
    void updateGamepad(float deltaTime);
    void openPauseMenu();
    void closePauseMenu();
    void updatePauseMenu();
    void activatePauseMenuItem(int item);
    PauseMenu::Graphics graphicsOptions() const;
    // Renderer/audio option toggles shared by the F-keys and the pause
    // menu's Graphics page, so both paths do exactly the same bookkeeping
    // (history resets, profiler restarts).
    void rememberDisplay();
    void saveGraphics();
    PauseMenu::Graphics savedGraphics_;
    std::filesystem::path settingsFile_;
    void toggleShadows();
    void cycleTreeShadows();
    void toggleAmbientOcclusion();
    void toggleTreeDetail();
    void toggleReflections();
    void toggleAntiAliasing();
    void toggleSound();
    bool prevScreenshotKeyDown_ = false;
    // SHADOWS in the pause menu turns sun shadows/AO off entirely (see basic.frag's
    // rawShadow/rawAO) -- lets a perf/quality comparison run without
    // restarting, and doubles as the terrain menu's SHADOWS button default.
    bool shadowsEnabled_ = true;
    // On unless switched off in the pause menu; useGraphics() starts it. Automated runs
    // and measurements leave it off, and then the audio device is never opened at all.
    bool soundEnabled_ = false;
    int treeShadowMode_ = 1;
    bool aoEnabled_ = true;
    // Ray-quality preset: 0 low, 1 medium (default), 2 high (the original
    // budgets). Scales the mapped-shadow modes' per-pixel shadow/AO rays
    // (see Pipeline::FrameUBO::rayBudget) and the tree shadow cascades'
    // refresh rate and near-cascade leaf mesh. RAY QUALITY in the pause
    // menu's Graphics page; --ray-quality on the command line.
    int rayQualityPreset_ = 1;
    float renderScale_ = 0.85f;  // default: near-identical to native, ~2 ms cheaper
    // One-bounce ray-traced indirect lighting (basic.frag's traceIndirect),
    // only active in the ray-traced tree-shadow mode. Off by default: it is
    // the most expensive thing in that already-expensive quality path.
    // --gi enables it from the command line; BOUNCED LIGHT in the pause menu.
    int bouncedLight_ = 0;
    bool reflectionRaysEnabled_ = true;
    bool prevVelocityDebugKeyDown_ = false;
    bool shadowHistoryReset_ = true;
    bool shadowPreview_ = false;
    bool freezeWind_ = false;
    bool drivePreview_ = false;
    bool matchPreview_ = false;
    bool twoPlayer_ = false;
    HandOver handOver_;
    CombatantId firstMover_ = CombatantId::Player;  // two players take it in turns to go first
    Tank& tankOf(CombatantId id) const { return id == CombatantId::Player ? *tank_ : *opponentTank_; }
    // The person at the screen, and their tank. With one player, always the same.
    CombatantId viewer() const { return handOver_.viewer; }
    CombatantId other() const { return viewer() == CombatantId::Player ? CombatantId::Opponent : CombatantId::Player; }
    Tank& viewersTank() const { return tankOf(viewer()); }
    bool computerDrives(CombatantId id) const { return matchPreview_ || (!twoPlayer_ && id == CombatantId::Opponent); }
    // Whether the turn's owner is looking yet: the last player's view lingers on the shot.
    bool viewReady(CombatantId id) const { return !twoPlayer_ || viewer() == id; }
    void updateHandOver(float deltaTime);
    void letRest(Tank& tank, float deltaTime);
    std::string nameOf(CombatantId id) const;
    std::optional<ScreenshotRequest> screenshotRequest_;
    int screenshotCounter_ = 0;  // the last F12 screenshot's number
    glm::mat4 prevViewProj_{1.0f};
    glm::vec3 prevCameraPos_{0.0f};
    bool firstFrame_ = true;
    uint32_t frameCounter_ = 0;

    // GPU timestamps divide each frame into TLAS, terrain, foreground,
    // repeated scenery, effects, and HUD regions. Results are read only
    // after that slot's fence signals, so profiling never stalls the active
    // GPU submission.
    VkQueryPool gpuTimestampPool_ = VK_NULL_HANDLE;
    std::array<bool, CommandContext::kFramesInFlight> gpuTimestampsReady_{};
    bool gpuTimingInitialized_ = false;
    float gpuTimestampPeriodNs_ = 1.0f;
    float gpuTreeShadowMs_ = 0.0f;
    float gpuTlasMs_ = 0.0f;
    float gpuTerrainMs_ = 0.0f;
    float gpuForegroundMs_ = 0.0f;
    float gpuSceneryMs_ = 0.0f;
    float gpuTreeBarkMs_ = 0.0f;
    float gpuFoliageDepthMs_ = 0.0f;
    float gpuFoliageLightingMs_ = 0.0f;
    float gpuOtherSceneryMs_ = 0.0f;
    float gpuEffectsMs_ = 0.0f;
    float gpuHudMs_ = 0.0f;
    float gpuTotalMs_ = 0.0f;

    std::unique_ptr<VulkanContext> context_;
    std::unique_ptr<Swapchain> swapchain_;
    std::unique_ptr<CommandContext> commands_;
    std::unique_ptr<Pipeline> pipeline_;
    std::unique_ptr<Terrain> terrain_;
    std::unique_ptr<Mesh> countrysideMesh_;  // hedges and woods on surroundMesh_
    std::vector<Countryside::Chunk> countrysideChunks_;
    std::vector<glm::vec3> countrysideFarms_;      // for the reference views
    std::optional<glm::vec3> countrysideVillage_;
    std::unique_ptr<Texture> countrysideShade_;
    std::unique_ptr<Texture> solidReach_;
    std::unique_ptr<Mesh> surroundMesh_;  // scenery-only land and hills beyond terrain_
    // Reflected in the water, never lit or shaded by rays.
    std::unique_ptr<AccelerationStructure> surroundBLAS_, countrysideBLAS_;
    std::unique_ptr<Mesh> surroundWaterMesh_;  // edge lakes continued into it; null if none
    std::unique_ptr<Tank> tank_;
    // The opponent combatant (see MatchState::CombatantId::Opponent). Placed
    // once at a valid, separated TerrainPlayability::secondarySpawn and
    // never updated -- it does not move until AI/turn-driven input exists
    // (later roadmap items), so it uses the static-object motion-vector
    // path (see drawTankParts's `dynamic` parameter) rather than the
    // player's moving-rigid-body one.
    std::unique_ptr<Tank> opponentTank_;
    std::unique_ptr<InputManager> input_;
    KeyRamp traverseRamp_, elevateRamp_;  // the player's aiming keys
    GamepadDevice gamepadDevice_;
    // The start menu's last question, with two players and at least two controllers: whose
    // is whose. False to go back to the menu.
    bool chooseControllers(bool startedWithController);
    Gamepad gamepad_;
    // Vibration, by whose tank it is. Only felt() when that player has a controller to hand.
    std::array<Rumble, 2> rumble_;
    Rumble* felt(CombatantId id);
    void updateVibration();
    double lastVibration_ = 0.0;
    InputMode inputMode_;
    InputDevice inputDevice_ = InputDevice::Keyboard;  // as inputMode_ says; names the buttons in hints
    std::array<bool, 512> keysHeld_{};  // by GLFW's numbers, as of the last updateGamepad
    std::array<bool, 8> mouseHeld_{};
    glm::ivec2 cursorWindow_{0};    // the window's size then
    bool cursorCaptured_ = false;   // playing, rather than in a menu
    void updateCursor();
    bool cursorPoints_ = false;     // at whatever is under it in a menu
    std::unique_ptr<AudioEngine> audio_;
    Camera camera_;

    LoadingScreen loadingScreen_;
    std::chrono::steady_clock::time_point loadingStart_;
    std::unique_ptr<HudRenderer> hud_;
    // Layered ground materials (GroundMaterials), one array layer each.
    std::unique_ptr<Texture> groundColourTexture_;
    std::unique_ptr<Texture> groundSurfaceTexture_;
    // Whole-map RGBA lookup for terrain UV warp and material patch masks;
    // generated once so the fragment shader does not rebuild those six
    // procedural noise values for every covered pixel.
    std::unique_ptr<Texture> terrainControlTexture_;
    std::unique_ptr<Texture> terrainFieldTexture_;
    std::unique_ptr<GrassField> grassField_;
    std::unique_ptr<Texture> trackTexture_;
    std::unique_ptr<Texture> cloudTexture_;
    // One crate texture per power-up (stencilled icon, see
    // CrateTextureGenerator::stampIcon) plus a plain one at index
    // kPlainCrateMaterial for free play, where crates hold nothing.
    static constexpr size_t kPlainCrateMaterial = kPowerUpTypeCount;
    std::array<std::unique_ptr<Texture>, kPowerUpTypeCount + 1> crateTextures_;
    // Relief and finish to go with a colour texture (see SurfaceMap).
    std::unique_ptr<Texture> crateSurfaceTexture_, armourWearTexture_, metalWearTexture_, noSurfaceTexture_;
    std::unique_ptr<Texture> whiteTexture_;
    std::unique_ptr<Texture> camoTexture_;
    std::unique_ptr<Texture> opponentCamoTexture_;
    std::unique_ptr<Texture> metalTexture_;
    std::unique_ptr<Texture> boundaryLineTexture_;
    std::unique_ptr<Texture> boundaryWallTexture_;
    // One texture (and one material set below) per mesh variant -- see
    // treeBarkMeshes_/treeFoliageMeshes_ -- rather than a single
    // shared texture, so the small pool of tree shapes also looks
    // materially different from one instance to the next, not just tinted.
    std::vector<std::unique_ptr<Texture>> barkTextures_;
    std::vector<std::unique_ptr<Texture>> leafTextures_;
    VkDescriptorSet terrainMaterialSet_ = VK_NULL_HANDLE;
    VkDescriptorSet trackMaterialSet_ = VK_NULL_HANDLE;
    VkDescriptorSet cloudMaterialSet_ = VK_NULL_HANDLE;
    std::array<VkDescriptorSet, kPowerUpTypeCount + 1> crateMaterialSets_{};  // indexed like crateTextures_
    VkDescriptorSet whiteMaterialSet_ = VK_NULL_HANDLE;
    VkDescriptorSet camoMaterialSet_ = VK_NULL_HANDLE;
    VkDescriptorSet opponentCamoMaterialSet_ = VK_NULL_HANDLE;
    VkDescriptorSet metalMaterialSet_ = VK_NULL_HANDLE;
    VkDescriptorSet boundaryLineMaterialSet_ = VK_NULL_HANDLE;
    VkDescriptorSet boundaryWallMaterialSet_ = VK_NULL_HANDLE;
    std::vector<VkDescriptorSet> barkMaterialSets_;  // one per treeBarkMeshes_ variant
    std::vector<VkDescriptorSet> leafMaterialSets_;  // one per treeFoliageMeshes_ variant
    std::unique_ptr<Mesh> boxMesh_;
    std::unique_ptr<Mesh> shellMesh_;
    // Small pool of distinct shard shapes (see Mesh::shard) so a debris
    // burst reads as varied fragments rather than copies of one chunk;
    // DebrisParticle::meshVariant indexes into this.
    std::vector<std::unique_ptr<Mesh>> debrisChunkMeshes_;
    std::vector<std::unique_ptr<Mesh>> plankMeshes_;  // by row, see CrateCollapse
    std::unique_ptr<Mesh> trackMarkMesh_;
    std::unique_ptr<Mesh> waterMesh_;  // null if no qualifying low-lying basin exists this run
    std::unique_ptr<Mesh> boundaryLineMesh_;
    std::unique_ptr<Mesh> boundaryWallMesh_;
    // Half-extent of the square play-area boundary (see BoundaryGenerator)
    // -- also used by Tank::update to keep the hull from driving through
    // the boundary's wall of light.
    float boundaryHalfExtent_ = 0.0f;
    std::unique_ptr<Mesh> cragMesh_;  // ledges on the steep rock faces; null when a map has none
    std::vector<glm::vec3> cragTriangles_;  // until buildSolidReach
    std::unique_ptr<AccelerationStructure> cragBLAS_;
    std::vector<CragGeometry::Chunk> cragChunks_;
    glm::vec3 cragView_{0.0f};     // for --view crags
    glm::vec2 cragDownhill_{0.0f};
    std::vector<std::unique_ptr<Mesh>> rockMeshes_;        // LOD 0: 5120 faces
    std::vector<std::unique_ptr<Mesh>> mediumRockMeshes_;  // LOD 1: 1280 faces
    std::vector<std::unique_ptr<Mesh>> farRockMeshes_;     // LOD 2: 320 faces
    // 80 faces, for the small loose stones only.
    std::vector<std::unique_ptr<Mesh>> smallRockMeshes_;
    // Inset copies of LOD 2 used only for ray queries. Keeping these inside
    // the visible boulders prevents the proxy from self-shadowing them.
    std::vector<std::unique_ptr<Mesh>> rockProxyMeshes_;
    // Matching variants share one generated skeleton. Foliage packs all
    // bough/LOD ranges into one mesh; bark retains three whole-tree meshes.
    std::vector<std::unique_ptr<Mesh>> treeBarkMeshes_;
    std::vector<std::unique_ptr<Mesh>> treeFoliageMeshes_;
    std::vector<std::vector<Mesh::FoliageGroup>> treeFoliageGroups_;
    // CPU staging lists retain capacity across frames and LOD changes.
    std::vector<std::vector<RasterInstance>> treeInstanceGroups_;
    std::vector<std::vector<std::vector<RasterInstance>>> foliageInstanceGroups_;
    std::vector<glm::vec4> treeShadowBounds_; // local center/radius, all raster levels
    std::vector<std::unique_ptr<Mesh>> mediumTreeBarkMeshes_;
    // Far raster LOD and simplified ray-tracing proxy geometry.
    std::vector<std::unique_ptr<Mesh>> farTreeBarkMeshes_;
    std::vector<std::unique_ptr<Mesh>> distantTreeBarkMeshes_; // visible low-cost LOD 2
    std::vector<std::unique_ptr<Mesh>> treeLeafProxyMeshes_;
    // Whole-crown voxel hull used as the ray-traced canopy occluder -- see
    // the build site in loadTrees for why this replaced the spray proxies in
    // that role (the proxies remain the reflection-ray representation).
    std::vector<std::unique_ptr<Mesh>> treeLeafShadowMeshes_;
    std::array<std::vector<std::unique_ptr<Mesh>>,2> treeReflectionMeshes_;
    std::vector<std::unique_ptr<Mesh>> hedgeMeshes_;  // likewise
    std::vector<std::unique_ptr<AccelerationStructure>> shrubBLAS_, hedgeBLAS_;  // by variant, as the nearest shadow map draws them
    std::vector<std::unique_ptr<Mesh>> wallMeshes_;   // likewise, the last level for rays
    std::vector<std::unique_ptr<AccelerationStructure>> wallBLAS_;
    std::vector<std::unique_ptr<Mesh>> shrubMeshes_;  // by level of detail, then variant
    std::vector<std::unique_ptr<Mesh>> reedMeshes_;
    std::vector<std::unique_ptr<Mesh>> lilyMeshes_;
    std::vector<std::unique_ptr<Mesh>> weedMeshes_;
    std::unique_ptr<Mesh> cloudDomeMesh_;
    std::vector<Box> boxes_;
    std::vector<Projectile> projectiles_;
    std::vector<DebrisParticle> debris_;
    // Muzzle-flash/explosion point lights -- see DynamicLight.h. Capped at
    // kMaxDynamicLights by spawnDynamicLight rather than left to grow like
    // debris_, since each one has to round-trip through a
    // fixed-size FrameUBO array every frame.
    std::vector<DynamicLight> dynamicLights_;
    std::vector<WaterRipple> waterRipples_;
    std::array<WaterWake, 2> wakes_;  // player, opponent
    std::array<TankWreck, 2> wrecks_;
    std::array<TankDirt, 2> dirt_;
    TankDirt startingDirt_;  // to look at some without driving through it
    ChaseCamera chaseCamera_;
    int chaseView_ = -1;  // what it last followed; a different view starts afresh
    std::vector<LeafVolume> leafVolumes_;  // by tree variant
    std::vector<float> treeFootRadii_;     // of trunk and leaves within reach of the ground, by variant
    float wreckFlamesDue_ = 0, wreckSmokeDue_ = 0;
    std::vector<CrateCollapse> collapses_;
    // The player's latest power-up, shown leaving its crate and riding over the tank.
    struct Collected {
        static constexpr float kSeconds = 2.8f;
        PowerUpType type;
        glm::vec3 from;  // the crate, from the tank
        float age = 0.0f;
        // As last drawn.
        glm::vec3 position{0.0f};
        float turn = 0.0f, size = 0.0f;
    };
    std::optional<Collected> collected_;
    std::vector<std::unique_ptr<Mesh>> powerUpMeshes_;  // by PowerUpType
    WeaponEffects::Particles particles_;
    std::mt19937 effectsRng_{1};  // looks only, so it can be the same every run
    std::vector<WeaponEffects::Scorch> scorches_;
    std::vector<WeaponEffects::HitMark> hitMarks_;
    WaterGenerator::FloodField legacyWaterField_;
    glm::vec2 spawnXZ_{0.0f};
    glm::vec2 opponentSpawnXZ_{0.0f};
    // Full spawn pose (position+forward), cached alongside the XZ-only
    // fields above -- restartMatch() re-places both tanks here without
    // needing to regenerate terrain (see PLAN.md's "Match flow and
    // deterministic replay").
    glm::vec3 playerSpawnPosition_{0.0f};
    glm::vec2 playerSpawnForward_{0.0f, 1.0f};
    glm::vec3 opponentSpawnPosition_{0.0f};
    glm::vec2 opponentSpawnForward_{0.0f, 1.0f};
    // Set identically by both terrain branches in initialize() (advanced:
    // from state().navigation->footprintRadius; legacy+match: from the
    // transient TerrainPlayability::Result its own TerrainSelection::
    // selectLegacy search produces, never stored in TerrainRuntime::State).
    // Cached here so the two AI-obstacle call sites don't have to assume
    // state().navigation is set, which it never is for legacy.
    float opponentFootprintRadius_ = 0.0f;
    // opponentTank_ is always constructed (see initialize()) but only
    // placed/drawn/collided when a navigation/second-spawn result exists:
    // unconditionally for the advanced terrain generator, or for legacy
    // terrain only when matchEnabled_ requested one (legacy freeroam stays
    // exactly as cheap/simple as it's always been -- no search runs at
    // all). Legacy's search either succeeds before the window is shown or
    // throws (see TerrainSelection::selectLegacy), so by the time the main
    // loop runs, matchEnabled_ == true implies hasOpponent_ == true on
    // both terrain types.
    bool hasOpponent_ = false;
    // Off by default; set via the constructor's matchEnabled parameter,
    // itself either the CLI --match flag or the menu's MATCH MODE choice
    // (see initialize()/selectTerrain). matchState_ itself is always
    // constructed (a plain value type, no Vulkan/heap resources) but only
    // consulted/advanced when matchEnabled_ is set.
    MatchState matchState_;
    std::array<Sighting, 2> sightings_;  // by CombatantId: what that side knows of the other's tank
    float opponentUnseenSeconds_ = 1e3f;
    bool matchEnabled_ = false;
    bool prevAgainKeyDown_ = false, prevChangeKeyDown_ = false;
    // frameCounter_ this match (re)started on -- drives the brief
    // "MATCH START" HUD banner; see restartMatch().
    uint32_t matchStartFrame_ = 0;
    std::array<bool, 3> prevItemKeyDown_{};
    // Holding a button down ends the turn early, so that a stray press does not.
    static constexpr float kEndTurnSeconds = 0.8f;
    bool prevEndTurnDown_ = false, endingTurn_ = false;
    float endTurnSeconds_ = 0.0f;
    void updateEndTurn(bool allowed, float deltaTime);
    void endTurnNow();
    // After holding ground: which power-up to take. True while the player has yet to choose.
    bool chooseSupply(CombatantId mover, bool ready, float deltaTime);
    int supplyFocus_ = 0;
    float supplySeconds_ = 0.0f;
    std::array<bool, 6> prevSupplyKeyDown_{};
    bool prevSupplyUpDown_ = false, prevSupplyDownDown_ = false, prevSupplyEnterDown_ = false;
    float heldGroundAge_ = 1e3f;  // since the other side held its ground, for the display
    // Power-up type on crate collection, and shot dispersion (see
    // MatchState::dispersionDegrees) -- seeded from worldSeed_ once in
    // initialize() so a fixed seed stays reproducible under --match,
    // unlike this codebase's purely-visual randomness (std::random_device
    // elsewhere) which doesn't need to be.
    std::mt19937 powerUpRng_;
    std::array<OpponentAI::Difficulty, 2> aiDifficulty_{OpponentAI::kMedium, OpponentAI::kMedium};  // by CombatantId
    // --match-trial: matches between two computer players, as fast as they can be worked out.
    struct MatchTrial {
        struct Side { int holds = 0, shots = 0, hits = 0, mortars = 0, mortarHits = 0; float damage = 0.0f, mortarDamage = 0.0f, selfDamage = 0.0f; };
        int matches = 0;  // still to play
        uint32_t steps = 0;
        std::array<Side, 2> side{};
    } trial_;
    // Counts a step and reports a finished match. False when there is no need to draw.
    bool advanceMatchTrial();
    // One planned shot -- see planTacticalShot.
    struct TacticalPlan {
        // Aim point in the target hull's own frame: meters along its
        // forward axis, meters above its base.
        float aimAlong = 0.0f, aimHeight = 0.0f;
        bool mortar = false;  // aimed at the ground under the aim point
        float damage = 0.0f;
        float score = 0.0f;   // to compare plans by
        float miss = 1e9f;    // metres, when nothing lands
    };
    // How far a computer player has got with its turn; see OpponentTurn.cpp.
    struct AiTurnState {
        enum class Stage { Begin, Choose, Drive, Aim, Done } stage = Stage::Begin;
        struct Candidate {
            glm::vec2 at;
            std::optional<PowerUpType> crate;
            Routes::Route route;
        };
        std::vector<Candidate> candidates;  // where it could go
        size_t judged = 0;                  // how many have been scored
        float bestScore = 0.0f;
        float bestSpot = -1e9f;              // likewise, leaving out crates
        float bestShot = 0.0f;               // the most any shot from any of them is worth
        glm::vec2 moveTarget{0.0f};         // the best so far, then where it is going
        std::vector<glm::vec2> route;       // what is left of the way there
        std::optional<glm::vec2> fetching;  // the crate it is going for
        bool backwards = false;             // for a spot close behind it, keeping its front to the target
        int moves = 0;
        bool retreating = false;            // it has fired, and is getting out of sight
        float movementSeconds = 0.0f, stationarySeconds = 0.0f;
        float backOffSeconds = 0.0f, backOffTurn = 1.0f;
        std::optional<glm::vec3> guess;     // where it thinks an unseen target went
        TacticalPlan plan;
        int partsPlanned = 0;
        bool aimSolved = false;
        float yawError = 0.0f, pitchError = 0.0f;  // of this shot, in radians
        int replans = 0;
        float aimSeconds = 0.0f;
    };
    std::array<AiTurnState, 2> aiTurnState_;
    // Kept from turn to turn: a gunner corrects from the last shell's fall.
    struct AiGunnery { glm::vec3 firedAt{1e6f}; int shots = 0; bool held = false; int quietTurns = 0; };
    // held: its ground, last turn. quietTurns: those running that ended with no shot to take.
    // After a few it looks further and further afield, or two that had lost each other would never meet.
    static constexpr int kTurnsToHunt = 2;
    // How far out each side's memory of a tank gone from view is, as a person's would be: a
    // direction, and up to 1 of rememberedWithin().
    std::array<glm::vec2, 2> memoryError_{};
    void forgetALittle(CombatantId id, float most = 1.0f);
    float rememberedWithin(CombatantId id) const;
    std::array<AiGunnery, 2> aiGunnery_;
    // The latest hit on either tank, for the display.
    struct LastHit { CombatantId on = CombatantId::Player; ArmourHit::Hit hit; float age = 1e3f; } lastHit_;
    void reportHit(CombatantId on, const ArmourHit::Hit& hit);
    bool matchCounted_ = false;
    void countMatch();
    // Seconds of continued driving still allowed for whoever just fired
    // (the active combatant), reset to kPostFireDriveWindowSeconds each
    // time a shot is recorded (see fireProjectile) and counted down once
    // per frame regardless of which combatant is driving. Only matters
    // during Phase::Resolving -- Phase::Turn's own movement is already
    // unconditional. The projectile-cleanup code holds off calling
    // MatchState::notifyProjectilesSettled() (which would otherwise end the
    // whole turn, not just Resolving, the instant a shell lands and
    // settles -- often well under this window) until this reaches zero or
    // the shooter runs dry, so the window is a real elapsed-time grace
    // period, not just whatever's left of the shell's flight time. Shared
    // rather than per-combatant since only the active combatant can ever be
    // mid-Resolving at a time.
    static constexpr float kPostFireDriveWindowSeconds = 5.0f;
    float postFireDriveWindow_ = 0.0f;
    bool weaponPreview_ = false;
    std::vector<TrackMark> trackMarks_;
    struct TrackTrailState {
        glm::vec3 previousPosition{0.0f};
        float distanceSinceMark = 0.0f;
        float distanceSinceDust = 0.0f;
        float slipSinceSpray = 0.0f;
        bool initialized = false;
    };
    std::array<TrackTrailState, 4> trackTrails_;  // each tank's left and right
    std::vector<TreeInstance> trees_;
    std::vector<RockInstance> rocks_;
    std::vector<ShrubInstance> shrubs_;
    std::vector<Hedgerows::Piece> hedges_;
    std::vector<StoneWall::Piece> wall_;
    std::vector<Countryside::Land::Join> hedgeJoins_;  // where they leave the map, from Countryside
    // Small decorative scree/pebbles, biased toward the terrain's visible
    // gravel areas -- see spawnSmallRocks. Reuses RockInstance
    // and the same pool of shapes as rocks_ (just many
    // more, much smaller, and never added to the ray-traced TLAS -- see
    // gatherRayTracingInstances).
    std::vector<RockInstance> smallRocks_;
    // Waterside reeds along generated shorelines; see spawnReeds.
    std::vector<ReedInstance> reeds_;
    // Beds of water lilies in the shallows; see spawnLilies.
    std::vector<LilyInstance> lilies_;
    // Patches of taller weeds, and ferns under the trees; see spawnWeeds.
    std::vector<WeedInstance> weeds_;
    // Static collision circles for trees/rocks, built once after spawning
    // both -- see Tank::update.
    std::vector<CollisionSystem::CircleObstacle> obstacles_;

    // Ray tracing: one BLAS per shared mesh (built once), plus a TLAS
    // rebuilt every frame from the current scene state (see
    // gatherRayTracingInstances). Tank's own BLAS per part live on Tank
    // itself since it owns those meshes.
    std::unique_ptr<AccelerationStructure> boxBLAS_;
    std::unique_ptr<AccelerationStructure> shellBLAS_;
    std::vector<std::unique_ptr<AccelerationStructure>> rockBLAS_;  // one inset proxy per rock variant
    std::vector<std::unique_ptr<AccelerationStructure>> treeBarkBLAS_;  // one per treeBarkMeshes_ variant
    std::array<std::vector<std::unique_ptr<AccelerationStructure>>,2> treeReflectionBLAS_;
    std::vector<std::unique_ptr<AccelerationStructure>> treeLeafBLAS_;  // spray proxies, reflections only
    std::vector<std::unique_ptr<AccelerationStructure>> treeLeafShadowBLAS_;  // crown hulls, shadow/AO/GI occlusion
    std::unique_ptr<SceneAccelerationStructure> sceneAS_;
    std::unique_ptr<TreeShadowMap> treeShadowMap_;
    // The light-space matrix each shadow cascade was last actually rendered
    // with. Cascades refresh round-robin (see drawFrame's cascadeUpdates),
    // so the UBO must keep serving a skipped cascade's rendered matrix --
    // sampling a stale layer through this frame's freshly snapped matrix
    // would shift every shadow by the camera's motion since that render.
    std::array<glm::mat4, TreeShadowCascades::kCount> treeShadowRenderedMatrices_{};
    std::unique_ptr<HistoryBuffer> historyBuffer_;
    // Single-channel (R16_SFLOAT) sibling buffer for the independently,
    // fixed-alpha smoothed foliage-transmission factor -- see basic.frag's
    // comment on why that value can't share historyBuffer_'s adaptive blend.
    std::unique_ptr<HistoryBuffer> foliageHistoryBuffer_;
    // Linear HDR scene-color target the main pass resolves into, and the
    // single tonemap pass that maps it down to the swapchain's sRGB image
    // right before the HUD draws on top -- see ResolveTarget/TonemapPass.
    std::unique_ptr<ResolveTarget> hdrTarget_;
    // Resolved UV-space motion-vector buffer -- see shaders/basic.frag and
    // PLAN.md's "Linear HDR and temporal image stability". Consumed by
    // TaaBlendPass's reprojection; F10 also toggles visualizing it directly
    // via TonemapPass for verification.
    std::unique_ptr<ResolveTarget> velocityTarget_;
    std::unique_ptr<TonemapPass> tonemapPass_;
    std::unique_ptr<BloomPass> bloomPass_;
    std::unique_ptr<GroundLightPass> groundLight_;
    bool glowEnabled_ = true;
    bool showVelocityDebug_ = false;
    // Ping-ponged TAA color history -- reuses HistoryBuffer verbatim (its
    // MSAA scratch image goes unused here; see TaaBlendPass's comment for
    // why that's an accepted tradeoff). TaaBlendPass writes this frame's
    // blended result into slot(currentFrame_) and TonemapPass reads it
    // straight from there afterward.
    std::unique_ptr<HistoryBuffer> taaHistory_;
    std::unique_ptr<ParticlePass> particlePass_;
    std::unique_ptr<TaaBlendPass> taaBlendPass_;
    std::unique_ptr<Dlss> dlss_;
    std::unique_ptr<DlssFiles::Download> dlssDownload_;  // once the player has asked about it
    void updateDlssOffer();
    std::unique_ptr<Fsr> fsr_;
    std::unique_ptr<Backdrop> backdrop_;  // until the game itself is drawn
    int dlssMode_ = Dlss::Off, fsrMode_ = Fsr::Off;  // what was chosen; running() is whether it is in use
    uint32_t upscaledFrames_ = 0;
    glm::vec3 upscaledAhead_{0.0f};
    bool dlssFailed_ = false;
    bool taaEnabled_ = true;
    // Both ping-pong slots need one real write before either holds a
    // meaningful "previous frame" -- unlike firstFrame_'s single-frame case.
    uint32_t taaHistoryPrimedFrames_ = 0;

    bool isUnderwater(float x, float z) const;
    // Deeper than a ford (TerrainRuntime::kFordOfHeight): the computer drives round it.
    bool tooDeepToDrive(float x, float z) const;
    // Standing-water surface height wherever (x, z) is wet, empty where dry
    // -- one query over whichever water system this run generated (the
    // TerrainWater surface or the legacy flood field). Drives shell
    // splashes, tank wading drag, and track wash/wake placement.
    std::optional<float> waterLevelAt(float x, float z) const;
    bool allowsScenery(glm::vec2 center, float radius) const;
    // True when (x, z)'s navigation cell is in the same connected component
    // as the accepted spawn -- i.e. actually reachable by driving, not just
    // clear of hazards. Always true when there's no navigation data
    // (`--terrain legacy`), matching allowsScenery's own no-op-when-absent
    // convention.
    bool sameComponentAsSpawn(glm::vec2 xz) const;
    // Rejection-samples one candidate position: clear of both spawns
    // (`minDistanceFromSpawns`), clear of `placed`'s existing points
    // (`minDistanceBetween`), passing `allowsScenery(., allowsSceneryRadius)`,
    // and (when navigation data exists) in the spawns' connected component.
    // Shared by spawnBoxes' initial placement and Application::collectBox's
    // top-up so the two can't drift apart. Always returns a position (the
    // last attempted candidate on failure, matching spawnBoxes' original
    // fallback-to-legacy-terrain behavior) and reports success via `found`.
    glm::vec2 findScenerySpot(std::mt19937& rng, const std::vector<glm::vec2>& placed,
                               float minDistanceFromSpawns, float minDistanceBetween,
                               float allowsSceneryRadius, int maxAttempts, bool* found);
    void spawnBoxes();
    void spawnTrees();
    void spawnRocks();
    // Rock faces and what has fallen from them. Runs after all other scenery,
    // so nothing else moves.
    void buildCrags();
    // The map of rock, damp, sediment and fallen leaves that ground shading and
    // grass share. Needs the trees in place.
    void buildGroundFields();
    void spawnShrubs();
    void plantHedges();
    void buildWall();
    void wallFell(const std::vector<size_t>& pieces);
    void spawnSmallRocks();
    void spawnReeds();
    void spawnLilies();
    void spawnWeeds();
    WeaponEffects::Ground groundAt(glm::vec3 point) const;
    void spawnExplosion(glm::vec3 position, WeaponEffects::Burst burst, WeaponEffects::Charge charge = {},
                        bool onArmour = false);
    AudioEngine::Place heardFrom(glm::vec3 position) const;
    void spawnDynamicLight(glm::vec3 position, glm::vec3 color, float radius, float intensity,
                            float lifetime);
    void spawnWaterSplash(glm::vec3 point);
    void spawnWaterRipple(glm::vec3 position, float initialRadius, float growthRate, float lifetime,
                          float waveAmplitude);
    // The crate where it stands falls apart, away from the tank that hit it.
    void collapseBox(const Box& box, const Tank& tank);
    void updateWakes(float deltaTime);
    // --match only (see the tank-vs-box overlap check in
    // updateProjectilesAndCollisions): grants the collector the power-up
    // the crate was showing (Box::powerUp, see MatchState::collectPowerUp),
    // then relocates this same Box to a fresh valid spot with a freshly
    // rolled power-up instead of destroying it -- "top up as they are
    // collected" (PLAN.md). Free play keeps destroyBox unchanged.
    void collectBox(Box& box, CombatantId collector);
    void updateTrackMarks(float deltaTime);
    // Drives one tank for one frame with AI (see OpponentAI.h and PLAN.md's
    // "Opponent AI"/"Match flow and deterministic replay"): a no-op unless
    // matchEnabled_ && hasOpponent_. Calls self.update() exactly once
    // regardless of phase -- with an AI-decided Tank::Controls while it's
    // selfId's own turn (see AiTurnState for how it sequences driving then
    // aiming/firing within that turn), or a neutral one otherwise so it
    // stays grounded/settled the same way a manually-driven tank always
    // does. Always used for the opponent; also used for the player under
    // --match-preview (see matchPreview_).
    void driveTankWithAI(Tank& self, const Tank& other, CombatantId selfId, float deltaTime);
    static constexpr float kSplashRadius = 4.5f;  // about one hull length
    ArmourHit::Hull hullOf(const Tank& tank) const;
    using Hulls = std::array<std::optional<ArmourHit::Hull>, 2>;  // by CombatantId
    Hulls liveHulls() const;
    // Whether a tank at `from` can see any part of one at `to`.
    bool clearLine(const ArmourHit::Hull& from, const ArmourHit::Hull& to) const;
    void updateSightings(float deltaTime);
    // Where a computer player thinks the other tank is, from its Sighting and its guess.
    ArmourHit::Hull believedTarget(CombatantId selfId) const;
    // Whether a tank can drive straight there without meeting a tree, a rock or deep water.
    bool clearDrive(glm::vec2 from, glm::vec2 to, float clearance) const;
    bool roomAt(glm::vec2 at, float clearance) const;  // for a tank to stand
    void guessWhereTargetWent(const Tank& self, CombatantId selfId);
    void beginChoosing(const Tank& self, CombatantId selfId);
    bool keepChoosing(const Tank& self, CombatantId selfId);  // false once it has chosen
    float spreadFor(CombatantId selfId) const;
    Tank::Controls driveTowards(const Tank& self, AiTurnState& turn, float deltaTime);
    // Stops rolling, then turns to `yaw`. Nothing left to do: no controls.
    static Tank::Controls stopFacing(const Tank& self, float yaw);
    // Plans one part of the shot; true after the last. All in one frame would be a visible hitch.
    static constexpr int kPlanParts = 5;
    bool planShot(const Tank& self, CombatantId selfId);
    // Moves the gun towards the planned shot; true once it is on it.
    // How to work the traverse this frame to bring the turret round to face `at`.
    static float traverseTowards(const Tank& tank, glm::vec2 at, float deltaTime);
    bool aimAt(const Tank& self, const ArmourHit::Hull& target, AiTurnState& turn, float deltaTime, Tank::Controls& controls) const;
    // Resets matchState_, re-places both tanks at their cached spawn poses
    // and gives them a fresh crate layout -- no terrain regeneration needed
    // (see PLAN.md's "Match flow and deterministic replay"). Only reachable
    // once matchState_.isGameOver(), via the N key in mainLoop.
    void restartMatch();
    // Ends this game for another on a new map, by way of the start menu to change settings.
    void playAnother(GameSetup::Menu menu);
    // Player call site is fireProjectile(*tank_, CombatantId::Player);
    // opponent AI calls fireProjectile(*opponentTank_, CombatantId::Opponent).
    // With somewhere to land, it is the mortar that fires.
    static ArmourHit::Hit hitBy(const Projectile& shell, const ArmourHit::Hull& hull, glm::vec3 point, float blastScale, float damageScale);
    void fireProjectile(Tank& firingTank, CombatantId firer, std::optional<glm::vec3> mortarAt = {});
    void spawnGroundScorch(glm::vec3 point, float reach = 1.0f);
    void updateProjectilesAndCollisions(float deltaTime);
    // What a shell's last update() step (previousPosition -> position) ran
    // into first, in updateProjectilesAndCollisions' priority order: a tank
    // hull, a crate, a tree canopy, a rock, deep-enough standing water,
    // then terrain. The one collision test both the live shells and Hard's
    // shot planner (simulateShot) run, so a planned shot can't disagree
    // with how the real one resolves. `trees`/`rocks` are parameters so the
    // planner can pass a pre-filtered corridor instead of the whole map.
    struct ShellImpact {
        enum class Kind { Tank, Box, Tree, Rock, Wall, Water, Terrain } kind;
        glm::vec3 point;
        size_t boxIndex = 0;
        std::optional<WeaponEffects::HitMark> mark = {}; // left on the trunk or boulder
    };
    std::optional<ShellImpact> findShellImpact(const Projectile& shell, const Hulls& hulls, std::span<const TreeInstance> trees,
                                               std::span<const RockInstance> rocks) const;
    // Flies a shell just fired through findShellImpact (no side effects),
    // against these tanks, and reports what it does to each and how far it misses by.
    struct SimulatedShot { float targetDamage = 0.0f, selfDamage = 0.0f, miss = 1e9f; };
    SimulatedShot simulateShot(Projectile shell, const Hulls& hulls, CombatantId shooter,
                               std::span<const TreeInstance> trees, std::span<const RockInstance> rocks) const;
    // Tries aim points on the target's hull with the gun, then the mortar, from a
    // firing position (the pivot, the muzzle's height and its horizontal reach from the
    // pivot -- the real ones, or a hypothetical spot's) and returns the best. A `part` of
    // kPlanParts is one of those; without one, a quick look, for scouting. damage is 0 when
    // nothing lands; the plan is then the nearest miss.
    TacticalPlan planTacticalShot(glm::vec2 pivotXZ, float muzzleY, float muzzleReach, const ArmourHit::Hull& target,
                                  CombatantId selfId, std::optional<int> part) const;
    // Gun sight laser rangefinder (see CombatHud::State::rangeMeters): the
    // first thing a straight ray down the player's bore meets within
    // kLaserMaxRange -- terrain, water, a crate, tree canopy, rock or the
    // opponent's hull (onTarget). Negative distance: no return.
    struct LaserReturn { float distance = -1.0f; bool onTarget = false; };
    LaserReturn laserRange() const;
    // How far along `from` to `to` (0..1) the first crate, tree or rock is; 1 if none.
    float firstSolidAlong(glm::vec3 from, glm::vec3 to) const;
    void buildAccelerationStructures();
    void buildSolidReach();
    void gatherMovingSolids(Pipeline::FrameUBO& ubo) const;
    TankWreck::Hull wreckHull(CombatantId id) const;
    void updateWrecks(float deltaTime);
    // Points camera_ at the tank from behind it, or along its gun, from wherever
    // is clear.
    void followTank(const Tank& tank, bool alongGun, float deltaTime);
    void appendTankRayInstances(CombatantId id,
                                std::vector<AccelerationStructure::Instance>& instances);
    std::vector<AccelerationStructure::Instance> gatherRayTracingInstances();
    void recreateSwapchainDependentResources();
    // The internal-resolution scene targets and the full-resolution TAA
    // history, plus every descriptor that points at them.
    void recreateRenderTargets();
    void chooseUpscaler();
    std::string nextScreenshotPath();
    // Presents one frame of 2D drawing outside the main loop: the terrain menu
    // or the loading screen.
    Credits::About about() const;
    // The first thing seen: the name of the game, who made it and on what terms.
    void showSplash();
    void darkenBackdrop();
    void presentOverlay(const std::function<void()>& draw);
    // Shows what loading is about to do; see LoadingScreen::update.
    void showLoading(LoadingScreen::Stage stage, float fraction, std::string_view detail);
};

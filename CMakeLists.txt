cmake_minimum_required(VERSION 3.21)
project(tanks LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(MSVC)
    # The sources are UTF-8, and windows.h must not define min and max.
    add_compile_options(/utf-8 /bigobj)
    add_compile_definitions(NOMINMAX _USE_MATH_DEFINES _CRT_SECURE_NO_WARNINGS)
    # As on Linux; threads get the same. The Windows default is 1 MB.
    add_link_options(/STACK:8388608)
endif()

option(TANKS_BUILD_GAME "Build the Vulkan game and its renderer/gameplay tests" ON)
find_package(glm CONFIG REQUIRED)
find_package(Threads REQUIRED)

add_library(combat_hud STATIC src/core/CombatHud.cpp src/core/PowerUpIcon.cpp src/core/PauseMenu.cpp src/core/SavedSettings.cpp src/core/SettingsProfile.cpp src/core/MatchScore.cpp src/core/LoadingScreen.cpp src/core/Credits.cpp
    src/core/TerrainMenuScreen.cpp src/render/HudGeometry.cpp
    src/scene/CrateTextureGenerator.cpp)
target_include_directories(combat_hud PUBLIC src)
target_link_libraries(combat_hud PUBLIC glm::glm)
add_executable(hud_preview tools/HudPreview.cpp)
target_link_libraries(hud_preview PRIVATE combat_hud)

add_library(terrain_generation STATIC
    src/scene/HeightmapGenerator.cpp
    src/scene/GroundRelief.cpp
    src/scene/Gullies.cpp
    src/scene/HeightmapFlood.cpp
    src/scene/MacroTerrain.cpp
    src/scene/TerrainRefinement.cpp
    src/scene/HydraulicErosion.cpp
    src/scene/TerrainDrainage.cpp
    src/scene/TerrainShallows.cpp
    src/scene/LakeWater.cpp
    src/scene/ShorelineIndex.cpp
    src/scene/StreamNetwork.cpp
    src/scene/StreamSections.cpp
    src/scene/ChannelCarving.cpp
    src/scene/TerrainWater.cpp
    src/scene/TerrainMaterials.cpp
    src/scene/RockOutcrops.cpp
    src/scene/TerrainPlayability.cpp
    src/scene/TerrainSurface.cpp
    src/scene/TerrainSurround.cpp
    src/scene/TerrainGenerator.cpp
    src/scene/TerrainSelection.cpp
    src/scene/TerrainRuntime.cpp
)
target_include_directories(terrain_generation PUBLIC src)
target_link_libraries(terrain_generation PUBLIC glm::glm Threads::Threads)

add_executable(terrain_probe tools/TerrainProbe.cpp)
target_link_libraries(terrain_probe PRIVATE terrain_generation)
add_executable(shoreline_probe tools/ShorelineProbe.cpp)
target_link_libraries(shoreline_probe PRIVATE terrain_generation)
add_executable(terrain_selection_probe tools/TerrainSelectionProbe.cpp)
target_link_libraries(terrain_selection_probe PRIVATE terrain_generation)

include(CTest)
if(BUILD_TESTING)
    add_executable(projectile_test tests/ProjectileTest.cpp src/scene/CollisionSystem.cpp)
    target_include_directories(projectile_test PRIVATE src)
    target_link_libraries(projectile_test PRIVATE glm::glm)
    add_test(NAME projectile COMMAND projectile_test)
    add_executable(match_state_test tests/MatchStateTest.cpp src/scene/MatchState.cpp)
    target_include_directories(match_state_test PRIVATE src)
    add_test(NAME match_state COMMAND match_state_test)
    add_executable(opponent_ai_test tests/OpponentAITest.cpp src/scene/OpponentAI.cpp)
    target_include_directories(opponent_ai_test PRIVATE src)
    target_link_libraries(opponent_ai_test PRIVATE glm::glm)
    add_test(NAME opponent_ai COMMAND opponent_ai_test)
    add_executable(combat_hud_test tests/CombatHudTest.cpp)
    target_link_libraries(combat_hud_test PRIVATE combat_hud)
    add_test(NAME combat_hud COMMAND combat_hud_test)
    add_executable(saved_settings_test tests/SavedSettingsTest.cpp)
    target_link_libraries(saved_settings_test PRIVATE combat_hud)
    add_test(NAME saved_settings COMMAND saved_settings_test)
    add_executable(settings_profile_test tests/SettingsProfileTest.cpp)
    target_link_libraries(settings_profile_test PRIVATE combat_hud)
    add_test(NAME settings_profile COMMAND settings_profile_test)
    add_executable(loading_screen_test tests/LoadingScreenTest.cpp)
    target_link_libraries(loading_screen_test PRIVATE combat_hud)
    add_test(NAME loading_screen COMMAND loading_screen_test)
    add_executable(terrain_refinement_test tests/TerrainRefinementTest.cpp)
    target_link_libraries(terrain_refinement_test PRIVATE terrain_generation)
    add_test(NAME terrain_refinement COMMAND terrain_refinement_test)
    add_executable(ground_relief_test tests/GroundReliefTest.cpp)
    target_link_libraries(ground_relief_test PRIVATE terrain_generation)
    add_test(NAME ground_relief COMMAND ground_relief_test)
    add_executable(terrain_surface_test tests/TerrainSurfaceTest.cpp)
    target_link_libraries(terrain_surface_test PRIVATE terrain_generation)
    add_test(NAME terrain_surface COMMAND terrain_surface_test)
    add_executable(macro_terrain_test tests/MacroTerrainTest.cpp)
    target_link_libraries(macro_terrain_test PRIVATE terrain_generation)
    add_test(NAME macro_terrain COMMAND macro_terrain_test)
    add_executable(hydraulic_erosion_test tests/HydraulicErosionTest.cpp)
    target_link_libraries(hydraulic_erosion_test PRIVATE terrain_generation)
    add_test(NAME hydraulic_erosion COMMAND hydraulic_erosion_test)
    add_executable(terrain_drainage_test tests/TerrainDrainageTest.cpp)
    target_link_libraries(terrain_drainage_test PRIVATE terrain_generation)
    add_test(NAME terrain_drainage COMMAND terrain_drainage_test)
    add_executable(terrain_shallows_test tests/TerrainShallowsTest.cpp)
    target_link_libraries(terrain_shallows_test PRIVATE terrain_generation)
    add_test(NAME terrain_shallows COMMAND terrain_shallows_test)
    add_executable(lake_water_test tests/LakeWaterTest.cpp)
    target_link_libraries(lake_water_test PRIVATE terrain_generation)
    add_test(NAME lake_water COMMAND lake_water_test)
    add_executable(stream_network_test tests/StreamNetworkTest.cpp)
    target_link_libraries(stream_network_test PRIVATE terrain_generation)
    add_test(NAME stream_network COMMAND stream_network_test)
    add_executable(stream_sections_test tests/StreamSectionsTest.cpp)
    target_link_libraries(stream_sections_test PRIVATE terrain_generation)
    add_test(NAME stream_sections COMMAND stream_sections_test)
    add_executable(channel_carving_test tests/ChannelCarvingTest.cpp)
    target_link_libraries(channel_carving_test PRIVATE terrain_generation)
    add_test(NAME channel_carving COMMAND channel_carving_test)
    add_executable(terrain_materials_test tests/TerrainMaterialsTest.cpp)
    target_link_libraries(terrain_materials_test PRIVATE terrain_generation)
    add_test(NAME terrain_materials COMMAND terrain_materials_test)
    add_executable(terrain_water_test tests/TerrainWaterTest.cpp)
    target_link_libraries(terrain_water_test PRIVATE terrain_generation)
    add_test(NAME terrain_water COMMAND terrain_water_test)
    add_executable(river_test tests/RiverTest.cpp)
    target_link_libraries(river_test PRIVATE terrain_generation)
    foreach(part course-valley course-hills course-ridges course-plain basin gullies valley hills ridges plain)
        add_test(NAME river_${part} COMMAND river_test ${part})
    endforeach()
    add_executable(shoreline_index_test tests/ShorelineIndexTest.cpp)
    target_link_libraries(shoreline_index_test PRIVATE terrain_generation)
    add_test(NAME shoreline_index COMMAND shoreline_index_test)
    add_executable(terrain_playability_test tests/TerrainPlayabilityTest.cpp)
    target_link_libraries(terrain_playability_test PRIVATE terrain_generation)
    add_test(NAME terrain_playability COMMAND terrain_playability_test)
    add_executable(terrain_selection_test tests/TerrainSelectionTest.cpp)
    target_link_libraries(terrain_selection_test PRIVATE terrain_generation)
    add_test(NAME terrain_selection COMMAND terrain_selection_test)
    add_executable(heightmap_flood_test tests/HeightmapFloodTest.cpp)
    target_link_libraries(heightmap_flood_test PRIVATE terrain_generation)
    add_test(NAME heightmap_flood COMMAND heightmap_flood_test)
    add_executable(terrain_runtime_test tests/TerrainRuntimeTest.cpp)
    target_link_libraries(terrain_runtime_test PRIVATE terrain_generation)
    add_test(NAME terrain_runtime COMMAND terrain_runtime_test)
    add_executable(terrain_surround_test tests/TerrainSurroundTest.cpp)
    target_link_libraries(terrain_surround_test PRIVATE terrain_generation)
    foreach(half 0 1)
        add_test(NAME terrain_surround_${half} COMMAND terrain_surround_test ${half})
    endforeach()
    add_executable(grass_tiles_test tests/GrassTilesTest.cpp)
    target_include_directories(grass_tiles_test PRIVATE src)
    target_link_libraries(grass_tiles_test PRIVATE glm::glm)
    add_test(NAME grass_tiles COMMAND grass_tiles_test)
    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_FOUND AND NOT WIN32)  # the tool reads /proc
        # The logic only; the check itself needs a quiet GPU and an unlocked screen.
        add_test(NAME performance_check COMMAND Python3::Interpreter ${CMAKE_SOURCE_DIR}/tests/performance_check_test.py)
    endif()
endif()

if(NOT TANKS_BUILD_GAME)
    return()
endif()

find_package(Vulkan 1.3 REQUIRED)
find_package(glfw3 CONFIG REQUIRED)
find_package(assimp CONFIG REQUIRED)
find_package(Stb REQUIRED)
# Header-only, like Stb; no imported target to link.
find_path(MINIAUDIO_INCLUDE_DIR "miniaudio.h" REQUIRED)

# Fetches and checks NVIDIA's files for DLSS, when a player asks for them.
add_library(dlss_files STATIC src/io/DlssFiles.cpp)
target_include_directories(dlss_files PUBLIC src PRIVATE ${Stb_INCLUDE_DIR})
target_link_libraries(dlss_files PUBLIC combat_hud Threads::Threads)
if(WIN32)
    target_link_libraries(dlss_files PUBLIC winhttp wintrust crypt32)
endif()

add_executable(audio_probe tools/AudioProbe.cpp src/audio/AudioEngine.cpp)
target_include_directories(audio_probe PRIVATE src ${MINIAUDIO_INCLUDE_DIR})
target_link_libraries(audio_probe PRIVATE Threads::Threads ${CMAKE_DL_LIBS})

# Rebuilds assets/ground from source pictures; not needed to build or run the game.
add_executable(prepare_ground_textures EXCLUDE_FROM_ALL
    tools/PrepareGroundTextures.cpp src/scene/GroundMaterials.cpp)
target_include_directories(prepare_ground_textures PRIVATE src ${Stb_INCLUDE_DIR})
target_link_libraries(prepare_ground_textures PRIVATE glm::glm Threads::Threads)

add_executable(tanks
    src/main.cpp
    src/audio/AudioEngine.cpp
    src/core/Application.cpp
    src/core/TerrainMenu.cpp
    src/core/OpponentTurn.cpp
    src/render/VulkanContext.cpp
    src/render/Swapchain.cpp
    src/render/CommandContext.cpp
    src/render/Buffer.cpp
    src/render/Mesh.cpp
    src/render/PlantGeometry.cpp
    src/render/RockGeometry.cpp
    src/render/CragGeometry.cpp
    src/render/Countryside.cpp src/render/Buildings.cpp src/render/Hedgerows.cpp
    src/render/StoneWall.cpp
    src/render/VoxelSurface.cpp
    src/scene/PowerUpShape.cpp
    src/render/Pipeline.cpp
    src/render/GrassField.cpp
    src/render/HudRenderer.cpp
    src/render/ResolveTarget.cpp
    src/render/ParticlePass.cpp
    src/render/TonemapPass.cpp
    src/render/BloomPass.cpp
    src/render/GroundLightPass.cpp
    src/render/TaaBlendPass.cpp
    src/render/Dlss.cpp
    src/render/Streamline.cpp
    src/render/Fsr.cpp
    src/render/Backdrop.cpp
    src/render/Texture.cpp
    src/render/SingleTimeCommands.cpp
    src/render/AccelerationStructure.cpp
    src/render/RayTracingFunctions.cpp
    src/render/SceneAccelerationStructure.cpp
    src/render/TreeShadowMap.cpp
    src/render/HistoryBuffer.cpp
    src/render/ScreenshotWriter.cpp
    src/scene/Camera.cpp
    src/scene/InputManager.cpp
    src/scene/Gamepad.cpp
    src/scene/GamepadDevice.cpp
    src/scene/ControllerMotors.cpp
    src/scene/GroundMaterials.cpp
    src/scene/TrackTextureGenerator.cpp
    src/scene/WaterGenerator.cpp
    src/scene/WeaponEffects.cpp
    src/scene/ChaseCamera.cpp
    src/scene/SolidReach.cpp
    src/scene/BoundaryGenerator.cpp
    src/scene/BoundaryTextureGenerator.cpp
    src/scene/CloudTextureGenerator.cpp
    src/scene/BarkTextureGenerator.cpp
    src/scene/TreeGenerator.cpp
    src/scene/LeafTextureGenerator.cpp
    src/scene/CamoTextureGenerator.cpp
    src/scene/MetalTextureGenerator.cpp
    src/scene/TankWearMaps.cpp
    src/scene/Terrain.cpp
    src/scene/Tank.cpp
    src/scene/RunningGear.cpp
    src/scene/CollisionSystem.cpp
    src/scene/MatchState.cpp
    src/scene/OpponentAI.cpp
    src/io/ModelLoader.cpp
    src/io/GameFiles.cpp
)
if(MSVC)
    target_sources(tanks PRIVATE src/tanks.manifest)
    # No console window behind the game, except in Debug builds.
    target_link_options(tanks PRIVATE
        $<$<NOT:$<CONFIG:Debug>>:/SUBSYSTEM:WINDOWS> $<$<NOT:$<CONFIG:Debug>>:/ENTRY:mainCRTStartup>)
endif()

target_compile_definitions(tanks PRIVATE
    GLM_FORCE_DEPTH_ZERO_TO_ONE
    GLM_FORCE_RADIANS
    ASSET_ROOT="${CMAKE_SOURCE_DIR}"
)

target_include_directories(tanks PRIVATE ${Stb_INCLUDE_DIR} ${MINIAUDIO_INCLUDE_DIR})

target_link_libraries(tanks PRIVATE
    Vulkan::Vulkan
    glfw
    glm::glm
    assimp::assimp
    Threads::Threads
    terrain_generation
    combat_hud
    dlss_files
    # miniaudio dlopens the platform audio backend (ALSA/PulseAudio) at
    # runtime rather than linking it.
    ${CMAKE_DL_LIBS}
)

if(WIN32)
    target_sources(tanks PRIVATE tools/icon/tanks.rc)
    set_source_files_properties(tools/icon/tanks.rc PROPERTIES
        INCLUDE_DIRECTORIES "${CMAKE_SOURCE_DIR}/tools/icon"
        OBJECT_DEPENDS "${CMAKE_SOURCE_DIR}/tools/icon/tanks.ico")
endif()

# Only what describes NVIDIA's libraries. Nothing links to them: see src/render/Streamline.h.
target_include_directories(tanks SYSTEM PRIVATE third_party/streamline)
if(WIN32)
    add_executable(dlss_probe tools/DlssProbe.cpp src/render/Streamline.cpp src/io/GameFiles.cpp)
    target_compile_definitions(dlss_probe PRIVATE ASSET_ROOT="${CMAKE_SOURCE_DIR}")
    target_include_directories(dlss_probe SYSTEM PRIVATE third_party/streamline)
    target_link_libraries(dlss_probe PRIVATE dlss_files Vulkan::Vulkan)
endif()
include(cmake/CompileShaders.cmake)
compile_shaders(tanks basic.vert basic.frag grass.vert tree_shadow.vert foliage_depth.vert foliage_depth.frag leaf_cutout.frag hud.vert hud.frag tonemap.vert tonemap.frag bloom.frag ground_light.frag taa_blend.frag particle.vert particle.frag rain.vert rain.frag)

# For --measure's report. Taken when CMake runs, so only sure to be right in a fresh build.
execute_process(COMMAND git describe --tags --always WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
                OUTPUT_VARIABLE TANKS_REVISION OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(NOT TANKS_REVISION)
    set(TANKS_REVISION unknown)
endif()
set_source_files_properties(src/core/Application.cpp PROPERTIES COMPILE_DEFINITIONS "TANKS_REVISION=\"${TANKS_REVISION}\"")

# "cpack" in the build folder makes a zip that runs from wherever it is unpacked.
install(TARGETS tanks RUNTIME DESTINATION .)
install(DIRECTORY shaders/ DESTINATION shaders FILES_MATCHING PATTERN "*.spv")
install(DIRECTORY assets/ DESTINATION assets)
install(FILES LICENSE.md DESTINATION .)
install(FILES third_party/fsr3/LICENSE.txt DESTINATION licenses RENAME amd-fsr.txt)
install(FILES third_party/streamline/license.txt DESTINATION licenses RENAME nvidia-streamline-headers.txt)
# The libraries built into the program ask for their licences to go with it.
foreach(LIBRARY assimp glfw3 glm jhasse-poly2tri kubazip miniaudio minizip polyclipping pugixml rapidjson stb utfcpp zlib)
    install(FILES "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/share/${LIBRARY}/copyright"
        DESTINATION licenses RENAME "${LIBRARY}.txt" OPTIONAL)
endforeach()
# All of them in one file, which the credits page opens, and what the installer asks people to read.
install(CODE "execute_process(COMMAND \"${CMAKE_COMMAND}\" \"-DGAME=\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}\" \"-DSOURCE=${CMAKE_SOURCE_DIR}\"
    -P \"${CMAKE_SOURCE_DIR}/cmake/Licences.cmake\" COMMAND_ERROR_IS_FATAL ANY)")
set(CPACK_GENERATOR ZIP)
set(CPACK_PACKAGE_FILE_NAME "tanks-${CMAKE_SYSTEM_NAME}")
include(CPack)

if(BUILD_TESTING)
    add_executable(dlss_files_test tests/DlssFilesTest.cpp)
    target_link_libraries(dlss_files_test PRIVATE dlss_files)
    add_test(NAME dlss_files COMMAND dlss_files_test)
    if(NOT WIN32)
        # In place of NVIDIA's library, to run the game's side of DLSS on any card. See its first lines.
        set(STAND_IN_SHADER "${CMAKE_BINARY_DIR}/stand_in/stand_in_upscale.comp.inc")
        file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/stand_in")
        add_custom_command(OUTPUT ${STAND_IN_SHADER}
            COMMAND ${GLSLC_EXECUTABLE} --target-env=vulkan1.3 -mfmt=c ${CMAKE_SOURCE_DIR}/tests/stand_in_upscale.comp -o ${STAND_IN_SHADER}
            DEPENDS tests/stand_in_upscale.comp VERBATIM)
        add_library(streamline_stand_in MODULE tests/StreamlineStandIn.cpp ${STAND_IN_SHADER})
        target_include_directories(streamline_stand_in SYSTEM PRIVATE third_party/streamline "${CMAKE_BINARY_DIR}/stand_in")
        target_link_libraries(streamline_stand_in PRIVATE Vulkan::Vulkan ${CMAKE_DL_LIBS})
    endif()
    add_executable(ground_material_test tests/GroundMaterialTest.cpp src/scene/GroundMaterials.cpp)
    target_compile_definitions(ground_material_test PRIVATE ASSET_ROOT="${CMAKE_SOURCE_DIR}")
    target_include_directories(ground_material_test PRIVATE src ${Stb_INCLUDE_DIR})
    target_link_libraries(ground_material_test PRIVATE glm::glm Threads::Threads)
    add_test(NAME ground_material COMMAND ground_material_test)
    add_executable(weather_test tests/WeatherTest.cpp)
    target_include_directories(weather_test PRIVATE src)
    target_link_libraries(weather_test PRIVATE glm::glm)
    add_test(NAME weather COMMAND weather_test)
    add_executable(tree_shadow_cascades_test tests/TreeShadowCascadesTest.cpp)
    target_include_directories(tree_shadow_cascades_test PRIVATE src)
    target_link_libraries(tree_shadow_cascades_test PRIVATE glm::glm)
    add_test(NAME tree_shadow_cascades COMMAND tree_shadow_cascades_test)
    add_executable(foliage_lod_test tests/FoliageLodTest.cpp)
    target_include_directories(foliage_lod_test PRIVATE src)
    target_link_libraries(foliage_lod_test PRIVATE glm::glm)
    add_test(NAME foliage_lod COMMAND foliage_lod_test)
    add_executable(tree_mesh_test tests/TreeMeshTest.cpp src/render/Mesh.cpp
        src/render/VoxelSurface.cpp src/render/Buffer.cpp src/render/SingleTimeCommands.cpp
        src/scene/TreeGenerator.cpp)
    target_include_directories(tree_mesh_test PRIVATE src)
    target_link_libraries(tree_mesh_test PRIVATE glm::glm Vulkan::Vulkan glfw Threads::Threads)
    add_test(NAME tree_mesh COMMAND tree_mesh_test)
    add_executable(plant_geometry_test tests/PlantGeometryTest.cpp src/render/PlantGeometry.cpp
        src/render/Mesh.cpp src/render/VoxelSurface.cpp src/render/Buffer.cpp
        src/render/SingleTimeCommands.cpp src/scene/TreeGenerator.cpp)
    target_include_directories(plant_geometry_test PRIVATE src)
    target_link_libraries(plant_geometry_test PRIVATE glm::glm Vulkan::Vulkan glfw)
    add_test(NAME plant_geometry COMMAND plant_geometry_test)
    add_executable(surface_texture_test tests/SurfaceTextureTest.cpp src/scene/CrateTextureGenerator.cpp
        src/scene/BarkTextureGenerator.cpp src/scene/TankWearMaps.cpp)
    target_include_directories(surface_texture_test PRIVATE src)
    target_link_libraries(surface_texture_test PRIVATE glm::glm)
    add_test(NAME surface_texture COMMAND surface_texture_test)
    add_executable(rock_geometry_test tests/RockGeometryTest.cpp src/render/RockGeometry.cpp
        src/render/Mesh.cpp src/render/VoxelSurface.cpp src/render/Buffer.cpp
        src/render/SingleTimeCommands.cpp src/scene/TreeGenerator.cpp)
    target_include_directories(rock_geometry_test PRIVATE src)
    target_link_libraries(rock_geometry_test PRIVATE glm::glm Vulkan::Vulkan glfw)
    add_test(NAME rock_geometry COMMAND rock_geometry_test)
    add_executable(crag_geometry_test tests/CragGeometryTest.cpp src/render/CragGeometry.cpp
        src/render/Mesh.cpp src/render/VoxelSurface.cpp src/render/Buffer.cpp
        src/render/SingleTimeCommands.cpp src/scene/TreeGenerator.cpp)
    target_include_directories(crag_geometry_test PRIVATE src)
    target_link_libraries(crag_geometry_test PRIVATE glm::glm Vulkan::Vulkan glfw)
    add_test(NAME crag_geometry COMMAND crag_geometry_test)
    add_executable(countryside_test tests/CountrysideTest.cpp src/render/Countryside.cpp src/render/Buildings.cpp
        src/render/Mesh.cpp src/render/VoxelSurface.cpp src/render/Buffer.cpp
        src/render/SingleTimeCommands.cpp src/scene/TreeGenerator.cpp)
    target_compile_definitions(countryside_test PRIVATE SHADER_ROOT="${CMAKE_SOURCE_DIR}/shaders")
    target_include_directories(countryside_test PRIVATE src)
    target_link_libraries(countryside_test PRIVATE terrain_generation Vulkan::Vulkan glfw)
    add_test(NAME countryside COMMAND countryside_test)
    add_executable(hedgerow_test tests/HedgerowTest.cpp src/render/Countryside.cpp src/render/Buildings.cpp
        src/render/Hedgerows.cpp
        src/render/Mesh.cpp src/render/VoxelSurface.cpp src/render/Buffer.cpp
        src/render/SingleTimeCommands.cpp src/scene/TreeGenerator.cpp)
    target_include_directories(hedgerow_test PRIVATE src)
    target_link_libraries(hedgerow_test PRIVATE terrain_generation Vulkan::Vulkan glfw)
    add_test(NAME hedgerow COMMAND hedgerow_test)
    add_executable(stone_wall_test tests/StoneWallTest.cpp src/render/Countryside.cpp src/render/Buildings.cpp
        src/render/StoneWall.cpp src/scene/CollisionSystem.cpp
        src/render/Mesh.cpp src/render/VoxelSurface.cpp src/render/Buffer.cpp
        src/render/SingleTimeCommands.cpp src/scene/TreeGenerator.cpp)
    target_include_directories(stone_wall_test PRIVATE src)
    target_link_libraries(stone_wall_test PRIVATE terrain_generation Vulkan::Vulkan glfw)
    add_test(NAME stone_wall COMMAND stone_wall_test)
    add_executable(terrain_scenery_test tests/TerrainSceneryTest.cpp src/render/Mesh.cpp
        src/render/VoxelSurface.cpp src/render/Buffer.cpp src/render/SingleTimeCommands.cpp
        src/scene/TreeGenerator.cpp)
    target_link_libraries(terrain_scenery_test PRIVATE terrain_generation Vulkan::Vulkan glfw)
    add_test(NAME terrain_scenery COMMAND terrain_scenery_test)
    add_executable(tree_generator_test tests/TreeGeneratorTest.cpp src/scene/TreeGenerator.cpp)
    target_include_directories(tree_generator_test PRIVATE src)
    target_link_libraries(tree_generator_test PRIVATE glm::glm)
    add_test(NAME tree_generator COMMAND tree_generator_test)
    add_executable(voxel_surface_test tests/VoxelSurfaceTest.cpp src/render/VoxelSurface.cpp
        src/scene/PowerUpShape.cpp src/scene/CrateTextureGenerator.cpp)
    target_include_directories(voxel_surface_test PRIVATE src)
    target_link_libraries(voxel_surface_test PRIVATE glm::glm Vulkan::Vulkan)
    add_test(NAME voxel_surface COMMAND voxel_surface_test)
    add_executable(frame_profiler_test tests/FrameProfilerTest.cpp)
    target_include_directories(frame_profiler_test PRIVATE src)
    add_test(NAME frame_profiler COMMAND frame_profiler_test)
    add_executable(tank_surface_test tests/TankSurfaceTest.cpp)
    target_include_directories(tank_surface_test PRIVATE src)
    target_link_libraries(tank_surface_test PRIVATE glm::glm Vulkan::Vulkan)
    add_test(NAME tank_surface COMMAND tank_surface_test)
    add_executable(tank_model_test tests/TankModelTest.cpp src/io/ModelLoader.cpp)
    target_include_directories(tank_model_test PRIVATE src)
    target_compile_definitions(tank_model_test PRIVATE ASSET_ROOT="${CMAKE_SOURCE_DIR}")
    target_link_libraries(tank_model_test PRIVATE glm::glm Vulkan::Vulkan assimp::assimp)
    add_test(NAME tank_model COMMAND tank_model_test)
    add_executable(running_gear_test tests/RunningGearTest.cpp src/scene/RunningGear.cpp src/io/ModelLoader.cpp)
    target_include_directories(running_gear_test PRIVATE src)
    target_compile_definitions(running_gear_test PRIVATE ASSET_ROOT="${CMAKE_SOURCE_DIR}")
    target_link_libraries(running_gear_test PRIVATE glm::glm Vulkan::Vulkan assimp::assimp)
    add_test(NAME running_gear COMMAND running_gear_test)
    add_executable(chase_camera_test tests/ChaseCameraTest.cpp src/scene/ChaseCamera.cpp)
    target_include_directories(chase_camera_test PRIVATE src)
    target_link_libraries(chase_camera_test PRIVATE glm::glm)
    add_test(NAME chase_camera COMMAND chase_camera_test)
    add_executable(audio_engine_test tests/AudioEngineTest.cpp src/audio/AudioEngine.cpp)
    target_include_directories(audio_engine_test PRIVATE src ${MINIAUDIO_INCLUDE_DIR})
    target_link_libraries(audio_engine_test PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
    add_test(NAME audio_engine COMMAND audio_engine_test)
    add_executable(hand_over_test tests/HandOverTest.cpp)
    target_include_directories(hand_over_test PRIVATE src)
    add_test(NAME hand_over COMMAND hand_over_test)
    add_executable(armour_hit_test tests/ArmourHitTest.cpp)
    target_include_directories(armour_hit_test PRIVATE src)
    target_link_libraries(armour_hit_test PRIVATE glm::glm)
    add_test(NAME armour_hit COMMAND armour_hit_test)
    add_executable(tank_dirt_test tests/TankDirtTest.cpp)
    target_include_directories(tank_dirt_test PRIVATE src)
    target_link_libraries(tank_dirt_test PRIVATE glm::glm)
    add_test(NAME tank_dirt COMMAND tank_dirt_test)
    add_executable(sighting_test tests/SightingTest.cpp)
    target_include_directories(sighting_test PRIVATE src)
    target_link_libraries(sighting_test PRIVATE glm::glm)
    add_test(NAME sighting COMMAND sighting_test)
    add_executable(gamepad_test tests/GamepadTest.cpp src/scene/Gamepad.cpp src/scene/ControllerMotors.cpp)
    target_include_directories(gamepad_test PRIVATE src)
    target_link_libraries(gamepad_test PRIVATE glm::glm)
    add_test(NAME gamepad COMMAND gamepad_test)

    add_executable(game_files_test tests/GameFilesTest.cpp src/io/GameFiles.cpp)
    target_include_directories(game_files_test PRIVATE src)
    target_compile_definitions(game_files_test PRIVATE ASSET_ROOT="${CMAKE_SOURCE_DIR}")
    add_test(NAME game_files COMMAND game_files_test)
    add_executable(solid_reach_test tests/SolidReachTest.cpp src/scene/SolidReach.cpp)
    target_include_directories(solid_reach_test PRIVATE src)
    target_link_libraries(solid_reach_test PRIVATE glm::glm)
    add_test(NAME solid_reach COMMAND solid_reach_test)
    add_executable(weapon_effects_test tests/WeaponEffectsTest.cpp src/scene/WeaponEffects.cpp)
    target_include_directories(weapon_effects_test PRIVATE src)
    target_link_libraries(weapon_effects_test PRIVATE glm::glm)
    add_test(NAME weapon_effects COMMAND weapon_effects_test)
endif()

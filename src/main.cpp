#include <algorithm>
#include <random>
#include <memory>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <charconv>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>

#ifdef _WIN32
#include <windows.h>  // before GLFW, which would define APIENTRY itself
#endif

#include "core/Application.h"
#include "core/SavedSettings.h"
#include "io/GameFiles.h"

namespace {

// --screenshot <path> [--screenshot-frame <n>]: save a PNG of the rendered
// frame and exit, instead of running interactively -- see
// Application::ScreenshotRequest for why this reads GPU memory directly
// rather than going through any OS/window-manager screenshot tool. Meant
// for scripted/agent-driven verification of rendering changes on any
// system that can run the app at all.
std::optional<Application::ScreenshotRequest> parseScreenshotRequest(int argc, char** argv) {
    std::optional<Application::ScreenshotRequest> request;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--screenshot") == 0 && i + 1 < argc) {
            Application::ScreenshotRequest r;
            r.path = argv[++i];
            request = r;
        } else if (std::strcmp(argv[i], "--screenshot-frame") == 0 && i + 1 < argc && request) {
            request->atFrame = static_cast<uint32_t>(std::atoi(argv[++i]));
        }
    }
    return request;
}

}  // namespace

int main(int argc, char** argv) {
    try {
        bool profile = false;
        std::optional<int> treeShadowMode, rayQuality, bouncedLight, dlss, fsr;
        std::optional<float> renderScale;
        bool shadowPreview = false, freezeWind = false, drivePreview = false;
        std::optional<TankDirt> tankDirt;
        std::optional<Application::TreeLodMode> treeLodMode;
        bool treeLodBenchmark = false, measure = false;
        std::optional<uint32_t> seed;
        std::string view;
        bool originalTankModel = false;
        bool animateTracks = true;
        bool weaponPreview = false;
        bool matchEnabled = false;
        bool twoPlayer = false;
        bool matchPreview = false;
        int matchTrial = 0;
        std::optional<OpponentAI::Difficulty> playerDifficulty;
        OpponentAI::Difficulty aiDifficulty = OpponentAI::kMedium;
        // The advanced (drained-valley) generator is the game default; the
        // original quick heightmap remains available as --terrain legacy.
        bool valleyTerrain = true;
        // Shown by default so simply running the built game is enough to
        // play it (pick Freeroam or 1v1 Match from the MATCH MODE menu
        // section) -- forced off below for any invocation that is clearly
        // scripted/automated, since the menu blocks on real mouse/keyboard
        // input via its own glfwPollEvents loop and would hang forever
        // otherwise. --no-menu is an explicit escape hatch; --menu is kept
        // (now redundant, but harmless) for anyone already typing it.
        bool showTerrainMenu = true;
        bool noMenu = false;
        std::optional<bool> fullScreen;
        std::optional<MacroTerrain::Landform> landform;
        Weather::Kind weather = Weather::Clear;
        uint32_t terrainAttempts = 1;
        std::optional<int> terrainResolution;
        std::optional<int> refinementPasses;
        for (int i = 1; i < argc; ++i) {
            if (std::strcmp(argv[i], "--tree-lod-benchmark") == 0) treeLodBenchmark = true;
            if (std::strcmp(argv[i], "--measure") == 0) measure = true;
            if (std::strcmp(argv[i], "--tree-lod") == 0) {
                if (++i >= argc) throw std::runtime_error("--tree-lod requires reduced, previous, far, hidden, or full");
                if (std::strcmp(argv[i], "reduced") == 0) treeLodMode = Application::TreeLodMode::Reduced;
                else if (std::strcmp(argv[i], "previous") == 0) treeLodMode = Application::TreeLodMode::Previous;
                else if (std::strcmp(argv[i], "far") == 0) treeLodMode = Application::TreeLodMode::Far;
                else if (std::strcmp(argv[i], "hidden") == 0) treeLodMode = Application::TreeLodMode::Hidden;
                else if (std::strcmp(argv[i], "full") == 0) treeLodMode = Application::TreeLodMode::Full;
                else throw std::runtime_error("--tree-lod requires reduced, previous, far, hidden, or full");
            }
            if (std::strcmp(argv[i], "--shadow-preview") == 0) shadowPreview = true;
            if (std::strcmp(argv[i], "--freeze-wind") == 0) freezeWind = true;
            if (std::strcmp(argv[i], "--tank-dirt") == 0) {
                TankDirt& d = tankDirt.emplace();
                auto share = [](float v) { return v >= 0.0f && v <= 1.0f; };
                if (++i >= argc || std::sscanf(argv[i], "%f,%f,%f", &d.mud, &d.dust, &d.wet) != 3 || !share(d.mud) || !share(d.dust) || !share(d.wet))
                    throw std::runtime_error("--tank-dirt requires mud,dust,wet, each from 0 to 1");
            }
            if (std::strcmp(argv[i], "--drive-preview") == 0) drivePreview = true;
            if (std::strcmp(argv[i], "--tree-shadows") == 0) {
                if (++i >= argc) throw std::runtime_error("--tree-shadows requires maps or rays");
                // "soft" is the pre-2026-09-20 name for the PCSS maps and is
                // still accepted so existing benchmark commands keep working.
                if (std::strcmp(argv[i], "maps") == 0 || std::strcmp(argv[i], "soft") == 0) treeShadowMode = 1;
                else if (std::strcmp(argv[i], "rays") == 0) treeShadowMode = 0;
                else throw std::runtime_error("--tree-shadows requires maps or rays");
            }
            if (std::strcmp(argv[i], "--ray-quality") == 0) {
                if (++i >= argc) throw std::runtime_error("--ray-quality requires low, medium or high");
                if (std::strcmp(argv[i], "low") == 0) rayQuality = 0;
                else if (std::strcmp(argv[i], "medium") == 0) rayQuality = 1;
                else if (std::strcmp(argv[i], "high") == 0) rayQuality = 2;
                else throw std::runtime_error("--ray-quality requires low, medium or high");
            }
            if (std::strcmp(argv[i], "--render-scale") == 0) {
                char* end = nullptr;
                if (++i < argc) renderScale = std::strtof(argv[i], &end);
                if (i >= argc || end == argv[i] || *end != '\0' || !(*renderScale >= 0.25f && *renderScale <= 1.0f))
                    throw std::runtime_error("--render-scale requires a fraction from 0.25 to 1");
            }
            if (std::strcmp(argv[i], "--dlss") == 0) {
                constexpr const char* kModes[] = {"off", "auto", "quality", "balanced", "performance", "ultra-performance", "dlaa"};
                const char* wanted = ++i < argc ? argv[i] : "";
                for (int mode = 0; mode < Dlss::ModeCount; ++mode) if (std::strcmp(wanted, kModes[mode]) == 0) dlss = mode;
                if (!dlss) throw std::runtime_error("--dlss requires off, auto, quality, balanced, performance, ultra-performance or dlaa");
                continue;
            }
            if (std::strcmp(argv[i], "--fsr") == 0) {
                constexpr const char* kModes[] = {"off", "quality", "balanced", "performance", "ultra-performance", "native"};
                const char* wanted = ++i < argc ? argv[i] : "";
                for (int mode = 0; mode < Fsr::ModeCount; ++mode) if (std::strcmp(wanted, kModes[mode]) == 0) fsr = mode;
                if (!fsr) throw std::runtime_error("--fsr requires off, quality, balanced, performance, ultra-performance or native");
                continue;
            }
            // Turns round one thing FSR is told, for finding faults.
            if (std::strcmp(argv[i], "--fsr-try") == 0) {
                const std::string what = ++i < argc ? argv[i] : "";
                if (what == "jitter-x") Fsr::trial.jitterSign.x = -1.0f;
                else if (what == "jitter-y") Fsr::trial.jitterSign.y = -1.0f;
                else if (what == "motion-x") Fsr::trial.motionSign.x = -1.0f;
                else if (what == "motion-y") Fsr::trial.motionSign.y = -1.0f;
                else throw std::runtime_error("--fsr-try requires jitter-x, jitter-y, motion-x or motion-y");
                continue;
            }
            // For finding out, on a card that can, which way round DLSS wants what it is told.
            if (std::strcmp(argv[i], "--dlss-try") == 0) {
                const std::string what = ++i < argc ? argv[i] : "";
                if (what == "jitter-x") Dlss::trial.jitterSign.x = -1.0f;
                else if (what == "jitter-y") Dlss::trial.jitterSign.y = -1.0f;
                else if (what == "motion-x") Dlss::trial.motionSign.x = -1.0f;
                else if (what == "motion-y") Dlss::trial.motionSign.y = -1.0f;
                else if (what == "fixed-exposure") Dlss::trial.fixedExposure = true;
                else if (what == "plain-textures") Dlss::trial.textureBias = 0.0f;
                else throw std::runtime_error("--dlss-try requires jitter-x, jitter-y, motion-x, motion-y, fixed-exposure or plain-textures");
                continue;
            }
            if (std::strcmp(argv[i], "--menu") == 0) showTerrainMenu = true;
            if (std::strcmp(argv[i], "--no-menu") == 0) noMenu = true;
            if (std::strcmp(argv[i], "--fullscreen") == 0) fullScreen = true;
            if (std::strcmp(argv[i], "--windowed") == 0) fullScreen = false;
            if (std::strcmp(argv[i], "--profile") == 0) profile = true;
            if (std::strcmp(argv[i], "--gi") == 0) bouncedLight = 1;
            if (std::strcmp(argv[i], "--gi-full") == 0) bouncedLight = 2;
            if (std::strcmp(argv[i], "--static-tracks") == 0) animateTracks = false;
            if (std::strcmp(argv[i], "--weapon-preview") == 0) weaponPreview = true;
            if (std::strcmp(argv[i], "--match") == 0) matchEnabled = true;
            if (std::strcmp(argv[i], "--two-player") == 0) twoPlayer = matchEnabled = true;
            // Deterministic full-match check, in the style of
            // --weapon-preview/--drive-preview: both tanks are AI-driven
            // with a fixed timestep. Inherently needs the rules engine.
            if (std::strcmp(argv[i], "--match-preview") == 0) { matchPreview = true; matchEnabled = true; }
            // Plays this many matches between two computer players without drawing most of
            // it, and prints each result: how the difficulty levels are balanced.
            if (std::strcmp(argv[i], "--match-trial") == 0) {
                matchTrial = ++i < argc ? std::atoi(argv[i]) : 0;
                if (matchTrial <= 0) throw std::runtime_error("--match-trial requires a number of matches");
                matchPreview = matchEnabled = true;
            }
            if (std::strcmp(argv[i], "--player-ai") == 0) {
                playerDifficulty = ++i < argc ? OpponentAI::parseDifficulty(argv[i]) : std::nullopt;
                if (!playerDifficulty) throw std::runtime_error("--player-ai takes the same values as --ai-difficulty");
            }
            if (std::strcmp(argv[i], "--ai-difficulty") == 0) {
                // easy/medium/hard, or how many degrees Medium's first shot may be out by.
                auto parsed = ++i < argc ? OpponentAI::parseDifficulty(argv[i]) : std::nullopt;
                if (!parsed)
                    throw std::runtime_error("--ai-difficulty requires easy, medium, hard or a spread in degrees");
                aiDifficulty = *parsed;
            }
            if (std::strcmp(argv[i], "--seed") == 0) {
                if (++i >= argc) throw std::runtime_error("--seed requires an unsigned integer");
                uint32_t value;
                const char* end = argv[i] + std::strlen(argv[i]);
                auto parsed = std::from_chars(argv[i], end, value);
                if (parsed.ec != std::errc{} || parsed.ptr != end)
                    throw std::runtime_error("invalid --seed");
                seed = value;
            } else if (std::strcmp(argv[i], "--terrain") == 0) {
                // drained-valley remains accepted as the advanced generator's
                // historical name from earlier prototypes and scripts.
                if (++i >= argc || (std::strcmp(argv[i], "legacy") != 0 && std::strcmp(argv[i], "advanced") != 0 &&
                                    std::strcmp(argv[i], "drained-valley") != 0))
                    throw std::runtime_error("--terrain requires legacy or advanced");
                valleyTerrain = std::strcmp(argv[i], "legacy") != 0;
            } else if (std::strcmp(argv[i], "--weather") == 0) {
                const auto parsed = ++i < argc ? Weather::parse(argv[i]) : std::nullopt;
                if (!parsed) throw std::runtime_error("--weather requires clear, evening, overcast, mist or rain");
                weather = *parsed;
            } else if (std::strcmp(argv[i], "--landform") == 0) {
                if (++i >= argc) throw std::runtime_error("--landform requires a name");
                landform = MacroTerrain::parseLandform(argv[i]);
            } else if (std::strcmp(argv[i], "--terrain-refinement") == 0) {
                if (++i >= argc) throw std::runtime_error("--terrain-refinement requires off, on, 2x or 4x");
                refinementPasses = TerrainRefinement::parsePasses(argv[i]);
            } else if (std::strcmp(argv[i], "--terrain-resolution") == 0) {
                if (++i >= argc) throw std::runtime_error("--terrain-resolution requires 257 or 513");
                int value;
                const char* end = argv[i] + std::strlen(argv[i]);
                auto parsed = std::from_chars(argv[i], end, value);
                if (parsed.ec != std::errc{} || parsed.ptr != end || (value != 257 && value != 513))
                    throw std::runtime_error("--terrain-resolution requires 257 or 513");
                terrainResolution = value;
            } else if (std::strcmp(argv[i], "--terrain-attempts") == 0) {
                if (++i >= argc) throw std::runtime_error("--terrain-attempts requires an integer from 1 to 8");
                const char* end = argv[i] + std::strlen(argv[i]);
                auto parsed = std::from_chars(argv[i], end, terrainAttempts);
                if (parsed.ec != std::errc{} || parsed.ptr != end || terrainAttempts < 1 || terrainAttempts > 8)
                    throw std::runtime_error("--terrain-attempts requires an integer from 1 to 8");
            } else if (std::strcmp(argv[i], "--model") == 0) {
                if (++i >= argc) throw std::runtime_error("--model requires original or refined");
                if (std::strcmp(argv[i], "original") != 0 && std::strcmp(argv[i], "refined") != 0)
                    throw std::runtime_error("--model requires original or refined");
                originalTankModel = std::strcmp(argv[i], "original") == 0;
            } else if (std::strcmp(argv[i], "--view") == 0) {
                if (++i >= argc) throw std::runtime_error("--view requires tank, tank-side, tank-front, tank-rear, tank-top, opponent, landscape, terrain, trees, props, rocks, crags, horizon, river, bank, lake, meadow, farm, village, mortar, or water");
                view = argv[i];
                if (view != "tank" && view != "tank-side" && view != "tank-front" &&
                    view != "tank-rear" && view != "tank-top" && view != "opponent" &&
                    view != "landscape" && view != "terrain" && view != "trees" &&
                    view != "props" && view != "rocks" && view != "crags" && view != "horizon" && view != "meadow" && view != "river" && view != "bank" && view != "lake" && view != "hedge" && view != "hedge-edge" && view != "farm" && view != "village" && view != "mortar" && view != "water")
                    throw std::runtime_error("unknown reference view");
            }
        }
        bool automated = weaponPreview || drivePreview || shadowPreview || matchPreview ||
                         treeLodBenchmark || measure || !view.empty() || parseScreenshotRequest(argc, argv).has_value();
        if (noMenu || automated) showTerrainMenu = false;
        // Checks and measurements start the same way every time, whatever was last chosen.
        const bool remember = !automated && !profile;
        PauseMenu::Graphics saved;
        saved.fullScreen = isPackagedGame();
        std::filesystem::path settingsFile;
        saved.sound = remember;
        if (remember) {
            settingsFile = SavedSettings::file(isPackagedGame());
            saved = SavedSettings::load(settingsFile, saved);
        }
        PauseMenu::Graphics graphics = saved;
        if (bouncedLight) graphics.bouncedLight = *bouncedLight;
        if (treeShadowMode) graphics.treeShadowMode = *treeShadowMode;
        if (rayQuality) graphics.rayQuality = *rayQuality;
        if (renderScale) graphics.renderScale = *renderScale;
        if (dlss) graphics.dlss = *dlss;
        if (fsr) graphics.fsr = *fsr;
        if (fsr && *fsr != Fsr::Off && !dlss) graphics.dlss = Dlss::Off;
        if (treeLodMode) graphics.fullTreeDetail = *treeLodMode == Application::TreeLodMode::Full;
        // Someone playing a released copy gets the whole screen unless they chose otherwise.
        // Working on the game wants a window every time.
        if (!fullScreen) fullScreen = isPackagedGame() && remember && saved.fullScreen;
        if (!valleyTerrain && !matchEnabled && terrainAttempts != 1)
            throw std::runtime_error("--terrain-attempts above 1 with --terrain legacy requires --match");
        if (!valleyTerrain && landform)
            throw std::runtime_error("--landform requires --terrain advanced");
        if (!valleyTerrain && terrainResolution)
            throw std::runtime_error("--terrain-resolution requires --terrain advanced");
        if (refinementPasses.value_or(0) && (!valleyTerrain || terrainResolution.value_or(257) != 257))
            throw std::runtime_error("terrain refinement requires --terrain advanced with the 257 erosion grid");
        // The advanced generator refines its final surface by default; the
        // 513-erosion path keeps refinement off unless explicitly requested.
        if (!refinementPasses)
            refinementPasses = valleyTerrain && terrainResolution.value_or(257) == 257 ? 1 : 0;
        if (treeLodBenchmark && (weaponPreview || showTerrainMenu || parseScreenshotRequest(argc,argv)))
            throw std::runtime_error("--tree-lod-benchmark cannot be combined with menu, weapon preview or screenshot capture");
        if (treeLodBenchmark && view.empty()) view = "trees";
        if (measure) {
            if (matchEnabled || weaponPreview || treeLodBenchmark || parseScreenshotRequest(argc, argv))
                throw std::runtime_error("--measure cannot be combined with a match, another benchmark, a preview or screenshots");
            view = "tank-side";
            // As it is played, and nothing else gets to share the screen.
            fullScreen = std::none_of(argv, argv + argc, [](const char* a) { return std::strcmp(a, "--windowed") == 0; });
        }
        if (!view.empty() && !seed) seed = 7331;
        GameSession session;
        GameSetup& setup = session.setup;
        setup.showMenu = showTerrainMenu;
        session.backdrop = remember;
        setup.seed = seed.value_or(std::random_device{}());
        // The menu opens on its own choices, whatever the other options say.
        if (!showTerrainMenu) {
            setup.valleyTerrain = valleyTerrain;
            setup.landform = landform.value_or(setup.landform);
            setup.terrainResolution = terrainResolution.value_or(setup.terrainResolution);
            setup.refinementPasses = *refinementPasses;
            setup.weather = weather;
            setup.match = matchEnabled;
            setup.twoPlayer = twoPlayer;
            setup.difficulty = aiDifficulty;
        }
        // A few seeds make no playable map. One asked for by name has to be that one or nothing.
        bool anySeed = showTerrainMenu || !seed;
        do {
            session.playOn = false;
            std::unique_ptr<Application> app;
            for (int tries = 1; !app; ++tries) {
                try {
                    app = std::make_unique<Application>(session, parseScreenshotRequest(argc, argv), profile, view, originalTankModel,
                                                        animateTracks, weaponPreview, terrainAttempts, *fullScreen);
                } catch (const MapRefused& e) {
                    constexpr int kMostTries = 8;
                    if (!anySeed || tries == kMostTries) throw;
                    std::cerr << "Seed " << setup.seed << " makes no playable map (" << e.what() << "); trying another\n";
                    setup.seed = std::random_device{}();
                }
            }
            app->useGraphics(graphics, saved, settingsFile);
            app->setShadowPreview(shadowPreview,freezeWind);
            if (tankDirt) app->setTankDirt(*tankDirt);
            app->setDrivePreview(drivePreview);
            app->setMatchPreview(matchPreview);
            app->setMatchTrial(matchTrial, playerDifficulty.value_or(aiDifficulty));
            if (treeLodMode) app->setTreeLodMode(*treeLodMode);
            if (treeLodBenchmark) app->beginTreeLodBenchmark();
            if (measure) app->beginSettingsProfile(SavedSettings::file(isPackagedGame()).replace_filename("settings-profile.txt"));
            app->run();
            // Another game carries on with whatever was changed in this one.
            graphics = app->chosenGraphics();
            saved = app->savedGraphics();
            treeLodMode.reset();
            anySeed = true;
        } while (session.playOn);
    } catch (const std::exception& e) {
        std::cerr << "Fatal error: " << e.what() << std::endl;
#ifdef _WIN32
        // The optimised build has no console, so say why nothing started. Not
        // when output is redirected: a script would wait on the box forever.
        const DWORD output = GetFileType(GetStdHandle(STD_ERROR_HANDLE));
        if (output != FILE_TYPE_DISK && output != FILE_TYPE_PIPE)
            MessageBoxA(nullptr, e.what(), "Tanks could not continue", MB_OK | MB_ICONERROR);
#endif
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}

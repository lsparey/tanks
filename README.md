# Tanks

Tanks is a from-scratch 3D tank prototype built directly on Vulkan, without a
game engine. Drive a multipart tank across a procedurally generated landscape,
traverse the turret, and fire at destructible targets while hardware ray
queries provide shadows, ambient occlusion, and selected reflections.

The project currently targets Linux and is developed against the Mesa Vulkan
drivers. The renderer, simulation, terrain, materials, effects, and lightweight
HUD are implemented in C++20; GLFW, GLM, Assimp, and stb are the only third-party
runtime/build libraries.

## Highlights

- Momentum-based tank movement with differential steering, slope response,
  obstacle sliding, and four-point visual suspension.
- Independent tread marks and contact-, speed-, and slip-driven track dust.
- Procedural terrain, river water, English temperate grass, trees, shrubs,
  rocks, scree, clouds, and play-area boundary. Pine, ash and oak
  forms have full summer crowns, overlapping thin leaf sprays, varied density
  and coherent wind sway. Oaks use separate lobed leaves and a deep branching
  crown; CPU tree builds run concurrently while the loading screen stays active.
  Foliage uses three detail levels per bough, with direct switches and no
  blending. The far level merges foliage onto a coarse
  voxel grid and keeps only major bark branches; soft shadows retain their
  original geometry.
- Multipart tank model with independent turret and barrel transforms.
- Editable Challenger-2-inspired mesh with sloped armour, road wheels, hubs,
  track belts and tread shoes. The tracks slip and throw up soil on slopes too steep
  to climb or against something solid.
- Distinct armour, track, and barrel finishes with subtle edge wear, lower-hull
  dust, and muzzle soot attached to the model through movement and aiming.
- Projectiles, destructible crates, impacts, debris, smoke, shell trails, and
  short-lived explosion lighting.
- Vulkan dynamic rendering, HDR with temporal anti-aliasing, instanced scenery, mesh LODs, GPU timings,
  and temporally stabilized ray-query effects.
- In-engine PNG screenshot capture for interactive and automated use.

See [BACKLOG.md](BACKLOG.md) for the current state and what could come next. [HISTORY.md](HISTORY.md)
shows how the game has looked since its first day.
Links to `docs/archive/` point to local working notes that are gitignored and not
in the repository; the tracked design history is in
[archive/PLAN-2026-09.md](archive/PLAN-2026-09.md).

## Tree LOD measurements

The default `--tree-lod reduced` uses three prebuilt mesh levels. Near foliage
retains full detail, middle foliage uses a 0.18-model-unit voxel grid, and far
foliage uses a 0.5-model-unit grid. Selection projects the coarse cell width
onto the screen: middle targets 1.5 pixels and far 2 pixels. Boughs have small
deterministic threshold offsets and 10% hysteresis to spread hard switches and
avoid flicker. Exactly one mesh is drawn per bough; there is no blending or
per-frame geometry generation. This is a cell-footprint heuristic, not a
measured silhouette-error bound or Nanite's specialized voxel renderer.

Bark retains whole-tree radius thresholds of 90/45 pixels. CPU tree instance
lists retain their allocated storage between frames. Coarse foliage stays
farther away when it would otherwise appear as large blocks; performance
improvement from this quality policy alone is not assumed.

TREE DETAIL on the pause menu's Graphics page switches tree LOD: FULL forces full-detail visible bark and
foliage and restores the original near reflection proxies. REDUCED restores the
selected LOD mode. The F3 diagnostics HUD shows the state. Use `--tree-lod full` to start
with tree LOD disabled.

Reflection trees now use the same footprint policy, conservatively measured
from the nearest point of the whole crown; off-camera trees remain eligible.
Middle/far ray meshes merge boughs into one whole-tree mesh per reusable variant.
Only meshes with fewer triangles than the original near ray proxy are selected.
Separate ray masks keep the original shadow/AO proxies unchanged, including
legacy shadow rays; reflection-only geometry cannot affect them. Coarse
reflections remain static, as the original proxies were, and need not match
individual visible bough switches exactly. All meshes and their BLASes are
built once during loading.

REFLECTIONS on the Graphics page disables only reflected-geometry rays, retaining sky reflections.
The ray-tracing scene reuses each frame slot's TLAS when addresses, transforms,
and masks are unchanged. Moving tanks, projectiles, destruction and reflection
LOD changes trigger rebuilds. When SHADOWS and REFLECTIONS are
both off, scene gathering and TLAS rebuilding are skipped entirely.

F3 reports `tree reflection triangles` (instanced geometry eligible for those
rays, not the number of triangle intersections), `TLAS rebuilds/frame`, and
visible `tree triangles/pass`. These expose actual workload changes. The extra
reflection BLASes use additional memory; when shadows/AO are active, coarse
reflection instances can add to the TLAS, so a frame-time improvement still
needs measurement. No new FPS gain is claimed.

`--tree-lod previous` retains the earlier 26/13 bough-radius thresholds,
original middle/far visual meshes, and fixed near ray proxies for comparison.
`--tree-lod far` forces lowest visible and reflection detail, while
`--tree-lod hidden` omits visible trees but retains the default reflection
policy. Shadows/AO and tree placement retain their behavior. These modes now
compare both selection policies and geometry; historical measurements below
used a different configuration.

For a controlled Release comparison:

```bash
./out/runtime-release/tanks --seed 7331 --view trees --tree-shadows maps --tree-lod-benchmark
```

The benchmark freezes wind and camera, runs previous/reduced/far/hidden and
then the reverse order, prints `TREE_LOD_RESULT` CSV rows, and exits after
`TREE_LOD_COMPLETE`. Each phase runs 360 frames, discards 60 warmup frames,
and reports the last 240 CPU samples plus asynchronous GPU exponential moving averages.
Triangle counts count foliage once,
although foliage is submitted to both depth and lighting passes. Run in an
unobstructed window without other GPU workloads. Repeat with `--view landscape`
to check a second camera. Debug/validation builds are unsuitable for timing.

The previous visible tree GPU-pass cost estimates the optimistic GPU headroom
if those passes became free while all other work stayed fixed. Hidden mode is
a practical endpoint, but changes occlusion and cannot establish a universal
FPS ceiling. These comparisons retain shadow quality. The current default also changes
reflection detail, so the historical visible-only ceiling does not establish
its total performance headroom.
With the earlier aggressive 240–200 / 180–140 bands (not the current defaults),
on the development Arc A370M at 1280×720 (seed 7331, soft shadows), paired
forward/reverse Release runs reduced tree-view frame time from 25.08 to 20.90 ms
and landscape from 22.37 to 18.22 ms: about 20–23% higher loop FPS. The default
removed 75–79% of visible tree GPU cost, leaving only 1.2–1.5 ms of those passes
to eliminate. Hidden-tree runs measured 19.01/16.65 ms respectively; shadow
work remained around 7.1 ms. These are scene-specific measurements, not a
guaranteed gain for every camera. See [local results and raw-log links](docs/archive/TREE_LOD_LIMITS.md).

## Requirements

### Hardware

A Vulkan-capable GPU and driver with all of the following are required. There
is currently no raster-only fallback:

- Vulkan 1.3, including dynamic rendering and synchronization2.
- Graphics and presentation queues with swapchain support.
- Buffer device address.
- `VK_KHR_acceleration_structure`.
- `VK_KHR_deferred_host_operations`.
- `VK_KHR_ray_query`.
- `VK_KHR_ray_tracing_position_fetch`.
- Sampler anisotropy and independent blending.

The renderer automatically prefers a discrete GPU, then an integrated GPU,
when more than one compatible device is available. It opens at
1280x720 and uses temporal anti-aliasing rather than MSAA. The project has been
developed on Intel Raptor Lake integrated graphics and Intel Arc A370M with
Mesa ANV. Other sufficiently capable Vulkan drivers should work but are not
yet a regularly tested target. Tree batches use optional multi-draw indirect
features when supported, with a direct indexed fallback otherwise.

Use `vulkaninfo` to inspect the installed driver before building:

```bash
vulkaninfo --summary
vulkaninfo | grep -E 'VK_KHR_(acceleration_structure|deferred_host_operations|ray_query|ray_tracing_position_fetch)'
```

The application performs the authoritative feature check at startup and
reports the selected GPU in the terminal.

### Software

- 64-bit Linux with an X11 or Wayland desktop session, or 64-bit Windows 10 or 11
  (see [Windows](#windows)).
- A C++20 compiler (GCC, Clang or Visual Studio 2022 or newer).
- CMake 3.21 or newer and Ninja.
- Git and a local vcpkg checkout.
- Vulkan 1.3 headers and loader.
- `glslc` for compiling GLSL shaders to SPIR-V.
- Khronos validation layers when using the default Debug build.

GLFW, GLM, Assimp, and stb are installed by vcpkg from [`vcpkg.json`](vcpkg.json).

## Installing prerequisites

On Ubuntu or Debian-based distributions:

```bash
sudo apt update
sudo apt install -y \
    build-essential cmake ninja-build git curl zip unzip pkg-config \
    libvulkan-dev vulkan-tools vulkan-validationlayers glslc spirv-tools \
    libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev \
    libwayland-dev wayland-protocols libxkbcommon-dev extra-cmake-modules
```

Install a current Vulkan driver for the GPU separately. On other Linux
distributions, install the equivalent compiler, Vulkan SDK/validation-layer,
shader-compiler, and GLFW platform-development packages.

## Dependency setup

vcpkg is expected at `./vcpkg`. It is intentionally gitignored rather than
stored as a submodule. From the repository root, create it if necessary:

```bash
git clone https://github.com/microsoft/vcpkg.git vcpkg
./vcpkg/bootstrap-vcpkg.sh -disableMetrics
```

No separate asset download is needed. The tank model is included at
`assets/models/challenger2.obj`;
the remaining textures and environment geometry are
generated by the application.

## Build

Configure and build the default Debug preset from the repository root:

```bash
cmake --preset default
cmake --build --preset default
```

The first configure can take several minutes while vcpkg downloads and builds
the dependencies. Later builds are incremental. Shader changes are compiled
automatically by the build.

For an optimized build, configure the same preset with a Release override:

```bash
cmake --preset default -DCMAKE_BUILD_TYPE=Release
cmake --build --preset default
```

### Windows

Played on Windows 11 with an RTX 5080. The `Windows` workflow on GitHub compiles the
game, runs the tests that need no GPU, and keeps the results for 30 days on its run
page: `tanks-installer`, and `tanks-windows` to unzip and run without installing. The
graphics card and driver must support ray queries, as on Linux; if they do not, the
game says what is missing.

The installer (`tools/installer.iss`) needs no administrator, adds a Start menu entry
and a desktop shortcut, and can be removed from Windows' settings. It is not signed, so
Windows asks before running it: choose "More info", then "Run anyway".

The icon is `tools/icon/tanks.png`; `make_ico.py` beside it rebuilds `tanks.ico` after a change.

To release a version, push a tag such as `v0.1.0`. The workflow then drafts a release
with the installer and the zip attached, which stays hidden until published from the
repository's Releases page.

The installer's pictures are in `tools/installer`. What it asks people to agree to, and the
`LICENCES.txt` that the pause menu's credits page opens, are put together by
`cmake/Licences.cmake` when the game is packaged. A library added to the game needs a line in
the `foreach(LIBRARY ...)` of `CMakeLists.txt` and one in `src/core/Credits.cpp`.

To build it yourself, install Visual Studio 2022 or newer with "Desktop development with C++",
Git, and the [Vulkan SDK](https://vulkan.lunarg.com/sdk/home#windows). Then, in an
"x64 Native Tools Command Prompt":

```bat
git clone https://github.com/microsoft/vcpkg.git vcpkg
vcpkg\bootstrap-vcpkg.bat -disableMetrics
cmake --preset windows
cmake --build --preset windows
out\windows\tanks.exe
```

### A copy to give to someone

`cpack` in the build folder, or `cmake --install <build folder> --prefix <new folder>`,
gathers the program, compiled shaders and models. The game uses the files beside it
when they are there, and the source tree otherwise.

### AMD FSR

FSR 3.1 draws fewer pixels and makes a full-size picture of them, on any make of card. It is AMD's,
open source, and in every build: `third_party/fsr3` holds their shaders and `Fsr.cpp` runs them. The
AMD FSR row on the Graphics page takes the place of RENDER RESOLUTION and ANTI-ALIASING while it is on.
`--fsr off|quality|balanced|performance|ultra-performance|native` sets it for one run and `--measure`
times it. `--fsr-try jitter-x`, `jitter-y`, `motion-x` and `motion-y` each turn one thing round, for
finding out why a picture shakes or smears.

### NVIDIA DLSS

DLSS draws fewer pixels and makes a full-size picture of them, on GeForce RTX cards. It is NVIDIA's
and not open source, so none of it is in this repository or in any build. On Windows with such a
card, at 1920x1080 or more, the Graphics page has an NVIDIA DLSS row. Choosing it shows NVIDIA's
licence, and accepting that has the game download their files (32 MB, from
[their release on GitHub](https://github.com/NVIDIA-RTX/Streamline/releases)). From the next game on,
the row chooses a mode, in place of RENDER RESOLUTION and ANTI-ALIASING. Anywhere else, and until
then, the game is as it would be without.
`--dlss off|auto|quality|balanced|performance|ultra-performance|dlaa` sets it for one run, and
`--measure` times it.

The files go in `%LOCALAPPDATA%\Tanks\nvidia-dlss`; removing the game removes them, and so does
deleting that folder. `DlssFiles.cpp` names each by its size and SHA-256, and they are looked at again
each time the game starts. **Never add them to a build or a release**: they would then be ours to pass
on, which needs NVIDIA's approval in writing. The name is only used for the setting.

`Streamline.cpp` loads the files and `Dlss.cpp` uses them, through the headers in
`third_party/streamline`. `sl.log`, beside the settings, is what NVIDIA's library has to say. If the
game ends while DLSS is starting, it stays off until the player asks for it again. If the picture
shakes, smears or swims, the usual cause is a direction or sign: `--dlss-try jitter-x`, `jitter-y`,
`motion-x`, `motion-y` and `plain-textures` each turn one thing round, and can be repeated.

Without such a card, a stand-in runs all of the game's side of it on Linux, with Vulkan's checks:

```bash
TANKS_STREAMLINE=build/libstreamline_stand_in.so ./build/tanks --fullscreen --dlss quality
```

## Run

Start the interactive prototype with:

```bash
./build/tanks
```

A splash screen comes first, for three seconds or until a key is pressed, then the start menu.
Anything automatic, such as `--view` or a screenshot, goes without both.

Runtime assets are found in the source tree, so the executable may also
be launched from another working directory. Startup prints the selected GPU,
and ray-query support. An installed or unzipped copy starts full screen and a build
folder's in a window; `--fullscreen` and `--windowed` choose. Resize the window normally;
the swapchain and dependent render targets are recreated automatically.

### Settings

Graphics and sound are set on the Graphics and Sound and Vibration pages under **Options**, in the main menu and the pause menu (`Esc`), and only there, apart
from `Alt`+`Enter`. Choices are remembered between runs in a small text file:
`%LOCALAPPDATA%\Tanks\settings.txt` on Windows and `~/.config/tanks/settings.txt` on Linux.
Delete it to go back to the defaults. A build folder's game keeps its own
`settings-development.txt` beside it and always starts in a window. Command-line options apply
to one run and are not saved; screenshots, previews, benchmarks and `--profile` ignore saved
settings, so results stay comparable.

### Controls

| Input | Action |
| --- | --- |
| `W` / `S` | Drive forward / reverse |
| `A` / `D` | Steer left / right, in reverse too, as in a car; pivot at low speed |
| `Q` / `E` | Traverse turret left / right |
| `R` / `F` | Raise / lower the main gun (+20° / −10° limits) |
| Left mouse button or `Space` | Fire |
| `C` | Cycle hull-follow, turret-aiming, and free-camera modes |
| `H` | Show/hide the in-game controls panel |
| Mouse | Look around in free-camera mode |
| Arrow keys | Move horizontally in free-camera mode |
| `Space` / Left `Ctrl` | Move up / down in free-camera mode |
| `F3` | Toggle HUD diagnostics, performance summary in the window title, and detailed terminal reports |
| `F4` | Reset performance samples for a new measurement |
| `Alt`+`Enter` | Switch between full screen and a window |
| `F12` | Save a PNG under `screenshots/`, numbered after those already there |
| `1` | Aim a mortar, if you hold one, or go back to the gun. The mouse, or `Q` / `E` and `R` / `F`, then moves where it lands |
| `2` / `3` / `4` | Use More Damage / Bigger Blast / an Extra Shell for the next shot, or not. Any mix works together |
| Hold `G` | End the turn (match). Without having fired or been seen, that holds ground |
| `N` | After a match: play again on a new map |
| `M` | After a match: back to the start menu, to change level, players or map |
| `Esc` | Pause menu: controls, graphics, help, new game and quit |

An Xbox or PlayStation controller also works, and can be plugged in at any time. The
on-screen hints name the buttons of whichever was used last.

| Controller | Action |
| --- | --- |
| Left stick | Drive and steer, faster the further it is pushed |
| Right stick | Traverse the turret and raise or lower the gun |
| `LT` (`L2`) | Hold to look down the gun; let go to return to driving |
| `RT` (`R2`) | Fire |
| D-pad left | Aim a mortar, if you hold one, or go back to the gun. The right stick then moves where it lands |
| D-pad up / right / down | Use More Damage / Bigger Blast / an Extra Shell for the next shot, or not |
| Hold `B` (Circle) | End the turn (match). Without having fired or been seen, that holds ground |
| `Y` (Triangle) | Cycle the camera |
| `View` (Share) | Show/hide the in-game controls panel |
| `Menu` (Options) | Pause menu |
| D-pad or left stick, `A` (Cross), `B` (Circle) | Move, select and go back in menus |
| `A` (Cross) | After a match: play again on a new map |
| `X` (Square) | After a match: back to the start menu |

In free-camera mode the sticks and bumpers move the camera instead of the tank.
On Windows an Xbox controller, or one that passes for one, shakes when you fire, are hit, are near a blast or drive
into something; not from driving itself. **VIBRATION** on the pause menu's Sound and Vibration page sets how hard, down to
not at all. PlayStation controllers used directly do not shake. `src/scene/Rumble.h` holds what each thing feels like.

Unplugging the controller in use pauses the game. A seed can only be typed on the
keyboard. `src/scene/Gamepad.cpp` holds the dead zone and repeat times.

The turret, gun and mortar aiming keys start slowly and reach full speed after about a
second, so tap them to aim finely and hold them for large changes. `src/scene/KeyRamp.h`
holds the timings.

The game follows whichever you used last, the controller or the keyboard and mouse: hints name
its buttons, and the menus show a cursor only for the mouse. A click that brings the cursor back
does nothing else. While playing, the cursor is captured. In free-camera
mode, `Space` both raises the camera and fires because firing remains active.

## Matches

A match is a turn-based duel. Each side drives on its fuel, fires its shell, and has a few
seconds to move again before the other's turn. The rules are the same for both sides:

- **Armour** (`ArmourHit`): a full hit in the side takes a third of a tank's health, in the
  front half that, in the rear half as much again. One shell of the gun's never destroys an undamaged tank.
- **Gun and mortar:** the gun fires flat and fast, and needs a clear line. The mortar (`Mortar.h`)
  comes in crates. One crate lasts a turn, so an extra shell is a second mortar shot, and more
  damage or a bigger blast adds to it. With more damage, a direct hit destroys an undamaged tank;
  a tighter accuracy crate makes one all but certain. It is aimed at a place on the ground from above and comes
  down steeply, behind hills and hedges, though trees still stop it. It does half a tank's
  health at best wherever it hits, scatters more with distance, and cannot be fired closer than
  18 m. A tank yours cannot see is not shown from above. Tighter accuracy helps both.
- **Cover:** hills, trees and rocks stop shells. So does the one old dry stone wall on each map
  that has room for it (`StoneWall`), but only once: it falls where it is hit or driven over. It hides a tank's hull, not its turret.
- **Extra shells** are kept until used, any number of them. Each makes one shot free: the turn
  goes on after it.
- **Holding ground:** a turn can be ended at any time. One ended without firing or being seen
  at any moment of it holds ground, and that side starts its next turn by choosing any power-up.
  That turn cannot earn another. The other side is told.
- **Tracks:** a direct hit low on the side leaves that tank half its fuel next turn.
- **Sight** (`Sighting`): a side knows where the other is only while its tank has a clear line
  to it. Firing marks the place on the other side's map for the first few seconds
  of its next turn, so it pays to move afterwards. While the opponent
  is out of sight in its turn, the camera stays with your tank. Where it was last seen is
  for you to remember: neither the map nor the mortar view marks it, and the computer's memory
  is a few metres out too. An eye at the top of the screen says whether you are spotted or hidden.

**Two players** (on the start menu, or `--two-player` with `--no-menu`) take turns at one
screen, sharing the keyboard and controller or using one each. With two
controllers connected, starting from the menu asks each player to press `A` (cross) on theirs; from then on
each works only in its owner's turn. A moment after a shot lands
the view goes straight to the other player's tank (`HandOver`) and their turn starts, saying
whether they were hit. They take it in turns to go first. Both tanks leave tracks, so either
can be followed.

The computer (`OpponentTurn.cpp`, judgement in `OpponentAI`) finds everywhere its fuel will take
it, round whatever is in the way (`Routes.h`), and compares those places by the shot from there
and the distance. It plans a shot around the ground and trees, and corrects its aim while you stay
put. It fetches a crate first when that is worth the detour, then moves on if it has the fuel. It
uses a mortar, if it holds one, mostly when it has no line for the gun. Hidden and with no shot from
anywhere it can reach, it holds its ground at once, though not twice running. Easy aims poorly and
ignores cover. Medium and Hard work out where you may have gone, and keep some fuel to hide with
unless spending it gets them a shot.

Every game gets a new map. Each is a new `Application`, so nothing is left over from the last;
the window, settings and score carry over in a `GameSession`. If a seed makes no playable map,
another is tried, unless it was given with `--seed`.

Matches won and lost against each level, and between two players, are counted from when the game
is opened, and shown when a match starts and ends.

To compare levels, `--match-trial N` plays N matches of the computer against itself as fast
as it can and prints the results; `--player-ai LEVEL` and `--ai-difficulty LEVEL` choose the
two sides, and `--seed` the map. `--match-preview --two-player` has the computer play both
sides through the two-player screens. A level is `easy`, `medium`, `hard` or a spread in degrees.
More than three at once overloads a laptop.

## Combat HUD

The display along the bottom shows the turret's angle to the hull, speed in km/h
(taking one world unit as a metre), gun elevation, and whether the gun or the
mortar fires next. In the gun view the elevation moves beside the sight, next to the laser range. The sight follows the
unjittered gun-ray projection: it shows where the barrel points, not where a shell
will land. A camera other than the two driving views is named at the top left.

Shells leave the gun at one fixed speed (`Tank::kShotSpeed`) and fall about a metre in 120, so
raise the gun a little for a distant target. The reticle marks the barrel direction at 25 units.

In the mortar view the turret turns to face where you aim. The shell lands somewhere in the white ring, and its blast reaches as far as
the orange one. Below are the range, how long the shell takes and how wide it scatters.

The map shows the whole playable area from above, with the remaining crates, the
hull's direction and the gun's. North is world -Z and east is +X, which puts the sun
in the south; headings grow clockwise. It does not show terrain. In a match the opponent
is a red arrow while your tank has a clear line to it, then an outline where it was last
seen or fired from; hills, trees, rocks and crates hide it.
In free play the counter at the top includes crates crushed by driving.

In a match, mirrored panels show each tank's hull, fuel and shells, and held power-ups
appear above the speed. One you collect rises out of its crate as a glowing solid shape
and turns over the tank for a moment with its name. With no fuel left, a message says
that the turn lasts until you fire. H opens controls; F3 shows the frame rate and
rendering states. The layout scales with the window, keeping the center clear for
aiming.

The lettering is drawn from strokes in `src/render/HudGeometry.cpp`: capitals, digits
and common punctuation. Colours, sizes and panels shared by every screen are in
`src/core/HudCanvas.h`.

For a GPU-independent layout preview using the same geometry as the game:

```bash
cmake --build build --target hud_preview combat_hud_test
./build/hud_preview /tmp/combat-hud.svg
./build/hud_preview /tmp/combat-hud-help.svg 1280 720 help
ctest --test-dir build -R '^combat_hud$' --output-on-failure
```

These SVG previews use illustrative state on a plain background. In-game PNG
capture remains the check for the actual scene and Vulkan alpha blending.

## Performance measurements

To check that nothing has slowed down, after a change or a driver update:

```bash
tools/performance_check.py
```

It times five fixed scenes in `./build/tanks` (tree close-up, landscape, water,
match spawn, driving), which takes about two and a half minutes, and compares GPU
time and shader register spills with
[`tools/performance_baseline.json`](tools/performance_baseline.json). A scene more
than 10% and 0.5 ms slower is measured again before it counts. `--scenes all` adds
the ray-traced shadow and `--gi` views. It refuses to run if the screen is locked,
another program is using the GPU, or the power source or profile differs from the
baseline. After an intended change in cost, store new figures with
`--scenes all --update-baseline`. The baseline is for the development Arc A370M;
other GPUs need their own, using `--baseline FILE`.

The F3 HUD FPS counter counts completed frames over half-second wall-clock windows.
Changing TREE DETAIL starts a fresh window. It is separate from the longer F3 report window.
GPU timestamp readbacks run only while F3/`--profile` reporting is enabled,
and continue during its CPU-sample warmup so changing LOD does not temporarily
remove and then restore profiling work.

Press `F3`, or start with `./build/tanks --profile`. The window title shows
average frame time, p99, combined wait/API time, GPU time, and draw calls.
The terminal prints a detailed report once per second and on exit. To save
reports, run `./build/tanks --profile | tee /tmp/tanks-performance.log`.

CPU statistics cover the last 240 measured frames: mean, p95, p99, and worst
frame time, plus simulation, visibility/grouping and instance upload, TLAS
instance gathering, command recording, and queue submission. The slot fence,
cross-frame history fence, swapchain acquisition, and presentation calls are
timed separately. `other` covers remaining loop work such as events and UBO
updates. These phases partition CPU wall time; they are not CPU utilization.
Frame timing covers the game loop through presentation, excluding report
printing and title updates, and does not measure when pixels reach the screen.

GPU stage timings remain asynchronous exponential moving averages, read only
after an existing fence wait. They describe older submissions and overlap CPU
work: do not add them to CPU timings. The renderer uses FIFO (vsync), so time
in acquire/present or a fence can reflect frame pacing as well as GPU work.
A long wait alone does not establish that ray tracing is the bottleneck.

The scenery breakdown separates tree bark, foliage depth, foliage lighting and
other props. These are subsets of the reported scenery GPU time, not extra work
to add to the total. For repeatable Release comparisons, use
[`tools/benchmark_runtime.py`](tools/benchmark_runtime.py); see the
[recorded terrain performance results](docs/archive/TERRAIN_RUNTIME_PERFORMANCE.md).

Counts are averages over the same CPU window. Draw calls are counted at the
actual Vulkan draw sites, including the HUD; an instanced batch counts once.
A multi-draw foliage batch also counts once per pass, even though it contains
several indexed commands. Trees use a masked depth pass followed by lighting;
draw-call counts alone do not describe their geometry or shading cost.
Visible props count unique scenery instances accepted by culling (trees,
rocks, scree, and shrubs), not their separate material passes
or every object in the scene. TLAS instances count the ray-query scene.

The first 60 successfully rendered frames are warmup. Screenshot frames and
swapchain-recreation frames are excluded; resizing clears the window and
restarts warmup. `F4` clears CPU samples and pending GPU timing results. Use
the same optimized build, window size, camera, and power settings when
comparing results; Debug timings are not representative of release speed.

To compare the graphics settings on a computer you cannot sit in front of, `--measure` does it
alone: full screen (or `--windowed`), without waiting for the screen, it draws two views with one
setting changed at a time and stops after a few minutes. `Esc` stops it sooner. The times go to
`settings-profile.txt` beside the saved settings (`%LOCALAPPDATA%\Tanks` on Windows, where it
also opens when done). For an installed game, press Windows+R and enter:

```
"%LOCALAPPDATA%\Programs\Tanks\tanks.exe" --measure
```

Use these short scenarios, allowing the sample window to fill after `F4`:

1. **Stationary:** leave the tank and hull camera at spawn for an idle baseline.
2. **Scenery:** park at a dense cluster of trees/rocks and measure a fixed view.
3. **Driving/effects:** drive a consistent loop to accumulate tread marks and
   dust, then fire at crates to compare recording, draw counts, and GPU effects.

For static comparisons across launches, use `--seed 7331 --view landscape`.
The seed fixes terrain, material variants, and prop placement; `--view` also
accepts `tank`, `tank-side`, `tank-front`, `tank-rear`, `tank-top`, `terrain`, and `water` and holds a reference camera until `C` is
pressed. Without an explicit seed, reference views use 7331; normal gameplay
still chooses and prints a random seed. Timing, effects, and temporal ray noise
are not deterministic replay. Capture screenshots outside measurement intervals.

For matched terrain comparisons, `--view terrain` uses a fixed world camera.
`--terrain-resolution 257|513` selects the upgraded pipeline's playable grid;
257 remains the default. The 513 option is experimental and can exceed the
unchanged erosion step limit. It cannot be combined with `--terrain legacy`.
See the [resolution comparison](docs/archive/TERRAIN_RESOLUTION.md) for results.

`--terrain-refinement 2x` (alias `on`) builds a 513-sample final surface after
the usual 257-sample erosion pass, with smoother channel banks; it is the
advanced generator's default. `--terrain-refinement off` restores the raw
257-sample surface and `4x` produces experimental 1025 final samples with a
measured rendering cost. All retain 257-sample erosion. Compare the same seed
and `--view terrain`; see the [refinement results](docs/archive/TERRAIN_REFINEMENT.md)
and the [513/1025 test procedure](docs/archive/TERRAIN_REFINEMENT_4X.md).

Plain `./build/tanks` opens the main menu, which has the same settings and help as the
pause menu. **New Game** there leads to the choice of level, before the loading screen, with two
generators: the original fast heightmap and the advanced eroded terrain
(selected by default). Choose a landform and seed and click **Start Game**.
Click the landform to cycle it; click the seed to replace it, or use
**Random**. Tab/arrow keys move focus, Enter activates a control, and Escape
goes back to the main menu, as **Back to Main Menu** on the pause menu does. Invalid seeds disable Start Game.
See the [menu preview](docs/archive/terrain-menu.png).

Sound is on unless **SOUND** on the pause menu's Sound and Vibration page is switched off. That page also sets how loud everything is, and
the engines (at half to begin with) and all else apart. There is an engine modelled on the Challenger 2's CV12 diesel (its firing
and its turbo), the 120 mm
gun, shells bursting in earth, on trees and boulders or on armour, splashes, crates
breaking, and power-ups being stowed. In a match the opponent's engine is heard too.
Sounds come from their own side, and with distance grow quieter, duller and, for all
but the engines, later. Automated runs and measurements
are silent and never open the audio device. Everything is synthesized at startup (no audio asset files) and
played through miniaudio; turning it on fires a confirmation shot, and if no playback
device exists it stays off. `audio_probe` plays each effect without launching the game;
`audio_probe shot armour` plays only those named.

`--no-menu`, reference views, previews and screenshot runs skip the menu and load
the advanced generator directly. `--terrain legacy` selects the original quick
heightmap (`drained-valley` is still accepted as the advanced generator's old name).
For normal play, prefer the optimized build:
`./out/runtime-release/tanks --seed 7331`.
The Debug build remains much slower because erosion runs at generation time.
Within the advanced generator, `--landform mixed` (the default) chooses hills,
ridges, plains, basins or a valley from the seed. Add `--landform hills` (or
`ridges`, `plain`, `basin`, `valley`) to choose a family. Landform, resolution
and refinement options require the advanced generator.
WEATHER on the New Game page (RANDOM to begin with), or `--weather clear` (the default without
the menu), `evening`, `overcast`, `mist`, `rain` or `random` (picked by the seed, so each new map draws again), sets the sky, sun and haze for the whole game, on either terrain
(`src/scene/Weather.h`). It is only for show: the computer sees as well in mist as in sun.
Rain (`shaders/rain.glsl`, `rain.vert`) wets the ground, plants and tanks, stands in puddles,
and is drawn over the finished picture so that smoothing between frames does not wipe it out.
Advanced maps have a river that crosses from edge to edge and runs on out of
sight, except the basin landform, which keeps its lake. It has pools up to 0.82
metres deep and fords between them, and routes, crates and starting places make
use of both banks. The computer uses the fords too. After the storm, side valleys are cut by how much ground
drains through each point (`Gullies`), down to the river and the lakes.

Advanced maps also retain substantial lakes: at least 100 square metres of water,
with room for a 6-metre-wide circle. Narrow streams and channel carving are
disabled, and smaller pond depressions are filled before rebuilding hydrology
so they leave no hidden holes in the driving surface. Deep lake beds are also
raised to keep water within half the loaded tank's height. Rendering and
gameplay queries use the same final ground and water.
The new path uses the loaded tank's dimensions to select a dry spawn, and a route that
crosses water only at fords (0.22 of its height), then preserves that route during scenery placement. `--terrain-attempts 1..8`
explicitly bounds seed selection (default 1); logs record both requested and
selected seeds. See [terrain runtime notes](docs/archive/TERRAIN_RUNTIME.md) for status,
replay instructions and remaining acceptance work.
See [British landforms](docs/archive/BRITISH_LANDFORMS.md) for shape previews, measurements
and Release build instructions. Biomes are deferred; the current palette,
lighting and vegetation remain British summertime.

The [visual target and reference board](docs/archive/VISUAL_TARGET.md) describe the
British countryside daylight palette and show the repeatable camera views.

Wheels rotate and shoes circulate independently on each side, including
reverse and pivot turns. Use `--static-tracks` for a matched static comparison.
Handling is unchanged; individual wheel suspension is not implemented. See the
[model editing notes](assets/models/README.md) for editable assets, regeneration,
material groups, and current limitations.

Run the regression tests after building (requires `BUILD_TESTING=ON`,
the default):

```bash
ctest --test-dir build -j 8 --output-on-failure
```

## Tree shadow prototype

Tree sun shadows default to soft PCSS filtering of three stable 2048² depth
maps rendered from animated bark and leaf meshes. The nested light-space maps follow camera
translation in whole texels, retain off-camera casters, and blend their edges.
They reuse the existing raster LODs and wind; their visibility is filtered in
the current frame, without foliage lighting-history accumulation. Other solid
objects retain ray-traced sun shadows. Tree proxies remain in AO/reflections.

Try the tree reference camera in the optimized build:

```bash
./out/runtime-release/tanks --seed 7331 --view trees --tree-shadows maps --profile
```

GLOW on the Graphics page switches off the light that spreads from the sun, muzzle flashes
and fire. It costs about 0.2 ms.

`--render-scale 0.25-1` (or RENDER RESOLUTION on the Graphics page) renders
the 3D scene below window resolution and lets TAA upsample it; 0.85 is the
default and 1 is native.

`--ray-quality low|medium|high` (or RAY QUALITY on the pause menu's Graphics
page) picks the shadow/AO ray budget and tree-shadow refresh rate; medium is
the default and high is the original budget. See the
[archived plan](archive/PLAN-2026-09.md#add-scalable-ray-tracing-quality-presets)
for costs measured in September 2026.

Most open ground needs no shadow or AO rays at all: `SolidReach` works out while
loading where terrain, rock or a trunk could be hit, and tanks, crates and shells
are checked every frame. Anything new that casts ray-traced shadows must be added
to one or the other (`buildSolidReach`, `gatherMovingSolids`), or its shadow will
be missing from the ground.

TREE SHADOWS on the Graphics page switches between the two tree-shadow modes: contact-hardening
PCSS shadow maps (the default) and ray-traced shadows, which trace the
same LOD1 leaf meshes the cascades draw. The leaves
of trees and bushes use the maps in both. In the ray-traced mode the maps also say where the
shade of trees has an edge or a gap (`treeShadeNearby`), and only there are rays sent for it:
on the Arc A370M that took what the mode adds from 12.2 to 2.9 ms under trees, and from 7.7
to 1.6 in the open. Alternatively, launch with
`--tree-shadows maps` or `--tree-shadows rays` (`soft` is still accepted as an
alias for `maps`). Switching resets performance warmup and lighting history. AMBIENT
OCCLUSION helps separate AO noise from sun shadows; SHADOWS switches both off.
GPU reports include `tree shadows` for map generation; map sampling cost is
included in the terrain/foreground/scenery shading stages.

For matched captures, add `--shadow-preview` (fixed 1/60 simulation steps) and
optionally `--freeze-wind`. Neither flag fires weapons. For example:

```bash
./out/runtime-release/tanks --seed 7331 --view trees --tree-shadows maps --shadow-preview --freeze-wind --screenshot screenshots/tree-soft.png --screenshot-frame 180
```

PCSS maps were selected after comparing them against plain PCF maps on the
Arc A370M: they looked better at the same cost, so the PCF "stable maps" mode
was removed on 2026-09-20. The ray-traced mode was rebuilt the same day to
trace the real leaf geometry rather than sparse proxies; in stills it matches
the maps' dappling at ~39 vs ~46 ms GPU on the trees view, but its caster is
static while the foliage sways, so the maps remain the default.
The shadow maps add one 48 MiB depth array, shared under the existing serialized
frame submission. PCSS has a bounded filter radius; nearest-depth tree maps
approximate opaque coverage, not transmission through multiple leaf layers.
The ray path and its history attachments remain available as RAY TRACED.
The filter reuses shared texels through texture gathers. Matched Arc A370M
captures measured 11–14% less foliage-lighting GPU time and 5–6% less total
GPU time, with at most two 8-bit colour levels of image difference outside the
HUD. See [the filter measurements](docs/archive/FOLIAGE_FILTER_PERFORMANCE.md).
See [the redesign and validation notes](docs/archive/SHADOW_REDESIGN.md).

**Bounced light** (BOUNCED LIGHT on the Graphics page, `--gi` or `--gi-full`) traces
the light that surfaces pass to each other, so shade picks up colour from what is around
it. It works with either kind of tree shadow, and leaves the crowns of trees out. FULL follows
light for a second bounce with twice the rays. On open ground neither looks very different
from OFF.

The sun and the scenery stay put for a whole game, so the light bounced onto the ground is
worked out once, over the first 48 frames, and kept in a map (`GroundLightPass`,
`ground_light.frag`) that grass and bushes share. Trunks, rocks and crates that stand still
trace theirs one frame in four. On the Arc A370M at 1280x720 that took a match's opening
view from 40 to 19 ms with ON and from 101 to 28 ms with FULL, where OFF is 16.

## Following camera

The camera behind the tank or along its gun (`ChaseCamera`) normally keeps a fixed
distance and height. When leaves, trunks, rocks, crates, the hedge, the wall or rising ground
are in the way it moves closer, dips under branches or climbs, then eases back.
`LeafVolume` records roughly where each kind of tree has leaves, for this purpose.
The gun view never drops low enough for the turret to cover the sight.

## Automated screenshot capture

Fire, smoke, dust and spray are soft particles (`WeaponEffects` decides what is
thrown out, `ParticlePass` draws it in one draw after the scene). They fade where
they meet the ground or a hull, are lit by the sun, sky and nearby flashes, and take
the colour and dustiness of the ground: bare rock gives most, wet earth least.
Shells burst differently on ground, crates and armour, and leave 45-second scorch
marks. A shell is drawn slightly ahead of its real path for its first moments,
so it leaves the barrel with the flash; hits always use the real path.

Water reflects the hills, woods and farms beyond the map as well as what stands on it,
and water lilies grow in the shallows (`PlantGeometry::lilies`).

A tank in water leaves a wake (`WaterWake`): `basic.frag` draws the bow wave, the
spreading arms and the churned strip from the path the tank took. Crates fall apart
into planks when driven into (`CrateCollapse`), and explode when shot.

Tanks get dirty (`TankDirt`). Mud from the tracks builds up as they drive, fastest on
damp ground and when turning hard, and bare ground leaves dust. Wading washes the lower
hull and leaves it wet for a while. `--tank-dirt mud,dust,wet`, each 0 to 1, starts with some.

A destroyed tank (`TankWreck`) slumps, its ammunition throws the turret off its
ring a moment later, and it burns until the next match, charring itself and the
ground around it. The same poses go to the ray-traced scene, for its shadow.

To inspect the effects without keyboard/mouse automation, use the app-local preview:

```bash
./build/tanks --view tank-side --weapon-preview --screenshot screenshots/muzzle.png --screenshot-frame 91
./build/tanks --view tank-side --weapon-preview --screenshot screenshots/smoke.png --screenshot-frame 105
./build/tanks --view tank-side --weapon-preview --screenshot screenshots/scorch.png --screenshot-frame 240
```

This diagnostic mode uses a fixed 1/60 simulation step, fires once at frame 90
and spawns a ground-effect sample at frame 180. With `--view trees` or
`--view rocks` it also shoots the tree or boulder in view; frame 420 shows the mark. Omit `--weapon-preview` for
normal play.

To render a frame to a PNG and exit:

```bash
./build/tanks --screenshot screenshots/example.png
```

By default the application captures frame 60, allowing temporal effects to
settle. Select another frame by placing `--screenshot-frame` after the output
option:

```bash
./build/tanks --screenshot screenshots/example.png --screenshot-frame 120
```

The destination directory is created automatically. Capture uses direct GPU
readback, so it does not depend on desktop screenshot support.

## Troubleshooting

- **No suitable device found:** update the GPU driver and confirm every Vulkan
  feature and extension listed under Hardware. Ray-query support alone is not
  enough; ray-tracing position fetch is also mandatory.
- **Validation layer unavailable:** install `vulkan-validationlayers`, or use a
  Release build, which disables validation layers.
- **CMake cannot find `glslc`:** install the distribution's `glslc` package or
  Vulkan SDK and ensure the executable is on `PATH`.
- **CMake cannot find the vcpkg toolchain:** clone and bootstrap vcpkg at the
  exact `./vcpkg` path used above, then configure again.
- **Window creation or presentation fails:** confirm a working X11/Wayland
  session and that the installed Vulkan driver supports presentation to it.

## License

This project is licensed under the [MIT License](LICENSE.md). The libraries built into it have their
own licences, which go with every packaged copy. `assets/screens/splash.jpg` is a picture of the game.

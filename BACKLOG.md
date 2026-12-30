# Backlog

Reviewed 25 December 2026 at `9c9486d`. This is the only live planning document.
It replaces `PLAN.md` and the working notes in `docs/`; the originals are in
[archive/PLAN-2026-09.md](archive/PLAN-2026-09.md) (tracked) and `docs/archive/`
(local only, gitignored).

Items are candidates, not commitments. Remove an item when it ships; git history
is the record of what was done.

- **Size:** S = a session, M = a few sessions, L = a project of its own.
- **Tier:** *Base* must fit the Arc A370M at 1280x720. *High* is for the optional
  quality mode aimed at faster GPUs and may be slow on the A370M.
- **Source:** *new* = proposed in this review; *carried* = open in the old notes.

## Where the project stands

**Works today.** A complete 1v1 turn-based duel (fuel, gun and mortar, splash damage,
front, side and rear armour, track damage, hiding, six crate power-ups, three AI
levels, two players at one screen, a score for the session, replayable matches, menus, HUD),
plus free roam. An eroded terrain generator with lakes, material fields and
playable spawns. PBR shading, linear HDR, TAA with upsampling, ray-traced or
mapped shadows, and an experimental one-bounce GI module. The Debug build is clean
and all 53 tests pass. Land and hazy hills continue past the play area
(`TerrainSurround`; drawn only, with no collision or ray tracing). The ground blends
turf, meadow, mud, soil, gravel and rock by height (`GroundMaterials`), from pictures
in `assets/ground` made by an image model and prepared by `prepare_ground_textures`. Within
48 m of the camera it grows real blades of grass, planted on the GPU (`GrassField`,
`grass.vert`), which tank tracks press flat.

**Frame time: driver slowdown fixed.** Seed 7331, 1280x720, medium rays, 85% render
scale, Arc A370M, 26 December. GPU ms per frame:

| View | Before, Mesa 26.2.4 | Before, Mesa 26.0.3 | Now, either driver |
| --- | --- | --- | --- |
| Trees | 135 | 23 | 20 |
| Landscape | 70 | 13 | 11 (26.2.4 only) |
| Water | 237 | 13 | 10 |
| Match spawn | 122 | 15 | 12 |
| Trees, ray-traced shadows | not measured | not measured | 40 (26.2.4 only) |
| Trees, `--gi` | 773 | not measured | 79 (26.2.4 only) |

- **Cause:** `basic.frag` declared a ray query object in each trace function. From some
  version after 26.0.8 and by 26.2.4, Mesa's Intel compiler spills hundreds of
  registers once a shader holds three.
- **Fix:** all traces share one ray query object. That alone recovers nearly all of the
  time. One pipeline per surface (`Pipeline::Surface`) takes off another 6-12%.
- Captures before and after match within run-to-run noise, including firing, blast,
  splash, track marks, ray-traced shadows and GI.
- **Run `tools/performance_check.py`** after rendering changes and driver updates. With
  the bug put back it reports the water view going from 10 to 132 ms.
- **Measure with the screen unlocked.** GNOME limits windows to one frame a second
  behind the lock screen, which shows up as one-second presentation stalls and
  roughly doubled GPU times.
- To compare drivers, unpack an older `mesa-vulkan-drivers` package without
  installing it and set `VK_DRIVER_FILES` to an ICD file naming its
  `libvulkan_intel.so` by absolute path.

**Biggest visual gaps**, from captures at seeds 7331 and 42: nothing moves in the fields outside the map.

**Corrections to the old notes**

- The old index listed the fence wait, ray presets and upscaling as open. All
  three shipped. TLAS refit was tried and rejected.
- Streams and channel carving are switched off in the game recipe; only lakes of
  at least 100 m² remain. The notes describe streams as delivered.

## Suggested order

1. **P1** - report the driver regression.
2. **T4-T7** - landform character, rock, water and scenery.
3. Everything else, by appetite.

Material code now goes behind a `kSurface` branch in `basic.frag`, so one material's
cost no longer lands on the others. Never give a trace its own ray query object.

## Performance

| ID | Item | Size | Tier | Source |
| --- | --- | --- | --- | --- |
| P1 | **Report the Mesa regression.** Worked around here. Reduce it to a small shader with three ray query objects, find the first bad version, and report it upstream. | S | Base | new |
| P4 | **Separate ray pass at reduced resolution.** Trace shadow, AO and reflection rays outside material shading, then upsample using depth and normals. | L | Base | carried |
| P5 | Shrink tree reflection proxies in the ray scene (0.1-1.7M triangles depending on view). | M | Base | carried |
| P6 | **Cut tree geometry cost further.** What leaves hide is no longer shaded, so the leaves themselves are now most of a wood's cost, in step with their triangle count (up to 7.4M a pass). Left: skip boughs hidden behind others, or fewer full-detail leaves. Tree appearance is protected. | M | Base | carried |
| P15 | **Ray-traced modes on fast cards.** Bounced light and ray-traced tree shadows now cost a third to a half of what they did (December 2026). An RTX 5080 at 4K took 15.7 ms at maximum with v0.1.5, 5.6 of it for ray-traced tree shadows, since cut to about a quarter on the A370M. DLSS is a menu setting in builds given NVIDIA's SDK (README, "With NVIDIA DLSS"), so far run only with a stand-in on Intel: next, try it on the RTX 5080, then ask NVIDIA to approve how the game names them before a release has it. | M | Base | new |
| P7 | Batch track marks (up to 256 draws). Smoke, dust and fire are already one draw. | S | Base | carried |
| P8 | Reuse per-frame CPU storage for instances, foliage draws and ray instances. Low value now: visibility and recording take under 2 ms. | S | Base | carried |
| P9 | Terrain chunk culling and LOD. Needed before T4 adds much geometry. | M | Base | carried |
| P10 | GPU-driven culling and indirect draws, if P9 or more plants make CPU selection a limit. | L | Base | carried |
| P11 | Automatic dynamic resolution on top of the existing fixed render scale. | S | Base | carried |
| P12 | Set and enforce a memory cap. Last observed GPU allocation was about 462 MiB, before terrain refinement. | S | Base | carried |
| P13 | Uncapped present mode for benchmarking, so vsync does not hide gains. | S | Base | carried |
| P14 | Generation speed: cache maps by seed and settings, or move erosion to compute. Loading takes 3.2-3.3 s on seed 7331 against a 5.3 s target, so only if T4 needs it. | M | Base | carried |

## Terrain realism

| ID | Item | Size | Tier | Source |
| --- | --- | --- | --- | --- |
| T4 | **Finish the landforms.** Knolls, scarps, hollows and breaks of slope at tank scale are done on both kinds of map (`GroundRelief`). Left: sunken lanes and ditches, which belong with T10, and scree slopes. | S | Base | new |
| T5 | **Finish the rock faces.** Broken ledges, side-projected stone and fallen blocks are done. Left: cliffs tall enough to be landmarks, which needs the ground itself to change, and rock faces on the hills outside the play area. | M | Base | new |
| T7 | **More kinds of plant**, such as cow parsley, foxgloves and brambles, to join the bushes, reeds, nettles, thistles, docks and ferns (`PlantGeometry`), which are done. | M | Base | new |
| T9 | **Streams on advanced maps.** Basic maps have a real river now. Advanced maps still have only lakes: their streams were disabled for looking too narrow and appearing from nowhere, so a course from edge to edge like the basic one is the way in. | M | Base | carried |
| T10 | **Man-made features on the map.** One hedge crosses each map (`Hedgerows`). More looked wrong: a pattern of fields needs something to explain it. Anything further, such as a track with its gate and walls, should be placed together as one believable group. | M | Base | new |
| T11 | Dropped: the orange boundary stripe stays as it is, by choice (December 2026). | - | - | - |
| T12 | Finer erosion detail: a small-scale pass on the refined surface. Raising the whole erosion grid was tried and did not help. | M | Base | new |
| T13 | Lasting ground damage: ruts, craters and flattened grass. Craters also affect collision, water and routes. | L | Base | carried |
| T14 | Extended driving checks on generated maps, across seeds and landforms. | S | Base | carried |
| T15 | Climate and biomes from temperature and rainfall. Deferred at Luke's request while British summer is refined. | L | Base | carried |
| T16 | **Finish the surrounding land.** Fields, hedges, woods, farms and a village are done. Left: animals in the fields, and lanes that join the farms and village up. | S | Base | new |
| T17 | Let water reflect the surrounding hills. They are left out of the ray-traced scene, so lakes facing outwards reflect sky. | S | Base | new |

## Rendering realism

| ID | Item | Size | Tier | Source |
| --- | --- | --- | --- | --- |
| R8 | **Wheelspin.** Wheels follow the ground and the track sags and bends with them (`RunningGear`). Left: tracks that slip when the tank struggles for grip, visually only. | S | Base | carried |
| R16 | **Rain**, and shafts of light in mist. Clear, evening, overcast and mist are done (`Weather`). | M | High | carried |

## Gameplay and audio

| ID | Item | Size | Source |
| --- | --- | --- | --- |
| G5 | Track noise from recorded samples. Synthesised clatter was rejected twice. | S | carried |
| G6 | Ground-dependent grip and braking, once terrain changes settle. | M | carried |
| G7 | Pushable crates and other moving props. | L | carried |
| G8 | Trees that fall or break when hit. | L | carried |
| G9 | Physics tuning panel, if a specific handling problem needs it. | S | carried |
| G10 | Full suspension, jumping and rollover. | L | carried |
| G11 | Real-time multiplayer. | L | carried |
| G12 | Ruins, landmarks and more prop families, placed for navigation and cover. | M | carried |

## Engineering

| ID | Item | Size | Source |
| --- | --- | --- | --- |
| E1 | Split `Application.cpp` (5,848 lines) into scene setup, match control, effects and frame drawing. | L | new |
| E2 | Run the Linux build and the headless tests in CI. Only Windows has this today. | S | new |
| E3 | Matched before/after captures for a fixed set of seeds and views, to catch visual regressions. | S | new |
| E4 | Repeatable scripted gameplay for performance runs. | S | carried |

## Constraints to respect

- **Trees are protected:** shape, density, LOD, wind and soft shadows. Placement
  may change.
- **The sky is accepted.** Leave it alone unless a change saves frame time.
- **Tank handling and cameras are settled.** No recoil zoom, shake, motion blur,
  depth of field or automatic field-of-view changes.
- **Setting:** lush green British summer. Grass is a rich yellow-green, matched to a
  photo Luke supplied: on screen, green about 1.3-1.9x red and blue about 0.1-0.15x green
  in linear light when sunlit. No straw or olive fields, and no minty green;
  `ground_material_test` checks the ground textures for this. Leaves share the
  hue but stay darker than the grass.
- **Startup:** about 5.3 s for a new map. Caches must not hide a slower first load.
- **Grass gets its brightness from light, not paint.** Turf is deepened to what living
  grass reflects (`kTurfDepth`), blade roots are shaded, and the sun shines through
  blades and glints off them (`kSurfaceGrass` in `basic.frag`). Keep sky reflection on
  blades weak: more turns distant grass grey when seen from low down.
- **Trees close up are single leaves** (`appendLeafCluster` in `Mesh.cpp`): leaves along a
  twig, with a few darker ones filling the middle, for each spray (a solid core showed as a lump). Coarser levels stay smooth hulls, so leaf brightness is
  set per species to match them at the switch. Veins, sunlight through leaves and
  their flutter fade in nearer than that; `close` leaves (within 6 m, or 3 m
  for pine) are cut to their true outline by `leaf_cutout.frag` in the depth pass alone;
  the lighting then matches equal depth. Shapes are in `leaf_shape.glsl`. Leaves are wound both ways for the main
  pass; `shadowNear` holds each side once, or shadows cost twice as much.
- **Leaf geometry is limited by vertex work.** `VoxelSurface` orders its triangles so
  the GPU reuses vertices, and the leaf depth and shadow passes read positions only.
  `foliage_depth.vert` and `basic.vert` must compute the same `gl_Position`, or leaves
  get holes.
- **Tank-sized relief** (`GroundRelief`) is added after erosion and before water, so it
  must not dig closed hollows: small ones are filled in again. `tests/GroundReliefTest.cpp`
  holds the limits that keep it drivable.
- **The basic map's river** (`HeightmapGenerator`) is level and runs from edge to edge;
  `TerrainSurround` carries it on outside. `--view river` looks along it.
- **Leaf depth is drawn before everything else** in the main pass, so ground, grass,
  water and trunks behind leaves are never shaded. New opaque surfaces go after it.
- **Flowers are grass blades** (`grass.vert`): the first 72 of each tile can pair up as a
  head and its stem, so they add no geometry. `--view meadow` looks down at them.
- **The hedge on the map** (`Hedgerows`) follows a field boundary that `Countryside` lays out, so it joins up with one
  outside. It is not an obstacle, and is not in the ray-traced scene. It is placed last, so changing it leaves everything
  else where it was. Keep it to one: a full pattern of fields was tried, and looked wrong.
- **The land outside the map** (`Countryside`) is one mesh of hedges, woods and buildings, drawn only.
  `fields.glsl` paints the fields on the ground from the same layout, so change both
  together. `--view horizon` looks out from the boundary, the worst case for its cost;
  `--view farm` and `--view village` look at the buildings (`Buildings`).
  Its shadows are baked while loading into one picture laid over the ground, so a
  sun that moves would need them done another way.
- **Rock faces** (`CragGeometry`) are one mesh of ledges built onto ground steeper than 38
  degrees, which tanks cannot climb, so they need no collision. Drawn before the ground,
  or ray-traced lighting is paid for twice. `--view crags --seed 42` shows the most.
- **Water** carries its depth in metres in the red vertex colour (`WaterGenerator`).
  `basic.frag` derives clarity and reflection from it, and fades ripples too fine for a
  pixel into roughness, which is what stops the honeycomb in distant reflections.
- **Boulders and loose stones** (`RockGeometry`) are bodies cut by fracture planes. They
  share the ground's rock picture, projected in world space, so they need no texture or
  material set of their own. Their ray-traced stand-ins must stay inside the visible
  surface, which `rock_geometry_test` checks.
- **Bushes and reeds** (`PlantGeometry`) use no texture: their vertices carry the final
  colour and how open to the light each point is. Their shadows come
  from the tree shadow maps. For ray-traced tree shadows bushes and hedges join the ray-traced scene, seen by sun rays
  alone (`kPlantMask`); reeds and weeds do not, so in that mode they cast none.
- **Weeds** (`PlantGeometry::weed`, `spawnWeeds`) are placed by habitat and shrink away
  between 34 and 48 m. Only the nearest shadow cascade draws them.
- **Fallen leaves** are blades of grass that `grass.vert` lays flat, so they add no
  geometry. The field map's alpha says what fell where: 0.75 is none, above it broad
  leaves, below it pine needles. `leafLitter` in `ground_cover.glsl` reads it for both shaders.
- **Grass grows in patches and tufts.** `swardAt` in `ground_cover.glsl` gives each patch its colour, height and
  tuftedness from noise alone, so blades, the ground beneath, and rays that land on it all agree. `grass.vert` draws
  most blades into tufts 0.42 m apart. Keep new contrast at that scale, not blade by blade, which shimmers.
- **Bounced light is finished** (December 2026). It hardly differs from OFF on open ground however well it is done, as
  grass under a bright sky has little to bounce, so bushes in the ray-traced scene and a denoiser were
  dropped. No grain shows, even while moving. Leaves are left out: rays from inside a crown hit its own hull and turned
  trees nearly black. Ray-traced tree shadows are for what trees shade; leaves take the maps in that mode too, for the
  same reason. Anything big drawn into the tree shadow maps must be in the ray-traced scene as well, or that mode shows
  only the middle of its shade. Making them sway was dropped.
- **The ground's bounced light is stored** (`GroundLightPass`), which holds only while the sun and scenery stay put.
  Solid things that never move need `kFixedMask` to count in it; tanks and crates must not have it.
- **Bounced light** is compiled as separate shaders (`basic_gi`, `basic_gi_full`): having the second bounce present but
  unused made ON a third slower. Pipelines are made on several threads, which cut a first start from 12.8 s to 7.5 s.
- **Grass is drawn before the ground** and shares its material rules through
  `ground_cover.glsl`; change those there, never in one shader alone. The density rule
  is written twice, in `GrassTiles::density` and `grass.vert`, and must match.
- **Ray queries in `basic.frag` are expensive even when never executed.** Adding
  one behind a branch doubled fragment cost in September. Measure every addition.
- **Material slots are nearly full:** 37 of 40 descriptor sets were in use in
  September. More kinds of material will need the pool enlarged, or shared texture arrays
  bound once per frame, as the ground materials do.
- **Crates, bark and the tank have surface maps** (`SurfaceMap`: slopes, roughness and
  metal) in the second texture of their material set. Anything else drawn as a prop
  must be given `noSurfaceTexture_`, or its colours are read as slopes. The tank's
  roughness is relative and its last channel is worn paint (`TankWearMaps`).
- **No sunlight patterns or wavering on the lake bed.** Tried and taken out (December 2026): murky, shallow water does not
  show them in life, and they cost about half a millisecond.
- **The land beyond the map is in the ray-traced scene for reflections only** (`kReflectionMask`). Water looks as far as
  800 m for it; shadow, ambient and bounce rays must never hit it.
- **Weather is chosen before a game and does not change in it**, as the countryside's shade and `SolidReach` are made once
  for one place of the sun. Overcast is a very wide sun overhead, not just more fill, or trees go flat. Grass stays green
  in the evening: the warmth is in the sky round the sun (`lightDir.w`), not in the whole sky.
- **What Luke wants next in graphics (December 2026): faster ray tracing**, on an RTX 5080 at 4K with everything on, where
  they see about 80 FPS, including DLSS and the like (P15). Light and weather are done. The rest of the terrain and
  graphics lists matters little to them.
- **Wheel travel is only for show** (`Tank::updateWheels`): it reads the ground and never feeds back into handling. The
  track keeps its length by giving up slack along the top. Each shoe carries its own length of belt. `running_gear_test`
  checks clearances at the limits of travel (9 cm each way).
- **Mud, dust and water on the tanks** (`TankDirt`) are three amounts per tank, passed in push constants a tank does not
  otherwise use. All patterns are fixed to the hull (`solidNoise` in `basic.frag`), and turrets stay mostly clean so the two
  camouflages can be told apart. `--tank-dirt mud,dust,wet` (each 0 to 1) shows any amount without driving.
- **Wind** has one source, `src/scene/Wind.h`: trees, smoke and dust read it, and `kCloudDrift` and `sway` in
  `grass.vert` must keep blowing the same way.
- **Hit marks** stay on trunks and boulders until 16 newer ones replace them. Shells burst at the edge of a crown, so only
  a shot in line with the trunk marks it. A crate that is hit is destroyed, so crates have none.
- **Glow** (`BloomPass`) starts above the brightness of sky, cloud and sunlit grass, so the landscape looks the same
  with it on or off. It is added at the tone mapping and never enters the anti-aliasing history.
- **The HUD stays at native resolution** and readable through renderer changes.
- **The gun has one speed.** Shot power was too hard to use and let the computer drop shells on the roof from
  anywhere. The mortar is a crate power-up, never the everyday shot (`Mortar.h`): given freely, the computer used it all the time.

## Tried and rejected

Do not re-propose without new evidence.

| Idea | Result |
| --- | --- |
| TLAS refit | Same cost as a rebuild at about 720 instances on the A370M |
| Full 513 erosion grid | Costs much more and leaves the channel artefacts |
| 1025-sample final surface | Works, but its rendering cost is too high for the default |
| Plain PCF tree shadow maps | PCSS looked better at the same cost |
| Sparse leaf proxies for ray-traced shadows | Lost the dappling; real leaf meshes replaced them |
| Synthesised track clatter | Sounded like wind chimes, twice |
| Recoil camera movement | Read as a zoom |
| Specular-only wreck darkening | Invisible in play; needs geometry or colour |
| Colour grading (warm light, cool shade; deeper darks) | Barely visible when mild, and any stronger took the grass further from its reference green |
| Glowing seams on a burning wreck | Looked like scribbles, or lava when broader |

## Accepting visual or performance changes

Record the problem, use the simplest technique that addresses it, and compare
Release timings and matched captures before and after, on an idle GPU. Terrain
changes must also pass the 16 fixed seeds, keep water and ground consistent, and
leave both spawns connected.

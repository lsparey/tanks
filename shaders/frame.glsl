// Shared std140 layout; matches Pipeline::FrameUBO.
#define MAX_DYNAMIC_LIGHTS 4
#define MAX_WATER_WAVES 16
#define WAKE_POINTS 12
#define MAX_MOVING_SOLIDS 16
layout(set = 0, binding = 0) uniform FrameUBO {
    mat4 view;
    mat4 proj;
    mat4 prevViewProj;
    vec4 lightDir;   // direction the light travels, xyz; w: how far the sky round the sun takes its colour
    vec4 cameraPos;
    vec4 prevCameraPos;
    vec4 windTime;
    // Muzzle-flash/explosion point lights -- see DynamicLight.h and
    // Application::drawFrame, which fills these each frame. xyz position,
    // w radius; rgb color, w intensity. A radius/intensity of 0 (the
    // default for any slot beyond however many lights are actually live)
    // means "inactive, skip" -- see the loop in main().
    vec4 dynamicLightPosRadius[MAX_DYNAMIC_LIGHTS];
    vec4 dynamicLightColorIntensity[MAX_DYNAMIC_LIGHTS];
    vec4 sunColor;
    vec4 skyZenith;  // w: one-bounce indirect lighting enabled (rays mode only)
    vec4 skyHorizon; // w: share of the sky that is cloud
    vec4 ambientColor;
    vec4 cloudColor;
    vec4 atmosphere;
    vec4 weaponEffects;
    vec4 scorchPositionRadius[16];
    vec4 scorchParameters[16];
    mat4 treeShadowMatrices[3];
    vec4 treeShadowWidths; // xyz: full world widths, w: depth range
    vec4 treeShadowParams; // x: 0 ray traced/1 shadow maps (PCSS), y: resolution, z: reset history, w: AO enabled
    // Last frame's tank world matrices, for the motion-vector buffer --
    // [0]=player, [1]=opponent -- see basic.vert and Pipeline::FrameUBO's
    // comment.
    mat4 prevTankHullModel[2];
    mat4 prevTankTurretModel[2];
    mat4 prevTankBarrelModel[2];
    // Current view-proj without the TAA sub-pixel jitter -- motion vectors
    // must be jitter-free on both ends (prevViewProj is unjittered too), or
    // the jitter delta leaks into every velocity and TAA resamples history
    // off texel-center every frame. See Pipeline::FrameUBO.
    mat4 viewProjUnjittered;
    // Expanding wave sources on standing water (shell splashes, the tank's
    // wading wake). xy: centre XZ, z: current wavefront radius, w: wave-
    // slope amplitude, already decayed on the CPU (see WaterRipple::
    // waveSlope); 0 = inactive slot. Summed into the water shading normal
    // in basic.frag.
    vec4 waterWaves[MAX_WATER_WAVES];
    // x: ray-quality preset, 0 low / 1 medium / 2 high -- see
    // Pipeline::FrameUBO::rayBudget and basic.frag's ray budgets.
    // y: entries used in movingSolids, or -1 to trace everywhere. z: rain, 0 to 1.
    // w: height of the finished picture in pixels.
    vec4 rayBudget;
    // Each tank's wake through water -- see WaterWake. Points are newest first: xy
    // position, z age in seconds, w strength. Bounds: xy centre, z radius (0: no
    // wake), w half the hull's width.
    vec4 wakePoints[2 * WAKE_POINTS];
    vec4 wakeBounds[2];
    // Spheres round the tanks, crates and shells: what SolidReach leaves out.
    vec4 movingSolids[MAX_MOVING_SOLIDS];
    // Where shells have struck trunks and boulders: xyz, radius. weaponEffects.y in use.
    vec4 hitMarks[16];
} frame;

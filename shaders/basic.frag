#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_ray_query : require
#extension GL_EXT_ray_tracing_position_fetch : require

// Which surface this pipeline draws; values match Pipeline::Surface. Each
// pipeline fixes it, so the driver removes every other material's code when
// the pipeline is created, while lighting, ray budgets and history stay shared
// below. Measured 6-12% faster per frame than one shader for every material on
// the Arc A370M. kSurfaceAny reads the material from the push constants
// instead; no pipeline in the game uses it.
layout(constant_id = 0) const int kSurface = 0;
const int kSurfaceAny = 0;
const int kSurfaceTreeFoliage = 1;
const int kSurfaceTerrain = 2;
const int kSurfaceSky = 3;
const int kSurfaceWater = 4;
const int kSurfaceTank = 5;     // armour, tracks and barrel: material types 5-7
const int kSurfaceBark = 6;
const int kSurfaceRock = 7;
const int kSurfacePlant = 8;    // bushes and reeds from PlantGeometry, lit as grass is
const int kSurfaceProp = 9;     // material type 0, lit or unlit
const int kSurfaceGrass = 10;   // blades from grass.vert, coloured and lit like the ground
// One-bounce indirect lighting compiled in (see traceIndirect). A
// preprocessor define -- CompileShaders.cmake builds this file twice, the
// second time as basic_gi.frag.spv with GLOBAL_ILLUMINATION set -- rather
// than a uniform branch or a specialization constant, because on the Intel
// driver the mere presence of the gather code doubled the cost of every
// fragment even when it could never execute (measured 58 -> 114 ms on the
// trees view with a spec constant fixed to false; the driver did not strip
// it), and an earlier form with a nested ray query inside the gather loop
// made the shader thirty times slower. Pipeline loads the GI module for its
// GI pipeline variants; the default shader contains none of this code.
#ifdef GLOBAL_ILLUMINATION
const bool kGlobalIllumination = true;
#else
const bool kGlobalIllumination = false;
#endif

layout(location = 0) in vec3 fragNormal;
layout(location = 1) in vec3 fragColor;
layout(location = 2) in vec2 fragUV;
layout(location = 3) in vec3 fragWorldPos;
layout(location = 4) in vec3 fragTangent;
layout(location = 5) in vec3 fragModelPos;
layout(location = 6) in vec3 fragPrevWorldPos;
layout(location = 7) in vec3 fragRayWorldPos;
layout(location = 8) in vec3 fragRayNormal;
layout(location = 9) flat in vec4 fragFoliageFade;

#include "frame.glsl"
#include "leaf_shape.glsl"
layout(set = 0, binding = 2) uniform sampler2D environmentClouds;
layout(set = 0, binding = 3) uniform sampler2DArray treeShadowMap;
#include "tree_shadow_filter.glsl"

// Terrain materials (GroundMaterials), one array layer each: turf,
// meadow, mud, soil, gravel, rock. Colour carries height in alpha; surface
// carries the height gradient along world X/Z in RG and roughness in B.
layout(set = 0, binding = 4) uniform sampler2DArray groundColourTex;
layout(set = 0, binding = 5) uniform sampler2DArray groundSurfaceTex;
// Countryside::Land::shade: sunlight in R and skylight in G reaching the ground
// under the woods and hedges beyond the map, and lanes in B.
layout(set = 0, binding = 8) uniform sampler2D countrysideShadeTex;
const float kCountrysideShadeWidth = 768.0;
// SolidReach: above 0 in R where something solid may block the sun, in G where
// something is close enough to touch.
layout(set = 0, binding = 9) uniform sampler2D solidReachTex;
const float kSolidReachWidth = 256.0;
// The draw's own texture. Terrain reads the ground arrays above instead.
layout(set = 1, binding = 0) uniform sampler2D materialTex;
// Terrain-only lookup generated once at startup. RG stores the two domain-
// warp noise values; BA stores the grass/gravel patch masks. Other material
// sets bind their regular texture here because their shader paths never read
// this binding.
layout(set = 1, binding = 1) uniform sampler2D terrainControlTex;
// The same slot on other draws: the relief and finish that go with materialTex.
// Height gradient along U and V (0.5 = flat), roughness, metalness; all zero
// alpha means there is none. See SurfaceMap.h.
layout(set = 1, binding = 1) uniform sampler2D surfaceTex;
// Generated ground classification: R exposed rock,
// G persistent moisture, B recent sediment/deposition. A: 0 keeps the analytic
// height rules, 0.5 or more enables these fields and says what has fallen from
// the trees (see leafLitter in ground_cover.glsl).
layout(set = 1, binding = 2) uniform sampler2D terrainFieldTex;
layout(set = 2, binding = 0) uniform accelerationStructureEXT sceneTLAS;
layout(set = 3, binding = 0) uniform sampler2D historyShadow;
// Independently-smoothed ray history: R canopy occlusion fraction (see
// traceSoftShadow), GBA one-bounce indirect irradiance (see traceIndirect).
// See the temporal-accumulation block in main() for why neither can share
// historyShadow's adaptive blend.
layout(set = 3, binding = 1) uniform sampler2D historyFoliage;

layout(push_constant) uniform PushConstants {
    mat4 model;
    float unlit;
    float specularStrength;
    float heightBlend;
    float opacity;
    float reflectivity;
    // Perturbs the shading normal (specular/Fresnel/reflection only, not
    // the real diffuse/shadow-ray normal) with an animated ripple pattern
    // -- water only; 0 elsewhere leaves the normal untouched.
    float waveStrength;
    // Perturbs the *diffuse* normal using the material texture's own
    // luminance as a fake heightfield, via fragTangent -- track marks only;
    // 0 elsewhere. See main()'s litNormal.
    float bumpStrength;
    // Nonzero for a moving rigid body (currently just the tank) -- see
    // main()'s isTank and Pipeline::PushConstants::isDynamicObject's
    // comment for why this can't just be inferred from specularStrength.
    float isDynamicObject;
    float materialType;
    float isInstanced;
    vec4 tankSurface;
} pc;

layout(location = 0) out vec4 outColor;
// x: temporally-blended shadow factor. y: temporally-blended AO factor.
// z: view-distance at write time, used next frame to detect disocclusion
// (see main()). w: 2-frame-smoothed shadow disagreement, used next frame to
// tell a sustained real change from a one-frame noise spike (see main()).
layout(location = 1) out vec4 outShadowHistory;
// Fixed-alpha-smoothed canopy occlusion fraction (R) and indirect
// irradiance (GBA) -- see the comment on historyFoliage above.
layout(location = 2) out vec4 outRayHistory;
// UV-space (current minus previous) motion vector -- resolved and consumed
// by TonemapPass's debug visualization today; a future TAA blend pass will
// read it for real. See the velocity computation below main()'s existing
// prevClip reprojection block, which this reuses.
layout(location = 3) out vec2 outVelocity;

// The one ray query object, shared by every trace below. They run one after
// another, never nested, so each re-initialises it. Do not give a trace its own
// object: once a shader holds three, Mesa 26.2 on Intel spills hundreds of
// registers (water grows from 3,800 to 14,500 instructions), which made whole
// frames 5-18 times slower than on Mesa 26.0.
rayQueryEXT rayQuery;

// Hard visibility test via a single ray query: 1.0 if nothing occludes the
// path from `origin` toward `direction`, 0.0 if something does.
// TerminateOnFirstHit since this is a boolean visibility test, not a
// closest-hit lookup -- any hit at all means occluded.
float traceShadow(vec3 origin, vec3 direction, float tMax, uint mask) {
    rayQueryInitializeEXT(rayQuery, sceneTLAS, gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsOpaqueEXT,
                           mask, origin, 0.001, direction, tMax);
    while (rayQueryProceedEXT(rayQuery)) {}
    return rayQueryGetIntersectionTypeEXT(rayQuery, true) == gl_RayQueryCommittedIntersectionNoneEXT
               ? 1.0
               : 0.0;
}

// Plain two-tone sky gradient, no clouds -- factored out of skyColor below
// (further down, alongside the cloud-texture sampling it needs) so distance
// fog and traceReflection/the ambient helper below, which don't need clouds,
// can use just the smooth gradient. Using the full cloud-textured skyColor
// for fog made the cloud pattern visibly bleed onto nearby opaque geometry
// (tree trunks, rocks) any time that fragment's camera-to-surface direction
// pointed even slightly upward, since fog blends in this color starting
// close to the camera.
vec3 skyGradient(vec3 dir) {
    // Horizon haze stays pale, including for slightly downward fog rays.
    // Exponent 0.42 (was 0.55) pulls the zenith blue further down toward
    // the horizon: gameplay cameras mostly see sky at 10-40 degrees
    // elevation, and with the slower curve that band stayed a pale wash
    // instead of the clearly blue sky of the sunny-day reference.
    return mix(frame.skyHorizon.rgb, frame.skyZenith.rgb,
               pow(clamp(dir.y, 0.0, 1.0), 0.42));
}

// Directional ambient fill sourced from the same sky gradient the visible
// dome/fog use, replacing what used to be a flat frame.ambientColor tint
// applied identically regardless of surface orientation. A surface facing
// mostly up toward the sky (grass, a tank's turret roof) now skews toward
// the zenith tone; a surface facing sideways toward the horizon band skews
// toward the horizon tone -- the same "which patch of sky does this surface
// mostly see" idea skyGradient already uses for view rays, applied to
// surface normals instead. Luma-matched to the old flat ambientColor.rgb so
// the overall fill brightness this scene was tuned against doesn't shift --
// only its color and per-surface directional variation do.
//
// kSkyTintStrength keeps that variation partial rather than a full swap: a
// straight-up normal maps to raw skyZenith, which is a much more saturated
// blue than the pale constant it replaces (a real hemisphere of sky is
// mostly mid-elevation tones, not the exact zenith point, so going all the
// way there overstates it). Even after re-matching luma, that lost too much
// red relative to blue and, after the ACES tonemap, read as a visibly
// cooler/duller image rather than an equally-bright, differently-tinted one
// -- confirmed by comparing mean scene luminance before/after (changed by
// under 0.3/255, i.e. not a real brightness drop) against the same
// screenshots' visual "darker" impression, which tracked the red/blue
// channel shift instead. Blending back toward the original tone keeps the
// sky-tied directional effect visible while keeping most of the original
// warmth.
const float kSkyTintStrength = 0.4;
//
// The zenith/horizon blend is NOT a straight remap of n.y. What this term
// wants is the average sky a surface sees over its whole visible hemisphere,
// cosine-weighted -- and even a surface pointing straight up sees mostly
// mid-elevation sky, not the zenith point. Integrating skyGradient's
// pow(dir.y, 0.42) against a cosine lobe over the upper hemisphere gives
// (1/2.42)/(1/2) = 0.83, not 1.0, so mapping an up-facing normal to raw
// skyZenith overstated the deepest, most saturated blue on the dome. That
// showed up directly in shaded grass, which lost most of its red and read as
// a flat dark blue-green rather than the cool but still clearly green shade
// of the reference photographs. The endpoints below are that integral's
// value at each extreme; the shape between them stays the original linear
// ramp, which is close enough for a fill term.
vec3 skyAmbientTint(vec3 n) {
    vec3 skyMix = mix(frame.skyHorizon.rgb, frame.skyZenith.rgb,
                      mix(0.30, 0.83, n.y * 0.5 + 0.5));
    vec3 luma = vec3(0.299, 0.587, 0.114);
    float skyLuma = dot(skyMix, luma);
    float baseLuma = dot(frame.ambientColor.rgb, luma);
    vec3 tinted = skyMix * (baseLuma / max(skyLuma, 0.001));
    return mix(frame.ambientColor.rgb, tinted, kSkyTintStrength);
}

// Approximate diffuse albedo of whatever a bounce or reflection ray hit, chosen by the
// instance's material class (AccelerationStructure::Instance::Material).
// Deliberately coarse: a bounce's colour matters, its texture does not.
// Terrain is taken as grass -- the turf picture's mean (GroundMaterials)
// deepened by kTurfDepth and its blades' own shade -- since pasture dominates every map; soil and
// rock patches bounce a little too green as a result, which is invisible in
// practice against the sun-lit direct term.
vec3 indirectHitAlbedo(uint material) {
    if (material == 1u) return vec3(0.068, 0.117, 0.019);  // terrain (grass)
    if (material == 2u) return vec3(0.085, 0.150, 0.028);  // foliage
    if (material == 3u) return vec3(0.14, 0.10, 0.07);     // bark
    if (material == 4u) return vec3(0.17, 0.17, 0.13);     // boulders, part mossy
    return vec3(0.30);                                     // tank, crates, shells
}

// Traces a closest-hit reflection ray (no TerminateOnFirstHit -- reflections
// need the *nearest* surface along the ray, not just any occluder). On a
// hit, uses GL_EXT_ray_tracing_position_fetch to read the hit triangle's
// actual vertex positions straight out of the acceleration structure
// (transformed to world space via the hit instance's object-to-world
// matrix), computes its true flat normal, and shades it with a simple
// unshadowed diffuse term -- giving the reflection real geometric occlusion
// awareness (nearby trees/rocks/terrain show up as darker patches) instead
// of a flat gradient, without needing a second, much larger system (per-
// BLAS vertex-color fetch) just to know the hit surface's exact albedo.
// Returns false on a miss, leaving the caller's existing fake sky/ground
// gradient as the fallback.
bool traceReflection(vec3 origin, vec3 direction, float tMax, out vec3 hitColor, out float hitDistance) {
    hitDistance = tMax;
    // Solid scene objects plus the selected tree reflection representation.
    rayQueryInitializeEXT(rayQuery, sceneTLAS, gl_RayFlagsOpaqueEXT, 0x09, origin, 0.001, direction,
                           tMax);
    while (rayQueryProceedEXT(rayQuery)) {}
    if (rayQueryGetIntersectionTypeEXT(rayQuery, true) == gl_RayQueryCommittedIntersectionNoneEXT) {
        return false;
    }

    vec3 positions[3];
    rayQueryGetIntersectionTriangleVertexPositionsEXT(rayQuery, true, positions);
    mat4x3 objectToWorld = rayQueryGetIntersectionObjectToWorldEXT(rayQuery, true);
    vec3 p0 = objectToWorld * vec4(positions[0], 1.0);
    vec3 p1 = objectToWorld * vec4(positions[1], 1.0);
    vec3 p2 = objectToWorld * vec4(positions[2], 1.0);
    vec3 hitNormal = normalize(cross(p1 - p0, p2 - p0));

    vec3 toLight = normalize(-frame.lightDir.xyz);
    float diffuse = max(dot(hitNormal, toLight), 0.0);
    // Each kind of object's average colour, so trees reflect green and banks
    // as grass, lit by which way the hit face points.
    uint material = uint(rayQueryGetIntersectionInstanceCustomIndexEXT(rayQuery, true));
    hitColor = indirectHitAlbedo(material) * (skyAmbientTint(hitNormal) * frame.ambientColor.w +
                            frame.sunColor.rgb * frame.sunColor.w * diffuse);
    hitDistance = rayQueryGetIntersectionTEXT(rayQuery, true);
    return true;
}

// Cheap, texture-free per-pixel pseudo-random value for jittering shadow/AO
// rays without a fixed sampling pattern (which would band/tile visibly).
float interleavedGradientNoise(vec2 pixel) {
    return fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715))));
}

// Continuous value noise for terrain/material variation.
vec4 groundColour(float layer, vec2 uv, vec2 dx, vec2 dy, float scale) {
    return textureGrad(groundColourTex, vec3(uv * scale, layer), dx * scale, dy * scale);
}

// Height gradient (xy) and roughness (z).
vec3 groundSurface(float layer, vec2 uv, vec2 dx, vec2 dy, float scale) {
    vec3 s = textureGrad(groundSurfaceTex, vec3(uv * scale, layer), dx * scale, dy * scale).rgb;
    return vec3(s.xy * 2.0 - 1.0, s.z);
}

// Turns a height gradient along U and V into one in world space, using the
// screen to find which way they run. Works for any mapping and any pose.
vec3 surfaceGradient(vec3 normal, vec2 uv, vec2 slope) {
    vec3 px = dFdx(fragWorldPos), py = dFdy(fragWorldPos);
    vec2 ux = dFdx(uv), uy = dFdy(uv);
    vec3 a = cross(py, normal), b = cross(normal, px);
    vec3 alongU = a * ux.x + b * uy.x, alongV = a * ux.y + b * uy.y;
    float turn = dot(px, a) < 0.0 ? -1.0 : 1.0;
    return turn * (alongU * inversesqrt(max(dot(alongU, alongU), 1e-20)) * slope.x +
                   alongV * inversesqrt(max(dot(alongV, alongV), 1e-20)) * slope.y);
}

// Coverage of material b over a: the higher surface wins inside a transition.
// Always 0 at amount 0 and 1 at amount 1, whatever the heights.
float heightMix(float a, float b, float amount, float softness) {
    return smoothstep(-softness, softness, (b - a) * 0.5 + (amount * 2.0 - 1.0) * (0.5 + softness));
}

#include "ground_cover.glsl"

// Value noise through a solid, for what covers one from every side. Its own hash:
// hash21 runs in streaks, which shows on a coat of one colour.
float hash31(vec3 p) {
    p = fract(p * 0.1031);
    p += dot(p, p.zyx + 31.32);
    return fract((p.x + p.y) * p.z);
}
float solidNoise(vec3 p) {
    vec3 i = floor(p), f = p - i;
    f = f * f * (3.0 - 2.0 * f);
    vec4 low = vec4(hash31(i), hash31(i + vec3(1, 0, 0)), hash31(i + vec3(0, 1, 0)), hash31(i + vec3(1, 1, 0)));
    vec4 high = vec4(hash31(i + vec3(0, 0, 1)), hash31(i + vec3(1, 0, 1)), hash31(i + vec3(0, 1, 1)), hash31(i + vec3(1, 1, 1)));
    vec4 n = mix(low, high, f.z);
    vec2 row = mix(n.xz, n.yw, f.x);
    return mix(row.x, row.y, f.y);
}
#include "fields.glsl"

// Slope of a lake's wind ripples at a point (xy), and how much ripple is too
// fine to draw at this pixel size (z). Waves run within a wide fan around the
// wind, each at the speed its length gives it in nature.
const int kWaterWaves = 8;
const vec4 kWaterWave[kWaterWaves] = vec4[](  // direction, length in metres, slope
    vec4(0.94, 0.34, 3.10, 0.012), vec4(0.62, 0.78, 2.05, 0.013), vec4(0.99, -0.17, 1.37, 0.014),
    vec4(0.31, 0.95, 0.93, 0.013), vec4(0.77, -0.64, 0.66, 0.014), vec4(0.85, 0.52, 0.47, 0.014),
    vec4(0.10, 0.99, 0.34, 0.012), vec4(0.98, -0.20, 0.25, 0.012));
vec3 waterRipples(vec2 p, float time, float pixel) {
    // Bend the crests and let gusts ruffle some patches more than others.
    vec2 bend = vec2(valueNoise2D(p * 0.31 + time * 0.05), valueNoise2D(p * 0.27 + vec2(41.7, 9.2) - time * 0.04));
    float gust = 0.35 + 0.95 * smoothstep(0.25, 0.75, valueNoise2D(p * 0.055 + vec2(time * 0.06, 71.3)));
    p += bend * 1.1;
    vec3 sum = vec3(0.0);
    for (int i = 0; i < kWaterWaves; ++i) {
        vec4 wave = kWaterWave[i];
        float k = 6.2831853 / wave.z;
        float drawn = 1.0 - smoothstep(0.20, 0.45, pixel / wave.z);
        sum.xy += wave.xy * (wave.w * drawn * cos(dot(p, wave.xy) * k - sqrt(9.81 * k) * time + float(i) * 2.4));
        sum.z += wave.w * (1.0 - drawn);
    }
    return sum * gust;
}

// Slow shared cloud drift, in texture UV per second of wind time. Added
// identically to the visible sky's lookup (skyColor) and the ground shadow
// projection (cloudShadow), so passing shade always tracks the drawn cloud
// field exactly. Blows the way Wind.h does, (0.8, 0.6); ~1 world unit of shadow travel per second -- ambient
// motion, not weather-front speed.
//
// Must be an exact multiple of 1/6400 (Application.cpp's windTime.x wrap
// period) in each component, or the two modes disagree: this term is a
// LINEAR function of a value (frame.windTime.x) that itself wraps back to
// 0 every 6400 seconds of active play. If 6400 * kCloudDrift isn't a whole
// number of texture tiles, the UV offset at t=6400 lands somewhere other
// than its t=0 value, and both the sky and the ground cloud-shadow pattern
// visibly snap backward at that instant -- reported 2026-09-20 as "the
// cloud animation resets". 24/6400 and 18/6400 are whole-tile counts that
// lie exactly along the wind at the original speed, possible once the wrap
// period was widened to 6400 (50x128) specifically to give that resolution
// -- see the wrap's own comment in Application.cpp.
const vec2 kCloudDrift = vec2(24.0 / 6400.0, 18.0 / 6400.0);

// One environment evaluation for both visible sky and reflection misses.
// Colour is linear here; the final surface/sky output is tonemapped once.
vec3 skyColor(vec3 dir) {
    vec3 color = skyGradient(dir);
    // Identical directional mapping and mip choice for raster sky and
    // reflection misses. Fade clouds into horizon haze before the projection
    // becomes singular. No per-fragment FBM or additional ray queries.
    vec2 uv = dir.xz / max(dir.y, 0.08) * frame.atmosphere.z - frame.windTime.x * kCloudDrift;
    float density = textureLod(environmentClouds, uv, 1.0).a;
    float cloudAlpha = smoothstep(frame.cloudColor.w, frame.cloudColor.w + 0.19, density)
                       * smoothstep(0.08, 0.18, dir.y);
    vec3 toSun = normalize(-frame.lightDir.xyz);
    float sunAlignment = max(dot(dir, toSun), 0.0);
    color += frame.sunColor.rgb * frame.sunColor.w * pow(sunAlignment, 48.0) * 0.10;
    float disk = smoothstep(cos(frame.atmosphere.w * 1.2), cos(frame.atmosphere.w), sunAlignment);
    color += frame.sunColor.rgb * frame.sunColor.w * disk * 4.0;
    vec3 cloudLight = mix(frame.skyHorizon.rgb * 0.70, frame.cloudColor.rgb,
                          1.0 - smoothstep(0.58, 0.86, density));
    cloudLight *= mix(vec3(1.0), frame.sunColor.rgb, sunAlignment * 0.4);
    return mix(color, cloudLight, cloudAlpha);
}

// What a surface reflects: skyColor above and sunlit grass below, blurred to
// suit its roughness. The sky is a formula, so the blur is one too. The sun is
// left out, as evaluateGGX adds its highlight.
vec3 environmentLight(vec3 dir, float roughness) {
    float blur = roughness * roughness;
    // A rough surface sees a band of heights rather than one.
    float height = pow(mix(clamp(dir.y, 0.0, 1.0), 0.5, blur * 0.6), 0.42);
    vec3 sky = mix(frame.skyHorizon.rgb, frame.skyZenith.rgb, height);
    vec2 uv = dir.xz / max(dir.y, 0.08) * frame.atmosphere.z - frame.windTime.x * kCloudDrift;
    float density = textureLod(environmentClouds, uv, 1.0 + 5.0 * roughness).a;
    float soft = 0.15 * roughness;
    const float kMeanCover = 0.20;  // of CloudTextureGenerator at this threshold
    float cover = mix(smoothstep(frame.cloudColor.w - soft, frame.cloudColor.w + 0.19 + soft, density), kMeanCover, blur) *
                  smoothstep(0.08 - blur * 0.4, 0.18 + blur * 0.4, dir.y);
    // Part way to grey, as skyAmbientTint is, or bare steel turns navy blue.
    sky = mix(vec3(dot(sky, vec3(0.299, 0.587, 0.114))) * vec3(1.06, 1.0, 0.94), sky, 0.6);
    sky = mix(sky, frame.cloudColor.rgb * 0.85, cover);
    float sunHeight = max(normalize(-frame.lightDir.xyz).y, 0.0);
    // Much of what lies below is in the object's own shade, or is the object.
    vec3 grass = 0.7 * mix(vec3(0.095), indirectHitAlbedo(1u), 0.7) * (frame.sunColor.rgb * frame.sunColor.w * sunHeight +
                                          frame.ambientColor.rgb * frame.ambientColor.w);
    // Trees and hills stand a little above the horizon.
    return mix(grass, sky, smoothstep(-0.04 - blur, 0.10 + blur, dir.y));
}

// Cloud shadows: project the shaded point along the sun direction onto a
// virtual cloud layer and sample the same cloud texture/coverage threshold
// the sky dome draws with. One textureLod of the already-bound cloud
// texture per fragment -- no rays, no extra bindings.
//
// WORLD-anchored, deliberately unlike skyColor's camera-anchored direction
// mapping: an earlier version subtracted frame.cameraPos.xz here to match
// the dome's projection exactly, and since the chase camera follows the
// tank, driving dragged the entire shade pattern across the ground with
// the vehicle -- shade read as attached to the tank, not the sky. Ground
// shadows must stay fixed in the world and move only with the wind drift;
// the resulting slow sky-to-shadow misregistration as the camera travels
// is imperceptible (the dome's clouds are effectively at infinity and no
// specific cloud/shadow pair can be visually matched anyway).
// Fixed world height of the virtual shadow-casting layer. Deliberately
// lower than the dome reads visually: one cloud mass spans ~0.2 UV of the
// texture, so the plane height sets the shadow feature size on the ground
// (~0.2*H/0.25 world units). At 90 a single shade patch covered ~70 units
// -- reading as a vignette on the whole map rather than passing cloud
// shade; 55 gives a few distinct ~45-unit patches across the play area.
const float kCloudPlaneHeight = 55.0;
const float kCloudShadowStrength = 0.6;
float cloudShadow(vec3 worldPos) {
    vec3 toSun = normalize(-frame.lightDir.xyz);
    // Fixed world height for the plane too (not camera-relative): terrain
    // relief is a few units against a 55-unit layer, so this stays a simple
    // constant without the camera's height dragging the projection around.
    float t = (kCloudPlaneHeight - worldPos.y) / max(toSun.y, 0.15);
    vec2 planePoint = worldPos.xz + toSun.xz * t;
    vec2 uv = planePoint / kCloudPlaneHeight * frame.atmosphere.z -
              frame.windTime.x * kCloudDrift;
    // Same mip as skyColor's visible clouds -- a coarser mip averaged the
    // density field toward its mean BEFORE the coverage threshold, which
    // erased exactly the peaks the threshold is looking for and left almost
    // no shadow at all. Softness comes from the wider smoothstep instead:
    // ground shade ramps in across the cloud's fringe rather than tracing
    // its drawn edge hard.
    float density = textureLod(environmentClouds, uv, 1.0).a;
    float cover = smoothstep(frame.cloudColor.w - 0.08, frame.cloudColor.w + 0.22, density);
    return 1.0 - cover * kCloudShadowStrength;
}

// Reimplements TrackTextureGenerator's tread-link ridge pattern as a
// procedural [0,1] height field (not sampled from the actual texture) --
// Needed because the real texture's own
// brown-on-brown color contrast is too low (~0.07 out of 1.0 in luminance)
// to give a usable bump signal, and any signal derived from a filtered/
// mipped/anisotropically-sampled texture read would vary with viewing
// distance anyway. uv.y here is the plain [0,1] mesh UV (see Mesh::quad);
// TrackTextureGenerator's own v spans [-1,1] instead, but fract() makes the
// period/phase match regardless -- see the derivation in the call site.
float trackHeightField(vec2 uv) {
    return smoothstep(0.42, 0.58, fract(uv.y * 12.0 + 0.5));
}

// Fine per-pixel specular variation for the tank -- reads as scratches/
// micro-imperfections in the paint or brushed-metal grain, giving the
// specular highlight real texture instead of one flat value per part. Uses
// fragUV directly: for the tank this is Tank::load's own synthetic
// per-axis triplanar projection (stable in the model's local space, not a
// real UV unwrap -- see its comment), so the pattern rides along with the
// hull through rotation/movement. Two well-separated octaves of plain
// value noise (deliberately not a regular grid -- an earlier version of
// this used a seam grid instead and it read as an obviously artificial
// checkerboard at normal viewing distance) so it doesn't look like one
// obviously repeating cell size either.
float tankSpecularGrain(vec2 uv) {
    return valueNoise2D(uv * 35.0 + vec2(7.3, 91.1)) * 0.6 +
           valueNoise2D(uv * 90.0 + vec2(41.2, 3.9)) * 0.4;
}

// Orthonormal basis around `n`, used to jitter a ray direction within a
// small cone (soft shadows) or hemisphere (AO) instead of a single fixed
// direction.
void buildBasis(vec3 n, out vec3 t, out vec3 b) {
    vec3 up = abs(n.y) < 0.999 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    t = normalize(cross(up, n));
    b = cross(n, t);
}

const int kShadowSamples = 3;
// Extra rays spent only on pixels the first kShadowSamples already show to
// be in a penumbra (partially occluded) -- that's where few-sample noise is
// actually visible as dithered/jittering edges; a fully-lit or
// fully-shadowed pixel already reads as a clean flat value from
// kShadowSamples alone; and it's a small fraction of the screen (a thin band
// along each shadow boundary), so spending more rays there barely affects
// overall cost while cleaning up exactly the noisy region.
const int kShadowEdgeExtraSamples = 5;
// Angular radius of the sun disc the shadow rays sample, in radians. The
// real sun subtends about 0.0093 rad across, i.e. a 0.00465 radius, so the
// old 0.05 was over ten times life size: a tree crown 12m up cast a metre-
// wide penumbra where the reference photographs show under 15cm, which is
// why canopy shadows read as soft grey smudges rather than the dappled,
// clearly-edged shapes in those photos. Now close to life size: with the
// real LOD1 leaf mesh as the canopy occluder (Application's
// treeLeafShadowBLAS_) and the spatial history blur below removed, a
// near-physical cone is what makes the dappling through a crown resolve as
// individual leaf-sized patches of light rather than a soft wash --
// matched side by side against the PCSS cascades at 0.006, where the two
// are hard to tell apart (see out/rt-compare/filter-zoom.png, 20 Sep).
const float kConeAngle = 0.006;
// Foliage's own cone stays wider than the solid one -- a crown really is a
// fuzzy, many-gapped occluder, so its penumbra is genuinely broader than the
// sun's disc alone would give -- but 0.16 (9 degrees) was smearing a whole
// canopy's worth of structure into one flat average. The leaf ray count in
// main() went up at the same time, which is what lets a cone this tight
// resolve dappling instead of stippling it.
const float kFoliageConeAngle = 0.035;
const float kFoliageTransmission = 0.05;

// Match AccelerationStructure::Instance masks. Solid occluders keep their
// narrow sun cone. Foliage has a separate, wider cone and partial
// transmission.
//
// Returns the two factors SEPARATELY (x: solid visibility, y: canopy
// occlusion FRACTION -- 0 open sky, 1 every leaf ray blocked) rather than
// pre-multiplied, because they get temporally smoothed independently in
// main() -- see that block's comment for why a combined value can't be
// filtered with one policy.
//
// y is deliberately the raw occluded-ray fraction, not a transmission: the
// extinction curve that turns it into one (foliageTransmission below) is
// convex, so exponentiating per frame and *then* averaging is not the same
// as averaging and then exponentiating -- by Jensen's inequality the former
// is biased bright, and with only a handful of leaf rays per frame that bias
// is large. Accumulating the linear fraction and shaping it once, after the
// temporal blend in main(), removes the bias entirely.
vec2 traceSoftShadow(vec3 origin, vec3 lightDir, float tMax, float noiseSeed,
                     int sampleCount, int edgeExtraSamples, int leafSampleCount) {
    vec3 t, b;
    buildBasis(lightDir, t, b);

    float sum = 0.0;
    for (int i = 0; i < sampleCount; ++i) {
        float u1 = fract(noiseSeed + float(i) * 0.6180339887);
        float u2 = fract(noiseSeed * 1.618 + float(i) * 0.3819660113);
        float angle = u1 * 6.2831853;
        float radius = kConeAngle * sqrt(u2);
        vec3 direction = normalize(lightDir + radius * (cos(angle) * t + sin(angle) * b));
        sum += traceShadow(origin, direction, tMax, frame.treeShadowParams.x > .5 ? 0x01u : 0x07u);
    }
    float solidVisibility = sum / float(sampleCount);
    if (solidVisibility > 0.001 && solidVisibility < 0.999) {
        int totalSamples = sampleCount + edgeExtraSamples;
        for (int i = sampleCount; i < totalSamples; ++i) {
            float u1 = fract(noiseSeed + float(i) * 0.6180339887);
            float u2 = fract(noiseSeed * 1.618 + float(i) * 0.3819660113);
            float angle = u1 * 6.2831853;
            float radius = kConeAngle * sqrt(u2);
            vec3 direction = normalize(lightDir + radius * (cos(angle) * t + sin(angle) * b));
            sum += traceShadow(origin, direction, tMax, frame.treeShadowParams.x > .5 ? 0x01u : 0x07u);
        }
        solidVisibility = sum / float(totalSamples);
    }
    // Tree crowns are traced as OPAQUE solid occluders above (mask 0x07:
    // solid | foliage hull | bark), through the same tight sun cone and
    // penumbra edge refinement as every other caster. This is the approach
    // the original ray-traced shadows used (30 Aug - 3 Sep 2026, when the
    // leaf meshes themselves sat in the TLAS) and it produced by far the
    // most readable tree shade: crisp lobed outlines with real gaps of light
    // through the canopy. The separate transmissive leaf loop below was
    // added with the voxel trees, whose sparse inset spray proxies could not
    // be traced as solid without vanishing; with the crown hull
    // (treeLeafShadowBLAS_) as the occluder that compensation is no longer
    // needed, and dropping it also removes ~10 rays per pixel (65 -> 35 ms
    // on the A370M trees view). Kept compiled for the extinction experiment
    // it documents; nothing reaches it in either mode.
    return vec2(solidVisibility, 0.0);

    // Foliage occlusion is irrelevant when a solid occluder already blocks
    // everything -- skip its rays. Its history simply holds at whatever it
    // last read while this stays true; harmless since the product with
    // solidVisibility reads as full shadow regardless, and it resumes
    // updating the moment solid visibility recovers.
    if (solidVisibility < 0.001) return vec2(0.0, 0.0);

    // Two canopy samples keep the broad penumbra from becoming stippled at
    // range, where temporal accumulation fills in the remaining coverage;
    // up close a wrong canopy estimate is both larger on screen and slower
    // to converge (more pixels, so more frames before every one of them has
    // resampled), so a couple of extra rays there are worth the cost. Don't
    // duplicate these for every solid edge ray.
    float leafVisibility = 0.0;
    for (int i = 0; i < leafSampleCount; ++i) {
        float leafAngle = fract(noiseSeed + 0.37 + float(i) * 0.5) * 6.2831853;
        float leafRadius = kFoliageConeAngle * sqrt(fract(noiseSeed * 1.618 + 0.71 + float(i) * 0.5));
        vec3 leafDir = normalize(lightDir + leafRadius * (cos(leafAngle) * t + sin(leafAngle) * b));
        leafVisibility += traceShadow(origin, leafDir, tMax, 0x02u);
    }
    // No cap on the miss fraction here: traceSoftShadow runs for every
    // shaded point in the scene, including ground with no tree anywhere
    // near it, where every leaf-masked sample is a guaranteed miss. Capping
    // that "fully open" case below 1.0 (an earlier version of this code did,
    // to compensate for the sparse/conservative leaf proxy undersampling
    // real occlusion near a tree) silently darkened the entire scene by a
    // flat amount, not just the ground under canopies -- the opposite of
    // making canopy shadow more visible, since it shrinks the contrast
    // between shadowed and unshadowed ground instead of widening it.
    //
    float avgVisibility = leafVisibility / float(leafSampleCount);
    return vec2(solidVisibility, 1.0 - avgVisibility);
}

// Canopy occlusion fraction -> sunlight transmission.
//
// The leaf proxy the rays above hit is a deliberately CONSERVATIVE stand-in
// for the real crown: one small octahedron per leaf spray, each shrunk until
// it fits strictly inside that spray's voxel occupancy (see
// appendLeafSprayProxy in Mesh.cpp, and the containment assertions in
// TreeMeshTest). Its silhouette is therefore only a fraction of the foliage
// actually there -- an octahedron inscribed at 0.4-0.6 of a spray's radii
// projects well under a third of that spray's own outline, before counting
// the gaps left between sprays. A point standing in genuine full canopy
// shade sees a hit rate around a third to a half, not 1.0.
//
// Treating that hit rate as if it were literal coverage (the old code
// mapped it through a smoothstep and lerped to full sun) is what left tree
// shade reading as a faint grey tint: a third of the rays blocked came out
// near 0.7 transmission, where the reference photographs show shaded turf
// receiving more like 0.1-0.2 of full sun.
//
// Beer-Lambert instead. The ray hit rate is a sample of optical depth
// rather than of coverage, so the honest mapping is exponential, and the
// proxy's known under-representation lands in one place -- the extinction
// coefficient -- rather than being spread across a hand-shaped curve.
// kFoliageExtinction is set so a fully-blocked reading goes essentially
// black (exp(-5.5) ~ 0.004, floored at kFoliageTransmission) while the
// ~0.35 hit rate typical of real crown shade lands near 0.15. Both anchor
// cases stay exact: open sky (0 hits) is untouched full sun.
// Retuned from 5.5 once the occluder became the crown hull (see
// Application's treeLeafShadowBLAS_): a hit rate now approximates real
// coverage, so full coverage should land at a real canopy's ~0.1
// transmission (exp(-2.3)), not at black.
const float kFoliageExtinction = 2.3;
float foliageTransmission(float occlusionFraction) {
    return max(exp(-kFoliageExtinction * clamp(occlusionFraction, 0.0, 1.0)),
               kFoliageTransmission);
}

const int kAOSamples = 4;
// Short rays: contact shadows, not scene-wide occlusion. Kept tight
// deliberately -- a wider radius means the tank's hull stays a genuine,
// correct occluder for any ground point within range long after it visually
// looks like the tank has driven past that point, which reads exactly like
// a temporal-filter ghost/trail even though it isn't one (tuning the blend
// alpha further made no difference for exactly this reason).
const float kAORadius = 0.35;
const float kAOStrength = 0.55; // how much a fully-occluded point can darken ambient -- pushed
                                 // back up (0.35 read as barely-there); the extra samples above
                                 // keep the per-frame noise-only swing small enough for the
                                 // dead-zone blend below to still tell it apart from a real change
// Cosine-weighted hemisphere sample around `n` -- standard importance
// sampling for a diffuse (Lambertian) AO/GI estimate, so more samples land
// near the normal (where they matter most) than near the horizon.
vec3 cosineSampleHemisphere(vec3 n, float u1, float u2) {
    float r = sqrt(u1);
    float theta = 6.2831853 * u2;
    float x = r * cos(theta);
    float y = r * sin(theta);
    float z = sqrt(max(0.0, 1.0 - u1));
    vec3 t, b;
    buildBasis(n, t, b);
    return normalize(x * t + y * b + z * n);
}

// Whether a sun ray or a contact ray from here could hit anything solid. Over most
// of the ground neither can, and leaving them out there changes nothing.
void solidsInReach(vec3 from, vec3 toLight, out bool sun, out bool contact) {
    vec2 fixedSolids = textureLod(solidReachTex, from.xz / kSolidReachWidth + 0.5, 0.0).rg;
    sun = fixedSolids.r > 0.0 || frame.rayBudget.y < 0.0;
    contact = fixedSolids.g > 0.0 || frame.rayBudget.y < 0.0;
    for (int i = 0; i < int(frame.rayBudget.y); ++i) {
        vec3 to = frame.movingSolids[i].xyz - from;
        float radius = frame.movingSolids[i].w, along = dot(to, toLight), away = dot(to, to);
        // The sun is a disc, so its shadows widen with distance.
        float wide = radius + max(along, 0.0) * kConeAngle;
        sun = sun || (along > -radius && away - along * along < wide * wide);
        contact = contact || away < (radius + kAORadius) * (radius + kAORadius);
    }
}

float traceAO(vec3 origin, vec3 normal, float seedBase, int sampleCount, float radius, float strength) {
    if (sampleCount <= 0) return 1.0;
    float occlusion = 0.0;
    for (int i = 0; i < sampleCount; ++i) {
        // Different irrational offsets than the shadow jitter's, so the two
        // don't end up correlated (same seedBase, different sample set).
        float u1 = fract(seedBase + float(i) * 0.7548776662);
        float u2 = fract(seedBase * 1.3247179572 + float(i) * 0.5698402910);
        vec3 sampleDir = cosineSampleHemisphere(normal, u1, u2);
        occlusion += 1.0 - traceShadow(origin, sampleDir, radius, 0x07u);
    }
    return 1.0 - strength * (occlusion / float(sampleCount));
}

// ---------------------------------------------------------------------------
// One-bounce indirect lighting (the "GI mode", frame.skyZenith.w).
//
// Replaces the analytic ambient term with a real cosine-weighted hemisphere
// gather: each ray that escapes returns the sky's radiance in that direction
// (so sky occlusion by a crown or a wall is measured, not guessed), and each
// ray that lands on geometry returns that surface's sun-lit radiance -- its
// approximate albedo times the direct sun it receives, decided by a second
// shadow ray from the hit point. That second ray is what makes this a real
// bounce rather than a tinted AO: ground next to a sunlit lawn receives warm
// green bounce, ground under the same tree's shadow does not, because the
// hit points there are themselves in shade.
//
// This is exactly the term the reference photographs were missing from the
// analytic model. Their shaded turf is a cool but clearly *green* colour with
// far more red in it than sky light alone can supply; that red is sunlit
// grass a few metres away bouncing into the shade.

// Radiance of the sky along an escaping ray. skyGradient is the dome's
// colour as *drawn*; scaled here so that a flat, unoccluded surface gathers
// the same total fill the analytic ambient term (skyAmbientTint *
// ambientColor.w) gave it -- the whole scene's exposure was calibrated
// against that level, and the point of this term is to redistribute the
// fill by visibility and colour, not to change its overall amount. The
// denominator is skyGradient's cosine-weighted hemisphere mean for an
// up-facing normal (see skyAmbientTint's comment for that 0.83).
//
// Colour is tinted the same way skyAmbientTint tints the analytic fill --
// only kSkyTintStrength of the way from ambientColor's tone toward the
// dome's own colour -- not taken raw from skyGradient. The first version
// used the raw dome colour and cooled the entire scene: shaded turf lost
// red (R/G 0.37 -> 0.29 against the reference photos' ~0.47) and even
// sunlit midtones picked up blue. That is the same finding skyAmbientTint's
// comment records for the analytic term: the drawn dome is a saturated
// zenith-to-horizon gradient, but the light a surface actually receives is
// washed by the sun's aureole and horizon haze and is far less blue.
vec3 skyRadiance(vec3 dir) {
    const vec3 luma = vec3(0.299, 0.587, 0.114);
    float baseLuma = dot(frame.ambientColor.rgb, luma);
    vec3 hemisphereMean = mix(frame.skyHorizon.rgb, frame.skyZenith.rgb, 0.83);
    // Directional brightness: this direction's share of the dome relative to
    // the hemisphere mean, so a ray toward the bright horizon band gathers
    // more than one toward the dark zenith, at unchanged total.
    float directional = dot(skyGradient(dir), luma) / max(dot(hemisphereMean, luma), 0.001);
    // Chroma: the dome colour luma-matched to ambientColor, then blended
    // back toward ambientColor by the shared tint strength.
    vec3 skyChroma = skyGradient(dir) * (baseLuma / max(dot(skyGradient(dir), luma), 0.001));
    vec3 tinted = mix(frame.ambientColor.rgb, skyChroma, kSkyTintStrength);
    return tinted * directional * frame.ambientColor.w;
}

// How far a bounce ray looks before treating the direction as open. Well
// past contact range so a crown 15m overhead still registers as sky
// occlusion, but bounded: what matters for bounce is nearby sunlit ground,
// and the far field is what the horizon fallback below stands in for.
const float kIndirectRange = 30.0;
// Fraction of direct sun a thin leaf passes to its underside as a warm
// glow -- lets the underside of a canopy read as lit foliage rather than a
// black ceiling when a bounce ray hits it from below.
const float kLeafUndersideTransmit = 0.40;
// Diffuse skylight a crown passes through to the ground beneath it. The hull
// the gather rays hit is opaque, but a real canopy is not: leaves transmit a
// good fraction of the sky above them, green-shifted, and that is most of
// the light in a tree's shade on an overcast-bright day. Without this term
// deep shade under the copse measured ~0.10 of sunlit turf against the
// reference photos' ~0.15, and read as a grey-black pit rather than shade.
const float kCanopySkyTransmit = 0.60;
const vec3 kCanopyTransmitTint = vec3(0.72, 1.0, 0.55);

#ifdef GLOBAL_ILLUMINATION
// Structured as two sequential passes over a small fixed-size hit list
// rather than one loop that traces a bounce ray and then immediately a
// shadow ray from its hit point. The one-loop form has two rayQueryEXT
// objects live at the same time, and on the Intel driver that made the
// WHOLE shader ~30x slower for every pixel -- including pixels that never
// took this branch. With the phases separated, each loop body holds
// exactly one query, like every other trace helper in this file.
const int kMaxIndirectSamples = 4;

// The n-th of a sequence of points that fills a square evenly however many are taken
// (Roberts' R2), so each frame's rays go where earlier frames' did not.
vec2 indirectPoint(vec2 start, int n) {
    return fract(start + float(n) * vec2(0.7548776662, 0.5698402910));
}

const float kLaterBounces = 1.6;
// What a bounce ray sees the ground as: the mixture of grasses growing there.
vec3 indirectAlbedoAt(uint material, vec3 position) {
    // With what later bounces would add, which are not followed.
    vec3 albedo = indirectHitAlbedo(material) * kLaterBounces;
    if (material == 1u && max(abs(position.x), abs(position.z)) < 0.5 * kTerrainWorldSize)
        albedo *= swardAt(position.xz).tint;
    return albedo;
}

// start: where in the sequence's square this pixel begins; first: how many of its
// points have been used. SECOND_BOUNCE follows the light back one more surface.
vec3 traceIndirect(vec3 origin, vec3 normal, vec2 start, int first, int sampleCount) {
    vec3 toLight = normalize(-frame.lightDir.xyz);
    sampleCount = min(sampleCount, kMaxIndirectSamples);

    // Phase 1: hemisphere rays. Escapes are resolved immediately; hits are
    // recorded for phase 2.
    vec3 sum = vec3(0.0);
    vec3 hitPos[kMaxIndirectSamples];
    vec3 hitNormal[kMaxIndirectSamples];
    vec3 hitAlbedo[kMaxIndirectSamples];
    float hitLeaf[kMaxIndirectSamples];
    bool hit[kMaxIndirectSamples];
    for (int i = 0; i < kMaxIndirectSamples; ++i) {
        hit[i] = false;
        if (i >= sampleCount) continue;
        vec2 u = indirectPoint(start, first + i);
        vec3 dir = cosineSampleHemisphere(normal, u.x, u.y);

        rayQueryInitializeEXT(rayQuery, sceneTLAS, gl_RayFlagsOpaqueEXT, 0x07u, origin, 0.001, dir,
                              kIndirectRange);
        while (rayQueryProceedEXT(rayQuery)) {}
        if (rayQueryGetIntersectionTypeEXT(rayQuery, true) == gl_RayQueryCommittedIntersectionNoneEXT) {
            if (dir.y >= 0.0) {
                sum += skyRadiance(dir);
            } else {
                // Escaped downward: distant open ground beyond the range.
                // Treat it as flat sunlit grass under this same sky.
                sum += indirectHitAlbedo(1u) *
                       (frame.sunColor.rgb * frame.sunColor.w * max(toLight.y, 0.0) +
                        skyAmbientTint(vec3(0.0, 1.0, 0.0)) * frame.ambientColor.w);
            }
            continue;
        }
        vec3 positions[3];
        rayQueryGetIntersectionTriangleVertexPositionsEXT(rayQuery, true, positions);
        mat4x3 objectToWorld = rayQueryGetIntersectionObjectToWorldEXT(rayQuery, true);
        vec3 p0 = objectToWorld * vec4(positions[0], 1.0);
        vec3 p1 = objectToWorld * vec4(positions[1], 1.0);
        vec3 p2 = objectToWorld * vec4(positions[2], 1.0);
        vec3 n = normalize(cross(p1 - p0, p2 - p0));
        // Face the surface toward the arriving ray: the triangle winding of
        // a hull or a leaf lamina says nothing about which side we came from.
        if (dot(n, dir) > 0.0) n = -n;
        uint material = uint(rayQueryGetIntersectionInstanceCustomIndexEXT(rayQuery, true));
        hit[i] = true;
        hitPos[i] = origin + dir * rayQueryGetIntersectionTEXT(rayQuery, true);
        hitNormal[i] = n;
        hitAlbedo[i] = indirectAlbedoAt(material, hitPos[i]);
        hitLeaf[i] = material == 2u ? 1.0 : 0.0;
        // Sky seen through a crown, attenuated -- see kCanopySkyTransmit.
        if (material == 2u && dir.y > 0.0)
            sum += skyRadiance(dir) * kCanopySkyTransmit * kCanopyTransmitTint;
    }

    // Between them: what light reaches each hit from everything else. One more ray says
    // whether that is sky or another surface; otherwise assume open sky.
    vec3 hitFill[kMaxIndirectSamples];
    for (int i = 0; i < kMaxIndirectSamples; ++i) {
        hitFill[i] = vec3(0.0);
        if (!hit[i]) continue;
        hitFill[i] = skyAmbientTint(hitNormal[i]) * frame.ambientColor.w;
#ifdef SECOND_BOUNCE
        vec2 u = indirectPoint(start.yx + 0.37, first + i);
        vec3 dir = cosineSampleHemisphere(hitNormal[i], u.x, u.y);
        rayQueryInitializeEXT(rayQuery, sceneTLAS, gl_RayFlagsOpaqueEXT, 0x07u, hitPos[i] + hitNormal[i] * 0.02,
                              0.001, dir, kIndirectRange);
        while (rayQueryProceedEXT(rayQuery)) {}
        if (rayQueryGetIntersectionTypeEXT(rayQuery, true) == gl_RayQueryCommittedIntersectionNoneEXT) {
            hitFill[i] = dir.y >= 0.0 ? skyRadiance(dir)
                       : indirectHitAlbedo(1u) * (frame.sunColor.rgb * frame.sunColor.w * max(toLight.y, 0.0) + hitFill[i]);
        } else {
            // No more rays from here: ground is mostly in the sun, and other things about
            // half of the time.
            uint material = uint(rayQueryGetIntersectionInstanceCustomIndexEXT(rayQuery, true));
            vec3 sun = frame.sunColor.rgb * frame.sunColor.w * max(toLight.y, 0.0);
            vec3 there = indirectAlbedoAt(material, hitPos[i] + dir * rayQueryGetIntersectionTEXT(rayQuery, true)) *
                         (sun * (material == 1u ? 0.6 : 0.3) + hitFill[i] * 0.6);
            if (material == 2u && dir.y > 0.0) there += skyRadiance(dir) * kCanopySkyTransmit * kCanopyTransmitTint;
            hitFill[i] = there;
        }
#endif
    }

    // Phase 2: shade each hit point -- N.L, then a shadow ray to find out
    // whether it is actually lit. Skipped when the point faces away from
    // the sun; the answer is already zero.
    for (int i = 0; i < kMaxIndirectSamples; ++i) {
        if (!hit[i]) continue;
        float ndl = max(dot(hitNormal[i], toLight), 0.0);
        float lit = ndl > 0.0 ? traceShadow(hitPos[i] + hitNormal[i] * 0.02, toLight, 500.0, 0x07u) : 0.0;
        vec3 direct = frame.sunColor.rgb * frame.sunColor.w * ndl * lit;
        // Thin foliage seen from below: sunlight on the far side leaks
        // through as a warm glow. The canopy above is its own occluder here,
        // so no shadow ray is needed for this part.
        direct += hitLeaf[i] * frame.sunColor.rgb * frame.sunColor.w * kLeafUndersideTransmit *
                  max(dot(-hitNormal[i], toLight), 0.0);
        sum += hitAlbedo[i] * (direct + hitFill[i]);
    }
    return sum / float(sampleCount);
}
#endif  // GLOBAL_ILLUMINATION

// This shader writes raw linear HDR color (no tonemap, no exposure) into a
// ResolveTarget; shaders/tonemap.frag is now the single place that maps the
// resolved HDR scene down to the swapchain's sRGB output. See that file's
// comment for why (highlight clipping on an 8-bit target) and the ACES
// curve itself, both moved there from here.

const float kPi = 3.14159265359;

// Trowbridge-Reitz/GGX normal distribution -- how tightly microfacet normals
// cluster around the half vector. alpha is roughness*roughness (the usual
// perceptual-roughness-to-alpha remap, keeps the low end of the roughness
// slider from feeling like it does nothing).
float distributionGGX(float NdotH, float alpha) {
    float a2 = alpha * alpha;
    float d = NdotH * NdotH * (a2 - 1.0) + 1.0;
    return a2 / max(kPi * d * d, 1e-6);
}

// Smith joint masking-shadowing term, direct-lighting alpha/2 remap (Karis
// 2013) -- accounts for microfacets occluding/shadowing each other.
float geometrySmithGGX(float NdotV, float NdotL, float alpha) {
    float k = alpha * 0.5;
    float gv = NdotV / (NdotV * (1.0 - k) + k);
    float gl = NdotL / (NdotL * (1.0 - k) + k);
    return gv * gl;
}

// Schlick's Fresnel approximation. f0 is normal-incidence reflectance:
// ~0.02-0.06 for dielectrics (paint, stone, soil), the material's own tint
// for metals.
vec3 fresnelSchlick(float cosTheta, vec3 f0) {
    float m = clamp(1.0 - cosTheta, 0.0, 1.0);
    return f0 + (vec3(1.0) - f0) * (m * m * m * m * m);
}

// diffuseWeight is the energy left over for the diffuse term after Fresnel
// reflectance and metalness are accounted for -- replaces the old flat
// mix(1.0,0.75,specularStrength) diffuse-darkening hack with the BRDF's own
// real split (only actually reduces diffuse at grazing angles or for
// metals, not as a constant per-material tax). specular is the full
// Cook-Torrance D*G*F/(4*NdotV*NdotL) term already multiplied by NdotL, so
// callers just add it in scaled by light color/shadow/intensity.
struct BrdfResult { vec3 diffuseWeight; vec3 specular; };

// f0 is the caller's already-resolved normal-incidence reflectance --
// mix(vec3(dielectricConst), metalTintColor, metalness), NOT derived in
// here, since a metal's Fresnel tint is its own steel/tarnish colour, not
// its (possibly wear-darkened) diffuse albedo texture and not plain white.
BrdfResult evaluateGGX(vec3 N, vec3 V, vec3 L, float roughness, float metalness, vec3 f0) {
    vec3 H = normalize(V + L);
    float NdotL = max(dot(N, L), 0.0);
    float NdotV = max(dot(N, V), 1e-4);
    float NdotH = max(dot(N, H), 0.0);
    float VdotH = max(dot(V, H), 0.0);
    float alpha = max(roughness * roughness, 0.0025);
    vec3 F = fresnelSchlick(VdotH, f0);
    float D = distributionGGX(NdotH, alpha);
    float G = geometrySmithGGX(NdotV, NdotL, alpha);
    BrdfResult r;
    r.specular = (D * G * F) / max(4.0 * NdotV * NdotL, 1e-4) * NdotL;
    r.diffuseWeight = (vec3(1.0) - F) * (1.0 - metalness);
    return r;
}

// UV-space (current minus previous) motion vector for this fragment, for
// the TAA resolve (see TaaBlendPass/taa_blend.frag). Built from the
// UNJITTERED matrices on both ends -- frame.proj carries the TAA sub-pixel
// jitter for rasterization, but the history image TAA reprojects into is a
// converged, effectively unjittered image, so a velocity containing the
// frame-to-frame jitter delta would resample history off texel-center every
// frame (permanent bilinear blur + visible sub-pixel wobble). Shares the
// shadow-history reprojection's Y-flip convention (see that block's
// comment in main) so both consumers of these images agree on orientation.
vec2 computeScreenVelocity() {
    vec4 currentClip = frame.viewProjUnjittered * vec4(fragWorldPos, 1.0);
    vec4 prevClip = frame.prevViewProj * vec4(fragPrevWorldPos, 1.0);
    if (currentClip.w <= 0.001 || prevClip.w <= 0.001) return vec2(0.0);
    vec2 currentNDC = currentClip.xy / currentClip.w;
    vec2 prevNDC = prevClip.xy / prevClip.w;
    vec2 currentUV = vec2(currentNDC.x * 0.5 + 0.5, 0.5 - currentNDC.y * 0.5);
    vec2 prevUV = vec2(prevNDC.x * 0.5 + 0.5, 0.5 - prevNDC.y * 0.5);
    return currentUV - prevUV;
}

// Exponential distance fog, tinted by the plain sky gradient (not
// skyColor's cloud-textured version -- see skyGradient's comment) -- gives
// the terrain's ~255-unit corner-to-corner diagonal (see Camera::
// projection's far plane) a depth cue and hazes the far edge toward the
// horizon instead of it staying full-contrast right up to the view's far
// clip. frame.atmosphere.x keeps the near/gameplay range (chase cam sits
// ~8 units back, see Camera::followTarget) completely clear so fog only
// ever shows up well beyond the action; density is applied to distance
// past that start, not total distance, so it ramps in gradually rather
// than jumping straight to its far-clip value at the start line.
void main() {
    // Each term is a constant in a specialised pipeline, so its branches fold.
    const bool any = kSurface == kSurfaceAny;
    float materialType = pc.materialType;
    bool isSky = any ? materialType > 3.5 && materialType < 4.5 : kSurface == kSurfaceSky;
    bool isTerrain = any ? materialType > 0.5 && materialType < 1.5 : kSurface == kSurfaceTerrain;
    bool isLeaf = any ? materialType > 1.5 && materialType < 2.5
                      : kSurface == kSurfaceTreeFoliage;
    // Lit blade by blade or leaf by leaf; see bladeNormal below.
    const bool thinPlant = kSurface == kSurfaceGrass || kSurface == kSurfacePlant;
    const bool rockMaterial = kSurface == kSurfaceRock;
    bool tankMaterial = any ? materialType > 4.5 && materialType < 7.5 : kSurface == kSurfaceTank;
    bool barkMaterial = any ? materialType > 9.5 && materialType < 10.5 : kSurface == kSurfaceBark;
    bool isWater = any ? pc.waveStrength > 0.001 : kSurface == kSurfaceWater;
    float heightBlend = any ? pc.heightBlend : isTerrain ? 1.0 : 0.0;
    float unlit = any || kSurface == kSurfaceProp ? pc.unlit : 0.0;
    float bumpStrength = any || kSurface == kSurfaceProp ? pc.bumpStrength : 0.0;
    float isDynamicObject = any || kSurface == kSurfaceTank ? pc.isDynamicObject : 0.0;
    float waveStrength = any || kSurface == kSurfaceWater ? pc.waveStrength : 0.0;
    float reflectivity = any || kSurface == kSurfaceWater ? pc.reflectivity : 0.0;

    if (isSky) {
        vec3 direction = normalize(fragWorldPos - frame.cameraPos.xyz);
        outColor = vec4(skyColor(direction), 1.0);
        outShadowHistory = vec4(1.0, 1.0, length(fragWorldPos - frame.cameraPos.xyz), 0.0);
        outRayHistory = vec4(0.0);
        // Real reprojection velocity, not zero: under camera rotation the
        // sky visibly moves across the screen, and a zero velocity would
        // make TAA blend the un-moved previous sky into it (smearing).
        outVelocity = computeScreenVelocity();
        return;
    }
    float currentViewDist = length(frame.cameraPos.xyz - fragWorldPos);
    // Domain-warp the terrain's sample UV with a low-frequency (world-space)
    // noise offset so its many texture repeats (60 across the current
    // 180-unit terrain -- see kTextureRepeatsPerUnit in Terrain.cpp) look
    // subtly different from each other instead of tiling as an exact,
    // eye-catching grid. The warp's own frequency is well below the
    // texture's tiling period, so it doesn't introduce a new repeating
    // pattern of its own. Gated to terrain (heightBlend) only -- anything
    // else's UVs are meaningful exact mappings (e.g. the crate's one UV
    // island per face) that warping would visibly distort.
    vec2 sampleUV = fragUV;
    // Keep the terrain texture projection continuous in world space.
    if (isTerrain) {
        sampleUV = fragWorldPos.xz / 3.0;  // matches Terrain.cpp
    }
    vec4 terrainControl = vec4(0.0);
    vec4 terrainFields = vec4(0.0);
    float bareGround = 0.0;
    float fieldsOn = 0.0;
    if (heightBlend > 0.5) {
        // Rock, damp and sediment belong to real ground features, so past the
        // maps they fade out instead of repeating; shores continued out there
        // carry their moisture in the mesh.
        vec2 controlUV = terrainMapUV(fragWorldPos.xz);
        terrainControl = texture(terrainControlTex, controlUV);
        terrainFields = texture(terrainFieldTex, controlUV);
        fieldsOn = step(0.25, terrainFields.a);
        float outside = max(abs(fragWorldPos.x), abs(fragWorldPos.z)) - 0.5 * kTerrainWorldSize;
        // Not 0: play-area pixels can round past the edge, and their UV is not moisture.
        if (outside > 0.01) {
            terrainFields.rgb *= 1.0 - smoothstep(0.0, 2.5, outside);
            terrainFields.g = max(terrainFields.g, fragUV.x);
        }
        sampleUV += (terrainControl.rg - 0.5) * 0.6;
    }

    // Implicit derivatives need uniform control flow; heightBlend is a push
    // constant, so this branch is.
    vec4 texSample = vec4(1.0);
    // Trees close by have separate leaves (Mesh's appendLeafCluster), whose UVs
    // say where on the leaf this is. Each takes the texture's average colour.
    const bool leafSheet = kSurface == kSurfaceTreeFoliage && fragFoliageFade.y > 0.5 && fragUV.x > 2.0;
    const float leafClose = leafSheet ? clamp(fragFoliageFade.y - 1.0, 0.0, 1.0) : 0.0;
    vec2 leafDetail = vec2(0.0); // how well the midrib and the veins resolve
    if (kSurface == kSurfaceTreeFoliage) {
        vec2 uvDx = dFdx(sampleUV), uvDy = dFdy(sampleUV);
        vec2 footprint = abs(uvDx) + abs(uvDy);
        leafDetail = 1.0 - smoothstep(vec2(0.12, 0.03), vec2(0.5, 0.12), footprint);
        texSample = leafSheet ? textureLod(materialTex, vec2(0.5), 16.0) : textureGrad(materialTex, sampleUV, uvDx, uvDy);
    } else if (heightBlend <= 0.5) texSample = texture(materialTex, sampleUV);
    vec3 texColor = texSample.rgb;
    // Boulders and loose stones (RockGeometry): the ground's rock picture,
    // projected along the world axes so it neither stretches nor shows a seam,
    // with moss on the parts that hold damp.
    vec3 rockGradient = vec3(0.0);
    float rockRoughness = 0.78, rockMoss = 0.0;
    if (kSurface == kSurfaceRock) {
        const float kRockTile = 1.9, kRockLayer = 5.0;  // metres
        vec3 p = fragWorldPos / kRockTile, px = dFdx(p), py = dFdy(p);
        vec3 weight = pow(abs(normalize(fragNormal)), vec3(5.0));
        weight /= weight.x + weight.y + weight.z;
        vec4 stone = vec4(0.0);
        float rough = 0.0;
        // Each side is offset, so faces meeting at an edge do not mirror.
        if (weight.x > 0.02) {
            vec2 uv = p.zy + vec2(0.37, 0.11);
            stone += groundColour(kRockLayer, uv, px.zy, py.zy, 1.0) * weight.x;
            vec3 s = groundSurface(kRockLayer, uv, px.zy, py.zy, 1.0);
            rockGradient += vec3(0.0, s.y, s.x) * weight.x;
            rough += s.z * weight.x;
        }
        if (weight.y > 0.02) {
            stone += groundColour(kRockLayer, p.xz, px.xz, py.xz, 1.0) * weight.y;
            vec3 s = groundSurface(kRockLayer, p.xz, px.xz, py.xz, 1.0);
            rockGradient += vec3(s.x, 0.0, s.y) * weight.y;
            rough += s.z * weight.y;
        }
        if (weight.z > 0.02) {
            vec2 uv = p.xy + vec2(0.71, 0.53);
            stone += groundColour(kRockLayer, uv, px.xy, py.xy, 1.0) * weight.z;
            vec3 s = groundSurface(kRockLayer, uv, px.xy, py.xy, 1.0);
            rockGradient += vec3(s.x, s.y, 0.0) * weight.z;
            rough += s.z * weight.z;
        }
        texColor = fragColor * stone.rgb;
        // Moss fills the hollows of the stone first, then spreads.
        float cushions = valueNoise2D(p.xz * 17.0 + p.y * vec2(9.0, 13.0));
        rockMoss = smoothstep(0.42, 0.60, fragUV.y + (0.5 - stone.a) * 0.55 + (cushions - 0.5) * 0.45);
        // Its fine tufts blur into one tone once they are smaller than a pixel.
        float tufts = valueNoise2D(p.xz * 95.0 + p.y * vec2(61.0, 47.0));
        tufts = mix(tufts, 0.5, smoothstep(6.0, 16.0, currentViewDist));
        vec3 moss = mix(vec3(0.042, 0.064, 0.012), vec3(0.088, 0.122, 0.022), cushions) * (0.55 + 0.9 * tufts);
        texColor = mix(texColor, moss, rockMoss);
        rockRoughness = mix(rough, 0.95, rockMoss);
        rockGradient *= mix(1.6, 0.7, rockMoss);
    }
    // Bark is projected from the sides of the tree, with its furrows running up
    // the trunk; the mesh's own UVs turn them sideways on half of the faces.
    vec3 barkGradient = vec3(0.0);  // along the tree's own east, up and south, until the end
    float barkRoughness = 0.0;
    if (kSurface == kSurfaceBark) {
        const float kBarkTile = 0.62;
        vec3 p = fragModelPos / kBarkTile, px = dFdx(p), py = dFdy(p);
        // The tree's own axes: it is turned, but stands upright.
        vec3 east = normalize(vec3(fragTangent.x, 0.0, fragTangent.z)), south = cross(east, vec3(0.0, 1.0, 0.0));
        vec3 n = normalize(fragNormal);
        vec3 weight = pow(abs(vec3(dot(n, east), n.y, dot(n, south))), vec3(6.0));
        weight.y *= 0.4;
        weight = max(weight / (weight.x + weight.y + weight.z) - 0.12, 0.0);
        weight /= weight.x + weight.y + weight.z;
        vec3 bark = vec3(0.0);
        if (weight.x > 0.0) {
            bark += textureGrad(materialTex, p.zy, px.zy, py.zy).rgb * weight.x;
            vec3 s = textureGrad(surfaceTex, p.zy, px.zy, py.zy).rgb;
            barkGradient.zy += (s.xy * 2.0 - 1.0) * weight.x;
            barkRoughness += s.z * weight.x;
        }
        if (weight.y > 0.0) {
            bark += textureGrad(materialTex, p.xz, px.xz, py.xz).rgb * weight.y;
            vec3 s = textureGrad(surfaceTex, p.xz, px.xz, py.xz).rgb;
            barkGradient.xz += (s.xy * 2.0 - 1.0) * weight.y;
            barkRoughness += s.z * weight.y;
        }
        if (weight.z > 0.0) {
            vec2 uv = p.xy + vec2(0.37, 0.0);
            bark += textureGrad(materialTex, uv, px.xy, py.xy).rgb * weight.z;
            vec3 s = textureGrad(surfaceTex, uv, px.xy, py.xy).rgb;
            barkGradient.xy += (s.xy * 2.0 - 1.0) * weight.z;
            barkRoughness += s.z * weight.z;
        }
        texColor = bark;
        barkGradient = east * barkGradient.x + vec3(0.0, barkGradient.y, 0.0) + south * barkGradient.z;
    }
    // Terrain's UV is world X/Z at a uniform scale, so the stored height
    // gradients perturb the normal directly in world space.
    vec3 terrainBump = vec3(0.0);
    float terrainRoughness = 0.85;
    if (heightBlend > 0.5) {
        // Two decisions per pixel: how bare the ground is (rockiness), and
        // which two neighbouring layers show within the grass and within the
        // bare ground. Independent patch masks keep the grass and gravel
        // variation from lining up with each other or with the boundary.
        float grassPatch = terrainControl.b;
        float gravelPatch = terrainControl.a;
        float materialPattern = groundPattern(fragWorldPos.xz);
        // Wide enough nearby for the materials' own height to shape the edge.
        float patternEdgeWidth = max(fwidth(materialPattern) * 1.5,
                                     mix(0.14, 0.03, smoothstep(15.0, 60.0, currentViewDist)));
        GroundCover cover = groundCover(fragWorldPos, normalize(fragNormal), terrainControl, terrainFields,
                                        fieldsOn, materialPattern, patternEdgeWidth);
        float bankMud = cover.bankMud, sedimentBar = cover.sedimentBar, terrainSlope = cover.slope;
        float steepness = cover.steepness, slopeRockiness = cover.slopeRockiness;
        float rockiness = cover.rockiness;

        // Bare layers run mud, soil, gravel, rock, so any mix of them is a
        // blend of two neighbours: crags break into scree, then soil, and bars
        // of gravel sink into the mud at the waterline.
        float loose = mix(smoothstep(0.3, 0.7, gravelPatch), smoothstep(0.05, 0.45, sedimentBar), fieldsOn);
        float exposed = max(terrainFields.r * fieldsOn, slopeRockiness) + (gravelPatch - 0.5) * 0.4;
        float bareKind = mix(1.0 + loose, 3.0, smoothstep(0.2, 0.65, exposed));
        bareKind *= 1.0 - bankMud * (1.0 - 0.45 * loose);
        float bareLayer = min(floor(bareKind), 2.0);
        float bareMix = bareKind - bareLayer;
        // Turf and meadow interleave in patches a couple of metres across, and
        // the same noise bends the grass UVs so tufts never line up in rows.
        vec2 grassNoise = grassPatchNoise(fragWorldPos.xz);
        float grassMix = meadowAmount(grassPatch, grassNoise);

        // Different tile sizes keep two layers from repeating in step. Take the
        // derivatives before branching on what this pixel needs.
        vec2 uvDx = dFdx(sampleUV), uvDy = dFdy(sampleUV);
        vec2 grassUV = sampleUV + grassNoise * 0.22;
        // Where real blades stand (see grass.vert), the picture under them only
        // fills gaps: sample it blurred, or its large flat blades show through.
        float underBlades = mix(1.3, 1.0, smoothstep(18.0, 42.0, currentViewDist));
        vec2 grassDx = dFdx(grassUV) * underBlades, grassDy = dFdy(grassUV) * underBlades;
        vec2 grassScale = vec2(1.5, 1.03);  // about 2 m and 3 m a tile
        vec2 bareScale = vec2(bareLayer < 0.5 ? 0.61 : 1.0, bareLayer > 1.5 ? 0.57 : 1.0);
        // Height decides which material shows inside a transition. Distant
        // mips have lost their height, so blend plainly there.
        float softness = mix(0.10, 0.60, smoothstep(12.0, 60.0, currentViewDist));
        vec4 grass = vec4(0.0), bare = vec4(0.0);
        if (rockiness < 0.999) {
            if (grassMix < 0.999) grass = groundColour(0.0, grassUV, grassDx, grassDy, grassScale.x);
            if (grassMix > 0.001) {
                vec4 meadow = groundColour(1.0, grassUV, grassDx, grassDy, grassScale.y);
                grassMix = heightMix(grass.a, meadow.a, grassMix, softness);
                grass = mix(grass, meadow, grassMix);
            }
        }
        if (rockiness > 0.001) {
            if (bareMix < 0.999) bare = groundColour(2.0 + bareLayer, sampleUV, uvDx, uvDy, bareScale.x);
            if (bareMix > 0.001) {
                vec4 upper = groundColour(3.0 + bareLayer, sampleUV, uvDx, uvDy, bareScale.y);
                bareMix = heightMix(bare.a, upper.a, bareMix, softness);
                bare = mix(bare, upper, bareMix);
            }
            rockiness = heightMix(grass.a, bare.a, rockiness, softness);
        }
        // Seen from above, the picture of rock would smear down a steep face,
        // so there it is projected from the sides, like the ledges built on it
        // (see CragGeometry).
        float cliff = smoothstep(0.14, 0.30, steepness) * clamp(bareKind - 2.0, 0.0, 1.0);
        vec3 cliffGradient = vec3(0.0);
        if (cliff * rockiness > 0.02) {
            vec3 p = fragWorldPos / 1.9, px = vec3(uvDx.x, 0.0, uvDx.y) * (3.0 / 1.9), py = vec3(uvDy.x, 0.0, uvDy.y) * (3.0 / 1.9);
            vec3 up = normalize(fragNormal);
            // Height follows from the slope: a derivative cannot be taken here.
            px.y = -dot(px.xz, up.xz) / max(up.y, 0.2);
            py.y = -dot(py.xz, up.xz) / max(up.y, 0.2);
            float side = smoothstep(0.35, 0.65, abs(up.x) / max(abs(up.x) + abs(up.z), 1e-4));
            vec4 face = vec4(0.0);
            if (side > 0.01) {
                vec2 uv = p.zy + vec2(0.37, 0.11);
                face += groundColour(5.0, uv, px.zy, py.zy, 1.0) * side;
                vec2 s = groundSurface(5.0, uv, px.zy, py.zy, 1.0).xy;
                cliffGradient += vec3(0.0, s.y, s.x) * side;
            }
            if (side < 0.99) {
                vec2 uv = p.xy + vec2(0.71, 0.53);
                face += groundColour(5.0, uv, px.xy, py.xy, 1.0) * (1.0 - side);
                vec2 s = groundSurface(5.0, uv, px.xy, py.xy, 1.0).xy;
                cliffGradient += vec3(s.x, s.y, 0.0) * (1.0 - side);
            }
            bare = mix(bare, face, cliff);
        }
        vec3 grassColor = grass.rgb;
        // Wet and drying patches of mud a few metres across, in world space so
        // they never repeat.
        float mudAmount = clamp(1.0 - bareKind, 0.0, 1.0);
        bare.rgb *= mix(1.0, 0.72 + 0.56 * valueNoise2D(fragWorldPos.xz * 0.35 + vec2(61.7, 17.9)), mudAmount);
        grassColor *= turfTint(terrainControl, terrainFields, fieldsOn, terrainSlope);
        // Beyond the map, worked fields; steep ground is left as rough grazing.
        float outsideMap = max(abs(fragWorldPos.x), abs(fragWorldPos.z)) - 0.5 * kTerrainWorldSize;
        if (outsideMap > 4.0) {
            float worked = smoothstep(4.0, 16.0, outsideMap) * (1.0 - smoothstep(0.20, 0.34, cover.steepness));
            grassColor *= mix(vec3(1.0), fieldTint(fragWorldPos.xz, fragUV.y, length(uvDx + uvDy) * 3.0), worked);
        }
        // Under standing blades the ground sees little of the sky or sun.
        grassColor *= mix(0.46, 0.88, smoothstep(8.0, 42.0, currentViewDist));
        // The same patches as the blades, and beyond those the light and dark of tufts,
        // until they are smaller than a pixel.
        Sward sward = swardAt(fragWorldPos.xz);
        float managed = smoothstep(4.0, 16.0, outsideMap);
        grassColor *= mix(sward.tint, vec3(1.0), managed);
        float footprint = max(length(uvDx), length(uvDy)) * 3.0;
        float tufts = valueNoise2D(fragWorldPos.xz * 2.4 + 5.0) * 0.55 + valueNoise2D(fragWorldPos.xz * 0.95 + 71.0) * 0.45;
        grassColor *= mix(1.0, 0.48 + 1.04 * tufts, sward.tufted * smoothstep(8.0, 30.0, currentViewDist) *
                          (1.0 - smoothstep(0.35, 1.6, footprint)) * (1.0 - managed));
        // Dead leaves and earth show between the thin grass under trees.
        if (outsideMap < 0.0) {
            bool needles;
            float litter = leafLitter(terrainFields.a, fragWorldPos.xz, needles);
            if (litter > 0.0) {
                float close = 1.0 - smoothstep(10.0, 30.0, currentViewDist);
                float leaves = valueNoise2D(fragWorldPos.xz * 19.0) * 0.55 + valueNoise2D(fragWorldPos.zx * 41.0) * 0.45;
                vec3 brown = (needles ? kNeedleLitter : kLeafLitter) * mix(1.0, 0.30 + 1.2 * leaves, close);
                grassColor = mix(grassColor, brown, litter * mix(0.62, 0.85, close));
            }
        }
        texColor = mix(grassColor, bare.rgb * mix(0.90, 1.10, gravelPatch), rockiness);
        bareGround = rockiness;
        // Soaked earth darkens at the waterline and under the lake.
        texColor *= mix(1.0, 0.58, smoothstep(0.84, 0.99, terrainFields.g) * fieldsOn);

        // Damp, low-lying ground: distinct from the low+steep gravel switch
        // above -- flat valley floors keep their grass/gravel texture but
        // darken and green slightly where they're both low and sheltered
        // (flat), the same height/noise-jittered-threshold idiom as the
        // terrain's existing rocky threshold, applied to its own materials.
        if (currentViewDist < 45.0) {
            float dampFlatness = 1.0 - smoothstep(0.12, 0.32, steepness);
            float dampThreshold =
                -1.7 + (valueNoise2D(fragWorldPos.xz * 0.07 + vec2(203.4, 61.8)) - 0.5) * 1.2;
            float dampHeightBias =
                1.0 - smoothstep(dampThreshold - 0.4, dampThreshold + 1.0, fragWorldPos.y);
            float dampPattern = valueNoise2D(fragWorldPos.xz * 1.6 + vec2(12.9, 88.4));
            // Generated moisture (bank strips, storm-wetted floors, gullies)
            // replaces the low-height guess wherever the fields are bound.
            float dampAmount = mix(dampHeightBias, terrainFields.g, fieldsOn);
            float damp = dampFlatness * dampAmount * smoothstep(0.3, 0.7, dampPattern) * 0.35
                       * (1.0 - smoothstep(30.0, 45.0, currentViewDist));
            texColor = mix(texColor, texColor * vec3(0.75, 0.88, 0.72), damp);
        }

        // Fine relief is not resolvable in the distance, where each material
        // keeps only its average roughness.
        const float kDetailEnd = 60.0;
        float bareRoughness = mix(0.52, 0.80, smoothstep(0.0, 1.0, bareKind));
        terrainRoughness = mix(0.86, bareRoughness, rockiness);
        if (currentViewDist < kDetailEnd) {
            vec3 surface = vec3(0.0);
            float grassWeight = 1.0 - rockiness;
            if (grassWeight * (1.0 - grassMix) > 0.02)
                surface += groundSurface(0.0, grassUV, grassDx, grassDy, grassScale.x) * grassWeight * (1.0 - grassMix);
            if (grassWeight * grassMix > 0.02)
                surface += groundSurface(1.0, grassUV, grassDx, grassDy, grassScale.y) * grassWeight * grassMix;
            if (rockiness * (1.0 - bareMix) > 0.02)
                surface += groundSurface(2.0 + bareLayer, sampleUV, uvDx, uvDy, bareScale.x) * rockiness * (1.0 - bareMix);
            if (rockiness * bareMix > 0.02)
                surface += groundSurface(3.0 + bareLayer, sampleUV, uvDx, uvDy, bareScale.y) * rockiness * bareMix;
            float detail = 1.0 - smoothstep(kDetailEnd * 0.6, kDetailEnd, currentViewDist);
            terrainBump = mix(vec3(surface.x, 0.0, surface.y), cliffGradient, cliff * rockiness) * detail;
            terrainRoughness = mix(terrainRoughness, clamp(surface.z, 0.3, 1.0), detail);
        }
    }
    // Shared PBR base parameters -- perceptual roughness, metalness, and
    // dielectric normal-incidence reflectance (F0). No per-pixel roughness/
    // metal here: these are per-materialType constants, the same idiom already
    // used for the per-type specularStrength overrides further below. Crates and
    // tank parts replace them from their surface maps, and water in its own
    // block.
    float wetFilm = 0.0;
    float roughness = 0.55;      // generic/crates default
    float metalness = 0.0;
    float f0Dielectric = 0.04;
    // Only meaningful once metalness > 0 -- a metal's Fresnel tint is its
    // own steel/tarnish colour, not its diffuse albedo texture (which for
    // the tank is deliberately darkened for wear/dust/soot, and would make
    // any metal tinted by it look wrongly near-black) and not plain white.
    vec3 metalTint = vec3(1.0);
    if (isTerrain) {        // terrain: soil/grass/gravel
        roughness = terrainRoughness; f0Dielectric = 0.035;
        // Damp ground gets a slightly stronger Fresnel term and a gloss on top
        // of its material's own roughness -- the sun sheen you read on real
        // mud at the waterline.
        float wetGround = smoothstep(0.5, 1.0, terrainFields.g) * fieldsOn;
        roughness = mix(roughness, min(roughness, 0.46), wetGround);
        f0Dielectric = mix(f0Dielectric, 0.05, wetGround);
        // At the water's edge a film of it lies over the mud. Moisture is 1
        // under the water, which has a surface of its own to reflect from.
        wetFilm = smoothstep(0.78, 0.90, terrainFields.g) * (1.0 - smoothstep(0.95, 0.99, terrainFields.g)) *
                  smoothstep(0.5, 0.9, bareGround) * fieldsOn;
        // It gathers in hollows rather than lying evenly.
        if (wetFilm > 0.0) wetFilm *= smoothstep(0.30, 0.62, valueNoise2D(fragWorldPos.xz * 2.6 + 31.0) * 0.7 + valueNoise2D(fragWorldPos.xz * 7.0) * 0.3);
        roughness = mix(roughness, 0.26, wetFilm);
    } else if (isLeaf) {                                   // foliage: waxy leaf sheen
        roughness = 0.55; f0Dielectric = 0.02;
    } else if (rockMaterial) {                             // stone: broad mineral sheen
        roughness = rockRoughness; f0Dielectric = 0.035;
    } else if (barkMaterial) {
        roughness = kSurface == kSurfaceBark ? barkRoughness : 0.8; f0Dielectric = 0.035;
    }
    if (thinPlant) {
        roughness = 0.7; f0Dielectric = 0.035;
    }
    // Only tank colour channels carry baked edge distances. Natural stone
    // retains its authored tint, independently of geometric feature masks.
    vec3 albedo = tankMaterial ? texColor * 0.95 : rockMaterial ? texColor : fragColor * texColor;
    if ((isLeaf || barkMaterial) && currentViewDist < 45.0) {
        // Bark/leaf/shrub meshes are all authored with their ground contact
        // point at local y=0 (see Mesh::shrub/buildTreeBranch's comments),
        // so the raw model-space height doubles as "how close to the
        // ground" -- same idiom as the tank's own tankDust term below
        // (fragModelPos.y), just without a per-instance bounds push
        // constant like the tank's tankSurface to normalize against.
        float groundDirt = (1.0 - smoothstep(0.05, 0.55, fragModelPos.y)) * 0.35
                         * (1.0 - smoothstep(30.0, 45.0, currentViewDist));
        albedo = mix(albedo, albedo * vec3(0.62, 0.58, 0.48), groundDirt);
    }
    // Shell hits: the skin is blown off the middle and the rest is sooty. The unbent
    // position keeps a mark on its trunk while the tree sways.
    if (kSurface == kSurfaceRock || kSurface == kSurfaceBark) {
        for (int i = 0; i < int(frame.weaponEffects.y); ++i) {
            vec4 mark = frame.hitMarks[i];
            vec3 q = (fragRayWorldPos - mark.xyz) / mark.w;
            if (kSurface == kSurfaceBark) q *= vec3(1.2, 0.7, 1.2); // wood splits along the grain
            if (dot(q, q) > 1.6) continue;
            vec2 across = q.xz * vec2(1.0, -1.0) + q.y * vec2(0.6, 0.8);
            float broad = valueNoise2D(across * 4.0 + mark.xz), fine = valueNoise2D(across * 17.0 + mark.zx);
            float edge = length(q) + (broad - 0.5) * 0.36 + (fine - 0.5) * 0.24;
            float soot = 1.0 - smoothstep(0.35, 1.0, edge), broken = 1.0 - smoothstep(0.30, 0.42, edge);
            vec3 fresh = kSurface == kSurfaceRock ? vec3(0.33, 0.345, 0.36) : vec3(0.42, 0.28, 0.15);
            albedo *= mix(vec3(1.0), vec3(0.20, 0.18, 0.16), soot);
            albedo = mix(albedo, fresh * mix(0.5, 1.0, fine), broken * 0.9);
            roughness = mix(roughness, 0.95, max(soot, broken));
        }
    }
    // Crates: relief and finish from their own map.
    vec3 mapGradient = vec3(0.0);
    bool mapped = false;
    if (kSurface == kSurfaceProp) {
        vec4 surface = texture(surfaceTex, sampleUV);
        mapped = surface.a > 0.0;
        if (mapped) {
            mapGradient = surfaceGradient(normalize(fragNormal), sampleUV, surface.xy * 2.0 - 1.0);
            roughness = surface.z;
            metalness = surface.a;
            metalTint = vec3(0.42, 0.40, 0.38);
        }
    }
    float tankWear = 0.0;
    float tankDust = 0.0;
    float tankSoot = 0.0;
    float tankGrain = 0.5;
    if (tankMaterial) {
        bool tracks = materialType > 5.5 && materialType < 6.5;
        bool barrel = materialType > 6.5;
        // Relief and wear over the paint and steel (see TankWearMaps). Its mips
        // average out whatever is too fine to draw at this distance.
        vec4 wear = vec4(0.5, 0.5, 0.5, 0.0);
        if (kSurface == kSurfaceTank) wear = texture(surfaceTex, fragUV);
        tankGrain = 1.0 - wear.z;
        vec3 flatNormal = normalize(fragNormal);
        // The hull's own height is y in its model space, so rain runs down it.
        vec3 px = dFdx(fragWorldPos), py = dFdy(fragWorldPos);
        // Object-space noise stays attached during hull, turret and gun motion.
        float patches = valueNoise2D(fragModelPos.xz * 5.0 + fragModelPos.y * vec2(1.7, 2.3));
        float edgeDistance = min(fragColor.x, min(fragColor.y, fragColor.z));
        float edgeWidth = mix(0.015, 0.030, patches);
        // Use the surface's pixel footprint, not derivatives of edge masks:
        // active-edge channels can change across adjacent triangles. Broader
        // low-frequency scuffs replace the undersampled chip-noise threshold.
        float pixelSize = max(length(dFdx(fragModelPos)), length(dFdy(fragModelPos)));
        float edgeAA = max(pixelSize, 0.001);
        float resolvedWear = smoothstep(0.8, 2.0, edgeWidth / edgeAA);
        float scuff = smoothstep(0.30, 0.70, patches);
        tankWear = (1.0 - smoothstep(edgeWidth - edgeAA * 0.5,
                                    edgeWidth + edgeAA * 0.5, edgeDistance)) *
                   scuff * resolvedWear * 0.45;
        float height = (fragModelPos.y - pc.tankSurface.x) * pc.tankSurface.y;
        tankDust = (1.0 - smoothstep(0.12, 0.62, height + (patches - 0.5) * 0.22)) *
                   mix(0.10, tracks ? 0.38 : 0.25, patches);
        if (barrel) {
            tankDust = 0.0;
            float muzzleDistance = (pc.tankSurface.z - fragModelPos.z) * pc.tankSurface.w;
            tankSoot = (1.0 - smoothstep(0.015, 0.16, muzzleDistance)) * mix(0.65, 0.90, patches);
        }
        if (tracks || barrel) albedo = mix(albedo, vec3(0.028, 0.031, 0.034), 0.35);
        float upward = 0.0, streaks = 0.0, caked = 0.0;
        if (kSurface == kSurfaceTank) {
            mapGradient = surfaceGradient(flatNormal, fragUV, wear.xy * 2.0 - 1.0);
            // Plate edges are rounded over: lean the normal out across the last
            // few centimetres, which is what catches the light.
            const float kBevel = 0.035;
            vec3 a = cross(py, flatNormal), b = cross(flatNormal, px);
            vec3 inward = (a * dFdx(edgeDistance) + b * dFdy(edgeDistance)) * (dot(px, a) < 0.0 ? -1.0 : 1.0);
            float width = max(kBevel, edgeAA * 1.2);
            float bevel = (1.0 - smoothstep(0.0, width, edgeDistance)) * min(1.0, kBevel / edgeAA);
            if (dot(inward, inward) > 1e-16) mapGradient += normalize(inward) * bevel * (barrel ? 0.0 : 0.75);
            mapped = true;
            // Paint is knocked off along edges far more than in open plate.
            if (!tracks && !barrel) wear.a *= mix(1.0, 0.18, smoothstep(0.02, 0.13, edgeDistance));

            upward = smoothstep(0.55, 0.92, flatNormal.y);
            if (tracks) {
                // Rust and dried earth between the rubbed faces.
                float rust = smoothstep(0.35, 0.75, patches + (0.5 - wear.a) * 0.5);
                caked = 0.45 + 0.45 * rust;
                albedo = mix(albedo, mix(vec3(0.088, 0.056, 0.032), vec3(0.150, 0.112, 0.064), patches), caked);
            } else if (!barrel) {
                // Rain carries dust down the sides in streaks from every ledge.
                // Not on the wheels, which turn under it.
                float side = (1.0 - smoothstep(0.35, 0.65, abs(flatNormal.y))) * (pc.isInstanced > 0.5 ? 0.0 : 1.0);
                float run = dot(fragModelPos.xz, vec2(1.0, 1.0));
                float fade = 1.0 - smoothstep(0.02, 0.07, pixelSize);
                streaks = side * smoothstep(0.50, 0.85, valueNoise2D(vec2(run * 11.0, fragModelPos.y * 1.3 + 4.0)) * 0.65 +
                                                        valueNoise2D(vec2(run * 31.0, fragModelPos.y * 2.1 + 9.0)) * 0.35) * fade;
                albedo *= 1.0 - 0.30 * side * fade * smoothstep(0.55, 0.85, valueNoise2D(vec2(run * 17.0 + 40.0, fragModelPos.y * 1.1)));
                // Paint fades unevenly in the weather.
                albedo *= mix(0.86, 1.12, wear.z);
                // Grime gathers a little way in from the edges.
                float inside = smoothstep(kBevel, kBevel * 2.0, edgeDistance) * (1.0 - smoothstep(kBevel * 2.0, 0.16, edgeDistance));
                albedo *= 1.0 - 0.22 * inside * scuff;
                // Chipped to primer, then to steel.
                albedo = mix(albedo, vec3(0.105, 0.085, 0.070), wear.a * 0.75);
            }
        }
        albedo *= mix(0.96, 1.04, patches);
        albedo = mix(albedo, vec3(0.12, 0.13, 0.14), tankWear * (tracks ? 0.65 : 0.38));
        tankDust = max(tankDust, barrel ? 0.0 : upward * smoothstep(0.30, 0.75, patches * 0.6 + wear.z * 0.4) * 0.34);
        tankDust = max(tankDust, streaks * 0.30);
        albedo = mix(albedo, vec3(0.175, 0.145, 0.098), tankDust);
        albedo = mix(albedo, vec3(0.006, 0.005, 0.004), tankSoot);
        // Base roughness/metalness per part -- painted armour is a
        // dielectric coat over steel, tracks mix worn metal pins with
        // rubber pads, the barrel is bare/oiled gun steel. Wear exposes more
        // bare metal underneath (smoother, more metallic); dust/soot cake
        // the surface in a dielectric layer (rougher, less metallic).
        // Grain varies the highlight width as well as its brightness.
        float tankRoughness = tracks ? 0.70 : (barrel ? 0.38 : 0.56);
        tankRoughness += (wear.z - 0.5) * 0.55 + (patches - 0.5) * 0.10;
        metalness = tracks ? 0.45 : (barrel ? 0.85 : 0.05);
        f0Dielectric = 0.045; // dielectric floor once dust/soot cake the metal below
        // Retain the darker worn/oiled steel tint under the broad sky fill.
        metalTint = tracks ? vec3(0.42, 0.40, 0.38) : vec3(0.32, 0.33, 0.34); // worn/oiled steel
        tankRoughness = mix(tankRoughness, tracks ? 0.42 : 0.30, tankWear);
        metalness = mix(metalness, max(metalness, 0.6), tankWear);
        tankRoughness = mix(tankRoughness, 0.36, wear.a * 0.6);
        metalness = mix(metalness, max(metalness, 0.7), wear.a * 0.7);
        tankRoughness = mix(tankRoughness, 0.95, clamp(tankDust + tankSoot, 0.0, 1.0));
        metalness = mix(metalness, 0.0, clamp(tankDust + tankSoot, 0.0, 1.0));
        metalness *= 1.0 - caked;
        roughness = clamp(mix(tankRoughness, 0.85, caked * 0.6), 0.24, 0.96);
        // What it has driven through (see TankDirt): reflectivity is mud, bumpStrength dust and
        // waveStrength water, none of which a tank otherwise uses. In metres of the model,
        // whose deck is 0.85 up.
        if (kSurface == kSurfaceTank && !barrel && pc.reflectivity + pc.bumpStrength + pc.waveStrength > 0.0) {
            float mud = pc.reflectivity, up = fragModelPos.y - pc.tankSurface.x;
            bool wheel = pc.isInstanced > 0.5 && !tracks;
            vec3 at = fragModelPos + 40.0;
            float broad = solidNoise(at * 2.6), lumps = solidNoise(at * 8.0);
            float fine = mix(solidNoise(at * 27.0), 0.5, smoothstep(0.02, 0.06, pixelSize));
            // The tracks fling it up the back, and over the guards on either side.
            float thrown = 1.05 * smoothstep(-1.2, -2.3, fragModelPos.z) + 0.18 * smoothstep(0.55, 0.85, abs(fragModelPos.x));
            float reach = mix(0.06, 0.66 + thrown, pow(mud, 0.55)) - up - 0.40 * upward * mud;  // less lands on top
            // Wheels turn under the pattern, so they are coated evenly.
            float ragged = wheel ? 0.0 : (broad - 0.5) * 0.50 + (lumps - 0.5) * 0.34 + (fine - 0.5) * 0.16;
            float cover = smoothstep(-0.06, 0.10, reach + ragged * smoothstep(0.0, 0.25, mud)) * smoothstep(0.0, 0.12, mud);
            // Flecks land higher than the coat does.
            float fleck = mix(solidNoise(at * 21.0 + 7.0), 0.0, smoothstep(0.015, 0.045, pixelSize));
            if (!wheel) cover = max(cover, smoothstep(0.0, 0.08, fleck - 0.96 + 0.26 * mud * (1.0 - smoothstep(0.0, 0.8, -reach))) * 0.9);
            if (tracks) cover *= 0.80 - 0.45 * wear.a;  // the ground rubs the faces clean

            // A thin veil of dust everywhere, thickest where it settles.
            float veil = pc.bumpStrength * (0.16 + 0.44 * upward + 0.22 * (1.0 - smoothstep(0.3, 1.1, up))) * mix(0.55, 1.0, broad * 0.6 + wear.z * 0.4);
            albedo = mix(albedo, vec3(0.215, 0.178, 0.122), veil);
            roughness = mix(roughness, 0.95, veil);
            metalness *= 1.0 - veil;

            // Dry it is pale and crumbly, wet dark and slick.
            float soaked = pc.waveStrength * (1.0 - smoothstep(0.35, 0.60, up - 0.45 * pc.waveStrength + (broad - 0.5) * 0.2));
            float damp = clamp(max(soaked, 0.5 * smoothstep(0.0, 0.4, reach)), 0.0, 1.0);
            // It dries from its thin edges and high spots inwards.
            float crust = (1.0 - damp) * smoothstep(0.42, 0.78, broad * 0.45 + lumps * 0.35 + fine * 0.20 + 0.25 * (1.0 - cover));
            vec3 earth = mix(vec3(0.046, 0.029, 0.015), vec3(0.175, 0.128, 0.078), crust) * mix(0.70, 1.25, lumps * 0.5 + fine * 0.5);
            albedo *= 1.0 - 0.38 * soaked;
            roughness = mix(roughness, 0.24, soaked * 0.75);
            albedo = mix(albedo, earth, cover);
            roughness = mix(roughness, mix(0.95, 0.42, soaked), cover);
            metalness *= 1.0 - cover;
            tankWear *= 1.0 - cover;
            // It has some thickness.
            float thick = cover * (0.55 + 0.45 * lumps + 0.35 * fine) * 0.035;
            vec3 a = cross(py, flatNormal), b = cross(flatNormal, px);
            float area = dot(px, a);
            if (abs(area) > 1e-12) {
                vec3 slope = (a * dFdx(thick) + b * dFdy(thick)) / area;
                mapGradient = mapGradient * (1.0 - 0.8 * cover) + slope * min(0.8, 0.6 * inversesqrt(max(dot(slope, slope), 1e-8)));
            }
        }
        // A destroyed tank (see TankWreck): heightBlend, which a tank does not
        // otherwise use, is how burnt it is.
        if (kSurface == kSurfaceTank && pc.heightBlend > 0.0) {
            vec2 across = fragModelPos.xz + fragModelPos.y * vec2(0.7, 1.3);
            float broad = valueNoise2D(across * 1.6 + 17.0), fine = valueNoise2D(across * 7.0 + 5.0);
            // The fire works down from the top, and leaves some paint low on the hull.
            float burnt = smoothstep(0.30, 0.62, pc.heightBlend * 1.15 + height * 0.30 - broad * 0.50 - fine * 0.14);
            // Bare steel rusts and ash settles where the heat was greatest; soot lies between.
            float bare = smoothstep(0.48, 0.74, broad * 0.65 + fine * 0.35);
            vec3 charred = mix(vec3(0.017, 0.016, 0.015), mix(vec3(0.115, 0.052, 0.026), vec3(0.150, 0.100, 0.070), fine), bare * 0.6);
            charred = mix(charred, vec3(0.13, 0.125, 0.12), upward * smoothstep(0.35, 0.85, fine * 0.5 + valueNoise2D(across * 23.0) * 0.5) * 0.5);
            albedo = mix(albedo, charred, burnt);
            roughness = mix(roughness, 0.93, burnt);
            metalness *= 1.0 - burnt;
            tankWear *= 1.0 - burnt;
        }
    }
    // Texture alpha times the per-draw opacity (PushConstants::opacity) --
    // both are 1.0 for every opaque draw in the scene, so this only actually
    // does something for fading ground decals like TrackMark, whose texture
    // has a soft alpha falloff and whose opacity decreases as it ages.
    float finalAlpha = texSample.a * pc.opacity;

    // Ground scorch is part of the terrain material, not a hovering plane.
    // This follows every terrain triangle and adds no geometry or RT instances.
    if (isTerrain && pc.isInstanced < .5) {
        float burn = 0.0;
        for (int i=0; i<int(frame.weaponEffects.x); ++i) {
            vec4 mark = frame.scorchPositionRadius[i];
            vec3 delta = fragWorldPos-mark.xyz;
            vec2 q = delta.xz/mark.w;
            if (dot(q,q)>1.3 || abs(delta.y)>mark.w*2.0) continue;
            float noise = valueNoise2D(q*5.0 + mark.xz);
            float edge = length(q) + (noise-.5)*.36;
            float mask = (1.0-smoothstep(.4,1.0,edge))*mix(.7,1.0,noise);
            burn = max(burn,mask*frame.scorchParameters[i].x);
        }
        albedo *= mix(vec3(1),vec3(.12,.095,.07),burn);
    }

    if (unlit > 0.5) {
        outColor = vec4(albedo, finalAlpha);
        if (pc.materialType > 10.5) {
            // A collected power-up shines by itself: shaded enough to look solid, and
            // brightest round its edges.
            vec3 n = normalize(fragNormal), v = normalize(frame.cameraPos.xyz - fragWorldPos);
            float lit = 0.5 + 0.5 * dot(n, normalize(-frame.lightDir.xyz));
            float rim = pow(1.0 - clamp(dot(n, v), 0.0, 1.0), 2.5);
            float shine = pow(max(dot(reflect(-v, n), normalize(-frame.lightDir.xyz)), 0.0), 24.0);
            outColor.rgb = albedo * (0.35 + 1.9 * lit * lit + 5.0 * rim) + vec3(1.2 * shine);
        }
        outShadowHistory = vec4(1.0, 1.0, 50000.0, 0.0);
        outRayHistory = vec4(0.0);
        // Real reprojection velocity: this path covers both genuinely
        // static geometry (the boundary wall) and transient quads (dust
        // puffs, impact flashes). Camera-motion reprojection is exactly
        // right for the former and a close approximation for the latter
        // (their own drift between frames is small; the TAA neighborhood
        // clamp bounds the residual error). A zero would smear everything
        // here when the camera moves; a sentinel would kill TAA over the
        // full quad footprint including its transparent texels.
        outVelocity = computeScreenVelocity();
        return;
    }

    vec3 normal = normalize(fragNormal);
    // Close up, tree leaves are single sheets (see Mesh::treeLeafGeometry): light
    // the side that is seen.
    if (kSurface == kSurfaceTreeFoliage && fragFoliageFade.y > 0.5 &&
        dot(normal, frame.cameraPos.xyz - fragWorldPos) < 0.0) normal = -normal;
    if (kSurface == kSurfaceTreeFoliage) {
        // Closer still, each leaf catches the light at its own angle.
        vec3 face = normalize(cross(dFdx(fragWorldPos), dFdy(fragWorldPos)));
        if (dot(face, frame.cameraPos.xyz - fragWorldPos) < 0.0) face = -face;
        if (leafClose > 0.0) {
            normal = normalize(mix(normal, face, 0.55 * leafClose));
            float across = abs(leafAcross(fragUV)), along = fragUV.y;
            if (fragUV.x > 10.0) {
                // Pine: a blade is a few needles side by side.
                float needles = 0.5 + 0.5 * cos(6.2831853 * pineNeedle(fragUV).x);
                albedo *= mix(1.0, 0.62 + 0.62 * needles, leafClose * leafDetail.x);
            } else {
                float rib = 1.0 - smoothstep(0.03, 0.14, across);
                float vein = abs(fract(fragUV.x > 6.0 ? oakVein(leafAcross(fragUV), along) : along * 8.0 - across * 1.3) - 0.5) * 2.0;
                vein = smoothstep(0.72, 0.98, vein) * (1.0 - 0.6 * across);
                albedo *= mix(vec3(1.0), vec3(0.93) + rib * vec3(0.55, 0.42, 0.30) * leafDetail.x
                                         + vein * vec3(0.24, 0.20, 0.10) * leafDetail.y, leafClose);
            }
        }
    }
    vec3 toLight = normalize(-frame.lightDir.xyz);

    // Offset the ray origin along the normal to avoid self-shadowing
    // ("shadow acne") from the surface the ray starts on. Directional light
    // has no real distance limit, so tMax just needs to comfortably exceed
    // the scene's extent (terrain worldSize is 180, corner-to-corner
    // diagonal ~255) -- this also doubles as traceReflection's tMax, and a
    // near-horizontal reflection ray can travel close to that full diagonal
    // before hitting anything or reaching open sky.
    const float kShadowBias = 0.02;
    const float kShadowTMax = 500.0;
    // Mix in a per-frame counter (golden-ratio additive recurrence) so each
    // frame jitters differently even for a completely static camera/scene --
    // without this, temporal accumulation has nothing to actually average
    // over time (see the comment on cameraPos.w in Application::drawFrame).
    float noiseSeed =
        fract(interleavedGradientNoise(gl_FragCoord.xy) + frame.cameraPos.w * 0.6180339887);
    vec3 rayNormal = normalize(fragRayNormal);
    vec3 rayOrigin = fragRayWorldPos + rayNormal * kShadowBias;
    // Spend rays where their detail is resolvable. Temporal accumulation
    // converges the reduced medium/far samples over successive frames, while
    // the near gameplay area keeps the original quality. AO's 0.35-unit
    // contact detail is too small to see at long range, so it can disappear
    // entirely beyond 45 units without changing the readable image.
    // The fully ray-traced mode (--tree-shadows rays) is the quality
    // mode and is explicitly aimed at hardware well above the Arc A370M this
    // project's other budgets are tuned for, so it gets a much larger ray
    // allowance than the mapped-shadow modes' distance LOD allows. It is
    // also the mode that most needs one: it is the only path where canopy
    // occlusion comes from rays rather than a prefiltered shadow map, and a
    // 2-ray estimate of a gappy leaf proxy is exactly the input that leaves
    // tree shade looking like flat noise no matter how long it accumulates.
    bool rayQuality = frame.treeShadowParams.x < .5;
    // Mapped-shadow modes scale their budgets with the ray-quality preset
    // (frame.rayBudget.x, the pause menu's RAY QUALITY): high is the
    // original allowance; medium and low lean harder on the temporal
    // accumulation below, trading convergence speed and some penumbra
    // noise for GPU time. The ray-traced mode keeps its own quality budget.
    // Tanks always get the high budget: they skip the temporal history
    // (their reprojection is invalid -- see isTank below), so a cut there
    // shows directly as dither noise, and they cover few pixels anyway.
    int preset = isDynamicObject > 0.5 ? 2 : int(frame.rayBudget.x + .5);
    bool nearRange = currentViewDist < 18.0, midRange = currentViewDist < 45.0;
    int shadowSamples = rayQuality ? (midRange ? kShadowSamples + 1 : kShadowSamples)
                       : preset >= 2 ? (nearRange ? kShadowSamples : midRange ? 2 : 1)
                       : preset == 1 ? (nearRange ? 2 : 1)
                       : 1;
    int shadowEdgeSamples = rayQuality ? (midRange ? kShadowEdgeExtraSamples + 3 : kShadowEdgeExtraSamples)
                           : preset >= 2 ? (nearRange ? kShadowEdgeExtraSamples : midRange ? 2 : 0)
                           : preset == 1 ? (nearRange ? 3 : midRange ? 1 : 0)
                           : nearRange ? 2 : 0;
    int aoSamples = rayQuality ? (midRange ? kAOSamples + 2 : kAOSamples)
                  : preset >= 2 ? (nearRange ? kAOSamples : midRange ? 1 : 0)
                  : preset == 1 ? (nearRange ? 2 : midRange ? 1 : 0)
                  : nearRange ? 1 : 0;
    // Leaf rays especially: these sample the canopy's optical depth, and
    // foliageTransmission turns that estimate into an exponential, so their
    // count sets how finely quantized crown shade is before the temporal
    // filter ever sees it. Two rays can only ever say "none, half or all".
    int leafSamples = rayQuality ? (currentViewDist < 45.0 ? 10 : 6)
                    : currentViewDist < 18.0 ? 4 : 2;
    // Grass covers much of the view in slivers too thin to show a noisy pixel,
    // so one shadow and one contact ray each are enough: 1.4 ms less than the
    // ground's own budget in a match view. The ray-traced mode keeps it all.
    if (thinPlant && !rayQuality) {
        shadowSamples = 1;
        shadowEdgeSamples = 0;
        aoSamples = min(aoSamples, 1);
    }
    bool shadowsEnabled = frame.windTime.z > 0.5;
    // One-bounce indirect (see traceIndirect), and the
    // single most expensive thing in it -- each sample is a closest-hit
    // query plus, on a hit, a shadow ray. Four per pixel near, two far, with
    // the temporal filter doing the rest.
    bool giEnabled = kGlobalIllumination && shadowsEnabled && frame.skyZenith.w > 0.5;
    // Blades of grass are too thin to show the noise of one ray each.
    int giSamples = !giEnabled ? 0 : isDynamicObject > 0.5 ? 4 : thinPlant ? 1 : currentViewDist < 45.0 ? 3 : 2;
    // Tree leaves in the mapped-shadow modes skip their per-pixel ray
    // queries entirely: canopy self-shadowing (the dominant lighting cue on
    // foliage) already comes from mappedTreeShadow below, and leaves are
    // visually noisy enough geometry that the remaining ray-only effects
    // (solid-occluder shadows from terrain/tank onto leaves, contact AO
    // inside a crown) don't read at gameplay distance. Measured ~3.5ms of an
    // 18ms foliage-lighting pass on the Arc A370M target. kSurface is a
    // specialization constant, so the main pipeline compiles this away and
    // every other material's rays are untouched; the legacy ray mode
    // also keeps the full ray path for comparison.
    bool foliageRaysSkipped = kSurface == kSurfaceTreeFoliage && frame.treeShadowParams.x > .5;
    // Skip the ray queries entirely rather than just discarding their
    // result -- the point of the toggle is to measure/avoid their cost, not
    // just their visual effect.
    // x: solid-occluder visibility. y: canopy occlusion fraction. Kept
    // separate rather than pre-multiplied -- see the temporal-blend comment
    // below for why one combined value can't be filtered with a single
    // policy. The y term stays a linear occluded-ray fraction all the way
    // through the temporal blend and only becomes a transmission at the very
    // end, via foliageTransmission -- see that function's comment.
    // With mapped tree shadows, rays look only for solid things. A tank is one, and
    // the ray-traced mode's rays look for leaves as well.
    bool sunRay = true, contactRay = true;
    if (kSurface != kSurfaceTank && !foliageRaysSkipped && !rayQuality) {
        solidsInReach(rayOrigin, toLight, sunRay, contactRay);
        // Plants and trunks may touch branches well above the ground, which the map
        // does not record. Water shows nothing of so slight a shade.
        contactRay = (contactRay || !(isTerrain || kSurface == kSurfaceGrass)) && !isWater;
    }
    vec2 rawShadowFoliage = shadowsEnabled && sunRay && !foliageRaysSkipped
        ? traceSoftShadow(rayOrigin, toLight, kShadowTMax, noiseSeed, shadowSamples, shadowEdgeSamples,
                          leafSamples)
        : vec2(1.0, 0.0);
    float rawSolid = rawShadowFoliage.x;
    float rawFoliage = rawShadowFoliage.y;
    // A different derived seed so AO's samples aren't identical to shadow's.
    float aoSeed = fract(noiseSeed * 2.718281828 + 0.31415926);
    // Contact AO is subsumed by the indirect gather when that is on: a
    // bounce ray that lands on the tank's underside a few centimetres away
    // returns that dark surface's radiance instead of sky, which is the
    // same darkening measured properly rather than as a scalar.
    float rawAO = shadowsEnabled && contactRay && !foliageRaysSkipped && !giEnabled && frame.treeShadowParams.w > .5
        ? traceAO(rayOrigin, rayNormal, aoSeed, aoSamples, kAORadius, kAOStrength) : 1.0;
    vec3 rawIndirect = vec3(0.0);
#ifdef GLOBAL_ILLUMINATION
    // Full bounced light takes twice the rays and follows them further.
#ifdef SECOND_BOUNCE
    const int passes = 2;
#else
    const int passes = 1;
#endif
    if (giEnabled && !foliageRaysSkipped) {
        vec2 start = vec2(interleavedGradientNoise(gl_FragCoord.xy), interleavedGradientNoise(gl_FragCoord.yx + vec2(113.0, 47.0)));
        int used = int(frame.cameraPos.w) * giSamples * passes;
        for (int pass = 0; pass < passes; ++pass)
            rawIndirect += traceIndirect(rayOrigin, rayNormal, start, used + pass * giSamples, giSamples) / float(passes);
    }
#endif

    // Temporal accumulation: blend this frame's noisy few-sample estimates
    // with history reprojected from last frame, so both terms converge
    // toward a stable, much-higher-effective-sample-count result over a
    // few frames instead of showing raw per-frame noise.
    //
    // The legacy ray mode retains the previous experimental accumulation.
    // Mapped tree visibility is evaluated after this block.
    // The solid-occluder and foliage-transmission terms are smoothed
    // independently (in separate history textures) rather than as one
    // combined number, because they need opposite blending policies. Solid
    // visibility legitimately needs the adaptive fast-snap-on-real-change
    // logic below (a moving tank's own shadow sweeping across static
    // ground). Foliage transmission has no equivalent fast case to protect:
    // the ray-traced leaf proxy is static geometry, decoupled from wind sway
    // (see basic.vert), so its true value at a given point never changes
    // frame to frame -- only the few-sample *estimate* of it does. Feeding
    // that estimate's noise through the same disagreement classifier as
    // solid visibility was the actual bug behind the reported "denoising
    // isn't working": a 2-4 ray estimate of a sparse, gappy proxy disagrees
    // with its own history by more than the dead zone on nearly every frame,
    // forever, since there's no real per-frame change for the noise to
    // settle down into agreeing with. That kept the adaptive alpha pinned
    // near its fast-snap ceiling for foliage-affected pixels permanently, so
    // raw sampling noise passed straight through basically every frame no
    // matter how the classifier's constants were tuned. Foliage instead
    // always uses a small fixed alpha (see kFoliageHistoryAlpha below):
    // heavy, unconditional smoothing is exactly correct for a value with
    // nothing legitimate to react quickly to.
    vec4 prevClip = frame.prevViewProj * vec4(fragPrevWorldPos, 1.0);
    // Motion vector for the TAA resolve, independent of whether the
    // shadow/AO reprojection below is enabled -- see computeScreenVelocity.
    outVelocity = computeScreenVelocity();
    float solidFactor = rawSolid;
    // Accumulated canopy occlusion fraction, not yet a light transmission.
    float foliageOcclusion = rawFoliage;
    // Accumulated one-bounce indirect irradiance (linear HDR).
    vec3 indirect = rawIndirect;
    float aoFactor = rawAO;
    float shadowDisagreementHistory = 0.0;
    // foliageRaysSkipped also skips the whole history read/blend: with the
    // raw estimates pinned at 1.0 there is nothing to accumulate, and the
    // reprojected history taps were a measurable slice of the foliage pass.
    if (shadowsEnabled && !foliageRaysSkipped && frame.treeShadowParams.z < .5 && prevClip.w > 0.001) {
        vec2 prevNDC = prevClip.xy / prevClip.w;
        // Y is flipped relative to the textbook NDC->UV formula because the
        // app renders with a negative-viewport-height trick (corrects
        // Vulkan's flipped-Y NDC for rasterization) -- that changes which
        // framebuffer/image row a given NDC.y lands on, so the UV mapping
        // has to flip to match, or this reads a vertically mirrored (and
        // therefore essentially unrelated) part of last frame's image.
        vec2 prevUV = vec2(prevNDC.x * 0.5 + 0.5, 0.5 - prevNDC.y * 0.5);
        if (prevUV.x >= 0.0 && prevUV.x <= 1.0 && prevUV.y >= 0.0 && prevUV.y <= 1.0) {
            vec4 historySample = texture(historyShadow, prevUV);
            // Disocclusion check: if this exact world point HAD been
            // visible last frame, it should have measured this distance
            // from last frame's camera. Compare that to what was actually
            // stored at the reprojected pixel -- a large mismatch means a
            // different surface occupied that pixel last frame (e.g. the
            // tank has since moved away, revealing ground that used to be
            // hidden underneath it), so the stored value belongs to that
            // other surface and must not be blended in here. Shared by both
            // shadow and AO since they're read from the same pixel.
            float expectedPrevDist = length(frame.prevCameraPos.xyz - fragPrevWorldPos);
            float distDiff = abs(historySample.z - expectedPrevDist);
            float tolerance = max(0.05 * expectedPrevDist, 0.15);
            if (distDiff < tolerance) {
                vec4 historyRaySample = texture(historyFoliage, prevUV);
                // The +/-6 texel spatial taps that used to run here in the
                // ray mode are gone: SHADOW_REDESIGN.md already flagged the
                // recursive blur (each frame's average fed back into history)
                // as a credible cause of the mushy tree shade, and the 20 Sep
                // comparison confirmed it -- with the taps the LOD1 leaf mesh
                // still read as a soft blob; without them, at the same ray
                // budget, the dappling matches the PCSS cascades. Temporal
                // accumulation alone carries the noise now; the mapped modes
                // never used these taps.
                if (false) {
                    // Retained for reference only -- see above.
                    vec2 texelSize = 6.0 / vec2(textureSize(historyShadow, 0));
                    vec2 shadowAoSum = historySample.xy;
                    float tapWeight = 1.0;
                    // Foliage-transmission history shares these same four
                    // offsets and the same validity test (both textures are
                    // reprojected with the identical prevUV, so a tap that's
                    // across a depth edge for one is across it for the other).
                    vec4 foliageSum = historyRaySample;
                    float foliageWeight = 1.0;
                    vec4 tapRight = texture(historyShadow, prevUV + vec2(texelSize.x, 0.0));
                    if (abs(tapRight.z - expectedPrevDist) < tolerance) {
                        shadowAoSum += tapRight.xy; tapWeight += 1.0;
                        foliageSum += texture(historyFoliage, prevUV + vec2(texelSize.x, 0.0)); foliageWeight += 1.0;
                    }
                    vec4 tapLeft = texture(historyShadow, prevUV - vec2(texelSize.x, 0.0));
                    if (abs(tapLeft.z - expectedPrevDist) < tolerance) {
                        shadowAoSum += tapLeft.xy; tapWeight += 1.0;
                        foliageSum += texture(historyFoliage, prevUV - vec2(texelSize.x, 0.0)); foliageWeight += 1.0;
                    }
                    vec4 tapUp = texture(historyShadow, prevUV + vec2(0.0, texelSize.y));
                    if (abs(tapUp.z - expectedPrevDist) < tolerance) {
                        shadowAoSum += tapUp.xy; tapWeight += 1.0;
                        foliageSum += texture(historyFoliage, prevUV + vec2(0.0, texelSize.y)); foliageWeight += 1.0;
                    }
                    vec4 tapDown = texture(historyShadow, prevUV - vec2(0.0, texelSize.y));
                    if (abs(tapDown.z - expectedPrevDist) < tolerance) {
                        shadowAoSum += tapDown.xy; tapWeight += 1.0;
                        foliageSum += texture(historyFoliage, prevUV - vec2(0.0, texelSize.y)); foliageWeight += 1.0;
                    }
                    historySample.xy = shadowAoSum / tapWeight;
                    historyRaySample = foliageSum / foliageWeight;
                }

                // Adaptive blend rate: the depth check only catches a
                // changed *surface* at this pixel, not a changed *lighting*
                // state on the same static surface -- e.g. ground the tank
                // has just driven off of is still the same ground (passes
                // the check above) but its true shadow/AO state just
                // flipped. A fixed slow blend would take many frames to
                // catch up, reading as a trailing smear following the
                // moving tank. Snap quickly (high alpha) when the fresh
                // estimate disagrees a lot with history; stay slow/stable
                // (low alpha) when they already roughly agree, to keep the
                // noise-smoothing benefit in the steady-state case.
                //
                // Dead zone below the ramp: with only a handful of samples
                // per frame, a penumbra pixel's rawSolid is quantized (5
                // samples => steps of 0.2) and jitters between those steps
                // every frame from sampling noise alone, not a real lighting
                // change. Without a dead zone that noise alone was enough to
                // disagree with history by more than the old multiplier
                // needed to hit max alpha, so penumbra pixels snapped hard
                // almost every frame and never actually accumulated -- the
                // literal cause of the reported "shadow edges still noisy,
                // not temporally stable".
                //
                // Threshold/floor tuned low: a hard occluder edge (e.g. the
                // tank's own shadow sweeping across static ground) is sharp
                // in world space, but the multi-sample jittered average
                // smooths that into a *gradual*, multi-frame ramp in the
                // estimate rather than one clean full-magnitude jump -- each
                // individual frame's disagreement during that transition was
                // often moderate, not large enough to clear the old
                // threshold (0.3), so it kept getting classified as noise
                // and heavily damped for the whole transition instead of
                // just the one frame it should've taken. Lowering the
                // threshold fixed the lag but let ordinary single-sample
                // quantization noise leak into the ramp too, since one noisy
                // frame alone can already exceed the lower bar.
                //
                // Fix: smooth the disagreement *signal* itself over 2 frames
                // before feeding it to the ramp, rather than reacting to a
                // single frame's value. A real transition's disagreement
                // stays elevated for several consecutive frames (that's what
                // the multi-frame ramp above described), so the smoothed
                // signal still climbs and triggers a fast blend within a
                // frame or so; a noise spike is a one-frame blip that gets
                // roughly halved away before it can trip the threshold.
                // The tank's own surface doesn't just need fast convergence
                // -- reprojecting it via prevViewProj is not even valid in
                // the first place. That reprojection assumes fragWorldPos
                // was a STATIC point that can be found in last frame's image
                // by undoing the camera's motion; for a moving rigid body,
                // this frame's world position of a given tank-local point
                // wasn't where that point was last frame (the tank was
                // somewhere else), so whatever pixel prevUV lands on holds
                // data for a different point entirely (or none). Blending
                // that in at any nonzero weight -- however small -- doesn't
                // just lag, it occasionally mixes in genuinely wrong data,
                // which is what kept showing up as ghosting no matter how
                // high the blend alpha went. Skip history for the tank's own
                // shadow entirely; isDynamicObject is a dedicated tag for
                // this rather than inferred from specularStrength (which
                // now varies between the tank's own camo/metal parts).
                bool isTank = isDynamicObject > 0.5;
                float shadowAlpha;
                if (isTank) {
                    shadowAlpha = 1.0;
                } else {
                    float shadowDisagreement = abs(rawSolid - historySample.x);
                    // Smoothed over more frames than the original 0.5:
                    // widening the 0.15 threshold itself to compensate for a
                    // noisier raw estimate was tried and rejected -- it
                    // biased the converged shadow noticeably brighter, not
                    // just slower to settle, because it suppresses response
                    // asymmetrically (rare bright sampling outliers still
                    // clear a higher bar and snap in fast; the more common
                    // moderate-dark readings no longer do). Averaging over
                    // more frames before comparing to the *same* original
                    // threshold instead asks for the disagreement to be
                    // sustained for longer, which quantization blips aren't
                    // and a real change (the tank driving under a tree, its
                    // own shadow sweeping past) still is.
                    // EMA rate and ramp both recalibrated 2026-09-20 for the sun
                    // cone's move from 0.05 (then 0.015) rad down to near-
                    // physical 0.006. At the old width a moving hard edge (the
                    // tank's own shadow sweeping over static ground) produced a
                    // genuinely gradual multi-frame ramp in the RAW per-frame
                    // estimate -- the design assumption this classifier is
                    // built on, described above -- so its ~4-5 frame
                    // convergence lagged only a fraction of that already-
                    // gradual transition, and the mismatch wasn't visible. At
                    // 0.006 rad the true transition is close to a single-frame
                    // step, so the same convergence speed showed up as a
                    // visibly fading trail behind the tank (a converging
                    // sequence like 0.59 -> 0.18 -> 0.08 -> 0.05 of the way to
                    // the new value, each step clearly visible against a hard
                    // shadow edge) -- reported as ghosting.
                    //
                    // Faster EMA and a steeper ramp reach full trust within
                    // about a frame for a real full-magnitude step. This is
                    // safe against reintroducing the original "noisy penumbra
                    // edges" bug the dead zone exists to prevent because the
                    // near-range solid-shadow path now traces up to 12 rays
                    // per pixel (see rayQuality in main()), well above the 5
                    // this classifier was originally tuned against -- a single
                    // noisy sample's worth of disagreement, damped by the EMA,
                    // still lands inside the dead zone (see the worked
                    // examples this comment used to justify 0.25/0.15/4.0,
                    // now 0.4/0.07/6.0 against the new sample counts).
                    shadowDisagreementHistory = mix(historySample.w, shadowDisagreement, 0.4);
                    shadowAlpha =
                        mix(0.08, 0.9, clamp((shadowDisagreementHistory - 0.07) * 6.0, 0.0, 1.0));
                }
                shadowAlpha = max(shadowAlpha, fragFoliageFade.w);
                solidFactor = mix(historySample.x, rawSolid, shadowAlpha);

                // AO: same invalid-reprojection reasoning as shadow above
                // applies here too, so skip history for the tank's own
                // surface entirely. Elsewhere, fixed fast blend: with a
                // fixed alpha, (1-alpha)^n of the stale value survives after
                // n frames -- at alpha=0.5 that's 12.5% still left after 3
                // frames, enough to read as a trail. alpha=0.75 leaves under
                // 2% after 3 frames, close enough to call fully resolved.
                float aoAlpha = isTank ? 1.0 : 0.75;
                aoAlpha = max(aoAlpha, fragFoliageFade.w);
                aoFactor = mix(historySample.y, rawAO, aoAlpha);

                // Foliage: no adaptive classifier, no isTank fast path, no
                // fragFoliageFade override -- unlike solid visibility and
                // AO, this value has no legitimate fast-changing case to
                // protect (see the comment above where solidFactor/
                // foliageFactor are declared), so it always uses the same
                // small alpha. (1-0.06)^n: about half the initial error is
                // gone after 11 frames, under 10% after 36 -- roughly a
                // second at 30fps to settle from a cold start, which is fine
                // for a value that then stays put.
                const float kFoliageHistoryAlpha = 0.06;
                foliageOcclusion = mix(historyRaySample.r, rawFoliage, kFoliageHistoryAlpha);
                // Indirect: same reasoning as foliage -- a 2-4 ray estimate
                // of a hemisphere integral is far too noisy to trust per
                // frame, and the quantity it estimates changes slowly. The
                // tank is the exception: its reprojection is approximate and
                // its lighting genuinely moves with it, so it takes a faster
                // blend and accepts some residual noise.
                float giAlpha = isTank ? 0.20 : 0.08;
                vec3 before = historyRaySample.gba;
#ifdef GLOBAL_ILLUMINATION
                // Bounced light varies gently, so neighbours on the same surface help
                // settle it. (Shadows must not be spread like this; see above.)
                if (giEnabled) {
                    vec2 texel = 1.0 / vec2(textureSize(historyShadow, 0));
                    float angle = 6.2831853 * noiseSeed, weight = 1.0;
                    vec2 reach = vec2(cos(angle), sin(angle)) * (currentViewDist < 20.0 ? 3.5 : 2.0);
                    for (int i = 0; i < 4; ++i) {
                        vec2 at = prevUV + reach * texel;
                        reach = vec2(-reach.y, reach.x);
                        if (abs(texture(historyShadow, at).z - expectedPrevDist) > 0.5 * tolerance) continue;
                        before += 0.5 * texture(historyFoliage, at).gba;
                        weight += 0.5;
                    }
                    before /= weight;
                }
#endif
                indirect = mix(before, rawIndirect, giAlpha);
            }
        }
    }
    // Shape the accumulated occlusion fraction into an actual sunlight
    // transmission, once, after all temporal averaging -- see
    // foliageTransmission's comment for why the order matters.
    float foliageFactor = foliageTransmission(foliageOcclusion);
    // Current-frame mapped visibility never enters screen-space history.
    if (frame.treeShadowParams.x > .5)
        foliageFactor = shadowsEnabled ? mappedTreeShadow(fragWorldPos, normal, toLight) : 1.0;
    if (frame.treeShadowParams.w < .5) aoFactor = 1.0;
    float shadowFactor = solidFactor * foliageFactor;
    // Applied after the temporal-history writes above (which carry only the
    // noisy ray-based terms): cloud shadow is smooth and deterministic, so
    // it needs no accumulation and must not contaminate the history's
    // disagreement classifier. Shares the master SHADOWS setting.
    if (shadowsEnabled) shadowFactor *= cloudShadow(fragWorldPos);
    vec3 countrysideLight = vec3(1.0);
    if (kSurface == kSurfaceTerrain) {
        vec2 uv = fragWorldPos.xz / kCountrysideShadeWidth + 0.5, dx = dFdx(uv), dy = dFdy(uv);
        if (max(abs(fragWorldPos.x), abs(fragWorldPos.z)) > 0.5 * kTerrainWorldSize)
            countrysideLight = textureGrad(countrysideShadeTex, uv, dx, dy).rgb;
        // Lanes and farmyards, worn down to stone and dust.
        albedo = mix(vec3(0.185, 0.160, 0.118) * (0.85 + 0.3 * valueNoise2D(fragWorldPos.xz * 1.7)), albedo, countrysideLight.b);
        if (shadowsEnabled) shadowFactor *= countrysideLight.r;
    }
    // A sentinel distance while shadows are off, not currentViewDist: re-
    // enabling shouldn't let the very next frame trust a "fully lit" history
    // written for a reason that had nothing to do with the actual surface.
    outShadowHistory = shadowsEnabled ? vec4(solidFactor, aoFactor, currentViewDist, shadowDisagreementHistory)
                                      : vec4(solidFactor, aoFactor, 50000.0, 0.0);
    // History carries the linear occlusion fraction and the indirect
    // irradiance, matching what historyRaySample is blended as above.
    outRayHistory = vec4(foliageOcclusion, indirect);
    // Baked, so it stays out of the history too.
    if (kSurface == kSurfaceTerrain) aoFactor *= countrysideLight.g;

    // Diffuse-only bump: applied after the shadow/AO rays (which stay on the
    // true geometric normal -- perturbing their origin bias or hemisphere
    // basis with a fake micro-bump would just add noise, not detail) but
    // before the diffuse term, which is exactly where a flat-lit decal look
    // comes from.
    vec3 litNormal = normal;
    if (heightBlend > 0.5) {
        litNormal = normalize(normal - terrainBump);
    } else if (rockMaterial) {
        litNormal = normalize(normal - (rockGradient - normal * dot(rockGradient, normal)));
    } else if (mapped) {
        litNormal = normalize(normal - mapGradient);
    } else if (kSurface == kSurfaceBark) {
        litNormal = normalize(normal - 0.9 * (barkGradient - normal * dot(barkGradient, normal)));
    } else if (bumpStrength > 0.001) {
        // Track marks: same idea as terrain's bump above (fake heightfield
        // perturbing the normal), but using trackHeightField's procedural
        // ridge signal instead of terrain's texture-luminance approach --
        // see trackHeightField's comment for why. Also, a track mark can be
        // rotated to any tank heading, so it can't take terrain's shortcut
        // of perturbing directly along world X/Z either. fragTangent (the
        // model matrix's local +X axis, matching the tread texture's U/width
        // direction -- see TrackTextureGenerator and Mesh::quad's UVs) gives
        // the real per-instance direction to perturb along instead.
        // Re-orthogonalize against the interpolated normal (Gram-Schmidt)
        // since fragTangent alone isn't guaranteed exactly perpendicular
        // after a non-uniform-scaled (width != length) model matrix.
        vec3 tangent = normalize(fragTangent - normal * dot(fragTangent, normal));
        vec3 bitangent = cross(tangent, normal);  // matches +V/forward, see fragTangent's comment
        const float kTrackBumpStep = 1.0 / 128.0;  // matches TrackTextureGenerator's size
        float heightCenter = trackHeightField(sampleUV);
        float heightU = trackHeightField(sampleUV + vec2(kTrackBumpStep, 0.0));
        float heightV = trackHeightField(sampleUV + vec2(0.0, kTrackBumpStep));
        vec2 trackBump = vec2(heightU - heightCenter, heightV - heightCenter) * bumpStrength;
        litNormal = normalize(normal - tangent * trackBump.x - bitangent * trackBump.y);
    }
    // Opaque foliage still needs fine surface relief. Build a
    // derivative tangent frame from their real UV mapping, then treat albedo
    // luminance as a compact height channel.
    if ((isLeaf && !leafSheet) || (barkMaterial && kSurface != kSurfaceBark)) {
        vec3 dpdx = dFdx(fragWorldPos), dpdy = dFdy(fragWorldPos);
        vec2 duvdx = dFdx(sampleUV), duvdy = dFdy(sampleUV);
        float det = duvdx.x * duvdy.y - duvdx.y * duvdy.x;
        if (abs(det) > 1e-6) {
            vec3 tangent = normalize((dpdx * duvdy.y - dpdy * duvdx.y) / det);
            vec3 bitangent = normalize((-dpdx * duvdy.x + dpdy * duvdx.x) / det);
            vec2 texel = 1.0 / vec2(textureSize(materialTex, 0));
            vec3 lw = vec3(0.299, 0.587, 0.114);
            float h = dot(texColor, lw);
            float hu = dot(texture(materialTex, sampleUV + vec2(texel.x, 0.0)).rgb, lw);
            float hv = dot(texture(materialTex, sampleUV + vec2(0.0, texel.y)).rgb, lw);
            const float strength = 2.5;
            litNormal = normalize(litNormal - tangent * (hu - h) * strength -
                                  bitangent * (hv - h) * strength);
        }
    }
    float diffuse = max(dot(litNormal, toLight), 0.0) * shadowFactor;
    // Ambient/fill term, darkened by AO at contact points (where the tank's
    // tracks, box bases, and tree trunks meet the ground) so those read as
    // grounded rather than floating; faces in shadow still read as dim
    // rather than pure black. Colored/directed by skyAmbientTint (see its
    // comment) instead of a flat constant, so a fragment's fill light now
    // visibly relates to the sky above it -- the same procedural sky the
    // dome, fog and reflections all already read from.
    vec3 ambientFill = giEnabled ? indirect
                                 : skyAmbientTint(litNormal) * frame.ambientColor.w * aoFactor;
    // Hollows and ledges of a boulder see less of the sky.
    if (rockMaterial) ambientFill *= fragUV.x;
    vec3 lighting = ambientFill + frame.sunColor.rgb * frame.sunColor.w * diffuse;
    if (isLeaf) {
        // Thin-leaf transmission: sunlight behind the surface produces a
        // warm green lift, while wrap lighting keeps solid canopy blobs from
        // developing unnaturally black hemispheres.
        float wrappedDiffuse = max((dot(litNormal, toLight) + 0.35) / 1.35, 0.0) * shadowFactor;
        float transmission = pow(max(dot(-litNormal, toLight), 0.0), 2.0) * shadowFactor;
        lighting = ambientFill +
                   frame.sunColor.rgb * frame.sunColor.w * (0.85 * wrappedDiffuse + 0.22 * transmission);
        albedo *= mix(vec3(0.88, 0.98, 0.82), vec3(1.08, 1.16, 0.72), transmission);
        // Seen against the sun, a thin leaf glows yellow-green.
        if (leafClose > 0.0)
            lighting += leafClose * 0.42 * frame.sunColor.rgb * frame.sunColor.w * shadowFactor *
                        max(dot(-litNormal, toLight), 0.0) * vec3(1.38, 1.38, 0.45);
    }

    // Blades of grass: thin, waxy and translucent. Each is lit on its own
    // curved face, from either side; the ones around it shade its root.
    // Single blades fade into an even turf with distance, as they get too thin
    // to draw, so everything here fades to the ground's own lighting.
    vec3 bladeNormal = normal;
    float bladeOpen = 1.0;
    if (kSurface == kSurfacePlant) {
        // PlantGeometry bakes how open to the light each point is, and whether
        // it is a thin leaf or something solid.
        float thin = max(fragUV.y, 0.0), open = fragUV.x;
        // Or it is a building (Buildings::kMasonry).
        const bool masonry = fragUV.y < -0.5;
        bladeNormal = normal;
        // Woods and hedges beyond the map (Countryside) are built from larger
        // pieces, so leaf-sized light and dark breaks those up.
        if (masonry) {
            // Courses of tile or brick, and weathering in larger patches.
            vec3 p = fragWorldPos;
            float near = 1.0 - smoothstep(40.0, 110.0, currentViewDist);
            float flatways = dot(p.xz, normalize(vec2(-normal.z, normal.x) + 1e-4));
            float courses = valueNoise2D(vec2(flatways * 3.0, p.y * 9.0));
            float weather = valueNoise2D(vec2(flatways * 0.9, p.y * 0.8) + 17.0);
            albedo *= mix(1.0, 0.72 + 0.56 * courses, near * 0.6) * (0.82 + 0.36 * weather);
        } else if (max(abs(fragWorldPos.x), abs(fragWorldPos.z)) > 0.5 * kTerrainWorldSize + 8.0) {
            vec3 p = fragWorldPos;
            float leaves = valueNoise2D(p.xz * 7.0 + p.y * vec2(5.3, -6.1)) * 0.6 +
                           valueNoise2D(p.zx * 15.0 + p.y * vec2(-12.7, 11.3)) * 0.4;
            open *= mix(1.0, 0.45 + 1.1 * leaves, 1.0 - smoothstep(60.0, 160.0, currentViewDist));
        }
        if (thin > 0.5 && dot(bladeNormal, frame.cameraPos.xyz - fragWorldPos) < 0.0) bladeNormal = -bladeNormal;
        float facingSun = dot(bladeNormal, toLight);
        bladeOpen = mix(0.20, 1.10, open);
        float reflected = 0.35 * thin * toLight.y + mix(1.0, 0.75, thin) * max(facingSun, 0.0);
        float through = 0.75 * thin * max(-facingSun, 0.0);
        vec3 sun = frame.sunColor.rgb * frame.sunColor.w * shadowFactor * bladeOpen;
        lighting = ambientFill * mix(bladeOpen, 1.0, 0.45) + sun * (reflected + through * vec3(1.38, 1.38, 0.45));
        // Leaves pass light on to each other, so a bush is never black inside.
        lighting += frame.sunColor.rgb * frame.sunColor.w * bladeOpen * aoFactor *
                    (masonry ? vec3(0.05, 0.055, 0.04) : vec3(0.11, 0.13, 0.05));
    }
    if (kSurface == kSurfaceGrass) {
        // Above 1 it is a flower head, not a blade; see grass.vert.
        const bool dead = fragUV.x > 6.0;  // a fallen leaf or twig
        const bool petals = fragUV.x > 1.5 && !dead;
        float up = min(fragUV.x, 1.0), nearBlades = fragUV.y;
        bladeNormal = normalize(cross(fragModelPos, fragTangent));
        if (dot(bladeNormal, frame.cameraPos.xyz - fragWorldPos) < 0.0) bladeNormal = -bladeNormal;
        float facingSun = dot(bladeNormal, toLight);
        vec2 open = petals || dead ? vec2(0.34, 1.12) : fragFoliageFade.xy;
        bladeOpen = mix(mix(0.88, 0.80 * open.y, petals || dead ? 0.0 : fragFoliageFade.z),
                        mix(open.x, open.y, up * (1.6 - 0.6 * up)), nearBlades);
        float ground = max(dot(normal, toLight), 0.0);
        float reflected = mix(ground, 0.35 * ground + 0.75 * max(facingSun, 0.0), nearBlades);
        float through = 0.75 * max(-facingSun, 0.0) * nearBlades;
        vec3 sun = frame.sunColor.rgb * frame.sunColor.w * shadowFactor * bladeOpen;
        // Deep in a tuft, what light there is has come off and through other blades.
        float enclosed = (1.0 - clamp(bladeOpen, 0.0, 1.0)) * nearBlades;
        lighting = ambientFill * mix(bladeOpen, 1.0, 0.35) * mix(vec3(1.0), vec3(0.86, 1.12, 0.50), enclosed) +
                   sun * (reflected + through * vec3(1.38, 1.38, 0.45)) +
                   frame.sunColor.rgb * frame.sunColor.w * shadowFactor * ground * enclosed * vec3(0.10, 0.15, 0.03);
        if (dead) {
            // Lying among the grass, and too dry to let light through.
            lighting = ambientFill * 0.85 + sun * mix(ground, max(facingSun, 0.0), 0.7 * nearBlades) * 0.92;
        }
        if (petals) {
            // Thin and pale, so light comes through whichever way it faces.
            lighting = ambientFill + sun * mix(ground, 0.45 + 0.55 * max(facingSun, 0.0), nearBlades);
            // Darker towards the middle, with a daisy's yellow eye.
            float rim = distance(fragWorldPos, fragFoliageFade.xyz) / fragFoliageFade.w;
            float detail = nearBlades * clamp(1.6 - 2.0 * fwidth(rim), 0.0, 1.0);
            bool daisy = fragUV.x < 2.5;
            albedo *= mix(1.0, daisy ? 1.0 : 0.72 + 0.40 * smoothstep(0.1, 0.8, rim), detail);
            if (daisy) albedo = mix(albedo, vec3(0.60, 0.36, 0.015), detail * (1.0 - smoothstep(0.26, 0.40, rim)));
        }
    }

    // Muzzle-flash/explosion point lights (see FrameUBO's dynamicLight*
    // arrays and DynamicLight.h) -- a simple unshadowed Lambertian
    // contribution per light, added on top of the sun-lit `lighting` above
    // rather than folded into it, since these are local and can be zero at
    // any given fragment (most of the time, all of them are). Deliberately
    // not ray-traced/shadowed: these are brief (<=0.3s) and few (<=4), so
    // the cost of real shadow rays isn't worth it for what's meant to read
    // as a quick flash, not a precise light source. Gated by aoFactor for
    // the same reason the Fresnel term below is: without it, a flash next
    // to a deep contact-AO crevice (e.g. under the tank) lights the inside
    // of that crevice as if it weren't occluded at all.
    vec3 dynamicLight = vec3(0.0);
    for (int i = 0; i < MAX_DYNAMIC_LIGHTS; ++i) {
        float lightIntensity = frame.dynamicLightColorIntensity[i].w;
        if (lightIntensity <= 0.0) continue;
        vec3 lightPos = frame.dynamicLightPosRadius[i].xyz;
        float lightRadius = frame.dynamicLightPosRadius[i].w;
        vec3 toDynLight = lightPos - fragWorldPos;
        float dynDist = length(toDynLight);
        if (dynDist >= lightRadius) continue;
        vec3 dynLightDir = toDynLight / max(dynDist, 0.001);
        float dynNdotL = max(dot(litNormal, dynLightDir), 0.0);
        // Smooth falloff to exactly 0 at lightRadius (squared so most of
        // the falloff happens near the edge, roughly inverse-square-ish
        // close to the light) -- avoids a hard-edged circle of light
        // sweeping across the ground as the flash's radius shrinks with it.
        float dynFalloff = 1.0 - dynDist / lightRadius;
        dynFalloff *= dynFalloff;
        dynamicLight += frame.dynamicLightColorIntensity[i].rgb * lightIntensity * dynNdotL * dynFalloff;
    }
    dynamicLight *= aoFactor;

    // Per-pixel specular map for the tank: tankSpecularGrain gives a fine,
    // scratched-metal-like shimmer across the whole surface -- pure noise,
    // no regular/periodic structure, unlike an earlier version of this that
    // also perturbed the normal in a seam grid (removed: at any grid
    // spacing fine enough to read as detail up close, it read as an
    // obviously artificial checkerboard at normal viewing distance instead
    // of like paneling). Left as plain pc.specularStrength for everything
    // else (terrain, water, etc.), same as before.
    float specularStrength = pc.specularStrength;
    if (isDynamicObject > 0.5 && !tankMaterial) {
        specularStrength = pc.specularStrength * mix(0.5, 1.5, tankSpecularGrain(fragUV));
    }
    if (tankMaterial) {
        specularStrength = pc.specularStrength * mix(0.75, 1.25, tankGrain);
        specularStrength *= 1.0 - clamp(tankDust * 1.7 + tankSoot * 0.9, 0.0, 0.9);
    }
    // Stone has a broad, faint mineral response; foliage only a tiny waxy
    // sheen. Both remain much rougher than painted metal.
    if (rockMaterial) specularStrength = 0.055 * (1.0 - rockMoss);
    else if (barkMaterial) specularStrength = 0.01;
    else if (isLeaf) specularStrength = mix(0.025, 0.10, leafClose);
    else if (mapped && !tankMaterial) specularStrength = 1.0;

    vec3 viewDir = normalize(frame.cameraPos.xyz - fragWorldPos);

    // Animated ripple: perturbs a *separate* shading normal used only by
    // the specular/Fresnel/reflection terms below, not the real diffuse
    // term or shadow-ray direction above -- water's surface should look
    // rippled without actually changing how it's lit/shadowed (which
    // would require real geometric displacement to do correctly). Two
    // criss-crossing sine waves at different scales/speeds avoid an
    // obviously repeating single-wave look; cameraPos.w is the same
    // per-frame counter already reused for shadow/AO jitter, just repurposed
    // here as an animation phase.
    vec3 shadingNormal = mapped ? litNormal : normal;
    // Wave-crest foam coverage, accumulated from the interactive wave
    // sources below and applied to the final surface colour/alpha.
    float waterFoam = 0.0, waterUnresolved = 0.0;
    if (isWater) {
        // Water UVs carry the generated flow direction. Still water shimmers in
        // place; a current carries the pattern along in two half-offset
        // phases, cross-faded so neither is seen to jump back.
        float time = frame.windTime.x;
        vec2 flow = fragUV;
        vec2 footprint = max(abs(dFdx(fragWorldPos.xz)), abs(dFdy(fragWorldPos.xz)));
        float pixel = max(footprint.x, footprint.y);
        vec3 ripples;
        if (dot(flow, flow) > 1e-6) {
            float phase = fract(time * 0.5);
            ripples = 1.6 * mix(waterRipples(fragWorldPos.xz - flow * (phase * 1.5), time, pixel),
                                waterRipples(fragWorldPos.xz - flow * (fract(phase + 0.5) * 1.5), time, pixel),
                                abs(phase * 2.0 - 1.0));
        } else {
            ripples = waterRipples(fragWorldPos.xz, time, pixel);
        }
        vec2 bump = ripples.xy;
        waterUnresolved = ripples.z;
        // Interactive waves (shell splashes, the tank's wading wake) -- see
        // frame.waterWaves. Each live source is an expanding ring wave
        // packet: a few sinusoidal crests inside an envelope riding the
        // advancing front, sharp ahead of it and trailing a longer damped
        // tail behind, exactly how a real disturbance on a calm pond decays.
        // Summed as radial slopes into the same shading normal as the
        // ambient shimmer above, so reflections and the sun glint visibly
        // bend around each crest as it propagates.
        vec2 waveBump = vec2(0.0);
        for (int i = 0; i < MAX_WATER_WAVES; ++i) {
            float slopeAmp = frame.waterWaves[i].w;
            if (slopeAmp <= 0.0) continue;
            vec2 toFrag = fragWorldPos.xz - frame.waterWaves[i].xy;
            float d = length(toFrag);
            // Signed distance from the wavefront; outside the packet the
            // envelope is ~0, skip before the transcendentals.
            float u = d - frame.waterWaves[i].z;
            if (u > 2.0 || u < -4.5 || d < 1e-4) continue;
            float envelope = exp(-u * u * (u > 0.0 ? 1.4 : 0.35));
            // Wavelength ~1 unit -- large enough to survive TAA at
            // mid-distance, small enough to read as water, not swell.
            waveBump += (toFrag / d) * (slopeAmp * 1.4 * envelope * cos(u * 6.4));
            // Foam scales with slope SQUARED: only steep young crests churn
            // white, while an aging swell keeps bending reflections long
            // after its foam has dissolved -- exactly how a real splash
            // fades. The much tighter envelope keeps the trace a narrow band
            // hugging the front, not a filled disc.
            waterFoam += slopeAmp * slopeAmp * exp(-u * u * (u > 0.0 ? 6.0 : 2.0));
        }
        // The wakes behind the tanks: see frame.wakePoints.
        float churn = 0.0;
        for (int tank = 0; tank < 2; ++tank) {
            const vec4 bounds = frame.wakeBounds[tank];
            if (bounds.z <= 0.0 || distance(fragWorldPos.xz, bounds.xy) > bounds.z) continue;
            // The nearest point of the path gives the wake's age and strength here.
            float nearest = 1e9, age = 0.0, strength = 0.0;
            vec2 away = vec2(0.0);
            for (int i = 0; i < WAKE_POINTS - 1; ++i) {
                const vec4 a = frame.wakePoints[tank * WAKE_POINTS + i], b = frame.wakePoints[tank * WAKE_POINTS + i + 1];
                if (a.w + b.w <= 0.0) continue;
                const vec2 along = b.xy - a.xy, from = fragWorldPos.xz - a.xy;
                const float t = clamp(dot(from, along) / max(dot(along, along), 1e-4), 0.0, 1.0);
                const vec2 off = from - along * t;
                const float d = dot(off, off);
                if (d < nearest) { nearest = d; away = off; age = mix(a.z, b.z, t); strength = mix(a.w, b.w, t); }
            }
            if (strength <= 0.001) continue;
            const float d = max(sqrt(nearest), 1e-3);
            const float arm = d - (bounds.w + 0.95 * age);   // distance outside the spreading arm
            const float crest = exp(-arm * arm * (arm > 0.0 ? 5.0 : 0.9)) * exp(-0.45 * age);
            waveBump += away / d * strength * 0.42 * crest * cos(arm * 4.6);
            // White along the young crest, and churned water between the arms.
            const float lane = 1.0 - smoothstep(bounds.w * 0.65, bounds.w * 1.05 + 0.25 * age, d);
            churn = max(churn, strength * max(0.95 * exp(-arm * arm * 7.0 - 1.3 * age), 0.9 * lane * exp(-0.42 * age)));
        }
        // Same aliasing guard as the ambient shimmer, but the ~1-unit
        // wavelength holds up much farther before dropping below a pixel.
        bump += waveBump * mix(1.0, 0.15, smoothstep(30.0, 80.0, currentViewDist));
        // Broken, patchy foam: modulate hard by a fine noise so crests read as churned bubbles rather
        // than the solid painted rings the old billboard meshes drew.
        if (waterFoam + churn > 0.004) {
            // Each layer is turned, so the noise shows no square grid.
            vec2 at = fragWorldPos.xz;
            float bubbles = 0.40 * valueNoise2D(mat2(0.80, 0.60, -0.60, 0.80) * at * 5.0) +
                            0.35 * valueNoise2D(mat2(0.28, 0.96, -0.96, 0.28) * at * 13.0 + 17.3) +
                            0.25 * valueNoise2D(mat2(0.94, -0.34, 0.34, 0.94) * at * 31.0 + 5.1);
            waterFoam = clamp(waterFoam * 5.0, 0.0, 0.6) * smoothstep(0.30, 0.75, bubbles);
            // Fading foam breaks into ever smaller patches instead of turning grey.
            waterFoam = max(waterFoam, 0.8 * min(churn * 1.8, 1.0) * smoothstep(0.80 - 0.70 * churn, 1.35 - 0.70 * churn, bubbles + 0.12));
        }
        shadingNormal = normalize(normal + vec3(bump.x, 0.0, bump.y));
        // A real sun-glint on water is a small, tight, bright highlight, not
        // a broad sheen -- low roughness gives GGX the same tight-highlight
        // behavior the old exponent-150 Blinn-Phong term aimed for.
        roughness = clamp(0.07 + waterUnresolved * 2.2, 0.07, 0.30); metalness = 0.0; f0Dielectric = 0.02;
    }

    // Energy-conserving GGX microfacet specular replaces the old flat
    // Blinn-Phong highlight for every opaque material. Leaves keep their
    // existing Blinn-Phong-lite look untouched -- an explicit compatibility
    // case (see the roadmap), not covered by this opaque-surface model.
    // diffuseWeight is the BRDF's own (1-Fresnel)*(1-metalness) energy
    // split; for leaves it instead reproduces the old flat
    // mix(1.0,0.75,specularStrength) diffuse-darkening constant exactly, so
    // foliage stays pixel-identical.
    vec3 specular;
    vec3 diffuseWeight;
    float fresnelRim = 0.0;
    // Ambient light reflected specularly rather than diffusely, filling in
    // exactly the energy diffuseWeight removes below for metals. Without
    // this, a high-metalness surface (diffuseWeight collapses toward 0) is
    // only ever lit by the sun's tight GGX highlight, reading as near-black
    // everywhere else. Most materials use a broad normal-based sky fill;
    // the tank, crates and wet ground reflect environmentLight below.
    // F0 tints this by the steel colour for metals and by the small
    // dielectric reflectance otherwise. Leaves keep their existing model.
    vec3 ambientSpecular = vec3(0.0);
    if (isLeaf) {
        vec3 halfDir = normalize(toLight + viewDir);
        float specAngle = max(dot(shadingNormal, halfDir), 0.0);
        specular = mix(vec3(1.0), vec3(0.8, 1.0, 0.5), leafClose) * (pow(specAngle, 20.0) * specularStrength * 0.6 * shadowFactor);
        // Fresnel/rim term: surfaces brighten at grazing view angles, a
        // cheap but very characteristic cue for metal. Kept subtle and
        // tinted toward neutral gray rather than white so it doesn't bleach
        // the paint color. Gated by aoFactor (unlike specular above, which
        // already has shadowFactor) -- grazing angles cluster inside
        // concave nooks exactly where AO is darkest, so without this an
        // occluded crevice still gets a full-strength rim glow that reads
        // as a lit patch floating in shadow.
        fresnelRim = pow(1.0 - max(dot(shadingNormal, viewDir), 0.0), 3.0) *
                     specularStrength * 0.18 * aoFactor;
        diffuseWeight = vec3(mix(1.0, 0.75, specularStrength));
    } else {
        vec3 f0 = mix(vec3(f0Dielectric), metalTint, metalness);
        BrdfResult brdf = evaluateGGX(shadingNormal, viewDir, toLight, roughness, metalness, f0);
        specular = brdf.specular * specularStrength * shadowFactor;
        diffuseWeight = brdf.diffuseWeight;
        // Grazing-angle brightening is already inside the BRDF's own
        // Fresnel term above -- no separate rim term needed.
        ambientSpecular = skyAmbientTint(shadingNormal) * frame.ambientColor.w * aoFactor *
                          f0 * mix(1.0, 0.5, roughness);
        if (thinPlant) {
            // A waxy sheen from the sun, and the sky glancing off the tips.
            // The face is softened towards the ground's so it reads as a
            // sweep of light over the grass instead of glitter.
            vec3 sheenNormal = normalize(mix(normal, bladeNormal, 0.45 * max(fragUV.y, 0.0)));
            BrdfResult sheen = evaluateGGX(sheenNormal, viewDir, toLight, 0.6, 0.0, vec3(0.04));
            float tip = bladeOpen * bladeOpen;
            // Rolled off where it would whiten: at a low angle most of the light
            // is caught by other blades first.
            specular = sheen.specular / (1.0 + 14.0 * sheen.specular) * shadowFactor * tip * vec3(0.85, 1.0, 0.55);
            float grazing = pow(1.0 - max(dot(sheenNormal, viewDir), 0.0), 5.0);
            ambientSpecular = skyAmbientTint(sheenNormal) * frame.ambientColor.w * aoFactor * tip *
                              (0.02 + 0.05 * grazing * max(fragUV.y, 0.0)) * vec3(0.8, 1.0, 0.6);
        }
        if (tankMaterial || (kSurface == kSurfaceProp && mapped) || wetFilm > 0.0) {
            // The sky and ground around it, by the way it faces. Needs no rays.
            vec3 environment = environmentLight(reflect(-viewDir, shadingNormal), roughness);
            float grazing = pow(1.0 - max(dot(shadingNormal, viewDir), 0.0), 5.0);
            vec3 envFresnel = f0 + (max(vec3(1.0 - roughness), f0) - f0) * grazing;
            vec3 reflected = environment * aoFactor * envFresnel * mix(1.15, 0.85, roughness);
            // The bank and its reeds hide much of the low sky from the mud, which
            // would otherwise look like pale sand from a distance.
            ambientSpecular = isTerrain ? mix(ambientSpecular, reflected, wetFilm * 0.4) : reflected;
        }
    }

    vec3 base = albedo * lighting * diffuseWeight + ambientSpecular + albedo * dynamicLight;

    // Environment reflection. Base case is the analytic sky+cloud function
    // above sampled along the reflection vector -- one shared cloud lookup,
    // and correct for the common case of a reflection heading toward open
    // sky (matches what the actual sky dome looks like, since the dome
    // itself is deliberately kept out of the ray-traced scene). Reflective
    // surfaces (reflectivity > 0: the tank, water) additionally trace an
    // actual ray along reflectDir; a hit replaces the sky color with a
    // real, occlusion-aware shaded result (see traceReflection) so nearby
    // trees/rocks/terrain darken the reflection instead of it always
    // showing sky regardless of what's actually nearby. Gated behind
    // reflectivity so matte surfaces (terrain, trees, boxes -- the vast
    // majority of fragments) never pay for a ray they'd multiply by zero
    // anyway. Uses shadingNormal (the rippled one for water) so the
    // reflection direction wobbles with the fake waves too.
    float effectiveReflectivity = reflectivity;
    // Water: the bed shows through what the water has not absorbed, along the
    // bent path down to it and back, and the rest is the water's own murk.
    // Reflection takes its Fresnel share of both: little when looking down,
    // most of it towards the far shore.
    float waterClear = 1.0, waterEdge = 1.0;
    if (isWater) {
        float depth = max(fragColor.x, 0.0);  // metres, from WaterGenerator
        float facing = clamp(dot(shadingNormal, viewDir), 0.0, 1.0);
        float bent = sqrt(1.0 - (1.0 - viewDir.y * viewDir.y) / 1.77);
        const float kMurk = 1.5;  // per metre: a silty, peaty lowland lake
        waterClear = exp(-kMurk * depth * (1.0 + 1.0 / bent));
        // A film a few centimetres deep fades out over the wet bank.
        waterEdge = smoothstep(0.0, 0.05, depth);
        effectiveReflectivity = (0.02 + 0.98 * pow(1.0 - facing, 5.0)) * 0.88 * waterEdge;
        finalAlpha = 1.0 - (1.0 - effectiveReflectivity) * waterClear;
    } else {
        // Rough surfaces reflect the environment more weakly/diffusely than
        // a mirror-smooth one -- a cheap analytic stand-in for real
        // roughness-filtered environment sampling. Still just the existing
        // unfiltered procedural-sky/ray-traced sample below; a full
        // prefiltered-IBL pass is later roadmap work.
        effectiveReflectivity *= mix(1.0, 0.15, roughness);
    }

    // Matte surfaces do not need an environment color at all. Keeping the
    // analytic cloud sky and reflection direction inside this uniform branch
    // avoids a sizeable block of procedural noise work on terrain, foliage,
    // rocks, crates, and other non-reflective draws without changing output.
    vec3 envColor = vec3(0.0);
    if (effectiveReflectivity > 0.01) {
        vec3 reflectDir = reflect(-viewDir, shadingNormal);
        // Ripples never reflect what is under the water, and those too fine to
        // draw still lift the average reflection off the horizon.
        if (isWater) reflectDir = normalize(vec3(reflectDir.x, abs(reflectDir.y) + waterUnresolved * 1.2, reflectDir.z));
        // Roughness-filtered environment sample: a mirror-smooth surface
        // (roughness 0) samples the sky exactly along the reflection vector;
        // a rougher surface blends toward skyAmbientTint(shadingNormal) --
        // the same sky-derived hemisphere tint diffuse/ambientSpecular
        // lighting above already uses, and the direction a fully rough
        // "reflection" actually converges to (every incoming direction
        // scattered roughly evenly across the surface's local hemisphere).
        // There's no real prefiltered mip chain here (the sky is a
        // procedural function, not a captured cubemap to blur), so this is
        // the cheap analytic equivalent, not a full IBL pass -- see the
        // roadmap's "Selective advanced lighting and atmosphere" entry.
        vec3 sharpEnv = skyColor(reflectDir);
        vec3 roughEnv = skyAmbientTint(shadingNormal);
        envColor = mix(sharpEnv, roughEnv, roughness);
        vec3 reflectionHit;
        vec3 reflOrigin = fragWorldPos + normal * kShadowBias;
        // Independent of shadow/AO toggles. Keep the sky fallback when REFLECTIONS
        // disables closest-hit rays, isolating reflected-geometry cost.
        float reflectionDistance;
        if (frame.windTime.w > .5 && isWater) {
            // Ripples too fine to draw smear the land down the water: some of each pixel
            // looks over it and some does not. The sky is too even for that to matter.
            vec3 mirrored = reflect(-viewDir, shadingNormal);
            float spread = fract(interleavedGradientNoise(gl_FragCoord.xy) + frame.cameraPos.w * 0.61803398875);
            int looks = waterUnresolved > 0.012 ? 2 : 1;
            vec3 seen = vec3(0.0);
            for (int i = 0; i < looks; ++i) {
                float lift = (spread + float(i)) / float(looks);
                vec3 way = normalize(vec3(mirrored.x, abs(mirrored.y) + waterUnresolved * 2.4 * lift * lift, mirrored.z));
                vec3 colour = envColor;
                // Far enough for the hills around the map (see TerrainSurround), in the same haze.
                if (traceReflection(reflOrigin, way, 800.0, reflectionHit, reflectionDistance)) {
                    float haze = 1.0 - exp(-max(reflectionDistance - frame.atmosphere.x, 0.0) * frame.atmosphere.y);
                    haze = mix(haze, 1.0, smoothstep(280.0, 640.0, length(reflOrigin.xz + way.xz * reflectionDistance)));
                    colour = mix(mix(reflectionHit, skyGradient(way), haze), roughEnv, roughness);
                }
                seen += colour;
            }
            envColor = seen / float(looks);
        } else if (frame.windTime.w > .5 && traceReflection(reflOrigin, reflectDir, kShadowTMax, reflectionHit, reflectionDistance)) {
            envColor = mix(reflectionHit, roughEnv, roughness);
        }
    }

    // A true blend rather than adding the reflection on top of the full
    // base color -- the previous `base + env*reflectivity` double-counts
    // brightness (at reflectivity 0.4 you'd get 100% of base AND 40% of a
    // bright sky color, reading as a washed-out pale sheet rather than
    // "mostly transparent, tinted by depth, plus a reflection"). Negligible
    // difference for the tank's own tiny reflectivity (0.06).
    vec3 result = mix(base, envColor, effectiveReflectivity) +
                  specular * frame.sunColor.rgb * frame.sunColor.w + fresnelRim * vec3(0.6);

    if (isWater) {
        // Peat and algae scatter a little green-brown light back. Divided by
        // alpha because blending multiplies by it again.
        vec3 murk = vec3(0.020, 0.034, 0.017) * (lighting + dynamicLight);
        result = (envColor * effectiveReflectivity + murk * (1.0 - effectiveReflectivity) * (1.0 - waterClear) +
                  specular * frame.sunColor.rgb * frame.sunColor.w * waterEdge) / max(finalAlpha, 0.02);
    }

    // Wave-crest foam sits on top of the reflection/absorption blend:
    // aerated water scatters diffusely white and hides the surface beneath,
    // so it also pulls alpha up toward opaque where it is dense.
    if (waterFoam > 0.001) {
        result = mix(result, vec3(0.72, 0.78, 0.8), waterFoam);
        finalAlpha = mix(finalAlpha, 0.92, waterFoam);
    }

    // Fogged toward the sky color along the actual camera->fragment
    // direction (not the reflection vector envColor uses above) so it reads
    // as haze sitting between the viewer and the surface, not a reflection.
    // currentViewDist is already computed above for the temporal-history
    // disocclusion check.
    vec3 viewToFragDir = normalize(fragWorldPos - frame.cameraPos.xyz);
    vec3 fogColor = skyGradient(viewToFragDir);
    float fogDist = max(currentViewDist - frame.atmosphere.x, 0.0);
    float fogFactor = 1.0 - exp(-fogDist * frame.atmosphere.y);
    // The surrounding hills finish dissolving into the sky before their mesh
    // stops at 670 units. Nothing within the play area reaches this range.
    if (isTerrain || kSurface == kSurfacePlant) fogFactor = mix(fogFactor, 1.0, smoothstep(280.0, 640.0, length(fragWorldPos.xz)));

    // Aerial perspective, separate from (and starting before) the fog term:
    // real haze mutes saturation and cool-shifts colour long before it
    // whites anything out. With only the exponential fog above, mid-distance
    // trees stayed fully saturated and then hills abruptly went milky --
    // there was no gradual tonal recession tying foreground to horizon.
    // Ramps in from just past the chase-cam range and saturates at ~50%
    // desaturation so even the far edge keeps some of its own colour; the
    // fog mix below then carries the final fade into the sky. Skips the sky
    // and unlit (boundary-line) paths, which returned earlier.
    // Start pushed out 25 -> 55 and the ceiling trimmed 0.5 -> 0.4. Real
    // aerial perspective over a few tens of metres of clear air is
    // negligible; at the old start the ramp was already desaturating grass
    // barely past the chase camera, which is most of why sunlit turf read as
    // a muted olive rather than the vivid yellow-green of the reference
    // photos. The recession cue this exists for happens at hillside and
    // treeline distance, not at the player's feet.
    const float kAerialStart = 55.0;
    const float kAerialDensity = 0.0045;
    const float kAerialMax = 0.4;
    float aerialT = (1.0 - exp(-max(currentViewDist - kAerialStart, 0.0) * kAerialDensity)) * kAerialMax;
    float resultLuma = dot(result, vec3(0.2126, 0.7152, 0.0722));
    result = mix(result, vec3(resultLuma) * vec3(0.95, 0.99, 1.06), aerialT);

    result = mix(result, fogColor, fogFactor);

    outColor = vec4(result, finalAlpha);
}

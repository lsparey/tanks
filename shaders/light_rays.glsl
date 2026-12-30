// Tracing rays, and what they find: the sky, and the colour of things from afar. Shared by
// basic.frag and ground_light.frag. Needs frame.glsl and sceneTLAS.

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
    vec3 sky = mix(frame.skyHorizon.rgb, frame.skyZenith.rgb,
                   pow(clamp(dir.y, 0.0, 1.0), 0.42));
    // A low sun warms its own side of the sky, most of all near the ground.
    if (frame.lightDir.w > 0.0) {
        float near = 0.5 - 0.5 * dot(dir, frame.lightDir.xyz);
        sky = mix(sky, frame.sunColor.rgb * frame.sunColor.rgb * 0.85, frame.lightDir.w * near * near * near * (1.0 - clamp(dir.y, 0.0, 1.0)));
    }
    return sky;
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

// Orthonormal basis around `n`, used to jitter a ray direction within a
// small cone (soft shadows) or hemisphere (AO) instead of a single fixed
// direction.
void buildBasis(vec3 n, out vec3 t, out vec3 b) {
    vec3 up = abs(n.y) < 0.999 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    t = normalize(cross(up, n));
    b = cross(n, t);
}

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

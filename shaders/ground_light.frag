#version 460
#extension GL_GOOGLE_include_directive : require
#extension GL_EXT_ray_query : require
#extension GL_EXT_ray_tracing_position_fetch : require

// The light that reaches the ground by way of other things, over the whole map from above.
// The sun and everything that casts a shadow here stay put for a whole game, so it is worked
// out once: GroundLightPass averages a few more rays into every texel each frame until there
// are plenty, and basic.frag only looks it up.
#define GLOBAL_ILLUMINATION
#define SECOND_BOUNCE
// Leaves, bark, and what kFixedMask marks. Tanks and crates move.
#define BOUNCE_MASK 0x16u
const uint kGroundMask = 0x10u;

#include "frame.glsl"
layout(set = 2, binding = 0) uniform accelerationStructureEXT sceneTLAS;
#include "light_rays.glsl"
#include "ground_cover.glsl"
#include "bounced_light.glsl"

layout(push_constant) uniform Push { float side; int pass; } pc;
layout(location = 0) out vec4 outLight;

const int kSamples = 3;

void main() {
    const vec2 at = floor(gl_FragCoord.xy) + indirectPoint(vec2(0.5), pc.pass);
    vec3 from = vec3((at.x / pc.side - 0.5) * kTerrainWorldSize, 200.0, (at.y / pc.side - 0.5) * kTerrainWorldSize);
    vec3 normal = vec3(0.0, 1.0, 0.0);
    // Down to the ground itself, through any boulder standing on it.
    bool found = false;
    for (int i = 0; i < 6 && !found; ++i) {
        rayQueryInitializeEXT(rayQuery, sceneTLAS, gl_RayFlagsOpaqueEXT, kGroundMask, from, 0.001, vec3(0.0, -1.0, 0.0), 400.0);
        while (rayQueryProceedEXT(rayQuery)) {}
        if (rayQueryGetIntersectionTypeEXT(rayQuery, true) == gl_RayQueryCommittedIntersectionNoneEXT) break;
        from.y -= rayQueryGetIntersectionTEXT(rayQuery, true);
        found = rayQueryGetIntersectionInstanceCustomIndexEXT(rayQuery, true) == 1;
        if (!found) { from.y -= 0.01; continue; }
        vec3 p[3];
        rayQueryGetIntersectionTriangleVertexPositionsEXT(rayQuery, true, p);
        normal = normalize(cross(p[1] - p[0], p[2] - p[0]));  // the terrain is never turned
        if (normal.y < 0.0) normal = -normal;
    }
    if (!found) {
        outLight = vec4(skyAmbientTint(normal) * frame.ambientColor.w, 1.0);
        return;
    }
    const vec2 start = vec2(hash21(ivec2(gl_FragCoord.xy)), hash21(ivec2(gl_FragCoord.yx) + ivec2(113, 47)));
    outLight = vec4(traceIndirect(from + normal * 0.02, normal, start, pc.pass * kSamples, kSamples), 1.0);
}

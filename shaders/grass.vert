#version 450
#extension GL_GOOGLE_include_directive : require

// Blades of grass around the camera, planted entirely on the GPU: each draw is
// one square tile, and a blade's place, size and colour come from hashing its
// tile and index, so nothing is stored per blade. See GrassField.

#include "frame.glsl"
#include "ground_cover.glsl"

layout(set = 0, binding = 4) uniform sampler2DArray groundColourTex;
layout(set = 1, binding = 1) uniform sampler2D terrainControlTex;
layout(set = 1, binding = 2) uniform sampler2D terrainFieldTex;
layout(std430, set = 0, binding = 6) readonly buffer TerrainHeights { float heights[]; };
// 1 where nothing grows (open water), otherwise how flat tracks pressed it.
layout(std430, set = 0, binding = 7) readonly buffer PressedGrass { float pressed[]; };

// Same range as Pipeline::PushConstants; the matrix carries the tile.
layout(push_constant) uniform PushConstants {
    vec4 tile;     // xy: corner, z: size, w: blades at full density
    vec4 field;    // x: heights per side, y: pressed cells per side, z: full-density distance, w: range
    vec4 view;     // x: size of a pixel at one unit
} pc;

layout(location = 0) out vec3 fragNormal;
layout(location = 1) out vec3 fragColor;
layout(location = 2) out vec2 fragUV;
layout(location = 3) out vec3 fragWorldPos;
layout(location = 4) out vec3 fragTangent;
layout(location = 5) out vec3 fragModelPos;
layout(location = 6) out vec3 fragPrevWorldPos;
layout(location = 7) out vec3 fragRayWorldPos;
layout(location = 8) out vec3 fragRayNormal;
layout(location = 9) flat out vec4 fragFoliageFade;

// The depth pass and the lighting pass must agree exactly.
invariant gl_Position;

uint nextRandom(inout uint state) {
    state = state * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return (word >> 22u) ^ word;
}
float random01(inout uint state) { return float(nextRandom(state) >> 8u) / 16777216.0; }

float cornerHeight(ivec2 cell) {
    int side = int(pc.field.x);
    cell = clamp(cell, ivec2(0), ivec2(side - 1));
    return heights[cell.y * side + cell.x];
}

// Height on the drawn triangle, split like TerrainSurface::sampleAt, and a
// smooth normal from the slopes either side.
float groundHeight(vec2 xz, out vec3 normal) {
    float cells = pc.field.x - 1.0;
    vec2 p = clamp((xz / kTerrainWorldSize + 0.5) * cells, vec2(0.0), vec2(cells - 0.001));
    ivec2 c = ivec2(p);
    vec2 t = p - vec2(c);
    float h00 = cornerHeight(c), h10 = cornerHeight(c + ivec2(1, 0));
    float h01 = cornerHeight(c + ivec2(0, 1)), h11 = cornerHeight(c + ivec2(1, 1));
    vec2 before = vec2(mix(cornerHeight(c + ivec2(-1, 0)), cornerHeight(c + ivec2(-1, 1)), t.y),
                       mix(cornerHeight(c + ivec2(0, -1)), cornerHeight(c + ivec2(1, -1)), t.x));
    vec2 after = vec2(mix(cornerHeight(c + ivec2(2, 0)), cornerHeight(c + ivec2(2, 1)), t.y),
                      mix(cornerHeight(c + ivec2(0, 2)), cornerHeight(c + ivec2(1, 2)), t.x));
    vec2 left = vec2(mix(h00, h01, t.y), mix(h00, h10, t.x));
    vec2 right = vec2(mix(h10, h11, t.y), mix(h01, h11, t.x));
    vec2 slope = mix(right - before, after - left, t) * 0.5 * cells / kTerrainWorldSize;
    normal = normalize(vec3(-slope.x, 1.0, -slope.y));
    return t.y >= t.x ? h00 + (h01 - h00) * t.y + (h11 - h01) * t.x
                      : h00 + (h10 - h00) * t.x + (h11 - h10) * t.y;
}

float pressedAmount(vec2 xz) {
    int side = int(pc.field.y);
    ivec2 cell = clamp(ivec2((xz / kTerrainWorldSize + 0.5) * float(side)), ivec2(0), ivec2(side - 1));
    return pressed[cell.y * side + cell.x];
}

vec2 sway(vec2 xz, float time, float phase) {
    float gust = 0.5 + 0.5 * sin(dot(xz, vec2(0.21, 0.13)) - time * 0.9);
    float flutter = sin(time * 2.7 + phase * 6.2832 + dot(xz, vec2(0.9, 1.3)));
    return vec2(0.8, 0.6) * (0.10 + 0.22 * gust + 0.07 * flutter);
}

void hide() {
    gl_Position = vec4(0.0, 0.0, -1.0, 1.0);
    fragNormal = fragRayNormal = vec3(0.0, 1.0, 0.0);
    fragColor = fragWorldPos = fragPrevWorldPos = fragRayWorldPos = fragModelPos = vec3(0.0);
    fragUV = vec2(0.0);
    fragTangent = vec3(1.0, 0.0, 0.0);
    fragFoliageFade = vec4(0.0);
}

void main() {
    int blade = gl_VertexIndex / 5;
    int corner = gl_VertexIndex % 5;  // 0 1 root, 2 3 middle, 4 tip

    ivec2 tileId = ivec2(round(pc.tile.xy / pc.tile.z));
    uint state = uint(tileId.x) * 73856093u ^ uint(tileId.y) * 19349663u ^ uint(blade) * 83492791u;
    nextRandom(state);
    vec2 xz = pc.tile.xy + vec2(random01(state), random01(state)) * pc.tile.z;
    if (max(abs(xz.x), abs(xz.y)) > 0.5 * kTerrainWorldSize) { hide(); return; }

    // Blades thin out with distance in index order and shrink into the ground
    // before they go, while those that stay widen to cover the same area.
    float dist = distance(frame.cameraPos.xz, xz);
    float density = min(1.0, pow(pc.field.z / max(dist, 0.01), 1.5));
    float kept = density * (1.0 - smoothstep(pc.field.w * 0.55, pc.field.w, dist));
    float grow = clamp((kept - (float(blade) + 0.5) / pc.tile.w) / max(kept * 0.3, 1e-4), 0.0, 1.0);
    if (grow <= 0.0) { hide(); return; }

    float flattened = pressedAmount(xz);
    if (flattened > 0.99) { hide(); return; }

    vec3 groundNormal;
    vec3 root = vec3(xz.x, 0.0, xz.y);
    root.y = groundHeight(xz, groundNormal);

    vec2 mapUV = terrainMapUV(xz);
    vec4 control = textureLod(terrainControlTex, mapUV, 0.0);
    vec4 fields = textureLod(terrainFieldTex, mapUV, 0.0);
    float fieldsOn = step(0.25, fields.a);
    GroundCover cover = groundCover(root, groundNormal, control, fields, fieldsOn, groundPattern(xz), 0.10);
    float grass = 1.0 - smoothstep(0.15, 0.75, cover.rockiness);
    // Scorched ground has lost its grass.
    for (int i = 0; i < int(frame.weaponEffects.x); ++i) {
        float r = distance(frame.scorchPositionRadius[i].xz, xz) / max(frame.scorchPositionRadius[i].w, 0.01);
        grass *= mix(1.0, smoothstep(0.55, 1.0, r), frame.scorchParameters[i].x);
    }
    if (grass <= 0.02) { hide(); return; }

    vec2 patchNoise = grassPatchNoise(xz);
    float meadow = meadowAmount(control.b, patchNoise);

    float sizeRoll = random01(state), shadeRoll = random01(state), phase = random01(state);
    float yaw = random01(state) * 6.2831853, leanRoll = random01(state);
    // Rougher clumps stand above the rest here and there.
    float clump = smoothstep(0.62, 0.85, valueNoise2D(xz * 0.9 + vec2(31.0, 7.0)));
    float bladeHeight = mix(0.055, 0.12, meadow) * (1.0 + 0.9 * clump) * (0.6 + 0.8 * sizeRoll) *
                        (0.75 + 0.5 * valueNoise2D(xz * 1.7)) * mix(0.35, 1.0, grass) * grow;
    float bent = flattened * 0.85;
    vec2 facing = vec2(cos(yaw), sin(yaw));

    // Never narrower than about a pixel, or it would shimmer; and turned
    // partly towards the viewer, so none is ever seen exactly edge-on.
    float eyeDistance = max(distance(frame.cameraPos.xyz, root), 0.1);
    float width = max(0.0085 / sqrt(density), pc.view.x * eyeDistance * 1.2);
    vec2 across = normalize(vec2(frame.cameraPos.z - xz.y, xz.x - frame.cameraPos.x) + 1e-4);
    vec2 turned = vec2(-facing.y, facing.x);
    vec2 side = normalize(turned * (dot(turned, across) < 0.0 ? -1.0 : 1.0) + across * 0.9);

    float t = corner < 2 ? 0.0 : corner < 4 ? 0.5 : 1.0;
    float taper = corner < 2 ? 1.0 : corner < 4 ? 0.75 : 0.0;
    float edge = (corner & 1) == 0 ? -0.5 : 0.5;
    if (corner == 4) edge = 0.0;

    vec2 lean = facing * mix(0.15, 0.75, leanRoll) + facing * bent * 2.0;
    vec2 now = lean + sway(xz, frame.windTime.x, phase) * (1.0 - bent);
    vec2 before = lean + sway(xz, frame.windTime.y, phase) * (1.0 - bent);
    float rise = bladeHeight * t * (1.0 - bent * 0.8);
    vec3 base = root + vec3(side.x, 0.0, side.y) * (edge * width * taper) + vec3(0.0, rise, 0.0);
    // Sink the root a little so it never floats over a dip.
    if (corner < 2) base.y -= 0.01;
    float curve = t * t * bladeHeight;
    vec3 position = base + vec3(now.x, 0.0, now.y) * curve;
    vec3 previous = base + vec3(before.x, 0.0, before.y) * curve;

    // The turf's own local colour, darker at the shaded root than the tip.
    // Blade to blade contrast fades where single blades cannot be made out.
    vec2 uv = xz / 3.0 + (control.rg - 0.5) * 0.6 + patchNoise * 0.22;
    vec3 colour = mix(textureLod(groundColourTex, vec3(uv * 1.5, 0.0), 5.0).rgb,
                      textureLod(groundColourTex, vec3(uv * 1.03, 1.0), 5.0).rgb, meadow);
    colour *= turfTint(control, fields, fieldsOn, cover.slope);
    float near = 1.0 - smoothstep(4.0, 22.0, dist);
    colour *= mix(1.0, mix(0.82, 1.22, shadeRoll), mix(0.2, 1.0, near));
    colour *= mix(vec3(1.0), mix(vec3(0.94, 1.0, 0.9), vec3(1.12, 1.02, 0.9), leanRoll), near);
    // Paler towards the tip; basic.frag darkens the root by what shades it.
    colour *= mix(vec3(1.0), mix(vec3(0.85, 0.92, 0.85), vec3(1.18, 1.10, 0.95), t), near);

    gl_Position = frame.proj * frame.view * vec4(position, 1.0);
    fragNormal = groundNormal;
    fragColor = colour;
    // How far up the blade, and how much single blades count here.
    fragUV = vec2(t, near);
    fragWorldPos = position;
    fragPrevWorldPos = previous;
    // Rays start from the ground, so shadows and contact shading on the grass
    // are exactly those of the turf under it.
    fragRayWorldPos = root;
    fragRayNormal = groundNormal;
    // The blade's own axes: across it, and along its curve towards the tip.
    fragModelPos = vec3(side.x, 0.0, side.y);
    fragTangent = vec3(0.0, 1.0 - bent * 0.8, 0.0) + vec3(now.x, 0.0, now.y) * 2.0 * t;
    fragFoliageFade = vec4(0.0);
}

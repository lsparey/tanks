#version 450
#extension GL_GOOGLE_include_directive : require

// Blades of grass around the camera, planted entirely on the GPU: each draw is
// one square tile, and a blade's place, size and colour come from hashing its
// tile and index, so nothing is stored per blade. See GrassField.

#include "frame.glsl"
#include "ground_cover.glsl"
#include "rain.glsl"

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

// Meadow flowers, each made of two blades: one bends its five corners into a
// flat head, the next is its stem. They use the first blades of a tile, which
// are the last to thin out.
const int kFlowerBlades = 72;
const int kDaisy = 1, kButtercup = 2, kWhiteClover = 3, kRedClover = 4;

// Which flower grows here, if any. Each kind keeps to drifts of its own.
int flowerAt(vec2 xz, float roll) {
    // Within a drift they bunch together, a metre or so at a time.
    float bunchA = smoothstep(0.30, 0.72, valueNoise2D(xz * 0.85 + vec2(19.3, 71.9)));
    float bunchB = smoothstep(0.30, 0.72, valueNoise2D(xz * 1.05 + vec2(64.7, 28.1)));
    float buttercups = 0.95 * bunchA * smoothstep(0.44, 0.76, valueNoise2D(xz * 0.13 + vec2(12.7, 63.1)));
    float daisies = 0.95 * bunchB * smoothstep(0.46, 0.76, valueNoise2D(xz * 0.17 + vec2(81.3, 5.9)));
    float white = 0.70 * (1.0 - bunchA) * smoothstep(0.52, 0.80, valueNoise2D(xz * 0.21 + vec2(33.9, 47.7)));
    float red = 0.60 * (1.0 - bunchB) * smoothstep(0.56, 0.82, valueNoise2D(xz * 0.19 + vec2(3.1, 98.3)));
    // A few stragglers stand anywhere.
    if ((roll -= buttercups + 0.012) < 0.0) return kButtercup;
    if ((roll -= daisies + 0.012) < 0.0) return kDaisy;
    if ((roll -= white + 0.006) < 0.0) return kWhiteClover;
    if ((roll -= red) < 0.0) return kRedClover;
    return 0;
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
    int flower = 0;
    bool head = false;
    if (blade < kFlowerBlades) {
        // Both blades of a flower draw the same numbers.
        uint pairState = uint(tileId.x) * 19349663u ^ uint(tileId.y) * 83492791u ^ uint(blade / 2) * 73856093u;
        nextRandom(pairState);
        vec2 at = pc.tile.xy + vec2(random01(pairState), random01(pairState)) * pc.tile.z;
        flower = flowerAt(at, random01(pairState));
        if (flower > 0) {
            xz = at;
            state = pairState;
            head = (blade & 1) == 0;
        }
    }
    // Most blades belong to a tuft: drawn in towards its middle and splayed outwards,
    // tallest at the centre. The rest are a low, dark carpet between them.
    Sward sward = swardAt(xz);
    vec2 outward = vec2(0.0);
    float tuftHeight = 0.78, tuftRoll = 0.5, tuftHue = 0.5, rim = 0.0;
    bool tuft = flower == 0 && random01(state) < mix(0.45, 0.86, sward.tufted);
    if (tuft) {
        ivec2 cell = ivec2(floor(xz / kTuftSize));
        tuftRoll = hash21(cell + 137);
        tuftHue = hash21(cell + 571);
        float big = hash21(cell + 913);
        vec2 middle = (cell + 0.5) * kTuftSize, from = (xz - middle) / (0.5 * kTuftSize);
        // A square of blades becomes a round tuft.
        from *= max(abs(from.x), abs(from.y)) / max(length(from), 1e-3);
        rim = min(length(from), 1.0);
        vec2 centre = middle + (vec2(hash21(cell + 1310), hash21(cell + 2990)) - 0.5) * 0.7 * kTuftSize;
        float spread = mix(0.62, 0.34, sward.tufted) * mix(0.75, 1.35, big) * kTuftSize;
        xz = centre + from * spread;
        outward = from;
        tuftHeight = mix(0.90, mix(1.05, 1.95, big), sward.tufted) * (1.0 - 0.45 * rim * rim);
    }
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
        vec2 q = (xz - frame.scorchPositionRadius[i].xz) / max(frame.scorchPositionRadius[i].w, 0.01);
        if (dot(q, q) > 1.5) continue;
        // The same ragged edge as the mark on the ground beneath (see basic.frag).
        float r = length(q) + (valueNoise2D(q * 5.0 + frame.scorchPositionRadius[i].xz) - 0.5) * 0.36;
        grass *= mix(1.0, smoothstep(0.55, 1.0, r), frame.scorchParameters[i].x);
    }
    if (frame.rayBudget.z > 0.0) grass *= 1.0 - frame.rayBudget.z * smoothstep(0.0, 0.35, standingWater(xz, groundNormal.y));
    if (grass <= 0.02) { hide(); return; }

    vec2 patchNoise = grassPatchNoise(xz);
    float meadow = meadowAmount(control.b, patchNoise);

    bool needles;
    float litter = leafLitter(fields.a, xz, needles) * grass;

    float sizeRoll = random01(state), shadeRoll = random01(state), phase = random01(state);
    float yaw = random01(state) * 6.2831853, leanRoll = random01(state);
    // Under trees the grass grows thinly and dead leaves lie in it; some of the
    // blades become those.
    if (flower > 0 && litter > 0.15 + 0.5 * shadeRoll) { hide(); return; }
    bool fallen = false, twig = false;
    if (litter > 0.0 && flower == 0) {
        float roll = random01(state);
        fallen = roll < litter * (needles ? 0.72 : 0.62);
        twig = fallen && roll < litter * 0.018;
        if (!fallen && roll > 1.0 - litter * 0.25) { hide(); return; }
    }
    float bladeHeight = mix(0.070, 0.120, meadow) * sward.height * tuftHeight * (0.65 + 0.7 * sizeRoll) *
                        mix(0.35, 1.0, grass) * grow;
    bool dry = flower == 0 && fract(shadeRoll * 7.13 + phase) < sward.dry * (tuft ? 1.0 : 2.0);
    // Seed heads stand above the longer grass.
    bool seeding = flower == 0 && tuft && phase < 0.02 * meadow + 0.30 * max(sward.dry - 0.08, 0.0);
    if (seeding) bladeHeight *= 1.55;
    bladeHeight *= 1.0 - 0.25 * litter;
    if (flower > 0) {
        // Flowers reach the light just above the grass around them.
        float stand = mix(0.070, 0.115, meadow) * sward.height;
        bladeHeight = stand * (flower == kButtercup ? 1.35 : flower == kRedClover ? 1.2 : 1.0) *
                      (0.85 + 0.4 * sizeRoll) * mix(0.35, 1.0, grass) * grow;
    }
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
    if (seeding) {
        t = corner < 2 ? 0.0 : corner < 4 ? 0.74 : 1.0;
        taper = corner < 2 ? 0.4 : corner < 4 ? 1.15 : 0.0;
    }
    if (flower > 0) taper *= 0.45;
    float edge = (corner & 1) == 0 ? -0.5 : 0.5;
    if (corner == 4) edge = 0.0;

    vec2 lean = facing * mix(0.12, tuft ? 0.45 : 0.75, leanRoll) + outward * (0.25 + 0.65 * rim) + facing * bent * 2.0;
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
    float near = 1.0 - smoothstep(6.0, 30.0, dist);
    colour *= sward.tint;
    // Tufts can be told apart for further than blades can.
    float apart = 1.0 - smoothstep(20.0, 46.0, dist);
    colour *= mix(vec3(1.0), mix(0.68, 1.30, tuftRoll) * mix(vec3(0.86, 0.98, 1.10), vec3(1.16, 1.03, 0.84), tuftHue), apart);
    colour *= mix(1.0, mix(0.82, 1.22, shadeRoll), mix(0.2, 1.0, near));
    colour *= mix(vec3(1.0), mix(vec3(0.94, 1.0, 0.9), vec3(1.12, 1.02, 0.9), leanRoll), near);
    // Paler towards the tip; basic.frag darkens the root by what shades it.
    colour *= mix(vec3(1.0), mix(vec3(0.85, 0.92, 0.85), vec3(1.18, 1.10, 0.95), t), near);

    if (seeding) colour *= mix(vec3(1.0), vec3(1.18, 1.10, 1.45), smoothstep(0.3, 0.8, t) * near);

    // The blade's own axes: across it, and along its curve towards the tip.
    fragModelPos = vec3(side.x, 0.0, side.y);
    fragTangent = vec3(0.0, 1.0 - bent * 0.8, 0.0) + vec3(now.x, 0.0, now.y) * 2.0 * t;
    // How far up the blade, and how much single blades count here.
    fragUV = vec2(t, near);
    // How open to the light its root and tip are: least low down among a big tuft,
    // or beside one, and on the side of it away from the sun.
    float sunSide = dot(outward, normalize(-frame.lightDir.xz + 1e-4));
    float deep = clamp(sward.height * sward.tufted, 0.0, 1.5);
    fragFoliageFade = vec4(tuft ? mix(0.36, 0.20, deep / 1.5) : mix(0.34, 0.17, deep / 1.5),
                           tuft ? 1.12 + 0.16 * sunSide : mix(0.95, 0.62, deep / 1.5), apart, 0.0);
    if (dry) colour = mix(colour, mix(vec3(0.165, 0.128, 0.058), vec3(0.215, 0.180, 0.088), sizeRoll), 0.85 * near);
    if (fallen) {
        // Flat on the ground or caught a little way up in the grass, curled,
        // and at rest whatever the wind does.
        float lift = random01(state), curl = random01(state), tint = random01(state);
        float size = (twig ? 0.17 : needles ? 0.105 : 0.074) * (0.7 + 0.6 * sizeRoll) * grow;
        float breadth = twig ? 0.007 : needles ? 0.0085 : size * mix(0.42, 0.62, tint);
        // Fewer are drawn further off, each larger, as with the blades.
        float larger = 1.0 / sqrt(density);
        breadth = max(breadth * larger, pc.view.x * eyeDistance * (needles || twig ? 0.9 : 1.2));
        if (!needles && !twig) size *= mix(1.0, larger, 0.6);
        vec3 heading = vec3(facing.x, 0.0, facing.y);
        vec3 along = normalize(heading - groundNormal * dot(heading, groundNormal));
        along = normalize(along + groundNormal * mix(-0.05, 0.35, leanRoll * leanRoll));
        vec3 wide = normalize(cross(groundNormal + vec3(facing.y, 0.0, -facing.x) * (curl - 0.5) * 0.8, along));
        // The simple tiles draw one triangle from the root, so it is broad there.
        float shape = corner < 2 ? (needles || twig ? 1.0 : mix(0.28, 1.0, smoothstep(12.0, 14.0, dist)))
                    : corner < 4 ? 1.0 : 0.0;
        float bow = t * (1.0 - t) * 4.0;
        position = root + groundNormal * (0.006 + (twig ? 0.0 : 0.045 * lift * lift * grow) + bow * size * 0.16 * curl) +
                   along * (t * size) + wide * (edge * breadth * shape);
        if (twig) position += wide * (bow * size * 0.10 * (curl - 0.5));
        previous = position;
        vec3 brown = twig ? vec3(0.060, 0.045, 0.032)
                   : needles ? mix(vec3(0.080, 0.038, 0.018), vec3(0.215, 0.118, 0.050), tint)
                   : tint < 0.55 ? mix(vec3(0.058, 0.036, 0.020), vec3(0.120, 0.070, 0.030), tint / 0.55)
                   : tint < 0.93 ? mix(vec3(0.135, 0.092, 0.044), vec3(0.185, 0.130, 0.062), (tint - 0.55) / 0.38)
                                 : vec3(0.150, 0.150, 0.034);  // not long down
        colour = mix(needles ? kNeedleLitter : kLeafLitter, brown * mix(0.8, 1.15, shadeRoll), near);
        fragModelPos = wide;
        fragTangent = along;
        fragUV = vec2(7.0, near);
    }
    if (head) {
        // The top of the stem, which is where every corner of the head hangs from.
        vec3 tip = root + vec3(0.0, bladeHeight * (1.0 - bent * 0.8), 0.0);
        vec3 centre = tip + vec3(now.x, 0.0, now.y) * bladeHeight;
        // Facing the sky and a little towards the viewer, or it would be a line.
        vec3 toEye = normalize(frame.cameraPos.xyz - centre);
        vec3 up = normalize(vec3(facing.x * 0.30, 0.75, facing.y * 0.30) + toEye * 0.55);
        vec3 right = normalize(cross(vec3(facing.y, 0.0, -facing.x), up)), forward = cross(up, right);
        float full = flower == kDaisy ? 0.0135 : flower == kButtercup ? 0.0130 : 0.0120;
        full *= (0.8 + 0.4 * shadeRoll) * grow;
        // Below about a pixel across it stops shrinking and fades instead.
        float radius = max(full, pc.view.x * eyeDistance * 0.75);
        const float kAngles[5] = float[5](-2.199, -0.942, 2.827, 0.314, 1.571);
        vec3 spoke = (right * cos(kAngles[corner]) + forward * sin(kAngles[corner])) * radius;
        position = centre + spoke;
        previous = tip + vec3(before.x, 0.0, before.y) * bladeHeight + spoke;
        colour = mix(colour, flower == kDaisy ? vec3(0.50, 0.50, 0.47)
                           : flower == kButtercup ? vec3(0.66, 0.44, 0.012)
                           : flower == kWhiteClover ? vec3(0.44, 0.45, 0.33) : vec3(0.33, 0.10, 0.22),
                     clamp(full * full / (radius * radius) * 1.3, 0.0, 1.0) * (1.0 - smoothstep(20.0, 34.0, dist)));
        fragModelPos = right;
        fragTangent = forward;
        fragUV = vec2(1.0 + float(flower), near);
        fragFoliageFade = vec4(centre, radius);
    }

    gl_Position = frame.proj * frame.view * vec4(position, 1.0);
    fragNormal = groundNormal;
    fragColor = colour;
    fragWorldPos = position;
    fragPrevWorldPos = previous;
    // Rays start from the ground, so shadows and contact shading on the grass
    // are exactly those of the turf under it.
    fragRayWorldPos = root;
    fragRayNormal = groundNormal;
}

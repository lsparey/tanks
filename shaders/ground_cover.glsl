// What the ground is made of at a point. basic.frag shades the terrain with
// it and grass.vert plants blades with it, so grass never grows on ground
// drawn as mud, gravel or rock, and always matches the turf beneath it.

float hash21(vec2 p) {
    p = fract(p * vec2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return fract(p.x * p.y);
}

float valueNoise2D(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    float a = hash21(i);
    float b = hash21(i + vec2(1.0, 0.0));
    float c = hash21(i + vec2(0.0, 1.0));
    float d = hash21(i + vec2(1.0, 1.0));
    vec2 u = f * f * (3.0 - 2.0 * f);
    return mix(mix(a, b, u.x), mix(c, d, u.x), u.y);
}

const float kTerrainWorldSize = 180.0;

// UV of the control and field maps, which cover the whole terrain. Half-texel
// inset maps its world-space edges to texel centres, preserving the CPU-baked
// noise without sampling beyond the clamped texture edge. The surrounding land
// (TerrainSurround) continues past the maps, so mirror them there: clamping
// would drag each edge texel into a stripe.
vec2 terrainMapUV(vec2 xz) {
    const float kControlTexel = 1.0 / 512.0;
    vec2 uv = (xz / kTerrainWorldSize + 0.5) * (1.0 - kControlTexel) + 0.5 * kControlTexel;
    return 1.0 - abs(1.0 - mod(uv, 2.0));
}

// How thickly dead leaves lie here, 0 to 1, from the field map's alpha: above
// 0.75 under broad-leaved trees, below it under pines, whose needles these are
// instead. They gather in drifts, so the edge is never a ring round the tree.
float leafLitter(float fieldAlpha, vec2 xz, out bool needles) {
    float signedAmount = (fieldAlpha - 0.75) * 4.0;
    needles = signedAmount < 0.0;
    float amount = abs(signedAmount);
    if (fieldAlpha < 0.25 || amount < 0.03) return 0.0;
    float drift = valueNoise2D(xz * 1.3 + vec2(17.3, 41.9)) * 0.65 + valueNoise2D(xz * 3.7 + vec2(5.1, 77.3)) * 0.35;
    return clamp(amount * 1.5 - (1.0 - drift) * 0.75, 0.0, 1.0);
}
const vec3 kLeafLitter = vec3(0.088, 0.058, 0.030), kNeedleLitter = vec3(0.092, 0.050, 0.025);

struct GroundCover {
    float bankMud;        // trodden wet earth at a waterline
    float sedimentBar;    // bare deposits beside water
    float slope;          // rise over run
    float steepness;
    float slopeRockiness;
    float rockiness;      // 0 grass, 1 bare ground
};

float groundPattern(vec2 xz) {
    return 0.1 + valueNoise2D(xz * 0.9 + vec2(37.1, 214.6)) * 0.8;
}

// control: UV warp in RG, grass and gravel patch masks in BA.
// fields: rock, moisture and sediment. fieldsOn is 0 without them.
// pattern/patternWidth: groundPattern and how softly it cuts the edge.
GroundCover groundCover(vec3 worldPos, vec3 normal, vec4 control, vec4 fields, float fieldsOn,
                        float pattern, float patternWidth) {
    GroundCover g;
    // The innermost bank strip (moisture saturates within ~0.6 m of the
    // waterline) is trodden wet earth.
    g.bankMud = smoothstep(0.82, 0.97, fields.g) * fieldsOn;

    // Fade to the low-point (gravel) blend in valleys, for ground without
    // material fields. The threshold itself is jittered by a low-frequency noise rather than
    // being a pure function of height -- a plain height threshold draws
    // an artificial contour around every hill. Reuse the two finer patch
    // masks to break up the edge locally. Size the transition from the
    // terrain slope so it covers a short, roughly consistent distance
    // across the ground. Within that transition, use fine world-space
    // noise as a coverage threshold: small grass and gravel patches
    // interlock instead of forming a solid intermediate-colour ring.
    float rockyThreshold =
        -1.7 + (valueNoise2D(worldPos.xz * 0.05 + vec2(153.2, 88.7)) - 0.5) * 1.05;
    float boundaryBreakup = (control.b - control.a) * 0.28;
    float rockyBoundary = rockyThreshold - (worldPos.y + boundaryBreakup);
    g.slope = length(normal.xz) / max(abs(normal.y), 0.15);
    float physicalBlendWidth = clamp(g.slope * 0.9, 0.035, 0.14);
    float blendCoverage = smoothstep(-physicalBlendWidth, physicalBlendWidth, rockyBoundary);
    // Generated terrain drives exposure from its actual soil/erosion
    // history instead of the legacy height threshold: thin or scarred
    // soil reads as rock and strong deposition reads as bare bars. The
    // patch masks still break the boundary into interlocking pieces.
    // Deposition only reads as a bare bar right against the water: the
    // moisture gate keeps broad valley-floor sediment under its grass.
    g.sedimentBar = max(fields.b - 0.5, 0.0) * 2.0 *
                    smoothstep(0.55, 0.85, fields.g);
    // Bare mud margins hug every stream and lake: grass gives way to wet
    // earth right at the waterline instead of running into the water.
    float fieldCoverage = clamp(fields.r + g.sedimentBar + g.bankMud * 0.85 +
                                boundaryBreakup * 0.5, 0.0, 1.0);
    blendCoverage = mix(blendCoverage, fieldCoverage, fieldsOn);
    g.rockiness = smoothstep(pattern - patternWidth,
                             pattern + patternWidth, blendCoverage);
    // Saturated lake beds and the inner bank are continuously bare mud.
    // Do this after the noise threshold so it cannot punch grass patches
    // through the submerged material, even on flat, soil-filled floors.
    g.rockiness = max(g.rockiness, g.bankMud);

    // Steep ground reads as rocky regardless of height -- the plateau's
    // raised edges and the river/valley's banks (see HeightmapGenerator)
    // are exactly the steepest parts of the terrain, and real slopes
    // that steep don't hold a grass root system/soil the way flatter
    // ground does; they show bare rock/scree instead.
    // Steepness only needs the geometric slope, not the
    // bump-mapped shading normal. smoothstep range chosen so
    // gentle hillsides (most of the map) stay grass and only genuinely
    // steep faces pick this up.
    g.steepness = 1.0 - normal.y;
    g.slopeRockiness = smoothstep(0.32, 0.62, g.steepness);
    g.rockiness = max(g.rockiness, g.slopeRockiness);
    return g;
}

// Offsets that bend the grass texture and break up its patches.
vec2 grassPatchNoise(vec2 xz) {
    return vec2(valueNoise2D(xz * 0.43 + vec2(7.3, 91.2)),
                valueNoise2D(xz * 0.37 + vec2(55.9, 23.4))) - 0.5;
}

// 0 turf, 1 meadow.
float meadowAmount(float grassPatch, vec2 patchNoise) {
    return smoothstep(0.22, 0.82, grassPatch + patchNoise.x * 0.55);
}

// Living grass reflects only about a tenth of the light on it, less than the
// pictures it is drawn from.
const vec3 kTurfDepth = vec3(0.80, 0.77, 0.64);

// Field-scale turf colour: sunnier yellow-green on open and sloping ground,
// deeper green in damp hollows, lush throughout. The control map's broad warp
// noise and patch mask break the moisture field up so it never reads as
// contours. Moisture is near zero away from water, so it only pulls towards
// the deeper end.
vec3 turfTint(vec4 control, vec4 fields, float fieldsOn, float slope) {
    float openness = control.r * 0.75 + control.b * 0.25 - fields.g * 0.5 * fieldsOn +
                     min(slope, 0.6) * 0.2;
    return kTurfDepth * mix(vec3(0.76, 0.86, 0.80), vec3(1.07, 1.04, 0.95), smoothstep(0.18, 0.85, openness));
}

// The mixture of grasses, in patches a few metres across: lush, tall and dark where
// stock leave it alone; fine, short and bright; or gone to seed, with buff in it.
// Needs no maps, so a ray that lands on the ground can ask as well.
struct Sward {
    vec3 tint;      // of the turf's own colour; about 1 on average
    float height;
    float tufted;   // 0 an even lawn, 1 separate tussocks
    float dry;      // share of dead and seeding blades
};
Sward swardAt(vec2 xz) {
    float ragged = (valueNoise2D(xz * 1.9 + vec2(8.7, 51.3)) - 0.5) * 0.22;
    float a = valueNoise2D(xz * 0.115 + vec2(41.7, 9.1)) * 0.6 + valueNoise2D(xz * 0.37 + vec2(3.3, 67.9)) * 0.4 + ragged;
    float b = valueNoise2D(xz * 0.095 + vec2(77.1, 30.7)) * 0.6 + valueNoise2D(xz * 0.31 + vec2(19.9, 5.7)) * 0.4 - ragged;
    float lush = smoothstep(0.52, 0.68, a), fine = smoothstep(0.50, 0.34, a);
    float seeding = smoothstep(0.52, 0.70, b) * (1.0 - 0.8 * lush);
    Sward s;
    s.tint = mix(mix(vec3(1.0), vec3(0.62, 0.77, 0.84), lush), vec3(1.20, 1.12, 0.86), fine);
    s.tint *= mix(vec3(1.0), vec3(1.34, 1.02, 1.12), seeding * 0.75);
    s.height = (1.0 + 0.75 * lush - 0.26 * fine) * (1.0 + 0.35 * seeding);
    s.tufted = clamp(0.62 + 0.38 * lush - 0.35 * fine + 0.2 * seeding, 0.0, 1.0);
    s.dry = 0.05 + 0.20 * seeding + 0.04 * lush;
    return s;
}

// Tussocks: each square of ground this wide has one, somewhere near its middle.
const float kTuftSize = 0.42;

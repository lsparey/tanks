#version 460

// The glow round very bright things: the sun and its glints, muzzle flashes, fire.
// Halves the picture several times over, then adds the copies back together on the
// way up, so the glow is strong close by and faint far out. See BloomPass.

layout(location = 0) in vec2 fragUV;
layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 0) uniform sampler2D source;

layout(push_constant) uniform PushConstants {
    vec2 texel;  // of the source
    int step;    // 0 first halving, 1 later ones, 2 on the way up
} pc;

// Brighter than sky, cloud, white flowers and sunlit grass, so those keep their
// contrast and only what would dazzle glows.
const float kStart = 1.6, kKnee = 0.8;
// What a single pixel may add. Without it a spark one pixel wide makes the glow blink.
const float kMost = 8.0;
// How much each wider copy counts against the one inside it.
const float kSpread = 0.75;

vec3 dazzle(vec2 uv) {
    vec3 c = texture(source, uv).rgb;
    float peak = max(c.r, max(c.g, c.b));
    float over = clamp(peak - kStart + kKnee, 0.0, 2.0 * kKnee);
    over = max(over * over / (4.0 * kKnee), peak - kStart);
    return c * (min(over, kMost) / max(peak, 1e-4));
}

void main() {
    vec3 sum = vec3(0.0);
    if (pc.step == 2) {
        // A 3x3 tent, so the copies do not show as squares.
        for (int y = -1; y <= 1; ++y)
            for (int x = -1; x <= 1; ++x)
                sum += texture(source, fragUV + vec2(x, y) * pc.texel).rgb * float((2 - abs(x)) * (2 - abs(y)));
        outColor = vec4(sum / 16.0 * kSpread, 1.0);
        return;
    }
    // Four blurred samples cover 4x4 texels, so nothing between them is missed.
    for (int i = 0; i < 4; ++i) {
        vec2 uv = fragUV + (vec2(i & 1, i >> 1) * 2.0 - 1.0) * pc.texel;
        sum += pc.step == 0 ? dazzle(uv) : texture(source, uv).rgb;
    }
    outColor = vec4(sum * 0.25, 1.0);
}

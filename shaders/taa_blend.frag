#version 460

// Temporal anti-aliasing and upsampling. Each frame is drawn with a small
// shift (see Application's haltonJitter), so over several frames every output
// pixel is sampled at many points. This adds the new samples to the
// reprojected result so far, and limits that result to colours found around
// the pixel now, which removes trails without needing a depth test.
//
// Nothing is sharpened here: the output is the next frame's history, so
// sharpening would build up. tonemap.frag sharpens for display.

layout(location = 0) in vec2 fragUV;
layout(location = 0) out vec4 outColor;

layout(set = 0, binding = 0) uniform sampler2D currentColor;
layout(set = 0, binding = 1) uniform sampler2D velocityBuffer;
layout(set = 0, binding = 2) uniform sampler2D historyColor;

layout(push_constant) uniform PushConstants {
    // 0 on the first couple of frames, before both ping-pong history slots
    // hold a real blended result -- see Application's taaHistoryPrimed_.
    float historyValid;
    // ANTI-ALIASING setting, for direct before/after comparison without restarting.
    float taaEnabled;
    // How far this frame's picture is shifted, in rendered pixels.
    vec2 jitter;
} pc;

// Measured against a 256-sample reference, still and in a pan. A still view
// can average for longer; a moving one must rely more on the newest samples,
// and on the closest of them, or repeated resampling blurs it.
const float kStillBlend = 0.10, kMovingBlend = 0.25;
const float kStillFalloff = 2.29, kMovingFalloff = 3.2;

// Blending happens in YCoCg on compressed brightness: a single bright glint
// cannot outweigh its neighbours and flicker, and the limits fit more tightly.
vec3 compress(vec3 c) {
    c /= 1.0 + max(c.r, max(c.g, c.b));
    return vec3(0.25 * (c.r + c.b) + 0.5 * c.g, 0.5 * (c.r - c.b), 0.5 * c.g - 0.25 * (c.r + c.b));
}

vec3 expand(vec3 c) {
    float t = c.x - c.z;
    c = max(vec3(t + c.y, c.x + c.z, t - c.y), vec3(0.0));
    return c / max(1.0 - max(c.r, max(c.g, c.b)), 1e-3);
}

// Catmull-Rom without the four corners, in five bilinear reads. Plain bilinear
// loses a little detail every frame while the view moves.
vec3 sharpHistory(vec2 uv) {
    vec2 size = vec2(textureSize(historyColor, 0));
    vec2 centre = floor(uv * size - 0.5) + 0.5, f = uv * size - centre;
    vec2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f)), w3 = f * f * (-0.5 + 0.5 * f);
    vec2 w2 = f * (0.5 + f * (2.0 - 1.5 * f)), w12 = 1.0 - w0 - w3;
    vec2 before = (centre - 1.0) / size, after = (centre + 2.0) / size, middle = (centre + w2 / w12) / size;
    float up = w12.x * w0.y, left = w0.x * w12.y, mid = w12.x * w12.y, right = w3.x * w12.y, down = w12.x * w3.y;
    vec3 sum = texture(historyColor, vec2(middle.x, before.y)).rgb * up +
               texture(historyColor, vec2(before.x, middle.y)).rgb * left +
               texture(historyColor, middle).rgb * mid +
               texture(historyColor, vec2(after.x, middle.y)).rgb * right +
               texture(historyColor, vec2(middle.x, after.y)).rgb * down;
    return max(sum / (up + left + mid + right + down), vec3(0.0));
}

void main() {
    if (pc.taaEnabled < 0.5) {
        outColor = vec4(texture(currentColor, fragUV).rgb, 1.0);
        return;
    }

    // Where this output pixel's centre landed in the shifted frame.
    vec2 size = vec2(textureSize(currentColor, 0));
    ivec2 last = ivec2(size) - 1;
    vec2 at = fragUV * size + pc.jitter;
    ivec2 centre = ivec2(floor(at));
    vec2 velocity = texelFetch(velocityBuffer, clamp(centre, ivec2(0), last), 0).rg;
    float moving = clamp(length(velocity * size), 0.0, 1.0);
    float falloff = mix(kStillFalloff, kMovingFalloff, moving);

    vec3 sum = vec3(0.0), mean = vec3(0.0), square = vec3(0.0), low = vec3(1e9), high = vec3(-1e9);
    float weights = 0.0, nearest = 0.0;
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x) {
            ivec2 texel = clamp(centre + ivec2(x, y), ivec2(0), last);
            vec3 color = compress(texelFetch(currentColor, texel, 0).rgb);
            vec2 offset = vec2(centre + ivec2(x, y)) + 0.5 - at;
            float weight = exp(-falloff * dot(offset, offset));
            sum += color * weight;
            weights += weight;
            nearest = max(nearest, weight);
            mean += color / 9.0;
            square += color * color / 9.0;
            low = min(low, color);
            high = max(high, color);
            // The fastest neighbour's motion, so the soft edge of a moving
            // object travels with it instead of staying with the background.
            if (x * y == 0) {
                vec2 other = texelFetch(velocityBuffer, texel, 0).rg;
                if (dot(other, other) > dot(velocity, velocity)) velocity = other;
            }
        }
    vec3 current = sum / weights;

    vec2 previous = fragUV - velocity;
    if (pc.historyValid < 0.5 || any(lessThan(previous, vec2(0.0))) || any(greaterThan(previous, vec2(1.0)))) {
        outColor = vec4(expand(current), 1.0);
        return;
    }

    vec3 history = compress(sharpHistory(previous));
    vec3 spread = sqrt(max(square - mean * mean, vec3(0.0)));
    low = max(low, mean - spread);
    high = min(high, mean + spread);
    vec3 limited = clamp(history, low, high);
    // History far outside the limits belongs to something else, such as the
    // ground a tank has just uncovered: let the new frame take over quickly.
    float outside = length((history - limited) / max(high - low, vec3(0.02)));
    // A sample far from the pixel's centre says less about it.
    float blend = mix(kStillBlend, kMovingBlend, moving) * nearest;
    blend = mix(blend, 0.5, min(outside * 0.5, 1.0));
    outColor = vec4(expand(mix(limited, current, blend)), 1.0);
}

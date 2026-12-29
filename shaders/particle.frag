#version 450
#extension GL_GOOGLE_include_directive : require

#include "frame.glsl"

layout(set = 1, binding = 1) uniform sampler2D sceneDepth;

layout(location = 0) in vec2 fragPoint;
layout(location = 1) flat in vec4 fragColourOpacity;
layout(location = 2) flat in vec4 fragAgeSeedGlowLook;
layout(location = 3) flat in vec3 fragSunDirection;
layout(location = 4) flat in vec3 fragSun;
layout(location = 5) flat in vec3 fragSky;
layout(location = 6) flat in vec4 fragHazeSoftness;
layout(location = 7) flat in float fragHaze;

layout(location = 0) out vec4 outColor; // premultiplied, so fire can add light

float hash(vec2 p) {
    vec3 q = fract(vec3(p.xyx) * 0.1031);
    q += dot(q, q.yzx + 33.33);
    return fract((q.x + q.y) * q.z);
}
float noise(vec2 p) {
    vec2 cell = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(hash(cell), hash(cell + vec2(1, 0)), f.x),
               mix(hash(cell + vec2(0, 1)), hash(cell + vec2(1, 1)), f.x), f.y);
}
float billow(vec2 p) {
    float sum = 0.0, weight = 0.55;
    for (int i = 0; i < 3; ++i) {
        sum += noise(p) * weight;
        p = mat2(1.6, 1.2, -1.2, 1.6) * p + 7.3;
        weight *= 0.5;
    }
    return sum / 0.9625;
}
// From dull red through orange to yellow-white, well above 1 so it glows.
vec3 fire(float heat) {
    return vec3(5.0, 1.25, 0.16) * smoothstep(0.0, 0.55, heat) * (0.25 + heat) + vec3(2.5, 3.2, 1.7) * smoothstep(0.55, 1.2, heat);
}

void main() {
    const float age = fragAgeSeedGlowLook.x, seed = fragAgeSeedGlowLook.y, glow = fragAgeSeedGlowLook.z;
    const int look = int(fragAgeSeedGlowLook.w + 0.5);
    const float r = length(fragPoint);
    if (r >= 1.0) discard;

    // Fade where it meets what is behind it, and before it fills the camera.
    const float stored = texelFetch(sceneDepth, ivec2(gl_FragCoord.xy), 0).r;
    const float behind = frame.proj[3][2] / (stored + frame.proj[2][2]);
    const float here = 1.0 / gl_FragCoord.w;
    float soft = clamp((behind - here) / fragHazeSoftness.w, 0.0, 1.0) * smoothstep(0.4, 2.2, here);
    if (soft * fragColourOpacity.a < 0.004) discard;

    if (look == 2) {
        outColor = vec4(fire(glow) * 1.6 * (1.0 - r * r) * soft * fragColourOpacity.a, 0.0);
        return;
    }
    if (look == 3) {
        outColor = vec4(fragColourOpacity.rgb * pow(1.0 - r, 2.0) * soft * fragColourOpacity.a, 0.0);
        return;
    }
    const vec2 at = fragPoint * (look == 1 ? 4.5 : 1.5) + vec2(seed * 3.7, seed * 1.9 - age * 0.8);
    const float cloud = billow(at);
    // Ragged from the start, and eaten away from its thin parts as it ages.
    const float body = (1.0 - r) * 1.5 + (cloud - 0.5) * (look == 1 ? 3.4 : 1.7);
    const float worn = look == 1 ? 0.5 + 0.6 * age : 0.08 + 0.42 * age;
    float alpha = smoothstep(worn, worn + (look == 1 ? 0.8 : 0.62), body) * smoothstep(1.0, 0.8, r);
    alpha *= fragColourOpacity.a * soft;
    if (alpha < 0.003) discard;

    // Rounded, with lumps: thinner towards the sun means more light gets in.
    const vec3 normal = vec3(fragPoint, sqrt(1.0 - r * r));
    const float lumps = (noise(at) - noise(at + fragSunDirection.xy * 0.35)) * 0.6 + (cloud - 0.5) * 0.3;
    float lit = clamp(0.42 + 0.42 * dot(normal, fragSunDirection) + lumps * 1.5, 0.05, 1.0);
    lit += pow(clamp(-fragSunDirection.z, 0.0, 1.0), 4.0) * (1.0 - alpha) * 0.5; // the sun behind it
    vec3 color = fragColourOpacity.rgb * (fragSun * lit * 0.62 + fragSky * (0.7 + 0.3 * cloud));
    // Flames show through the gaps in the soot around them.
    color += fire(clamp(glow * 1.25 - (1.0 - cloud) * 0.7 * smoothstep(1.3, 0.5, glow) - r * 0.25, 0.0, 1.3)) * step(0.02, glow);
    color = mix(color, fragHazeSoftness.rgb, fragHaze);
    outColor = vec4(color * alpha, alpha);
}

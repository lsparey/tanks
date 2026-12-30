#version 450
#extension GL_GOOGLE_include_directive : require

// Drawn over the finished picture, because smoothing one frame into the next would take
// such short-lived streaks out again. So it does its own share of what tonemap.frag does.
#include "frame.glsl"

layout(set = 1, binding = 1) uniform sampler2D sceneDepth;

layout(location = 0) in vec2 fragPoint;
layout(location = 1) flat in vec4 fragColourOpacity;
layout(location = 0) out vec4 outColor;  // premultiplied

void main() {
    // The scene may have been drawn smaller than the finished picture.
    const ivec2 size = textureSize(sceneDepth, 0);
    const ivec2 at = min(ivec2(gl_FragCoord.xy * float(size.y) / frame.rayBudget.w), size - 1);
    const float stored = texelFetch(sceneDepth, at, 0).r;
    const float behind = frame.proj[3][2] / (stored + frame.proj[2][2]);
    const float alpha = step(1.0 / gl_FragCoord.w, behind) * fragColourOpacity.a * (1.0 - fragPoint.x * fragPoint.x) * (1.0 - fragPoint.y * fragPoint.y);
    const vec3 x = fragColourOpacity.rgb;
    outColor = vec4(clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0) * alpha, alpha);
}

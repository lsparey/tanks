#version 450
#extension GL_GOOGLE_include_directive : require

// Falling rain: one thin quad for each drop, as long as it falls while a shutter is open.
// Nothing is stored. A drop's place comes from its number and the time, wrapped into a box
// that goes with the camera, so it falls through the world and never runs out.
#include "frame.glsl"
#include "hash.glsl"

layout(set = 0, binding = 3) uniform sampler2DArray treeShadowMap;

layout(location = 0) out vec2 fragPoint;
layout(location = 1) flat out vec4 fragColourOpacity;

// Rain is lit from almost straight above (see Weather), so the trees' shadow is also where
// they keep it off.
bool sheltered(vec3 at) {
    if (frame.windTime.z < 0.5) return false;
    for (int cascade = 0; cascade < 3; ++cascade) {
        vec3 clip = (frame.treeShadowMatrices[cascade] * vec4(at, 1)).xyz;
        if (max(abs(clip.x), abs(clip.y)) > 0.94 || clip.z <= 0.0 || clip.z >= 1.0) continue;
        return clip.z - 0.004 > textureLod(treeShadowMap, vec3(clip.xy * 0.5 + 0.5, cascade), 0).r;
    }
    return false;
}

void main() {
    gl_Position = vec4(0, 0, -1, 1);  // off the screen, unless it is drawn
    fragPoint = vec2(0);
    fragColourOpacity = vec4(0);

    const int drop = gl_InstanceIndex, layer = drop % 3;
    const vec3 half_ = vec3[](vec3(6, 6, 6), vec3(13, 10, 13), vec3(32, 20, 32))[layer];
    const vec4 random = vec4(hash21(ivec2(drop, 1)), hash21(ivec2(drop, 2)), hash21(ivec2(drop, 3)), hash21(ivec2(drop, 4)));
    const vec3 velocity = vec3(1.5, -8.6, 1.1) * mix(0.85, 1.15, random.w);
    const vec3 ahead = -vec3(frame.view[0][2], frame.view[1][2], frame.view[2][2]);
    const vec3 middle = frame.cameraPos.xyz + ahead * half_ * 0.75;
    const vec3 low = middle - half_, size = 2.0 * half_;
    const vec3 centre = low + mod(random.xyz * size + velocity * frame.windTime.x - low, size);

    const vec3 toCamera = frame.cameraPos.xyz - centre;
    const float away = length(toCamera);
    if (dot(-toCamera, ahead) < 0.3) return;
    // Thin out towards the sides of the box, so that its edge never shows.
    const vec3 side = abs(centre - middle) / half_;
    float opacity = (1.0 - smoothstep(0.6, 1.0, max(side.x, max(side.y, side.z)))) * smoothstep(1.0, 3.5, away);
    if (opacity <= 0.0 || sheltered(centre)) return;

    // Never thinner than a pixel: fainter instead.
    const float pixel = 2.0 * away / (frame.proj[1][1] * frame.rayBudget.w);
    const float wide = 0.0024, drawn = max(wide, 0.65 * pixel);
    opacity *= 0.50 * pow(wide / drawn, 0.8) * mix(0.6, 1.0, random.w) * frame.rayBudget.z;

    const vec3 along = normalize(velocity);
    vec3 across = cross(along, toCamera / away);
    const float seen = length(across);  // looking along its fall, it is only a dot
    across = seen > 0.01 ? across / seen : vec3(1, 0, 0);
    const vec2 corners[6] = vec2[](vec2(-1), vec2(1, -1), vec2(1), vec2(-1), vec2(1), vec2(-1, 1));
    fragPoint = corners[gl_VertexIndex];
    const vec3 world = centre + across * fragPoint.x * drawn + along * fragPoint.y * 0.11 * mix(0.8, 1.2, random.w);
    gl_Position = frame.proj * frame.view * vec4(world, 1);

    // A drop shows the sky behind and above it, turned upside down.
    vec3 light = mix(frame.skyHorizon.rgb, frame.cloudColor.rgb, 0.45) * 1.05;
    for (int i = 0; i < MAX_DYNAMIC_LIGHTS; ++i) {
        const float radius = frame.dynamicLightPosRadius[i].w;
        if (radius <= 0.0) continue;
        const float close = max(0.0, 1.0 - distance(frame.dynamicLightPosRadius[i].xyz, centre) / radius);
        light += frame.dynamicLightColorIntensity[i].rgb * frame.dynamicLightColorIntensity[i].w * close * close * 0.12;
    }
    fragColourOpacity = vec4(light, opacity);
}

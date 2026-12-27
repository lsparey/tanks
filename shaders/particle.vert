#version 450
#extension GL_GOOGLE_include_directive : require

// One quad per particle (WeaponEffects::Particle), turned to face the camera.
#include "frame.glsl"

layout(set = 0, binding = 3) uniform sampler2DArray treeShadowMap;
struct Particle {
    vec4 positionSize;
    vec4 stretch;        // world-space half length added along the way it is moving
    vec4 colourOpacity;
    vec4 ageSeedGlowLook;
};
layout(std430, set = 1, binding = 0) readonly buffer Particles { Particle particles[]; };

layout(location = 0) out vec2 fragPoint;
layout(location = 1) flat out vec4 fragColourOpacity;
layout(location = 2) flat out vec4 fragAgeSeedGlowLook;
layout(location = 3) flat out vec3 fragSunDirection; // in the quad's own axes
layout(location = 4) flat out vec3 fragSun;
layout(location = 5) flat out vec3 fragSky;          // light with no direction
layout(location = 6) flat out vec4 fragHazeSoftness; // xyz: haze over it, w: metres to fade over
layout(location = 7) flat out float fragHaze;

// How much of the particle the sun reaches. It is lit as one, so five looks at the
// shadow map are enough.
float sunlight(vec3 centre, float size, vec3 right, vec3 up) {
    if (frame.windTime.z < 0.5 || frame.treeShadowParams.x < 0.5) return 1.0;
    for (int cascade = 0; cascade < 3; ++cascade) {
        vec3 clip = (frame.treeShadowMatrices[cascade] * vec4(centre, 1)).xyz;
        if (max(abs(clip.x), abs(clip.y)) > 0.94 || clip.z <= 0.0 || clip.z >= 1.0) continue;
        float lit = 0.0;
        for (int i = 0; i < 5; ++i) {
            vec2 offset = i == 0 ? vec2(0) : vec2(i < 3 ? 1 : -1, i % 2 == 0 ? 1 : -1) * 0.5 * size;
            vec3 at = (frame.treeShadowMatrices[cascade] * vec4(centre + right * offset.x + up * offset.y, 1)).xyz;
            lit += step(at.z - 0.004, textureLod(treeShadowMap, vec3(at.xy * 0.5 + 0.5, cascade), 0).r);
        }
        return lit / 5.0;
    }
    return 1.0;
}

void main() {
    const vec2 corners[6] = vec2[](vec2(-1), vec2(1, -1), vec2(1), vec2(-1), vec2(1), vec2(-1, 1));
    const Particle particle = particles[gl_InstanceIndex];
    const vec3 centre = particle.positionSize.xyz;
    const float size = particle.positionSize.w, seed = particle.ageSeedGlowLook.y;
    const vec3 toCamera = normalize(frame.cameraPos.xyz - centre);
    vec3 right = vec3(frame.view[0][0], frame.view[1][0], frame.view[2][0]);
    vec3 up = vec3(frame.view[0][1], frame.view[1][1], frame.view[2][1]);
    float extra = length(particle.stretch.xyz);
    if (extra > 0.01) {
        // Seen end on, a drawn-out particle is only as long as it is wide.
        const vec3 along = particle.stretch.xyz / extra;
        const vec3 across = cross(along, toCamera);
        extra *= length(across);
        if (extra > 0.002) { right = normalize(across); up = cross(toCamera, right); }
    } else {
        const float turn = seed + particle.ageSeedGlowLook.x * (fract(seed) - 0.5) * 1.6;
        const vec3 turned = right * cos(turn) + up * sin(turn);
        up = up * cos(turn) - right * sin(turn);
        right = turned;
    }
    const vec2 point = corners[gl_VertexIndex];
    const vec3 world = centre + right * point.x * size + up * point.y * (size + extra);
    gl_Position = frame.proj * frame.view * vec4(world, 1);

    fragPoint = point;
    fragColourOpacity = particle.colourOpacity;
    fragAgeSeedGlowLook = particle.ageSeedGlowLook;
    const vec3 toSun = normalize(-frame.lightDir.xyz);
    fragSunDirection = vec3(dot(toSun, right), dot(toSun, up), dot(toSun, toCamera));
    fragSun = frame.sunColor.rgb * frame.sunColor.w * sunlight(centre, size, right, up);
    fragSky = frame.ambientColor.rgb * frame.ambientColor.w * 1.25;
    for (int i = 0; i < MAX_DYNAMIC_LIGHTS; ++i) {
        const float radius = frame.dynamicLightPosRadius[i].w;
        if (radius <= 0.0) continue;
        const float near = max(0.0, 1.0 - distance(frame.dynamicLightPosRadius[i].xyz, centre) / radius);
        fragSky += frame.dynamicLightColorIntensity[i].rgb * frame.dynamicLightColorIntensity[i].w * near * near * 0.12;
    }
    fragHaze = 1.0 - exp(-max(distance(frame.cameraPos.xyz, centre) - frame.atmosphere.x, 0.0) * frame.atmosphere.y);
    fragHazeSoftness = vec4(frame.skyHorizon.rgb, clamp(size * 0.7, 0.04, 1.2));
}

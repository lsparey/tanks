#version 450
#extension GL_GOOGLE_include_directive : require
#include "frame.glsl"
#include "tree_wind.glsl"

// Leaves again, from positions alone. basic.vert draws the same leaves with
// an equal-depth test, so gl_Position here must match its result exactly:
// keep both expressions the same, and invariant.
layout(location = 0) in vec3 inPosition;
// Must match src/render/RasterInstance.h and basic.vert.
struct RasterInstance {
    mat4 model;
    mat4 previousModel;
    vec4 wind;
    vec4 previousWind;
    vec4 foliageFade;
};
layout(std430, set = 0, binding = 1) readonly buffer InstanceTransforms {
    RasterInstance instances[];
} instanceData;

invariant gl_Position;

void main() {
    mat4 model = instanceData.instances[gl_InstanceIndex].model;
    vec4 wind = instanceData.instances[gl_InstanceIndex].wind;
    vec3 position = bendTreePosition(inPosition, wind.xyz);
    position += leafFlutter(inPosition, frame.windTime.x, wind.w);
    vec4 renderPos = model * vec4(position, 1.0);
    gl_Position = frame.proj * frame.view * renderPos;
}

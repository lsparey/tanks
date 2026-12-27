#version 450

layout(location = 0) in vec2 inPosition;
layout(location = 1) in vec4 inColor;

layout(location = 0) out vec4 fragColor;

void main() {
    gl_Position = vec4(inPosition, 0.0, 1.0);
    // Colours are chosen as they should look; the screen is written in linear light.
    vec3 linear = mix(pow((inColor.rgb + 0.055) / 1.055, vec3(2.4)), inColor.rgb / 12.92, lessThan(inColor.rgb, vec3(0.04045)));
    fragColor = vec4(linear, inColor.a);
}

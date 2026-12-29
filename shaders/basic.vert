#version 450
#extension GL_GOOGLE_include_directive : require

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec3 inColor;
layout(location = 3) in vec2 inUV;

#include "frame.glsl"
#include "tree_wind.glsl"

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

layout(push_constant) uniform PushConstants {
    mat4 model;
    float unlit;
    float specularStrength;
    float heightBlend;
    float opacity;
    float reflectivity;
    float waveStrength;
    float bumpStrength;
    float isDynamicObject;
    float materialType;
    float isInstanced;
    vec4 tankSurface;
} pc;

layout(location = 0) out vec3 fragNormal;
layout(location = 1) out vec3 fragColor;
layout(location = 2) out vec2 fragUV;
layout(location = 3) out vec3 fragWorldPos;
// The model matrix's own local +X axis in world space -- constant across a
// single (rigid, non-skinned) draw instance, so every vertex just carries
// the same value out. Lets basic.frag reconstruct a true per-instance
// tangent for decal bump mapping (see PushConstants::bumpStrength) without
// needing a dedicated tangent vertex attribute.
layout(location = 4) out vec3 fragTangent;
layout(location = 5) out vec3 fragModelPos;

layout(location = 6) out vec3 fragPrevWorldPos;
layout(location = 7) out vec3 fragRayWorldPos;
layout(location = 8) out vec3 fragRayNormal;

layout(location = 9) flat out vec4 fragFoliageFade;

// foliage_depth.vert must reach exactly the same leaf positions.
invariant gl_Position;

void main() {
    mat4 model = pc.isInstanced > 0.5 ? instanceData.instances[gl_InstanceIndex].model : pc.model;
    // Previous-frame model matrix for the motion-vector buffer (see
    // basic.frag). Instanced draws carry their own previousModel (static
    // placements pass the same matrix for both). Each tank's non-instanced
    // hull/turret/barrel parts select one of FrameUBO's snapshotted
    // matrices via isDynamicObject, which Application encodes as
    // 1/2/3 = hull/turret/barrel for tank index 0 (the player) and 4/5/6
    // for tank index 1 (the opponent, see Tank::DrawPart::poseGroup and
    // Application's drawTankParts) -- materialType alone can't tell them
    // apart, since e.g. materialType 6 (Tracks) covers both a hull-attached
    // and a turret-attached mesh. A destroyed tank (genuinely stationary
    // again) goes back to isDynamicObject 0. Everything else non-instanced
    // is static, so its previousModel is just its own (unchanging) model.
    mat4 previousModel;
    if (pc.isInstanced > 0.5) {
        previousModel = instanceData.instances[gl_InstanceIndex].previousModel;
    } else if (pc.isDynamicObject > 0.5 && pc.isDynamicObject < 1.5) {
        previousModel = frame.prevTankHullModel[0];
    } else if (pc.isDynamicObject > 1.5 && pc.isDynamicObject < 2.5) {
        previousModel = frame.prevTankTurretModel[0];
    } else if (pc.isDynamicObject > 2.5 && pc.isDynamicObject < 3.5) {
        previousModel = frame.prevTankBarrelModel[0];
    } else if (pc.isDynamicObject > 3.5 && pc.isDynamicObject < 4.5) {
        previousModel = frame.prevTankHullModel[1];
    } else if (pc.isDynamicObject > 4.5 && pc.isDynamicObject < 5.5) {
        previousModel = frame.prevTankTurretModel[1];
    } else if (pc.isDynamicObject > 5.5) {
        previousModel = frame.prevTankBarrelModel[1];
    } else {
        previousModel = pc.model;
    }
    vec4 worldPos = model * vec4(inPosition, 1.0);
    vec4 renderPos = worldPos;
    vec4 previousPos = previousModel * vec4(inPosition, 1.0);
    vec3 renderNormal = inNormal;
    bool foliage = pc.materialType > 1.5 && pc.materialType < 2.5;
    bool bark = pc.materialType > 9.5 && pc.materialType < 10.5;
    fragFoliageFade = pc.isInstanced > .5 ? instanceData.instances[gl_InstanceIndex].foliageFade : vec4(0);
    if ((foliage || bark) && pc.isInstanced > .5) {
        // Quadratic bending anchors both root position and root slope.
        // The lower trunk stays stiff; displacement grows smoothly toward
        // the crown instead of saturating into a sideways translation.
        float height = max(inPosition.y, 0.0);
        vec4 wind = instanceData.instances[gl_InstanceIndex].wind;
        vec4 previousWind = instanceData.instances[gl_InstanceIndex].previousWind;
        vec3 bend = wind.xyz;
        vec3 position = bendTreePosition(inPosition, bend);
        vec3 previousPosition = bendTreePosition(inPosition, previousWind.xyz);
        position += leafFlutter(inPosition, frame.windTime.x, wind.w);
        previousPosition += leafFlutter(inPosition, frame.windTime.y, previousWind.w);
        renderPos = model * vec4(position, 1.0);
        previousPos = previousModel * vec4(previousPosition, 1.0);
        // Inverse transpose of the bend Jacobian, before the rigid model
        // transform. This keeps illumination attached to the bent surface.
        renderNormal.y -= 2.0 * height * dot(bend, inNormal);
    }
    if (pc.materialType > 10.5) {
        // A collected power-up turns and travels: tankSurface is how far it moved
        // since the last frame, and the angle it turned.
        float c = cos(pc.tankSurface.w), s = sin(pc.tankSurface.w);
        vec3 arm = worldPos.xyz - model[3].xyz;
        previousPos.xyz = model[3].xyz - pc.tankSurface.xyz + vec3(c * arm.x - s * arm.z, arm.y, s * arm.x + c * arm.z);
    }
    gl_Position = frame.proj * frame.view * renderPos;
    if (pc.materialType > 3.5 && pc.materialType < 4.5)
        gl_Position.z = gl_Position.w * 0.99999;

    fragNormal = mat3(model) * renderNormal;
    fragColor = inColor;
    fragUV = inUV;
    fragWorldPos = renderPos.xyz;
    fragPrevWorldPos = previousPos.xyz;
    // Ray queries still use the static acceleration geometry. Keep these
    // separate from the displaced lighting and temporal-history positions.
    fragRayWorldPos = worldPos.xyz;
    fragRayNormal = mat3(model) * inNormal;
    fragModelPos = inPosition;
    if (pc.isInstanced > 0.5 && pc.materialType > 4.5 && pc.materialType < 7.5)
        fragModelPos = vec3(pc.model * worldPos);
    // Bending depends only on local height, so the local X derivative
    // (used as the tangent for decals) is unchanged.
    fragTangent = mat3(model) * vec3(1.0, 0.0, 0.0);
}

#include "Tank.h"

#include "TrackSlip.h"
#include <limits>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <stdexcept>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <glm/gtc/matrix_transform.hpp>

#include "../io/ModelLoader.h"
#include "Gamepad.h"
#include "InputManager.h"
#include "Terrain.h"
#include "TankSurface.h"

namespace {

constexpr float kFixedMovementStep = 1.0f / 120.0f;
constexpr float kMaxFrameDelta = 0.1f;
constexpr float kForwardTopSpeed = 7.5f;
constexpr float kReverseTopSpeed = 4.5f;
constexpr float kEngineAcceleration = 7.5f;
constexpr float kBrakingAcceleration = 11.0f;
constexpr float kRollingResistance = 0.9f;
constexpr float kLongitudinalDrag = 0.055f;
constexpr float kLateralGrip = 9.0f;
constexpr float kAngularAcceleration = 5.5f;
constexpr float kAngularDrag = 3.5f;
constexpr float kPivotYawRate = 1.35f;
constexpr float kMovingYawRate = 0.82f;
constexpr float kSlopeGravityScale = 0.72f;
constexpr float kGravity = 9.81f;
constexpr float kStaticHoldSpeed = 0.22f;
constexpr float kStaticHoldMinimumNormalY = 0.9659258f;  // cos(15 degrees)
constexpr float kMaximumGroundSpeed = 11.0f;
constexpr float kMinimumClimbNormalY = 0.7880108f;  // cos(38 degrees)
constexpr float kHullCollisionRadiusScale = 0.5f;
constexpr float kHullCollisionMargin = 0.06f;
constexpr float kSuspensionContactInset = 0.42f;
constexpr float kSuspensionHeightFrequency = 5.0f;
constexpr float kSuspensionAngleFrequency = 4.0f;
constexpr float kSuspensionDampingRatio = 0.82f;
constexpr float kAccelerationPitchScale = 0.006f;
constexpr float kAccelerationRollScale = 0.006f;
constexpr float kMaximumDynamicPitch = 0.0610865f;  // 3.5 degrees
constexpr float kMaximumDynamicRoll = 0.0523599f;   // 3 degrees
constexpr float kTrackCenterOffsetScale = 0.39f;
constexpr float kGroundFeedbackResponse = 10.0f;
constexpr float kBarrelRecoilKickDistance = 0.28f;
constexpr float kMaximumBarrelRecoilDistance = 0.42f;
constexpr float kBarrelRecoilFrequency = 3.2f;
constexpr float kBarrelRecoilDampingRatio = 0.72f;
constexpr float kHullRecoilImpulseSpeed = 0.24f;
// Wading (see the wadeDepth parameter of update()): water resistance ramps
// linearly with depth until the fording limit -- a fraction of hull height,
// roughly the top of the tracks -- past which going deeper adds nothing (the
// hull is already pushing its full frontal area of water). Drag is quadratic
// in speed like kLongitudinalDrag but far stronger, and the engine loses
// power churning flooded tracks; together they settle a full-wade top speed
// around 2 units/s instead of 7.5, while still letting the tank crawl out.
constexpr float kMaxFordingDepthScale = 0.45f;  // of hull height
constexpr float kWaterDrag = 0.55f;
constexpr float kWaterEnginePowerLoss = 0.6f;   // fraction lost at full wade
constexpr float kWaterAngularDrag = 2.5f;       // extra yaw damping at full wade

float moveTowards(float value, float target, float maxDelta) {
    if (value < target) return std::min(value + maxDelta, target);
    return std::max(value - maxDelta, target);
}

void springTowards(float& value, float& velocity, float target, float frequency,
                   float dampingRatio, float deltaTime) {
    constexpr float kTwoPi = 6.2831853f;
    float angularFrequency = kTwoPi * frequency;
    float acceleration = angularFrequency * angularFrequency * (target - value) -
                         2.0f * dampingRatio * angularFrequency * velocity;
    velocity += acceleration * deltaTime;
    value += velocity * deltaTime;
}

bool containsCaseInsensitive(const std::string& haystack, const char* needle) {
    std::string lower = haystack;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                    [](unsigned char c) { return std::tolower(c); });
    return lower.find(needle) != std::string::npos;
}

}  // namespace

Tank::Tank(VulkanContext& ctx, CommandContext& commands, const std::string& modelPath, bool animateTracks) {
    load(ctx, commands, modelPath, animateTracks);
}

void Tank::load(VulkanContext& ctx, CommandContext& commands, const std::string& path, bool animateTracks) {
    ModelLoader::Result result = ModelLoader::load(path);

    // Imported material tints are replaced below with feature-edge distances.
    // The tank shader applies a uniform 0.95 tint to its material texture,
    // leaving these vertex channels available for geometric wear masks.

    // This old MilkShape export's UV unwrap is unusable for a tiled material
    // texture: most materials (Base/Detail/Tracks, i.e. everything that
    // becomes the hull below) leave every vertex at ModelLoader's (0,0)
    // fallback, sampling one flat texel instead of the intended camo/metal
    // pattern; the turret's own unwrap technically has real coordinates but
    // is a pinched/fan-shaped projection that reads as visibly distorted
    // (lines converging to a point) rather than a clean tiling. Discard the
    // model's UVs entirely and substitute one consistent projection for
    // every vertex: pick whichever local axis its normal points closest to
    // and project the other two position components onto it, a cheap
    // triplanar-style approximation -- good enough for a tileable material
    // texture with no sharp/aligned features to keep consistent across a
    // seam, and undistorted since it's a straight orthogonal projection
    // rather than the original's fan unwrap.
    constexpr float kSyntheticUVScale = 0.4f;
    for (auto& part : result.parts) {
        for (auto& vertex : part.vertices) {
            glm::vec3 n = glm::abs(vertex.normal);
            if (n.x >= n.y && n.x >= n.z) {
                vertex.uv = glm::vec2(vertex.position.y, vertex.position.z) * kSyntheticUVScale;
            } else if (n.y >= n.x && n.y >= n.z) {
                vertex.uv = glm::vec2(vertex.position.x, vertex.position.z) * kSyntheticUVScale;
            } else {
                vertex.uv = glm::vec2(vertex.position.x, vertex.position.y) * kSyntheticUVScale;
            }
        }
    }

    std::vector<Vertex> hullVertices;
    std::vector<uint32_t> hullIndices;
    std::vector<Vertex> collisionVertices;
    // OBJ/editor exports may split a material into many named objects.
    // Dark turret fittings need one extra rigid draw to keep optics/grilles
    // off the camouflage material while following turret traversal.
    ModelLoader::Part turretGroup, barrelGroup, trackGroup, turretDetailGroup;
    if (animateTracks) runningGear_ = RunningGear::extract(result);
    constexpr float kTrackSlack = 0.035f;
    runningGear_.phases.slack = kTrackSlack;

    for (auto& part : result.parts) {
        ModelLoader::Part* group = nullptr;
        if (containsCaseInsensitive(part.materialName, "turretdark")) {
            group = &turretDetailGroup;
        } else if (containsCaseInsensitive(part.materialName, "turret")) {
            group = &turretGroup;
        } else if (containsCaseInsensitive(part.materialName, "barrel")) {
            group = &barrelGroup;
        } else if (containsCaseInsensitive(part.materialName, "track")) {
            group = &trackGroup;
        }
        if (!group && !containsCaseInsensitive(part.materialName, "hullfittings"))
            collisionVertices.insert(collisionVertices.end(), part.vertices.begin(), part.vertices.end());
        if (runningGear_.movingNames.contains(part.meshName)) continue;
        auto& vertices = group ? group->vertices : hullVertices;
        auto& indices = group ? group->indices : hullIndices;
        uint32_t base = static_cast<uint32_t>(vertices.size());
        vertices.insert(vertices.end(), part.vertices.begin(), part.vertices.end());
        for (uint32_t idx : part.indices) indices.push_back(base + idx);
    }
    float modelMinY = std::numeric_limits<float>::infinity(), modelMaxY = -modelMinY;
    for (const auto& part : result.parts) for (const auto& vertex : part.vertices) {
        modelMinY = std::min(modelMinY, vertex.position.y);
        modelMaxY = std::max(modelMaxY, vertex.position.y);
    }
    height_ = modelMaxY - modelMinY;
    auto* turretPart = turretGroup.indices.empty() ? nullptr : &turretGroup;
    auto* barrelPart = barrelGroup.indices.empty() ? nullptr : &barrelGroup;
    auto* trackPart = trackGroup.indices.empty() ? nullptr : &trackGroup;
    auto* turretDetailPart = turretDetailGroup.indices.empty() ? nullptr : &turretDetailGroup;

    // Local-space X extent of the hull, i.e. the tank's actual outer width
    // (left track's outer edge to the right track's outer edge) -- used by
    // Application to size TrackMark decals so they line up with the real
    // hull instead of a guessed constant. Local X is what basis(right_, ...)
    // maps to world "right" in hullWorldMatrix, same reasoning muzzleLocal_
    // above relies on for the barrel's local Z axis.
    // Decorative drums/lamps must not stretch the gameplay hull capsule.
    float minX = collisionVertices.empty() ? 0.0f : collisionVertices[0].position.x;
    float maxX = minX;
    float minZ = collisionVertices.empty() ? 0.0f : collisionVertices[0].position.z;
    float maxZ = minZ;
    for (const auto& v : collisionVertices) {
        minX = std::min(minX, v.position.x);
        maxX = std::max(maxX, v.position.x);
        minZ = std::min(minZ, v.position.z);
        maxZ = std::max(maxZ, v.position.z);
    }
    hullWidth_ = maxX - minX;
    hullLength_ = maxZ - minZ;

    float minY = collisionVertices.empty() ? 0.0f : collisionVertices.front().position.y;
    float maxY = minY;
    for (const auto& v : collisionVertices) {
        minY = std::min(minY, v.position.y);
        maxY = std::max(maxY, v.position.y);
    }
    surfaceBounds_.x = minY;
    surfaceBounds_.y = 1.0f / std::max(maxY - minY, 0.001f);
    TankSurface::bakeEdgeDistances(hullVertices, hullIndices);
    for (auto* part : {turretPart, trackPart, turretDetailPart})
        if (part) TankSurface::bakeEdgeDistances(part->vertices, part->indices);

    hullMesh_ = std::make_unique<Mesh>(ctx, commands, hullVertices, hullIndices);
    hullBLAS_ = std::make_unique<AccelerationStructure>(AccelerationStructure::buildBLAS(ctx, commands, *hullMesh_));
    if (turretPart) {
        turretMesh_ = std::make_unique<Mesh>(ctx, commands, turretPart->vertices, turretPart->indices);
        turretBLAS_ =
            std::make_unique<AccelerationStructure>(AccelerationStructure::buildBLAS(ctx, commands, *turretMesh_));
    }
    if (barrelPart) {
        glm::vec3 barrelMinimum = barrelPart->vertices.front().position;
        glm::vec3 barrelMaximum = barrelMinimum;
        for (const auto& v : barrelPart->vertices) {
            barrelMinimum = glm::min(barrelMinimum, v.position);
            barrelMaximum = glm::max(barrelMaximum, v.position);
        }

        // This model's barrel is authored along local +Z and begins at a
        // flat breech cross-section inside the turret. Its AABB center in
        // X/Y plus the minimum Z therefore gives a robust trunnion without
        // hardcoding a coordinate from this particular asset export.
        barrelPivotLocal_ = glm::vec3(0.5f * (barrelMinimum.x + barrelMaximum.x),
                                      0.5f * (barrelMinimum.y + barrelMaximum.y),
                                      barrelMinimum.z);
        // A model with a circular muzzle has many equally distant rim
        // vertices. Fire along the bore centre, not one arbitrary rim corner.
        muzzleLocal_ = glm::vec3(barrelPivotLocal_.x, barrelPivotLocal_.y, barrelMaximum.z);
        surfaceBounds_.z = barrelMaximum.z;
        surfaceBounds_.w = 1.0f / std::max(barrelMaximum.z - barrelMinimum.z, 0.001f);
        // Locate bounds before the mask bake duplicates triangle corners.
        TankSurface::bakeEdgeDistances(barrelPart->vertices, barrelPart->indices);
        barrelMesh_ = std::make_unique<Mesh>(ctx, commands, barrelPart->vertices, barrelPart->indices);
        barrelBLAS_ =
            std::make_unique<AccelerationStructure>(AccelerationStructure::buildBLAS(ctx, commands, *barrelMesh_));
    }
    if (trackPart) {
        trackMesh_ = std::make_unique<Mesh>(ctx, commands, trackPart->vertices, trackPart->indices);
        trackBLAS_ =
            std::make_unique<AccelerationStructure>(AccelerationStructure::buildBLAS(ctx, commands, *trackMesh_));
    }
    if (turretDetailPart) {
        turretDetailMesh_ = std::make_unique<Mesh>(ctx, commands, turretDetailPart->vertices, turretDetailPart->indices);
        turretDetailBLAS_ = std::make_unique<AccelerationStructure>(
            AccelerationStructure::buildBLAS(ctx, commands, *turretDetailMesh_));
    }
    for (auto& batch : runningGear_.batches) {
        TankSurface::bakeEdgeDistances(batch.mesh.vertices,batch.mesh.indices);
        GearBatch gpu;
        gpu.surface = batch.mesh.materialName == "Base" ? Surface::Armour : Surface::Tracks;
        gpu.mesh = std::make_unique<Mesh>(ctx,commands,batch.mesh.vertices,batch.mesh.indices);
        gpu.blas = std::make_unique<AccelerationStructure>(
            AccelerationStructure::buildBLAS(ctx,commands,*gpu.mesh));
        gearBatches_.push_back(std::move(gpu));
    }
}

Tank::HullCapsule Tank::hullCapsule() const {
    float radius = hullWidth_ * kHullCollisionRadiusScale + kHullCollisionMargin;
    float halfSegment = std::max(hullLength_ * 0.5f - radius, 0.0f);
    return {glm::vec2(position_.x, position_.z), glm::vec2(std::sin(yaw_), std::cos(yaw_)), halfSegment, radius};
}

float Tank::distanceToHull(glm::vec2 pointXZ) const {
    HullCapsule capsule = hullCapsule();
    float alongSpine = glm::clamp(glm::dot(pointXZ - capsule.position, capsule.axis),
                                   -capsule.halfSegmentLength, capsule.halfSegmentLength);
    glm::vec2 closestPoint = capsule.position + capsule.axis * alongSpine;
    return std::max(0.0f, glm::length(pointXZ - closestPoint) - capsule.radius);
}

Tank::Controls Tank::Controls::fromInput(const InputManager& input, bool driveEnabled) {
    Controls controls;
    if (driveEnabled) {
        if (input.isKeyDown(GLFW_KEY_W)) controls.throttle += 1.0f;
        if (input.isKeyDown(GLFW_KEY_S)) controls.throttle -= 1.0f;
        if (input.isKeyDown(GLFW_KEY_A)) controls.turn += 1.0f;
        if (input.isKeyDown(GLFW_KEY_D)) controls.turn -= 1.0f;
    }
    auto axis = [&](int positive, int negative) {
        return float(input.isKeyDown(positive)) - float(input.isKeyDown(negative));
    };
    controls.traverse = axis(GLFW_KEY_Q, GLFW_KEY_E);
    controls.elevate = axis(GLFW_KEY_R, GLFW_KEY_F);
    return controls;
}

void Tank::Controls::addGamepad(const Gamepad& pad, bool driveEnabled, bool aimEnabled) {
    auto add = [](float& control, float amount) { control = glm::clamp(control + amount, -1.0f, 1.0f); };
    if (driveEnabled) {
        add(throttle, pad.leftStick().y);
        add(turn, -pad.leftStick().x);
    }
    if (!aimEnabled) return;
    // Squared, so that small pushes lay the gun finely.
    auto fine = [](float push) { return push * std::abs(push); };
    add(traverse, -fine(pad.rightStick().x));
    add(elevate, fine(pad.rightStick().y));
}

void Tank::update(const Controls& controls, float deltaTime, const Terrain& terrain,
                   const std::vector<CollisionSystem::CircleObstacle>& obstacles,
                   float boundaryHalfExtent, float wadeDepth) {
    // Capture last frame's final pose before anything below mutates it --
    // see prevHullWorldMatrix()'s comment for why this can't be recomputed
    // after the fact the way wind bending can.
    rememberPose();

    turretYaw_ += controls.traverse * turretTurnSpeedRadians_ * deltaTime;
    gunElevation_ += controls.elevate * kGunElevationSpeedRadians * deltaTime;
    gunElevation_ =
        glm::clamp(gunElevation_, kMinimumGunElevation, kMaximumGunElevation);

    updateGunRecoil(deltaTime);

    // Fixed simulation steps make force integration and collision response
    // independent of render cadence. Discard excessive time after a stall or
    // debugger pause rather than trying to simulate a huge, unstable jump.
    movementAccumulator_ += glm::clamp(deltaTime, 0.0f, kMaxFrameDelta);
    // Normalized wade factor, sampled once per render frame at the hull
    // centre -- depth changes far slower than the fixed simulation step.
    float wade = height_ > 0.0f
                     ? glm::clamp(wadeDepth / (height_ * kMaxFordingDepthScale), 0.0f, 1.0f)
                     : 0.0f;
    while (movementAccumulator_ >= kFixedMovementStep) {
        simulateMovement(controls.throttle, controls.turn, kFixedMovementStep, terrain, obstacles,
                         boundaryHalfExtent, wade);
        movementAccumulator_ -= kFixedMovementStep;
    }

    // Ensure the initial pose is grounded even on a render frame too short
    // to produce its first fixed simulation step.
    updateGroundPose(terrain);
    if (!suspensionInitialized_) updateSuspensionPose(terrain, 0.0f, 0.0f, 0.0f);
}

void Tank::applyGunRecoil() {
    // Displace immediately so even a single rendered frame communicates
    // the shot, while repeated shots can accumulate a little without ever
    // pulling the barrel implausibly far into the turret.
    barrelRecoilDistance_ =
        std::min(barrelRecoilDistance_ + kBarrelRecoilKickDistance,
                 kMaximumBarrelRecoilDistance);
    barrelRecoilVelocity_ = std::max(barrelRecoilVelocity_, 0.0f);

    // Apply the equal-and-opposite response in the turret's firing direction,
    // projected onto the ground plane because the gameplay body is terrain
    // constrained. The existing traction and drag then settle the impulse.
    glm::vec3 shotDirection = aimDirection();
    glm::vec2 planarShotDirection(shotDirection.x, shotDirection.z);
    float planarLength = glm::length(planarShotDirection);
    if (planarLength > 1e-5f) {
        velocity_ -= (planarShotDirection / planarLength) * kHullRecoilImpulseSpeed;
    }
}

void Tank::updateGunRecoil(float deltaTime) {
    // Integrate in small steps so a window drag or debugger pause cannot
    // destabilize the relatively quick return spring.
    float remaining = glm::clamp(deltaTime, 0.0f, kMaxFrameDelta);
    while (remaining > 0.0f) {
        float step = std::min(remaining, kFixedMovementStep);
        springTowards(barrelRecoilDistance_, barrelRecoilVelocity_, 0.0f,
                      kBarrelRecoilFrequency, kBarrelRecoilDampingRatio, step);
        remaining -= step;
    }

    // The barrel should settle at its authored rest position rather than
    // visibly oscillating forward through it.
    if (barrelRecoilDistance_ <= 0.0f) {
        barrelRecoilDistance_ = 0.0f;
        barrelRecoilVelocity_ = 0.0f;
    }
}

void Tank::simulateMovement(
    float throttle, float turn, float deltaTime, const Terrain& terrain,
    const std::vector<CollisionSystem::CircleObstacle>& obstacles, float boundaryHalfExtent,
    float wade) {
    glm::vec2 velocityBeforeStep = velocity_;
    glm::vec2 flatForward(std::sin(yaw_), std::cos(yaw_));
    glm::vec2 flatRight(flatForward.y, -flatForward.x);

    // Interpret controls as independent track demands. Their average creates
    // longitudinal drive, while their difference creates turning torque.
    // This naturally permits pivot turns and reduces drive force in a hard
    // moving turn because the inside track slows or reverses.
    float leftTrack = glm::clamp(throttle - turn, -1.0f, 1.0f);
    float rightTrack = glm::clamp(throttle + turn, -1.0f, 1.0f);
    float driveDemand = 0.5f * (leftTrack + rightTrack);
    float turnDemand = 0.5f * (rightTrack - leftTrack);

    float forwardSpeed = glm::dot(velocity_, flatForward);
    float lateralSpeed = glm::dot(velocity_, flatRight);

    if (std::abs(driveDemand) > 1e-4f) {
        bool braking = forwardSpeed * driveDemand < -0.05f;
        float acceleration = kBrakingAcceleration;
        if (!braking) {
            float topSpeed = driveDemand > 0.0f ? kForwardTopSpeed : kReverseTopSpeed;
            // A part-pushed stick holds a slower speed rather than only taking
            // longer to reach the top one.
            topSpeed *= std::max(std::abs(throttle), 0.05f);
            float speedAlongDemand = forwardSpeed * (driveDemand > 0.0f ? 1.0f : -1.0f);
            float motorFactor = glm::clamp(1.0f - speedAlongDemand / topSpeed, 0.0f, 1.0f);
            // Flooded tracks churn water instead of gripping ground; braking
            // keeps its full strength (the water only helps stopping).
            acceleration = kEngineAcceleration * motorFactor *
                           (1.0f - kWaterEnginePowerLoss * wade);
        }
        forwardSpeed += driveDemand * acceleration * deltaTime;
    } else {
        forwardSpeed = moveTowards(forwardSpeed, 0.0f, kRollingResistance * deltaTime);
    }

    // Air/drive-train drag grows with speed, while strong lateral track grip
    // quickly scrubs sideways motion without making it disappear instantly.
    forwardSpeed *= std::exp(-kLongitudinalDrag * std::abs(forwardSpeed) * deltaTime);
    // Quadratic hull drag from pushing standing water aside while wading.
    forwardSpeed *= std::exp(-kWaterDrag * wade * std::abs(forwardSpeed) * deltaTime);
    lateralSpeed *= std::exp(-kLateralGrip * deltaTime);
    velocity_ = flatForward * forwardSpeed + flatRight * lateralSpeed;

    glm::vec3 groundNormal = terrain.normalAt(position_.x, position_.z);
    glm::vec3 gravity(0.0f, -kGravity, 0.0f);
    glm::vec3 slopeGravity = gravity - groundNormal * glm::dot(gravity, groundNormal);
    bool noLongitudinalDrive = std::abs(driveDemand) <= 1e-4f;
    bool onShallowSlope = groundNormal.y >= kStaticHoldMinimumNormalY;
    bool nearlyStationary = glm::length(velocity_) <= kStaticHoldSpeed;
    if (noLongitudinalDrive && onShallowSlope && nearlyStationary) {
        // Static track friction/parking brake: once the tank has settled,
        // cancel the small downhill gravity component rather than letting
        // every fixed step restart an endless creep. Steeper slopes still
        // overcome this hold and retain the existing downhill slide.
        velocity_ = glm::vec2(0.0f);
    } else {
        velocity_ += glm::vec2(slopeGravity.x, slopeGravity.z) *
                     (kSlopeGravityScale * deltaTime);
    }

    float speedRatio = glm::clamp(std::abs(forwardSpeed) / kForwardTopSpeed, 0.0f, 1.0f);
    float yawLimit = glm::mix(kPivotYawRate, kMovingYawRate, speedRatio);
    float turnAuthority = glm::mix(1.0f, 0.65f, speedRatio);
    angularVelocity_ += turnDemand * kAngularAcceleration * turnAuthority * deltaTime;
    angularVelocity_ *= std::exp(-(kAngularDrag + kWaterAngularDrag * wade) * deltaTime);
    angularVelocity_ = glm::clamp(angularVelocity_, -yawLimit, yawLimit);

    yaw_ += angularVelocity_ * deltaTime;
    position_.x += velocity_.x * deltaTime;
    position_.z += velocity_.y * deltaTime;

    // An oriented capsule follows the long hull much more closely than the
    // old width-derived circle. Its radius spans half the hull width plus a
    // small clearance margin; shortening the center segment by that radius
    // keeps the rounded nose/tail at the model's actual longitudinal ends.
    // See hullCapsule() -- also used by distanceToHull() for shell hit/
    // splash detection, so that can never disagree with this shape.
    HullCapsule capsule = hullCapsule();
    const glm::vec2 velocityBeforeBump = velocity_;
    CollisionSystem::CapsuleCollisionResult collision =
        CollisionSystem::resolveCapsuleCircleCollisions(
            capsule.position, velocity_, capsule.axis,
            capsule.halfSegmentLength, capsule.radius, obstacles);
    position_.x = collision.position.x;
    position_.z = collision.position.y;
    velocity_ = collision.velocity;

    // Keep the hull fully inside the play-area boundary (see
    // BoundaryGenerator). A capsule's axis-aligned extent changes with hull
    // yaw, so compute it from the oriented center segment plus its radius;
    // this keeps nose, tail, and track sides behind the wall in every pose.
    float collisionExtentX = std::abs(capsule.axis.x) * capsule.halfSegmentLength + capsule.radius;
    float collisionExtentZ = std::abs(capsule.axis.y) * capsule.halfSegmentLength + capsule.radius;
    float clampExtentX = boundaryHalfExtent - collisionExtentX;
    float clampExtentZ = boundaryHalfExtent - collisionExtentZ;
    const glm::vec2 unclamped(position_.x, position_.z);
    if (position_.x < -clampExtentX) {
        position_.x = -clampExtentX;
        if (velocity_.x < 0.0f) velocity_.x = 0.0f;
    } else if (position_.x > clampExtentX) {
        position_.x = clampExtentX;
        if (velocity_.x > 0.0f) velocity_.x = 0.0f;
    }
    if (position_.z < -clampExtentZ) {
        position_.z = -clampExtentZ;
        if (velocity_.y < 0.0f) velocity_.y = 0.0f;
    } else if (position_.z > clampExtentZ) {
        position_.z = clampExtentZ;
        if (velocity_.y > 0.0f) velocity_.y = 0.0f;
    }

    const bool held = collision.collided || unclamped != glm::vec2(position_.x, position_.z);
    if (held) bump_ = std::max(bump_, glm::length(velocityBeforeBump - velocity_));

    groundNormal = terrain.normalAt(position_.x, position_.z);
    if (groundNormal.y < kMinimumClimbNormalY) {
        glm::vec2 uphill(-groundNormal.x, -groundNormal.z);
        float uphillLength = glm::length(uphill);
        if (uphillLength > 1e-5f) {
            uphill /= uphillLength;
            float uphillSpeed = glm::dot(velocity_, uphill);
            if (uphillSpeed > 0.0f) velocity_ -= uphill * uphillSpeed;
        }
    }

    float groundSpeed = glm::length(velocity_);
    if (groundSpeed > kMaximumGroundSpeed) {
        velocity_ *= kMaximumGroundSpeed / groundSpeed;
    }

    updateGroundPose(terrain);

    glm::vec2 acceleration = (velocity_ - velocityBeforeStep) / deltaTime;
    glm::vec2 currentForward(std::sin(yaw_), std::cos(yaw_));
    glm::vec2 currentRight(currentForward.y, -currentForward.x);
    // Yaw grows clockwise from above, so the turn that adds to it runs the left track faster.
    const float along = glm::dot(velocity_, currentForward);
    for (size_t side = 0; side < 2; ++side) {
        const float demand = glm::clamp(side == 0 ? driveDemand + turnDemand : driveDemand - turnDemand, -1.0f, 1.0f);
        // Pushing on something it cannot move, rather than sliding by it.
        const bool blocked = held && std::abs(driveDemand) > 0.2f && std::abs(along) < 0.8f;
        slipSpeed_[side] = TrackSlip::follow(slipSpeed_[side], TrackSlip::speed({demand, along, demand < 0.0f ? kReverseTopSpeed : kForwardTopSpeed,
                                                                                 forward_.y, blocked, wade}), deltaTime);
        if (std::abs(slipSpeed_[side]) < 0.01f) slipSpeed_[side] = 0.0f;
        slipTravel_[side] += slipSpeed_[side] * deltaTime;
    }
    runningGear_.advance(along*deltaTime, angularVelocity_*deltaTime,
                         {slipSpeed_[0]*deltaTime, slipSpeed_[1]*deltaTime});
    float longitudinalAcceleration = glm::dot(acceleration, currentForward);
    float feedbackBlend = 1.0f - std::exp(-kGroundFeedbackResponse * deltaTime);
    longitudinalAcceleration_ =
        glm::mix(longitudinalAcceleration_, longitudinalAcceleration, feedbackBlend);
    lateralSlipSpeed_ = glm::mix(lateralSlipSpeed_, std::abs(glm::dot(velocity_, currentRight)),
                                 feedbackBlend);
    updateSuspensionPose(terrain, deltaTime, longitudinalAcceleration,
                         glm::dot(acceleration, currentRight));
}

void Tank::placeAt(glm::vec3 position, glm::vec2 forward, const Terrain& terrain) {
    if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z) ||
        !std::isfinite(forward.x) || !std::isfinite(forward.y) || glm::length(forward) < 0.001f)
        throw std::invalid_argument("invalid tank spawn pose");
    position_ = position;
    yaw_ = std::atan2(forward.x, forward.y);
    velocity_ = glm::vec2(0); angularVelocity_ = 0; movementAccumulator_ = 0;
    longitudinalAcceleration_ = 0; lateralSlipSpeed_ = 0;
    slipSpeed_ = slipTravel_ = {};
    suspensionInitialized_ = false;
    suspensionHeightVelocity_ = suspensionPitchVelocity_ = suspensionRollVelocity_ = 0;
    updateGroundPose(terrain);
    updateSuspensionPose(terrain, 0, 0, 0);
    rememberPose();
}

void Tank::rememberPose() {
    prevHullMatrix_ = hullWorldMatrix();
    prevTurretMatrix_ = turretWorldMatrix();
    prevBarrelMatrix_ = barrelWorldMatrix();
    prevGearPhases_ = runningGear_.phases;
}

void Tank::updateGroundPose(const Terrain& terrain) {
    glm::vec3 flatForward(std::sin(yaw_), 0.0f, std::cos(yaw_));

    glm::vec3 normal = terrain.normalAt(position_.x, position_.z);
    position_.y = terrain.heightAt(position_.x, position_.z);

    // Re-derive an orthonormal basis each frame: up is the terrain normal,
    // forward is the driver-controlled flat heading projected onto the
    // terrain plane, right completes a right-handed set consistent with the
    // model's own local axes (+X right, +Y up, +Z forward).
    up_ = normal;
    forward_ = glm::normalize(flatForward - up_ * glm::dot(flatForward, up_));
    right_ = glm::normalize(glm::cross(up_, forward_));
}

void Tank::updateSuspensionPose(const Terrain& terrain, float deltaTime,
                                float longitudinalAcceleration, float lateralAcceleration) {
    glm::vec2 flatForward(std::sin(yaw_), std::cos(yaw_));
    glm::vec2 flatRight(flatForward.y, -flatForward.x);
    float halfLength = std::max(hullLength_ * kSuspensionContactInset, 0.5f);
    float halfWidth = std::max(hullWidth_ * kSuspensionContactInset, 0.35f);

    auto contactHeight = [&](float forwardOffset, float rightOffset) {
        glm::vec2 xz(position_.x, position_.z);
        xz += flatForward * forwardOffset + flatRight * rightOffset;
        return terrain.heightAt(xz.x, xz.y);
    };

    float frontLeft = contactHeight(halfLength, -halfWidth);
    float frontRight = contactHeight(halfLength, halfWidth);
    float rearLeft = contactHeight(-halfLength, -halfWidth);
    float rearRight = contactHeight(-halfLength, halfWidth);

    float frontHeight = 0.5f * (frontLeft + frontRight);
    float rearHeight = 0.5f * (rearLeft + rearRight);
    float leftHeight = 0.5f * (frontLeft + rearLeft);
    float rightHeight = 0.5f * (frontRight + rearRight);
    float targetHeight = 0.25f * (frontLeft + frontRight + rearLeft + rearRight);

    float terrainPitch = std::atan2(frontHeight - rearHeight, 2.0f * halfLength);
    float terrainRoll = std::atan2(rightHeight - leftHeight, 2.0f * halfWidth);
    float dynamicPitch = glm::clamp(longitudinalAcceleration * kAccelerationPitchScale,
                                    -kMaximumDynamicPitch, kMaximumDynamicPitch);
    float dynamicRoll = glm::clamp(lateralAcceleration * kAccelerationRollScale,
                                   -kMaximumDynamicRoll, kMaximumDynamicRoll);
    float targetPitch = terrainPitch + dynamicPitch;
    float targetRoll = terrainRoll + dynamicRoll;

    if (!suspensionInitialized_) {
        suspensionHeight_ = targetHeight;
        suspensionPitch_ = targetPitch;
        suspensionRoll_ = targetRoll;
        suspensionInitialized_ = true;
    } else {
        springTowards(suspensionHeight_, suspensionHeightVelocity_, targetHeight,
                      kSuspensionHeightFrequency, kSuspensionDampingRatio, deltaTime);
        springTowards(suspensionPitch_, suspensionPitchVelocity_, targetPitch,
                      kSuspensionAngleFrequency, kSuspensionDampingRatio, deltaTime);
        springTowards(suspensionRoll_, suspensionRollVelocity_, targetRoll,
                      kSuspensionAngleFrequency, kSuspensionDampingRatio, deltaTime);
    }

    visualPosition_ = glm::vec3(position_.x, suspensionHeight_, position_.z);
    glm::vec3 horizontalForward(flatForward.x, 0.0f, flatForward.y);
    glm::vec3 horizontalRight(flatRight.x, 0.0f, flatRight.y);
    visualForward_ =
        glm::normalize(horizontalForward + glm::vec3(0.0f, std::tan(suspensionPitch_), 0.0f));
    glm::vec3 rolledRight =
        glm::normalize(horizontalRight + glm::vec3(0.0f, std::tan(suspensionRoll_), 0.0f));
    visualUp_ = glm::normalize(glm::cross(visualForward_, rolledRight));
    visualRight_ = glm::normalize(glm::cross(visualUp_, visualForward_));

    auto contactAmount = [&](float side) {
        glm::vec3 visualContact =
            visualPosition_ + visualRight_ * (side * hullWidth_ * kTrackCenterOffsetScale);
        float groundHeight = terrain.heightAt(visualContact.x, visualContact.z);
        float gap = visualContact.y - groundHeight;
        return 1.0f - glm::smoothstep(0.08f, 0.28f, gap);
    };
    leftTrackContactAmount_ = contactAmount(-1.0f);
    rightTrackContactAmount_ = contactAmount(1.0f);
    updateWheels(terrain, deltaTime);
}

void Tank::updateWheels(const Terrain& terrain, float deltaTime) {
    if (!runningGear_.enabled()) return;
    const glm::mat4 hull = hullWorldMatrix();
    // Quick enough to stay on the ground, slow enough not to jump at every crease in it.
    constexpr float kResponse = 22.0f;
    const float follow = deltaTime > 0.0f ? 1.0f - std::exp(-kResponse * deltaTime) : 1.0f;
    std::array<size_t, 2> next{};
    for (const auto& wheel : runningGear_.batches[1].placements) {
        // The highest ground under its tread carries it.
        float gap = -1.0f;
        for (float along : {-0.12f, 0.0f, 0.12f}) {
            const glm::vec3 foot = glm::vec3(hull * glm::vec4(wheel.centre.x, 0.0f, wheel.centre.z + along, 1.0f));
            gap = std::max(gap, terrain.heightAt(foot.x, foot.z) - foot.y);
        }
        float& lift = runningGear_.phases.lift[wheel.side][next[wheel.side]++];
        const float target = glm::clamp(gap * visualUp_.y, -RunningGear::Rig::kTravel, RunningGear::Rig::kTravel);
        lift += (target - lift) * follow;
    }
}

glm::vec3 Tank::leftTrackGroundPosition() const {
    glm::vec2 flatRight(std::cos(yaw_), -std::sin(yaw_));
    glm::vec2 xz(position_.x, position_.z);
    xz -= flatRight * (hullWidth_ * kTrackCenterOffsetScale);
    return glm::vec3(xz.x, position_.y, xz.y);
}

glm::vec3 Tank::rightTrackGroundPosition() const {
    glm::vec2 flatRight(std::cos(yaw_), -std::sin(yaw_));
    glm::vec2 xz(position_.x, position_.z);
    xz += flatRight * (hullWidth_ * kTrackCenterOffsetScale);
    return glm::vec3(xz.x, position_.y, xz.y);
}

float Tank::leftTrackGroundSpeed() const {
    glm::vec2 flatForward(std::sin(yaw_), std::cos(yaw_));
    glm::vec2 contactVelocity =
        velocity_ + flatForward * (angularVelocity_ * hullWidth_ * kTrackCenterOffsetScale);
    return glm::length(contactVelocity);
}

float Tank::rightTrackGroundSpeed() const {
    glm::vec2 flatForward(std::sin(yaw_), std::cos(yaw_));
    glm::vec2 contactVelocity =
        velocity_ - flatForward * (angularVelocity_ * hullWidth_ * kTrackCenterOffsetScale);
    return glm::length(contactVelocity);
}

glm::mat4 Tank::hullWorldMatrix() const {
    glm::mat4 basis(glm::vec4(visualRight_, 0.0f), glm::vec4(visualUp_, 0.0f),
                    glm::vec4(visualForward_, 0.0f), glm::vec4(visualPosition_, 1.0f));
    return basis * modelCorrection_;
}

glm::mat4 Tank::turretWorldMatrix() const {
    // Rotate about the model's own local +Y axis (no separate pivot offset
    // -- matches the original DirectX project's approach for this exact
    // asset, which works because the turret geometry happens to be authored
    // so its natural rotation center coincides with the model origin), then
    // carry it along with the hull's full placement.
    glm::mat4 localSpin = glm::rotate(glm::mat4(1.0f), turretYaw_, glm::vec3(0.0f, 1.0f, 0.0f));
    return hullWorldMatrix() * localSpin;
}

glm::mat4 Tank::barrelWorldMatrix() const {
    // GLM's positive rotation around local +X pitches +Z downward, hence
    // the negative elevation angle here. Translate to/from the derived
    // trunnion so the breech stays seated in the mantlet. Recoil is applied
    // in barrel-local space before that pitch, keeping it on the bore axis.
    glm::mat4 toPivot = glm::translate(glm::mat4(1.0f), barrelPivotLocal_);
    glm::mat4 elevation =
        glm::rotate(glm::mat4(1.0f), -gunElevation_, glm::vec3(1.0f, 0.0f, 0.0f));
    glm::mat4 fromPivot = glm::translate(glm::mat4(1.0f), -barrelPivotLocal_);
    glm::mat4 recoil = glm::translate(glm::mat4(1.0f),
                                      glm::vec3(0.0f, 0.0f, -barrelRecoilDistance_));
    return turretWorldMatrix() * toPivot * elevation * fromPivot * recoil;
}

std::vector<Tank::DrawPart> Tank::drawParts() const {
    std::vector<DrawPart> parts;
    parts.push_back({hullMesh_.get(), hullWorldMatrix(), hullBLAS_->deviceAddress(),
                     Surface::Armour, PoseGroup::Hull});
    // Fixed dark hull fittings remain rigid. The named
    // moving shoes/wheels were extracted into instanced batches at load time.
    if (trackMesh_) {
        parts.push_back({trackMesh_.get(), hullWorldMatrix(), trackBLAS_->deviceAddress(),
                         Surface::Tracks, PoseGroup::Hull});
    }

    if (turretMesh_ || barrelMesh_ || turretDetailMesh_) {
        glm::mat4 turretWorld = turretWorldMatrix();
        if (turretMesh_) {
            parts.push_back({turretMesh_.get(), turretWorld, turretBLAS_->deviceAddress(),
                             Surface::Armour, PoseGroup::Turret});
        }
        if (turretDetailMesh_) {
            parts.push_back({turretDetailMesh_.get(), turretWorld,
                             turretDetailBLAS_->deviceAddress(), Surface::Tracks, PoseGroup::Turret});
        }
        // Independent elevation and recoil retain the barrel's authored
        // material coordinates, including the soot band at the muzzle.
        if (barrelMesh_) {
            parts.push_back(
                {barrelMesh_.get(), barrelWorldMatrix(), barrelBLAS_->deviceAddress(),
                 Surface::Barrel, PoseGroup::Barrel});
        }
    }
    return parts;
}

glm::vec3 Tank::aimDirection() const {
    if (!turretMesh_ && !barrelMesh_) return visualForward_;

    if (barrelMesh_) {
        // Translation components (pivot and recoil) disappear for a vector
        // with w=0, leaving exactly the yawed/elevated bore direction used
        // by the rendered barrel.
        return glm::normalize(
            glm::vec3(barrelWorldMatrix() * glm::vec4(0.0f, 0.0f, 1.0f, 0.0f)));
    }

    // A turret-only fallback has yaw but no independently pitched geometry.
    glm::mat4 rot = glm::rotate(glm::mat4(1.0f), turretYaw_, visualUp_);
    return glm::normalize(glm::vec3(rot * glm::vec4(visualForward_, 0.0f)));
}

glm::vec3 Tank::muzzleWorldPosition() const {
    if (barrelMesh_) {
        return glm::vec3(barrelWorldMatrix() * glm::vec4(muzzleLocal_, 1.0f));
    }
    // No separate barrel material in the source model -- approximate.
    return visualPosition_ + aimDirection() * 3.3f + visualUp_ * 1.3f;
}

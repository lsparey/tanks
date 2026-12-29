#pragma once

#include <cmath>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

// A fired shell: constant-gravity ballistic motion with a lifetime
// timeout. previousPosition is kept each frame so collision can be tested
// against the swept segment, not just the new point (see CollisionSystem).
struct Projectile {
    // How fast shots play out. Muzzle speed goes up with this and gravity with its
    // square, so every arc and range stays exactly as it was, only sooner.
    static constexpr float kPace = 3.0f;
    // Gameplay-scaled gravity: at 75 units/s a level shot drops 0.15 units
    // after 25 units of forward travel, and 0.6 after 50.
    static constexpr float kGravity = 0.3f * kPace * kPace;
    // Hits are looked for this often, however long the frame: a tank is only a
    // couple of units across, and a shell can cover that in one slow frame.
    static constexpr float kStep = 1.0f / (60.0f * kPace);

    glm::vec3 position;
    glm::vec3 previousPosition;
    glm::vec3 velocity;
    // Covers the longest flight this game's power/elevation range actually
    // needs: a level shot at Tank::kMaxShotSpeed lands well within this, and
    // moderate elevation at moderate-to-high power still lands before it
    // expires. Under this game's weak kGravity, elevation combined with
    // near-maximum power produces a flight time that grows sharply and can
    // exceed even a generous lifetime -- see tests/ProjectileTest.cpp's
    // (elevation, power) table, which documents this rather than hiding it:
    // an extreme shot expiring mid-flight rather than visibly landing is an
    // accepted limitation, not a bug. In practice the map boundary ends
    // most long shots first (see Application::updateProjectilesAndCollisions).
    static constexpr float kLifetime = 12.0f / kPace;
    float lifetimeRemaining = kLifetime;
    bool alive = true;
    // Distance travelled since the last smoke-trail puff was dropped --
    // reset by whoever spawns a puff (see Application::updateProjectilesAndCollisions),
    // same "accumulate until a spacing threshold, then reset" idea as
    // Application::updateTrackMarks uses for the tank's own tread marks,
    // just tracked per-shell here since multiple can be in flight at once.
    float distanceSinceLastPuff = 0.0f;

    void update(float deltaTime) {
        previousPosition = position;
        // Exact constant-acceleration step keeps drop independent of frame
        // rate. Collision still sweeps between the old and new positions.
        const glm::vec3 acceleration(0.0f, -kGravity, 0.0f);
        position += velocity * deltaTime + acceleration * (0.5f * deltaTime * deltaTime);
        velocity += acceleration * deltaTime;
        lifetimeRemaining -= deltaTime;
        if (lifetimeRemaining <= 0.0f) alive = false;
    }

    // Where the shell is drawn. It starts a little ahead of its own flight, so it is clear of the flash from the first frame, and settles
    // back onto the real path while still close to the gun. Hits use `position`.
    glm::vec3 drawnPosition() const {
        const float age = kLifetime - lifetimeRemaining;
        const float speed = glm::length(velocity);
        if (speed < 0.001f) return position;
        return position + velocity * ((0.1f / kPace + 0.8f / speed) * std::exp(-age * kPace / 0.4f));
    }

    glm::mat4 worldMatrix() const {
        // Orient Mesh::shell's local +Z (the nose direction it's built
        // along) to point down the shell's actual flight direction, same
        // arbitrary-perpendicular-basis construction buildTreeBranch uses
        // for oriented frustums -- a flat-out (near-zero velocity, e.g. the
        // instant after spawn if update() hasn't run yet) falls back to a
        // fixed forward so normalize() never divides by ~0.
        glm::vec3 fwd = glm::length(velocity) > 0.001f ? glm::normalize(velocity)
                                                         : glm::vec3(0.0f, 0.0f, 1.0f);
        glm::vec3 worldUp = std::abs(fwd.y) < 0.999f ? glm::vec3(0.0f, 1.0f, 0.0f)
                                                       : glm::vec3(1.0f, 0.0f, 0.0f);
        glm::vec3 right = glm::normalize(glm::cross(worldUp, fwd));
        glm::vec3 up = glm::cross(fwd, right);
        return glm::mat4(glm::vec4(right, 0.0f), glm::vec4(up, 0.0f), glm::vec4(fwd, 0.0f),
                          glm::vec4(drawnPosition(), 1.0f));
    }
};

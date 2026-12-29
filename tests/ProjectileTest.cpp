#include "scene/CollisionSystem.h"
#include "scene/Mortar.h"
#include "scene/Projectile.h"

#include <stdexcept>

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

bool close(glm::vec3 a, glm::vec3 b) {
    return glm::length(a - b) < 1e-4f;
}

Projectile levelShot() {
    Projectile shell;
    shell.position = {0, 10, 0};
    shell.previousPosition = shell.position;
    shell.velocity = {0, 0, 75};
    return shell;
}

int main() {
    auto shell = levelShot();
    shell.update(1.0f / 3);
    require(close(shell.position, {0, 9.85f, 25}), "Level shot drops 0.15 units at 25 units range");
    require(close(shell.previousPosition, {0, 10, 0}), "Sweep starts at pre-step position");
    shell.update(1.0f / 3);
    require(close(shell.position, {0, 9.4f, 50}), "Drop grows with flight time squared");
    require(close(shell.previousPosition, {0, 9.85f, 25}), "Sweep advances with each step");

    // Different frame rates must produce the same trajectory, including
    // a shot with both sideways travel and initial upward velocity.
    for (glm::vec3 velocity : {glm::vec3(0, 0, 75), glm::vec3(45, 15, 60)}) {
        auto whole = levelShot();
        whole.velocity = velocity;
        auto split = whole;
        whole.update(1.0f / 3);
        for (int i = 0; i < 120; ++i) split.update(1.0f / 360.0f);
        require(close(whole.position, split.position), "Ballistic position is frame-rate independent");
        require(close(whole.velocity, split.velocity), "Ballistic velocity is frame-rate independent");
        require(close(glm::vec3(split.worldMatrix()[2]), glm::normalize(split.velocity)),
                "Shell nose follows the current flight direction");
        require(close(glm::vec3(split.worldMatrix()[3]), split.drawnPosition()),
                "Shell transform follows ballistic position");
    }

    // A thin target between frame endpoints must still be hit while the
    // shell descends; neither endpoint is inside the target.
    shell = levelShot();
    shell.update(1.0f / 3);
    shell.update(0.1f / 3);
    float hitT = -1.0f;
    require(CollisionSystem::segmentIntersectsAABB(
                shell.previousPosition, shell.position, {-0.1f, 9.82f, 26.2f},
                {0.1f, 9.85f, 26.3f}, &hitT),
            "Descending shells retain swept collision against thin targets");
    require(hitT > 0.0f && hitT < 1.0f, "Impact lies inside the swept segment");

    shell = levelShot();
    shell.update(0.0f);
    require(close(shell.position, {0, 10, 0}) && close(shell.velocity, {0, 0, 75}),
            "Zero elapsed time leaves flight unchanged");
    shell.update(Projectile::kLifetime - 0.2f);
    require(shell.alive, "Shell survives before its lifetime expires");
    shell.update(0.3f);
    require(!shell.alive, "Ballistic shell retains lifetime cleanup");

    // The mortar comes down where it is sent, over any ground, slowly enough to watch and
    // steeply enough to clear what hides its target.
    for (float distance : {Mortar::kNearest, 60.0f, 150.0f, 250.0f})
        for (float rise : {-15.0f, 0.0f, 15.0f}) {
            const glm::vec3 from(5, 20, -3), to = from + glm::vec3(0.6f * distance, rise, 0.8f * distance);
            Projectile lob = Mortar::launch(from, to);
            const float seconds = Mortar::flightSeconds(from, to);
            for (int i = 0; i < 600; ++i) lob.update(seconds / 600);
            require(glm::length(lob.position - to) < 0.05f && lob.alive, "A mortar shell lands where it was sent");
            if (distance > 50) require(-lob.velocity.y > glm::length(glm::vec2(lob.velocity.x, lob.velocity.z)), "It comes down steeply");
            require(seconds > 0.8f && seconds < 7.0f, "Its flight can be watched");
        }
    require(Mortar::scatter(100, 0, false) > Mortar::scatter(30, 0, false), "It scatters more from further away");
    require(Mortar::scatter(100, 1, false) < Mortar::scatter(100, 0, false) && Mortar::scatter(100, 0, true) < Mortar::scatter(100, 0, false),
            "Accuracy crates and aim assist close it up");
    require(Mortar::kNearest > Mortar::scatter(Mortar::kNearest, 0, false) + Mortar::kBlastRadius + 4, "It cannot be fired at itself");
}

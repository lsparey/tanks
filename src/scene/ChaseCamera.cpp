#include "ChaseCamera.h"

#include <algorithm>
#include <cmath>

float ChaseCamera::obstruction(const Surroundings& world, glm::vec3 target, glm::vec3 eye) {
    const glm::vec3 look = target + glm::vec3(0, 1.3f, 0);
    const glm::vec3 ahead = glm::normalize(look - eye);
    const glm::vec3 right = glm::normalize(glm::cross(ahead, glm::vec3(0, 1, 0)));
    const glm::vec3 up = glm::cross(right, ahead);
    const float distance = glm::distance(eye, look);

    float worst = 2 * world.solid(look, eye);
    for (float s = 0.5f; s < distance; s += 0.5f) {
        const glm::vec3 p = eye + ahead * s;
        // The tank itself stands on the ground being looked for.
        if (s < distance - 2.0f && p.y < world.ground(p.x, p.z) + 0.15f) worst = 2;
    }
    if (eye.y < world.ground(eye.x, eye.z) + kGroundClearance) worst = 3;

    // How much of the view leaves fill: straight at the tank, which matters most,
    // and out to each side for as far as they would loom over the picture.
    struct Ray { float side, rise, reach, weight; };
    const Ray rays[] = {{0, 0, distance - 1.2f, 0.36f}, {0.22f, 0, 5, 0.12f}, {-0.22f, 0, 5, 0.12f}, {0.6f, 0, 2.5f, 0.10f},
                        {-0.6f, 0, 2.5f, 0.10f}, {0, 0.3f, 3, 0.10f}, {0, -0.25f, 3, 0.10f}};
    float hidden = 0;
    for (const Ray& ray : rays) {
        const glm::vec3 along = glm::normalize(ahead + right * ray.side + up * ray.rise);
        constexpr float kStep = 0.25f;
        float leaf = 0;
        // A leaf turned at random shows half its face.
        for (float s = 0.12f; s < ray.reach; s += kStep) leaf += 0.5f * kStep * world.leaves(eye + along * s);
        const float shut = ray.side != 0 ? world.solid(eye + along * std::min(ray.reach, 2.5f), eye) : 0;
        hidden += ray.weight * std::max(shut, 1 - std::exp(-leaf));
    }
    return worst + hidden;
}

ChaseCamera::Place ChaseCamera::update(const Surroundings& world, glm::vec3 target, glm::vec3 back, Place usual, float lowest,
                                       float dt) {
    auto cost = [&](Place place) {
        const float closer = (usual.distance - place.distance) / usual.distance, higher = place.height - usual.height;
        const float moved = 0.35f * closer + (higher > 0 ? 0.10f * higher : -0.07f * higher);
        // Somewhere near is better than somewhere far, or turning among trees would
        // throw it about.
        const float far = current_ ? 0.04f * glm::length(glm::vec2(place.distance - chosen_.distance, place.height - chosen_.height)) : 0;
        return obstruction(world, target, eye(target, back, place)) + moved + far;
    };
    Place found = usual;
    // Nearly always clear, and then there is nothing to search for.
    if (obstruction(world, target, eye(target, back, usual)) > 0.02f) {
        float best = cost(usual);
        for (float share : {1.0f, 0.85f, 0.7f, 0.58f})
            for (float height : {1.2f, 1.5f, 1.9f, 2.3f, 2.8f, 3.5f, 4.3f, 5.2f, 6.5f}) {
                if (height < lowest) continue;
                const Place place{std::max(usual.distance * share, 3.6f), height};
                if (const float c = cost(place); c < best) best = c, found = place;
            }
        // Two places about as good as each other must not swap back and forth.
        if (current_ && cost(chosen_) < best + 0.15f) found = chosen_;
    }
    chosen_ = found;
    if (!current_) current_ = found, speed_ = {0, 0};
    // A spring that never overshoots: it sets off and arrives gently.
    constexpr float kPull = 5.0f;
    auto ease = [step = std::min(dt, 0.05f)](float& at, float& speed, float goal) {
        speed += (kPull * kPull * (goal - at) - 2 * kPull * speed) * step;
        at += speed * step;
    };
    ease(current_->distance, speed_.distance, found.distance);
    ease(current_->height, speed_.height, found.height);
    // Never through the ground, however quickly it rises.
    const glm::vec3 at = eye(target, back, *current_);
    if (const float buried = world.ground(at.x, at.z) + kGroundClearance - at.y; buried > 0) {
        current_->height += buried;
        speed_.height = std::max(speed_.height, 0.0f);
    }
    return *current_;
}

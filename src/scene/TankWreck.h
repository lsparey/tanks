#pragma once

#include <algorithm>
#include <cmath>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

// What becomes of a destroyed tank. It slumps where it stands, its ammunition goes
// up a moment later and throws the turret off its ring, and it burns: hard at first,
// then lower for as long as it is there. Presentation only.
class TankWreck {
public:
    static constexpr float kBlast = 0.35f;    // seconds after the hit that the ammunition goes
    static constexpr float kHop = 0.8f;       // the turret's time in the air
    static constexpr float kSettled = kBlast + kHop;

    // The tank's place in the world, and its size: x width, y height, z length.
    struct Hull {
        glm::vec3 position{0}, up{0, 1, 0}, forward{0, 0, 1}, size{1};
        glm::mat4 frame() const {
            const glm::vec3 right = glm::normalize(glm::cross(up, forward));
            return glm::mat4(glm::vec4(right, 0), glm::vec4(glm::cross(forward, right), 0), glm::vec4(forward, 0),
                             glm::vec4(position, 1));
        }
    };

    // Returns true once, when the ammunition goes up.
    bool update(bool alive, float dt) {
        previousAge_ = age_;
        if (alive) { age_ = previousAge_ = -1; return false; }
        if (age_ < 0) { age_ = previousAge_ = 0; return false; }
        age_ += dt;
        return previousAge_ < kBlast && age_ >= kBlast;
    }
    bool wrecked() const { return age_ >= 0; }
    bool moving() const { return wrecked() && previousAge_ < kSettled; }
    float age() const { return age_; }

    // 0 unmarked to 1 burnt out.
    float burnt() const { return wrecked() ? glm::smoothstep(0.0f, 2.5f, age_) * 0.75f + glm::smoothstep(2.0f, 25.0f, age_) * 0.25f : 0; }
    // The ground under it.
    float scorched() const { return glm::smoothstep(0.3f, 5.0f, age_); }
    // How fiercely it burns.
    float fire() const {
        return wrecked() ? glm::smoothstep(0.0f, 0.5f, age_) * glm::mix(1.0f, 0.5f, glm::smoothstep(15.0f, 45.0f, age_)) : 0;
    }
    float flicker() const { return 0.8f + 0.12f * std::sin(age_ * 23.0f) + 0.08f * std::sin(age_ * 41.0f + 1.3f); }

    // World transforms to put after each part's own. Identity while it is alive.
    glm::mat4 hullPose(const Hull& hull, bool previous = false) const { return place(hull, hullLocal(hull, at(previous))); }
    glm::mat4 turretPose(const Hull& hull, bool previous = false) const {
        const float age = at(previous);
        return place(hull, hullLocal(hull, age) * turretLocal(hull, age));
    }
    // A point on the wreck, given as fractions of its size from the middle of its base.
    glm::vec3 seat(const Hull& hull, glm::vec3 fractions) const {
        return glm::vec3(hull.frame() * hullLocal(hull, age_) * glm::vec4(fractions * hull.size, 1));
    }

private:
    float at(bool previous) const { return previous ? previousAge_ : age_; }
    static glm::mat4 place(const Hull& hull, const glm::mat4& local) {
        const glm::mat4 frame = hull.frame();
        return frame * local * glm::inverse(frame);
    }
    static glm::mat4 hullLocal(const Hull& hull, float age) {
        const float t = age < 0 ? 0 : glm::smoothstep(0.0f, 0.3f, age);
        glm::mat4 m = glm::translate(glm::mat4(1), glm::vec3(0, -0.05f * hull.size.y * t, 0));
        m = glm::rotate(m, glm::radians(4.0f * t), glm::vec3(0, 0, 1));
        return glm::rotate(m, glm::radians(2.0f * t), glm::vec3(1, 0, 0));
    }
    static glm::mat4 turretLocal(const Hull& hull, float age) {
        const float t = age < kBlast ? 0 : std::min((age - kBlast) / kHop, 1.0f);
        const float high = 4 * t * (1 - t);
        const glm::vec3 ring(0, 0.55f * hull.size.y, 0);
        const glm::vec3 shift = glm::vec3(-0.20f, 0.07f, -0.05f) * hull.size * t;
        glm::mat4 m = glm::translate(glm::mat4(1), ring + shift + glm::vec3(0, 0.55f * hull.size.y * high, 0));
        m = glm::rotate(m, glm::radians(26.0f * t), glm::vec3(0, 1, 0));
        m = glm::rotate(m, glm::radians(12.0f * t + 9.0f * high), glm::vec3(0, 0, 1));
        m = glm::rotate(m, glm::radians(3.0f * t), glm::vec3(1, 0, 0));
        return glm::translate(m, -ring);
    }
    float age_ = -1, previousAge_ = -1;
};

#pragma once

#include <functional>
#include <optional>

#include <glm/glm.hpp>

// Decides how far behind and above the tank its camera can go. Normally that is
// the view's own distance and height; where leaves, rock or rising ground are in
// the way it moves closer, dips under the branches or climbs, whichever loses least,
// and eases back once the usual place is clear. The search is spread over a few
// frames, since each place takes many samples.
class ChaseCamera {
public:
    struct Place {
        float distance = 8, height = 3.5f;
    };
    struct Surroundings {
        std::function<float(float x, float z)> ground;           // or water, where that is higher
        std::function<float(glm::vec3)> leaves;                  // as LeafVolume
        // How much of the view something solid hides: 0 nothing, 1 all of it. A trunk
        // is narrow enough to see round.
        std::function<float(glm::vec3 from, glm::vec3 to)> solid;
    };
    static constexpr float kGroundClearance = 0.7f;

    // The next frame starts afresh instead of easing: a new match, or another tank.
    void reset() { current_.reset(), next_ = 0; }

    // target: the tank's position. back: unit vector to the camera from it. lowest:
    // the least height that is any use, such as one that sees over the turret.
    Place update(const Surroundings& world, glm::vec3 target, glm::vec3 back, Place usual, float lowest, float dt);

    static glm::vec3 eye(glm::vec3 target, glm::vec3 back, Place place) {
        return target + back * place.distance + glm::vec3(0, place.height, 0);
    }
    // 0 a clear view of the tank to about 1 none at all; more when the camera
    // would be in the ground or behind something solid.
    static float obstruction(const Surroundings& world, glm::vec3 target, glm::vec3 eye);

private:
    std::optional<Place> current_;
    Place chosen_, speed_;
    size_t next_ = 0;  // place to try next, and the best so far
    Place best_;
    float bestCost_ = 0;
};

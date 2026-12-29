#pragma once

#include <optional>

#include <glm/glm.hpp>

// What the player knows of where the opponent is: exactly, while their own tank has
// a clear line to it; after that, where it was last seen; before that, nothing.
class Sighting {
public:
    struct Known { glm::vec3 position{0}, forward{0, 0, 1}; bool inView = false; };

    // `look` answers whether there is a clear line now. It is asked ten times a
    // second at most, being dear to work out.
    template<class Look> void update(glm::vec3 position, glm::vec3 forward, float dt, Look look) {
        untilLook_ -= dt;
        if (untilLook_ <= 0) {
            untilLook_ = kInterval;
            const bool seen = look();
            if (known_) known_->inView = seen;
            else if (seen) known_ = Known{position, forward, true};
        }
        if (known_ && known_->inView) known_->position = position, known_->forward = forward;
    }
    const std::optional<Known>& known() const { return known_; }

private:
    static constexpr float kInterval = 0.1f;
    float untilLook_ = 0;
    std::optional<Known> known_;
};

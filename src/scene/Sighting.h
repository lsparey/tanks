#pragma once

#include <optional>

#include <glm/glm.hpp>

// What one side knows of where the other's tank is: exactly, while its own tank has a
// clear line to it; after that, where it was last seen or fired from; before that, nothing.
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
    // Firing gives a tank away, seen or not. It may have moved on since.
    void reveal(glm::vec3 position, glm::vec3 forward) { known_ = Known{position, forward, known_ && known_->inView}; }
    const std::optional<Known>& known() const { return known_; }

private:
    static constexpr float kInterval = 0.1f;
    float untilLook_ = 0;
    std::optional<Known> known_;
};

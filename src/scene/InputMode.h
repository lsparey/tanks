#pragma once

#include <array>
#include <cmath>
#include <optional>

#include <glm/glm.hpp>

#include "Gamepad.h"

// Whether the player is using a controller or the keyboard and mouse: whichever did something
// new last. What is merely held, or a stick that rests off centre, does not count again, so the
// two cannot fight over it. Knows nothing of GLFW, so it can be tested without either.
class InputMode {
public:
    static constexpr float kPush = 0.3f;    // how much further a stick must go
    static constexpr float kTravel = 6.0f;  // how far the mouse must go, within
    static constexpr double kWithin = 0.5;  // seconds: more than a knock to the desk
    static constexpr double kSettle = 0.2;  // the cursor may jump once it is shown, hidden or resized

    struct Seen {
        double now = 0.0;             // seconds
        bool key = false;             // a key or mouse button went down
        std::optional<glm::vec2> cursor;  // while moving the mouse does something
        bool passedOn = false;        // the controller changed hands
    };

    explicit InputMode(bool controller = false) : controller_(controller) {}

    bool controller() const { return controller_; }
    // The last update changed it.
    bool switched() const { return switched_; }
    // The cursor is about to move by itself.
    void cursorJumps(double now) {
        from_.reset();
        settled_ = now + kSettle;
    }

    void update(const Gamepad& pad, const Seen& seen) {
        const bool before = controller_;
        const bool pushed = padUsed(pad), moved = mouseMoved(seen);
        if (pushed || seen.passedOn) controller_ = true;
        else if (seen.key || moved || pad.disconnected()) controller_ = false;
        switched_ = controller_ != before;
    }

private:
    bool padUsed(const Gamepad& pad) {
        bool used = false;
        for (int i = 0; i < Gamepad::ButtonCount; ++i) used |= pad.pressed(Gamepad::Button(i));
        const glm::vec2 left = pad.leftStick(), right = pad.rightStick();
        const std::array<float, 4> sticks{left.x, left.y, right.x, right.y};
        for (size_t i = 0; i < sticks.size(); ++i) {
            float& rest = rest_[i];
            // Letting go is not using it, but pushing again from there is.
            if (sticks[i] * rest <= 0.0f) rest = 0.0f;
            else if (std::abs(sticks[i]) < std::abs(rest)) rest = sticks[i];
            if (std::abs(sticks[i] - rest) > kPush) {
                used = true;
                rest = sticks[i];
            }
        }
        return used;
    }

    bool mouseMoved(const Seen& seen) {
        if (!seen.cursor || seen.now < settled_) {
            from_.reset();
            return false;
        }
        if (!from_ || seen.now - since_ > kWithin) {
            // A slow frame must not hide the movement made during it.
            const bool moved = from_ && last_ && glm::distance(*last_, *seen.cursor) >= kTravel;
            from_ = last_ = seen.cursor;
            since_ = seen.now;
            return moved;
        }
        last_ = seen.cursor;
        if (glm::distance(*from_, *seen.cursor) < kTravel) return false;
        from_ = seen.cursor;
        since_ = seen.now;
        return true;
    }

    bool controller_, switched_ = false;
    std::array<float, 4> rest_{};
    std::optional<glm::vec2> from_, last_;
    double since_ = 0.0, settled_ = 0.0;
};

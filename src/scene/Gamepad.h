#pragma once

#include <array>

#include <glm/glm.hpp>

// Turns a controller's raw axes and buttons into what the game asks for: sticks
// with a dead zone, buttons that were pressed this frame, and menu steps that
// repeat while held. Knows nothing of GLFW, so it can be tested without a
// controller (see GamepadDevice for where the readings come from).
class Gamepad {
public:
    // In GLFW's gamepad order.
    enum Button {
        A, B, X, Y, LeftBumper, RightBumper, View, Menu, Guide, LeftThumb, RightThumb,
        DpadUp, DpadRight, DpadDown, DpadLeft, RawButtonCount,
        Fire = RawButtonCount,  // the right trigger, once pulled past half way
        Aim,                    // the left, likewise
        ButtonCount
    };
    enum Direction { Up, Down, Left, Right, DirectionCount };

    struct Raw {
        bool connected = false;
        // Left X, left Y, right X, right Y, left trigger, right trigger. Sticks
        // are positive right and down; a trigger rests at -1.
        std::array<float, 6> axes{0, 0, 0, 0, -1, -1};
        std::array<bool, RawButtonCount> buttons{};
    };

    // Call exactly once per frame.
    void update(const Raw& raw, float deltaTime);
    // The next update is from another controller: whatever is held on it counts for nothing until let go.
    void expectHeld() { expectHeld_ = true; }

    bool down(Button button) const { return down_[button]; }
    bool pressed(Button button) const { return down_[button] && !wasDown_[button]; }
    // One step through a menu, from the d-pad or the left stick.
    bool step(Direction direction) const { return steps_[direction]; }
    // -1..1, positive right and up, 0 inside the dead zone.
    glm::vec2 leftStick() const { return left_; }
    glm::vec2 rightStick() const { return right_; }

    bool inUse() const { return inUse_; }  // something is pressed or pushed
    bool disconnected() const { return wasConnected_ && !connected_; }  // this frame

private:
    std::array<bool, ButtonCount> down_{}, wasDown_{}, ignored_{};
    std::array<bool, DirectionCount> held_{}, steps_{};
    std::array<float, DirectionCount> untilRepeat_{};
    glm::vec2 left_{0.0f}, right_{0.0f};
    bool connected_ = false, wasConnected_ = false, inUse_ = false, expectHeld_ = false;
};

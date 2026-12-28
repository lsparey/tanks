#pragma once

#include "Gamepad.h"

struct GLFWwindow;

// Finds a connected controller and reads it through GLFW.
class GamepadDevice {
public:
    // At rest while the window is not focused: unlike keys, a controller keeps
    // reporting to every program.
    Gamepad::Raw read(GLFWwindow* window);
    bool isPlayStation() const { return playStation_; }

private:
    void select(int slot);

    int slot_ = -1;  // GLFW joystick id, -1 for none
    bool playStation_ = false;
    unsigned int unsupported_ = 0;  // bit per slot already reported as unusable
};

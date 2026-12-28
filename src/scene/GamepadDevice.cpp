#include "GamepadDevice.h"

#include <algorithm>
#include <iostream>
#include <iterator>
#include <string_view>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

static_assert(int(Gamepad::RawButtonCount) == GLFW_GAMEPAD_BUTTON_LAST + 1);
static_assert(int(Gamepad::Menu) == GLFW_GAMEPAD_BUTTON_START && int(Gamepad::DpadLeft) == GLFW_GAMEPAD_BUTTON_DPAD_LEFT);

void GamepadDevice::select(int slot) {
    slot_ = slot;
    if (slot < 0) return;
    const char* reported = glfwGetGamepadName(slot);
    const std::string_view name = reported ? reported : "controller";
    playStation_ = false;
    for (std::string_view maker : {"PS3", "PS4", "PS5", "PlayStation", "DualShock", "DualSense", "Sony"})
        playStation_ |= name.find(maker) != std::string_view::npos;
    std::cout << "Controller: " << name << '\n' << std::flush;
}

Gamepad::Raw GamepadDevice::read(GLFWwindow* window) {
    GLFWgamepadstate state{}, chosen{};
    bool connected = false;
    int first = -1, busy = -1;
    for (int slot = GLFW_JOYSTICK_1; slot <= GLFW_JOYSTICK_LAST; ++slot) {
        const unsigned int bit = 1u << slot;
        if (!glfwJoystickPresent(slot)) { unsupported_ &= ~bit; continue; }
        if (!glfwGetGamepadState(slot, &state)) {
            if (!(unsupported_ & bit)) {
                const char* name = glfwGetJoystickName(slot);
                std::cout << "Controller not recognised, ignoring it: " << (name ? name : "unknown") << '\n' << std::flush;
            }
            unsupported_ |= bit;
            continue;
        }
        if (first < 0) first = slot;
        if (busy < 0 && std::find(std::begin(state.buttons), std::end(state.buttons), GLFW_PRESS) != std::end(state.buttons))
            busy = slot;
        if (slot == slot_) { connected = true; chosen = state; }
    }
    // Keep the current controller until it goes away or another one is pressed.
    if (!connected && slot_ >= 0) {
        std::cout << "Controller disconnected\n" << std::flush;
        select(-1);
        return {};  // reported for one frame even when another is ready to take over
    }
    const bool idle = std::find(std::begin(chosen.buttons), std::end(chosen.buttons), GLFW_PRESS) == std::end(chosen.buttons);
    const int wanted = slot_ < 0 ? (busy >= 0 ? busy : first) : (busy >= 0 && idle ? busy : slot_);
    if (wanted != slot_) {
        select(wanted);
        connected = glfwGetGamepadState(slot_, &chosen);
    }

    Gamepad::Raw raw;
    raw.connected = connected;
    if (!connected || !glfwGetWindowAttrib(window, GLFW_FOCUSED)) return raw;
    std::copy(std::begin(chosen.axes), std::end(chosen.axes), raw.axes.begin());
    for (int i = 0; i < Gamepad::RawButtonCount; ++i) raw.buttons[i] = chosen.buttons[i] == GLFW_PRESS;
    return raw;
}

#include "GamepadDevice.h"

#include <algorithm>
#include <iostream>
#include <iterator>
#include <string_view>
#include <utility>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

static_assert(int(Gamepad::RawButtonCount) == GLFW_GAMEPAD_BUTTON_LAST + 1);
static_assert(int(Gamepad::Menu) == GLFW_GAMEPAD_BUTTON_START && int(Gamepad::DpadLeft) == GLFW_GAMEPAD_BUTTON_DPAD_LEFT);
static_assert(GamepadPicker::kSlots == GLFW_JOYSTICK_LAST + 1);

bool GamepadDevice::isPlayStation(int slot) {
    const char* reported = slot < 0 ? nullptr : glfwGetGamepadName(slot);
    const std::string_view name = reported ? reported : "";
    for (std::string_view maker : {"PS3", "PS4", "PS5", "PlayStation", "DualShock", "DualSense", "Sony"})
        if (name.find(maker) != std::string_view::npos) return true;
    return false;
}

int GamepadDevice::connected() const {
    return int(std::count_if(pads_.begin(), pads_.end(), [](const auto& pad) { return pad.present; }));
}

void GamepadDevice::look() {
    for (int slot = 0; slot < GamepadPicker::kSlots; ++slot) {
        const unsigned int bit = 1u << slot;
        Gamepad::Raw& raw = raw_[static_cast<size_t>(slot)];
        raw = {};
        pads_[static_cast<size_t>(slot)] = {};
        if (!glfwJoystickPresent(slot)) { unsupported_ &= ~bit; named_ &= ~bit; continue; }
        GLFWgamepadstate state{};
        if (!glfwGetGamepadState(slot, &state)) {
            if (!(unsupported_ & bit)) {
                const char* name = glfwGetJoystickName(slot);
                std::cout << "Controller not recognised, ignoring it: " << (name ? name : "unknown") << '\n' << std::flush;
            }
            unsupported_ |= bit;
            continue;
        }
        raw.connected = true;
        std::copy(std::begin(state.axes), std::end(state.axes), raw.axes.begin());
        for (int i = 0; i < Gamepad::RawButtonCount; ++i) raw.buttons[i] = state.buttons[i] == GLFW_PRESS;
        pads_[static_cast<size_t>(slot)] = {true, std::find(raw.buttons.begin(), raw.buttons.end(), true) != raw.buttons.end()};
    }
}

void GamepadDevice::shake(GLFWwindow* window, std::array<Rumble::Motors, GamepadPicker::kSlots> wanted) {
    // In Windows's order of bits, from the lowest; 0x0400 and 0x0800 are not used.
    constexpr std::array<std::pair<Gamepad::Button, PadNumbers::Buttons>, 14> kBits = {{
        {Gamepad::DpadUp, 0x0001}, {Gamepad::DpadDown, 0x0002}, {Gamepad::DpadLeft, 0x0004}, {Gamepad::DpadRight, 0x0008},
        {Gamepad::Menu, 0x0010}, {Gamepad::View, 0x0020}, {Gamepad::LeftThumb, 0x0040}, {Gamepad::RightThumb, 0x0080},
        {Gamepad::LeftBumper, 0x0100}, {Gamepad::RightBumper, 0x0200},
        {Gamepad::A, 0x1000}, {Gamepad::B, 0x2000}, {Gamepad::X, 0x4000}, {Gamepad::Y, 0x8000}}};
    PadNumbers::Slots slots;
    for (int slot = 0; slot < GamepadPicker::kSlots; ++slot) {
        if (!pads_[static_cast<size_t>(slot)].present) continue;
        // How GLFW marks those that Windows treats as Xbox controllers: "xinput" in hexadecimal.
        const char* guid = glfwGetJoystickGUID(slot);
        if (!guid || !std::string_view(guid).starts_with("78696e707574")) continue;
        PadNumbers::Buttons held = 0;
        for (const auto& [button, bit] : kBits)
            if (down(slot, button)) held = static_cast<PadNumbers::Buttons>(held | bit);
        slots[static_cast<size_t>(slot)] = held;
    }
    if (!glfwGetWindowAttrib(window, GLFW_FOCUSED)) wanted = {};
    motors_.update(slots, wanted);
}

Gamepad::Raw GamepadDevice::read(GLFWwindow* window, std::optional<int> player) {
    look();
    const int before = picker_.slot(), slot = picker_.pick(pads_, player);
    if (slot < 0) {
        if (before >= 0) std::cout << "Controller disconnected\n" << std::flush;
        return {};
    }
    if (!(named_ & (1u << slot))) {
        const char* name = glfwGetGamepadName(slot);
        std::cout << "Controller: " << (name ? name : "controller") << '\n' << std::flush;
        named_ |= 1u << slot;
    }
    if (glfwGetWindowAttrib(window, GLFW_FOCUSED)) return raw_[static_cast<size_t>(slot)];
    Gamepad::Raw rest;
    rest.connected = true;
    return rest;
}

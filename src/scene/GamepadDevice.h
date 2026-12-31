#pragma once

#include <array>
#include <optional>

#include "ControllerMotors.h"
#include "Gamepad.h"
#include "GamepadPicker.h"

struct GLFWwindow;

// Finds the connected controllers and reads the one to listen to through GLFW.
class GamepadDevice {
public:
    // At rest while the window is not focused: unlike keys, a controller keeps
    // reporting to every program. `player` as in GamepadPicker::pick.
    Gamepad::Raw read(GLFWwindow* window, std::optional<int> player = {});
    bool isPlayStation() const { return isPlayStation(picker_.slot()); }
    static bool isPlayStation(int slot);
    bool passedOn() const { return picker_.passedOn(); }
    int slot() const { return picker_.slot(); }
    // Once a frame, after read: how hard each controller should shake. Still while the window is not focused.
    void shake(GLFWwindow* window, std::array<Rumble::Motors, GamepadPicker::kSlots> wanted);

    // Which controller is whose, when two players have one each.
    void setOwned(GamepadPicker::Owned owned) { picker_.owned = owned; }
    const GamepadPicker::Owned& owned() const { return picker_.owned; }

    // As of the last read.
    int connected() const;
    const GamepadPicker::Pads& pads() const { return pads_; }
    bool down(int slot, Gamepad::Button button) const { return raw_[static_cast<size_t>(slot)].buttons[button]; }

private:
    void look();

    GamepadPicker picker_;
    ControllerMotors motors_;
    GamepadPicker::Pads pads_{};
    std::array<Gamepad::Raw, GamepadPicker::kSlots> raw_{};
    unsigned int unsupported_ = 0, named_ = 0;  // bit per slot already reported, as unusable or in use
};

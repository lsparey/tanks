#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <optional>

#include "GamepadPicker.h"
#include "Rumble.h"

// Which of Windows's numbers (0 to 3) is which of GLFW's controllers, which GLFW does not say. Both count
// in the order they were found, so that is the first guess; with several, what is pressed settles it.
class PadNumbers {
public:
    static constexpr int kPads = 4;
    using Buttons = uint16_t;                                                         // a bit each, as Windows has them
    using Slots = std::array<std::optional<Buttons>, GamepadPicker::kSlots>;          // empty where there is no such controller
    using State = std::function<std::optional<Buttons>(int pad)>;                     // empty when it is not connected

    void update(const Slots& slots, const State& state);
    int of(int slot) const { return slot < 0 ? -1 : numbers_[static_cast<size_t>(slot)]; }
    void forget() { known_ = false; }  // something was plugged in or out

private:
    std::array<int, GamepadPicker::kSlots> numbers_ = [] { std::array<int, GamepadPicker::kSlots> none; none.fill(-1); return none; }();
    std::array<bool, GamepadPicker::kSlots> present_{};
    bool known_ = false;
};

// Shakes controllers. GLFW cannot, so this asks Windows, which only knows how to for Xbox controllers and
// those that pass for one. Elsewhere it does nothing. They stop when this goes.
class ControllerMotors {
public:
    ControllerMotors();
    ~ControllerMotors();
    ControllerMotors(const ControllerMotors&) = delete;
    ControllerMotors& operator=(const ControllerMotors&) = delete;

    // Once a frame. slots: the buttons held on each of GLFW's controllers that Windows can shake.
    void update(const PadNumbers::Slots& slots, const std::array<Rumble::Motors, GamepadPicker::kSlots>& wanted);

private:
    void send(int pad, Rumble::Motors motors);

    PadNumbers numbers_;
    std::array<Rumble::Motors, PadNumbers::kPads> sent_{};
    void* library_ = nullptr;
    void* setState_ = nullptr;
    void* getState_ = nullptr;
};

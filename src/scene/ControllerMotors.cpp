#include "ControllerMotors.h"

#include <cmath>
#include <utility>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <xinput.h>
#endif

void PadNumbers::update(const Slots& slots, const State& state) {
    std::array<bool, GamepadPicker::kSlots> present{};
    int count = 0;
    for (size_t i = 0; i < slots.size(); ++i) count += present[i] = slots[i].has_value();
    if (!known_ || present != present_) {
        // Asking after one that is not there is slow, so only when something has changed.
        known_ = true;
        present_ = present;
        numbers_.fill(-1);
        int pad = 0;
        for (size_t i = 0; i < slots.size(); ++i) {
            if (!present[i]) continue;
            while (pad < kPads && !state(pad)) ++pad;
            if (pad < kPads) numbers_[i] = pad++;
        }
    }
    if (count < 2) return;
    // One is wrong if another number has just what is held on it, and its own has not. Nothing held says
    // nothing, and a button caught as it is let go matches neither.
    for (size_t i = 0; i < slots.size(); ++i) {
        if (!slots[i] || !*slots[i] || numbers_[i] < 0 || state(numbers_[i]) == slots[i]) continue;
        for (size_t j = 0; j < slots.size(); ++j)
            if (j != i && numbers_[j] >= 0 && state(numbers_[j]) == slots[i]) {
                std::swap(numbers_[i], numbers_[j]);
                break;
            }
    }
}

#ifdef _WIN32
namespace {
using SetState = DWORD(WINAPI*)(DWORD, XINPUT_VIBRATION*);
using GetState = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);
}

ControllerMotors::ControllerMotors() {
    const HMODULE library = LoadLibraryExW(L"xinput1_4.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!library) return;
    library_ = library;
    setState_ = reinterpret_cast<void*>(GetProcAddress(library, "XInputSetState"));
    getState_ = reinterpret_cast<void*>(GetProcAddress(library, "XInputGetState"));
}

ControllerMotors::~ControllerMotors() {
    for (int pad = 0; pad < PadNumbers::kPads; ++pad) send(pad, {});
    if (library_) FreeLibrary(static_cast<HMODULE>(library_));
}

void ControllerMotors::send(int pad, Rumble::Motors motors) {
    // In steps, as a wireless controller need not be told of every small change.
    auto step = [](float value) { return std::round(value * 50.0f) / 50.0f; };
    motors = {step(motors.deep), step(motors.sharp)};
    Rumble::Motors& sent = sent_[static_cast<size_t>(pad)];
    if (!setState_ || motors == sent) return;
    XINPUT_VIBRATION vibration{static_cast<WORD>(motors.deep * 65535.0f), static_cast<WORD>(motors.sharp * 65535.0f)};
    if (reinterpret_cast<SetState>(setState_)(static_cast<DWORD>(pad), &vibration) != ERROR_SUCCESS) {
        sent = {};
        numbers_.forget();
        return;
    }
    sent = motors;
}

void ControllerMotors::update(const PadNumbers::Slots& slots, const std::array<Rumble::Motors, GamepadPicker::kSlots>& wanted) {
    if (!setState_ || !getState_) return;
    numbers_.update(slots, [&](int pad) -> std::optional<PadNumbers::Buttons> {
        XINPUT_STATE state{};
        if (reinterpret_cast<GetState>(getState_)(static_cast<DWORD>(pad), &state) != ERROR_SUCCESS) return {};
        return static_cast<PadNumbers::Buttons>(state.Gamepad.wButtons & 0xF3FF);  // without the ones GLFW leaves out
    });
    std::array<Rumble::Motors, PadNumbers::kPads> pads{};
    for (int slot = 0; slot < GamepadPicker::kSlots; ++slot)
        if (const int pad = numbers_.of(slot); pad >= 0) pads[static_cast<size_t>(pad)] = wanted[static_cast<size_t>(slot)];
    for (int pad = 0; pad < PadNumbers::kPads; ++pad) send(pad, pads[static_cast<size_t>(pad)]);
}
#else
ControllerMotors::ControllerMotors() = default;
ControllerMotors::~ControllerMotors() = default;
void ControllerMotors::send(int, Rumble::Motors) {}
void ControllerMotors::update(const PadNumbers::Slots&, const std::array<Rumble::Motors, GamepadPicker::kSlots>&) {}
#endif

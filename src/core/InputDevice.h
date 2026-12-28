#pragma once

// What the player last touched, so that on-screen hints name the right buttons.
enum class InputDevice { Keyboard, Xbox, PlayStation };

struct ButtonNames {
    const char* select;
    const char* back;
    const char* arm;
    const char* help;
    const char* restart;
    const char* move;         // moving between choices in a menu
};

inline const ButtonNames& buttonNames(InputDevice device) {
    static constexpr ButtonNames kNames[] = {
        {"ENTER OR CLICK", "ESC", "V", "H", "N", "UP / DOWN"},
        {"A", "B", "X", "VIEW", "A", "STICK OR D-PAD"},
        {"CROSS", "CIRCLE", "SQUARE", "SHARE", "CROSS", "STICK OR D-PAD"},
    };
    return kNames[static_cast<int>(device)];
}

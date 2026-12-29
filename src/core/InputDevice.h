#pragma once

// What the player last touched, so that on-screen hints name the right buttons.
enum class InputDevice { Keyboard, Xbox, PlayStation };

struct ButtonNames {
    const char* select;
    const char* back;
    const char* arm;
    const char* help;
    const char* restart;
    const char* change;       // settings, once a match is over
    const char* fire;
    const char* move;         // moving between choices in a menu
    const char* mortar;
};

inline const ButtonNames& buttonNames(InputDevice device) {
    static constexpr ButtonNames kNames[] = {
        {"ENTER OR CLICK", "ESC", "V", "H", "N", "M", "SPACE", "UP / DOWN", "T"},
        {"A", "B", "X", "VIEW", "A", "X", "RT", "STICK OR D-PAD", "RB"},
        {"CROSS", "CIRCLE", "SQUARE", "SHARE", "CROSS", "SQUARE", "R2", "STICK OR D-PAD", "R1"},
    };
    return kNames[static_cast<int>(device)];
}

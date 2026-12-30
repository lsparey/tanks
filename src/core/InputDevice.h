#pragma once

// What the player last touched, so that on-screen hints name the right buttons.
enum class InputDevice { Keyboard, Xbox, PlayStation };

struct ButtonNames {
    const char* select;
    const char* back;
    const char* help;
    const char* restart;
    const char* change;       // settings, once a match is over
    const char* fire;
    const char* endTurn;      // held down
    const char* move;         // moving between choices in a menu
};

inline const ButtonNames& buttonNames(InputDevice device) {
    static constexpr ButtonNames kNames[] = {
        {"ENTER OR CLICK", "ESC", "H", "N", "M", "SPACE", "G", "UP / DOWN"},
        {"A", "B", "VIEW", "A", "X", "RT", "B", "STICK OR D-PAD"},
        {"CROSS", "CIRCLE", "SHARE", "CROSS", "SQUARE", "R2", "CIRCLE", "STICK OR D-PAD"},
    };
    return kNames[static_cast<int>(device)];
}

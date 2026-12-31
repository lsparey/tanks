#include "scene/ControllerMotors.h"
#include "scene/Gamepad.h"
#include "scene/GamepadPicker.h"
#include "scene/InputMode.h"
#include "scene/KeyRamp.h"
#include "scene/Steering.h"

#include <cmath>
#include <stdexcept>

void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}

int main() {
    constexpr float kFrame = 1.0f / 60.0f;
    Gamepad pad;
    Gamepad::Raw raw;
    raw.connected = true;

    // At rest, including a worn stick and triggers that have not reported yet.
    raw.axes = {0.15f, -0.18f, -0.19f, 0.1f, -1, -1};
    pad.update(raw, kFrame);
    require(pad.leftStick() == glm::vec2(0.0f) && pad.rightStick() == glm::vec2(0.0f), "Drift is ignored");
    require(!pad.inUse(), "A resting controller is not in use");
    raw.axes[5] = 0;
    pad.update(raw, kFrame);
    require(!pad.down(Gamepad::Fire), "An unread trigger does not fire");

    // Sticks: up is positive, movement starts gently and reaches the full amount.
    raw = {};
    raw.connected = true;
    raw.axes[1] = -1;
    raw.axes[2] = 0.96f;
    pad.update(raw, kFrame);
    require(pad.leftStick() == glm::vec2(0, 1), "Pushing up drives forward at full speed");
    require(pad.rightStick() == glm::vec2(1, 0), "Full speed without quite full travel");
    require(pad.inUse(), "A pushed stick is in use");
    raw.axes[2] = 0.21f;
    pad.update(raw, kFrame);
    require(pad.rightStick().x > 0 && pad.rightStick().x < 0.02f, "No jump at the edge of the dead zone");

    // Trigger: one shot per pull, even while hovering around the threshold.
    raw = {};
    raw.connected = true;
    int shots = 0;
    for (float pull : {-1.0f, 0.0f, 0.3f, 0.1f, 0.3f, 0.0f, 1.0f, -0.5f, 0.3f}) {
        raw.axes[5] = pull;
        pad.update(raw, kFrame);
        shots += pad.pressed(Gamepad::Fire);
    }
    require(shots == 2, "Trigger fires once per pull");

    // Buttons report the frame they go down.
    raw = {};
    raw.connected = true;
    pad.update(raw, kFrame);
    raw.buttons[Gamepad::A] = true;
    pad.update(raw, kFrame);
    require(pad.pressed(Gamepad::A) && pad.down(Gamepad::A), "Button press");
    pad.update(raw, kFrame);
    require(!pad.pressed(Gamepad::A) && pad.down(Gamepad::A), "A held button is pressed once");

    // Menus: a step at once, then repeats after a pause.
    for (bool stick : {false, true}) {
        raw = {};
        raw.connected = true;
        pad.update(raw, kFrame);
        if (stick) raw.axes[1] = 1; else raw.buttons[Gamepad::DpadDown] = true;
        int steps = 0;
        for (int frame = 0; frame < 20; ++frame) { pad.update(raw, kFrame); steps += pad.step(Gamepad::Down); }
        require(steps == 1, "A short push moves one step");
        for (int frame = 0; frame < 40; ++frame) { pad.update(raw, kFrame); steps += pad.step(Gamepad::Down); }
        require(steps >= 5 && steps <= 7, "A held push repeats");
        require(!pad.step(Gamepad::Up), "Only the direction pushed");
    }

    // Each trigger is its own button, and neither chatters around half way.
    raw = {};
    raw.connected = true;
    pad.update(raw, kFrame);
    raw.axes[4] = 1;
    pad.update(raw, kFrame);
    require(pad.pressed(Gamepad::Aim) && !pad.down(Gamepad::Fire), "The left trigger aims and does not fire");
    raw.axes[4] = 0;
    pad.update(raw, kFrame);
    require(pad.down(Gamepad::Aim), "Easing the trigger keeps aiming");
    raw.axes[4] = -1;
    pad.update(raw, kFrame);
    require(!pad.down(Gamepad::Aim), "Letting go stops aiming");

    // Unplugged with everything held: all of it lets go, and it is reported once.
    raw.axes = {1, 1, 1, 1, 1, 1};
    raw.buttons.fill(true);
    pad.update(raw, kFrame);
    raw.connected = false;
    pad.update(raw, kFrame);
    require(pad.disconnected() && !pad.inUse() && !pad.down(Gamepad::Fire) && !pad.down(Gamepad::Aim), "Unplugging releases everything");
    pad.update(raw, kFrame);
    require(!pad.disconnected(), "Unplugging is reported once");

    // Aiming keys: a tap is fine, holding builds up to exactly full speed, and
    // letting go or reversing starts slowly again. The same at any frame rate.
    for (float rate : {30.0f, 60.0f, 144.0f}) {
        KeyRamp ramp;
        float moved = 0, last = 0;
        for (int i = 0; i < int(rate * 0.2f); ++i) moved += ramp.update(1, 1 / rate) / rate;
        require(moved > 0.02f && moved < 0.03f, "A tap moves about an eighth of the full amount");
        for (int i = 0; i < int(rate); ++i) {
            const float speed = ramp.update(1, 1 / rate);
            require(speed >= last && speed <= 1, "Speed only builds while held");
            last = speed;
        }
        require(last == 1, "Full speed after holding");
        require(ramp.update(-1, 1 / rate) == -KeyRamp::kStart, "Reversing starts slowly");
        require(ramp.update(0, 1 / rate) == 0, "Letting go stops at once");
        require(ramp.update(-1, 1 / rate) == -KeyRamp::kStart, "Pressing again starts slowly");
    }
    // Steering left is positive, and so is the hull swinging left.
    require(hullTurn(1, 1, 5) == 1 && hullTurn(1, -1, 0) == -1, "Forwards, the front goes the way you steer");
    require(hullTurn(-1, 1, 0) == -1 && hullTurn(-1, -1, -5) == 1, "In reverse, the back does");
    require(hullTurn(0, 1, 0) == 1 && hullTurn(0, 1, -2) == 1, "With no throttle it pivots as usual");
    require(hullTurn(-1, 1, 5) == 1, "Braking from forward does not swap it");
    require(hullTurn(-.2f, 1, 0) == 1 && hullTurn(-.7f, .7f, 0) == -.7f, "A stick pushed sideways still pivots");

    // Changing hands: what the other player already holds is not a press, but the next one is.
    {
        Gamepad shared;
        Gamepad::Raw held;
        held.connected = true;
        shared.update(held, kFrame);
        held.buttons[Gamepad::A] = held.buttons[Gamepad::DpadUp] = true;
        held.axes[5] = 1;
        shared.expectHeld();
        shared.update(held, kFrame);
        for (int i = 0; i < 90; ++i) {
            require(!shared.down(Gamepad::A) && !shared.down(Gamepad::Fire) && !shared.step(Gamepad::Up),
                    "What is already held does nothing");
            shared.update(held, kFrame);
        }
        held.axes[5] = -1;
        shared.update(held, kFrame);
        held.axes[5] = 1;
        shared.update(held, kFrame);
        require(shared.pressed(Gamepad::Fire) && !shared.down(Gamepad::A), "Pulled again, the trigger fires; the rest wait to be let go");
    }

    // One controller, or several shared: whichever was pressed last.
    {
        GamepadPicker picker;
        GamepadPicker::Pads pads;
        require(picker.pick(pads, 0) == -1, "None");
        pads[3].present = pads[5].present = true;
        require(picker.pick(pads, 0) == 3 && picker.pick(pads, 1) == 3, "The first will do for both players");
        pads[5].pressed = true;
        require(picker.pick(pads, {}) == 5 && !picker.passedOn(), "Pressing the other one takes over");
        pads[3].pressed = true;
        require(picker.pick(pads, {}) == 5, "But not while the first is still held");
        pads[5] = {};
        require(picker.pick(pads, {}) == -1 && picker.pick(pads, {}) == 3, "Its loss is noticed before another takes over");
    }

    // A controller each.
    {
        GamepadPicker picker;
        picker.owned = {2, 4};
        GamepadPicker::Pads pads;
        pads[2].present = pads[4].present = pads[4].pressed = true;
        require(picker.pick(pads, 0) == 2, "Only the player whose turn it is");
        require(picker.pick(pads, 1) == 4 && picker.passedOn(), "Then the other's");
        require(picker.pick(pads, 1) == 4 && !picker.passedOn(), "It is passed on once");
        require(picker.pick(pads, {}) == 4, "Either may press when nobody's turn it is");
        pads[4] = {};
        require(picker.pick(pads, 1) == -1, "Losing it is noticed");
        require(picker.pick(pads, 1) == 2, "The other can stand in");
        pads[2].pressed = true;
        require(picker.pick(pads, 1) == 2 && picker.owned[1] == 4, "Without becoming theirs");
        pads[7].present = pads[7].pressed = true;
        require(picker.pick(pads, 1) == 7 && picker.owned == GamepadPicker::Owned{2, 7}, "One plugged in and pressed is");
        require(picker.pick(pads, 0) == 2 && picker.pick(pads, 1) == 7, "And from then on");
        // Lost during the other player's turn.
        picker.pick(pads, 0);
        pads[7] = {};
        require(picker.pick(pads, 0) == 2 && picker.pick(pads, 1) == -1, "It is missed when its turn comes");
        for (int turn = 0; turn < 3; ++turn)
            require(picker.pick(pads, 1) == 2 && picker.pick(pads, 0) == 2, "But only once, not every turn");
    }

    // Joining.
    {
        ControllerJoin join;
        GamepadPicker::Pads pads;
        std::array<bool, GamepadPicker::kSlots> select{};
        pads[1].present = pads[6].present = true;
        select[6] = true;
        join.update(pads, select);
        join.update(pads, select);
        require(join.joined == GamepadPicker::Owned{6, -1} && !join.complete(), "One controller cannot be both players'");
        select = {};
        select[1] = true;
        join.update(pads, select);
        require(join.complete() && join.joined[1] == 1, "The second to press is player 2");
        pads[6] = {};
        join.update(pads, {});
        require(join.joined == GamepadPicker::Owned{-1, 1}, "Unplugged, it leaves");
    }

    // Vibration.
    {
        Rumble rumble;
        require(rumble.update(kFrame) == Rumble::Motors{}, "Nothing happening, it is still");
        rumble.jolt(Rumble::kShot, 0.3f);
        const auto first = rumble.update(0.1f), later = rumble.update(0.1f);
        require(first == Rumble::kShot && later.deep < first.deep && later.deep > 0, "A jolt is strongest at once, then dies away");
        rumble.update(0.2f);
        require(rumble.update(kFrame) == Rumble::Motors{}, "And ends");
        rumble.jolt({0.2f, 0.9f}, 1);
        rumble.hit(5);
        rumble.blast(0, 2);
        const auto many = rumble.update(kFrame);
        require(many.deep <= 1 && many.sharp <= 1 && many.deep == 1, "Several at once stay within what a motor can do");
        Rumble quiet;
        quiet.blast(200, 1);
        quiet.bump(0.1f);
        require(quiet.update(kFrame) == Rumble::Motors{}, "A distant blast, and leaning on a tree, are not felt");
        Rumble slow, fast;
        slow.bump(1);
        fast.bump(5);
        require(slow.update(0).deep > 0 && fast.update(0).deep > slow.update(0).deep, "Hitting something faster is felt more");
    }

    // Which of Windows's numbers each controller has.
    {
        std::array<std::optional<PadNumbers::Buttons>, PadNumbers::kPads> windows{};
        int asked = 0;
        auto state = [&](int pad) { ++asked; return windows[static_cast<size_t>(pad)]; };
        PadNumbers numbers;
        PadNumbers::Slots slots;
        numbers.update(slots, state);
        require(numbers.of(0) == -1 && numbers.of(-1) == -1, "With none there is nothing to shake");
        windows[2] = 0;
        slots[5] = 0;
        numbers.update(slots, state);
        require(numbers.of(5) == 2, "The only one is the only one");
        asked = 0;
        slots[5] = windows[2] = 0x1000;
        numbers.update(slots, state);
        require(asked == 0, "And is not asked after every frame");
        // A second, which Windows numbers before it but GLFW after.
        windows[0] = 0;
        slots[7] = 0;
        slots[5] = windows[2] = 0;
        numbers.update(slots, state);
        require(numbers.of(5) == 0 && numbers.of(7) == 2, "Two are first taken in order");
        slots[5] = 0x1000;
        numbers.update(slots, state);
        require(numbers.of(5) == 0, "A button caught between two looks changes nothing");
        windows[2] = 0x1000;
        numbers.update(slots, state);
        require(numbers.of(5) == 2 && numbers.of(7) == 0, "What is pressed shows which is which");
        windows[0] = slots[7] = 0x2000;
        numbers.update(slots, state);
        require(numbers.of(5) == 2 && numbers.of(7) == 0, "And it stays so");
        windows[2] = {};
        slots[5] = {};
        numbers.update(slots, state);
        require(numbers.of(5) == -1 && numbers.of(7) == 0, "Unplugged, the other keeps its own");
    }

    // Controller or keyboard and mouse: whichever did something new last.
    {
        InputMode mode;
        Gamepad used;
        Gamepad::Raw now;
        now.connected = true;
        double time = 0;
        glm::vec2 cursor(100);
        auto step = [&](bool key = false, bool mouse = true, bool passedOn = false) {
            time += kFrame;
            used.update(now, kFrame);
            InputMode::Seen seen;
            seen.now = time;
            seen.key = key;
            if (mouse) seen.cursor = cursor;
            seen.passedOn = passedOn;
            mode.update(used, seen);
            return mode.controller();
        };
        require(!step() && !mode.switched(), "It starts with the keyboard");
        now.buttons[Gamepad::A] = true;
        require(step() && mode.switched(), "A button takes the controller");
        require(step() && !mode.switched(), "Which is news once");
        require(!step(true) && mode.switched(), "A key takes the keyboard back");
        require(!step(), "A button still held is not pressed again");
        now.buttons[Gamepad::A] = false;
        require(!step(), "Nor is letting it go");

        now.axes[0] = 1;
        require(step(), "A stick takes the controller");
        cursor.x += 20;
        require(!step(), "The mouse takes it back while the stick is held");
        require(!step(), "And keeps it");
        now.axes[0] = 0;
        require(!step(), "Letting the stick go is not using it");
        now.axes[0] = -1;
        require(step(), "Pushing it again is");
        now.axes[0] = 0;

        cursor.x += 3;
        require(step(), "A knock to the mouse is ignored");
        for (int i = 0; i < 120; ++i) { cursor.x += i % 2 ? 3.0f : -3.0f; require(step(), "However long it trembles"); }
        for (int i = 0; i < 20 && mode.controller(); ++i) { cursor.x += 1; step(); }
        require(!mode.controller(), "Moving it slowly is enough");

        now.axes[0] = 0.27f;  // a worn stick
        require(!step(), "A stick resting off centre is not in use");
        now.axes[0] = 0;
        now.buttons[Gamepad::B] = true;
        step();
        now.buttons[Gamepad::B] = false;
        mode.cursorJumps(time);
        cursor = {700, 20};
        require(step(), "The cursor being put elsewhere is not the player moving it");
        for (int i = 0; i < 30; ++i) step();
        require(mode.controller(), "Nor is it later");
        cursor.x += 50;
        require(step(false, false) && step(), "It does not count while the mouse does nothing");
        cursor.x += 50;
        require(!step(), "It does again afterwards");
        require(step(false, true, true), "A controller handed the turn is in use");
        now.connected = false;
        require(!step(), "Unplugged, there is the keyboard");
        require(InputMode(true).controller(), "It can carry on from the last game");
    }
}

#pragma once

#include <array>
#include <optional>

// Which controller to listen to. Usually whichever was pressed last; but when two players
// have one each, only that of the player whose turn it is. Knows nothing of GLFW, so it can
// be tested without controllers.
class GamepadPicker {
public:
    static constexpr int kSlots = 16;
    struct Pad { bool present = false, pressed = false; };  // any button
    using Pads = std::array<Pad, kSlots>;
    using Owned = std::array<int, 2>;

    Owned owned{-1, -1};  // the slot of each player's own controller; -1 for both when shared

    bool shared() const { return owned[0] < 0 || owned[1] < 0; }
    int slot() const { return slot_; }  // -1 for none
    // The controller changed hands without being pressed, so what is held on it is not new.
    bool passedOn() const { return passedOn_; }

    // `player` is whose turn it is, or nobody when anyone may press. When the controller in use has gone it is
    // -1 for one call, even if another is ready to take over, so that the loss is noticed.
    int pick(const Pads& pads, std::optional<int> player) {
        passedOn_ = false;
        auto present = [&](int i) { return i >= 0 && pads[static_cast<size_t>(i)].present; };
        auto pressed = [&](int i) { return present(i) && pads[static_cast<size_t>(i)].pressed; };
        if (player && !shared()) {
            int& mine = owned[static_cast<size_t>(*player)];
            bool& missing = missing_[static_cast<size_t>(*player)];  // and already reported
            const int others = owned[static_cast<size_t>(1 - *player)];
            if (present(mine)) {
                missing = false;
                passedOn_ = slot_ != mine;
                return slot_ = mine;
            }
            if (!missing) {
                missing = true;
                return slot_ = -1;
            }
            // Plugged in again, perhaps elsewhere: a button on it says whose it is.
            for (int i = 0; i < kSlots; ++i)
                if (i != others && pressed(i)) {
                    missing = false;
                    return slot_ = mine = i;
                }
            // Until then they can share the one that is left.
        }
        if (slot_ >= 0 && !present(slot_)) return slot_ = -1;
        int first = -1, busy = -1;
        for (int i = kSlots - 1; i >= 0; --i) {
            if (present(i)) first = i;
            if (pressed(i)) busy = i;
        }
        // Keep the current one until another is pressed.
        if (slot_ < 0) slot_ = busy >= 0 ? busy : first;
        else if (busy >= 0 && !pressed(slot_)) slot_ = busy;
        return slot_;
    }

private:
    int slot_ = -1;
    std::array<bool, 2> missing_{};
    bool passedOn_ = false;
};

// Two players each pressing a button to say which controller is theirs.
struct ControllerJoin {
    GamepadPicker::Owned joined{-1, -1};

    // `select` is each controller's button going down.
    void update(const GamepadPicker::Pads& pads, const std::array<bool, GamepadPicker::kSlots>& select) {
        for (int& slot : joined)
            if (slot >= 0 && !pads[static_cast<size_t>(slot)].present) slot = -1;
        for (int i = 0; i < GamepadPicker::kSlots; ++i) {
            if (!select[static_cast<size_t>(i)] || !pads[static_cast<size_t>(i)].present || i == joined[0] || i == joined[1]) continue;
            if (joined[0] < 0) joined[0] = i;
            else if (joined[1] < 0) joined[1] = i;
        }
    }
    bool complete() const { return joined[0] >= 0 && joined[1] >= 0; }
};

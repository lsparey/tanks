#pragma once

#include "../scene/MatchState.h"

// Two people at one screen: whose view it shows. It stays with one until their turn is
// over and there is no more to see, then goes straight to the other's tank. With one
// player the view never changes.
struct HandOver {
    CombatantId viewer = CombatantId::Player;
    bool watching = false;  // the turn has passed, but not yet the view
    float seconds = 0.0f;   // of that

    static constexpr float kWatchSeconds = 2.5f;  // to see where the last shell fell
    static constexpr float kQuietSeconds = 0.5f;  // when none was fired

    void start(CombatantId first) { viewer = first, watching = false, seconds = 0.0f; }
    // `fired`: the viewer's turn had a shell in it. True when the view has just changed hands.
    bool update(CombatantId active, bool over, bool fired, float deltaTime) {
        if (over || active == viewer) {  // after the last shell both may look
            watching = false;
            return false;
        }
        if (!watching) seconds = 0.0f;
        watching = true;
        seconds += deltaTime;
        if (seconds < (fired ? kWatchSeconds : kQuietSeconds)) return false;
        start(active);
        return true;
    }
};

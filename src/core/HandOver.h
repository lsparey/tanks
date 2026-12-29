#pragma once

#include "../scene/MatchState.h"

// Two people at one screen: whose view it shows, and the curtain between their turns that
// keeps either from seeing where the other hides. With one player the view never changes.
struct HandOver {
    enum class Stage { Playing, Watching, Covered };
    CombatantId viewer = CombatantId::Player;
    Stage stage = Stage::Playing;
    float seconds = 0.0f;  // in this stage

    static constexpr float kWatchSeconds = 2.5f;     // to see where the last shell fell
    static constexpr float kLeastCoverSeconds = 0.4f;  // so that a stray press does not lift it

    void start(CombatantId first) { viewer = first, stage = Stage::Covered, seconds = 0.0f; }
    // `ready` is a new press of the button on the curtain. True when the view has just
    // changed hands, behind the curtain.
    bool update(CombatantId active, bool over, bool ready, float deltaTime) {
        seconds += deltaTime;
        if (over) {  // both may look
            stage = Stage::Playing;
        } else if (stage == Stage::Covered) {
            if (ready && seconds >= kLeastCoverSeconds) stage = Stage::Playing;
        } else if (active == viewer) {
            stage = Stage::Playing;
        } else if (stage == Stage::Playing) {
            stage = Stage::Watching;
            seconds = 0.0f;
        } else if (seconds >= kWatchSeconds) {
            start(active);
            return true;
        }
        return false;
    }
    bool covered() const { return stage == Stage::Covered; }
};

#include "core/HandOver.h"

#include <stdexcept>

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

int main() {
    const auto one = CombatantId::Player, two = CombatantId::Opponent;
    constexpr float kFrame = 1 / 60.f;
    HandOver h;
    h.start(one);
    require(h.covered() && !h.update(one, false, true, kFrame) && h.covered(), "A press at once does not lift the curtain");
    for (int i = 0; i < 600; ++i) h.update(one, false, false, kFrame);
    require(h.covered(), "It waits for as long as it takes");
    h.update(one, false, true, kFrame);
    require(!h.covered() && h.viewer == one, "A press lifts it");
    for (int i = 0; i < 600; ++i) require(!h.update(one, false, true, kFrame) && !h.covered(), "Nothing changes during a turn");

    // The turn passes: a moment to watch, then the curtain, and only then the other's view.
    float watched = 0;
    while (!h.update(two, false, true, kFrame)) {
        require(h.viewer == one && !h.covered(), "The view does not change before the curtain is down");
        watched += kFrame;
        require(watched < 5, "The curtain comes down");
    }
    require(h.viewer == two && h.covered(), "The view changes behind the curtain");
    require(watched > HandOver::kWatchSeconds - .1f, "There is time to see the shot land");
    for (int i = 0; i < 60; ++i) h.update(two, false, false, kFrame);
    h.update(two, false, true, kFrame);
    require(!h.covered() && h.viewer == two, "The second player's turn");

    // A shell that ends the match leaves the view alone, with no curtain.
    for (int i = 0; i < 600; ++i) require(!h.update(two, true, false, kFrame) && !h.covered() && h.viewer == two, "No curtain at the end");
}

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
    require(h.viewer == one && !h.watching, "The first turn starts at once");
    for (int i = 0; i < 600; ++i) require(!h.update(one, false, true, kFrame) && !h.watching && h.viewer == one, "Nothing changes during a turn");

    // The turn passes: a moment to watch, then the other's turn with nothing to press.
    const auto pass = [&](CombatantId from, CombatantId to, bool fired) {
        float watched = 0;
        while (!h.update(to, false, fired, kFrame)) {
            require(h.viewer == from && h.watching, "The view stays while there is something to see");
            watched += kFrame;
            require(watched < 5, "The view passes on by itself");
        }
        require(h.viewer == to && !h.watching, "The other player's turn has started");
        return watched;
    };
    require(pass(one, two, true) > HandOver::kWatchSeconds - .1f, "There is time to see the shot land");
    require(pass(two, one, false) < HandOver::kQuietSeconds + .1f, "With no shot there is nothing to wait for");
    require(pass(one, two, true) > HandOver::kWatchSeconds - .1f, "Each wait is a whole one");

    // A shell that ends the match leaves the view alone.
    h.update(one, false, true, kFrame);
    for (int i = 0; i < 600; ++i) require(!h.update(one, true, true, kFrame) && !h.watching && h.viewer == two, "The view stays at the end");
}

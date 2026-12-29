#include "scene/Sighting.h"

#include <stdexcept>

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

int main() {
    Sighting sighting;
    bool clear = false;
    int looks = 0;
    auto run = [&](float x) {
        for (int i = 0; i < 12; ++i) sighting.update({x, 0, 0}, {1, 0, 0}, 1.f / 60, [&] { ++looks; return clear; });
    };
    run(1);
    require(!sighting.known(), "Nothing is known before the opponent is seen");
    clear = true;
    run(2);
    require(sighting.known() && sighting.known()->inView && sighting.known()->position.x == 2, "It is known while in view");
    looks = 0;
    for (int i = 0; i < 60; ++i) sighting.update({float(i), 0, 0}, {0, 0, 1}, 1.f / 60, [&] { ++looks; return true; });
    require(looks <= 11 && looks >= 8, "The line is checked about ten times a second");
    require(sighting.known()->position.x == 59 && sighting.known()->forward.z == 1, "The marker still moves every frame");
    clear = false;
    run(60);
    const float last = sighting.known()->position.x;
    run(80);
    require(!sighting.known()->inView && sighting.known()->position.x == last && last <= 60, "Out of view it stays where last seen");
    clear = true;
    run(90);
    require(sighting.known()->inView && sighting.known()->position.x == 90, "Seen again, it catches up");

    clear = false;
    run(95);
    sighting.reveal({100, 0, 0}, {0, 0, 1});
    run(120);
    require(!sighting.known()->inView && sighting.known()->position.x == 100, "Firing shows where it was, not where it goes");
    Sighting unseen;
    unseen.reveal({5, 0, 0}, {1, 0, 0});
    require(unseen.known() && !unseen.known()->inView, "Even if it was never seen");
}

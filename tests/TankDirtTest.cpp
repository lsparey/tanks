#include "scene/TankDirt.h"

#include <stdexcept>

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

int main() {
    const TankDirt::Ground turf{0.03f, 0.4f, 0}, bog{1, 0, 0}, bare{0, 1, 0}, ford{0, 0, 0.7f};
    // Both tracks, in steps of a frame.
    auto drive = [](TankDirt dirt, TankDirt::Ground ground, float metres, float churn = 0) {
        for (float m = 0; m < metres; m += 0.1f) dirt.drive(ground, 0.1f, churn), dirt.drive(ground, 0.1f, churn);
        return dirt;
    };
    constexpr float kTurn = 40;  // what the fuel for a turn covers

    const TankDirt one = drive({}, turf, kTurn), match = drive({}, turf, kTurn * 5), roam = drive({}, turf, 5000);
    require(one.mud > 0.18f && one.mud < 0.35f, "A turn on turf shows");
    require(match.mud > one.mud * 1.8f && match.mud < 0.56f, "A match shows plainly");
    require(roam.mud < 0.6f && roam.dust <= 0.41f, "Turf never buries it");
    require(drive({}, bog, kTurn).mud > 0.6f, "Boggy ground is soon all over it");
    require(drive({}, bog, 5000).mud <= 1, "Never more than all");
    require(drive({}, turf, kTurn, 1).mud > one.mud * 1.4f, "Slewing digs in");
    require(drive({}, bare, kTurn).dust > one.dust * 2, "Bare ground is dusty");

    const TankDirt washed = drive(drive({}, bog, 100), ford, 20);
    require(washed.mud < 0.25f && washed.wet > 0.95f, "A ford washes it");
    require(drive(washed, turf, 10).mud > drive({washed.mud, 0, 0}, turf, 10).mud, "Wet, it picks up more");
    require(drive(washed, bare, kTurn).dust < 0.05f, "And no dust");
    TankDirt dry = washed;
    dry.dry(TankDirt::kDrySeconds * 3);
    require(dry.wet < 0.06f && dry.mud == washed.mud, "The water dries and the mud stays");

    TankDirt moved;
    moved.drive(bog, 200, 1);
    require(moved.mud < 0.05f, "Being put somewhere else is not driving there");
}

#include "scene/ArmourHit.h"
#include "scene/Mortar.h"

#include <cmath>
#include <stdexcept>

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

int main() {
    using namespace ArmourHit;
    // Seven metres long, three and a half wide, facing +z, standing on a hill.
    Hull hull{{10, 5, -20}, {0, 1}, 1.75f, 1.75f, 2.4f};
    auto at = [&](float across, float up, float along, float multiplier = 1) {
        return assess(hull, hull.position + glm::vec3(across, up, along), 4.5f, multiplier);
    };
    auto near = [](float a, float b) { return std::abs(a - b) < 1e-4f; };
    require(near(hull.length(), 7), "Length includes both ends");

    require(at(0, 1, 3.5f).zone == Zone::Front && near(at(0, 1, 3.5f).damage, .5f), "The front takes half damage");
    require(at(1.75f, 2, 0).zone == Zone::Side && near(at(1.75f, 2, 0).damage, 1), "The side takes full damage");
    require(at(0, 1, -3.5f).zone == Zone::Rear && near(at(0, 1, -3.5f).damage, 1.5f), "The rear takes half as much again");
    require(at(-1.75f, 2, 0).zone == Zone::Side, "Both sides are sides");
    require(at(1.7f, 1, -1.7f).zone == Zone::Side, "Behind the middle of the side is still the side");

    require(at(1.75f, .5f, 0).tracks && !at(1.75f, 2, 0).tracks, "Only a low hit damages the tracks");
    require(!at(0, .5f, 3.5f).tracks && !at(0, .5f, -3.5f).tracks, "Only from the side");
    const Hit blast = at(1.75f + 2.25f, 0, 0);
    const Hit roof = assessMortar(hull, hull.position + glm::vec3(0, 2, -3.5f), 4.5f, .75f), front = assessMortar(hull, hull.position + glm::vec3(0, 2, 3.5f), 4.5f, .75f);
    require(roof.direct && !roof.tracks && roof.zone == Zone::Top && near(roof.damage, .75f) && near(front.damage, .75f),
            "A mortar does the same to the front and the rear");
    require(assessMortar(hull, hull.position, Mortar::kBlastRadius, 2 * Mortar::kDamage).damage >= 3 &&
            assessMortar(hull, hull.position + glm::vec3(2, 0, 0), Mortar::kBlastRadius, 2 * Mortar::kDamage).damage < 3 &&
            assessMortar(hull, hull.position, Mortar::kBlastRadius, Mortar::kDamage).damage < 2,
            "A mortar with More Damage destroys a tank, but only with a direct hit");
    require(near(assessMortar(hull, hull.position + glm::vec3(4, 0, 0), 4.5f, .75f).damage, .375f), "And half as much half a blast away");
    require(!blast.direct && !blast.tracks && near(blast.damage, .5f), "A blast beside it does part of the damage and spares the tracks");
    require(at(1.75f + 4.5f, 0, 0).damage == 0 && at(30, 0, 0).damage == 0, "Too far away does nothing");

    require(near(at(0, 1, -3.5f, 2).damage, kMostDamage) && kMostDamage < 3, "One shell cannot destroy an undamaged tank");
    require(near(at(1.75f, 2, 0, 2).damage, 2), "More Damage doubles a side hit");

    // Turning the tank turns its armour.
    hull.axis = {1, 0};
    require(at(3.5f, 1, 0).zone == Zone::Front && at(-3.5f, 1, 0).zone == Zone::Rear && at(0, 2, 1.75f).zone == Zone::Side,
            "Zones follow the way the tank faces");
}

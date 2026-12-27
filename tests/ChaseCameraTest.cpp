#include "scene/ChaseCamera.h"
#include "scene/LeafVolume.h"

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
}

int main() {
    const glm::vec3 tank(0), back(0, 0, 1);
    const ChaseCamera::Place usual;
    ChaseCamera::Surroundings open{[](float, float) { return 0.0f; }, [](glm::vec3) { return 0.0f; },
                                   [](glm::vec3, glm::vec3) { return 0.0f; }};
    auto settle = [&](ChaseCamera& camera, const ChaseCamera::Surroundings& world) {
        ChaseCamera::Place place;
        for (int i = 0; i < 240; ++i) place = camera.update(world, tank, back, usual, 1, 1.f / 60);
        return place;
    };
    ChaseCamera camera;
    auto place = camera.update(open, tank, back, usual, 1, 1.f / 60);
    require(place.distance == usual.distance && place.height == usual.height, "In the open the view is the usual one");

    // Branches from 2 m up, over the camera and the tank: it goes beneath them.
    auto wood = open;
    wood.leaves = [](glm::vec3 p) { return p.y > 2 && p.y < 6 ? 4.0f : 0.0f; };
    const float before = ChaseCamera::obstruction(wood, tank, ChaseCamera::eye(tank, back, usual));
    float last = usual.height;
    for (int i = 0; i < 60; ++i) {
        place = camera.update(wood, tank, back, usual, 1, 1.f / 60);
        require(std::abs(place.height - last) < .1f, "It moves without a jump");
        last = place.height;
    }
    place = settle(camera, wood);
    require(place.height < 2, "It ducks under branches");
    require(ChaseCamera::obstruction(wood, tank, ChaseCamera::eye(tank, back, place)) < .3f * before, "That clears the view");
    place = settle(camera, open);
    require(std::abs(place.height - usual.height) < .01f && std::abs(place.distance - usual.distance) < .01f, "It returns afterwards");

    // At the start there is nothing to ease from.
    camera.reset();
    require(camera.update(wood, tank, back, usual, 1, 1.f / 60).height < 2, "It starts in a clear place");

    camera.reset();
    require(camera.update(wood, tank, back, usual, 2.2f, 1.f / 60).height >= 2.2f, "It keeps to the least useful height");

    // A bank behind the tank, and a wall across the view.
    auto bank = open;
    bank.ground = [](float, float z) { return std::max(0.0f, (z - 3) * 1.1f); };
    camera.reset();
    place = settle(camera, bank);
    glm::vec3 eye = ChaseCamera::eye(tank, back, place);
    require(eye.y >= bank.ground(eye.x, eye.z) + .69f, "It stays above rising ground");
    require(ChaseCamera::obstruction(bank, tank, eye) < 1, "The bank does not hide the tank");
    auto wall = open;
    wall.solid = [](glm::vec3 from, glm::vec3 to) { return (from.z - 6) * (to.z - 6) < 0 ? 1.0f : 0.0f; };
    camera.reset();
    require(settle(camera, wall).distance < 6, "It comes in front of a wall");

    // Trunks passing behind as it turns: narrow, and not worth moving for each one.
    auto grove = open;
    int passing = 0;
    grove.solid = [&](glm::vec3, glm::vec3) { return passing % 40 < 6 ? 0.12f : 0.0f; };
    camera.reset();
    for (passing = 10; passing < 400; ++passing) {
        place = camera.update(grove, tank, back, usual, 1, 1.f / 60);
        require(std::abs(place.distance - usual.distance) < .5f && std::abs(place.height - usual.height) < .5f, "Trunks do not make it wander");
    }

    LeafVolume leaves;
    require(leaves.at({0, 1, 0}) == 0, "An empty volume has no leaves");
    leaves.addTriangle({1, 1, 1}, {1.1f, 1, 1}, {1, 1.1f, 1});
    require(leaves.at({1.03f, 1.03f, 1}) > 0 && leaves.at({2, 1, 1}) == 0, "Leaves are where they were put");
    leaves.addTriangle({90, 0, 0}, {91, 0, 0}, {90, 1, 0});
    require(leaves.at({90, 0, 0}) == 0, "Leaves outside are ignored");
    std::cout << "Chase camera checks passed\n";
}

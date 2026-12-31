#pragma once

#include <array>
#include <set>
#include <string>
#include <vector>

#include "../io/ModelLoader.h"

// CPU-only rig construction and kinematics, shared by the tank and tests.
namespace RunningGear {
struct Path {
    std::vector<glm::vec2> points; // (Z,Y), CCW: bottom run goes toward +Z
    std::vector<double> lengths;
    double perimeter = 0;
    glm::mat4 frame(double distance, float x) const;
};
Path closedPath(std::vector<glm::vec2> points);
Path beltPath(const ModelLoader::Part& belt);
double wrap(double value, double period);
double signedTravel(double longitudinalTravel, double yawTravel, double localX);

struct Placement {
    unsigned side = 0; // 0 negative X, 1 positive X
    glm::vec3 centre{0};
    float radius = 0;
    double phase = 0; // distance around belt for shoes
};
struct Batch {
    ModelLoader::Part mesh;
    std::vector<Placement> placements;
    bool shoes = false;
    size_t authored = 0; // of a shoe's vertices; the rest are the length of belt it carries
};
struct Rig {
    std::array<Path,2> paths;
    std::array<float,2> trackX{};
    std::vector<Batch> batches;
    std::set<std::string> movingNames;
    // Separate bounded phases preserve both wheel angle and shoe distance
    // without accumulating large float translations in long sessions.
    struct Phases {
        std::array<double,2> belt{}, road{}, end{};
        // How far the ground has pushed each road wheel up from where it was modelled, or
        // let it down, front to back.
        std::array<std::array<float,6>,2> lift{};
        float slack = 0; // sag of the top run while the wheels are level
    };
    static constexpr float kTravel = .09f; // either way
    Phases phases;
    bool enabled() const { return !batches.empty(); }
    // slip: how much further each track runs than the ground it covers.
    void advance(double longitudinalTravel, double yawTravel, std::array<double,2> slip = {});
    // The track as it runs under the wheels where they are, taking up slack along the top.
    Path shaped(unsigned side, const Phases& at) const;
    std::vector<std::vector<glm::mat4>> transforms(const glm::mat4& hull) const { return transforms(hull, phases); }
    std::vector<std::vector<glm::mat4>> transforms(const glm::mat4& hull, const Phases& at) const;
};
// Only the complete, named refined-model rig is animated. Legacy exports
// without that layout stay rigid, with no guessed part removal.
Rig extract(const ModelLoader::Result& model);
} // namespace RunningGear

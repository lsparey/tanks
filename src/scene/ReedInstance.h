#pragma once

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

// A decorative clump of waterside reeds (PlantGeometry::reeds). Not in the
// ray-traced scene: there can be many. They cast shadows through the
// tree shadow map instead.
struct ReedInstance {
    glm::vec3 position;
    float yaw = 0.0f;
    float scale = 1.0f;
    int meshVariant = 0;
    int lod = 0;  // level of detail last drawn, for hysteresis

    glm::mat4 worldMatrix() const {
        glm::mat4 m = glm::translate(glm::mat4(1.0f), position);
        m = glm::rotate(m, yaw, glm::vec3(0.0f, 1.0f, 0.0f));
        return glm::scale(m, glm::vec3(scale));
    }
};

// Nettles, thistles, docks and ferns (PlantGeometry::weed), placed and drawn
// the same way.
using WeedInstance = ReedInstance;
// Water lilies, placed at the surface.
using LilyInstance = ReedInstance;

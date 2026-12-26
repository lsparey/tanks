#pragma once

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

// A purely decorative, static shrub placement -- same shape as TreeInstance/
// RockInstance (position/yaw/scale/meshVariant + worldMatrix()), just for
// PlantGeometry::shrub's bushes instead of trees/rocks. Deliberately
// NOT added to the ray-traced TLAS (see Application::gatherRayTracingInstances'
// comment on debris/track marks for the same reasoning) -- there are meant
// to be a lot of these scattered around, and individually shadow-casting
// each one isn't worth the TLAS churn. They cast shadows through the tree
// shadow map instead.
struct ShrubInstance {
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

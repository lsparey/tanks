#include "Camera.h"

#include <cmath>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <glm/gtc/matrix_transform.hpp>

#include "Gamepad.h"
#include "InputManager.h"

namespace {
constexpr float kStickLookSpeed = 100.0f;  // degrees/s with the stick fully over
}

Camera::Camera(glm::vec3 position, float yawDegrees, float pitchDegrees)
    : position_(position), yawDegrees_(yawDegrees), pitchDegrees_(pitchDegrees) {
    updateBasisVectors();
}

void Camera::update(const InputManager& input, const Gamepad& pad, float deltaTime) {
    glm::vec2 delta = input.mouseDelta();
    yawDegrees_ += delta.x * mouseSensitivity_;
    pitchDegrees_ -= delta.y * mouseSensitivity_;
    yawDegrees_ += pad.rightStick().x * kStickLookSpeed * deltaTime;
    pitchDegrees_ += pad.rightStick().y * kStickLookSpeed * deltaTime;
    pitchDegrees_ = glm::clamp(pitchDegrees_, -89.0f, 89.0f);
    updateBasisVectors();

    // Arrow keys, not WASD: WASD drives the tank once Tank::update exists
    // (from M6 onward), so free-fly movement uses a disjoint key set.
    float velocity = moveSpeed_ * deltaTime;
    if (input.isKeyDown(GLFW_KEY_UP)) position_ += front_ * velocity;
    if (input.isKeyDown(GLFW_KEY_DOWN)) position_ -= front_ * velocity;
    if (input.isKeyDown(GLFW_KEY_LEFT)) position_ -= right_ * velocity;
    if (input.isKeyDown(GLFW_KEY_RIGHT)) position_ += right_ * velocity;
    if (input.isKeyDown(GLFW_KEY_SPACE)) position_ += up_ * velocity;
    if (input.isKeyDown(GLFW_KEY_LEFT_CONTROL)) position_ -= up_ * velocity;
    position_ += (front_ * pad.leftStick().y + right_ * pad.leftStick().x) * velocity;
    if (pad.down(Gamepad::RightBumper)) position_ += up_ * velocity;
    if (pad.down(Gamepad::LeftBumper)) position_ -= up_ * velocity;
}

void Camera::followTarget(glm::vec3 targetPosition, glm::vec3 targetForward, float distance,
                           float height) {
    glm::vec3 worldUp(0.0f, 1.0f, 0.0f);
    position_ = targetPosition - targetForward * distance + worldUp * height;
    glm::vec3 lookAt = targetPosition + worldUp * 1.0f;
    front_ = glm::normalize(lookAt - position_);
    right_ = glm::normalize(glm::cross(front_, worldUp));
    up_ = glm::normalize(glm::cross(right_, front_));
}

void Camera::followAimTarget(glm::vec3 targetPosition, glm::vec3 aimPoint, float distance,
                             float height) {
    glm::vec3 worldUp(0.0f, 1.0f, 0.0f);
    glm::vec3 targetToAim = aimPoint - targetPosition;
    glm::vec3 horizontalAim(targetToAim.x, 0.0f, targetToAim.z);
    float horizontalLength = glm::length(horizontalAim);
    if (horizontalLength < 1e-5f) horizontalAim = front_;
    else horizontalAim /= horizontalLength;

    position_ = targetPosition - horizontalAim * distance + worldUp * height;
    front_ = glm::normalize(aimPoint - position_);
    right_ = glm::normalize(glm::cross(front_, worldUp));
    up_ = glm::normalize(glm::cross(right_, front_));
}

void Camera::setPose(glm::vec3 position, glm::vec3 front) {
    position_ = position;
    front_ = glm::normalize(front);
    glm::vec3 worldUp(0.0f, 1.0f, 0.0f);
    right_ = glm::normalize(glm::cross(front_, worldUp));
    up_ = glm::normalize(glm::cross(right_, front_));
    pitchDegrees_ = glm::degrees(std::asin(glm::clamp(front_.y, -1.0f, 1.0f)));
    yawDegrees_ = glm::degrees(std::atan2(front_.z, front_.x));
}

glm::mat4 Camera::viewMatrix() const {
    return glm::lookAt(position_, position_ + front_, up_);
}

glm::mat4 Camera::projMatrix(float aspect) const {
    // Reaches the far side of the surrounding hills (TerrainSurround's
    // kOuterRadius, ~770 from a corner of the play area) and keeps the sky,
    // drawn at 0.99999 of clip depth (~910 units here), behind them.
    return glm::perspective(glm::radians(fovDegrees_), aspect, 0.1f, 1000.0f);
}

void Camera::updateBasisVectors() {
    glm::vec3 front;
    front.x = std::cos(glm::radians(yawDegrees_)) * std::cos(glm::radians(pitchDegrees_));
    front.y = std::sin(glm::radians(pitchDegrees_));
    front.z = std::sin(glm::radians(yawDegrees_)) * std::cos(glm::radians(pitchDegrees_));
    front_ = glm::normalize(front);
    right_ = glm::normalize(glm::cross(front_, glm::vec3(0.0f, 1.0f, 0.0f)));
    up_ = glm::normalize(glm::cross(right_, front_));
}

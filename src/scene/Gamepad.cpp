#include "Gamepad.h"

#include <algorithm>
#include <cmath>

namespace {
// A worn stick rests well off centre, and in a match any drift would burn fuel.
constexpr float kDeadZone = 0.2f;
constexpr float kFullTravel = 0.95f;  // many sticks never quite reach 1
// Apart, so that a trigger or stick hovering at the threshold acts once.
constexpr float kPress = 0.6f, kRelease = 0.4f;
constexpr float kRepeatDelay = 0.4f, kRepeatInterval = 0.12f;

// Each axis has its own dead zone, so pushing the gun sideways does not also
// raise it.
float stickAxis(float value) {
    const float travel = std::clamp((std::abs(value) - kDeadZone) / (kFullTravel - kDeadZone), 0.0f, 1.0f);
    return std::copysign(travel, value);
}
bool pastThreshold(float value, bool wasDown) { return value > (wasDown ? kRelease : kPress); }
}  // namespace

void Gamepad::update(const Raw& raw, float deltaTime) {
    wasConnected_ = connected_;
    connected_ = raw.connected;
    const Raw now = raw.connected ? raw : Raw{};

    wasDown_ = down_;
    std::copy(now.buttons.begin(), now.buttons.end(), down_.begin());
    down_[Fire] = pastThreshold(now.axes[5] * 0.5f + 0.5f, wasDown_[Fire] || ignored_[Fire] || expectHeld_);
    down_[Aim] = pastThreshold(now.axes[4] * 0.5f + 0.5f, wasDown_[Aim] || ignored_[Aim] || expectHeld_);
    for (int i = 0; i < ButtonCount; ++i) {
        ignored_[i] = down_[i] && (ignored_[i] || expectHeld_);
        if (ignored_[i]) down_[i] = false;
        if (expectHeld_) wasDown_[i] = false;  // nor was anything just let go
    }
    left_ = {stickAxis(now.axes[0]), stickAxis(-now.axes[1])};
    right_ = {stickAxis(now.axes[2]), stickAxis(-now.axes[3])};

    const std::array<float, DirectionCount> push{left_.y, -left_.y, -left_.x, left_.x};
    constexpr std::array<Button, DirectionCount> kDpad{DpadUp, DpadDown, DpadLeft, DpadRight};
    for (int i = 0; i < DirectionCount; ++i) {
        const bool was = held_[i];
        held_[i] = down_[kDpad[i]] || pastThreshold(push[i], was);
        steps_[i] = held_[i] && !was && !expectHeld_;
        if (steps_[i] || expectHeld_) {
            untilRepeat_[i] = kRepeatDelay;
        } else if (held_[i] && (untilRepeat_[i] -= deltaTime) <= 0.0f) {
            steps_[i] = true;
            untilRepeat_[i] = kRepeatInterval;
        }
    }

    expectHeld_ = false;

    inUse_ = left_ != glm::vec2(0.0f) || right_ != glm::vec2(0.0f) ||
             std::find(down_.begin(), down_.end(), true) != down_.end();
}

#pragma once

// Which way to swing the hull (positive left) for a driver steering `turn`. In reverse the
// back of the tank goes the way they steer, as a car's does, so the hull swings the other way.
inline float hullTurn(float throttle, float turn, float forwardSpeed) {
    // Braking from forward is not reversing yet. Nor is a stick pushed sideways to turn on
    // the spot, when it is a little below level.
    constexpr float kStillForward = 0.5f, kBelowLevel = 0.35f;
    const float sideways = turn < 0.0f ? -turn : turn;
    const bool reversing = throttle < -kBelowLevel * sideways && forwardSpeed < kStillForward;
    return reversing ? -turn : turn;
}

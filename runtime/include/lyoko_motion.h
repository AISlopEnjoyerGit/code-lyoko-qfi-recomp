#pragma once

#include "motion_trick_detector.h"

#include <cstdint>

// What Lyoko's Wii Remote gestures become on a gamepad: aiming, swings and rolling the remote,
// from the pad's own motion sensors (DualSense, DualShock 4, Switch) or from buttons and sticks.
namespace LyokoMotion {

using Direction = MotionTrick::Direction;

struct Sample {
    float aimX = 0.0f; // pointer movement since the last sample, in half pictures; right and down
    float aimY = 0.0f;
    bool aiming = false;    // the pad is being turned on purpose
    bool recenter = false;  // right stick pressed
    bool minus = false;     // Back / Create / touchpad
    bool guard = false;     // LB / L1, unless it is bound to something else
    Direction flick = Direction::None;
    float roll = 0.0f; // degrees clockwise, 0 without an accelerometer
};

void Install();

// Reads the gamepad on this port; dt is the time since the port's previous sample.
Sample Poll(uint32_t port, float dt);

// Yumi's tightrope: the game is reading the remote's roll right now
bool Balancing() noexcept;
// Odd's wall-to-wall jump (0x800AB58C): clinging to a wall waiting for a horizontal swing + A (or Z)
bool WallJumping() noexcept;
bool WallJumpUsesZ() noexcept;

} // namespace LyokoMotion

#pragma once

#include <cstddef>
#include <cstdint>

// per-frame player input, deterministic mode
namespace FrameInput {

constexpr size_t kSlots = 4;

struct Input {
    uint16_t buttons = 0;
    uint8_t present = 0;
    uint8_t shake = 0; // bit 0 remote, bit 1 nunchuk, from bit 2 the swing's direction (0 = the next in turn)
    uint8_t pointer = 0;
    uint8_t pad = 0;
    int16_t pointerX = 0;
    int16_t pointerY = 0;
    int8_t stickX = 0; // nunchuk, -100..100
    int8_t stickY = 0;
    int8_t roll = 0; // remote, degrees clockwise
};

// samples every slot from the host
void Latch();
Input Get(size_t slot);
void Set(size_t slot, const Input& in);

} // namespace FrameInput

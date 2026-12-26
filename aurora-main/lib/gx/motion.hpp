#pragma once

// Where every vertex of the 3D scene was one frame ago, for DLSS.
//
// A draw is recognized in the next frame by its vertex data (indices, or the vertices themselves) and its position
// among equal draws. Its matrices of the last frame are kept, and so are the positions of characters, which the game
// deforms on the CPU. A draw that was not there before is taken as part of the static world.

#include "gx.hpp"

namespace aurora::gx::motion {

void begin_scene(uint64_t frame) noexcept;
// Returns the word offset of the draw's block in the storage buffer:
//   0-1 jitter in clip space, 2 byte offset of the previous positions, 3 words per matrix (0: one matrix)
//   4.. three rows (x, y, w) per position matrix
uint32_t record_draw(GXPrimitive primitive, GXVtxFmt format, uint16_t vertexCount, const uint8_t* vertices,
                     uint32_t stride) noexcept;
void shutdown() noexcept;

} // namespace aurora::gx::motion

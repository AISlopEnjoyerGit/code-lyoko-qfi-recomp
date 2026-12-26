#pragma once

#include <array>
#include <cstdint>

// Lyoko's picture: the game only knows 4:3, so a wider window gets a wider camera (Hor+) with the
// menus and HUD kept in their original shape in the middle.
namespace LyokoVideo {

void Install();

// Fill windows wider than 4:3, or keep the original picture; takes effect on the next frame.
void SetWidescreen(bool enabled) noexcept;

// Life and points at the sides of a wide picture, instead of where its 4:3 part ends.
void SetHudInCorners(bool enabled) noexcept;

// Output surface in pixels; called at start and at every frame boundary.
void SetSurface(uint32_t width, uint32_t height);

// Output width over the width of a 4:3 picture of the same height; 1 when not widened.
float Widening() noexcept;

// Keeps the 2D canvas in its own shape. Row-major 4x4, as the game passes it to GXSetProjection.
void AdjustProjection(float* matrix, bool orthographic) noexcept;

// Whether the view being drawn is the 3D world, and its view matrix (3x4, row by row).
struct Camera {
    bool scene = false;
    std::array<float, 12> view{};
};
Camera CurrentCamera(bool orthographic) noexcept;

} // namespace LyokoVideo

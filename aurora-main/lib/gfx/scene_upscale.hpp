#pragma once

// The 3D scene in render targets of its own, so DLSS can upscale it before the HUD is drawn.
//
// The game draws a frame into one EFB: shadows, the 3D view, the HUD, bloom. While the camera the game announced with
// AuroraSetSceneCamera draws over the full picture, draws go to a smaller color, motion and depth target. The first
// draw or copy that is anything else closes the scene: the frame is split into two submissions, DLSS runs between
// them, and its output and the scene depth are put into the EFB for the rest of the frame.

#include "types.hpp"
#include "../webgpu/upscaler.hpp"

#include <cstdint>
#include <functional>
#include <memory>

namespace aurora::gfx::detail {
struct FramePacket;
struct RenderPass;
} // namespace aurora::gfx::detail

namespace aurora::gfx::scene {

inline constexpr wgpu::TextureFormat MotionFormat = wgpu::TextureFormat::RG16Float;

struct Targets {
  webgpu::upscaler::SharedTexture color;
  webgpu::upscaler::SharedTexture motion;
  webgpu::upscaler::SharedTexture depthCopy; // R32Float: a depth format cannot be shared
  webgpu::upscaler::SharedTexture output;
  // For the picture without HUD: the EFB before and after the HUD, and the result
  wgpu::Texture beforeHud;
  wgpu::Texture afterHud;
  webgpu::upscaler::SharedTexture hudless;
  webgpu::TextureWithSampler depth;
  wgpu::Extent3D size;
};

// What the render worker needs to finish the scene of one frame.
struct Task {
  std::shared_ptr<Targets> targets;
  webgpu::upscaler::FrameInputs inputs;
  Viewport picture{}; // of the scene in the EFB
  uint64_t frame = 0;
  bool warmUp = false; // no picture, only to have NVIDIA load and set up the upscaler
};

// Upscaling quality: 0 off, 1 DLAA, 2 quality, 3 balanced, 4 performance, 5 ultra performance. Any thread.
void set_quality(int quality) noexcept;
int quality() noexcept;
void set_preset(int preset) noexcept;

// FIFO thread
void begin_frame() noexcept;
// Projection just set by the game: whether it is the 3D camera, and its view matrix.
void set_camera(bool sceneCamera, const float* view) noexcept;
// Opens or closes the scene for the next draw. True when the render targets changed.
bool update_for_draw() noexcept;
// Closes the scene, if open, before anything that reads the EFB.
bool close() noexcept;
// At the end of a frame without a scene: creates the upscaler for the size the scene will have. It takes about 0.1 s,
// which nobody sees in the first screens.
void warm_up() noexcept;
bool active() noexcept;
// Whether pipelines for the scene targets will be needed.
bool wanted() noexcept;
RenderTargetLayout target_layout() noexcept;
Vec2<float> jitter_ndc() noexcept;
float mip_bias() noexcept;
const webgpu::upscaler::Camera& camera() noexcept;
const webgpu::upscaler::Camera& previous_camera() noexcept;
bool has_previous_camera() noexcept;

// Render worker
void encode_split(wgpu::CommandEncoder& cmd, detail::FramePacket& frame, Task& task);
// After every pass: keeps the EFB from before and after the HUD when somebody asks for the picture without it.
void after_pass(wgpu::CommandEncoder& cmd, const detail::RenderPass& pass);
// Whether encode_hudless() is wanted for this frame, shown at this place of the window.
bool hudless_wanted(const Viewport& shown) noexcept;
// draw puts the final picture on the target, without menus on top. Then the HUD is taken out of it.
void encode_hudless(wgpu::CommandEncoder& cmd, const Viewport& shown, const std::function<void(const wgpu::RenderPassEncoder&)>& draw);
void before_present() noexcept;
void submit_split(detail::FramePacket& frame);
void after_submit() noexcept;
struct CompositeDraw {
  uint32_t unused = 0;
};
void render_composite(const CompositeDraw& data, const wgpu::RenderPassEncoder& pass);

void shutdown() noexcept;

} // namespace aurora::gfx::scene

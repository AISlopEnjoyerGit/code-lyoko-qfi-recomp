#pragma once

// Temporal upscaling and generated frames on top of Dawn's D3D12 backend: NVIDIA DLSS (streamline.cpp) or AMD FSR (fsr.cpp).
//
// Dawn keeps its device, queue and swap chain. prepare() steps in before Dawn loads DXGI and D3D12, because generated
// frames need a say in how the queue and the swap chain are created. Everything else runs in command lists of our own on
// Dawn's queue, between two submissions of the same frame.
//
// One of the two is chosen at the start and stays until the game ends. Without D3D12, a fitting card or the DLLs, every
// call is a no-op and available() stays false.

#include "wgpu.hpp"

#include <array>
#include <cstdint>

namespace aurora::webgpu::upscaler {

enum class Kind : uint8_t { None, Dlss, Fsr };

struct Status {
  Kind kind = Kind::None;
  bool upscaling = false;
  bool frameGeneration = false;
  uint32_t maxGeneratedFrames = 0;
  // frames that reached the screen per rendered frame, measured
  float presentedPerFrame = 1.f;
  bool generating = false;
  // of FSR: "3.1.6", "4.1.2"... AMD's DLLs choose it for the card
  const char* version = "";
};

// A texture both Dawn and the upscaler use. Dawn owns it between begin_access and end_access.
struct SharedTexture {
  wgpu::Texture texture;
  wgpu::TextureView view;
  wgpu::SharedTextureMemory memory;
  void* resource = nullptr; // ID3D12Resource, one reference held
  uint32_t width = 0;
  uint32_t height = 0;
  bool open = false;

  SharedTexture() = default;
  SharedTexture(const SharedTexture&) = delete;
  SharedTexture& operator=(const SharedTexture&) = delete;
  ~SharedTexture();
};

struct Extent {
  uint32_t width = 0;
  uint32_t height = 0;
};

// Column vector convention, like GX: clip = projection * view * world.
struct Camera {
  std::array<float, 16> projection{}; // row by row, reversed Z in 0..1, no jitter
  std::array<float, 12> view{};       // row by row, 3x4
};

struct FrameInputs {
  const SharedTexture* color = nullptr;
  const SharedTexture* depth = nullptr;  // R32Float, 1 at the near plane
  const SharedTexture* motion = nullptr; // where the point was minus where it is, in pictures
  const SharedTexture* output = nullptr;
  // The final picture as it was before the HUD where there is HUD, of the size of the window. Filled in later in the
  // frame, before it is shown. Only when wants_hudless().
  const SharedTexture* hudless = nullptr;
  Extent render;
  Extent display;
  float jitterX = 0.f; // pixels of the render extent
  float jitterY = 0.f;
  int quality = 0; // 0: no upscaling, only Frame Generation inputs; 1 DLAA ... 5 ultra performance
  int preset = 0;
  bool reset = false;
  Camera camera;
  Camera previousCamera;
};

// Before prepare(): 0 whichever fits the card, 1 DLSS, 2 FSR.
void prefer(int kind) noexcept;
// Before the WebGPU instance exists.
void prepare() noexcept;
// Once Dawn's device exists.
void attach(const wgpu::Device& device) noexcept;
void shutdown() noexcept;
bool available() noexcept;
Status status() noexcept;

bool create_shared_texture(SharedTexture& out, uint32_t width, uint32_t height, wgpu::TextureFormat format,
                           bool storage, const char* label) noexcept;
void begin_access(SharedTexture& texture) noexcept;
void end_access(SharedTexture& texture) noexcept;

// The rest runs on the render worker, in frame order.
// Returns whether the output holds the upscaled picture.
bool evaluate(const FrameInputs& inputs, bool warmUp = false) noexcept;
void set_generated_frames(int count) noexcept; // any thread; 0 turns Frame Generation off
int generated_frames() noexcept;
bool wants_hudless() noexcept;
void before_submit() noexcept;
void after_submit() noexcept;
void before_present() noexcept;
void after_present() noexcept;
// Frame Generation must be off while the swap chain changes.
void suspend_frame_generation() noexcept;

} // namespace aurora::webgpu::upscaler

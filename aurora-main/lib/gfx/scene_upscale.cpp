#include "scene_upscale.hpp"

#include "encoding.hpp"
#include "frame_packet.hpp"
#include "recording.hpp"
#include "tex_copy_conv.hpp"
#include "../gx/gx.hpp"
#include "../gx/frame_interpolation.hpp"
#include "../gx/motion.hpp"
#include "../dolphin/vi/vi_internal.hpp"
#include "../internal.hpp"
#include "../webgpu/gpu.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace aurora::gfx::scene {
namespace up = webgpu::upscaler;
namespace {
constexpr Module Log{"aurora::gfx::scene"};

constexpr float kMinPictureWidth = 600.f;
constexpr float kMinPictureHeight = 400.f;
constexpr uint32_t kSizeHasToLast = 30;

std::atomic_int g_quality{0};
std::atomic_int g_preset{0};
std::atomic_uint32_t g_dumpWanted{0}; // scenes asked for with aurora_dump_scenes()
std::atomic_uint64_t g_dumpFirst{0};
std::atomic_uint32_t g_dumpCount{0};

enum class State : uint8_t { Idle, Open, Done };

// FIFO thread
struct {
  State state = State::Idle;
  bool enabled = false;
  int quality = 0;
  bool sceneCamera = false;
  std::array<float, 12> view{};
  up::Camera camera;
  up::Camera previousCamera;
  float cameraStep = 0.f;
  uint64_t frame = 0;
  uint64_t lastSceneFrame = 0;
  bool previousValid = false;
  std::shared_ptr<Targets> targets;
  ClipRect picture{};
  Viewport pictureViewport{};
  up::Extent render;
  Vec2<float> jitter{0.f, 0.f}; // pixels
  uint32_t jitterIndex = 0;
  float mipBias = 0.f;
  Vec2<uint32_t> wantedOutput{0, 0}; // of the last frame that found no targets of its size
  uint64_t wantedFrame = 0;
  uint32_t wantedFrames = 0;
  std::shared_ptr<Targets> warmed;
  int warmedQuality = 0;
} g_scene;

// Render worker
struct {
  Task* task = nullptr;
  wgpu::CommandBuffer first;
  wgpu::RenderPipeline pipeline;
  wgpu::BindGroupLayout layout;
  wgpu::Sampler sampler;
  wgpu::Buffer compositeUniform;
  wgpu::BindGroup compositeBindGroup;
  std::weak_ptr<Targets> compositeTargets;
  bool compositeUpscale = false;
  bool upscaled = false;
  std::shared_ptr<Targets> open;
  int hudPasses = -1; // copies made of the EFB, before and after the HUD; -1: nobody asks for the picture without HUD
  bool hudlessReady = false;
  wgpu::RenderPipeline hudlessPipeline;
  wgpu::BindGroupLayout hudlessLayout;
  wgpu::Buffer hudlessUniform;
  wgpu::BindGroup hudlessBindGroup;
  std::weak_ptr<Targets> hudlessTargets;
} g_worker;

float ratio(int quality) {
  switch (quality) {
  case 2:
    return 1.f / 1.5f;
  case 3:
    return 0.58f;
  case 4:
    return 0.5f;
  case 5:
    return 1.f / 3.f;
  default:
    return 1.f;
  }
}

float halton(uint32_t index, uint32_t base) {
  float f = 1.f, r = 0.f;
  for (; index > 0; index /= base) {
    f /= static_cast<float>(base);
    r += f * static_cast<float>(index % base);
  }
  return r;
}

std::shared_ptr<Targets> create_targets(uint32_t width, uint32_t height, uint32_t outWidth, uint32_t outHeight) {
  auto targets = std::make_shared<Targets>();
  targets->size = {width, height, 1};
  if (!up::create_shared_texture(targets->color, width, height, webgpu::g_frameBuffer.format, false, "Scene color") ||
      !up::create_shared_texture(targets->motion, width, height, MotionFormat, false, "Scene motion") ||
      !up::create_shared_texture(targets->depthCopy, width, height, wgpu::TextureFormat::R32Float, false,
                                 "Scene depth copy") ||
      !up::create_shared_texture(targets->output, outWidth, outHeight, wgpu::TextureFormat::RGBA8Unorm, true,
                                 "Scene output")) {
    return nullptr;
  }
  const wgpu::TextureDescriptor desc{
      .label = "Scene depth",
      .usage = wgpu::TextureUsage::RenderAttachment | wgpu::TextureUsage::TextureBinding,
      .dimension = wgpu::TextureDimension::e2D,
      .size = targets->size,
      .format = webgpu::g_graphicsConfig.depthFormat,
      .mipLevelCount = 1,
      .sampleCount = 1,
  };
  targets->depth.texture = webgpu::g_device.CreateTexture(&desc);
  targets->depth.view = targets->depth.texture.CreateView();
  targets->depth.size = targets->size;
  targets->depth.format = desc.format;
  Log.info("Scene targets {}x{}, output {}x{}", width, height, outWidth, outHeight);
  return targets;
}

bool full_picture() {
  const auto& v = gx::g_gxState.logicalViewport;
  return v.width >= kMinPictureWidth && v.height >= kMinPictureHeight;
}

void remap_viewport() {
  gx::set_render_viewport(gx::mapped_render_viewport());
  gx::set_render_scissor(gx::mapped_render_scissor());
}

void update_camera() {
  auto& s = g_scene;
  s.previousValid = s.lastSceneFrame != 0 && s.lastSceneFrame + 1 == s.frame;
  s.previousCamera = s.camera;
  const auto& proj = gx::g_gxState.proj;
  for (int r = 0; r < 4; ++r) {
    for (int c = 0; c < 4; ++c) {
      s.camera.projection[r * 4 + c] = r == 2 ? -proj[r][c] : proj[r][c];
    }
  }
  s.camera.view = s.view;
  if (s.previousValid) {
    // a cut: the view turned or jumped further in one frame than any camera of the game moves. Without this generated
    // frames mix both shots. Following cameras reach 115 units a frame, faster ones get there step by step.
    const auto& a = s.camera.view;
    const auto& b = s.previousCamera.view;
    const float turn = a[8] * b[8] + a[9] * b[9] + a[10] * b[10];
    const auto place = [](const std::array<float, 12>& v, int i) { return -(v[i] * v[3] + v[4 + i] * v[7] + v[8 + i] * v[11]); };
    const float step = std::hypot(place(a, 0) - place(b, 0), place(a, 1) - place(b, 1), place(a, 2) - place(b, 2));
    s.previousValid = turn > 0.8f && (step < 130.f || step < 4.f * s.cameraStep);
    s.cameraStep = s.previousValid ? step : 0.f;
    static const bool log = std::getenv("LYOKO_CAMERA_LOG") != nullptr;
    if (log && (!s.previousValid || step > 100.f)) {
      Log.info("CAM {} turn {:.4f} step {:.1f}{}", s.frame, turn, step, s.previousValid ? "" : " cut");
    }
  }
  if (!s.previousValid) {
    s.previousCamera = s.camera;
  }
  s.lastSceneFrame = s.frame;
}

// LYOKO_JITTER=xy with x, y in +-0: sign of the jitter told to DLSS, to check the convention
float debug_sign(int axis) {
  static const char* const value = std::getenv("LYOKO_JITTER");
  return value == nullptr ? 1.f : value[axis] == '-' ? -1.f : value[axis] == '0' ? 0.f : 1.f;
}

bool has_targets(uint32_t outWidth, uint32_t outHeight) {
  const auto& s = g_scene;
  const auto fb = webgpu::g_frameBuffer.size;
  const float scale = ratio(s.quality);
  return s.targets && s.targets->output.width == outWidth && s.targets->output.height == outHeight &&
         s.targets->size.width == std::max(1u, static_cast<uint32_t>(std::ceil(static_cast<float>(fb.width) * scale))) &&
         s.targets->size.height == std::max(1u, static_cast<uint32_t>(std::ceil(static_cast<float>(fb.height) * scale)));
}

bool ensure_targets(uint32_t outWidth, uint32_t outHeight) {
  auto& s = g_scene;
  if (has_targets(outWidth, outHeight)) {
    return true;
  }
  const auto fb = webgpu::g_frameBuffer.size;
  const float scale = ratio(s.quality);
  const uint32_t width = std::max(1u, static_cast<uint32_t>(std::ceil(static_cast<float>(fb.width) * scale)));
  const uint32_t height = std::max(1u, static_cast<uint32_t>(std::ceil(static_cast<float>(fb.height) * scale)));
  s.targets = create_targets(width, height, outWidth, outHeight);
  s.lastSceneFrame = 0;
  if (!s.targets) {
    Log.warn("The scene targets could not be created, DLSS and FSR are off");
    g_quality = 0;
    s.enabled = false;
    return false;
  }
  return true;
}

bool open() {
  auto& s = g_scene;
  s.pictureViewport = gx::mapped_render_viewport();
  const uint32_t outWidth = static_cast<uint32_t>(std::lround(s.pictureViewport.width));
  const uint32_t outHeight = static_cast<uint32_t>(std::lround(s.pictureViewport.height));
  if (!has_targets(outWidth, outHeight)) {
    // A level can start in the picture shape of the last one, and setting DLSS up takes about 0.1 s each time: a new
    // size has to last before it replaces the current one. Until then the scene is drawn without DLSS.
    const bool again = s.wantedFrame + 1 == s.frame && s.wantedOutput.x == outWidth && s.wantedOutput.y == outHeight;
    s.wantedFrames = again ? s.wantedFrames + 1 : 0;
    s.wantedOutput = {outWidth, outHeight};
    s.wantedFrame = s.frame;
    if (s.wantedFrames < kSizeHasToLast || !ensure_targets(outWidth, outHeight)) {
      s.state = State::Done;
      return false;
    }
  }
  update_camera();
  begin_scene_pass(*s.targets);
  s.state = State::Open;
  remap_viewport();
  const auto inner = gx::mapped_render_viewport();
  s.render = {static_cast<uint32_t>(std::lround(inner.width)), static_cast<uint32_t>(std::lround(inner.height))};
  if (s.quality > 0) {
    const float area = static_cast<float>(outHeight) / static_cast<float>(std::max(s.render.height, 1u));
    const uint32_t phases = std::max(8u, static_cast<uint32_t>(std::ceil(8.f * area * area)));
    s.jitterIndex = (s.jitterIndex + 1) % phases;
    s.jitter = {halton(s.jitterIndex + 1, 2) - 0.5f, halton(s.jitterIndex + 1, 3) - 0.5f};
    s.mipBias = std::log2(1.f / area);
  } else {
    s.jitter = {0.f, 0.f};
    s.mipBias = 0.f;
  }
  gx::motion::begin_scene(s.frame);
  return true;
}
} // namespace

void set_quality(int value) noexcept { g_quality = std::clamp(value, 0, 5); }
int quality() noexcept { return g_quality; }
void set_preset(int value) noexcept { g_preset = value; }

bool wanted() noexcept {
  return up::available() && webgpu::g_graphicsConfig.msaaSamples == 1 && !webgpu::g_graphicsConfig.normalBuffer &&
         gx::frame_interpolation_fps() == 0 &&
         ((g_quality > 0 && up::status().upscaling) || up::generated_frames() > 0);
}

void begin_frame() noexcept {
  auto& s = g_scene;
  ++s.frame;
  if (const uint32_t wantedDump = g_dumpWanted.exchange(0); wantedDump != 0) {
    g_dumpFirst = s.frame;
    g_dumpCount = wantedDump;
  }
  s.state = State::Idle;
  s.enabled = wanted();
  s.quality = up::status().upscaling ? g_quality.load() : 0;
}

void set_camera(bool sceneCamera, const float* view) noexcept {
  g_scene.sceneCamera = sceneCamera;
  if (sceneCamera && view != nullptr) {
    std::memcpy(g_scene.view.data(), view, sizeof(g_scene.view));
  }
}

bool update_for_draw() noexcept {
  auto& s = g_scene;
  if (!s.enabled || s.state == State::Done) {
    return false;
  }
  const bool sceneDraw =
      s.sceneCamera && gx::g_gxState.projType == GX_PERSPECTIVE && full_picture() && !is_offscreen();
  if (s.state == State::Idle) {
    return sceneDraw && open();
  }
  return !sceneDraw && close();
}

bool close() noexcept {
  auto& s = g_scene;
  if (s.state != State::Open) {
    return false;
  }
  s.state = State::Done;
  Task task{
      .targets = s.targets,
      .inputs =
          {
              .color = &s.targets->color,
              .depth = &s.targets->depthCopy,
              .motion = &s.targets->motion,
              .output = &s.targets->output,
              .render = s.render,
              .display = {s.targets->output.width, s.targets->output.height},
              .jitterX = s.jitter.x * debug_sign(0),
              .jitterY = s.jitter.y * debug_sign(1),
              .quality = s.quality,
              .preset = g_preset,
              .reset = !s.previousValid,
              .camera = s.camera,
              .previousCamera = s.previousCamera,
          },
      .picture = s.pictureViewport,
      .frame = s.frame,
  };
  end_scene_pass(std::move(task), s.pictureViewport);
  remap_viewport();
  gx::g_gxState.dirty |= gx::DirtyUniform | gx::DirtyPipeline;
  return true;
}

void warm_up() noexcept {
  auto& s = g_scene;
  if (!s.enabled || s.quality == 0 || s.state != State::Idle || is_offscreen()) {
    return;
  }
  const auto [visibleWidth, visibleHeight] = vi::visible_fb_size();
  const auto [baseWidth, baseHeight] = vi::configured_fb_size();
  if (visibleHeight >= baseHeight || visibleWidth == 0 || visibleHeight == 0) {
    return; // the game has not chosen its picture yet
  }
  const auto fb = webgpu::g_frameBuffer.size;
  const auto out = [](uint32_t size, uint32_t visible, uint32_t base) {
    return static_cast<uint32_t>(
        std::lround(static_cast<float>(size) * static_cast<float>(visible) / static_cast<float>(base)));
  };
  const uint32_t outWidth = out(fb.width, visibleWidth, baseWidth);
  const uint32_t outHeight = out(fb.height, visibleHeight, baseHeight);
  const auto& surface = webgpu::g_graphicsConfig.surfaceConfiguration;
  if (outWidth != surface.width || outHeight != surface.height) {
    return; // a drawn 4:3 scene in a wide window, there is no 3D view of this size
  }
  if ((has_targets(outWidth, outHeight) && s.warmed == s.targets && s.warmedQuality == s.quality) ||
      !ensure_targets(outWidth, outHeight)) {
    return;
  }
  s.warmed = s.targets;
  s.warmedQuality = s.quality;
  const float scale = ratio(s.quality);
  Task task{
      .targets = s.targets,
      .inputs =
          {
              .color = &s.targets->color,
              .depth = &s.targets->depthCopy,
              .motion = &s.targets->motion,
              .output = &s.targets->output,
              .render = {static_cast<uint32_t>(std::lround(static_cast<float>(outWidth) * scale)),
                         static_cast<uint32_t>(std::lround(static_cast<float>(outHeight) * scale))},
              .display = {outWidth, outHeight},
              .quality = s.quality,
              .preset = g_preset,
              .reset = true,
          },
      .warmUp = true,
  };
  for (auto* camera : {&task.inputs.camera, &task.inputs.previousCamera}) {
    camera->projection = {1.f, 0.f, 0.f, 0.f, 0.f, 1.5f, 0.f, 0.f, 0.f, 0.f, 0.001f, 1.f, 0.f, 0.f, -1.f, 0.f};
    camera->view = {1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f};
  }
  queue_scene_task(std::move(task));
  s.state = State::Done;
}

bool active() noexcept { return g_scene.state == State::Open; }

RenderTargetLayout target_layout() noexcept {
  RenderTargetLayout layout{
      .colorAttachmentCount = 2,
      .depthStencilFormat = webgpu::g_graphicsConfig.depthFormat,
      .sampleCount = 1,
  };
  layout.colorAttachments[0] = {.semantic = ColorAttachmentSemantic::SceneColor, .format = webgpu::g_frameBuffer.format};
  layout.colorAttachments[1] = {.semantic = ColorAttachmentSemantic::Motion, .format = MotionFormat};
  detail::finalize_render_target_layout(layout);
  return layout;
}

Vec2<float> jitter_ndc() noexcept {
  const auto& s = g_scene;
  if (s.state != State::Open || s.render.width == 0 || s.render.height == 0) {
    return {0.f, 0.f};
  }
  return {2.f * s.jitter.x / static_cast<float>(s.render.width),
          -2.f * s.jitter.y / static_cast<float>(s.render.height)};
}

float mip_bias() noexcept { return g_scene.state == State::Open ? g_scene.mipBias : 0.f; }
const up::Camera& camera() noexcept { return g_scene.camera; }
const up::Camera& previous_camera() noexcept { return g_scene.previousCamera; }
bool has_previous_camera() noexcept { return g_scene.previousValid; }

namespace {
void create_pipeline() {
  const wgpu::ShaderSourceWGSL source{wgpu::ShaderSourceWGSL::Init{
      .code = R"(
@group(0) @binding(0) var color_tex: texture_2d<f32>;
@group(0) @binding(1) var depth_tex: texture_depth_2d;
@group(0) @binding(2) var color_smp: sampler;
struct Extents { color_scale: vec2f, depth_size: vec2f, scene_scale: vec2f, jitter: vec2f };
@group(0) @binding(3) var<uniform> extents: Extents;
@group(0) @binding(4) var scene_tex: texture_2d<f32>;
struct VertexOutput { @builtin(position) pos: vec4f, @location(0) uv: vec2f };
@vertex fn vs_main(@builtin(vertex_index) i: u32) -> VertexOutput {
  var out: VertexOutput;
  let uv = vec2f(f32((i << 1u) & 2u), f32(i & 2u));
  out.pos = vec4f(uv * vec2f(2.0, -2.0) + vec2f(-1.0, 1.0), 0.0, 1.0);
  out.uv = uv;
  return out;
}
struct FragmentOutput { @location(0) color: vec4f, @builtin(frag_depth) depth: f32 };
@fragment fn fs_main(in: VertexOutput) -> FragmentOutput {
  var out: FragmentOutput;
  // The game keeps in alpha what its glow may take from the picture. DLSS leaves alpha out, so it comes from the scene.
  let alpha = textureSampleLevel(scene_tex, color_smp, in.uv * extents.scene_scale + extents.jitter, 0.0).a;
  out.color = vec4f(textureSampleLevel(color_tex, color_smp, in.uv * extents.color_scale, 0.0).rgb, alpha);
  out.depth = textureLoad(depth_tex, vec2i(min(in.uv * extents.depth_size, extents.depth_size - 1.0)), 0);
  return out;
}
)",
  }};
  const wgpu::ShaderModuleDescriptor moduleDesc{.nextInChain = &source, .label = "Scene composite"};
  const auto module = webgpu::g_device.CreateShaderModule(&moduleDesc);
  const std::array entries{
      wgpu::BindGroupLayoutEntry{
          .binding = 0,
          .visibility = wgpu::ShaderStage::Fragment,
          .texture = {.sampleType = wgpu::TextureSampleType::Float, .viewDimension = wgpu::TextureViewDimension::e2D},
      },
      wgpu::BindGroupLayoutEntry{
          .binding = 1,
          .visibility = wgpu::ShaderStage::Fragment,
          .texture = {.sampleType = wgpu::TextureSampleType::Depth, .viewDimension = wgpu::TextureViewDimension::e2D},
      },
      wgpu::BindGroupLayoutEntry{
          .binding = 2,
          .visibility = wgpu::ShaderStage::Fragment,
          .sampler = {.type = wgpu::SamplerBindingType::Filtering},
      },
      wgpu::BindGroupLayoutEntry{
          .binding = 3,
          .visibility = wgpu::ShaderStage::Fragment,
          .buffer = {.type = wgpu::BufferBindingType::Uniform, .minBindingSize = 32},
      },
      wgpu::BindGroupLayoutEntry{
          .binding = 4,
          .visibility = wgpu::ShaderStage::Fragment,
          .texture = {.sampleType = wgpu::TextureSampleType::Float, .viewDimension = wgpu::TextureViewDimension::e2D},
      },
  };
  const wgpu::BindGroupLayoutDescriptor layoutDesc{
      .label = "Scene composite",
      .entryCount = entries.size(),
      .entries = entries.data(),
  };
  g_worker.layout = webgpu::g_device.CreateBindGroupLayout(&layoutDesc);
  const wgpu::PipelineLayoutDescriptor pipelineLayoutDesc{
      .bindGroupLayoutCount = 1,
      .bindGroupLayouts = &g_worker.layout,
  };
  const wgpu::DepthStencilState depth{
      .format = webgpu::g_graphicsConfig.depthFormat,
      .depthWriteEnabled = true,
      .depthCompare = wgpu::CompareFunction::Always,
  };
  const wgpu::ColorTargetState color{.format = webgpu::g_frameBuffer.format};
  const wgpu::FragmentState fragment{
      .module = module,
      .entryPoint = "fs_main",
      .targetCount = 1,
      .targets = &color,
  };
  const wgpu::RenderPipelineDescriptor desc{
      .label = "Scene composite",
      .layout = webgpu::g_device.CreatePipelineLayout(&pipelineLayoutDesc),
      .vertex = {.module = module, .entryPoint = "vs_main"},
      .primitive = {.topology = wgpu::PrimitiveTopology::TriangleList},
      .depthStencil = &depth,
      .multisample = {.count = 1},
      .fragment = &fragment,
  };
  g_worker.pipeline = webgpu::g_device.CreateRenderPipeline(&desc);
  const wgpu::SamplerDescriptor samplerDesc{
      .label = "Scene composite",
      .addressModeU = wgpu::AddressMode::ClampToEdge,
      .addressModeV = wgpu::AddressMode::ClampToEdge,
      .magFilter = wgpu::FilterMode::Linear,
      .minFilter = wgpu::FilterMode::Linear,
  };
  g_worker.sampler = webgpu::g_device.CreateSampler(&samplerDesc);
}
} // namespace

namespace {
// Textures for the picture without HUD, when the upscaler asks for it and the scene is as wide as the EFB.
bool prepare_hudless(Task& task) {
  task.inputs.hudless = nullptr;
  if (task.warmUp || !up::wants_hudless()) {
    return false;
  }
  const auto& efb = webgpu::g_frameBuffer;
  const auto& surface = webgpu::g_graphicsConfig.surfaceConfiguration;
  if (std::fabs(task.picture.width - static_cast<float>(efb.size.width)) > 1.5f) {
    return false;
  }
  auto& targets = *task.targets;
  if (!targets.beforeHud || targets.beforeHud.GetWidth() != efb.size.width || targets.beforeHud.GetHeight() != efb.size.height) {
    const wgpu::TextureDescriptor desc{
        .label = "EFB around the HUD",
        .usage = wgpu::TextureUsage::CopyDst | wgpu::TextureUsage::TextureBinding,
        .dimension = wgpu::TextureDimension::e2D,
        .size = {efb.size.width, efb.size.height, 1},
        .format = efb.format,
        .mipLevelCount = 1,
        .sampleCount = 1,
    };
    targets.beforeHud = webgpu::g_device.CreateTexture(&desc);
    targets.afterHud = webgpu::g_device.CreateTexture(&desc);
    g_worker.hudlessBindGroup = {};
  }
  if ((!targets.hudless.texture || targets.hudless.width != surface.width || targets.hudless.height != surface.height) &&
      !up::create_shared_texture(targets.hudless, surface.width, surface.height, surface.format, false, "Picture without HUD")) {
    return false;
  }
  task.inputs.hudless = &targets.hudless;
  return true;
}

void create_hudless_pipeline() {
  const wgpu::ShaderSourceWGSL source{wgpu::ShaderSourceWGSL::Init{
      .code = R"(
@group(0) @binding(0) var before_tex: texture_2d<f32>;
@group(0) @binding(1) var after_tex: texture_2d<f32>;
struct Area { origin: vec2f, size: vec2f, unused: vec4f };
@group(0) @binding(2) var<uniform> area: Area;
struct VertexOutput { @builtin(position) pos: vec4f, @location(0) uv: vec2f };
@vertex fn vs_main(@builtin(vertex_index) i: u32) -> VertexOutput {
  var out: VertexOutput;
  let uv = vec2f(f32((i << 1u) & 2u), f32(i & 2u));
  out.pos = vec4f(uv * vec2f(2.0, -2.0) + vec2f(-1.0, 1.0), 0.0, 1.0);
  out.uv = uv;
  return out;
}
@fragment fn fs_main(in: VertexOutput) -> @location(0) vec4f {
  let at = vec2i(area.origin + in.uv * area.size);
  let before = textureLoad(before_tex, at, 0).rgb;
  let after = textureLoad(after_tex, at, 0).rgb;
  // No HUD here: the final picture stays, so that both are the same and FSR moves it with the scene.
  if (all(abs(after - before) < vec3f(0.002))) { discard; }
  return vec4f(before, 1.0);
}
)",
  }};
  const wgpu::ShaderModuleDescriptor moduleDesc{.nextInChain = &source, .label = "Picture without HUD"};
  const auto module = webgpu::g_device.CreateShaderModule(&moduleDesc);
  constexpr wgpu::TextureBindingLayout kTexture{.sampleType = wgpu::TextureSampleType::Float,
                                                .viewDimension = wgpu::TextureViewDimension::e2D};
  const std::array entries{
      wgpu::BindGroupLayoutEntry{.binding = 0, .visibility = wgpu::ShaderStage::Fragment, .texture = kTexture},
      wgpu::BindGroupLayoutEntry{.binding = 1, .visibility = wgpu::ShaderStage::Fragment, .texture = kTexture},
      wgpu::BindGroupLayoutEntry{.binding = 2,
                                 .visibility = wgpu::ShaderStage::Fragment,
                                 .buffer = {.type = wgpu::BufferBindingType::Uniform, .minBindingSize = 32}},
  };
  const wgpu::BindGroupLayoutDescriptor layoutDesc{
      .label = "Picture without HUD", .entryCount = entries.size(), .entries = entries.data()};
  g_worker.hudlessLayout = webgpu::g_device.CreateBindGroupLayout(&layoutDesc);
  const wgpu::PipelineLayoutDescriptor pipelineLayoutDesc{.bindGroupLayoutCount = 1,
                                                          .bindGroupLayouts = &g_worker.hudlessLayout};
  const wgpu::ColorTargetState color{.format = webgpu::g_graphicsConfig.surfaceConfiguration.format};
  const wgpu::FragmentState fragment{.module = module, .entryPoint = "fs_main", .targetCount = 1, .targets = &color};
  const wgpu::RenderPipelineDescriptor desc{
      .label = "Picture without HUD",
      .layout = webgpu::g_device.CreatePipelineLayout(&pipelineLayoutDesc),
      .vertex = {.module = module, .entryPoint = "vs_main"},
      .primitive = {.topology = wgpu::PrimitiveTopology::TriangleList},
      .multisample = {.count = 1},
      .fragment = &fragment,
  };
  g_worker.hudlessPipeline = webgpu::g_device.CreateRenderPipeline(&desc);
}
} // namespace

void encode_split(wgpu::CommandEncoder& cmd, detail::FramePacket& frame, Task& task) {
  tex_copy_conv::snapshot_depth(cmd, task.targets->depth.view, 1, task.targets->depthCopy.view);
  const wgpu::CommandBufferDescriptor bufferDesc{.label = "Scene command buffer"};
  g_worker.first = cmd.Finish(&bufferDesc);
  g_worker.task = &task;
  const wgpu::CommandEncoderDescriptor encoderDesc{.label = "Redraw encoder, after the scene"};
  cmd = webgpu::g_device.CreateCommandEncoder(&encoderDesc);
  g_worker.hudPasses = prepare_hudless(task) ? 0 : -1;
  g_worker.hudlessReady = false;
}

void after_pass(wgpu::CommandEncoder& cmd, const detail::RenderPass& pass) {
  if (g_worker.hudPasses < 0 || g_worker.hudPasses > 1 || g_worker.task == nullptr ||
      pass.copySourceTexture.Get() != webgpu::g_frameBuffer.texture.Get()) {
    return;
  }
  // The first one puts the scene in the EFB. The HUD follows in several, and ends where the game copies the whole picture
  // to make its glow, or to show it.
  if (g_worker.hudPasses == 1) {
    const auto& picture = g_worker.task->picture;
    if (!pass.resolveTarget || static_cast<float>(pass.resolveRect.width) < picture.width - 1.5f ||
        static_cast<float>(pass.resolveRect.height) < picture.height - 1.5f) {
      return;
    }
  }
  auto& targets = *g_worker.task->targets;
  const wgpu::TexelCopyTextureInfo src{.texture = webgpu::g_frameBuffer.texture};
  const wgpu::TexelCopyTextureInfo dst{.texture = g_worker.hudPasses == 0 ? targets.beforeHud : targets.afterHud};
  const wgpu::Extent3D size{webgpu::g_frameBuffer.size.width, webgpu::g_frameBuffer.size.height, 1};
  cmd.CopyTextureToTexture(&src, &dst, &size);
  g_worker.hudlessReady = ++g_worker.hudPasses == 2;
}

bool hudless_wanted(const Viewport& shown) noexcept {
  if (!g_worker.hudlessReady || g_worker.task == nullptr) {
    return false;
  }
  const auto& picture = g_worker.task->picture;
  return std::fabs(shown.width - picture.width) < 1.5f && std::fabs(shown.height - picture.height) < 1.5f;
}

void encode_hudless(wgpu::CommandEncoder& cmd, const Viewport& shown, const std::function<void(const wgpu::RenderPassEncoder&)>& draw) {
  if (!g_worker.hudlessPipeline) {
    create_hudless_pipeline();
  }
  auto& targets = *g_worker.task->targets;
  const auto& picture = g_worker.task->picture;
  const std::array<float, 8> area{picture.left, picture.top, picture.width, picture.height, 0.f, 0.f, 0.f, 0.f};
  if (!g_worker.hudlessUniform) {
    const wgpu::BufferDescriptor bufferDesc{
        .label = "Picture without HUD",
        .usage = wgpu::BufferUsage::Uniform | wgpu::BufferUsage::CopyDst,
        .size = sizeof(area),
    };
    g_worker.hudlessUniform = webgpu::g_device.CreateBuffer(&bufferDesc);
  }
  webgpu::g_queue.WriteBuffer(g_worker.hudlessUniform, 0, area.data(), sizeof(area));
  if (!g_worker.hudlessBindGroup || g_worker.hudlessTargets.lock() != g_worker.task->targets) {
    const std::array entries{
        wgpu::BindGroupEntry{.binding = 0, .textureView = targets.beforeHud.CreateView()},
        wgpu::BindGroupEntry{.binding = 1, .textureView = targets.afterHud.CreateView()},
        wgpu::BindGroupEntry{.binding = 2, .buffer = g_worker.hudlessUniform, .size = sizeof(area)},
    };
    const wgpu::BindGroupDescriptor groupDesc{
        .label = "Picture without HUD",
        .layout = g_worker.hudlessLayout,
        .entryCount = entries.size(),
        .entries = entries.data(),
    };
    g_worker.hudlessBindGroup = webgpu::g_device.CreateBindGroup(&groupDesc);
    g_worker.hudlessTargets = g_worker.task->targets;
  }
  up::begin_access(targets.hudless);
  const wgpu::RenderPassColorAttachment attachment{
      .view = targets.hudless.view,
      .loadOp = wgpu::LoadOp::Clear,
      .storeOp = wgpu::StoreOp::Store,
  };
  const wgpu::RenderPassDescriptor passDesc{
      .label = "Picture without HUD",
      .colorAttachmentCount = 1,
      .colorAttachments = &attachment,
  };
  const auto pass = cmd.BeginRenderPass(&passDesc);
  draw(pass);
  pass.SetPipeline(g_worker.hudlessPipeline);
  pass.SetBindGroup(0, g_worker.hudlessBindGroup);
  pass.SetViewport(shown.left, shown.top, shown.width, shown.height, 0.f, 1.f);
  pass.Draw(3);
  pass.End();
}

void before_present() noexcept {
  if (g_worker.task != nullptr) {
    up::end_access(g_worker.task->targets->hudless);
  }
}

void render_composite(const CompositeDraw&, const wgpu::RenderPassEncoder& pass) {
  if (g_worker.task == nullptr) {
    return;
  }
  if (!g_worker.pipeline) {
    create_pipeline();
  }
  const auto& targets = *g_worker.task->targets;
  const auto& in = g_worker.task->inputs;
  const bool upscale = in.quality > 0;
  const auto& color = upscale ? targets.output : targets.color;
  const float sceneWidth = static_cast<float>(targets.color.width);
  const float sceneHeight = static_cast<float>(targets.color.height);
  const float scaleX = static_cast<float>(in.render.width) / sceneWidth;
  const float scaleY = static_cast<float>(in.render.height) / sceneHeight;
  const std::array<float, 8> extents{
      upscale ? 1.f : scaleX,
      upscale ? 1.f : scaleY,
      static_cast<float>(in.render.width),
      static_cast<float>(in.render.height),
      scaleX,
      scaleY,
      in.jitterX / sceneWidth,
      in.jitterY / sceneHeight,
  };
  if (!g_worker.compositeUniform) {
    const wgpu::BufferDescriptor bufferDesc{
        .label = "Scene composite extents",
        .usage = wgpu::BufferUsage::Uniform | wgpu::BufferUsage::CopyDst,
        .size = sizeof(extents),
    };
    g_worker.compositeUniform = webgpu::g_device.CreateBuffer(&bufferDesc);
  }
  webgpu::g_queue.WriteBuffer(g_worker.compositeUniform, 0, extents.data(), sizeof(extents));
  if (!g_worker.compositeBindGroup || g_worker.compositeUpscale != upscale ||
      g_worker.compositeTargets.lock() != g_worker.task->targets) {
    const std::array entries{
        wgpu::BindGroupEntry{.binding = 0, .textureView = color.view},
        wgpu::BindGroupEntry{.binding = 1, .textureView = targets.depth.view},
        wgpu::BindGroupEntry{.binding = 2, .sampler = g_worker.sampler},
        wgpu::BindGroupEntry{.binding = 3, .buffer = g_worker.compositeUniform, .size = sizeof(extents)},
        wgpu::BindGroupEntry{.binding = 4, .textureView = targets.color.view},
    };
    const wgpu::BindGroupDescriptor desc{
        .label = "Scene composite",
        .layout = g_worker.layout,
        .entryCount = entries.size(),
        .entries = entries.data(),
    };
    g_worker.compositeBindGroup = webgpu::g_device.CreateBindGroup(&desc);
    g_worker.compositeTargets = g_worker.task->targets;
    g_worker.compositeUpscale = upscale;
  }
  gfx::bind_pipeline(g_worker.pipeline, pass);
  pass.SetBindGroup(0, g_worker.compositeBindGroup);
  pass.Draw(3);
}

void submit_split(detail::FramePacket&) {
  if (g_worker.task == nullptr) {
    return;
  }
  auto& task = *g_worker.task;
  auto& targets = *task.targets;
  up::begin_access(targets.color);
  up::begin_access(targets.motion);
  up::begin_access(targets.depthCopy);
  webgpu::g_queue.Submit(1, &g_worker.first);
  g_worker.first = {};
  up::end_access(targets.color);
  up::end_access(targets.motion);
  up::end_access(targets.depthCopy);
  const bool upscaled = up::evaluate(task.inputs, task.warmUp);
  if (task.inputs.quality > 0 && !upscaled) {
    static bool warned = false;
    if (!warned) {
      warned = true;
      Log.warn("The upscaler did not run");
    }
  }
  up::begin_access(targets.color);
  if (task.inputs.quality > 0) {
    up::begin_access(targets.output);
  }
  g_worker.open = task.targets;
}

namespace {
// Writes color, motion, depth and output of the scenes asked for to scene_N_*.raw, for work/motion.py
void dump(Task& task) {
  const uint64_t counter = task.frame, first = g_dumpFirst;
  if (task.warmUp || counter < first || counter >= first + g_dumpCount) {
    return;
  }
  auto& t = *task.targets;
  const auto save = [&](up::SharedTexture& shared, const char* name, uint32_t bytesPerPixel) {
    const bool wasOpen = shared.open;
    up::begin_access(shared);
    const uint32_t pitch = (shared.width * bytesPerPixel + 255) & ~255u;
    const wgpu::BufferDescriptor desc{.usage = wgpu::BufferUsage::CopyDst | wgpu::BufferUsage::MapRead,
                                      .size = static_cast<uint64_t>(pitch) * shared.height};
    const auto buffer = webgpu::g_device.CreateBuffer(&desc);
    const auto encoder = webgpu::g_device.CreateCommandEncoder();
    const wgpu::TexelCopyTextureInfo src{.texture = shared.texture};
    const wgpu::TexelCopyBufferInfo dst{.layout = {.bytesPerRow = pitch, .rowsPerImage = shared.height}, .buffer = buffer};
    const wgpu::Extent3D size{shared.width, shared.height, 1};
    encoder.CopyTextureToBuffer(&src, &dst, &size);
    const auto commands = encoder.Finish();
    webgpu::g_queue.Submit(1, &commands);
    if (!wasOpen) {
      up::end_access(shared);
    }
    const auto future = buffer.MapAsync(wgpu::MapMode::Read, 0, desc.size, wgpu::CallbackMode::WaitAnyOnly,
                                        [](wgpu::MapAsyncStatus, wgpu::StringView) {});
    webgpu::g_instance.WaitAny(future, 5000000000);
    if (auto* file = std::fopen(fmt::format("scene_{}_{}.raw", counter - first, name).c_str(), "wb")) {
      const auto* data = static_cast<const uint8_t*>(buffer.GetConstMappedRange(0, desc.size));
      const auto& in = task.inputs;
      const std::array<float, 8> header{static_cast<float>(shared.width), static_cast<float>(shared.height),
                                        static_cast<float>(in.render.width), static_cast<float>(in.render.height),
                                        in.jitterX, in.jitterY, in.reset ? 1.f : 0.f, static_cast<float>(bytesPerPixel)};
      std::fwrite(header.data(), sizeof(header), 1, file);
      for (uint32_t y = 0; y < shared.height; ++y) {
        std::fwrite(data + static_cast<size_t>(y) * pitch, bytesPerPixel, shared.width, file);
      }
      std::fclose(file);
    }
  };
  save(t.color, "color", 4);
  save(t.motion, "motion", 4);
  save(t.depthCopy, "depth", 4);
  save(t.output, "output", 4);
}
} // namespace

void after_submit() noexcept {
  if (g_worker.open) {
    if (g_worker.task != nullptr) {
      dump(*g_worker.task);
    }
    up::end_access(g_worker.open->output);
    up::end_access(g_worker.open->color);
    g_worker.open.reset();
  }
  g_worker.task = nullptr;
  g_worker.hudPasses = -1;
  g_worker.hudlessReady = false;
}

void shutdown() noexcept {
  g_scene.targets.reset();
  g_scene.warmed.reset();
  g_worker = {};
}

} // namespace aurora::gfx::scene

void aurora_dump_scenes(uint32_t count) { aurora::gfx::scene::g_dumpWanted = count; }

void aurora_set_upscaler(int upscaler) { aurora::webgpu::upscaler::prefer(upscaler); }

void aurora_set_dlss(int quality, int preset) {
  aurora::gfx::scene::set_quality(quality);
  aurora::gfx::scene::set_preset(preset);
}

void aurora_set_dlss_frame_generation(int generatedFrames) {
  aurora::webgpu::upscaler::set_generated_frames(generatedFrames);
}

AuroraDlssStatus aurora_get_dlss_status() {
  const auto status = aurora::webgpu::upscaler::status();
  return {
      .superResolution = status.upscaling,
      .frameGeneration = status.frameGeneration,
      .maxGeneratedFrames = status.maxGeneratedFrames,
      .generating = status.generating,
      .presentedPerFrame = status.presentedPerFrame,
      .upscaler = static_cast<int>(status.kind),
      .version = status.version,
  };
}

#include "streamline.hpp"

#include "gpu.hpp"
#include "upscaler_d3d12.hpp"
#include "../internal.hpp"

#if defined(_WIN32) && defined(AURORA_STREAMLINE)

#include <sl.h>
#include <sl_consts.h>
#include <sl_dlss.h>
#include <sl_dlss_g.h>
#include <sl_helpers.h>
#include <sl_pcl.h>
#include <sl_reflex.h>
#include <sl_security.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>

namespace aurora::webgpu::upscaler::streamline {
using namespace d3d12;
namespace {
constexpr Module Log{"aurora::streamline"};

constexpr uint32_t kNvidia = 0x10DE;
// Frames with inputs before generation starts, so menus and loading screens do not switch it on and off
constexpr int kWarmFrames = 3;

HMODULE g_interposer = nullptr;

PFun_slInit* p_slInit = nullptr;
PFun_slShutdown* p_slShutdown = nullptr;
PFun_slSetD3DDevice* p_slSetD3DDevice = nullptr;
PFun_slUpgradeInterface* p_slUpgradeInterface = nullptr;
PFun_slGetFeatureFunction* p_slGetFeatureFunction = nullptr;
PFun_slGetNewFrameToken* p_slGetNewFrameToken = nullptr;
PFun_slSetConstants* p_slSetConstants = nullptr;
PFun_slSetTagForFrame* p_slSetTagForFrame = nullptr;
PFun_slIsFeatureSupported* p_slIsFeatureSupported = nullptr;
PFun_slEvaluateFeature* p_slEvaluateFeature = nullptr;
PFun_slDLSSSetOptions* p_slDLSSSetOptions = nullptr;
PFun_slDLSSGSetOptions* p_slDLSSGSetOptions = nullptr;
PFun_slDLSSGGetState* p_slDLSSGGetState = nullptr;
PFun_slReflexSetOptions* p_slReflexSetOptions = nullptr;
PFun_slReflexSleep* p_slReflexSleep = nullptr;
PFun_slPCLSetMarker* p_slPCLSetMarker = nullptr;

bool g_initialized = false;
bool g_attached = false;
ID3D12Device* g_hookedDevice = nullptr;
ID3D12Device* g_proxyDevice = nullptr;

std::atomic_bool g_dlssOk{false};
std::atomic_bool g_generationOk{false};
std::atomic_uint32_t g_maxGenerated{0};
std::atomic_int g_wantedGenerated{0};
std::atomic<float> g_presentedPerFrame{1.f};
std::atomic_bool g_generating{false};

// Render worker state
uint32_t g_frameId = 1;
bool g_frameHasInputs = false;
int g_framesWithInputs = 0;
int g_appliedGenerated = -1;
sl::DLSSOptions g_dlssOptions;
bool g_dlssOptionsSet = false;
uint32_t g_errorsLogged = 0;

const char* name(sl::Result result) { return sl::getResultAsStr(result); }

bool check(sl::Result result, const char* what) {
  if (result == sl::Result::eOk) {
    return true;
  }
  if (g_errorsLogged++ < 20) {
    Log.warn("{} -> {}", what, name(result));
  }
  return false;
}

void on_sl_message(sl::LogType type, const char* message) {
  static const bool verbose = std::getenv("LYOKO_SL_LOG") != nullptr;
  if (type == sl::LogType::eInfo && !verbose) {
    return;
  }
  std::string text{message};
  while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) {
    text.pop_back();
  }
  static std::atomic_int count{0};
  if (count++ < 60 || verbose) {
    Log.info("{}: {}", type == sl::LogType::eError ? "error" : type == sl::LogType::eWarn ? "warning" : "info", text);
  }
}

using CreateQueue = HRESULT(STDMETHODCALLTYPE*)(ID3D12Device*, const D3D12_COMMAND_QUEUE_DESC*, REFIID, void**);
CreateQueue g_createQueue = nullptr;

void on_factory(void** factory) {
  void* proxy = *factory;
  if (g_initialized && check(p_slUpgradeInterface(&proxy), "slUpgradeInterface(factory)")) {
    *factory = proxy;
  }
}

// Only Dawn's queue goes through Streamline's proxy; Streamline's own present queue has to stay native.
HRESULT STDMETHODCALLTYPE create_queue(ID3D12Device* self, const D3D12_COMMAND_QUEUE_DESC* desc, REFIID riid,
                                       void** out) {
  static thread_local bool nested = false;
  if (nested || self != g_hookedDevice || g_proxyDevice == nullptr || !d3d12::called_by_dawn(__builtin_return_address(0))) {
    return g_createQueue(self, desc, riid, out);
  }
  nested = true;
  const HRESULT hr = g_proxyDevice->CreateCommandQueue(desc, riid, out);
  nested = false;
  return hr;
}

bool is_nvidia(IUnknown* adapter) {
  IDXGIAdapter* dxgi = nullptr;
  if (adapter == nullptr || FAILED(adapter->QueryInterface(__uuidof(IDXGIAdapter), reinterpret_cast<void**>(&dxgi)))) {
    return false;
  }
  DXGI_ADAPTER_DESC desc{};
  const bool ok = SUCCEEDED(dxgi->GetDesc(&desc)) && desc.VendorId == kNvidia;
  dxgi->Release();
  return ok;
}

void on_device(IUnknown* adapter, IUnknown* created) {
  ID3D12Device* device = nullptr;
  if (!g_initialized || g_hookedDevice != nullptr || !is_nvidia(adapter) ||
      FAILED(created->QueryInterface(__uuidof(ID3D12Device), reinterpret_cast<void**>(&device)))) {
    return;
  }
  if (!check(p_slSetD3DDevice(device), "slSetD3DDevice")) {
    device->Release();
    return;
  }
  g_hookedDevice = device; // keeps its reference: the vtable stays patched
  void* proxy = device;
  if (check(p_slUpgradeInterface(&proxy), "slUpgradeInterface(device)") && proxy != device) {
    g_proxyDevice = static_cast<ID3D12Device*>(proxy);
    auto** vtable = *reinterpret_cast<void***>(device);
    g_createQueue = reinterpret_cast<CreateQueue>(vtable[8]);
    d3d12::replace_pointer(&vtable[8], reinterpret_cast<void*>(create_queue));
  }
}

template <typename T>
bool feature_function(sl::Feature feature, const char* symbol, T*& out) {
  void* function = nullptr;
  if (p_slGetFeatureFunction(feature, symbol, function) != sl::Result::eOk) {
    function = nullptr;
  }
  out = reinterpret_cast<T*>(function);
  return out != nullptr;
}

sl::FrameToken* token(uint32_t id) {
  sl::FrameToken* result = nullptr;
  return p_slGetNewFrameToken(result, &id) == sl::Result::eOk ? result : nullptr;
}

void marker(sl::PCLMarker which) {
  if (p_slPCLSetMarker != nullptr) {
    if (auto* t = token(g_frameId)) {
      p_slPCLSetMarker(which, *t);
    }
  }
}

// Streamline multiplies row vectors, so it takes the transpose.
sl::float4x4 to_sl(const Matrix& m) {
  sl::float4x4 out;
  for (int r = 0; r < 4; ++r) {
    out.row[r] = sl::float4(static_cast<float>(m[r]), static_cast<float>(m[4 + r]), static_cast<float>(m[8 + r]),
                            static_cast<float>(m[12 + r]));
  }
  return out;
}

sl::Constants make_constants(const FrameInputs& in) {
  const Matrix projection = projection_of(in.camera);
  const Matrix view = view_of(in.camera);
  const Matrix clipToView = inverse(projection);
  const Matrix viewToWorld = inverse(view);
  const Matrix clipToWorld = multiply(viewToWorld, clipToView);
  const Matrix toPrevious =
      multiply(multiply(projection_of(in.previousCamera), view_of(in.previousCamera)), clipToWorld);

  sl::Constants c;
  c.cameraViewToClip = to_sl(projection);
  c.clipToCameraView = to_sl(clipToView);
  c.clipToPrevClip = to_sl(toPrevious);
  c.prevClipToClip = to_sl(inverse(toPrevious));
  c.jitterOffset = sl::float2(in.jitterX, in.jitterY);
  static const char* const scale = std::getenv("LYOKO_MOTION_SCALE"); // to check the convention
  static const float motionScale = scale != nullptr ? static_cast<float>(std::atof(scale)) : 1.f;
  c.mvecScale = sl::float2(motionScale, motionScale);
  c.cameraPinholeOffset = sl::float2(0.f, 0.f);
  const CameraShape shape = shape_of(in.camera);
  const auto vector = [](const std::array<float, 3>& v) { return sl::float3(v[0], v[1], v[2]); };
  c.cameraPos = vector(shape.position);
  c.cameraRight = vector(shape.right);
  c.cameraUp = vector(shape.up);
  c.cameraFwd = vector(shape.forward);
  c.cameraNear = shape.nearPlane;
  c.cameraFar = shape.farPlane;
  c.cameraFOV = shape.fovVertical;
  c.cameraAspectRatio = shape.aspect;
  c.depthInverted = sl::Boolean::eTrue;
  c.cameraMotionIncluded = sl::Boolean::eTrue;
  c.motionVectors3D = sl::Boolean::eFalse;
  c.motionVectorsDilated = sl::Boolean::eFalse;
  c.motionVectorsJittered = sl::Boolean::eFalse;
  c.orthographicProjection = sl::Boolean::eFalse;
  c.reset = in.reset ? sl::Boolean::eTrue : sl::Boolean::eFalse;
  return c;
}

sl::DLSSMode to_mode(int quality) {
  switch (quality) {
  case 1:
    return sl::DLSSMode::eDLAA;
  case 2:
    return sl::DLSSMode::eMaxQuality;
  case 3:
    return sl::DLSSMode::eBalanced;
  case 4:
    return sl::DLSSMode::eMaxPerformance;
  case 5:
    return sl::DLSSMode::eUltraPerformance;
  default:
    return sl::DLSSMode::eOff;
  }
}

void apply_generation(int count) {
  if (count == g_appliedGenerated || p_slDLSSGSetOptions == nullptr || !g_generationOk) {
    return;
  }
  sl::DLSSGOptions options;
  options.mode = count > 0 ? sl::DLSSGMode::eOn : sl::DLSSGMode::eOff;
  options.numFramesToGenerate = static_cast<uint32_t>(std::max(count, 1));
  options.flags = sl::DLSSGFlags::eRetainResourcesWhenOff;
  if (check(p_slDLSSGSetOptions(sl::ViewportHandle(0), options), "slDLSSGSetOptions")) {
    Log.info("Frame Generation {}", count > 0 ? fmt::format("x{}", count + 1) : "off");
    g_appliedGenerated = count;
  }
  g_generating = count > 0;
}
} // namespace

bool prepare() noexcept {
  if (const char* off = std::getenv("LYOKO_NO_STREAMLINE"); off != nullptr && *off == '1') {
    return false;
  }
  const std::wstring directory = exe_directory() + L"\\streamline";
  const std::wstring dll = directory + L"\\sl.interposer.dll";
  wchar_t system[MAX_PATH]{};
  GetSystemDirectoryW(system, MAX_PATH);
  if (GetFileAttributesW((std::wstring(system) + L"\\nvapi64.dll").c_str()) == INVALID_FILE_ATTRIBUTES) {
    Log.info("No NVIDIA driver, DLSS is unavailable");
    return false;
  }
  if (GetFileAttributesW(dll.c_str()) == INVALID_FILE_ATTRIBUTES) {
    Log.info("No streamline folder next to the game, DLSS is unavailable");
    return false;
  }
  if (!sl::security::verifyEmbeddedSignature(dll.c_str())) {
    Log.warn("sl.interposer.dll is not signed by NVIDIA, not loading it");
    return false;
  }
  g_interposer = LoadLibraryExW(dll.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
  if (g_interposer == nullptr) {
    Log.warn("Streamline could not be loaded (error {})", GetLastError());
    return false;
  }
  const auto load = [](const char* symbol, auto& out) {
    out = reinterpret_cast<std::remove_reference_t<decltype(out)>>(GetProcAddress(g_interposer, symbol));
    return out != nullptr;
  };
  bool ok = load("slInit", p_slInit);
  ok &= load("slShutdown", p_slShutdown);
  ok &= load("slSetD3DDevice", p_slSetD3DDevice);
  ok &= load("slUpgradeInterface", p_slUpgradeInterface);
  ok &= load("slGetFeatureFunction", p_slGetFeatureFunction);
  ok &= load("slGetNewFrameToken", p_slGetNewFrameToken);
  ok &= load("slSetConstants", p_slSetConstants);
  ok &= load("slSetTagForFrame", p_slSetTagForFrame);
  ok &= load("slIsFeatureSupported", p_slIsFeatureSupported);
  ok &= load("slEvaluateFeature", p_slEvaluateFeature);
  if (!ok) {
    Log.warn("sl.interposer.dll lacks expected functions");
    return false;
  }

  static const std::wstring pluginDirectory = directory;
  static const wchar_t* paths[] = {pluginDirectory.c_str()};
  static const sl::Feature features[] = {sl::kFeatureDLSS, sl::kFeatureDLSS_G, sl::kFeatureReflex, sl::kFeaturePCL};
  sl::Preferences preferences;
  preferences.showConsole = false;
  preferences.logLevel = std::getenv("LYOKO_SL_LOG") != nullptr ? sl::LogLevel::eVerbose : sl::LogLevel::eDefault;
  preferences.pathsToPlugins = paths;
  preferences.numPathsToPlugins = 1;
  preferences.logMessageCallback = on_sl_message;
  preferences.flags = sl::PreferenceFlags::eDisableCLStateTracking | sl::PreferenceFlags::eUseManualHooking |
                      sl::PreferenceFlags::eUseFrameBasedResourceTagging | sl::PreferenceFlags::eUseDXGIFactoryProxy;
  preferences.featuresToLoad = features;
  preferences.numFeaturesToLoad = static_cast<uint32_t>(std::size(features));
  preferences.engine = sl::EngineType::eCustom;
  preferences.engineVersion = "1.0";
  preferences.projectId = "6f1d6c52-3b0e-4a5e-9a41-5d2f6b7c8e90";
  preferences.renderAPI = sl::RenderAPI::eD3D12;
  if (!check(p_slInit(preferences, sl::kSDKVersion), "slInit")) {
    return false;
  }
  g_initialized = true;
  if (!hook_dawn({.factory = on_factory, .device = on_device})) {
    Log.warn("webgpu_dawn.dll does not import GetProcAddress, Frame Generation is unavailable");
  }
  return true;
}

void attach() noexcept {
  if (!g_initialized || g_attached) {
    return;
  }
  if (g_hookedDevice != device()) {
    Log.info("The game does not run on an NVIDIA GPU, DLSS is unavailable");
    return;
  }
  LUID luid{};
#if defined(__MINGW32__)
  device()->GetAdapterLuid(&luid);
#else
  luid = device()->GetAdapterLuid();
#endif
  sl::AdapterInfo adapter;
  adapter.deviceLUID = reinterpret_cast<uint8_t*>(&luid);
  adapter.deviceLUIDSizeInBytes = sizeof(luid);
  const auto dlss = p_slIsFeatureSupported(sl::kFeatureDLSS, adapter);
  const auto generation = p_slIsFeatureSupported(sl::kFeatureDLSS_G, adapter);
  const auto reflex = p_slIsFeatureSupported(sl::kFeatureReflex, adapter);
  Log.info("DLSS {}, Frame Generation {}, Reflex {}", name(dlss), name(generation), name(reflex));

  g_attached = true;
  g_dlssOk = dlss == sl::Result::eOk && feature_function(sl::kFeatureDLSS, "slDLSSSetOptions", p_slDLSSSetOptions);
  feature_function(sl::kFeatureReflex, "slReflexSetOptions", p_slReflexSetOptions);
  feature_function(sl::kFeatureReflex, "slReflexSleep", p_slReflexSleep);
  feature_function(sl::kFeaturePCL, "slPCLSetMarker", p_slPCLSetMarker);
  const bool generationFunctions = feature_function(sl::kFeatureDLSS_G, "slDLSSGSetOptions", p_slDLSSGSetOptions) &&
                                   feature_function(sl::kFeatureDLSS_G, "slDLSSGGetState", p_slDLSSGGetState);
  if (generation == sl::Result::eOk && reflex == sl::Result::eOk && generationFunctions && g_proxyDevice != nullptr &&
      p_slReflexSetOptions != nullptr) {
    sl::ReflexOptions options;
    options.mode = sl::ReflexMode::eLowLatency;
    check(p_slReflexSetOptions(options), "slReflexSetOptions");
    g_generationOk = true;
    g_maxGenerated = 1;
    sl::DLSSGState state;
    if (p_slDLSSGGetState(sl::ViewportHandle(0), state, nullptr) == sl::Result::eOk &&
        state.numFramesToGenerateMax != 0) {
      g_maxGenerated = state.numFramesToGenerateMax;
    }
  }
}

void shutdown() noexcept {
  if (!g_initialized) {
    return;
  }
  g_dlssOk = false;
  g_generationOk = false;
  p_slShutdown();
  g_initialized = false;
}

bool available() noexcept { return g_attached && (g_dlssOk || g_generationOk); }

Status status() noexcept {
  return {
      .upscaling = g_dlssOk,
      .frameGeneration = g_generationOk,
      .maxGeneratedFrames = g_maxGenerated,
      .presentedPerFrame = g_presentedPerFrame,
      .generating = g_generating,
  };
}

bool evaluate(const FrameInputs& in, bool warmUp) noexcept {
  g_frameHasInputs = false;
  if (!available()) {
    return false;
  }
  auto* entry = open_list();
  auto* frame = token(g_frameId);
  if (entry == nullptr || frame == nullptr) {
    return false;
  }
  const sl::ViewportHandle viewport(0);
  const bool upscale = in.quality > 0 && g_dlssOk;
  bool ok = check(p_slSetConstants(make_constants(in), *frame, viewport), "slSetConstants");

  constexpr auto kRead = static_cast<D3D12_RESOURCE_STATES>(D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE |
                                                            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
  constexpr auto kWrite = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
  constexpr auto kCommon = D3D12_RESOURCE_STATE_COMMON;
  std::array<D3D12_RESOURCE_BARRIER, 4> barriers{transition(*in.color, kCommon, kRead),
                                                 transition(*in.depth, kCommon, kRead),
                                                 transition(*in.motion, kCommon, kRead)};
  UINT barrierCount = 3;
  if (upscale) {
    barriers[barrierCount++] = transition(*in.output, kCommon, kWrite);
  }
  entry->list->ResourceBarrier(barrierCount, barriers.data());

  sl::Resource color(sl::ResourceType::eTex2d, in.color->resource, static_cast<uint32_t>(kRead));
  sl::Resource depth(sl::ResourceType::eTex2d, in.depth->resource, static_cast<uint32_t>(kRead));
  sl::Resource motion(sl::ResourceType::eTex2d, in.motion->resource, static_cast<uint32_t>(kRead));
  sl::Resource output(sl::ResourceType::eTex2d, upscale ? in.output->resource : nullptr, static_cast<uint32_t>(kWrite));
  const sl::Extent render{0, 0, in.render.width, in.render.height};
  const sl::Extent display{0, 0, in.display.width, in.display.height};
  constexpr auto kNow = sl::ResourceLifecycle::eOnlyValidNow;
  const std::array tags{
      sl::ResourceTag(&depth, sl::kBufferTypeDepth, kNow, &render),
      sl::ResourceTag(&motion, sl::kBufferTypeMotionVectors, kNow, &render),
      sl::ResourceTag(&color, sl::kBufferTypeScalingInputColor, kNow, &render),
      sl::ResourceTag(&output, sl::kBufferTypeScalingOutputColor, kNow, &display),
  };
  ok &= check(p_slSetTagForFrame(*frame, viewport, tags.data(), upscale ? 4 : 2,
                                 reinterpret_cast<sl::CommandBuffer*>(entry->list)),
              "slSetTagForFrame");

  bool upscaled = false;
  if (upscale && ok) {
    sl::DLSSOptions options;
    options.mode = to_mode(in.quality);
    options.outputWidth = in.display.width;
    options.outputHeight = in.display.height;
    options.colorBuffersHDR = sl::Boolean::eFalse;
    const auto preset = static_cast<sl::DLSSPreset>(in.preset);
    options.dlaaPreset = options.qualityPreset = options.balancedPreset = options.performancePreset =
        options.ultraPerformancePreset = preset;
    if (!g_dlssOptionsSet || options.mode != g_dlssOptions.mode || options.outputWidth != g_dlssOptions.outputWidth ||
        options.outputHeight != g_dlssOptions.outputHeight || options.dlaaPreset != g_dlssOptions.dlaaPreset) {
      g_dlssOptionsSet = check(p_slDLSSSetOptions(viewport, options), "slDLSSSetOptions");
      g_dlssOptions = options;
      Log.info("DLSS {}x{} -> {}x{}", in.render.width, in.render.height, in.display.width, in.display.height);
    }
    const sl::BaseStructure* inputs[] = {&viewport};
    upscaled = check(p_slEvaluateFeature(sl::kFeatureDLSS, *frame, inputs, 1,
                                         reinterpret_cast<sl::CommandBuffer*>(entry->list)),
                     "slEvaluateFeature(DLSS)");
  }

  // LYOKO_HUDLESS=1: the scene before the HUD, as the guide of DLSS-G asks for. Not given otherwise: the game draws its
  // glow after the HUD and over the whole picture, so this one differs from the final picture everywhere. DLSS-G takes
  // the glow for HUD and frays bright thin lines in the generated frames. The HUD holds practically as still without it.
  const auto& surface = g_graphicsConfig.surfaceConfiguration;
  static const bool tagHudless = std::getenv("LYOKO_HUDLESS") != nullptr;
  if (ok && tagHudless && g_wantedGenerated > 0 && in.display.width == surface.width && in.display.height == surface.height &&
      (upscaled || (in.render.width == in.display.width && in.render.height == in.display.height))) {
    const sl::ResourceTag hudless(upscaled ? &output : &color, sl::kBufferTypeHUDLessColor, kNow, &display);
    static_cast<void>(check(p_slSetTagForFrame(*frame, viewport, &hudless, 1, reinterpret_cast<sl::CommandBuffer*>(entry->list)),
                            "slSetTagForFrame(HUD-less)"));
    static bool logged = false;
    if (!logged) {
      logged = true;
      Log.info("Frame Generation gets the scene without the HUD");
    }
  }

  for (UINT i = 0; i < barrierCount; ++i) {
    std::swap(barriers[i].Transition.StateBefore, barriers[i].Transition.StateAfter);
  }
  entry->list->ResourceBarrier(barrierCount, barriers.data());
  execute(*entry);
  g_frameHasInputs = ok && !warmUp;
  return upscaled;
}

void set_generated_frames(int count) noexcept { g_wantedGenerated = count; }

int generated_frames() noexcept {
  return g_generationOk ? std::clamp(g_wantedGenerated.load(), 0, static_cast<int>(g_maxGenerated.load())) : 0;
}

void before_submit() noexcept {
  if (g_generationOk) {
    marker(sl::PCLMarker::eSimulationEnd);
    marker(sl::PCLMarker::eRenderSubmitStart);
  }
}

void after_submit() noexcept {
  if (g_generationOk) {
    marker(sl::PCLMarker::eRenderSubmitEnd);
  }
}

void before_present() noexcept {
  if (!g_generationOk) {
    return;
  }
  g_framesWithInputs = g_frameHasInputs ? g_framesWithInputs + 1 : 0;
  apply_generation(g_framesWithInputs >= kWarmFrames ? generated_frames() : 0);
  marker(sl::PCLMarker::ePresentStart);
}

void after_present() noexcept {
  if (!g_generationOk) {
    ++g_frameId;
    return;
  }
  marker(sl::PCLMarker::ePresentEnd);
  sl::DLSSGState state;
  if (p_slDLSSGGetState(sl::ViewportHandle(0), state, nullptr) == sl::Result::eOk) {
    if (state.numFramesToGenerateMax != 0) {
      g_maxGenerated = state.numFramesToGenerateMax;
    }
    const float shown = g_appliedGenerated > 0 ? static_cast<float>(std::max(state.numFramesActuallyPresented, 1u)) : 1.f;
    g_presentedPerFrame = g_presentedPerFrame * 0.9f + shown * 0.1f;
    if (g_appliedGenerated > 0) {
      static uint32_t rendered = 0, displayed = 0;
      ++rendered;
      displayed += state.numFramesActuallyPresented;
      if (rendered == 600) {
        Log.info("Frame Generation: {} frames rendered, {} shown", rendered, displayed);
        rendered = displayed = 0;
      }
    }
    static auto last = sl::DLSSGStatus::eOk;
    if (state.status != last) {
      last = state.status;
      Log.info("Frame Generation status {:#x}", static_cast<uint32_t>(last));
    }
  }
  ++g_frameId;
  g_frameHasInputs = false;
  if (g_wantedGenerated > 0 && p_slReflexSleep != nullptr) {
    if (auto* t = token(g_frameId)) {
      p_slReflexSleep(*t);
    }
  }
  marker(sl::PCLMarker::eSimulationStart);
}

void suspend_frame_generation() noexcept {
  if (g_generationOk && g_appliedGenerated > 0) {
    apply_generation(0);
    g_framesWithInputs = 0;
  }
}

} // namespace aurora::webgpu::upscaler::streamline

#elif defined(_WIN32)

namespace aurora::webgpu::upscaler::streamline {
bool prepare() noexcept { return false; }
void attach() noexcept {}
void shutdown() noexcept {}
bool available() noexcept { return false; }
Status status() noexcept { return {}; }
bool evaluate(const FrameInputs&, bool) noexcept { return false; }
void set_generated_frames(int) noexcept {}
int generated_frames() noexcept { return 0; }
void before_submit() noexcept {}
void after_submit() noexcept {}
void before_present() noexcept {}
void after_present() noexcept {}
void suspend_frame_generation() noexcept {}
} // namespace aurora::webgpu::upscaler::streamline

#endif

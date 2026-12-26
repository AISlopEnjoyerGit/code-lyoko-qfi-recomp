#include "fsr.hpp"

#include "gpu.hpp"
#include "upscaler_d3d12.hpp"
#include "../internal.hpp"
#include "../window.hpp"

#if defined(_WIN32) && defined(AURORA_FSR)

#include <api/include/ffx_api.h>
#include <api/include/ffx_api_types.h>
#include <api/include/dx12/ffx_api_dx12.h>
#include <framegeneration/include/dx12/ffx_api_framegeneration_dx12.h>
#include <framegeneration/include/ffx_framegeneration.h>
#include <upscalers/include/ffx_upscale.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <string>
#include <vector>

namespace aurora::webgpu::upscaler::fsr {
using namespace d3d12;
namespace {
constexpr Module Log{"aurora::fsr"};

// Frames with inputs before generation starts, so menus and loading screens do not switch it on and off
constexpr int kWarmFrames = 3;

PfnFfxCreateContext p_create = nullptr;
PfnFfxDestroyContext p_destroy = nullptr;
PfnFfxConfigure p_configure = nullptr;
PfnFfxQuery p_query = nullptr;
PfnFfxDispatch p_dispatch = nullptr;

bool g_loaded = false;
bool g_mayGenerate = false;
std::atomic_bool g_upscaleOk{false};
std::atomic_bool g_generationOk{false};
std::atomic_int g_wanted{0};
std::atomic<float> g_presentedPerFrame{1.f};
std::atomic_bool g_generating{false};
std::string g_version;

// Render worker state
ffxContext g_upscale = nullptr;
Extent g_upscaleRender, g_upscaleDisplay;
ffxContext g_generation = nullptr;
Extent g_generationDisplay, g_generationRender;
uint32_t g_generationFormat = 0;
bool g_generationOn = false;
bool g_frameHasInputs = false;
int g_framesWithInputs = 0;
uint64_t g_frameId = 1;
std::chrono::steady_clock::time_point g_lastScene;
uint32_t g_errorsLogged = 0;

// AMD's swap chain in the place of the one of DXGI, only while generated frames are asked for
ffxContext g_swapChainContext = nullptr;
IDXGISwapChain4* g_swapChain = nullptr; // Dawn holds the reference

using CreateForHwnd = HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory2*, IUnknown*, HWND, const DXGI_SWAP_CHAIN_DESC1*,
                                                  const DXGI_SWAP_CHAIN_FULLSCREEN_DESC*, IDXGIOutput*, IDXGISwapChain1**);
CreateForHwnd g_createForHwnd = nullptr;

bool check(ffxReturnCode_t code, const char* what) {
  if (code == FFX_API_RETURN_OK) {
    return true;
  }
  if (g_errorsLogged++ < 20) {
    Log.warn("{} -> {}", what, code);
  }
  return false;
}

void on_message(uint32_t type, const wchar_t* message) {
  static std::atomic_int count{0};
  if (count++ < 40) {
    std::string text;
    for (; message != nullptr && *message != 0; ++message) {
      text += *message < 128 ? static_cast<char>(*message) : '?';
    }
    Log.info("{}: {}", type == FFX_API_MESSAGE_TYPE_ERROR ? "error" : "warning", text);
  }
}

std::string version_of(ffxContext& context) {
  ffxQueryGetProviderVersion query{};
  query.header.type = FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
  return p_query(&context, &query.header) == FFX_API_RETURN_OK && query.versionName != nullptr ? query.versionName : "?";
}

// The versions this card can run, the first one is the default.
std::vector<std::string> versions_for(uint64_t type) {
  uint64_t count = 0;
  ffxQueryDescGetVersions query{};
  query.header.type = FFX_API_QUERY_DESC_TYPE_GET_VERSIONS;
  query.createDescType = type;
  query.device = device();
  query.outputCount = &count;
  if (p_query(nullptr, &query.header) != FFX_API_RETURN_OK || count == 0) {
    return {};
  }
  std::vector<uint64_t> ids(count);
  std::vector<const char*> names(count);
  query.versionIds = ids.data();
  query.versionNames = names.data();
  if (p_query(nullptr, &query.header) != FFX_API_RETURN_OK) {
    return {};
  }
  std::vector<std::string> result;
  for (const char* name : names) {
    result.emplace_back(name != nullptr ? name : "?");
  }
  return result;
}

ffxCreateBackendDX12Desc backend() {
  ffxCreateBackendDX12Desc desc{};
  desc.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12;
  desc.device = device();
  return desc;
}

HRESULT STDMETHODCALLTYPE create_for_hwnd(IDXGIFactory2* self, IUnknown* gameQueue, HWND window, const DXGI_SWAP_CHAIN_DESC1* desc,
                                          const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* fullscreen, IDXGIOutput* output,
                                          IDXGISwapChain1** out) {
  static thread_local bool nested = false;
  if (nested || g_wanted <= 0 || !g_mayGenerate || desc == nullptr || out == nullptr || !called_by_dawn(__builtin_return_address(0))) {
    return g_createForHwnd(self, gameQueue, window, desc, fullscreen, output, out);
  }
  ID3D12CommandQueue* directQueue = nullptr;
  if (FAILED(gameQueue->QueryInterface(__uuidof(ID3D12CommandQueue), reinterpret_cast<void**>(&directQueue)))) {
    return g_createForHwnd(self, gameQueue, window, desc, fullscreen, output, out);
  }
  DXGI_SWAP_CHAIN_DESC1 wanted = *desc;
  DXGI_SWAP_CHAIN_FULLSCREEN_DESC wantedFullscreen{};
  if (fullscreen != nullptr) {
    wantedFullscreen = *fullscreen;
  }
  IDXGISwapChain4* chain = nullptr;
  ffxCreateContextDescFrameGenerationSwapChainVersionDX12 version{};
  version.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATIONSWAPCHAIN_VERSION_DX12;
  version.version = FFX_FRAMEGENERATION_SWAPCHAIN_DX12_VERSION;
  ffxCreateContextDescFrameGenerationSwapChainForHwndDX12 create{};
  create.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATIONSWAPCHAIN_FOR_HWND_DX12;
  create.header.pNext = &version.header;
  create.swapchain = &chain;
  create.hwnd = window;
  create.desc = &wanted;
  create.fullscreenDesc = fullscreen != nullptr ? &wantedFullscreen : nullptr;
  create.dxgiFactory = self;
  create.gameQueue = directQueue;
  nested = true;
  const bool ok = check(p_create(&g_swapChainContext, &create.header, nullptr), "ffxCreateContext(swap chain)") && chain != nullptr;
  nested = false;
  directQueue->Release();
  if (!ok) {
    g_swapChainContext = nullptr;
    g_generationOk = false;
    return g_createForHwnd(self, gameQueue, window, desc, fullscreen, output, out);
  }
  g_swapChain = chain;
  *out = chain;
  Log.info("Swap chain {} for generated frames, {}x{}", version_of(g_swapChainContext), wanted.Width, wanted.Height);
  return S_OK;
}

void on_factory(void** created) {
  IDXGIFactory2* factory = nullptr;
  if (g_createForHwnd != nullptr ||
      FAILED(static_cast<IUnknown*>(*created)->QueryInterface(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&factory)))) {
    return;
  }
  auto** vtable = *reinterpret_cast<void***>(factory);
  g_createForHwnd = reinterpret_cast<CreateForHwnd>(vtable[15]);
  replace_pointer(&vtable[15], reinterpret_cast<void*>(create_for_hwnd));
  factory->Release();
}

FfxApiResource resource_of(const SharedTexture* texture, uint32_t state) {
  return ffxApiGetResourceDX12(static_cast<ID3D12Resource*>(texture->resource), state);
}

bool ensure_upscale(const FrameInputs& in) {
  const Extent render{std::max(in.color->width, in.render.width), std::max(in.color->height, in.render.height)};
  if (g_upscale != nullptr && g_upscaleRender.width == render.width && g_upscaleRender.height == render.height &&
      g_upscaleDisplay.width == in.display.width && g_upscaleDisplay.height == in.display.height) {
    return true;
  }
  if (g_upscale != nullptr) {
    wait_idle();
    p_destroy(&g_upscale, nullptr);
    g_upscale = nullptr;
  }
  auto backendDesc = backend();
  ffxCreateContextDescUpscaleVersion version{};
  version.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE_VERSION;
  version.header.pNext = &backendDesc.header;
  version.version = FFX_UPSCALER_VERSION;
  ffxCreateContextDescUpscale create{};
  create.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
  create.header.pNext = &version.header;
  // the colours of the game are the ones for the screen, not light
  create.flags = FFX_UPSCALE_ENABLE_DEPTH_INVERTED | FFX_UPSCALE_ENABLE_AUTO_EXPOSURE | FFX_UPSCALE_ENABLE_NON_LINEAR_COLORSPACE;
  create.maxRenderSize = {render.width, render.height};
  create.maxUpscaleSize = {in.display.width, in.display.height};
  create.fpMessage = on_message;
  if (!check(p_create(&g_upscale, &create.header, nullptr), "ffxCreateContext(upscale)")) {
    g_upscale = nullptr;
    g_upscaleOk = false;
    return false;
  }
  g_upscaleRender = render;
  g_upscaleDisplay = in.display;
  Log.info("FSR {} {}x{} -> {}x{}", version_of(g_upscale), in.render.width, in.render.height, in.display.width, in.display.height);
  return true;
}

ffxReturnCode_t generate(ffxDispatchDescFrameGeneration* params, void* context) {
  return p_dispatch(static_cast<ffxContext*>(context), &params->header);
}

bool configure_generation(bool on, const Extent& display, const SharedTexture* hudless = nullptr) {
  if (g_generation == nullptr || g_swapChain == nullptr) {
    return false;
  }
  const auto& surface = g_graphicsConfig.surfaceConfiguration;
  ffxConfigureDescFrameGeneration desc{};
  desc.header.type = FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATION;
  desc.swapChain = g_swapChain;
  desc.frameGenerationCallback = on ? generate : nullptr;
  desc.frameGenerationCallbackUserContext = on ? &g_generation : nullptr;
  desc.frameGenerationEnabled = on;
  static const char* const debug = std::getenv("LYOKO_FSR_DEBUG"); // 1: lines at the sides of generated frames, 2: only those
  desc.flags = debug != nullptr ? FFX_FRAMEGENERATION_FLAG_DRAW_DEBUG_TEAR_LINES : 0;
  desc.onlyPresentGenerated = debug != nullptr && *debug == '2';
  desc.generationRect = {static_cast<int32_t>((surface.width - std::min(surface.width, display.width)) / 2),
                         static_cast<int32_t>((surface.height - std::min(surface.height, display.height)) / 2),
                         static_cast<int32_t>(display.width), static_cast<int32_t>(display.height)};
  desc.frameID = g_frameId;
  if (on && hudless != nullptr) {
    desc.HUDLessColor = resource_of(hudless, FFX_API_RESOURCE_STATE_COMMON);
  }
  if (!check(p_configure(&g_generation, &desc.header), "ffxConfigure(frame generation)")) {
    return false;
  }
  if (on != g_generationOn) {
    g_generationOn = on;
    g_generating = on;
    Log.info("Frame Generation {}", on ? "x2" : "off");
  }
  return true;
}

void destroy_generation() {
  if (g_generation == nullptr) {
    return;
  }
  configure_generation(false, g_generationDisplay); // also waits for the frames under way
  wait_idle();
  p_destroy(&g_generation, nullptr);
  g_generation = nullptr;
  g_generationOn = false;
  g_generating = false;
  g_framesWithInputs = 0;
}

bool ensure_generation(const FrameInputs& in) {
  const auto& surface = g_graphicsConfig.surfaceConfiguration;
  const auto format = ffxApiGetSurfaceFormatDX12(to_dxgi(surface.format));
  const Extent render{in.depth->width, in.depth->height};
  if (g_generation != nullptr && g_generationDisplay.width == surface.width && g_generationDisplay.height == surface.height &&
      g_generationRender.width == render.width && g_generationRender.height == render.height && g_generationFormat == format) {
    return true;
  }
  destroy_generation();
  auto backendDesc = backend();
  ffxCreateContextDescFrameGenerationVersion version{};
  version.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION_VERSION;
  version.header.pNext = &backendDesc.header;
  version.version = FFX_FRAMEGENERATION_VERSION;
  ffxCreateContextDescFrameGeneration create{};
  create.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION;
  create.header.pNext = &version.header;
  create.flags = FFX_FRAMEGENERATION_ENABLE_DEPTH_INVERTED;
  create.displaySize = {surface.width, surface.height};
  create.maxRenderSize = {render.width, render.height};
  create.backBufferFormat = format;
  if (!check(p_create(&g_generation, &create.header, nullptr), "ffxCreateContext(frame generation)")) {
    g_generation = nullptr;
    g_generationOk = false;
    return false;
  }
  g_generationDisplay = {surface.width, surface.height};
  g_generationRender = render;
  g_generationFormat = format;
  Log.info("Frame Generation {} ready, {}x{}", version_of(g_generation), surface.width, surface.height);
  return true;
}
} // namespace

bool prepare(bool generation) noexcept {
  if (g_loaded) {
    return true;
  }
  const std::wstring directory = exe_directory() + L"\\fsr\\";
  const std::wstring dll = directory + L"amd_fidelityfx_loader_dx12.dll";
  if (GetFileAttributesW(dll.c_str()) == INVALID_FILE_ATTRIBUTES) {
    Log.info("No fsr folder next to the game, FSR is unavailable");
    return false;
  }
  const HMODULE module = LoadLibraryExW(dll.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
  if (module == nullptr) {
    Log.warn("FSR could not be loaded (error {})", GetLastError());
    return false;
  }
  const auto load = [module](const char* symbol, auto& out) {
    out = reinterpret_cast<std::remove_reference_t<decltype(out)>>(GetProcAddress(module, symbol));
    return out != nullptr;
  };
  bool ok = load("ffxCreateContext", p_create);
  ok &= load("ffxDestroyContext", p_destroy);
  ok &= load("ffxConfigure", p_configure);
  ok &= load("ffxQuery", p_query);
  ok &= load("ffxDispatch", p_dispatch);
  if (!ok) {
    Log.warn("amd_fidelityfx_loader_dx12.dll lacks expected functions");
    return false;
  }
  g_mayGenerate = generation && hook_dawn({.factory = on_factory});
  g_loaded = true;
  return true;
}

void attach() noexcept {
  if (!g_loaded) {
    return;
  }
  const auto list = [](const std::vector<std::string>& names) {
    std::string text;
    for (const auto& name : names) {
      text += (text.empty() ? "" : ", ") + name;
    }
    return text.empty() ? std::string("none") : text;
  };
  const auto upscalers = versions_for(FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE);
  const auto generators = versions_for(FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION);
  Log.info("FSR for this card: upscaling {}, Frame Generation {}", list(upscalers), list(generators));
  g_upscaleOk = !upscalers.empty();
  g_generationOk = g_mayGenerate && g_createForHwnd != nullptr && !generators.empty();
  g_version = upscalers.empty() ? "" : upscalers.front();
}

void shutdown() noexcept {
  if (!g_loaded) {
    return;
  }
  suspend_frame_generation();
  if (g_upscale != nullptr) {
    p_destroy(&g_upscale, nullptr);
    g_upscale = nullptr;
  }
  g_upscaleOk = false;
  g_generationOk = false;
  g_loaded = false;
}

bool available() noexcept { return g_upscaleOk || g_generationOk; }

Status status() noexcept {
  return {
      .upscaling = g_upscaleOk,
      .frameGeneration = g_generationOk,
      .maxGeneratedFrames = 1,
      .presentedPerFrame = g_presentedPerFrame,
      .generating = g_generating,
      .version = g_version.c_str(),
  };
}

bool evaluate(const FrameInputs& in, bool warmUp) noexcept {
  g_frameHasInputs = false;
  const bool upscale = in.quality > 0 && g_upscaleOk && ensure_upscale(in);
  const bool generation = !warmUp && generated_frames() > 0 && g_swapChainContext != nullptr && ensure_generation(in);
  if (!upscale && !generation) {
    return false;
  }
  auto* entry = open_list();
  if (entry == nullptr) {
    return false;
  }
  const auto now = std::chrono::steady_clock::now();
  const float elapsed = std::chrono::duration<float, std::milli>(now - g_lastScene).count();
  g_lastScene = now;
  const float frameTime = std::clamp(elapsed, 1.f, 100.f);
  const CameraShape camera = shape_of(in.camera);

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

  const auto depth = resource_of(in.depth, FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ);
  const auto motion = resource_of(in.motion, FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ);
  // the vectors are in pictures
  static const char* const scaleText = std::getenv("LYOKO_MOTION_SCALE"); // to check the convention
  static const float motionScale = scaleText != nullptr ? static_cast<float>(std::atof(scaleText)) : 1.f;
  const FfxApiFloatCoords2D scale{motionScale * static_cast<float>(in.render.width),
                                  motionScale * static_cast<float>(in.render.height)};

  bool upscaled = false;
  if (upscale) {
    ffxDispatchDescUpscale desc{};
    desc.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE;
    desc.commandList = entry->list;
    desc.color = resource_of(in.color, FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ);
    desc.depth = depth;
    desc.motionVectors = motion;
    desc.output = resource_of(in.output, FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
    desc.jitterOffset = {in.jitterX, in.jitterY};
    desc.motionVectorScale = scale;
    desc.renderSize = {in.render.width, in.render.height};
    desc.upscaleSize = {in.display.width, in.display.height};
    desc.frameTimeDelta = frameTime;
    desc.preExposure = 1.f;
    desc.reset = in.reset;
    desc.cameraNear = camera.nearPlane;
    desc.cameraFar = camera.farPlane;
    desc.cameraFovAngleVertical = camera.fovVertical;
    desc.viewSpaceToMetersFactor = 1.f;
    desc.flags = FFX_UPSCALE_FLAG_NON_LINEAR_COLOR_SRGB;
    upscaled = check(p_dispatch(&g_upscale, &desc.header), "ffxDispatch(upscale)");
  }

  bool prepared = false;
  if (generation && configure_generation(g_framesWithInputs >= kWarmFrames, in.display, in.hudless)) {
    ffxDispatchDescFrameGenerationPrepareV2 desc{};
    desc.header.type = FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION_PREPARE_V2;
    desc.frameID = g_frameId;
    desc.commandList = entry->list;
    desc.renderSize = {in.render.width, in.render.height};
    desc.jitterOffset = {in.jitterX, in.jitterY};
    desc.motionVectorScale = scale;
    desc.frameTimeDelta = frameTime;
    desc.reset = in.reset;
    desc.cameraNear = camera.nearPlane;
    desc.cameraFar = camera.farPlane;
    desc.cameraFovAngleVertical = camera.fovVertical;
    desc.viewSpaceToMetersFactor = 1.f;
    desc.depth = depth;
    desc.motionVectors = motion;
    std::copy(camera.position.begin(), camera.position.end(), desc.cameraPosition);
    std::copy(camera.up.begin(), camera.up.end(), desc.cameraUp);
    std::copy(camera.right.begin(), camera.right.end(), desc.cameraRight);
    std::copy(camera.forward.begin(), camera.forward.end(), desc.cameraForward);
    prepared = check(p_dispatch(&g_generation, &desc.header), "ffxDispatch(prepare)");
  }

  for (UINT i = 0; i < barrierCount; ++i) {
    std::swap(barriers[i].Transition.StateBefore, barriers[i].Transition.StateAfter);
  }
  entry->list->ResourceBarrier(barrierCount, barriers.data());
  execute(*entry);
  g_frameHasInputs = prepared;
  return upscaled;
}

void set_generated_frames(int count) noexcept {
  const int before = g_wanted.exchange(count);
  if ((before > 0) != (count > 0) && g_generationOk) {
    window::push_custom_event(window::CustomEvent::RecreateSurface); // AMD's swap chain comes or goes
  }
}

int generated_frames() noexcept { return g_generationOk ? std::clamp(g_wanted.load(), 0, 1) : 0; }

void before_present() noexcept {
  g_framesWithInputs = g_frameHasInputs ? g_framesWithInputs + 1 : 0;
  if (!g_frameHasInputs && g_generationOn) {
    configure_generation(false, g_generationDisplay);
  }
}

void after_present() noexcept {
  ++g_frameId;
  g_frameHasInputs = false;
  if (g_swapChain == nullptr) {
    return;
  }
  static UINT last = 0;
  UINT count = 0;
  if (FAILED(g_swapChain->GetLastPresentCount(&count))) {
    return;
  }
  const uint32_t shown = count - last;
  last = count;
  if (!g_generationOn || shown > 4) {
    g_presentedPerFrame = 1.f;
    return;
  }
  g_presentedPerFrame = g_presentedPerFrame * 0.9f + static_cast<float>(shown) * 0.1f;
  static uint32_t rendered = 0, displayed = 0;
  ++rendered;
  displayed += shown;
  if (rendered == 600) {
    Log.info("Frame Generation: {} frames rendered, {} shown", rendered, displayed);
    rendered = displayed = 0;
  }
}

void suspend_frame_generation() noexcept {
  destroy_generation();
  if (g_swapChainContext != nullptr) {
    // Dawn lets go of the swap chain itself right after this
    p_destroy(&g_swapChainContext, nullptr);
    g_swapChainContext = nullptr;
  }
  g_swapChain = nullptr;
}

} // namespace aurora::webgpu::upscaler::fsr

#elif defined(_WIN32)

namespace aurora::webgpu::upscaler::fsr {
bool prepare(bool) noexcept { return false; }
void attach() noexcept {}
void shutdown() noexcept {}
bool available() noexcept { return false; }
Status status() noexcept { return {}; }
bool evaluate(const FrameInputs&, bool) noexcept { return false; }
void set_generated_frames(int) noexcept {}
int generated_frames() noexcept { return 0; }
void before_present() noexcept {}
void after_present() noexcept {}
void suspend_frame_generation() noexcept {}
} // namespace aurora::webgpu::upscaler::fsr

#endif

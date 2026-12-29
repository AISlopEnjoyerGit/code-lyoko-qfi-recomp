#include "upscaler.hpp"

#include "fsr.hpp"
#include "gpu.hpp"
#include "streamline.hpp"
#include "upscaler_d3d12.hpp"
#include "../internal.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>

#if defined(_WIN32)

namespace aurora::webgpu::upscaler {
namespace d3d12 {
namespace {
constexpr uint32_t kListCount = 4;

HMODULE g_dawn = nullptr;
Hooks g_hooks;
ID3D12Device* g_nativeDevice = nullptr;
ID3D12CommandQueue* g_nativeQueue = nullptr;

std::array<CommandList, kListCount> g_lists;
uint32_t g_nextList = 0;
ID3D12Fence* g_fence = nullptr;
uint64_t g_fenceValue = 0;
HANDLE g_fenceEvent = nullptr;
} // namespace

std::wstring exe_directory() {
  std::wstring path(1024, L'\0');
  path.resize(GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
  return path.substr(0, path.find_last_of(L"\\/"));
}

HMODULE dawn_module() { return g_dawn; }

bool called_by_dawn(const void* address) {
  HMODULE owner = nullptr;
  return GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            static_cast<LPCWSTR>(address), &owner) &&
         owner == g_dawn;
}

void replace_pointer(void** slot, void* value) {
  DWORD old = 0;
  if (VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) {
    *slot = value;
    VirtualProtect(slot, sizeof(void*), old, &old);
  }
}

namespace {
using CreateFactory2 = HRESULT(WINAPI*)(UINT, REFIID, void**);
using CreateDevice = HRESULT(WINAPI*)(IUnknown*, D3D_FEATURE_LEVEL, REFIID, void**);
CreateFactory2 g_createFactory = nullptr;
CreateDevice g_createDevice = nullptr;

HRESULT WINAPI create_factory(UINT flags, REFIID riid, void** out) {
  const HRESULT hr = g_createFactory(flags, riid, out);
  if (SUCCEEDED(hr) && g_hooks.factory != nullptr && out != nullptr && *out != nullptr) {
    g_hooks.factory(out);
  }
  return hr;
}

HRESULT WINAPI create_device(IUnknown* adapter, D3D_FEATURE_LEVEL level, REFIID riid, void** out) {
  const HRESULT hr = g_createDevice(adapter, level, riid, out);
  if (SUCCEEDED(hr) && g_hooks.device != nullptr && out != nullptr && *out != nullptr) {
    g_hooks.device(adapter, static_cast<IUnknown*>(*out));
  }
  return hr;
}

FARPROC WINAPI get_proc_address(HMODULE module, LPCSTR symbol) {
  const FARPROC real = GetProcAddress(module, symbol);
  if (real == nullptr || reinterpret_cast<uintptr_t>(symbol) < 0x10000) {
    return real;
  }
  if (std::strcmp(symbol, "CreateDXGIFactory2") == 0) {
    g_createFactory = reinterpret_cast<CreateFactory2>(real);
    return reinterpret_cast<FARPROC>(create_factory);
  }
  if (std::strcmp(symbol, "D3D12CreateDevice") == 0) {
    g_createDevice = reinterpret_cast<CreateDevice>(real);
    return reinterpret_cast<FARPROC>(create_device);
  }
  return real;
}

// Dawn finds DXGI and D3D12 with GetProcAddress, so its import of that function is the one place to step in.
bool patch_dawn_imports() {
  auto* base = reinterpret_cast<uint8_t*>(g_dawn);
  const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
  const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
  const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
  bool patched = false;
  for (auto* import = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress);
       dir.VirtualAddress != 0 && import->Name != 0; ++import) {
    const auto* names = reinterpret_cast<const IMAGE_THUNK_DATA*>(base + import->OriginalFirstThunk);
    auto* slots = reinterpret_cast<IMAGE_THUNK_DATA*>(base + import->FirstThunk);
    for (; import->OriginalFirstThunk != 0 && names->u1.AddressOfData != 0; ++names, ++slots) {
      if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) {
        continue;
      }
      const auto* entry = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData);
      if (std::strcmp(reinterpret_cast<const char*>(entry->Name), "GetProcAddress") == 0) {
        replace_pointer(reinterpret_cast<void**>(&slots->u1.Function), reinterpret_cast<void*>(get_proc_address));
        patched = true;
      }
    }
  }
  return patched;
}

// Functions that return a ComPtr take the address of the result as a hidden first argument.
template <typename T>
T* dawn_native(const char* symbol, WGPUDevice device) {
  using Getter = void* (*)(void**, WGPUDevice);
  const auto getter = reinterpret_cast<Getter>(GetProcAddress(g_dawn, symbol));
  void* result = nullptr;
  if (getter != nullptr) {
    getter(&result, device);
  }
  return static_cast<T*>(result);
}
} // namespace

bool hook_dawn(const Hooks& hooks) {
  g_dawn = GetModuleHandleW(L"webgpu_dawn.dll");
  if (g_dawn == nullptr) {
    return false;
  }
  g_hooks = hooks;
  static const bool patched = patch_dawn_imports();
  return patched;
}

bool attach_native(const wgpu::Device& device) {
  if (g_nativeDevice != nullptr) {
    return g_fence != nullptr;
  }
  if (g_dawn == nullptr && (g_dawn = GetModuleHandleW(L"webgpu_dawn.dll")) == nullptr) {
    return false;
  }
  g_nativeDevice = dawn_native<ID3D12Device>(
      "?GetD3D12Device@d3d12@native@dawn@@YA?AV?$ComPtr@UID3D12Device@@@WRL@Microsoft@@PEAUWGPUDeviceImpl@@@Z",
      device.Get());
  g_nativeQueue = dawn_native<ID3D12CommandQueue>("?GetD3D12CommandQueue@d3d12@native@dawn@@YA?AV?$ComPtr@"
                                                  "UID3D12CommandQueue@@@WRL@Microsoft@@PEAUWGPUDeviceImpl@@@Z",
                                                  device.Get());
  if (g_nativeDevice == nullptr || g_nativeQueue == nullptr) {
    return false;
  }
  g_fenceEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  return SUCCEEDED(g_nativeDevice->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence),
                                               reinterpret_cast<void**>(&g_fence)));
}

ID3D12Device* device() { return g_nativeDevice; }
ID3D12CommandQueue* queue() { return g_nativeQueue; }

void wait_idle() {
  if (g_fence == nullptr || g_nativeQueue == nullptr) {
    return;
  }
  g_nativeQueue->Signal(g_fence, ++g_fenceValue);
  if (g_fence->GetCompletedValue() < g_fenceValue) {
    g_fence->SetEventOnCompletion(g_fenceValue, g_fenceEvent);
    WaitForSingleObject(g_fenceEvent, 2000);
  }
}

CommandList* open_list() {
  if (g_nativeDevice == nullptr || g_fence == nullptr) {
    return nullptr;
  }
  auto& entry = g_lists[g_nextList];
  g_nextList = (g_nextList + 1) % kListCount;
  if (entry.allocator == nullptr) {
    if (FAILED(g_nativeDevice->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator),
                                                  reinterpret_cast<void**>(&entry.allocator))) ||
        FAILED(g_nativeDevice->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, entry.allocator, nullptr,
                                             __uuidof(ID3D12GraphicsCommandList),
                                             reinterpret_cast<void**>(&entry.list)))) {
      return nullptr;
    }
    return &entry;
  }
  if (g_fence->GetCompletedValue() < entry.fenceValue) {
    g_fence->SetEventOnCompletion(entry.fenceValue, g_fenceEvent);
    WaitForSingleObject(g_fenceEvent, 1000);
  }
  if (FAILED(entry.allocator->Reset()) || FAILED(entry.list->Reset(entry.allocator, nullptr))) {
    return nullptr;
  }
  return &entry;
}

void execute(CommandList& entry) {
  entry.list->Close();
  ID3D12CommandList* lists[] = {entry.list};
  g_nativeQueue->ExecuteCommandLists(1, lists);
  entry.fenceValue = ++g_fenceValue;
  g_nativeQueue->Signal(g_fence, g_fenceValue);
}

D3D12_RESOURCE_BARRIER transition(const SharedTexture& texture, D3D12_RESOURCE_STATES before,
                                  D3D12_RESOURCE_STATES after) {
  D3D12_RESOURCE_BARRIER barrier{};
  barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
  barrier.Transition.pResource = static_cast<ID3D12Resource*>(texture.resource);
  barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
  barrier.Transition.StateBefore = before;
  barrier.Transition.StateAfter = after;
  return barrier;
}

DXGI_FORMAT to_dxgi(wgpu::TextureFormat format) {
  switch (format) {
  case wgpu::TextureFormat::RGBA8Unorm:
    return DXGI_FORMAT_R8G8B8A8_UNORM;
  case wgpu::TextureFormat::BGRA8Unorm:
    return DXGI_FORMAT_B8G8R8A8_UNORM;
  case wgpu::TextureFormat::RGB10A2Unorm:
    return DXGI_FORMAT_R10G10B10A2_UNORM;
  case wgpu::TextureFormat::RGBA16Float:
    return DXGI_FORMAT_R16G16B16A16_FLOAT;
  case wgpu::TextureFormat::RG16Float:
    return DXGI_FORMAT_R16G16_FLOAT;
  case wgpu::TextureFormat::R32Float:
    return DXGI_FORMAT_R32_FLOAT;
  default:
    return DXGI_FORMAT_UNKNOWN;
  }
}

Matrix multiply(const Matrix& a, const Matrix& b) {
  Matrix out{};
  for (int r = 0; r < 4; ++r) {
    for (int c = 0; c < 4; ++c) {
      for (int k = 0; k < 4; ++k) {
        out[r * 4 + c] += a[r * 4 + k] * b[k * 4 + c];
      }
    }
  }
  return out;
}

Matrix inverse(const Matrix& m) {
  double a[4][8]{};
  for (int r = 0; r < 4; ++r) {
    for (int c = 0; c < 4; ++c) {
      a[r][c] = m[r * 4 + c];
    }
    a[r][4 + r] = 1.0;
  }
  for (int i = 0; i < 4; ++i) {
    int pivot = i;
    for (int r = i + 1; r < 4; ++r) {
      if (std::fabs(a[r][i]) > std::fabs(a[pivot][i])) {
        pivot = r;
      }
    }
    if (std::fabs(a[pivot][i]) < 1e-30) {
      return {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    }
    std::swap(a[i], a[pivot]);
    const double scale = 1.0 / a[i][i];
    for (double& v : a[i]) {
      v *= scale;
    }
    for (int r = 0; r < 4; ++r) {
      if (r != i) {
        const double f = a[r][i];
        for (int c = 0; c < 8; ++c) {
          a[r][c] -= f * a[i][c];
        }
      }
    }
  }
  Matrix out{};
  for (int r = 0; r < 4; ++r) {
    for (int c = 0; c < 4; ++c) {
      out[r * 4 + c] = a[r][4 + c];
    }
  }
  return out;
}

Matrix projection_of(const Camera& camera) {
  Matrix out{};
  std::copy(camera.projection.begin(), camera.projection.end(), out.begin());
  return out;
}

Matrix view_of(const Camera& camera) {
  Matrix out{};
  std::copy(camera.view.begin(), camera.view.end(), out.begin());
  out[15] = 1.0;
  return out;
}

CameraShape shape_of(const Camera& camera) {
  const Matrix projection = projection_of(camera);
  const Matrix viewToWorld = inverse(view_of(camera));
  const auto column = [&](int i, float sign) {
    return std::array<float, 3>{sign * static_cast<float>(viewToWorld[i]), sign * static_cast<float>(viewToWorld[4 + i]),
                                sign * static_cast<float>(viewToWorld[8 + i])};
  };
  CameraShape s;
  s.position = column(3, 1.f);
  s.right = column(0, 1.f);
  s.up = column(1, 1.f);
  s.forward = column(2, -1.f);
  // reversed Z: z' = -(m22 z + m23) for the GX matrix
  const double m22 = -projection[10], m23 = -projection[11];
  s.nearPlane = static_cast<float>(m23 / (m22 - 1.0));
  s.farPlane = std::fabs(m22) > 1e-12 ? static_cast<float>(m23 / m22) : 1e9f;
  s.fovVertical = static_cast<float>(2.0 * std::atan(1.0 / projection[5]));
  s.aspect = static_cast<float>(projection[5] / projection[0]);
  return s;
}
} // namespace d3d12

namespace {
constexpr Module Log{"aurora::upscaler"};

int g_preference = 0;
Kind g_kind = Kind::None;
} // namespace

SharedTexture::~SharedTexture() {
  if (resource != nullptr) {
    static_cast<ID3D12Resource*>(resource)->Release();
  }
}

bool create_shared_texture(SharedTexture& out, uint32_t width, uint32_t height, wgpu::TextureFormat format,
                           bool storage, const char* label) noexcept {
  if (d3d12::g_nativeDevice == nullptr) {
    return false;
  }
  D3D12_HEAP_PROPERTIES heap{};
  heap.Type = D3D12_HEAP_TYPE_DEFAULT;
  D3D12_RESOURCE_DESC desc{};
  desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
  desc.Width = width;
  desc.Height = height;
  desc.DepthOrArraySize = 1;
  desc.MipLevels = 1;
  desc.Format = d3d12::to_dxgi(format);
  desc.SampleDesc.Count = 1;
  desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS; // asked for by Dawn
  if (storage) {
    desc.Flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
  }
  ID3D12Resource* resource = nullptr;
  if (const HRESULT hr = d3d12::g_nativeDevice->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                             D3D12_RESOURCE_STATE_COMMON, nullptr,
                                                             __uuidof(ID3D12Resource), reinterpret_cast<void**>(&resource));
      FAILED(hr)) {
    Log.warn("{}: CreateCommittedResource failed ({:#x})", label, static_cast<uint32_t>(hr));
    return false;
  }

  // Same layout as dawn::native::d3d12::SharedTextureMemoryD3D12ResourceDescriptor, whose constructor has an MSVC ABI.
  struct ResourceDescriptor : wgpu::ChainedStruct {
    void* resource = nullptr;
  } resourceDescriptor;
  resourceDescriptor.sType = static_cast<wgpu::SType>(WGPUSType_SharedTextureMemoryD3D12ResourceDescriptor);
  resourceDescriptor.resource = resource;
  wgpu::SharedTextureMemoryDescriptor memoryDescriptor{};
  memoryDescriptor.nextInChain = &resourceDescriptor;
  memoryDescriptor.label = label;
  out.memory = webgpu::g_device.ImportSharedTextureMemory(&memoryDescriptor);
  const wgpu::TextureDescriptor textureDescriptor{
      .label = label,
      .usage = wgpu::TextureUsage::RenderAttachment | wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::CopySrc |
               wgpu::TextureUsage::CopyDst,
      .dimension = wgpu::TextureDimension::e2D,
      .size = {width, height, 1},
      .format = format,
      .mipLevelCount = 1,
      .sampleCount = 1,
  };
  out.texture = out.memory.CreateTexture(&textureDescriptor);
  if (!out.texture) {
    resource->Release();
    return false;
  }
  out.view = out.texture.CreateView();
  if (out.resource != nullptr) {
    static_cast<ID3D12Resource*>(out.resource)->Release();
  }
  out.resource = resource;
  out.width = width;
  out.height = height;
  out.open = false;
  return true;
}

void begin_access(SharedTexture& texture) noexcept {
  if (texture.open || !texture.memory) {
    return;
  }
  wgpu::SharedTextureMemoryBeginAccessDescriptor descriptor{};
  descriptor.concurrentRead = false;
  descriptor.initialized = true;
  texture.open = static_cast<bool>(texture.memory.BeginAccess(texture.texture, &descriptor));
}

void end_access(SharedTexture& texture) noexcept {
  if (!texture.open) {
    return;
  }
  // Same queue, so submission order is all the synchronization needed and the fences can go.
  wgpu::SharedTextureMemoryEndAccessState state{};
  static_cast<void>(texture.memory.EndAccess(texture.texture, &state));
  texture.open = false;
}

void prefer(int kind) noexcept { g_preference = kind; }

void prepare() noexcept {
  static bool once = false;
  if (once) {
    return;
  }
  once = true;
  if (const char* value = std::getenv("LYOKO_UPSCALER"); value != nullptr) {
    g_preference = std::strcmp(value, "fsr") == 0 ? 2 : std::strcmp(value, "dlss") == 0 ? 1 : 0;
  }
  if (g_preference != 2 && streamline::prepare()) {
    g_kind = Kind::Dlss;
  } else if (g_preference != 1 && fsr::prepare()) {
    g_kind = Kind::Fsr;
  }
}

void attach(const wgpu::Device& device) noexcept {
  if (g_kind == Kind::None || g_backendType != wgpu::BackendType::D3D12) {
    g_kind = Kind::None;
    return;
  }
  if (!d3d12::attach_native(device)) {
    Log.warn("Dawn did not hand out its D3D12 device");
    g_kind = Kind::None;
    return;
  }
  if (g_kind == Kind::Dlss) {
    streamline::attach();
    // A GeForce GTX, or the game running on another card. Streamline owns the swap chain by now, so without generated frames.
    if (!streamline::available() && g_preference != 1 && fsr::prepare(false)) {
      g_kind = Kind::Fsr;
    }
  }
  if (g_kind == Kind::Fsr) {
    fsr::attach();
  }
}

void shutdown() noexcept {
  if (g_kind == Kind::None) {
    return;
  }
  d3d12::wait_idle();
  fsr::shutdown();
  streamline::shutdown();
  g_kind = Kind::None;
}

#define UPSCALER_CALL(call, otherwise) \
  (g_kind == Kind::Dlss ? streamline::call : g_kind == Kind::Fsr ? fsr::call : otherwise)

bool available() noexcept { return UPSCALER_CALL(available(), false); }

Status status() noexcept {
  Status result = UPSCALER_CALL(status(), Status{});
  result.kind = available() ? g_kind : Kind::None;
  return result;
}

bool evaluate(const FrameInputs& inputs, bool warmUp) noexcept { return UPSCALER_CALL(evaluate(inputs, warmUp), false); }

void set_generated_frames(int count) noexcept {
  streamline::set_generated_frames(count);
  fsr::set_generated_frames(count);
}

int generated_frames() noexcept { return UPSCALER_CALL(generated_frames(), 0); }

// DLSS-G keeps the HUD still by itself. FSR bends it with the scene behind unless it is told where it is.
bool wants_hudless() noexcept { return g_kind == Kind::Fsr && fsr::generated_frames() > 0; }

void before_submit() noexcept {
  if (g_kind == Kind::Dlss) {
    streamline::before_submit();
  }
}

void after_submit() noexcept {
  if (g_kind == Kind::Dlss) {
    streamline::after_submit();
  }
}

void before_present() noexcept {
  if (g_kind == Kind::Dlss) {
    streamline::before_present();
  } else if (g_kind == Kind::Fsr) {
    fsr::before_present();
  }
}

void after_present() noexcept {
  if (g_kind == Kind::Dlss) {
    streamline::after_present();
  } else if (g_kind == Kind::Fsr) {
    fsr::after_present();
  }
}

void suspend_frame_generation() noexcept {
  if (g_kind == Kind::Dlss) {
    streamline::suspend_frame_generation();
  } else if (g_kind == Kind::Fsr) {
    fsr::suspend_frame_generation();
  }
}

} // namespace aurora::webgpu::upscaler

#else

namespace aurora::webgpu::upscaler {
SharedTexture::~SharedTexture() = default;
void prefer(int) noexcept {}
void prepare() noexcept {}
void attach(const wgpu::Device&) noexcept {}
void shutdown() noexcept {}
bool available() noexcept { return false; }
Status status() noexcept { return {}; }
bool create_shared_texture(SharedTexture&, uint32_t, uint32_t, wgpu::TextureFormat, bool, const char*) noexcept {
  return false;
}
void begin_access(SharedTexture&) noexcept {}
void end_access(SharedTexture&) noexcept {}
bool evaluate(const FrameInputs&, bool) noexcept { return false; }
void set_generated_frames(int) noexcept {}
int generated_frames() noexcept { return 0; }
bool wants_hudless() noexcept { return false; }
void before_submit() noexcept {}
void after_submit() noexcept {}
void before_present() noexcept {}
void after_present() noexcept {}
void suspend_frame_generation() noexcept {}
} // namespace aurora::webgpu::upscaler

#endif

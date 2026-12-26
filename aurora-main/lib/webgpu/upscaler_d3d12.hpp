#pragma once

// What DLSS and FSR share on D3D12. Only for upscaler.cpp, streamline.cpp and fsr.cpp.

#include "upscaler.hpp"

#if defined(_WIN32)

#include <d3d12.h>
#include <dxgi1_6.h>
#include <windows.h>

#include <string>

namespace aurora::webgpu::upscaler::d3d12 {

struct CommandList {
  ID3D12CommandAllocator* allocator = nullptr;
  ID3D12GraphicsCommandList* list = nullptr;
  uint64_t fenceValue = 0;
};

// Dawn finds DXGI and D3D12 with GetProcAddress. After hook_dawn() these run on whatever it creates through them.
struct Hooks {
  void (*factory)(void** factory) = nullptr;
  void (*device)(IUnknown* adapter, IUnknown* device) = nullptr;
};
bool hook_dawn(const Hooks& hooks);

std::wstring exe_directory();
HMODULE dawn_module();
bool called_by_dawn(const void* returnAddress);
void replace_pointer(void** slot, void* value);

// Dawn's device and queue, once attach_native() has found them.
bool attach_native(const wgpu::Device& device);
ID3D12Device* device();
ID3D12CommandQueue* queue();

CommandList* open_list();
void execute(CommandList& entry);
void wait_idle();
D3D12_RESOURCE_BARRIER transition(const SharedTexture& texture, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after);
DXGI_FORMAT to_dxgi(wgpu::TextureFormat format);

using Matrix = std::array<double, 16>; // row by row, column vectors
Matrix multiply(const Matrix& a, const Matrix& b);
Matrix inverse(const Matrix& m);
Matrix projection_of(const Camera& camera);
Matrix view_of(const Camera& camera);

// Where the camera is and how it sees, in the terms both SDKs ask for.
struct CameraShape {
  std::array<float, 3> position{}, right{}, up{}, forward{};
  float nearPlane = 0.f, farPlane = 0.f;
  float fovVertical = 0.f; // radians
  float aspect = 1.f;
};
CameraShape shape_of(const Camera& camera);

} // namespace aurora::webgpu::upscaler::d3d12

#endif

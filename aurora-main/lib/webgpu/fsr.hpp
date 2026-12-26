#pragma once

// AMD FSR: upscaling and Frame Generation from the DLLs of AMD's SDK. See upscaler.hpp for what the calls do.

#include "upscaler.hpp"

namespace aurora::webgpu::upscaler::fsr {

bool prepare(bool generation = true) noexcept; // whether it is there to be used
void attach() noexcept;
void shutdown() noexcept;
bool available() noexcept;
Status status() noexcept;
bool evaluate(const FrameInputs& inputs, bool warmUp) noexcept;
void set_generated_frames(int count) noexcept;
int generated_frames() noexcept;
void before_present() noexcept;
void after_present() noexcept;
void suspend_frame_generation() noexcept;

} // namespace aurora::webgpu::upscaler::fsr

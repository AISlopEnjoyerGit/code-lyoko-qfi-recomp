#pragma once

// NVIDIA Streamline: DLSS Super Resolution, DLSS Frame Generation and Reflex. See upscaler.hpp for what the calls do.

#include "upscaler.hpp"

namespace aurora::webgpu::upscaler::streamline {

bool prepare() noexcept; // whether it is there to be used
void attach() noexcept;
void shutdown() noexcept;
bool available() noexcept;
Status status() noexcept;
bool evaluate(const FrameInputs& inputs, bool warmUp) noexcept;
void set_generated_frames(int count) noexcept;
int generated_frames() noexcept;
void before_submit() noexcept;
void after_submit() noexcept;
void before_present() noexcept;
void after_present() noexcept;
void suspend_frame_generation() noexcept;

} // namespace aurora::webgpu::upscaler::streamline

#include "lyoko_motion.h"

#include "guest_abi/guest_region.h"
#include "guest_hook_api.h"
#include "memory.h"
#include "runtime_config.h"
#include "runtime_log.h"

#include <dolphin/pad.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <mutex>

namespace LyokoMotion {
namespace {

// Run once per frame while Yumi is on the tightrope / Odd is clinging to a wall-jump wall
constexpr uint32_t kBalanceUpdate = 0x800ABDD8u;
constexpr uint32_t kWallJumpUpdate = 0x800AB58Cu;
constexpr uint32_t kWallJumpExit = 0x800AB6A8u;
constexpr uint32_t kWallJumpUseZ = 0x804D41E0u;
constexpr uint64_t kStateLifetimeMs = 150;

std::atomic<uint64_t> g_balanceMs{0};
std::atomic<uint64_t> g_wallJumpMs{0};
std::atomic<bool> g_wallJumpUseZ{false};

bool Stamp(CpuContext*, const GuestHooks::HookCall&, void* clock) {
    static_cast<std::atomic<uint64_t>*>(clock)->store(SDL_GetTicks(), std::memory_order_relaxed);
    return true;
}

bool StampWallJump(CpuContext*, const GuestHooks::HookCall&, void*) {
    g_wallJumpUseZ.store(Memory::Read32(kWallJumpUseZ) != 0, std::memory_order_relaxed);
    g_wallJumpMs.store(SDL_GetTicks(), std::memory_order_relaxed);
    return true;
}

bool ClearWallJump(CpuContext*, const GuestHooks::HookCall&, void*) {
    g_wallJumpMs.store(0, std::memory_order_relaxed);
    return true;
}

bool Recent(const std::atomic<uint64_t>& clock) noexcept {
    const uint64_t at = clock.load(std::memory_order_relaxed);
    return at != 0 && SDL_GetTicks() - at < kStateLifetimeMs;
}

// Turning the pad this far (radians) carries the pointer from the centre to a side
constexpr std::array<float, 5> kTurnToSide = {0.70f, 0.52f, 0.38f, 0.28f, 0.20f};
constexpr float kPictureAspect = 4.0f / 3.0f;
// rad/s: below, the hand is still; above, it is a swing and not aiming
constexpr float kStill = 0.03f;
constexpr float kDeliberate = 0.25f;
constexpr float kSwinging = 4.5f;

struct Port {
    SDL_JoystickID id = 0;
    bool gyro = false;
    bool accel = false;
    bool recenterHeld = false;
    MotionTrick::ShakeDetector detector;
};

std::mutex g_mutex;
std::array<Port, PAD_CHANMAX> g_ports;

void Attach(Port& port, SDL_Gamepad* gamepad) {
    const SDL_JoystickID id = SDL_GetGamepadID(gamepad);
    if (id == port.id) {
        return;
    }
    port = Port{};
    port.id = id;
    port.gyro = SDL_GamepadHasSensor(gamepad, SDL_SENSOR_GYRO) && SDL_SetGamepadSensorEnabled(gamepad, SDL_SENSOR_GYRO, true);
    port.accel = SDL_GamepadHasSensor(gamepad, SDL_SENSOR_ACCEL) && SDL_SetGamepadSensorEnabled(gamepad, SDL_SENSOR_ACCEL, true);
    const char* name = SDL_GetGamepadName(gamepad);
    RT_LOG(RT_TAG_HLE) << "[pad] " << (name != nullptr ? name : "gamepad") << " (" << SDL_GetGamepadStringForType(SDL_GetGamepadType(gamepad))
                       << "), motion " << (port.gyro ? "yes" : "no") << std::endl;
}

bool Bound(uint32_t port, uint32_t button) {
    u32 count = 0;
    const PADButtonMapping* mappings = PADGetButtonMappings(port, &count);
    return mappings != nullptr && std::any_of(mappings, mappings + count, [&](const PADButtonMapping& m) { return m.nativeButton == button; });
}

} // namespace

Sample Poll(uint32_t index, float dt) {
    Sample out;
    if (index >= g_ports.size()) {
        return out;
    }
    const s32 controller = PADGetIndexForPort(index);
    SDL_Gamepad* gamepad = controller < 0 ? nullptr : PADGetSDLGamepadForIndex(static_cast<u32>(controller));
    if (gamepad == nullptr) {
        return out;
    }
    std::lock_guard<std::mutex> lock(g_mutex);
    Port& port = g_ports[index];
    Attach(port, gamepad);

    out.minus = SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_BACK) || SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_TOUCHPAD);
    out.guard = SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER) && !Bound(index, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER);
    const bool recenter = SDL_GetGamepadButton(gamepad, SDL_GAMEPAD_BUTTON_RIGHT_STICK);
    out.recenter = recenter && !port.recenterHeld;
    port.recenterHeld = recenter;

    if (!RuntimeConfigFile::MotionControls()) {
        return out;
    }
    MotionTrick::MotionSample motion;
    motion.hasGyro = port.gyro && SDL_GetGamepadSensorData(gamepad, SDL_SENSOR_GYRO, motion.gyro, 3);
    motion.hasAccel = port.accel && SDL_GetGamepadSensorData(gamepad, SDL_SENSOR_ACCEL, motion.accel, 3);
    if (motion.hasGyro) {
        const float pitch = motion.gyro[0], yaw = motion.gyro[1];
        const float speed = std::sqrt(pitch * pitch + yaw * yaw);
        if (RuntimeConfigFile::MotionAim() && speed > kStill && speed < kSwinging) {
            const float halfPictures = dt * (speed - kStill) / speed / kTurnToSide[RuntimeConfigFile::MotionAimSpeed() - 1];
            out.aimX = -yaw * halfPictures;
            out.aimY = -pitch * halfPictures * kPictureAspect;
            out.aiming = speed > kDeliberate;
        }
        out.flick = port.detector.Update(motion, SDL_GetTicksNS() / 1000);
    }
    if (motion.hasAccel) {
        // at rest the sensor reads "up", which leans to the pad's left when its right side goes down
        out.roll = std::atan2(-motion.accel[0], std::hypot(motion.accel[1], motion.accel[2])) * 57.29578f;
    }
    return out;
}

bool Balancing() noexcept {
    return Recent(g_balanceMs);
}

bool WallJumping() noexcept {
    return Recent(g_wallJumpMs);
}

bool WallJumpUsesZ() noexcept {
    return g_wallJumpUseZ.load(std::memory_order_relaxed);
}

void Install() {
    if (::GuestRegion::Current() != ::GuestRegion::Id::Lyoko) {
        return;
    }
    if (!GuestHooks::AddHook(kBalanceUpdate, GuestHooks::HookKind::Pre, Stamp, &g_balanceMs) ||
        !GuestHooks::AddHook(kWallJumpUpdate, GuestHooks::HookKind::Pre, StampWallJump, nullptr) ||
        !GuestHooks::AddHook(kWallJumpExit, GuestHooks::HookKind::Pre, ClearWallJump, nullptr)) {
        RT_LOG(RT_TAG_RUNTIME) << "[lyoko] gesture hooks missing" << std::endl;
    }
}

} // namespace LyokoMotion

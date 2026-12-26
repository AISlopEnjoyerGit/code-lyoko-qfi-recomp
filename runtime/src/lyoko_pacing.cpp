#include "lyoko_pacing.h"

#include "audio_backend.h"
#include "guest_abi/guest_region.h"
#include "guest_hook_api.h"
#include "hle_stubs.h"
#include "memory.h"
#include "ppc_runtime.h"
#include "runtime_log.h"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cstdlib>
#include <iostream>

extern "C" void OS_HLE_DeliverPendingInterrupts(CpuContext* cpu);
void VI_HLE_WaitForNextRetracePoll();

namespace LyokoPacing {
namespace {

using HostClock = std::chrono::steady_clock;

// fn_8002DEE4 adds the milliseconds since its last call to kElapsed. The limiter, fn_800194C8, calls it once when the
// picture is out and then again and again until kElapsed / kStepMs goes past the steps already done.
constexpr uint32_t kReadClock = 0x8002DEE4u;
constexpr uint32_t kPictureOut = 0x80019510u; // return addresses of both calls
constexpr uint32_t kSpinning = 0x80019550u;
constexpr uint32_t kElapsed = 0x8059FD0Cu;
constexpr uint32_t kStepMs = 0x8059FCD0u;
constexpr uint32_t kStepsDone = 0x8025E1F0u;

// LYOKO_OLD_PACING=1 leaves the game's limiter alone and LYOKO_PACE_LOG=1 reports, to compare
bool Flag(const char* name) {
    const char* value = std::getenv(name);
    return value != nullptr && *value == '1';
}
const bool g_old = Flag("LYOKO_OLD_PACING");
const bool g_report = Flag("LYOKO_PACE_LOG");

struct Report {
    uint32_t frames = 0, late = 0, topped = 0, missing = 0;
    double waited = 0.0, longest = 0.0, thisFrame = 0.0;
    HostClock::time_point last{};
} g_stats;

void EndFrame(uint32_t topped) {
    Report& s = g_stats;
    const auto now = HostClock::now();
    const double ms = std::chrono::duration<double, std::milli>(now - s.last).count();
    s.last = now;
    s.late += ms > 25.0 ? 1u : 0u;
    s.topped += topped;
    s.waited += s.thisFrame;
    s.longest = std::max(s.longest, s.thisFrame);
    s.thisFrame = 0.0;
    if (++s.frames == 300) {
        const uint32_t missing = AudioBackend::Instance().MissingMs();
        RT_LOG(RT_TAG_RUNTIME) << "[pace] 300 frames: limiter " << s.waited / 300.0 << " ms, longest " << s.longest << " ms, clock moved "
                               << s.topped << " ms, late frames " << s.late << ", silence " << missing - s.missing << " ms" << std::endl;
        s = Report{.missing = missing, .last = now};
    }
}

bool OnClockRead(CpuContext* cpu, const GuestHooks::HookCall& call, void*) {
    if (call.lr == kSpinning) {
        const auto start = HostClock::now();
        static HostClock::time_point lastSpin{};
        if (g_old) {
            if (start - lastSpin < std::chrono::milliseconds(2)) {
                g_stats.thisFrame += std::chrono::duration<double, std::milli>(start - lastSpin).count();
            }
            lastSpin = start;
            return true;
        }
        OS_HLE_DeliverPendingInterrupts(cpu);
        VI_HLE_WaitForNextRetracePoll();
        g_stats.thisFrame += std::chrono::duration<double, std::milli>(HostClock::now() - start).count();
        return true;
    }
    if (call.lr != kPictureOut) {
        return true;
    }

    static int32_t lastElapsed = 0;
    int32_t elapsed = static_cast<int32_t>(Memory::Read32(kElapsed));
    const float step = std::bit_cast<float>(Memory::Read32(kStepMs));
    const auto done = static_cast<int32_t>(Memory::Read32(kStepsDone));
    uint32_t topped = 0;
    // A whole retrace went by since the last picture: this frame has had its time, whatever the rounding says.
    if (!g_old && step >= 10.0f && step <= 40.0f && elapsed >= 0 && static_cast<float>(elapsed - lastElapsed) >= step * 0.75f) {
        const auto due = [&] { return static_cast<int32_t>(static_cast<float>(elapsed) / step) > done; };
        while (!due() && static_cast<float>(topped) <= step) {
            ++elapsed;
            ++topped;
        }
        if (topped != 0 && due()) {
            Memory::Write32(kElapsed, static_cast<uint32_t>(elapsed));
        }
    }
    lastElapsed = elapsed;
    if (g_report) {
        EndFrame(topped);
    }
    return true;
}

} // namespace

void Install() {
    if (::GuestRegion::Current() != ::GuestRegion::Id::Lyoko) {
        return;
    }
    if (!GuestHooks::AddHook(kReadClock, GuestHooks::HookKind::Post, OnClockRead)) {
        RT_LOG(RT_TAG_RUNTIME) << "[lyoko] frame limiter hook missing" << std::endl;
    }
}

} // namespace LyokoPacing

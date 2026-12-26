#include "lyoko_cinematics.h"

#include "guest_abi/guest_region.h"
#include "guest_hook_api.h"
#include "hle_stubs.h"
#include "input_replay.h"
#include "memory.h"
#include "ppc_runtime.h"
#include "runtime_log.h"

#include <algorithm>
#include <bit>
#include <cctype>
#include <cstdlib>
#include <iostream>
#include <string>
#include <string_view>

// The disc has its cinematics twice: 25 pictures a second in 512 lines (_PAL), and 29.97 in 448 lines for televisions set
// to 60 Hz. The second kind is the first one with every sixth picture shown twice, so at 60 Hz all of them hitch five
// times a second. The port runs at 60 Hz: it plays the _PAL ones instead, with 50 retraces a second while they last. The
// player of the game changes the picture every second retrace, so each one stays 40 ms.
namespace LyokoCinematics {
namespace {

constexpr uint32_t kOpen = 0x8004A828u;    // (player, name, first picture): opens VIDEO/<name>[_PAL].THP
constexpr uint32_t kPlay = 0x800F4FECu;    // opens, plays and closes one cinematic
constexpr uint32_t kPicture = 0x8004C4E4u; // (screen mode, x, y, width, height): draws the current picture
constexpr uint32_t kDraw = 0x8004B3B8u;
constexpr uint32_t kModeFlags = 0x8025E204u;
constexpr uint32_t kMode60Hz = 8u;
constexpr uint32_t kPlayerTop = 0x24u; // first line on the television, in the player's copy of the screen mode
constexpr uint32_t kTop60Hz = 16u;
constexpr uint32_t kHeight60Hz = 448u;
constexpr uint32_t kFrameRate = 0x804D3A2Cu; // header of the open file
constexpr uint32_t kDiscFiles = 0x80000038u; // file table of the disc

struct Opening {
    uint32_t player = 0;
    bool swapped = false;
    std::string name;
} g_opening;
bool g_swapped = false;
bool g_drawing = false;

bool Enabled() {
    static const bool enabled = [] {
        const char* value = std::getenv("LYOKO_CINEMATICS"); // "disc" leaves them as the game asks for them
        return value != nullptr ? std::string_view(value) != "disc" : InputReplay::SmoothCinematics();
    }();
    return enabled;
}

bool SameName(uint32_t address, std::string_view name) {
    for (const char c : name) {
        const auto there = static_cast<unsigned char>(Memory::Read8(address++));
        if (std::tolower(there) != std::tolower(static_cast<unsigned char>(c))) {
            return false;
        }
    }
    return Memory::Read8(address) == 0;
}

// Some cinematics only exist once
bool OnDisc(std::string_view name) {
    const uint32_t table = Memory::Read32(kDiscFiles);
    if (table < 0x80000000u || table >= 0x94000000u) {
        return false;
    }
    const uint32_t entries = std::min(Memory::Read32(table + 8), 65536u);
    const uint32_t names = table + entries * 12;
    for (uint32_t i = 1; i < entries; ++i) {
        const uint32_t entry = Memory::Read32(table + i * 12);
        if (entry >> 24 == 0 && SameName(names + (entry & 0xFFFFFFu), name)) {
            return true;
        }
    }
    return false;
}

std::string FileName(uint32_t address) {
    std::string name;
    for (uint32_t i = 0; i < 96; ++i) {
        const auto c = static_cast<char>(Memory::Read8(address + i));
        if (c == 0) {
            break;
        }
        name = c == '/' || c == '\\' ? std::string() : name + c;
    }
    return name;
}

bool OnOpen(CpuContext*, const GuestHooks::HookCall& call, void*) {
    g_opening = {.player = call.args[0], .name = FileName(call.args[1])};
    const uint32_t flags = Memory::Read32(kModeFlags);
    if (Enabled() && (flags & kMode60Hz) != 0 && OnDisc(g_opening.name + "_PAL.THP")) {
        Memory::Write32(kModeFlags, flags & ~kMode60Hz);
        g_opening.swapped = true;
    }
    return true;
}

bool OnOpened(CpuContext*, const GuestHooks::HookCall&, void*) {
    if (g_opening.swapped) {
        Memory::Write32(kModeFlags, Memory::Read32(kModeFlags) | kMode60Hz);
        const uint32_t top = g_opening.player + kPlayerTop;
        Memory::Write16(top, static_cast<uint16_t>(Memory::Read16(top) + kTop60Hz));
    }
    g_swapped = g_opening.swapped;
    const float rate = std::bit_cast<float>(Memory::Read32(kFrameRate));
    const bool slow = Enabled() && rate > 24.0f && rate < 26.0f;
    VI_HLE_SetRetraceInterval(slow ? 20000u : 0u);
    RT_LOG(RT_TAG_RUNTIME) << "[lyoko] cinematic " << g_opening.name << " at " << rate << " pictures a second" << (g_swapped ? ", _PAL version" : "") << std::endl;
    return true;
}

bool OnPicture(CpuContext* cpu, const GuestHooks::HookCall&, void*) {
    if (g_swapped) {
        cpu->gpr[7] = kHeight60Hz; // 512 lines in the place of 448
    }
    return true;
}

bool OnDraw(CpuContext*, const GuestHooks::HookCall&, void*) {
    g_drawing = true;
    return true;
}

bool OnDrawn(CpuContext*, const GuestHooks::HookCall&, void*) {
    g_drawing = false;
    return true;
}

bool OnFinished(CpuContext*, const GuestHooks::HookCall&, void*) {
    g_swapped = false;
    VI_HLE_SetRetraceInterval(0);
    return true;
}

} // namespace

bool Drawing() noexcept { return g_drawing; }

void Install() {
    if (::GuestRegion::Current() != ::GuestRegion::Id::Lyoko) {
        return;
    }
    using GuestHooks::HookKind;
    bool ok = GuestHooks::AddHook(kOpen, HookKind::Pre, OnOpen) != 0;
    ok &= GuestHooks::AddHook(kOpen, HookKind::Post, OnOpened) != 0;
    ok &= GuestHooks::AddHook(kPicture, HookKind::Pre, OnPicture) != 0;
    ok &= GuestHooks::AddHook(kDraw, HookKind::Pre, OnDraw) != 0;
    ok &= GuestHooks::AddHook(kDraw, HookKind::Post, OnDrawn) != 0;
    ok &= GuestHooks::AddHook(kPlay, HookKind::Post, OnFinished) != 0;
    if (!ok) {
        RT_LOG(RT_TAG_RUNTIME) << "[lyoko] cinematics hook missing" << std::endl;
    }
}

} // namespace LyokoCinematics

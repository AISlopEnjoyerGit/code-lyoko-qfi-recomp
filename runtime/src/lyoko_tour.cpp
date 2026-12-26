#include "lyoko_tour.h"

#include "guest_abi/guest_region.h"
#include "guest_abi/memory_access.h"
#include "guest_hook_api.h"
#include "runtime_log.h"

#include <cstdio>
#include <cstdlib>

namespace LyokoTour {
namespace {

// Loads a mission; reads the request below
constexpr uint32_t kLoadMission = 0x80032068u;
constexpr uint32_t kRequestLevel = 0x802672ACu; // level number - 1
constexpr uint32_t kRequestVariant = 0x802672B0u;
constexpr uint32_t kRequestCharacters = 0x802672B4u;
constexpr uint32_t kRequestScreen = 0x802672B8u;

bool OnLoadMission(CpuContext*, const GuestHooks::HookCall&, void*) {
    const auto log = [](const char* when) {
        RT_LOG(RT_TAG_RUNTIME) << "[tour] " << when << " level " << MemoryInline::FlatRead32(kRequestLevel) + 1 << " variant "
                               << MemoryInline::FlatRead32(kRequestVariant) << " characters " << std::hex
                               << MemoryInline::FlatRead32(kRequestCharacters) << std::dec << " screen "
                               << static_cast<int32_t>(MemoryInline::FlatRead32(kRequestScreen)) << std::endl;
    };
    log("game wants");
    if (const char* spec = std::getenv("LYOKO_LEVEL")) {
        unsigned level = 0, variant = 0, characters = 0;
        const int n = std::sscanf(spec, "%u:%u:%x", &level, &variant, &characters);
        if (n >= 1 && level > 0) {
            MemoryInline::FlatWrite32(kRequestLevel, level - 1);
            if (n >= 2) MemoryInline::FlatWrite32(kRequestVariant, variant);
            if (n >= 3) MemoryInline::FlatWrite32(kRequestCharacters, characters);
            log("loading");
        }
    }
    return true;
}

} // namespace

void Install() {
    if (::GuestRegion::Current() == ::GuestRegion::Id::Lyoko && std::getenv("LYOKO_LEVEL") != nullptr) {
        GuestHooks::AddHook(kLoadMission, GuestHooks::HookKind::Pre, OnLoadMission);
    }
}

} // namespace LyokoTour

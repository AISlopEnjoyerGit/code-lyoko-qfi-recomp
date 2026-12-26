// GXRedirectWriteGatherPipe / GXRestoreWriteGatherPipe.
//
// Lyoko skins its characters on the CPU and streams the transformed vertices through the gather
// pipe, pointed at a buffer in main memory instead of the GP FIFO (fn_8003A4C0). While redirected,
// every store to 0xCC008000 belongs to that buffer and must never reach the GX command parser.

#include "gx_gather_redirect.h"

#include "gx_internal.h"

namespace GxGatherRedirect {
constinit bool g_active = false;

namespace {
uint32_t g_start = 0;
uint32_t g_cursor = 0;
constexpr uint32_t kBurstBytes = 32;
} // namespace

void Write(uint32_t value, uint32_t sizeBytes)
{
    const uint32_t address = g_cursor;
    g_cursor += sizeBytes;
    switch (sizeBytes) {
    case 1: Memory::Write8(address, static_cast<uint8_t>(value)); break;
    case 2: Memory::Write16(address, static_cast<uint16_t>(value)); break;
    default: Memory::Write32(address, value); break;
    }
}

void WriteBurst(const uint8_t* data, uint32_t sizeBytes)
{
    for (uint32_t i = 0; i < sizeBytes; ++i) {
        Memory::Write8(g_cursor + i, data[i]);
    }
    g_cursor += sizeBytes;
}
} // namespace GxGatherRedirect

// The SDK hands the PI the physical, 32-byte aligned address; keep the same masking.
extern "C" uint32_t GX__RedirectWriteGatherPipe_8016d2a0(uint32_t buffer)
{
    using namespace GxGatherRedirect;
    g_start = g_cursor = 0x80000000u | (buffer & 0x1FFFFFE0u);
    g_active = true;
    return 0xCC008000u;
}
PPC_NATIVE_OVERRIDE(8016D2A0, GX__RedirectWriteGatherPipe_8016d2a0, uint32_t, (uint32_t r3), (r3));

extern "C" void GX__RestoreWriteGatherPipe_8016d2b0()
{
    using namespace GxGatherRedirect;
    if (!g_active) {
        return;
    }
    // The console flushes the last partial burst by pushing zeroes behind it.
    while ((g_cursor & (kBurstBytes - 1u)) != 0) {
        Memory::Write8(g_cursor++, 0);
    }
    g_active = false;
    GxNotifyGuestRamDmaWrite(g_start, g_cursor - g_start);
}
PPC_NATIVE_OVERRIDE_VOID(8016D2B0, GX__RestoreWriteGatherPipe_8016d2b0, (), ());

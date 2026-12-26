#pragma once

#include <cstdint>

// The write-gather pipe pointed at main memory (GXRedirectWriteGatherPipe). Game thread only.
namespace GxGatherRedirect {
extern constinit bool g_active;
inline bool Active() noexcept { return g_active; }
void Write(uint32_t value, uint32_t sizeBytes);
void WriteBurst(const uint8_t* data, uint32_t sizeBytes);
} // namespace GxGatherRedirect

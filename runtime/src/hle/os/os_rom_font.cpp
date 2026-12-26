// __OSReadROM: reads the console's boot ROM over EXI. The only thing games ask it for is the
// system font (OSLoadFont), and ReadFont retries forever when the read fails.
// The replacement fonts are Dolphin's (Droid Sans, Apache 2.0) in the ROM's own Yay0 format.

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <vector>

#include "hle_stubs.h"
#include "memory.h"
#include "ppc_runtime.h"
#include "runtime_config.h"
#include "runtime_log.h"

namespace {

struct RomFont {
    uint32_t romOffset;
    const char* fileName;
};

constexpr RomFont kRomFonts[] = {
    {0x1AFF00u, "font_japanese.bin"},
    {0x1FCF00u, "font_western.bin"},
};
constexpr uint32_t kRomSize = 0x200000u;

const std::vector<uint8_t>& BootRom()
{
    static const std::vector<uint8_t> rom = [] {
        std::vector<uint8_t> image(kRomSize, 0);
        const auto directory = RuntimeConfigFile::ExecutableDirectory();
        for (const RomFont& font : kRomFonts) {
            const auto path = directory ? *directory / "font" / font.fileName : std::filesystem::path{};
            std::ifstream in(path, std::ios::binary);
            if (!in) {
                RT_LOG(RT_TAG_OS) << "Missing system font font/" << font.fileName << std::endl;
                continue;
            }
            const std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            const size_t count = std::min<size_t>(bytes.size(), kRomSize - font.romOffset);
            std::copy_n(bytes.begin(), count, image.begin() + font.romOffset);
        }
        return image;
    }();
    return rom;
}

} // namespace

extern "C" uint32_t OSReadROM_HLE_801a8600(uint32_t buffer, uint32_t length, uint32_t offset)
{
    const std::vector<uint8_t>& rom = BootRom();
    try {
        for (uint32_t i = 0; i < length; ++i) {
            const uint32_t source = offset + i;
            ::Memory::Write8(buffer + i, source < rom.size() ? rom[source] : 0);
        }
    } catch (const ::Memory::AccessViolation& e) {
        LogMemoryError(RT_TAG_OS, "__OSReadROM", e);
    }
    return 1;
}
PPC_NATIVE_OVERRIDE(801A8600, OSReadROM_HLE_801a8600, uint32_t, (uint32_t r3, uint32_t r4, uint32_t r5), (r3, r4, r5));

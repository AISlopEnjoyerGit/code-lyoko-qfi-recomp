// Code Lyoko: Quest for Infinity (RLKPFK) game functions the port replaces.
// Addresses are the game's own; the MKWii keys in the override macros are arbitrary free slots.

#include "aurora_events.h"
#include "hle_stubs.h"
#include "lyoko_host.h"
#include "memory.h"
#include "ppc_runtime.h"
#include "runtime_config.h"
#include "runtime_log.h"

#include <iostream>
#include <string>

extern "C" void OS_HLE_DeliverPendingInterrupts(CpuContext* cpu);

// fn_80049D04: polls the console's power and reset buttons. The game calls it in every wait loop,
// including the one that stops a music stream (fn_80047960) by spinning on two variables that only
// the DVD and audio interrupts change, so this is also where those interrupts get delivered.
extern "C" void LyokoPollPowerButtons_801a8610(CpuContext* cpu)
{
    constexpr uint32_t kPowerPressed = 0x8059FE81u;
    constexpr uint32_t kResetPressed = 0x8059FE82u;
    constexpr uint32_t kLeaving = 0x8059FE83u;
    constexpr uint32_t kHeldOff = 0x8059FE84u;

    OS_HLE_DeliverPendingInterrupts(cpu);

    if (Memory::Read8(kLeaving) != 0 || Memory::Read8(kHeldOff) != 0) {
        return;
    }
    if (Memory::Read8(kResetPressed) != 0 || Memory::Read8(kPowerPressed) != 0) {
        RT_LOG(RT_TAG_OS) << "Power or reset pressed; closing" << std::endl;
        ExitForAuroraWindowClose();
    }
}
PPC_NATIVE_OVERRIDE_VOID(801A8610, LyokoPollPowerButtons_801a8610, (CpuContext* cpu), (cpu));

// SCGetLanguage: the console's language setting. [game] language in Config.toml, or the one
// the system is shown in. The disc has English, French, Spanish and Italian.
extern "C" uint32_t SCGetLanguage_HLE_801b1d0c()
{
    enum : uint32_t { kEnglish = 1, kFrench = 3, kSpanish = 4, kItalian = 5 };
    static const uint32_t language = [] {
        const std::string wanted = RuntimeConfigFile::Language();
        if (wanted == "en") return uint32_t(kEnglish);
        if (wanted == "fr") return uint32_t(kFrench);
        if (wanted == "es") return uint32_t(kSpanish);
        if (wanted == "it") return uint32_t(kItalian);
        switch (LyokoHost::SystemTongue()) {
        case LyokoHost::Tongue::French: return uint32_t(kFrench);
        case LyokoHost::Tongue::Spanish: return uint32_t(kSpanish);
        case LyokoHost::Tongue::Italian: return uint32_t(kItalian);
        default: break;
        }
        return uint32_t(kEnglish);
    }();
    return language;
}
PPC_NATIVE_OVERRIDE(801B1D0C, SCGetLanguage_HLE_801b1d0c, uint32_t, (), ());

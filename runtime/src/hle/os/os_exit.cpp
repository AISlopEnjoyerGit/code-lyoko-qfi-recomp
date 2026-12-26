// Leaving the game: power off, reset and "back to the Wii Menu" all close the port.

#include "aurora_events.h"
#include "hle_stubs.h"
#include "ppc_runtime.h"
#include "runtime_log.h"

#include <iostream>

extern "C" void OSExitToHost_HLE_801a856c()
{
    RT_LOG(RT_TAG_OS) << "The game asked to leave (shutdown, restart or Wii Menu); closing" << std::endl;
    ExitForAuroraWindowClose();
}
PPC_NATIVE_OVERRIDE_VOID(801A856C, OSExitToHost_HLE_801a856c, (), ()); // OSShutdownSystem
PPC_NATIVE_OVERRIDE_VOID(801A8688, OSExitToHost_HLE_801a856c, (), ()); // OSRestart
PPC_NATIVE_OVERRIDE_VOID(801A8758, OSExitToHost_HLE_801a856c, (), ()); // __OSReturnToMenu
PPC_NATIVE_OVERRIDE_VOID(801A8858, OSExitToHost_HLE_801a856c, (), ()); // OSReturnToMenu

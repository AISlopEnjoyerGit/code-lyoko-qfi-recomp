#pragma once

#include <string>

// DLSS or FSR for a game that was made without them. The files of NVIDIA and AMD do not come with the port: the setup
// program next to the game downloads them from their makers when the player asks for it in the menu, for NVIDIA's after
// accepting the license. They are used from the next start on.
namespace LyokoDlssSetup {

enum class Pack { Dlss, Fsr };

enum class State {
    NotNeeded, // already there, or nothing to do here: no NVIDIA driver for DLSS, or no setup program
    Missing,
    Downloading,
    Ready, // downloaded, waiting for a restart
};

struct Status {
    State state = State::NotNeeded;
    float fraction = 0.0f;
    std::string error;
};

bool HasNvidia();
Status GetStatus(Pack pack);
// For DLSS the player has accepted NVIDIA's license. One at a time.
void Download(Pack pack);
// Stops a download in progress before the process ends.
void Shutdown();

} // namespace LyokoDlssSetup

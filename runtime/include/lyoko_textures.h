#pragma once

#include <cstdint>
#include <string>

// HD textures: made on the player's own PC from the player's own disc. Every texture of the game is
// unpacked, enlarged four times by Real-ESRGAN (upscale/ next to the game) and stored as BC7 in
// UserData/HDTextures. They are switched on and off while playing.
namespace LyokoTextures {

enum class State {
    Missing,  // never made, or only part of them
    Building,
    Ready,
};

struct Status {
    State state = State::Missing;
    bool enabled = false;
    bool canBuild = false; // the upscaler is next to the game
    uint32_t done = 0;
    uint32_t total = 0;
    float secondsLeft = 0.0f;
    std::string error;
};

// Once, after the renderer has started, on the thread that draws.
void Initialize();
// Every frame, same thread: picks the pack up when it is finished.
void Update();
void SetEnabled(bool enabled);
void Build();
void Cancel();
Status GetStatus();
// Stops a build in progress before the process ends.
void Shutdown();

// --make-hd-textures: builds without opening the game, printing the progress. Returns the exit code.
int BuildFromCommandLine();

} // namespace LyokoTextures

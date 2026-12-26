#pragma once

// The game's own frame limiter. After every picture it spins until its millisecond clock says that the next step is due.
// The picture has already waited for the retrace by then, so on a console the spin is over at once. Here the two clocks
// are a hair apart (16.666 ms against 16.66667): the spin grew for minutes until it filled the frame, with the sound
// unattended meanwhile, and the game fell to half its speed until the next level.
namespace LyokoPacing {

void Install();

} // namespace LyokoPacing

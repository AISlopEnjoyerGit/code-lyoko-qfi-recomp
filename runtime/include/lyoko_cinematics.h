#pragma once

namespace LyokoCinematics {

void Install();

// The game is drawing a picture of a cinematic. It asks for square pixels, which only suits a picture that is not enlarged.
bool Drawing() noexcept;

} // namespace LyokoCinematics

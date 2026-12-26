#pragma once

#include <array>
#include <cstddef>

// Keyboard and mouse: every action has one key and one mouse button, both changeable in the menu
// and saved in [keyboard] of Config.toml.
namespace LyokoKeys {

enum Action : size_t {
    StickLeft, StickRight, StickUp, StickDown,
    Jump, Shoot, Attack, Swing, Guard, Power,
    Left, Right, Up, Down, One, Two, Pause, Minus, Home,
    Count,
};

struct Binding {
    int key = 0;   // SDL scancode, 0 = none
    int mouse = 0; // SDL mouse button, 0 = none
};

Binding Get(Action action);
// Takes the key or the button away from whatever used it.
void SetKey(Action action, int scancode);
void SetMouse(Action action, int button);
void Clear(Action action);
void ResetAll();

// keys: SDL_GetKeyboardState or null; mouse: button mask
bool Held(Action action, const bool* keys, unsigned mouse);

} // namespace LyokoKeys

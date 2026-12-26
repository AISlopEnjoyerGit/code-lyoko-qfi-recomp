#include "lyoko_keys.h"

#include "runtime_config.h"

#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_mouse.h>

#include <cstdlib>

namespace LyokoKeys {
namespace {

using Table = std::array<Binding, Count>;

constexpr Table kDefaults{{
    {SDL_SCANCODE_A, 0},
    {SDL_SCANCODE_D, 0},
    {SDL_SCANCODE_W, 0},
    {SDL_SCANCODE_S, 0},
    {SDL_SCANCODE_SPACE, SDL_BUTTON_LEFT},
    {SDL_SCANCODE_E, SDL_BUTTON_RIGHT},
    {SDL_SCANCODE_F, SDL_BUTTON_MIDDLE},
    {SDL_SCANCODE_G, 0},
    {SDL_SCANCODE_LSHIFT, 0},
    {SDL_SCANCODE_LCTRL, 0},
    {SDL_SCANCODE_LEFT, 0},
    {SDL_SCANCODE_RIGHT, 0},
    {SDL_SCANCODE_UP, 0},
    {SDL_SCANCODE_DOWN, 0},
    {SDL_SCANCODE_1, 0},
    {SDL_SCANCODE_2, 0},
    {SDL_SCANCODE_RETURN, 0},
    {SDL_SCANCODE_BACKSPACE, 0},
    {SDL_SCANCODE_HOME, 0},
}};

// "Space, Mouse 1"
Binding Parse(const std::string& text) {
    Binding out;
    size_t from = 0;
    while (from <= text.size()) {
        const size_t to = std::min(text.find(',', from), text.size());
        std::string word = text.substr(from, to - from);
        word.erase(0, word.find_first_not_of(' '));
        word.erase(word.find_last_not_of(' ') + 1);
        if (word.rfind("Mouse ", 0) == 0) {
            out.mouse = std::atoi(word.c_str() + 6);
        } else if (!word.empty()) {
            out.key = SDL_GetScancodeFromName(word.c_str());
        }
        from = to + 1;
    }
    return out;
}

Table& Current() {
    static Table table = [] {
        Table out = kDefaults;
        for (size_t i = 0; i < Count; ++i) {
            if (const auto& saved = RuntimeConfigFile::KeyboardBinding(i)) {
                out[i] = Parse(*saved);
            }
        }
        return out;
    }();
    return table;
}

void Save(size_t i) {
    const Binding& binding = Current()[i];
    std::string text;
    if (binding.key != 0) {
        text = SDL_GetScancodeName(static_cast<SDL_Scancode>(binding.key));
    }
    if (binding.mouse != 0) {
        text += (text.empty() ? "Mouse " : ", Mouse ") + std::to_string(binding.mouse);
    }
    RuntimeConfigFile::SetKeyboardBinding(i, text);
}

void Assign(Action action, int Binding::* slot, int value) {
    auto& table = Current();
    for (size_t i = 0; i < Count; ++i) {
        if (i != action && table[i].*slot == value) {
            table[i].*slot = 0;
            Save(i);
        }
    }
    table[action].*slot = value;
    Save(action);
}

} // namespace

Binding Get(Action action) { return Current()[action]; }

void SetKey(Action action, int scancode) { Assign(action, &Binding::key, scancode); }

void SetMouse(Action action, int button) { Assign(action, &Binding::mouse, button); }

void Clear(Action action) {
    Current()[action] = {};
    Save(action);
}

void ResetAll() {
    Current() = kDefaults;
    for (size_t i = 0; i < Count; ++i) {
        Save(i);
    }
}

bool Held(Action action, const bool* keys, unsigned mouse) {
    const Binding& binding = Current()[action];
    return (keys != nullptr && binding.key != 0 && keys[binding.key]) ||
           (binding.mouse != 0 && (mouse & SDL_BUTTON_MASK(binding.mouse)) != 0);
}

} // namespace LyokoKeys

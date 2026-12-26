#pragma once

#include <cstdint>
#include <span>
#include <string>

union SDL_Event;

// The game's own menu: drawn by hand over ImGui's draw lists so that it looks like part of the game,
// and usable with a gamepad, the keyboard or the mouse. This file is the look and the navigation;
// what is in each page lives in settings_overlay.cpp.
namespace LyokoMenu {

enum class Icon { Game, Picture, Speed, Texture, Pad, Sound, Info };

struct Tab {
    const char* label;
    Icon icon;
};

struct Hints {
    const char* choose;
    const char* close;
    const char* section;
};

// Before the renderer builds the font atlas.
void LoadFonts(float pixelHeight);

// True when the menu used it.
bool HandleEvent(const SDL_Event& event);
// Both sticks pressed at once: opens or closes the menu from a gamepad.
bool TakeOpenRequest();
// Escape, B or circle inside the menu.
bool TakeCloseRequest();
// Something is still held down from the menu, so the game must not see it yet.
bool InputHeld();

void SelectTab(int tab);
void SelectRow(int row);

// Returns the page to fill, or -1 when nothing is visible.
int Begin(bool open, std::span<const Tab> tabs, const Hints& hints);
void End();
// No row reacts while something else is asking (a key to bind, another window).
void SetInteractive(bool interactive);

void Section(const char* label);
bool Button(const char* label, const char* value, const char* help, bool enabled = true);
bool Toggle(const char* label, bool* value, const char* help, bool enabled = true);
bool Choice(const char* label, int* index, std::span<const char* const> options, const char* help, bool enabled = true);
bool Slider(const char* label, int* value, int low, int high, int step, const char* suffix, const char* help,
            bool enabled = true);
void Info(const char* label, const char* value, const char* help = "");
void Progress(const char* label, float fraction, const char* text, const char* help = "");

// A question in the middle of the picture, over everything else.
void Prompt(const char* title, const char* text, const char* small);

// Full screen: something is being prepared.
void Loading(const char* title, const char* subtitle, const char* text, float fraction);

} // namespace LyokoMenu

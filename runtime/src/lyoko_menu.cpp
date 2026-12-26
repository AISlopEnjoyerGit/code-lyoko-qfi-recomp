#include "lyoko_menu.h"

#include "runtime_config.h"

#include <imgui.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_mouse.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>

namespace LyokoMenu {
namespace {

// Everything is laid out on a picture 720 units high.
constexpr float kRowHeight = 48.0f;
constexpr float kRowGap = 6.0f;
constexpr float kSectionHeight = 42.0f;
constexpr float kTabHeight = 50.0f;
constexpr float kTabTop = 176.0f;

struct Colour {
    int r, g, b;
};
constexpr Colour kAccent{64, 214, 255};
constexpr Colour kText{226, 243, 250};
constexpr Colour kDim{134, 172, 190};
constexpr Colour kWhite{255, 255, 255};

ImFont* g_medium = nullptr;
ImFont* g_semiBold = nullptr;
ImFont* g_bold = nullptr;

enum class Device { Keyboard, Xbox, PlayStation };

struct Actions {
    int vertical = 0;
    int horizontal = 0;
    bool accept = false;
};

struct State {
    // input
    Actions actions;
    int tabStep = 0;
    bool close = false;
    bool openRequest = false;
    bool leftStick = false;
    bool rightStick = false;
    Device device = Device::Keyboard;
    int axisX = 0; // where the left stick is: -1, 0, 1
    int axisY = 0;
    double axisRepeat = 0;
    double dpadRepeat = 0;
    int dpadX = 0;
    int dpadY = 0;

    // state
    bool visible = false;
    bool interactive = true;
    float shown = 0.0f;
    int tab = 0;
    std::array<int, 16> row{};
    std::array<float, 16> scroll{};
    int rows = 0;       // of the last frame, in this page
    int rowsTab = 0;
    int dragging = -1;
    std::array<float, 96> glow{};
    std::array<float, 96> knob{};
    float tabGlow = 0.0f;

    // this frame
    ImDrawList* list = nullptr;
    float unit = 1.0f;
    float left = 0.0f, right = 0.0f, top = 0.0f, bottom = 0.0f; // of the page
    float cursor = 0.0f;
    int index = 0;
    bool mouseMoved = false;
    std::string help;
    float focusTop = -1.0f, focusBottom = 0.0f;
    float content = 0.0f;
    Hints hints{};
} g;

ImU32 Paint(Colour c, float alpha) {
    return IM_COL32(c.r, c.g, c.b, static_cast<int>(std::clamp(alpha * g.shown, 0.0f, 1.0f) * 255.0f + 0.5f));
}

float U(float value) { return value * g.unit; }

ImFont* Font(ImFont* font) { return font != nullptr ? font : ImGui::GetFont(); }

float Width(ImFont* font, float size, const char* text) {
    return Font(font)->CalcTextSizeA(U(size), FLT_MAX, 0.0f, text).x;
}

void Text(ImFont* font, float size, ImVec2 at, ImU32 colour, const char* text, float wrap = 0.0f) {
    g.list->AddText(Font(font), U(size), at, colour, text, nullptr, wrap);
}

// Letters set apart, for titles
float Spaced(ImFont* font, float size, ImVec2 at, ImU32 colour, const char* text, float gap) {
    for (const char* c = text; *c != '\0'; ++c) {
        const char letter[2] = {*c, 0};
        Text(font, size, at, colour, letter);
        at.x += Width(font, size, letter) + U(gap);
    }
    return at.x;
}

// A plate with two opposite corners cut
void Plate(ImVec2 a, ImVec2 b, float cut, ImU32 fill, ImU32 border = 0, float thickness = 1.0f) {
    const std::array<ImVec2, 6> points{{{a.x, a.y}, {b.x - cut, a.y}, {b.x, a.y + cut}, {b.x, b.y}, {a.x + cut, b.y}, {a.x, b.y - cut}}};
    if (fill != 0) {
        g.list->AddConvexPolyFilled(points.data(), static_cast<int>(points.size()), fill);
    }
    if (border != 0) {
        g.list->AddPolyline(points.data(), static_cast<int>(points.size()), border, ImDrawFlags_Closed, thickness);
    }
}

float Ease(float from, float to, float speed) {
    return from + (to - from) * (1.0f - std::exp(-speed * ImGui::GetIO().DeltaTime));
}

void Hexagon(ImVec2 centre, float radius, ImU32 colour, float thickness) {
    std::array<ImVec2, 6> points;
    for (size_t i = 0; i < points.size(); ++i) {
        const float angle = 3.14159265f / 3.0f * static_cast<float>(i);
        points[i] = {centre.x + std::cos(angle) * radius, centre.y + std::sin(angle) * radius};
    }
    g.list->AddPolyline(points.data(), 6, colour, ImDrawFlags_Closed, thickness);
}

void Backdrop(ImVec2 size, float darkness) {
    const auto shade = [&](float alpha) { return Paint({3, 13, 22}, alpha * darkness); };
    g.list->AddRectFilledMultiColor({0, 0}, size, shade(0.96f), shade(0.84f), shade(0.90f), shade(0.98f));
    // a net of hexagons drifting behind the page
    const float radius = U(46), stepX = radius * 1.5f, stepY = radius * std::sqrt(3.0f);
    const float time = static_cast<float>(ImGui::GetTime());
    const float drift = std::fmod(time * U(5), stepY);
    for (int column = 0; static_cast<float>(column) * stepX < size.x + radius; ++column) {
        for (int line = -1; static_cast<float>(line) * stepY < size.y + radius; ++line) {
            const ImVec2 centre{static_cast<float>(column) * stepX,
                                static_cast<float>(line) * stepY + (column % 2 != 0 ? stepY / 2 : 0) + drift};
            const float across = centre.x / size.x;
            const float wave = 0.5f + 0.5f * std::sin(time * 0.6f + centre.x * 0.004f / g.unit + centre.y * 0.007f / g.unit);
            Hexagon(centre, radius - U(2), Paint(kAccent, (0.02f + 0.05f * wave) * (0.35f + 0.65f * across)), U(1));
        }
    }
}

void DrawIcon(Icon icon, ImVec2 c, float r, ImU32 colour) {
    const float w = U(1.8f);
    auto* d = g.list;
    switch (icon) {
    case Icon::Game:
        d->AddTriangleFilled({c.x - r * 0.55f, c.y - r * 0.8f}, {c.x + r * 0.85f, c.y}, {c.x - r * 0.55f, c.y + r * 0.8f}, colour);
        break;
    case Icon::Picture:
        d->AddRect({c.x - r, c.y - r * 0.75f}, {c.x + r, c.y + r * 0.5f}, colour, U(2), 0, w);
        d->AddLine({c.x - r * 0.45f, c.y + r * 0.9f}, {c.x + r * 0.45f, c.y + r * 0.9f}, colour, w);
        break;
    case Icon::Speed:
        d->AddTriangleFilled({c.x + r * 0.25f, c.y - r}, {c.x - r * 0.6f, c.y + r * 0.2f}, {c.x + r * 0.05f, c.y + r * 0.2f}, colour);
        d->AddTriangleFilled({c.x - r * 0.25f, c.y + r}, {c.x + r * 0.6f, c.y - r * 0.2f}, {c.x - r * 0.05f, c.y - r * 0.2f}, colour);
        break;
    case Icon::Texture:
        for (int i = 0; i < 4; ++i) {
            const ImVec2 at{c.x + (i % 2 != 0 ? r * 0.08f : -r * 0.9f), c.y + (i / 2 != 0 ? r * 0.08f : -r * 0.9f)};
            const ImVec2 to{at.x + r * 0.82f, at.y + r * 0.82f};
            if (i == 0 || i == 3) {
                d->AddRectFilled(at, to, colour);
            } else {
                d->AddRect(at, to, colour, 0, 0, w);
            }
        }
        break;
    case Icon::Pad:
        d->AddRect({c.x - r, c.y - r * 0.55f}, {c.x + r, c.y + r * 0.6f}, colour, r * 0.5f, 0, w);
        d->AddLine({c.x - r * 0.7f, c.y}, {c.x - r * 0.2f, c.y}, colour, w);
        d->AddLine({c.x - r * 0.45f, c.y - r * 0.25f}, {c.x - r * 0.45f, c.y + r * 0.25f}, colour, w);
        d->AddCircleFilled({c.x + r * 0.45f, c.y}, r * 0.16f, colour);
        break;
    case Icon::Sound:
        d->AddTriangleFilled({c.x + r * 0.1f, c.y - r * 0.85f}, {c.x - r * 0.75f, c.y}, {c.x + r * 0.1f, c.y + r * 0.85f}, colour);
        d->AddRectFilled({c.x - r, c.y - r * 0.32f}, {c.x - r * 0.4f, c.y + r * 0.32f}, colour);
        d->PathArcTo({c.x + r * 0.15f, c.y}, r * 0.5f, -0.9f, 0.9f, 10);
        d->PathStroke(colour, 0, w);
        d->PathArcTo({c.x + r * 0.15f, c.y}, r * 0.9f, -0.9f, 0.9f, 12);
        d->PathStroke(colour, 0, w);
        break;
    case Icon::Info:
        Hexagon(c, r, colour, w);
        d->AddCircleFilled({c.x, c.y - r * 0.42f}, r * 0.13f, colour);
        d->AddLine({c.x, c.y - r * 0.1f}, {c.x, c.y + r * 0.5f}, colour, w);
        break;
    }
}

float KeyCap(float x, float y, const char* text) {
    const float width = std::max(Width(g_semiBold, 17, text) + U(14), U(26));
    g.list->AddRect({x, y}, {x + width, y + U(26)}, Paint(kDim, 0.9f), U(5), 0, U(1.3f));
    Text(g_semiBold, 17, {x + (width - Width(g_semiBold, 17, text)) / 2, y + U(4)}, Paint(kText, 1), text);
    return x + width + U(6);
}

enum class Face { South, East };

float FaceButton(float x, float y, Face face) {
    const ImVec2 c{x + U(13), y + U(13)};
    g.list->AddCircle(c, U(12.5f), Paint(kDim, 0.9f), 28, U(1.3f));
    if (g.device == Device::PlayStation) {
        const float r = U(5);
        if (face == Face::South) {
            g.list->AddLine({c.x - r, c.y - r}, {c.x + r, c.y + r}, Paint({130, 170, 255}, 1), U(2));
            g.list->AddLine({c.x + r, c.y - r}, {c.x - r, c.y + r}, Paint({130, 170, 255}, 1), U(2));
        } else {
            g.list->AddCircle(c, U(5.5f), Paint({255, 120, 130}, 1), 20, U(2));
        }
    } else {
        const char* letter = face == Face::South ? "A" : "B";
        Text(g_bold, 18, {c.x - Width(g_bold, 18, letter) / 2, y + U(4)},
             Paint(face == Face::South ? Colour{130, 230, 120} : Colour{255, 120, 110}, 1), letter);
    }
    return x + U(32);
}

float Hint(float x, float y, const char* text) {
    Text(g_medium, 18, {x, y + U(3.5f)}, Paint(kDim, 1), text);
    return x + Width(g_medium, 18, text) + U(26);
}

bool Hovered(ImVec2 a, ImVec2 b) {
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    return mouse.x >= a.x && mouse.x < b.x && mouse.y >= a.y && mouse.y < b.y;
}

struct Row {
    ImVec2 a, b;
    bool visible = false;
    bool focused = false;
    bool clicked = false;
    bool enabled = true;
    int index = 0;
    float glow = 0.0f;
    float middle = 0.0f;
    Actions actions;
};

Row BeginRow(const char* label, const char* help, bool enabled) {
    Row row;
    row.index = g.index++;
    row.enabled = enabled;
    row.a = {g.left, g.cursor};
    row.b = {g.right, g.cursor + U(kRowHeight)};
    row.middle = (row.a.y + row.b.y) / 2;
    g.cursor += U(kRowHeight + kRowGap);
    int& selected = g.row[static_cast<size_t>(g.tab)];
    const bool hovered = g.interactive && Hovered(row.a, row.b) && Hovered({g.left, g.top}, {g.right, g.bottom});
    if (hovered && g.mouseMoved && g.dragging < 0) {
        selected = row.index;
    }
    row.focused = selected == row.index;
    row.clicked = hovered && enabled && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    if (row.clicked) {
        selected = row.index;
        row.focused = true;
    }
    if (row.focused) {
        g.help = help;
        g.focusTop = row.a.y;
        g.focusBottom = row.b.y;
        if (g.interactive && enabled) {
            row.actions = g.actions;
        }
    }
    auto& glow = g.glow[static_cast<size_t>(row.index) % g.glow.size()];
    glow = Ease(glow, row.focused ? 1.0f : 0.0f, 16.0f);
    row.glow = glow;
    row.visible = row.b.y >= g.top && row.a.y <= g.bottom;
    if (row.visible) {
        const float alpha = enabled ? 1.0f : 0.45f;
        Plate(row.a, row.b, U(10), Paint({22, 62, 84}, 0.34f + 0.10f * glow), 0);
        if (glow > 0.01f) {
            g.list->AddRectFilledMultiColor(row.a, {row.b.x - U(10), row.b.y - U(10)}, Paint(kAccent, 0.30f * glow), Paint(kAccent, 0.02f * glow),
                                            Paint(kAccent, 0.02f * glow), Paint(kAccent, 0.30f * glow));
            Plate(row.a, row.b, U(10), 0, Paint(kAccent, 0.85f * glow), U(1.5f));
            g.list->AddRectFilled(row.a, {row.a.x + U(4), row.b.y - U(10)}, Paint(kAccent, glow));
        }
        Text(g_medium, 23, {row.a.x + U(20) + U(4) * glow, row.middle - U(13)}, Paint(row.focused ? kWhite : kText, alpha), label);
    }
    return row;
}

void Value(const Row& row, float right, const char* text, bool accent) {
    Text(g_semiBold, 22, {right - Width(g_semiBold, 22, text), row.middle - U(12.5f)},
         Paint(accent ? kAccent : kText, row.enabled ? 1.0f : 0.45f), text);
}

void Chevron(ImVec2 c, float direction, ImU32 colour) {
    const float r = U(6);
    const std::array<ImVec2, 3> points{{{c.x - r * 0.5f * direction, c.y - r}, {c.x + r * 0.5f * direction, c.y}, {c.x - r * 0.5f * direction, c.y + r}}};
    g.list->AddPolyline(points.data(), 3, colour, 0, U(2.4f));
}

void ReadRepeats() {
    const double now = ImGui::GetTime();
    const auto repeat = [&](int x, int y, double& next) {
        if (x == 0 && y == 0) {
            next = 0;
        } else if (next == 0) {
            g.actions.horizontal += x;
            g.actions.vertical += y;
            next = now + 0.38;
        } else if (now >= next) {
            g.actions.horizontal += x;
            g.actions.vertical += y;
            next = now + 0.085;
        }
    };
    repeat(g.axisX, g.axisY, g.axisRepeat);
    repeat(g.dpadX, g.dpadY, g.dpadRepeat);
}

} // namespace

void LoadFonts(float pixelHeight) {
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->AddFontDefault();
    const char* base = SDL_GetBasePath();
    const std::filesystem::path folder = std::filesystem::path(reinterpret_cast<const char8_t*>(base != nullptr ? base : "")) / "font";
    static constexpr ImWchar kRanges[] = {0x20, 0x17F, 0x2010, 0x2026, 0x20AC, 0x20AC, 0};
    const float scale = std::clamp(pixelHeight / 720.0f, 1.0f, 3.0f);
    const auto load = [&](const char* name, float size) -> ImFont* {
        const std::filesystem::path path = folder / name;
        std::error_code ec;
        if (!std::filesystem::exists(path, ec)) {
            return nullptr;
        }
        ImFontConfig config;
        config.OversampleH = 2;
        config.OversampleV = 1;
        const std::u8string text = path.u8string();
        return io.Fonts->AddFontFromFileTTF(reinterpret_cast<const char*>(text.c_str()), size * scale, &config, kRanges);
    };
    g_medium = load("Rajdhani-Medium.ttf", 23);
    g_semiBold = load("Rajdhani-SemiBold.ttf", 24);
    g_bold = load("Rajdhani-Bold.ttf", 44);
}

bool HandleEvent(const SDL_Event& event) {
    const auto padType = [&](SDL_JoystickID id) {
        const SDL_GamepadType type = SDL_GetGamepadTypeForID(id);
        g.device = type == SDL_GAMEPAD_TYPE_PS3 || type == SDL_GAMEPAD_TYPE_PS4 || type == SDL_GAMEPAD_TYPE_PS5 ? Device::PlayStation
                                                                                                             : Device::Xbox;
    };
    switch (event.type) {
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP: {
        const bool down = event.gbutton.down;
        const auto button = static_cast<SDL_GamepadButton>(event.gbutton.button);
        if (button == SDL_GAMEPAD_BUTTON_LEFT_STICK || button == SDL_GAMEPAD_BUTTON_RIGHT_STICK) {
            const bool before = g.leftStick && g.rightStick;
            (button == SDL_GAMEPAD_BUTTON_LEFT_STICK ? g.leftStick : g.rightStick) = down;
            if (!before && g.leftStick && g.rightStick) {
                padType(event.gbutton.which);
                g.openRequest = true;
            }
        }
        if (button == SDL_GAMEPAD_BUTTON_DPAD_LEFT || button == SDL_GAMEPAD_BUTTON_DPAD_RIGHT) {
            g.dpadX = !down ? 0 : button == SDL_GAMEPAD_BUTTON_DPAD_LEFT ? -1 : 1;
        }
        if (button == SDL_GAMEPAD_BUTTON_DPAD_UP || button == SDL_GAMEPAD_BUTTON_DPAD_DOWN) {
            g.dpadY = !down ? 0 : button == SDL_GAMEPAD_BUTTON_DPAD_UP ? -1 : 1;
        }
        if (!g.visible || !down) {
            return false;
        }
        padType(event.gbutton.which);
        g.actions.accept |= button == SDL_GAMEPAD_BUTTON_SOUTH;
        g.close |= button == SDL_GAMEPAD_BUTTON_EAST;
        g.tabStep += (button == SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER) - (button == SDL_GAMEPAD_BUTTON_LEFT_SHOULDER);
        return true;
    }
    case SDL_EVENT_GAMEPAD_AXIS_MOTION: {
        const auto side = [&](int before) {
            const int value = event.gaxis.value;
            // lets go later than it takes hold
            const int limit = before != 0 ? 11000 : 18000;
            return value > limit ? 1 : value < -limit ? -1 : 0;
        };
        if (event.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTX) {
            g.axisX = side(g.axisX);
        } else if (event.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTY) {
            g.axisY = side(g.axisY);
        }
        if (g.visible && (g.axisX != 0 || g.axisY != 0)) {
            padType(event.gaxis.which);
        }
        return g.visible;
    }
    case SDL_EVENT_KEY_DOWN:
        if (!g.visible) {
            return false;
        }
        g.device = Device::Keyboard;
        switch (event.key.scancode) {
        case SDL_SCANCODE_UP: --g.actions.vertical; return true;
        case SDL_SCANCODE_DOWN: ++g.actions.vertical; return true;
        case SDL_SCANCODE_LEFT: --g.actions.horizontal; return true;
        case SDL_SCANCODE_RIGHT: ++g.actions.horizontal; return true;
        case SDL_SCANCODE_RETURN:
        case SDL_SCANCODE_KP_ENTER:
        case SDL_SCANCODE_SPACE: g.actions.accept |= !event.key.repeat; return true;
        case SDL_SCANCODE_Q:
        case SDL_SCANCODE_PAGEUP: g.tabStep -= !event.key.repeat; return true;
        case SDL_SCANCODE_E:
        case SDL_SCANCODE_PAGEDOWN:
        case SDL_SCANCODE_TAB: g.tabStep += !event.key.repeat; return true;
        default: return false;
        }
    case SDL_EVENT_MOUSE_MOTION:
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        if (g.visible) {
            g.device = Device::Keyboard;
        }
        return false;
    default:
        return false;
    }
}

bool TakeOpenRequest() { return std::exchange(g.openRequest, false); }

bool TakeCloseRequest() { return std::exchange(g.close, false); }

bool InputHeld() {
    if (SDL_GetMouseState(nullptr, nullptr) != 0) {
        return true;
    }
    int count = 0;
    const bool* keys = SDL_GetKeyboardState(&count);
    if (std::any_of(keys, keys + count, [](bool down) { return down; })) {
        return true;
    }
    SDL_JoystickID* ids = SDL_GetGamepads(&count);
    bool held = false;
    for (int i = 0; ids != nullptr && i < count && !held; ++i) {
        if (SDL_Gamepad* pad = SDL_GetGamepadFromID(ids[i])) {
            for (int b = 0; b < SDL_GAMEPAD_BUTTON_COUNT && !held; ++b) {
                held = SDL_GetGamepadButton(pad, static_cast<SDL_GamepadButton>(b));
            }
        }
    }
    SDL_free(ids);
    return held;
}

void SelectTab(int tab) {
    g.tab = tab;
    g.glow.fill(0.0f);
}

void SelectRow(int row) { g.row[static_cast<size_t>(g.tab)] = row; }

void SetInteractive(bool interactive) { g.interactive = interactive; }

int Begin(bool open, std::span<const Tab> tabs, const Hints& hints) {
    const ImGuiIO& io = ImGui::GetIO();
    if (open && !g.visible) {
        g.actions = {};
        g.tabStep = 0;
        g.close = false;
    }
    g.visible = open;
    g.shown = std::clamp(g.shown + (open ? 1.0f : -1.0f) * io.DeltaTime / 0.14f, 0.0f, 1.0f);
    if (g.shown <= 0.0f) {
        g.actions = {};
        return -1;
    }
    g.list = ImGui::GetBackgroundDrawList();
    g.unit = std::min(io.DisplaySize.y / 720.0f, io.DisplaySize.x / 1000.0f);
    g.hints = hints;
    g.mouseMoved = io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f || io.MouseWheel != 0.0f;
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        g.dragging = -1;
    }
    ReadRepeats();
    const int count = static_cast<int>(tabs.size());
    if (g.interactive && g.tabStep != 0) {
        SelectTab(((g.tab + g.tabStep) % count + count) % count);
    }
    g.tabStep = 0;
    int& selected = g.row[static_cast<size_t>(g.tab)];
    if (g.rowsTab == g.tab && g.rows > 0) {
        selected = std::clamp(selected, 0, g.rows - 1);
    }
    if (g.interactive && g.rows > 0 && g.actions.vertical != 0) {
        selected = ((selected + g.actions.vertical) % g.rows + g.rows) % g.rows;
    }
    g.actions.vertical = 0;

    Backdrop(io.DisplaySize, 1.0f);

    // the picture may be wider than what the menu needs
    const float width = std::min(io.DisplaySize.x, U(1360));
    const float margin = (io.DisplaySize.x - width) / 2 + U(56) - U(24) * (1.0f - g.shown);
    Spaced(g_bold, 42, {margin, U(58)}, Paint(kWhite, 1), "CODE LYOKO", 2.5f);
    Spaced(g_semiBold, 17, {margin + U(2), U(104)}, Paint(kAccent, 1), "QUEST FOR INFINITY", 5.2f);
    g.list->AddRectFilledMultiColor({margin, U(136)}, {margin + U(250), U(137.5f)}, Paint(kAccent, 0.9f), Paint(kAccent, 0),
                                    Paint(kAccent, 0), Paint(kAccent, 0.9f));

    const float tabWidth = U(270);
    g.tabGlow = Ease(g.tabGlow, static_cast<float>(g.tab), 18.0f);
    {
        const float y = U(kTabTop) + g.tabGlow * U(kTabHeight);
        g.list->AddRectFilledMultiColor({margin, y}, {margin + tabWidth, y + U(kTabHeight - 6)}, Paint(kAccent, 0.34f), Paint(kAccent, 0.0f),
                                        Paint(kAccent, 0.0f), Paint(kAccent, 0.34f));
        g.list->AddRectFilled({margin, y}, {margin + U(4), y + U(kTabHeight - 6)}, Paint(kAccent, 1));
    }
    for (int i = 0; i < count; ++i) {
        const ImVec2 a{margin, U(kTabTop) + static_cast<float>(i) * U(kTabHeight)};
        const ImVec2 b{a.x + tabWidth, a.y + U(kTabHeight - 6)};
        const bool hovered = g.interactive && Hovered(a, b);
        if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            SelectTab(i);
        }
        const bool active = g.tab == i;
        const ImU32 colour = active ? Paint(kWhite, 1) : Paint(hovered ? kText : kDim, 1);
        DrawIcon(tabs[static_cast<size_t>(i)].icon, {a.x + U(30), (a.y + b.y) / 2}, U(10), active ? Paint(kAccent, 1) : colour);
        Text(active ? g_semiBold : g_medium, 25, {a.x + U(56), (a.y + b.y) / 2 - U(14)}, colour, tabs[static_cast<size_t>(i)].label);
    }

    g.left = margin + U(312);
    g.right = (io.DisplaySize.x + width) / 2 - U(56);
    g.top = U(62);
    g.bottom = io.DisplaySize.y - U(150);
    auto& scroll = g.scroll[static_cast<size_t>(g.tab)];
    g.cursor = g.top - scroll;
    g.index = 0;
    g.help.clear();
    g.focusTop = -1.0f;
    g.list->PushClipRect({g.left - U(3), g.top - U(3)}, {g.right + U(3), g.bottom}, true);
    return g.tab;
}

void End() {
    const ImGuiIO& io = ImGui::GetIO();
    g.list->PopClipRect();
    g.rows = g.index;
    g.rowsTab = g.tab;
    auto& scroll = g.scroll[static_cast<size_t>(g.tab)];
    const float content = g.cursor + scroll - g.top;
    const float page = g.bottom - g.top;
    const float most = std::max(0.0f, content - page);
    float target = scroll;
    if (io.MouseWheel != 0.0f && g.interactive) {
        scroll = std::clamp(scroll - io.MouseWheel * U(90), 0.0f, most);
    } else if (!g.mouseMoved && g.focusTop >= 0.0f && g.device != Device::Keyboard || g.actions.horizontal != 0) {
        target = scroll;
    }
    // keep the selected row in the picture
    if (g.focusTop >= 0.0f && io.MouseWheel == 0.0f && !Hovered({g.left, g.top}, {g.right, g.bottom})) {
        if (g.focusTop < g.top + U(44)) {
            target = scroll - (g.top + U(44) - g.focusTop);
        } else if (g.focusBottom > g.bottom - U(8)) {
            target = scroll + (g.focusBottom - g.bottom + U(8));
        }
    } else if (g.focusTop >= 0.0f && io.MouseWheel == 0.0f && !g.mouseMoved) {
        if (g.focusTop < g.top) {
            target = scroll - (g.top - g.focusTop);
        } else if (g.focusBottom > g.bottom) {
            target = scroll + (g.focusBottom - g.bottom);
        }
    }
    scroll = std::clamp(Ease(scroll, std::clamp(target, 0.0f, most), 18.0f), 0.0f, most);
    if (most > 1.0f) {
        const float x = g.right + U(12);
        const float height = page * page / content;
        const float y = g.top + (page - height) * (scroll / most);
        g.list->AddRectFilled({x, g.top}, {x + U(3), g.bottom}, Paint(kDim, 0.15f), U(2));
        g.list->AddRectFilled({x, y}, {x + U(3), y + height}, Paint(kAccent, 0.8f), U(2));
    }

    // what the selected row does
    const float helpTop = g.bottom + U(14);
    if (!g.help.empty()) {
        g.list->AddRectFilled({g.left, helpTop + U(3)}, {g.left + U(3), helpTop + U(62)}, Paint(kAccent, 0.7f));
        Text(g_medium, 20, {g.left + U(18), helpTop}, Paint({186, 216, 230}, 1), g.help.c_str(), g.right - g.left - U(24));
    }

    float x = g.left;
    const float y = io.DisplaySize.y - U(54);
    if (g.device == Device::Keyboard) {
        x = Hint(KeyCap(x, y, "Enter"), y, g.hints.choose);
        x = Hint(KeyCap(KeyCap(x, y, "Q"), y, "E"), y, g.hints.section);
        x = Hint(KeyCap(x, y, "Esc"), y, g.hints.close);
    } else {
        const bool playStation = g.device == Device::PlayStation;
        x = Hint(FaceButton(x, y, Face::South), y, g.hints.choose);
        x = Hint(KeyCap(KeyCap(x, y, playStation ? "L1" : "LB"), y, playStation ? "R1" : "RB"), y, g.hints.section);
        x = Hint(FaceButton(x, y, Face::East), y, g.hints.close);
    }
    g.actions = {};
}

void Section(const char* label) {
    const float height = g.cursor > g.top - g.scroll[static_cast<size_t>(g.tab)] + 1.0f ? kSectionHeight : kSectionHeight - 10;
    g.cursor += U(height);
    const float y = g.cursor - U(29);
    std::string upper(label);
    Text(g_semiBold, 18, {g.left + U(2), y}, Paint(kAccent, 0.95f), upper.c_str());
    const float x = g.left + Width(g_semiBold, 18, upper.c_str()) + U(14);
    g.list->AddRectFilledMultiColor({x, y + U(11)}, {g.right, y + U(12)}, Paint(kAccent, 0.4f), Paint(kAccent, 0), Paint(kAccent, 0),
                                    Paint(kAccent, 0.4f));
}

bool Button(const char* label, const char* value, const char* help, bool enabled) {
    const Row row = BeginRow(label, help, enabled);
    if (row.visible) {
        if (value != nullptr && *value != '\0') {
            Value(row, row.b.x - U(44), value, false);
        }
        Chevron({row.b.x - U(24), row.middle}, 1, Paint(kAccent, row.enabled ? 0.45f + 0.55f * row.glow : 0.2f));
    }
    return row.clicked || row.actions.accept;
}

bool Toggle(const char* label, bool* value, const char* help, bool enabled) {
    const Row row = BeginRow(label, help, enabled);
    const bool changed = row.clicked || row.actions.accept || (row.actions.horizontal > 0 && !*value) || (row.actions.horizontal < 0 && *value);
    if (changed) {
        *value = !*value;
    }
    auto& knob = g.knob[static_cast<size_t>(row.index) % g.knob.size()];
    knob = Ease(knob, *value ? 1.0f : 0.0f, 20.0f);
    if (row.visible) {
        const float alpha = enabled ? 1.0f : 0.4f;
        const ImVec2 a{row.b.x - U(76), row.middle - U(12)}, b{row.b.x - U(22), row.middle + U(12)};
        g.list->AddRectFilled(a, b, Paint({10, 32, 46}, 0.9f * alpha), U(12));
        g.list->AddRectFilled(a, b, Paint(kAccent, 0.75f * knob * alpha), U(12));
        g.list->AddRect(a, b, Paint(knob > 0.5f ? kAccent : kDim, alpha), U(12), 0, U(1.4f));
        g.list->AddCircleFilled({a.x + U(12) + (b.x - a.x - U(24)) * knob, row.middle}, U(8), Paint(knob > 0.5f ? kWhite : kDim, alpha), 24);
    }
    return changed;
}

bool Choice(const char* label, int* index, std::span<const char* const> options, const char* help, bool enabled) {
    const Row row = BeginRow(label, help, enabled);
    const int count = static_cast<int>(options.size());
    *index = std::clamp(*index, 0, count - 1);
    float widest = 0;
    for (const char* option : options) {
        widest = std::max(widest, Width(g_semiBold, 22, option));
    }
    const float right = row.b.x - U(30), left = right - widest - U(36);
    int step = row.actions.horizontal + (row.actions.accept ? 1 : 0);
    if (row.clicked) {
        step = ImGui::GetIO().MousePos.x < left + U(24) && ImGui::GetIO().MousePos.x > left - U(24) ? -1 : 1;
    }
    const int before = *index;
    if (step != 0 && count > 1) {
        const int next = *index + step;
        // the arrows stop at the ends, confirming goes round
        *index = row.actions.accept || row.clicked ? (next % count + count) % count : std::clamp(next, 0, count - 1);
    }
    if (row.visible) {
        const char* text = options[static_cast<size_t>(*index)];
        const float centre = (left + right) / 2;
        Text(g_semiBold, 22, {centre - Width(g_semiBold, 22, text) / 2, row.middle - U(12.5f)},
             Paint(row.focused ? kWhite : kText, enabled ? 1.0f : 0.45f), text);
        const float alpha = enabled ? 0.45f + 0.55f * row.glow : 0.2f;
        Chevron({left, row.middle}, -1, Paint(kAccent, *index > 0 ? alpha : alpha * 0.3f));
        Chevron({right, row.middle}, 1, Paint(kAccent, *index < count - 1 ? alpha : alpha * 0.3f));
    }
    return *index != before;
}

bool Slider(const char* label, int* value, int low, int high, int step, const char* suffix, const char* help, bool enabled) {
    const Row row = BeginRow(label, help, enabled);
    const int before = *value;
    *value = std::clamp(*value + row.actions.horizontal * step, low, high);
    const float right = row.b.x - U(90), left = right - U(230);
    if (row.clicked && ImGui::GetIO().MousePos.x > left - U(16)) {
        g.dragging = row.index;
    }
    if (g.dragging == row.index && enabled) {
        const float at = std::clamp((ImGui::GetIO().MousePos.x - left) / (right - left), 0.0f, 1.0f);
        *value = low + static_cast<int>(std::lround(at * static_cast<float>(high - low) / static_cast<float>(step))) * step;
        *value = std::clamp(*value, low, high);
    }
    if (row.visible) {
        const float alpha = enabled ? 1.0f : 0.4f;
        const float at = static_cast<float>(*value - low) / static_cast<float>(std::max(1, high - low));
        const float x = left + (right - left) * at;
        g.list->AddRectFilled({left, row.middle - U(3)}, {right, row.middle + U(3)}, Paint({10, 32, 46}, 0.9f * alpha), U(3));
        g.list->AddRectFilledMultiColor({left, row.middle - U(3)}, {x, row.middle + U(3)}, Paint(kAccent, 0.35f * alpha), Paint(kAccent, alpha),
                                        Paint(kAccent, alpha), Paint(kAccent, 0.35f * alpha));
        g.list->AddCircleFilled({x, row.middle}, U(7) + U(2) * row.glow, Paint(kWhite, alpha), 24);
        char text[32];
        std::snprintf(text, sizeof(text), "%d%s", *value, suffix);
        Value(row, row.b.x - U(20), text, false);
    }
    return *value != before;
}

void Info(const char* label, const char* value, const char* help) {
    const Row row = BeginRow(label, help, true);
    if (row.visible) {
        Value(row, row.b.x - U(22), value, true);
    }
}

void Progress(const char* label, float fraction, const char* text, const char* help) {
    const Row row = BeginRow(label, help, true);
    if (row.visible) {
        const float right = row.b.x - U(22), left = right - U(330);
        const float y = row.middle + U(10);
        Text(g_semiBold, 18, {right - Width(g_semiBold, 18, text), row.middle - U(16)}, Paint(kText, 1), text);
        g.list->AddRectFilled({left, y}, {right, y + U(5)}, Paint({10, 32, 46}, 0.9f), U(2));
        g.list->AddRectFilled({left, y}, {left + (right - left) * std::clamp(fraction, 0.0f, 1.0f), y + U(5)}, Paint(kAccent, 1), U(2));
    }
}

void Prompt(const char* title, const char* text, const char* small) {
    const ImVec2 size = ImGui::GetIO().DisplaySize;
    g.list = ImGui::GetForegroundDrawList();
    g.list->AddRectFilled({0, 0}, size, Paint({2, 9, 15}, 0.72f));
    const float width = U(620), height = U(210);
    const ImVec2 a{(size.x - width) / 2, (size.y - height) / 2}, b{a.x + width, a.y + height};
    Plate(a, b, U(18), Paint({10, 38, 54}, 0.98f), Paint(kAccent, 1), U(1.6f));
    const auto centred = [&](ImFont* font, float letter, float y, Colour colour, const char* line) {
        Text(font, letter, {(size.x - Width(font, letter, line)) / 2, a.y + U(y)}, Paint(colour, 1), line);
    };
    centred(g_semiBold, 20, 30, kAccent, title);
    centred(g_bold, 34, 66, kWhite, text);
    centred(g_medium, 19, 144, kDim, small);
    g.list = ImGui::GetBackgroundDrawList();
}

void Loading(const char* title, const char* subtitle, const char* text, float fraction) {
    const ImVec2 size = ImGui::GetIO().DisplaySize;
    const float shown = std::exchange(g.shown, 1.0f);
    g.list = ImGui::GetForegroundDrawList();
    g.unit = std::min(size.y / 720.0f, size.x / 1000.0f);
    g.list->AddRectFilled({0, 0}, size, IM_COL32(3, 13, 22, 255));
    Backdrop(size, 0.5f);
    const auto spacedWidth = [&](ImFont* font, float letter, float gap, const char* line) {
        float width = 0;
        for (const char* c = line; *c != '\0'; ++c) {
            const char one[2] = {*c, 0};
            width += Width(font, letter, one) + U(gap);
        }
        return width - U(gap);
    };
    const float y = size.y / 2 - U(90);
    Spaced(g_bold, 58, {(size.x - spacedWidth(g_bold, 58, 4, title)) / 2, y}, Paint(kWhite, 1), title, 4);
    Spaced(g_semiBold, 20, {(size.x - spacedWidth(g_semiBold, 20, 8, subtitle)) / 2, y + U(64)}, Paint(kAccent, 1), subtitle, 8);
    const float width = U(420), left = (size.x - width) / 2, bar = y + U(140);
    g.list->AddRectFilled({left, bar}, {left + width, bar + U(4)}, Paint({20, 60, 82}, 1), U(2));
    g.list->AddRectFilled({left, bar}, {left + width * std::clamp(fraction, 0.0f, 1.0f), bar + U(4)}, Paint(kAccent, 1), U(2));
    Text(g_medium, 20, {(size.x - Width(g_medium, 20, text)) / 2, bar + U(18)}, Paint(kDim, 1), text);
    g.list = ImGui::GetBackgroundDrawList();
    g.shown = shown;
}

} // namespace LyokoMenu

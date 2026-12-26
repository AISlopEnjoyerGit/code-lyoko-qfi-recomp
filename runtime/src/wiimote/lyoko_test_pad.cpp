// LYOKO_TEST_PAD=dualsense|xinput:SCRIPT plugs in a simulated controller and plays a script on it, so the
// whole path from SDL to the game can be tested without hardware.
// Script lines: SECONDS CONTROL VALUE [Y Z]   (seconds since the pad was plugged in)
//   button names as in SDL mappings (a b x y back start leftshoulder ... touchpad) 0|1
//   axis names (leftx lefty rightx righty lefttrigger righttrigger) -1..1
//   click X Y (window pixels), key SCANCODE: sent to the window only, for the settings menu
//   gyro X Y Z (rad/s) and accel X Y Z (m/s^2), kept until changed; unplug 0

#include "guest_hook_api.h"
#include "lyoko_test_pad.h"
#include "runtime_log.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace LyokoTestPad {
namespace {

struct Step {
    double at = 0;
    std::string control;
    float value[3]{};
};

bool SDLCALL Rumble(void*, Uint16 low, Uint16 high) {
    RT_LOG(RT_TAG_HLE) << "[testpad] rumble " << low << ' ' << high << std::endl;
    return true;
}

void Click(float x, float y) {
    int count = 0;
    SDL_Window** windows = SDL_GetWindows(&count);
    if (windows == nullptr || count == 0) return;
    SDL_Event e{};
    e.type = SDL_EVENT_MOUSE_MOTION;
    e.motion.windowID = SDL_GetWindowID(windows[0]);
    e.motion.x = x;
    e.motion.y = y;
    SDL_PushEvent(&e);
    for (const bool down : {true, false}) {
        SDL_Delay(80);
        SDL_Event b{};
        b.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
        b.button.windowID = SDL_GetWindowID(windows[0]);
        b.button.button = SDL_BUTTON_LEFT;
        b.button.down = down;
        b.button.clicks = 1;
        b.button.x = x;
        b.button.y = y;
        SDL_PushEvent(&b);
    }
    SDL_free(windows);
}

void Key(int scancode) {
    int count = 0;
    SDL_Window** windows = SDL_GetWindows(&count);
    if (windows == nullptr || count == 0) return;
    for (const bool down : {true, false}) {
        SDL_Event e{};
        e.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
        e.key.windowID = SDL_GetWindowID(windows[0]);
        e.key.scancode = static_cast<SDL_Scancode>(scancode);
        e.key.key = SDL_GetKeyFromScancode(e.key.scancode, SDL_KMOD_NONE, false);
        e.key.down = down;
        SDL_PushEvent(&e);
        SDL_Delay(60);
    }
    SDL_free(windows);
}

bool SDLCALL Sensors(void*, bool enabled) {
    RT_LOG(RT_TAG_HLE) << "[testpad] sensors " << (enabled ? "on" : "off") << std::endl;
    return true;
}

void Run(bool dualSense, std::vector<Step> steps) {
    while (!SDL_WasInit(SDL_INIT_GAMEPAD)) SDL_Delay(50);
    SDL_Delay(3000);
    const SDL_VirtualJoystickSensorDesc sensors[] = {{SDL_SENSOR_GYRO, 250.0f}, {SDL_SENSOR_ACCEL, 250.0f}};
    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.vendor_id = dualSense ? 0x054C : 0x045E;
    desc.product_id = dualSense ? 0x0CE6 : 0x028E;
    desc.name = dualSense ? "Test DualSense" : "Test Xbox 360 Controller";
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    desc.button_mask = dualSense ? (1u << SDL_GAMEPAD_BUTTON_COUNT) - 1 : (1u << (SDL_GAMEPAD_BUTTON_DPAD_RIGHT + 1)) - 1;
    desc.axis_mask = (1u << SDL_GAMEPAD_AXIS_COUNT) - 1;
    desc.Rumble = Rumble;
    if (dualSense) {
        desc.nsensors = 2;
        desc.sensors = sensors;
        desc.SetSensorsEnabled = Sensors;
    }
    const SDL_JoystickID id = SDL_AttachVirtualJoystick(&desc);
    SDL_Joystick* joystick = id != 0 ? SDL_OpenJoystick(id) : nullptr;
    if (joystick == nullptr) {
        RT_LOG(RT_TAG_HLE) << "[testpad] cannot attach: " << SDL_GetError() << std::endl;
        return;
    }
    RT_LOG(RT_TAG_HLE) << "[testpad] plugged in" << std::endl;
    SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, -32768);
    SDL_SetJoystickVirtualAxis(joystick, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, -32768);
    float gyro[3] = {0, 0, 0}, accel[3] = {0, 9.80665f, 0};
    const Uint64 start = SDL_GetTicksNS();
    size_t next = 0;
    for (;;) {
        const double now = static_cast<double>(SDL_GetTicksNS() - start) / 1e9;
        for (; next < steps.size() && steps[next].at <= now; ++next) {
            const Step& s = steps[next];
            RT_LOG(RT_TAG_HLE) << "[testpad] " << s.at << ' ' << s.control << ' ' << s.value[0] << std::endl;
            if (s.control == "unplug") {
                SDL_CloseJoystick(joystick);
                SDL_DetachVirtualJoystick(id);
                return;
            }
            if (s.control == "click") { Click(s.value[0], s.value[1]); continue; }
            if (s.control == "key") { Key(static_cast<int>(s.value[0])); continue; }
            if (s.control == "gyro") { std::copy_n(s.value, 3, gyro); continue; }
            if (s.control == "accel") { std::copy_n(s.value, 3, accel); continue; }
            if (const SDL_GamepadAxis axis = SDL_GetGamepadAxisFromString(s.control.c_str()); axis != SDL_GAMEPAD_AXIS_INVALID) {
                const bool trigger = axis >= SDL_GAMEPAD_AXIS_LEFT_TRIGGER;
                const float v = trigger ? s.value[0] * 2.0f - 1.0f : s.value[0];
                SDL_SetJoystickVirtualAxis(joystick, axis, static_cast<Sint16>(v * 32767.0f));
            } else if (const SDL_GamepadButton button = SDL_GetGamepadButtonFromString(s.control.c_str()); button != SDL_GAMEPAD_BUTTON_INVALID) {
                SDL_SetJoystickVirtualButton(joystick, button, s.value[0] != 0.0f);
            } else {
                RT_LOG(RT_TAG_HLE) << "[testpad] unknown control " << s.control << std::endl;
            }
        }
        if (dualSense) {
            const Uint64 stamp = SDL_GetTicksNS();
            SDL_SendJoystickVirtualSensorData(joystick, SDL_SENSOR_GYRO, stamp, gyro, 3);
            SDL_SendJoystickVirtualSensorData(joystick, SDL_SENSOR_ACCEL, stamp, accel, 3);
        }
        SDL_Delay(4);
    }
}

} // namespace

bool Active() {
    static const bool active = std::getenv("LYOKO_TEST_PAD") != nullptr;
    return active;
}

void Start() {
    const char* env = std::getenv("LYOKO_TEST_PAD");
    if (env == nullptr) return;
    const std::string spec = env;
    const size_t colon = spec.find(':');
    std::vector<Step> steps;
    std::ifstream in(colon == std::string::npos ? std::string() : spec.substr(colon + 1));
    for (std::string line; std::getline(in, line);) {
        std::istringstream s(line.substr(0, line.find('#')));
        Step step;
        if (s >> step.at >> step.control >> step.value[0]) {
            s >> step.value[1] >> step.value[2];
            steps.push_back(step);
        }
    }
    std::stable_sort(steps.begin(), steps.end(), [](const Step& a, const Step& b) { return a.at < b.at; });
    std::thread(Run, spec.rfind("dualsense", 0) == 0, std::move(steps)).detach();
}

} // namespace LyokoTestPad

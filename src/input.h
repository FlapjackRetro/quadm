// SPDX-License-Identifier: GPL-3.0-or-later
// Player input: keyboard plus any number of controllers, merged onto RetroPad port 0, through a
// remappable binding per console button (DECISIONS.md #26). The hub's title screens, the travel
// prompt and the emulated games (bsnes, mGBA) all read the console buttons from here; AM2R reads
// the controller itself and has its own key map.
//
// Controllers SDL recognises (its controller database: XInput, DirectInput and HID on Windows,
// evdev on Linux) are read through its gamepad API, by button *position* (south/east/west/north);
// any other controller through its raw joystick buttons, hats and axes. Each console button has
// one keyboard key and one controller input. The defaults are true to the original consoles
// (bottom = B, right = A, left = Y, top = X); controllers whose layout differs (or Linux drivers
// that swap A and B) are fixed by rebinding in Options > Controls, saved to <data>/input.cfg.
#pragma once

#include <SDL3/SDL.h>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace quadm {

constexpr unsigned kRetroPadButtons = 16;   // RETRO_DEVICE_ID_JOYPAD_B .. R3

// One physical controller input.
struct PadInput {
    enum class Kind : uint8_t {
        None,
        Button,      // gamepad button (SDL_GamepadButton), by position
        Axis,        // gamepad axis (SDL_GamepadAxis) pushed toward `dir` (+1 / -1): sticks, triggers
        JoyButton,   // raw joystick button `index` (controllers SDL doesn't recognise)
        JoyHat,      // raw joystick hat `index` in direction `dir` (SDL_HAT_UP, ...)
        JoyAxis,     // raw joystick axis `index` toward `dir` (+1 / -1)
    };
    Kind kind = Kind::None;
    int index = 0;
    int dir = 0;

    bool operator==(const PadInput &o) const { return kind == o.kind && index == o.index && dir == o.dir; }
    std::string to_config() const;                          // "button:south", "axis:lefttrigger+", "joy:hat0:up"
    static bool from_config(const std::string &s, PadInput &out);
    std::string label() const;                              // for the Controls screen
};

struct ButtonBinding {
    SDL_Scancode key = SDL_SCANCODE_UNKNOWN;
    PadInput pad;
};

// The console buttons in the order the Controls screen lists them, with their names.
struct ConsoleButton {
    unsigned id;          // RETRO_DEVICE_ID_JOYPAD_*
    const char *name;     // "L", "Up", ...
    const char *config;   // key in input.cfg: "l", "up", ...
};
const std::vector<ConsoleButton> &console_buttons();

class Input {
public:
    Input();

    // Call for every SDL event; opens and closes controllers as they come and go.
    void handle_event(const SDL_Event &e);

    // Opens controllers already connected at startup.
    void open_connected();
    void close_all();

    // RetroPad state for libretro (port 0 only for now), and for the hub's own screens.
    bool pressed(unsigned port, unsigned retro_id) const;
    // The controller's binding alone, keyboard left out: for typing, when keys are text.
    bool pad_only(unsigned retro_id) const;

    // Bindings: defaults, and <data>/input.cfg (missing entries keep their defaults).
    void reset_defaults();
    bool load(const std::string &path);
    bool save(const std::string &path, std::string &error) const;
    std::array<ButtonBinding, kRetroPadButtons> bindings;
    float stick_deadzone = 0.5f;   // the left stick also drives the D-pad past this fraction

    // Rebinding: begin_capture() notes where every axis rests; then capture() turns the next
    // fresh press (a key, a button, a hat, or an axis moved well away from its rest) into a
    // binding. Returns true once something was pressed: `key` or `pad` is set (the other None).
    void begin_capture();
    bool capture(const SDL_Event &e, SDL_Scancode &key, PadInput &pad) const;

    // Names of the connected controllers, for the Controls screen.
    std::vector<std::string> controller_names() const;

private:
    void open(SDL_JoystickID id);
    void close(SDL_JoystickID id);
    bool stick_dir(unsigned retro_id) const;
    bool pad_pressed(const PadInput &in) const;
    float rest_of(SDL_JoystickID id, int axis, bool gamepad) const;

    std::vector<SDL_Gamepad *> pads_;
    std::vector<SDL_Joystick *> joys_;   // controllers SDL has no gamepad mapping for
    struct Rest {
        SDL_JoystickID id;
        int axis;
        bool gamepad;
        float value;
    };
    std::vector<Rest> rest_;
};

}  // namespace quadm

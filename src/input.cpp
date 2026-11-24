// SPDX-License-Identifier: GPL-3.0-or-later
// Controls (input.h): one keyboard key and one controller input per console button,
// saved in input.cfg, read for QuadM's own screens and passed to the cores as the RetroPad.
// Controllers SDL knows are read as gamepads; others as raw joysticks.
#include "input.h"

#include "libretro_api.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>

namespace quadm {

namespace {

// A controller input counts as pressed past this fraction of an axis's travel.
constexpr float kAxisPress = 0.5f;
// Rebinding: an axis must move this far from where it rested when capture began.
constexpr float kAxisCapture = 0.6f;

const char *hat_name(int dir) {
    switch (dir) {
    case SDL_HAT_UP: return "up";
    case SDL_HAT_DOWN: return "down";
    case SDL_HAT_LEFT: return "left";
    case SDL_HAT_RIGHT: return "right";
    default: return "";
    }
}

int hat_from_name(const std::string &s) {
    if (s == "up") return SDL_HAT_UP;
    if (s == "down") return SDL_HAT_DOWN;
    if (s == "left") return SDL_HAT_LEFT;
    if (s == "right") return SDL_HAT_RIGHT;
    return 0;
}

// Positional names for the Controls screen (labels on the pad differ between makers).
std::string button_label(SDL_GamepadButton b) {
    switch (b) {
    case SDL_GAMEPAD_BUTTON_SOUTH: return "Bottom face button";
    case SDL_GAMEPAD_BUTTON_EAST: return "Right face button";
    case SDL_GAMEPAD_BUTTON_WEST: return "Left face button";
    case SDL_GAMEPAD_BUTTON_NORTH: return "Top face button";
    case SDL_GAMEPAD_BUTTON_BACK: return "Select / Back";
    case SDL_GAMEPAD_BUTTON_START: return "Start";
    case SDL_GAMEPAD_BUTTON_GUIDE: return "Home / Guide";
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return "Left shoulder";
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return "Right shoulder";
    case SDL_GAMEPAD_BUTTON_LEFT_STICK: return "Left stick press";
    case SDL_GAMEPAD_BUTTON_RIGHT_STICK: return "Right stick press";
    case SDL_GAMEPAD_BUTTON_DPAD_UP: return "D-pad up";
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return "D-pad down";
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return "D-pad left";
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return "D-pad right";
    default: {
        const char *n = SDL_GetGamepadStringForButton(b);
        return n ? n : "button " + std::to_string(int(b));
    }
    }
}

std::string axis_label(SDL_GamepadAxis a, int dir) {
    switch (a) {
    case SDL_GAMEPAD_AXIS_LEFT_TRIGGER: return "Left trigger";
    case SDL_GAMEPAD_AXIS_RIGHT_TRIGGER: return "Right trigger";
    case SDL_GAMEPAD_AXIS_LEFTX: return dir < 0 ? "Left stick left" : "Left stick right";
    case SDL_GAMEPAD_AXIS_LEFTY: return dir < 0 ? "Left stick up" : "Left stick down";
    case SDL_GAMEPAD_AXIS_RIGHTX: return dir < 0 ? "Right stick left" : "Right stick right";
    case SDL_GAMEPAD_AXIS_RIGHTY: return dir < 0 ? "Right stick up" : "Right stick down";
    default: return "axis " + std::to_string(int(a)) + (dir < 0 ? "-" : "+");
    }
}

float axis_value(Sint16 v) { return float(v) / 32767.0f; }

}  // namespace

// --- PadInput -------------------------------------------------------------------------------

// input.cfg's text for a controller input: none, button:<name>, axis:<name>+/-,
// joybutton:<n>, joyhat:<n>:<dir>, joyaxis:<n>+/-.
std::string PadInput::to_config() const {
    switch (kind) {
    case Kind::None: return "none";
    case Kind::Button: {
        const char *n = SDL_GetGamepadStringForButton(SDL_GamepadButton(index));
        return std::string("button:") + (n ? n : std::to_string(index));
    }
    case Kind::Axis: {
        const char *n = SDL_GetGamepadStringForAxis(SDL_GamepadAxis(index));
        return std::string("axis:") + (n ? n : std::to_string(index)) + (dir < 0 ? "-" : "+");
    }
    case Kind::JoyButton: return "joy:button" + std::to_string(index);
    case Kind::JoyHat: return "joy:hat" + std::to_string(index) + ":" + hat_name(dir);
    case Kind::JoyAxis: return "joy:axis" + std::to_string(index) + (dir < 0 ? "-" : "+");
    }
    return "none";
}

// The reverse of to_config; false for text it can't read.
bool PadInput::from_config(const std::string &s, PadInput &out) {
    PadInput p;
    auto sign = [](const std::string &t, std::string &body, int &dir) {
        if (t.empty() || (t.back() != '+' && t.back() != '-')) return false;
        dir = t.back() == '-' ? -1 : 1;
        body = t.substr(0, t.size() - 1);
        return true;
    };
    if (s == "none" || s.empty()) {
        out = p;
        return true;
    }
    if (s.rfind("button:", 0) == 0) {
        const SDL_GamepadButton b = SDL_GetGamepadButtonFromString(s.substr(7).c_str());
        if (b == SDL_GAMEPAD_BUTTON_INVALID) return false;
        p.kind = Kind::Button;
        p.index = int(b);
    } else if (s.rfind("axis:", 0) == 0) {
        std::string body;
        if (!sign(s.substr(5), body, p.dir)) return false;
        const SDL_GamepadAxis a = SDL_GetGamepadAxisFromString(body.c_str());
        if (a == SDL_GAMEPAD_AXIS_INVALID) return false;
        p.kind = Kind::Axis;
        p.index = int(a);
    } else if (s.rfind("joy:button", 0) == 0) {
        p.kind = Kind::JoyButton;
        p.index = std::atoi(s.c_str() + 10);
    } else if (s.rfind("joy:hat", 0) == 0) {
        const size_t colon = s.find(':', 7);
        if (colon == std::string::npos) return false;
        p.kind = Kind::JoyHat;
        p.index = std::atoi(s.substr(7, colon - 7).c_str());
        p.dir = hat_from_name(s.substr(colon + 1));
        if (!p.dir) return false;
    } else if (s.rfind("joy:axis", 0) == 0) {
        std::string body;
        if (!sign(s.substr(8), body, p.dir)) return false;
        p.kind = Kind::JoyAxis;
        p.index = std::atoi(body.c_str());
    } else {
        return false;
    }
    out = p;
    return true;
}

std::string PadInput::label() const {
    switch (kind) {
    case Kind::None: return "-";
    case Kind::Button: return button_label(SDL_GamepadButton(index));
    case Kind::Axis: return axis_label(SDL_GamepadAxis(index), dir);
    case Kind::JoyButton: return "Button " + std::to_string(index);
    case Kind::JoyHat: return "Hat " + std::to_string(index) + " " + hat_name(dir);
    case Kind::JoyAxis: return "Axis " + std::to_string(index) + (dir < 0 ? "-" : "+");
    }
    return "-";
}

const std::vector<ConsoleButton> &console_buttons() {
    static const std::vector<ConsoleButton> list = {
        {RETRO_DEVICE_ID_JOYPAD_L, "L", "l"},
        {RETRO_DEVICE_ID_JOYPAD_R, "R", "r"},
        {RETRO_DEVICE_ID_JOYPAD_SELECT, "Select", "select"},
        {RETRO_DEVICE_ID_JOYPAD_START, "Start", "start"},
        {RETRO_DEVICE_ID_JOYPAD_UP, "D-pad up", "up"},
        {RETRO_DEVICE_ID_JOYPAD_DOWN, "D-pad down", "down"},
        {RETRO_DEVICE_ID_JOYPAD_LEFT, "D-pad left", "left"},
        {RETRO_DEVICE_ID_JOYPAD_RIGHT, "D-pad right", "right"},
        {RETRO_DEVICE_ID_JOYPAD_Y, "Y", "y"},
        {RETRO_DEVICE_ID_JOYPAD_X, "X", "x"},
        {RETRO_DEVICE_ID_JOYPAD_B, "B", "b"},
        {RETRO_DEVICE_ID_JOYPAD_A, "A", "a"},
    };
    return list;
}

// --- Input ----------------------------------------------------------------------------------

Input::Input() { reset_defaults(); }

void Input::reset_defaults() {
    // True to the original consoles. RetroPad uses the SNES layout, which is also how mGBA maps
    // the GBA's A/B/L/R.
    bindings = {};
    auto bind = [&](unsigned id, SDL_Scancode key, SDL_GamepadButton pad) {
        bindings[id].key = key;
        bindings[id].pad = PadInput{PadInput::Kind::Button, int(pad), 0};
    };
    bind(RETRO_DEVICE_ID_JOYPAD_UP, SDL_SCANCODE_UP, SDL_GAMEPAD_BUTTON_DPAD_UP);
    bind(RETRO_DEVICE_ID_JOYPAD_DOWN, SDL_SCANCODE_DOWN, SDL_GAMEPAD_BUTTON_DPAD_DOWN);
    bind(RETRO_DEVICE_ID_JOYPAD_LEFT, SDL_SCANCODE_LEFT, SDL_GAMEPAD_BUTTON_DPAD_LEFT);
    bind(RETRO_DEVICE_ID_JOYPAD_RIGHT, SDL_SCANCODE_RIGHT, SDL_GAMEPAD_BUTTON_DPAD_RIGHT);
    bind(RETRO_DEVICE_ID_JOYPAD_B, SDL_SCANCODE_Z, SDL_GAMEPAD_BUTTON_SOUTH);
    bind(RETRO_DEVICE_ID_JOYPAD_A, SDL_SCANCODE_X, SDL_GAMEPAD_BUTTON_EAST);
    bind(RETRO_DEVICE_ID_JOYPAD_Y, SDL_SCANCODE_A, SDL_GAMEPAD_BUTTON_WEST);
    bind(RETRO_DEVICE_ID_JOYPAD_X, SDL_SCANCODE_S, SDL_GAMEPAD_BUTTON_NORTH);
    bind(RETRO_DEVICE_ID_JOYPAD_L, SDL_SCANCODE_Q, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER);
    bind(RETRO_DEVICE_ID_JOYPAD_R, SDL_SCANCODE_W, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER);
    bind(RETRO_DEVICE_ID_JOYPAD_START, SDL_SCANCODE_RETURN, SDL_GAMEPAD_BUTTON_START);
    bind(RETRO_DEVICE_ID_JOYPAD_SELECT, SDL_SCANCODE_RSHIFT, SDL_GAMEPAD_BUTTON_BACK);
}

// (input.h) <button>.key= and <button>.pad= lines over the defaults; unknown lines are
// skipped, so an older or newer file still loads.
bool Input::load(const std::string &path) {
    std::ifstream f(path);
    if (!f) return false;
    std::map<std::string, unsigned> ids;
    for (const auto &b : console_buttons()) ids[b.config] = b.id;
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        const size_t eq = line.find('='), dot = line.find('.');
        if (eq == std::string::npos || dot == std::string::npos || dot > eq) continue;
        const auto it = ids.find(line.substr(0, dot));
        if (it == ids.end()) continue;
        const std::string field = line.substr(dot + 1, eq - dot - 1), value = line.substr(eq + 1);
        ButtonBinding &b = bindings[it->second];
        if (field == "key") {
            b.key = value == "none" ? SDL_SCANCODE_UNKNOWN : SDL_GetScancodeFromName(value.c_str());
        } else if (field == "pad") {
            PadInput p;
            if (PadInput::from_config(value, p)) b.pad = p;
            else std::fprintf(stderr, "input.cfg: cannot read %s\n", line.c_str());
        }
    }
    return true;
}

// (input.h) Through a .tmp file renamed over the old one.
bool Input::save(const std::string &path, std::string &error) const {
    const std::string tmp = path + ".tmp";
    {
        std::ofstream f(tmp, std::ios::trunc);
        f << "# QuadM controls (Options > Controls; DECISIONS.md #26). One keyboard key and one\n"
             "# controller input per console button. Used by QuadM's screens, bsnes and mGBA.\n";
        for (const auto &cb : console_buttons()) {
            const ButtonBinding &b = bindings[cb.id];
            const char *key = b.key == SDL_SCANCODE_UNKNOWN ? "" : SDL_GetScancodeName(b.key);
            f << cb.config << ".key=" << (key && *key ? key : "none") << '\n'
              << cb.config << ".pad=" << b.pad.to_config() << '\n';
        }
        if (!f) {
            error = "cannot write " + tmp;
            return false;
        }
    }
    std::remove(path.c_str());
    if (std::rename(tmp.c_str(), path.c_str()) != 0) {
        error = "cannot write " + path;
        return false;
    }
    return true;
}

// (input.h) A newly connected controller: as a gamepad when SDL has a mapping for it.
void Input::open(SDL_JoystickID id) {
    if (SDL_IsGamepad(id)) {
        for (SDL_Gamepad *p : pads_)
            if (SDL_GetGamepadID(p) == id) return;
        SDL_Gamepad *pad = SDL_OpenGamepad(id);
        if (!pad) {
            std::fprintf(stderr, "gamepad %u: cannot open: %s\n", unsigned(id), SDL_GetError());
            return;
        }
        const char *name = SDL_GetGamepadName(pad);
        std::fprintf(stderr, "gamepad connected: %s\n", name ? name : "(unnamed)");
        pads_.push_back(pad);
        return;
    }
    for (SDL_Joystick *j : joys_)
        if (SDL_GetJoystickID(j) == id) return;
    SDL_Joystick *joy = SDL_OpenJoystick(id);
    if (!joy) {
        std::fprintf(stderr, "controller %u: cannot open: %s\n", unsigned(id), SDL_GetError());
        return;
    }
    const char *name = SDL_GetJoystickName(joy);
    std::fprintf(stderr, "controller connected (no gamepad mapping; raw buttons): %s\n", name ? name : "(unnamed)");
    joys_.push_back(joy);
}

void Input::close(SDL_JoystickID id) {
    auto p = std::find_if(pads_.begin(), pads_.end(), [id](SDL_Gamepad *g) { return SDL_GetGamepadID(g) == id; });
    if (p != pads_.end()) {
        std::fprintf(stderr, "gamepad disconnected\n");
        SDL_CloseGamepad(*p);
        pads_.erase(p);
    }
    auto j = std::find_if(joys_.begin(), joys_.end(), [id](SDL_Joystick *s) { return SDL_GetJoystickID(s) == id; });
    if (j != joys_.end()) {
        std::fprintf(stderr, "controller disconnected\n");
        SDL_CloseJoystick(*j);
        joys_.erase(j);
    }
}

void Input::open_connected() {
    int count = 0;
    SDL_JoystickID *ids = SDL_GetJoysticks(&count);   // gamepads and other controllers
    if (!ids) return;
    for (int i = 0; i < count; ++i) open(ids[i]);
    SDL_free(ids);
}

void Input::close_all() {
    for (SDL_Gamepad *p : pads_) SDL_CloseGamepad(p);
    for (SDL_Joystick *j : joys_) SDL_CloseJoystick(j);
    pads_.clear();
    joys_.clear();
}

void Input::handle_event(const SDL_Event &e) {
    // A gamepad is also a joystick: JOYSTICK_ADDED arrives for every controller, and open() picks
    // the gamepad API when SDL has a mapping for it.
    if (e.type == SDL_EVENT_JOYSTICK_ADDED) open(e.jdevice.which);
    else if (e.type == SDL_EVENT_JOYSTICK_REMOVED) close(e.jdevice.which);
}

std::vector<std::string> Input::controller_names() const {
    std::vector<std::string> out;
    for (SDL_Gamepad *p : pads_) {
        const char *n = SDL_GetGamepadName(p);
        out.push_back(n ? n : "(unnamed gamepad)");
    }
    for (SDL_Joystick *j : joys_) {
        const char *n = SDL_GetJoystickName(j);
        out.push_back(std::string(n ? n : "(unnamed controller)") + " (raw)");
    }
    return out;
}

// (input.h) The left stick, past the deadzone, as a d-pad direction.
bool Input::stick_dir(unsigned retro_id) const {
    const float limit = stick_deadzone * 32767.0f;
    for (SDL_Gamepad *p : pads_) {
        const float x = SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_LEFTX);
        const float y = SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_LEFTY);
        switch (retro_id) {
        case RETRO_DEVICE_ID_JOYPAD_LEFT:  if (x < -limit) return true; break;
        case RETRO_DEVICE_ID_JOYPAD_RIGHT: if (x >  limit) return true; break;
        case RETRO_DEVICE_ID_JOYPAD_UP:    if (y < -limit) return true; break;
        case RETRO_DEVICE_ID_JOYPAD_DOWN:  if (y >  limit) return true; break;
        default: return false;
        }
    }
    return false;
}

// Whether a bound controller input is held on any connected controller. Raw axes count
// from where they rested at the last capture.
bool Input::pad_pressed(const PadInput &in) const {
    switch (in.kind) {
    case PadInput::Kind::None: return false;
    case PadInput::Kind::Button:
        for (SDL_Gamepad *p : pads_)
            if (SDL_GetGamepadButton(p, SDL_GamepadButton(in.index))) return true;
        return false;
    case PadInput::Kind::Axis:
        for (SDL_Gamepad *p : pads_)
            if (axis_value(SDL_GetGamepadAxis(p, SDL_GamepadAxis(in.index))) * float(in.dir) > kAxisPress) return true;
        return false;
    case PadInput::Kind::JoyButton:
        for (SDL_Joystick *j : joys_)
            if (SDL_GetJoystickButton(j, in.index)) return true;
        return false;
    case PadInput::Kind::JoyHat:
        for (SDL_Joystick *j : joys_)
            if (SDL_GetJoystickHat(j, in.index) & in.dir) return true;
        return false;
    case PadInput::Kind::JoyAxis:
        for (SDL_Joystick *j : joys_) {
            const float rest = rest_of(SDL_GetJoystickID(j), in.index, false);
            if ((axis_value(SDL_GetJoystickAxis(j, in.index)) - rest) * float(in.dir) > kAxisPress) return true;
        }
        return false;
    }
    return false;
}

// (input.h) The RetroPad state the cores read: player 1 only; the key, the controller
// input, or (for the d-pad) the left stick.
bool Input::pressed(unsigned port, unsigned retro_id) const {
    if (port != 0 || retro_id >= kRetroPadButtons) return false;
    const ButtonBinding &b = bindings[retro_id];
    const bool *keys = SDL_GetKeyboardState(nullptr);
    if (b.key != SDL_SCANCODE_UNKNOWN && keys[b.key]) return true;
    if (pad_pressed(b.pad)) return true;
    return stick_dir(retro_id);
}

// (input.h)
bool Input::pad_only(unsigned retro_id) const {
    return retro_id < kRetroPadButtons && pad_pressed(bindings[retro_id].pad);
}

// Where an axis rests: raw joystick triggers often rest at one end (-1), not at 0. Taken at the
// last begin_capture(); 0 for an axis not seen then.
float Input::rest_of(SDL_JoystickID id, int axis, bool gamepad) const {
    for (const Rest &r : rest_)
        if (r.id == id && r.axis == axis && r.gamepad == gamepad) return r.value;
    return 0.0f;
}

void Input::begin_capture() {
    rest_.clear();
    for (SDL_Gamepad *p : pads_)
        for (int a = 0; a < SDL_GAMEPAD_AXIS_COUNT; ++a)
            rest_.push_back({SDL_GetGamepadID(p), a, true, axis_value(SDL_GetGamepadAxis(p, SDL_GamepadAxis(a)))});
    for (SDL_Joystick *j : joys_)
        for (int a = 0; a < SDL_GetNumJoystickAxes(j); ++a)
            rest_.push_back({SDL_GetJoystickID(j), a, false, axis_value(SDL_GetJoystickAxis(j, a))});
}

// (input.h) Rebinding: the key or controller input an event presses, if any.
bool Input::capture(const SDL_Event &e, SDL_Scancode &key, PadInput &pad) const {
    key = SDL_SCANCODE_UNKNOWN;
    pad = PadInput{};
    switch (e.type) {
    case SDL_EVENT_KEY_DOWN:
        if (e.key.repeat) return false;
        key = e.key.scancode;
        return true;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        pad = {PadInput::Kind::Button, int(e.gbutton.button), 0};
        return true;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION: {
        const float v = axis_value(e.gaxis.value) - rest_of(e.gaxis.which, e.gaxis.axis, true);
        if (std::fabs(v) < kAxisCapture) return false;
        pad = {PadInput::Kind::Axis, int(e.gaxis.axis), v < 0 ? -1 : 1};
        return true;
    }
    // Raw events only for controllers without a gamepad mapping (a gamepad sends both).
    case SDL_EVENT_JOYSTICK_BUTTON_DOWN:
        if (SDL_IsGamepad(e.jbutton.which)) return false;
        pad = {PadInput::Kind::JoyButton, int(e.jbutton.button), 0};
        return true;
    case SDL_EVENT_JOYSTICK_HAT_MOTION: {
        if (SDL_IsGamepad(e.jhat.which)) return false;
        for (int d : {SDL_HAT_UP, SDL_HAT_DOWN, SDL_HAT_LEFT, SDL_HAT_RIGHT})
            if (e.jhat.value & d) {
                pad = {PadInput::Kind::JoyHat, int(e.jhat.hat), d};
                return true;
            }
        return false;
    }
    case SDL_EVENT_JOYSTICK_AXIS_MOTION: {
        if (SDL_IsGamepad(e.jaxis.which)) return false;
        const float v = axis_value(e.jaxis.value) - rest_of(e.jaxis.which, e.jaxis.axis, false);
        if (std::fabs(v) < kAxisCapture) return false;
        pad = {PadInput::Kind::JoyAxis, int(e.jaxis.axis), v < 0 ? -1 : 1};
        return true;
    }
    default:
        return false;
    }
}

}  // namespace quadm

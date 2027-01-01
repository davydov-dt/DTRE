// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "gamepad.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <iostream>
#include <string>

#include <GLFW/glfw3.h>

#include "ui_text.hpp"
#include "viewer_state.hpp"

namespace openrts::viewer {
namespace {

constexpr std::size_t index(const PadControl control) noexcept { return static_cast<std::size_t>(control); }

// The triggers press at a third of their travel, let go below a quarter;
// the left stick's arrows at half its tilt, below a third; the right
// stick does nothing within its dead zone.
constexpr float trigger_on = 0.35f, trigger_off = 0.25f;
constexpr float arrow_on = 0.5f, arrow_off = 0.35f;
constexpr double stick_dead = 0.18;
// A held: the left button goes down after this long (a held cab button, a
// handle taken), else a tap is a click.
constexpr double left_hold = 0.3;
// The triggers as the wheel: a step at once, the next after the first
// wait, then one each wait (shorter the deeper the trigger).
constexpr double wheel_first = 0.45, wheel_slow = 0.3, wheel_fast = 0.08;

struct Name {
    const char* text;
    int code;
};
constexpr Name key_names[] = {
    {"Space", GLFW_KEY_SPACE},
    {"'", GLFW_KEY_APOSTROPHE},
    {",", GLFW_KEY_COMMA},
    {"-", GLFW_KEY_MINUS},
    {".", GLFW_KEY_PERIOD},
    {"/", GLFW_KEY_SLASH},
    {";", GLFW_KEY_SEMICOLON},
    {"=", GLFW_KEY_EQUAL},
    {"[", GLFW_KEY_LEFT_BRACKET},
    {"\\", GLFW_KEY_BACKSLASH},
    {"]", GLFW_KEY_RIGHT_BRACKET},
    {"`", GLFW_KEY_GRAVE_ACCENT},
    {"Esc", GLFW_KEY_ESCAPE},
    {"Escape", GLFW_KEY_ESCAPE},
    {"Enter", GLFW_KEY_ENTER},
    {"Tab", GLFW_KEY_TAB},
    {"Backspace", GLFW_KEY_BACKSPACE},
    {"Insert", GLFW_KEY_INSERT},
    {"Delete", GLFW_KEY_DELETE},
    {"Right", GLFW_KEY_RIGHT},
    {"Left", GLFW_KEY_LEFT},
    {"Down", GLFW_KEY_DOWN},
    {"Up", GLFW_KEY_UP},
    {"PageUp", GLFW_KEY_PAGE_UP},
    {"PageDown", GLFW_KEY_PAGE_DOWN},
    {"Home", GLFW_KEY_HOME},
    {"End", GLFW_KEY_END},
    {"CapsLock", GLFW_KEY_CAPS_LOCK},
    {"Pause", GLFW_KEY_PAUSE},
    {"Num.", GLFW_KEY_KP_DECIMAL},
    {"Num/", GLFW_KEY_KP_DIVIDE},
    {"Num*", GLFW_KEY_KP_MULTIPLY},
    {"Num-", GLFW_KEY_KP_SUBTRACT},
    {"Num+", GLFW_KEY_KP_ADD},
    {"NumEnter", GLFW_KEY_KP_ENTER},
    {"Shift", GLFW_KEY_LEFT_SHIFT},
    {"Ctrl", GLFW_KEY_LEFT_CONTROL},
    {"Alt", GLFW_KEY_LEFT_ALT},
    {"RShift", GLFW_KEY_RIGHT_SHIFT},
    {"RCtrl", GLFW_KEY_RIGHT_CONTROL},
    {"RAlt", GLFW_KEY_RIGHT_ALT},
};

struct ControlName {
    const char* key;  // gamepad_<key>
    const char* name; // as shown
};
constexpr ControlName control_names[pad_controls] = {
    {"a", "A"},          {"b", "B"},         {"x", "X"},           {"y", "Y"},
    {"lb", "LB"},        {"rb", "RB"},       {"back", "View"},     {"start", "Menu"},
    {"guide", "Xbox"},   {"l3", "L3"},       {"r3", "R3"},         {"up", "D-pad up"},
    {"right", "D-pad right"}, {"down", "D-pad down"}, {"left", "D-pad left"}, {"lt", "LT"},
    {"rt", "RT"},
};

[[nodiscard]] bool same_text(const std::string_view a, const std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](const char x, const char y) {
               return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
           });
}

[[nodiscard]] bool starts_with_text(const std::string_view text, const std::string_view start) {
    return text.size() > start.size() && same_text(text.substr(0, start.size()), start);
}

[[nodiscard]] PadTarget key(const int code) { return {.kind = PadTarget::Kind::key, .code = code}; }
[[nodiscard]] PadTarget mouse(const int button) { return {.kind = PadTarget::Kind::mouse, .code = button}; }

[[nodiscard]] bool is_trigger(const std::size_t i) { return i == index(PadControl::lt) || i == index(PadControl::rt); }

[[nodiscard]] double wheel_wait(const float depth) {
    const double k = std::clamp((static_cast<double>(depth) - trigger_on) / (1.0 - trigger_on), 0.0, 1.0);
    return wheel_slow + (wheel_fast - wheel_slow) * k;
}

} // namespace

const char* pad_control_key(const PadControl control) noexcept {
    return control < PadControl::count ? control_names[index(control)].key : "";
}

const char* pad_control_name(const PadControl control) noexcept {
    return control < PadControl::count ? control_names[index(control)].name : "";
}

std::optional<PadTarget> parse_pad_target(std::string_view text) {
    while (!text.empty() && text.front() == ' ') text.remove_prefix(1);
    while (!text.empty() && text.back() == ' ') text.remove_suffix(1);
    if (text.empty()) return std::nullopt;
    if (same_text(text, "none")) return PadTarget{};
    int mods = 0;
    for (bool more = true; more;) {
        more = false;
        for (const auto& [prefix, mod] : {std::pair{std::string_view("Shift+"), GLFW_MOD_SHIFT}, std::pair{std::string_view("Ctrl+"), GLFW_MOD_CONTROL},
                                          std::pair{std::string_view("Alt+"), GLFW_MOD_ALT}}) {
            if (starts_with_text(text, prefix)) {
                mods |= mod;
                text.remove_prefix(prefix.size());
                more = true;
            }
        }
    }
    PadTarget out;
    if (text.size() == 1 && std::isalnum(static_cast<unsigned char>(text[0]))) {
        out = key(std::toupper(static_cast<unsigned char>(text[0]))); // GLFW's letters and digits are their ASCII
    } else if (text.size() == 6 && starts_with_text(text, "Mouse") && text[5] >= '1' && text[5] <= '5') {
        out = mouse(text[5] - '1');
    } else if (text.size() >= 2 && (text[0] == 'F' || text[0] == 'f') && std::all_of(text.begin() + 1, text.end(), [](const char c) { return std::isdigit(static_cast<unsigned char>(c)) != 0; })) {
        const int n = std::stoi(std::string(text.substr(1)));
        if (n < 1 || n > 12) return std::nullopt;
        out = key(GLFW_KEY_F1 + n - 1);
    } else if (text.size() == 4 && starts_with_text(text, "Num") && std::isdigit(static_cast<unsigned char>(text[3]))) {
        out = key(GLFW_KEY_KP_0 + (text[3] - '0'));
    } else {
        const auto found = std::find_if(std::begin(key_names), std::end(key_names), [&](const Name& n) { return same_text(n.text, text); });
        if (found == std::end(key_names)) return std::nullopt;
        out = key(found->code);
    }
    if (out.kind == PadTarget::Kind::mouse && mods != 0) return std::nullopt; // the mouse with a modifier: not one
    out.mods = mods;
    return out;
}

std::string pad_target_name(const PadTarget& target) {
    if (target.kind == PadTarget::Kind::none) return "none";
    if (target.kind == PadTarget::Kind::mouse) return "Mouse" + std::to_string(target.code + 1);
    std::string out;
    if ((target.mods & GLFW_MOD_CONTROL) != 0) out += "Ctrl+";
    if ((target.mods & GLFW_MOD_ALT) != 0) out += "Alt+";
    if ((target.mods & GLFW_MOD_SHIFT) != 0) out += "Shift+";
    const int c = target.code;
    if ((c >= GLFW_KEY_A && c <= GLFW_KEY_Z) || (c >= GLFW_KEY_0 && c <= GLFW_KEY_9)) return out + static_cast<char>(c);
    if (c >= GLFW_KEY_F1 && c <= GLFW_KEY_F12) return out + "F" + std::to_string(c - GLFW_KEY_F1 + 1);
    if (c >= GLFW_KEY_KP_0 && c <= GLFW_KEY_KP_9) return out + "Num" + std::to_string(c - GLFW_KEY_KP_0);
    for (const auto& n : key_names)
        if (n.code == c) return out + n.text;
    return out + "?";
}

PadBindings default_pad_bindings() {
    PadBindings b{};
    const auto set = [&](const PadControl c, const PadTarget t) { b[index(c)] = t; };
    set(PadControl::rt, key(GLFW_KEY_A));
    set(PadControl::lt, key(GLFW_KEY_D));
    set(PadControl::rb, key(GLFW_KEY_SEMICOLON));
    set(PadControl::lb, key(GLFW_KEY_APOSTROPHE));
    set(PadControl::up, key(GLFW_KEY_LEFT_BRACKET));
    set(PadControl::down, key(GLFW_KEY_RIGHT_BRACKET));
    set(PadControl::left, key(GLFW_KEY_S));
    set(PadControl::right, key(GLFW_KEY_W));
    set(PadControl::y, key(GLFW_KEY_M));
    set(PadControl::b, key(GLFW_KEY_SPACE));
    set(PadControl::x, key(GLFW_KEY_X));
    set(PadControl::a, mouse(GLFW_MOUSE_BUTTON_LEFT));
    set(PadControl::l3, mouse(GLFW_MOUSE_BUTTON_5)); // the radio's key (the chat's default)
    set(PadControl::r3, mouse(GLFW_MOUSE_BUTTON_MIDDLE));
    set(PadControl::back, key(GLFW_KEY_CAPS_LOCK)); // the mouse lock
    set(PadControl::start, key(GLFW_KEY_ESCAPE));
    return b;
}

PadBindings remembered_pad_bindings() {
    auto b = default_pad_bindings();
    for (std::size_t i = 0; i < pad_controls; ++i) {
        const std::string name = std::string("gamepad_") + control_names[i].key;
        const auto text = remembered(name);
        if (!text) continue;
        if (const auto target = parse_pad_target(*text)) {
            b[i] = *target;
        } else {
            std::cout << trf("gamepad: %s=%s is no key or mouse button; its default kept", name.c_str(), text->c_str()) << std::endl;
        }
    }
    return b;
}

Gamepad::Gamepad(const PadBindings& bindings) : bindings_(bindings) {}

void Gamepad::set_bindings(const PadBindings& bindings) {
    std::vector<PadEvent> ignored;
    let_all_go(ignored);
    bindings_ = bindings;
}

void Gamepad::press(const PadEvent::Kind kind, const int code, const int mods, std::vector<PadEvent>& out) {
    auto& held = kind == PadEvent::Kind::key ? keys_ : mouse_;
    if (++held[code] == 1) out.push_back({.kind = kind, .code = code, .down = true, .mods = mods});
}

void Gamepad::release(const PadEvent::Kind kind, const int code, const int mods, std::vector<PadEvent>& out) {
    auto& held = kind == PadEvent::Kind::key ? keys_ : mouse_;
    const auto it = held.find(code);
    if (it == held.end()) return;
    if (--it->second > 0) return;
    held.erase(it);
    out.push_back({.kind = kind, .code = code, .down = false, .mods = mods});
}

void Gamepad::target_down(const PadTarget& target, const int keyboard_mods, std::vector<PadEvent>& out) {
    if (target.kind == PadTarget::Kind::mouse) {
        press(PadEvent::Kind::mouse_button, target.code, keyboard_mods, out);
        return;
    }
    if (target.kind != PadTarget::Kind::key) return;
    int mods = keyboard_mods;
    for (const auto& [mod, modifier] : {std::pair{GLFW_MOD_CONTROL, GLFW_KEY_LEFT_CONTROL}, std::pair{GLFW_MOD_ALT, GLFW_KEY_LEFT_ALT},
                                        std::pair{GLFW_MOD_SHIFT, GLFW_KEY_LEFT_SHIFT}}) {
        if ((target.mods & mod) == 0) continue;
        press(PadEvent::Kind::key, modifier, mods, out);
        mods |= mod;
    }
    press(PadEvent::Kind::key, target.code, mods, out);
}

void Gamepad::target_up(const PadTarget& target, const int keyboard_mods, std::vector<PadEvent>& out) {
    if (target.kind == PadTarget::Kind::mouse) {
        release(PadEvent::Kind::mouse_button, target.code, keyboard_mods, out);
        return;
    }
    if (target.kind != PadTarget::Kind::key) return;
    release(PadEvent::Kind::key, target.code, keyboard_mods | target.mods, out);
    for (const auto& [mod, modifier] : {std::pair{GLFW_MOD_SHIFT, GLFW_KEY_LEFT_SHIFT}, std::pair{GLFW_MOD_ALT, GLFW_KEY_LEFT_ALT},
                                        std::pair{GLFW_MOD_CONTROL, GLFW_KEY_LEFT_CONTROL}}) {
        if ((target.mods & mod) != 0) release(PadEvent::Kind::key, modifier, keyboard_mods, out);
    }
}

void Gamepad::let_all_go(std::vector<PadEvent>& out) {
    for (const auto& [code, _] : keys_) out.push_back({.kind = PadEvent::Kind::key, .code = code, .down = false});
    for (const auto& [code, _] : mouse_) out.push_back({.kind = PadEvent::Kind::mouse_button, .code = code, .down = false});
    keys_.clear();
    mouse_.clear();
    held_ = {};
    suppressed_ = {};
    left_ = {};
    arrows_ = {};
}

std::vector<PadEvent> Gamepad::update(const std::optional<PadState>& state, const double now, const PadAim aim, const double height,
                                      const int keyboard_mods) {
    std::vector<PadEvent> out;
    const double dt = last_ < 0.0 ? 0.0 : std::clamp(now - last_, 0.0, 0.1);
    last_ = now;
    if (!state) {
        let_all_go(out);
        return out;
    }
    const auto& s = *state;

    // The controls as pressed now (the triggers by their travel).
    std::array<bool, pad_controls> pressed{};
    std::array<float, pad_controls> depth{};
    for (std::size_t i = 0; i < s.buttons.size(); ++i) pressed[i] = s.buttons[i];
    for (const auto [control, axis] : {std::pair{PadControl::lt, GLFW_GAMEPAD_AXIS_LEFT_TRIGGER}, std::pair{PadControl::rt, GLFW_GAMEPAD_AXIS_RIGHT_TRIGGER}}) {
        const auto i = index(control);
        depth[i] = (s.axes[static_cast<std::size_t>(axis)] + 1.0f) * 0.5f;
        pressed[i] = depth[i] >= (held_[i] ? trigger_off : trigger_on);
    }

    // The right stick: its tilt past the dead zone, squared (fine near the middle).
    const double sx = s.axes[GLFW_GAMEPAD_AXIS_RIGHT_X], sy = s.axes[GLFW_GAMEPAD_AXIS_RIGHT_Y];
    const double tilt = std::hypot(sx, sy);
    const double m = tilt > stick_dead ? std::min((tilt - stick_dead) / (1.0 - stick_dead), 1.0) : 0.0;

    // The controls on the left button (A by default).
    const auto is_left = [&](const std::size_t i) {
        return !is_trigger(i) && bindings_[i].kind == PadTarget::Kind::mouse && bindings_[i].code == GLFW_MOUSE_BUTTON_LEFT;
    };
    for (std::size_t i = 0; i < pad_controls; ++i) {
        if (!is_left(i)) continue;
        auto& l = left_[i];
        if (pressed[i] && l == LeftPress::idle) {
            l = LeftPress::pending;
            left_at_[i] = now;
        }
        if (l == LeftPress::pending && pressed[i] && (m > 0.0 || now - left_at_[i] >= left_hold)) {
            press(PadEvent::Kind::mouse_button, GLFW_MOUSE_BUTTON_LEFT, keyboard_mods, out);
            l = LeftPress::down;
        }
        if (!pressed[i]) {
            if (l == LeftPress::pending) {
                press(PadEvent::Kind::mouse_button, GLFW_MOUSE_BUTTON_LEFT, keyboard_mods, out);
                release(PadEvent::Kind::mouse_button, GLFW_MOUSE_BUTTON_LEFT, keyboard_mods, out);
            } else if (l == LeftPress::down) {
                release(PadEvent::Kind::mouse_button, GLFW_MOUSE_BUTTON_LEFT, keyboard_mods, out);
            }
            l = LeftPress::idle;
        }
    }

    // The triggers are the wheel while a pad's left or middle button is
    // held (A, R3): a handle a position, the zoom.
    bool wheel = false;
    for (std::size_t i = 0; i < pad_controls; ++i) {
        if (is_left(i) && left_[i] != LeftPress::idle) wheel = true;
        if (!is_trigger(i) && pressed[i] && bindings_[i].kind == PadTarget::Kind::mouse && bindings_[i].code == GLFW_MOUSE_BUTTON_MIDDLE) wheel = true;
    }

    // Every other control: its key or button held as long as it is.
    for (std::size_t i = 0; i < pad_controls; ++i) {
        if (is_left(i)) continue;
        const bool trigger = is_trigger(i);
        if (trigger && !pressed[i]) suppressed_[i] = false;
        const bool want = pressed[i] && !suppressed_[i] && !(trigger && wheel);
        if (trigger && wheel && pressed[i]) {
            // The wheel: what the trigger held is let go, nothing more of it till it is.
            if (!suppressed_[i]) {
                target_up(bindings_[i], keyboard_mods, out);
                suppressed_[i] = true;
                for (auto& l : left_)
                    if (l == LeftPress::pending) l = LeftPress::wheel;
                const auto w = i == index(PadControl::lt) ? 0 : 1;
                out.push_back({.kind = PadEvent::Kind::scroll, .y = w == 1 ? 1.0 : -1.0});
                wheel_next_[w] = now + wheel_first;
            } else {
                const auto w = i == index(PadControl::lt) ? 0 : 1;
                if (now >= wheel_next_[w]) {
                    out.push_back({.kind = PadEvent::Kind::scroll, .y = w == 1 ? 1.0 : -1.0});
                    wheel_next_[w] = now + wheel_wait(depth[i]);
                }
            }
            continue;
        }
        if (want && !held_[i]) target_down(bindings_[i], keyboard_mods, out);
        if (!want && held_[i]) target_up(bindings_[i], keyboard_mods, out);
    }
    for (std::size_t i = 0; i < pad_controls; ++i) {
        if (is_left(i)) continue;
        held_[i] = pressed[i] && !suppressed_[i] && !(is_trigger(i) && wheel);
    }

    // The left stick: the arrows (walk).
    const float lx = s.axes[GLFW_GAMEPAD_AXIS_LEFT_X], ly = s.axes[GLFW_GAMEPAD_AXIS_LEFT_Y];
    const std::array<float, 4> along = {-ly, ly, -lx, lx};
    constexpr int arrow_keys[4] = {GLFW_KEY_UP, GLFW_KEY_DOWN, GLFW_KEY_LEFT, GLFW_KEY_RIGHT};
    for (std::size_t k = 0; k < 4; ++k) {
        const bool on = along[k] >= (arrows_[k] ? arrow_off : arrow_on);
        if (on && !arrows_[k]) press(PadEvent::Kind::key, arrow_keys[k], keyboard_mods, out);
        if (!on && arrows_[k]) release(PadEvent::Kind::key, arrow_keys[k], keyboard_mods, out);
        arrows_[k] = on;
    }

    // The right stick: the mouse.
    if (m > 0.0 && dt > 0.0) {
        const double scale = std::max(height, 240.0) / 1080.0;
        const double speed = aim == PadAim::look ? pad_look_speed : aim == PadAim::drag ? pad_drag_speed * scale : pad_cursor_speed * scale;
        const double step = speed * m * m * dt / tilt;
        out.push_back({.kind = PadEvent::Kind::move, .x = sx * step, .y = sy * step});
    }
    return out;
}

bool Gamepad::holds_key(const int key) const { return keys_.contains(key); }

bool Gamepad::holds_mouse(const int button) const { return mouse_.contains(button); }

std::vector<std::uint8_t> Gamepad::virtual_keys() const {
    std::vector<std::uint8_t> out;
    const auto add = [&](const std::uint8_t vk) {
        if (vk != 0 && std::find(out.begin(), out.end(), vk) == out.end()) out.push_back(vk);
    };
    for (const auto& [code, _] : keys_) {
        add(windows_virtual_key(code));
        // The side's code and the plain one (VK_SHIFT, VK_CONTROL, VK_MENU).
        if (code == GLFW_KEY_LEFT_SHIFT || code == GLFW_KEY_RIGHT_SHIFT) add(0x10);
        if (code == GLFW_KEY_LEFT_CONTROL || code == GLFW_KEY_RIGHT_CONTROL) add(0x11);
        if (code == GLFW_KEY_LEFT_ALT || code == GLFW_KEY_RIGHT_ALT) add(0x12);
    }
    for (const auto& [code, _] : mouse_) add(windows_virtual_button(code));
    return out;
}

std::uint8_t windows_virtual_key(const int k) noexcept {
    if ((k >= GLFW_KEY_A && k <= GLFW_KEY_Z) || (k >= GLFW_KEY_0 && k <= GLFW_KEY_9)) return static_cast<std::uint8_t>(k);
    if (k >= GLFW_KEY_F1 && k <= GLFW_KEY_F12) return static_cast<std::uint8_t>(0x70 + (k - GLFW_KEY_F1));
    if (k >= GLFW_KEY_KP_0 && k <= GLFW_KEY_KP_9) return static_cast<std::uint8_t>(0x60 + (k - GLFW_KEY_KP_0));
    switch (k) {
    case GLFW_KEY_SPACE: return 0x20;
    case GLFW_KEY_SEMICOLON: return 0xBA;
    case GLFW_KEY_EQUAL: return 0xBB;
    case GLFW_KEY_COMMA: return 0xBC;
    case GLFW_KEY_MINUS: return 0xBD;
    case GLFW_KEY_PERIOD: return 0xBE;
    case GLFW_KEY_SLASH: return 0xBF;
    case GLFW_KEY_GRAVE_ACCENT: return 0xC0;
    case GLFW_KEY_LEFT_BRACKET: return 0xDB;
    case GLFW_KEY_BACKSLASH: return 0xDC;
    case GLFW_KEY_RIGHT_BRACKET: return 0xDD;
    case GLFW_KEY_APOSTROPHE: return 0xDE;
    case GLFW_KEY_ESCAPE: return 0x1B;
    case GLFW_KEY_ENTER: return 0x0D;
    case GLFW_KEY_KP_ENTER: return 0x0D;
    case GLFW_KEY_TAB: return 0x09;
    case GLFW_KEY_BACKSPACE: return 0x08;
    case GLFW_KEY_INSERT: return 0x2D;
    case GLFW_KEY_DELETE: return 0x2E;
    case GLFW_KEY_RIGHT: return 0x27;
    case GLFW_KEY_LEFT: return 0x25;
    case GLFW_KEY_DOWN: return 0x28;
    case GLFW_KEY_UP: return 0x26;
    case GLFW_KEY_PAGE_UP: return 0x21;
    case GLFW_KEY_PAGE_DOWN: return 0x22;
    case GLFW_KEY_HOME: return 0x24;
    case GLFW_KEY_END: return 0x23;
    case GLFW_KEY_CAPS_LOCK: return 0x14;
    case GLFW_KEY_PAUSE: return 0x13;
    case GLFW_KEY_KP_DECIMAL: return 0x6E;
    case GLFW_KEY_KP_DIVIDE: return 0x6F;
    case GLFW_KEY_KP_MULTIPLY: return 0x6A;
    case GLFW_KEY_KP_SUBTRACT: return 0x6D;
    case GLFW_KEY_KP_ADD: return 0x6B;
    case GLFW_KEY_LEFT_SHIFT: return 0xA0;
    case GLFW_KEY_RIGHT_SHIFT: return 0xA1;
    case GLFW_KEY_LEFT_CONTROL: return 0xA2;
    case GLFW_KEY_RIGHT_CONTROL: return 0xA3;
    case GLFW_KEY_LEFT_ALT: return 0xA4;
    case GLFW_KEY_RIGHT_ALT: return 0xA5;
    default: return 0;
    }
}

std::uint8_t windows_virtual_button(const int b) noexcept {
    switch (b) {
    case GLFW_MOUSE_BUTTON_LEFT: return 0x01;
    case GLFW_MOUSE_BUTTON_RIGHT: return 0x02;
    case GLFW_MOUSE_BUTTON_MIDDLE: return 0x04;
    case GLFW_MOUSE_BUTTON_4: return 0x05;
    case GLFW_MOUSE_BUTTON_5: return 0x06;
    default: return 0;
    }
}

} // namespace openrts::viewer

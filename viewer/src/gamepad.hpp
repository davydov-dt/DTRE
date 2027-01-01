// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// A gamepad as the keyboard and the mouse (openRTS's own, 2026-12-06): its
// buttons press keys the cabs' AssignKey and the game know, the right stick
// moves the mouse (the view in the mouse lock, else the cursor), A is the
// left button. So every cab works with it as with the keyboard and the
// mouse, a DLL's that reads the keys itself too (the host's GetAsyncKeyState
// sees the pad's, virtual_keys()). The default is the user's, on RTS's cab
// keys: RT / LT A / D (the controller), RB / LB ; / ' (the driver's brake
// valve), the D-pad's up / down [ / ] (the independent brake), left / right
// S / W (the reverser), Y M (the vigilance button), B Space (the horn), X X
// (the sand), A the left button (A held: the triggers are the wheel, a
// handle a position; the right stick drags), L3 the radio's key (the mouse's
// forward side button), R3 the wheel held (the zoom), View the mouse lock
// (Caps Lock), Menu Esc; the left stick the arrows (walk).
// viewer_state.ini's gamepad_<control> (gamepad_rt=A, gamepad_y=Ctrl+F5,
// gamepad_x=none) changes one; F1's help lists them as they are.
namespace openrts::viewer {

// GLFW's gamepad (glfwGetGamepadState): 15 buttons, 6 axes.
struct PadState {
    std::array<bool, 15> buttons{};
    std::array<float, 6> axes{}; // the sticks -1..1 (down positive), the triggers -1 (at rest) .. 1
};

// The pad's controls a binding names: GLFW's buttons in their order, then
// the triggers.
enum class PadControl : std::uint8_t { a, b, x, y, lb, rb, back, start, guide, l3, r3, up, right, down, left, lt, rt, count };
inline constexpr std::size_t pad_controls = static_cast<std::size_t>(PadControl::count);
// "a", "rt" ...: gamepad_<this> in viewer_state.ini.
[[nodiscard]] const char* pad_control_key(PadControl control) noexcept;
// "A", "RT", "D-pad up" ... as shown (English; tr() for the words).
[[nodiscard]] const char* pad_control_name(PadControl control) noexcept;

// What a control does: a key (GLFW's, with Shift / Ctrl / Alt held with
// it), a mouse button (GLFW's), or nothing.
struct PadTarget {
    enum class Kind : std::uint8_t { none, key, mouse } kind = Kind::none;
    int code = 0;
    int mods = 0; // GLFW_MOD_SHIFT | GLFW_MOD_CONTROL | GLFW_MOD_ALT
    bool operator==(const PadTarget&) const = default;
};
// "A", "Space", ";", "Num+", "F5", "Ctrl+F5", "Mouse1".."Mouse5", "none"
// (letters' case not minded).
[[nodiscard]] std::optional<PadTarget> parse_pad_target(std::string_view text);
[[nodiscard]] std::string pad_target_name(const PadTarget& target);

using PadBindings = std::array<PadTarget, pad_controls>;
[[nodiscard]] PadBindings default_pad_bindings();
// The default with viewer_state.ini's gamepad_<control> over it (a text
// that is no key: the default kept, said in the log).
[[nodiscard]] PadBindings remembered_pad_bindings();

struct PadEvent {
    enum class Kind : std::uint8_t { key, mouse_button, move, scroll } kind = Kind::key;
    int code = 0; // GLFW's key or mouse button
    bool down = false;
    int mods = 0;
    double x = 0.0, y = 0.0; // move: pixels; scroll: steps (y, up positive)
};

// How the right stick moves the mouse at full tilt (pixels a second): in
// the mouse lock the view (with the mouse's sensitivity, camera.cpp's
// 0.008 rad a pixel: some 145 degrees a second), else the cursor (a
// 1080-pixel window's height; scaled with it), a control in hand between.
inline constexpr double pad_look_speed = 320.0;
inline constexpr double pad_cursor_speed = 1100.0;
inline constexpr double pad_drag_speed = 500.0;
enum class PadAim : std::uint8_t { look, cursor, drag };

class Gamepad {
public:
    explicit Gamepad(const PadBindings& bindings = default_pad_bindings());

    // One frame: the pad's state (none: no pad, or the game's window not in
    // front: whatever it held is let go), the time (s), what the right
    // stick aims, the window's height (px), the keyboard's own modifiers
    // (GLFW_MOD_*, given with the pad's keys). The events in their order.
    [[nodiscard]] std::vector<PadEvent> update(const std::optional<PadState>& state, double now, PadAim aim, double height, int keyboard_mods);
    void set_bindings(const PadBindings& bindings);
    [[nodiscard]] const PadBindings& bindings() const noexcept { return bindings_; }

    [[nodiscard]] bool holds_key(int key) const;
    [[nodiscard]] bool holds_mouse(int button) const;
    // The Windows virtual-key codes the pad holds (keys, VK_SHIFT and the
    // like with their sides, mouse buttons): the DLLs' GetAsyncKeyState.
    [[nodiscard]] std::vector<std::uint8_t> virtual_keys() const;

private:
    // A control on the left button: A pressed waits to know what it is (a
    // tap: a click; held, or the stick moved: the button down, a drag; the
    // triggers: the wheel alone, no click: a handle a position without the
    // click's step).
    enum class LeftPress : std::uint8_t { idle, pending, down, wheel };

    void press(PadEvent::Kind kind, int code, int mods, std::vector<PadEvent>& out);
    void release(PadEvent::Kind kind, int code, int mods, std::vector<PadEvent>& out);
    void target_down(const PadTarget& target, int keyboard_mods, std::vector<PadEvent>& out);
    void target_up(const PadTarget& target, int keyboard_mods, std::vector<PadEvent>& out);
    void let_all_go(std::vector<PadEvent>& out);

    PadBindings bindings_;
    std::array<bool, pad_controls> held_{};     // as the thresholds read it, the last frame
    std::array<bool, pad_controls> suppressed_{}; // a trigger that was the wheel: nothing till let go
    std::array<LeftPress, pad_controls> left_{};
    std::array<double, pad_controls> left_at_{};
    std::array<double, 2> wheel_next_{};        // lt, rt: the wheel's next step (s)
    std::array<bool, 4> arrows_{};              // the left stick: up, down, left, right
    std::map<int, int> keys_, mouse_;           // held, by how many holders
    double last_ = -1.0;
};

// GLFW's key or mouse button as Windows' virtual-key code (0: none).
[[nodiscard]] std::uint8_t windows_virtual_key(int glfw_key) noexcept;
[[nodiscard]] std::uint8_t windows_virtual_button(int glfw_button) noexcept;

} // namespace openrts::viewer

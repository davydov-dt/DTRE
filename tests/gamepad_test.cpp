// The gamepad as the keyboard and the mouse (viewer/src/gamepad): the
// user's default on RTS's cab keys; A a tap a click, held the button down,
// with the triggers the wheel alone (no click), with the right stick a
// drag; a binding with Ctrl; the keys the DLLs see; the targets' names.
#include <algorithm>
#include <cmath>
#include <iostream>
#include <string>
#include <vector>

#include <GLFW/glfw3.h>

#include "../viewer/src/gamepad.hpp"

namespace {

using namespace openrts::viewer;

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        ++failures;
        std::cerr << "FAILED: " << what << '\n';
    }
}

PadState rest() {
    PadState s;
    s.axes[GLFW_GAMEPAD_AXIS_LEFT_TRIGGER] = -1.0f;
    s.axes[GLFW_GAMEPAD_AXIS_RIGHT_TRIGGER] = -1.0f;
    return s;
}

int count(const std::vector<PadEvent>& events, const PadEvent::Kind kind, const int code, const bool down) {
    return static_cast<int>(std::count_if(events.begin(), events.end(), [&](const PadEvent& e) {
        return e.kind == kind && e.code == code && e.down == down;
    }));
}

int keys_down(const std::vector<PadEvent>& events, const int key) { return count(events, PadEvent::Kind::key, key, true); }
int keys_up(const std::vector<PadEvent>& events, const int key) { return count(events, PadEvent::Kind::key, key, false); }
int left_down(const std::vector<PadEvent>& events) { return count(events, PadEvent::Kind::mouse_button, GLFW_MOUSE_BUTTON_LEFT, true); }
int left_up(const std::vector<PadEvent>& events) { return count(events, PadEvent::Kind::mouse_button, GLFW_MOUSE_BUTTON_LEFT, false); }

double scrolled(const std::vector<PadEvent>& events) {
    double y = 0.0;
    for (const auto& e : events)
        if (e.kind == PadEvent::Kind::scroll) y += e.y;
    return y;
}

} // namespace

int main() {
    const auto look = PadAim::look;
    {
        // The triggers and the D-pad: RTS's cab keys, held as long as they are.
        Gamepad pad;
        double t = 0.0;
        (void)pad.update(rest(), t, look, 1080.0, 0);
        auto s = rest();
        s.axes[GLFW_GAMEPAD_AXIS_RIGHT_TRIGGER] = 1.0f;
        s.buttons[GLFW_GAMEPAD_BUTTON_DPAD_UP] = true;
        auto e = pad.update(s, t += 0.016, look, 1080.0, 0);
        check(keys_down(e, GLFW_KEY_A) == 1 && keys_down(e, GLFW_KEY_LEFT_BRACKET) == 1, "RT is A, the D-pad's up [");
        check(pad.holds_key(GLFW_KEY_A), "A held");
        const auto vk = pad.virtual_keys();
        check(std::find(vk.begin(), vk.end(), 0x41) != vk.end() && std::find(vk.begin(), vk.end(), 0xDB) != vk.end(),
              "the DLLs see A and [ (VK_OEM_4) down");
        e = pad.update(s, t += 0.016, look, 1080.0, 0);
        check(e.empty(), "held: no new events (the game repeats the cab's keys itself)");
        s.axes[GLFW_GAMEPAD_AXIS_RIGHT_TRIGGER] = -0.6f; // a fifth of its travel: let go below a quarter
        e = pad.update(s, t += 0.016, look, 1080.0, 0);
        check(keys_up(e, GLFW_KEY_A) == 1 && !pad.holds_key(GLFW_KEY_A), "RT let go: A up");
        e = pad.update(std::nullopt, t += 0.016, look, 1080.0, 0);
        check(keys_up(e, GLFW_KEY_LEFT_BRACKET) == 1 && pad.virtual_keys().empty(), "the pad gone (or the window behind): all let go");
    }
    {
        // A tapped: a click on the release; held: the button down after 0.3 s.
        Gamepad pad;
        double t = 0.0;
        auto s = rest();
        s.buttons[GLFW_GAMEPAD_BUTTON_A] = true;
        auto e = pad.update(s, t, look, 1080.0, 0);
        check(left_down(e) == 0, "A pressed: nothing yet");
        e = pad.update(rest(), t += 0.1, look, 1080.0, 0);
        check(left_down(e) == 1 && left_up(e) == 1, "A tapped: a click");
        (void)pad.update(s, t += 0.1, look, 1080.0, 0);
        e = pad.update(s, t += 0.35, look, 1080.0, 0);
        check(left_down(e) == 1 && pad.holds_mouse(GLFW_MOUSE_BUTTON_LEFT), "A held: the left button down");
        const auto vk = pad.virtual_keys();
        check(std::find(vk.begin(), vk.end(), 0x01) != vk.end(), "the DLLs see VK_LBUTTON down");
        e = pad.update(rest(), t += 0.1, look, 1080.0, 0);
        check(left_up(e) == 1 && left_down(e) == 0, "A let go: the button up");
    }
    {
        // A and RT: the wheel, no click, no A key; the trigger's next steps.
        Gamepad pad;
        double t = 0.0;
        auto s = rest();
        s.buttons[GLFW_GAMEPAD_BUTTON_A] = true;
        (void)pad.update(s, t, look, 1080.0, 0);
        s.axes[GLFW_GAMEPAD_AXIS_RIGHT_TRIGGER] = 1.0f;
        auto e = pad.update(s, t += 0.05, look, 1080.0, 0);
        check(scrolled(e) == 1.0 && keys_down(e, GLFW_KEY_A) == 0 && left_down(e) == 0, "A + RT: the wheel up a step");
        e = pad.update(s, t += 0.2, look, 1080.0, 0);
        check(scrolled(e) == 0.0, "not again before 0.45 s");
        e = pad.update(s, t += 0.3, look, 1080.0, 0);
        check(scrolled(e) == 1.0, "held: again");
        s.axes[GLFW_GAMEPAD_AXIS_RIGHT_TRIGGER] = -1.0f;
        s.axes[GLFW_GAMEPAD_AXIS_LEFT_TRIGGER] = 1.0f;
        e = pad.update(s, t += 0.05, look, 1080.0, 0);
        check(scrolled(e) == -1.0 && keys_down(e, GLFW_KEY_D) == 0, "A + LT: the wheel down");
        auto up = rest();
        up.axes[GLFW_GAMEPAD_AXIS_LEFT_TRIGGER] = 1.0f;
        e = pad.update(up, t += 0.05, look, 1080.0, 0);
        check(left_down(e) == 0 && left_up(e) == 0 && keys_down(e, GLFW_KEY_D) == 0, "A let go after the wheel: no click, LT still the wheel's");
        e = pad.update(rest(), t += 0.05, look, 1080.0, 0);
        up.axes[GLFW_GAMEPAD_AXIS_LEFT_TRIGGER] = 1.0f;
        e = pad.update(up, t += 0.05, look, 1080.0, 0);
        check(keys_down(e, GLFW_KEY_D) == 1, "LT pressed again: D");
    }
    {
        // A and the right stick: the button down, then the move (a drag).
        Gamepad pad;
        double t = 0.0;
        auto s = rest();
        s.buttons[GLFW_GAMEPAD_BUTTON_A] = true;
        (void)pad.update(s, t, PadAim::drag, 1080.0, 0);
        s.axes[GLFW_GAMEPAD_AXIS_RIGHT_X] = 1.0f;
        const auto e = pad.update(s, t += 0.1, PadAim::drag, 1080.0, 0);
        const auto down_at = std::find_if(e.begin(), e.end(), [](const PadEvent& x) { return x.kind == PadEvent::Kind::mouse_button && x.down; });
        const auto move_at = std::find_if(e.begin(), e.end(), [](const PadEvent& x) { return x.kind == PadEvent::Kind::move; });
        check(down_at != e.end() && move_at != e.end() && down_at < move_at, "A + the stick: the button down before the move");
        check(move_at != e.end() && std::abs(move_at->x - pad_drag_speed * 0.1) < 1e-6 && move_at->y == 0.0, "full tilt: the drag's speed");
    }
    {
        // The right stick in the lock turns the view; the dead zone; the left stick walks.
        Gamepad pad;
        double t = 0.0;
        (void)pad.update(rest(), t, look, 1080.0, 0);
        auto s = rest();
        s.axes[GLFW_GAMEPAD_AXIS_RIGHT_Y] = 0.1f;
        auto e = pad.update(s, t += 0.1, look, 1080.0, 0);
        check(e.empty(), "within the dead zone: still");
        s.axes[GLFW_GAMEPAD_AXIS_RIGHT_Y] = -1.0f;
        s.axes[GLFW_GAMEPAD_AXIS_LEFT_Y] = -0.9f;
        e = pad.update(s, t += 0.1, look, 1080.0, 0);
        const auto move = std::find_if(e.begin(), e.end(), [](const PadEvent& x) { return x.kind == PadEvent::Kind::move; });
        check(move != e.end() && std::abs(move->y + pad_look_speed * 0.1) < 1e-6, "the stick up: the view up at the look's speed");
        check(keys_down(e, GLFW_KEY_UP) == 1, "the left stick forward: the up arrow");
    }
    {
        // A binding of the player's: Ctrl+F5 on Y; the mouse on X; none.
        auto bindings = default_pad_bindings();
        bindings[static_cast<std::size_t>(PadControl::y)] = *parse_pad_target("ctrl+f5");
        bindings[static_cast<std::size_t>(PadControl::x)] = PadTarget{};
        Gamepad pad(bindings);
        double t = 0.0;
        auto s = rest();
        s.buttons[GLFW_GAMEPAD_BUTTON_Y] = true;
        s.buttons[GLFW_GAMEPAD_BUTTON_X] = true;
        auto e = pad.update(s, t, look, 1080.0, 0);
        check(e.size() == 2 && e[0].code == GLFW_KEY_LEFT_CONTROL && e[1].code == GLFW_KEY_F5 && (e[1].mods & GLFW_MOD_CONTROL) != 0,
              "Ctrl+F5: Ctrl down, then F5 with it; X none: nothing");
        const auto vk = pad.virtual_keys();
        check(std::find(vk.begin(), vk.end(), 0x11) != vk.end() && std::find(vk.begin(), vk.end(), 0xA2) != vk.end()
                  && std::find(vk.begin(), vk.end(), 0x74) != vk.end(),
              "the DLLs see VK_CONTROL, VK_LCONTROL and F5");
        e = pad.update(rest(), t += 0.1, look, 1080.0, 0);
        check(e.size() == 2 && e[0].code == GLFW_KEY_F5 && !e[0].down && e[1].code == GLFW_KEY_LEFT_CONTROL && !e[1].down, "let go: F5, then Ctrl");
    }
    {
        // The targets' names both ways.
        for (const char* text : {"A", "Space", ";", "'", "[", "Num+", "F12", "Ctrl+F5", "Shift+Alt+X", "Mouse1", "Mouse5", "Esc", "CapsLock", "none"}) {
            const auto target = parse_pad_target(text);
            check(target.has_value(), std::string("parses: ") + text);
            if (target) check(parse_pad_target(pad_target_name(*target)) == target, std::string("its name parses back: ") + text);
        }
        check(parse_pad_target("m") == parse_pad_target("M") && parse_pad_target("mouse1")->kind == PadTarget::Kind::mouse, "case not minded");
        check(!parse_pad_target("Shift+Mouse1") && !parse_pad_target("F13") && !parse_pad_target("whistle") && !parse_pad_target(""),
              "not keys");
        check(default_pad_bindings()[static_cast<std::size_t>(PadControl::rb)] == parse_pad_target(";"), "the default: RB is ;");
    }

    if (failures == 0) std::cout << "gamepad: all checks passed\n";
    return failures == 0 ? 0 : 1;
}

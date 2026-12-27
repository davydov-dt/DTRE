// The player's own control desk (viewer/src/desk_controls.cpp): an axis
// divided into a handle's positions, its trembling, buttons for positions,
// the cab's handles kept where the real ones stand, a desk unplugged on the
// move, the assignments' file, two boards of one make. The desk and the cab
// are made up here.
#include <cmath>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <openrts/formats/cab_description.hpp>
#include <openrts/simulation/cab_brakes.hpp>

#include "../viewer/src/cab_hands.hpp"
#include "../viewer/src/desk_controls.hpp"
#include "../viewer/src/desk_devices.hpp"
#include "../viewer/src/ui_text.hpp"

using namespace openrts;
using namespace openrts::viewer;

namespace {

int failures = 0;

void check(const bool ok, const std::string& what) {
    if (ok) return;
    std::cerr << "FAIL: " << what << '\n';
    ++failures;
}

bool near(const float a, const float b, const float by = 0.001f) { return std::abs(a - b) <= by; }

std::vector<CabPosition> positions(const std::vector<std::string>& keys) {
    std::vector<CabPosition> out;
    for (std::size_t i = 0; i < keys.size(); ++i) out.push_back({.key = keys[i], .label = keys[i], .state = static_cast<std::uint32_t>(i)});
    return out;
}

const std::vector<std::string> valve_395{"I", "II", "III", "IV", "Va", "V", "VI"};

// A cab: the controller, the reverser with its key, the 395, the 254 (may
// stand between its steps), the horn's button, a light's switch. It answers
// a position a step later, as a DLL does.
class FakeCab final : public CabHands {
public:
    std::vector<CabControlState> now;
    std::vector<std::string> log;
    std::map<std::size_t, bool> held;
    bool reverser_locks = false; // only with the controller at 0
    int refusals = 0;

    explicit FakeCab(const std::vector<std::string>& valve = valve_395, std::string file = "folder/cab.sd") {
        std::vector<CabControl> all;
        std::vector<std::string> notches;
        for (int n = 0; n <= 8; ++n) notches.push_back(std::to_string(n));
        all.push_back({.id = 0, .name = "MAIN", .label = "Controller", .role = CabRole::throttle, .positions = positions(notches)});
        all.push_back({.id = 1, .name = "REV", .label = "Reverser", .role = CabRole::reverser, .positions = positions({"back", "0", "forward"}), .neutral = 1, .key = true});
        all.push_back({.id = 2, .name = "KM", .label = "Valve", .role = CabRole::train_brake, .positions = positions(valve), .neutral = 1});
        all.push_back({.id = 3, .name = "KVT", .label = "254", .role = CabRole::independent_brake,
                       .positions = positions({"release", "running", "1", "2", "3", "4"}), .neutral = 1, .smooth = true});
        all.push_back({.id = 4, .name = "HORN", .label = "Horn", .role = CabRole::horn, .positions = positions({"0", "1"}), .rest = 0});
        all.push_back({.id = 5, .name = "LIGHT", .label = "Headlight", .positions = positions({"0", "1"})});
        for (const auto& c : all) now.push_back({.at = c.neutral, .asked = c.neutral, .exact = static_cast<float>(c.neutral), .known = true});
        cab_ = std::move(file);
        take(std::move(all), nullptr);
    }
    CabControlState state(const std::size_t control) const override { return now[control]; }
    bool step(const std::size_t control, const int position) override {
        if (control == 1 && reverser_locks && now[0].asked != 0) {
            ++refusals;
            return false;
        }
        const int from = now[control].asked;
        if (from >= 0 && position >= 0 && std::abs(position - from) != 1) check(false, "a step of more than one position");
        waiting_[control] = position;
        log.push_back(controls_[control].name + ">" + std::to_string(position));
        return true;
    }
    bool slide(const std::size_t control, const float exact) override {
        now[control].exact = exact;
        now[control].at = now[control].asked = static_cast<int>(exact);
        return true;
    }
    void let_go(const std::size_t control) override {
        waiting_[control] = controls_[control].rest;
        log.push_back(controls_[control].name + " let go");
    }
    void hold(const std::size_t control, const bool on) override { held[control] = on; }
    int sends_on = -1; // the controller asked for this position goes back to 0, as the ЧС's do
    // The mouse: at once.
    void by_hand(const std::size_t control, const int position) {
        now[control].at = now[control].asked = position;
        now[control].exact = static_cast<float>(position);
        ++now[control].touched;
    }
    void by_itself(const std::size_t control, const int position) {
        now[control].at = now[control].asked = position;
        now[control].exact = static_cast<float>(position);
    }
    void answer() {
        for (const auto& [control, position] : waiting_) {
            const int to = control == 0 && position == sends_on ? 0 : position;
            now[control].at = now[control].asked = to;
            now[control].exact = static_cast<float>(to);
        }
        waiting_.clear();
    }

private:
    std::map<std::size_t, int> waiting_;
};

DeskDevice board(const std::uint32_t session = 1) {
    DeskDevice d{.id = "f0f0:0001", .name = "Board", .session = session};
    d.axes = {{.name = "X"}, {.name = "Y"}, {.name = "Z"}};
    for (int i = 1; i <= 24; ++i) d.buttons.push_back({.name = std::to_string(i), .down = false});
    return d;
}

DeskBinding axis(const std::string& role, const std::string& name) { return {.control = role, .device = "f0f0:0001", .axis = name}; }
DeskBinding button(const std::string& role, const std::string& name, const DeskBinding::Does does, const std::string& position = {}) {
    return {.control = role, .device = "f0f0:0001", .button = name, .does = does, .position = position};
}

// The desk, the cab and the time.
struct Bench {
    FakeCab cab;
    DeskControls desk;
    DeskDevice device = board();
    bool plugged = true;
    double speed = 0.0;
    bool helping = false;
    std::vector<std::string> notes;

    void assign(std::vector<DeskBinding> bindings) {
        desk.edit() = std::move(bindings);
        desk.changed();
    }
    void run(const double seconds) {
        for (double t = 0.0; t < seconds; t += 0.02) {
            desk.devices(plugged ? std::vector<DeskDevice>{device} : std::vector<DeskDevice>{});
            desk.update(&cab, {.dt = 0.02, .speed = speed, .helping = helping});
            if (++frame_ % 3 == 0) cab.answer(); // a DLL's step each 50 ms or so
            for (auto& n : desk.take_notes()) notes.push_back(std::move(n));
        }
    }
    void press(const std::size_t button, const bool down) {
        auto& b = device.buttons[button - 1];
        if (down && b.down == false) ++b.presses;
        b.down = down;
    }

private:
    int frame_ = 0;
};

void layouts() {
    const auto seven = positions(valve_395);
    auto l = even_layout(seven, 0.1f, 0.7f);
    check(near(l.points[0], 0.1f) && near(l.points[6], 0.7f) && near(l.borders[0], 0.15f), "an even division");
    check(layout_position(l, 0.0f, -1) == 0 && layout_position(l, 1.0f, -1) == 6, "past the travel's ends: the end positions");
    check(layout_position(l, 0.31f, -1) == 2, "a value near III");
    // The margin: 0.02 x 0.2 of a gap of 0.1, or 0.015.
    check(layout_position(l, 0.152f, 0) == 0 && layout_position(l, 0.17f, 0) == 1, "left past the border by a margin only");
    check(layout_position(l, 0.148f, 1) == 1 && layout_position(l, 0.13f, 1) == 0, "and the same way back");
    check(layout_position(l, 0.6f, 0) == 5, "a far move at once");
    // A potentiometer trembling at a border does not click.
    int p = 0, changes = 0;
    for (int i = 0; i < 1000; ++i) {
        const int next = layout_position(l, 0.15f + 0.012f * std::sin(static_cast<float>(i) * 1.7f), p);
        changes += next != p;
        p = next;
    }
    check(changes <= 1, "trembling at a border: " + std::to_string(changes) + " changes");
    // Turned round: the first position at the far end.
    const auto r = even_layout(seven, 0.9f, 0.1f);
    check(layout_position(r, 0.95f, -1) == 0 && layout_position(r, 0.0f, -1) == 6, "the other way round");
    // A point set by hand moves its two borders alone.
    set_layout_point(l, 1, 0.24f);
    check(near(l.borders[0], 0.17f) && near(l.borders[1], 0.27f) && near(l.borders[2], 0.35f), "a point by hand");
    // Unequal detents, a point put past its neighbour: the order follows.
    set_layout_point(l, 1, 0.35f);
    check(layout_order(l)[1] == 2 && layout_position(l, 0.35f, -1) == 1, "the points in another order");
    // Between the positions.
    const auto s = even_layout(positions({"release", "running", "1", "2", "3", "4"}), 0.0f, 1.0f);
    check(near(layout_exact(s, 0.5f), 2.5f) && near(layout_exact(s, -1.0f), 0.0f) && near(layout_exact(s, 2.0f), 5.0f), "between the positions");
    const auto back = even_layout(positions({"0", "1", "2"}), 1.0f, 0.0f);
    check(near(layout_exact(back, 0.75f), 0.5f), "between them the other way round");
}

void unnamed() {
    // Positions the cab does not name are not on the handle; others can be taken off it.
    auto p = positions({"-", "-1", "0", "a", "b", "+1", "+"});
    p[3].named = p[4].named = false;
    auto l = even_layout(p, 0.0f, 1.0f);
    check(layout_order(l) == std::vector<std::size_t>{0, 1, 2, 5, 6} && near(l.points[5], 0.75f), "five places for seven positions");
    check(layout_position(l, 0.6f, -1) == 2 && layout_position(l, 0.7f, -1) == 5, "from 0 straight to +1");
    set_layout_used(l, 1, false);
    check(layout_order(l).size() == 4 && near(l.borders[0], 0.25f), "one taken off");
    set_layout_used(l, 1, true);
    check(near(l.points[1], 0.25f), "and put back between its neighbours");
    set_layout_used(l, 3, true);
    check(near(l.points[3], 0.625f) && l.borders.size() == 5, "one the cab does not name put on");
}

void like_layouts() {
    // Marked out on a cab with Va; one without takes its places.
    FakeCab with, without({"I", "II", "III", "IV", "V", "VI"});
    auto b = axis("train_brake", "X");
    auto l = even_layout(with.controls()[2].positions, 0.0f, 1.0f);
    const float places[] = {0.05f, 0.2f, 0.4f, 0.5f, 0.6f, 0.75f, 0.95f};
    for (std::size_t i = 0; i < 7; ++i) set_layout_point(l, i, places[i]);
    b.layouts.push_back(l);
    check(binding_layout(b, with.controls()[2]) == l, "the same positions: as kept");
    const auto other = binding_layout(b, without.controls()[2]);
    check(near(other.points[3], 0.5f) && near(other.points[4], 0.75f) && near(other.points[5], 0.95f), "without Va: the others where they were");
    // And back: a position it does not know between its neighbours.
    auto c = axis("train_brake", "X");
    c.layouts.push_back(other);
    const auto again = binding_layout(c, with.controls()[2]);
    check(near(again.points[4], 0.625f) && near(again.points[6], 0.95f), "Va not known: halfway from IV to V");
    // A controller of another count: evenly over the travel.
    auto t = axis("throttle", "X");
    t.low = 0.2f;
    t.high = 0.8f;
    t.layouts.push_back(even_layout(positions({"0", "1", "2"}), t.low, t.high));
    check(near(binding_layout(t, with.controls()[0]).points[8], 0.8f), "a controller with other positions: even");
}

void controllers() {
    // A diesel's 0..15 marked out, on others.
    std::vector<std::string> up, both, short_ones, many;
    for (int i = 0; i <= 15; ++i) up.push_back(std::to_string(i));
    for (int i = 6; i >= 1; --i) both.push_back("braking " + std::to_string(i));
    both.insert(both.end(), up.begin(), up.end());
    for (int i = 0; i <= 8; ++i) short_ones.push_back(std::to_string(i));
    for (int i = 0; i <= 37; ++i) many.push_back(std::to_string(i));
    const auto control = [](const std::vector<std::string>& names, const int neutral) {
        CabControl c;
        c.role = CabRole::throttle;
        c.positions = positions(names);
        c.neutral = neutral;
        return c;
    };
    DeskBinding b;
    auto l = even_layout(positions(up), 0.0f, 1.0f);
    set_layout_point(l, 1, 0.1f);
    b.layouts = {l};
    auto on = binding_layout(b, control(both, 6));
    check(layout_order(on).size() == 16 && layout_position(on, 0.0f, -1) == 6 && near(on.points[7], 0.1f), "its 0 is 0, no electric braking");
    on = binding_layout(b, control(short_ones, 0));
    check(near(on.points[8], l.points[8]) && layout_position(on, 1.0f, -1) == 8, "0..8: the same places, the top beyond them");
    on = binding_layout(b, control(many, 0));
    check(layout_order(on).size() == 38 && near(on.points[37], 1.0f) && near(on.points[0], 0.0f), "0..37 over the whole travel");
    b.layouts = {even_layout(positions(both), 0.0f, 1.0f)};
    on = binding_layout(b, control(up, 0));
    check(near(on.points[0], b.layouts[0].points[6]) && near(on.points[15], 1.0f), "a handle with braking on one without");
    on = binding_layout(b, control({"-", "-1", "0", "+1", "+"}, 2));
    check(near(on.points[2], 0.5f), "nothing of the like: evenly");
    b.layouts.clear();
    on = binding_layout(b, control(both, 6));
    check(layout_order(on).size() == 22, "nothing kept: evenly");
}

void follows() {
    Bench b;
    b.assign({axis("train_brake", "X"), axis("throttle", "Y")});
    b.run(1.0);
    check(b.cab.log.empty(), "a device that has not said where it is moves nothing");
    // Standing: sat down in the cab, the handles take the desk's places.
    b.device.axes[0].value = 0.5f; // IV
    b.device.axes[1].value = 0.0f;
    b.run(1.0);
    check(b.cab.now[2].asked == 3 && b.cab.now[0].asked == 0, "standing: the valve where the real handle is");
    check(b.cab.log.size() == 2 && b.cab.log[0] == "KM>2" && b.cab.log[1] == "KM>3", "a position at a time");
    check(b.desk.status(2).state == DeskControls::State::follows, "it follows");
    check(b.cab.now[3].asked == 1 && b.cab.now[5].asked == 0, "what the desk does not work is left alone");
    // On the move as well: the real handle leads.
    b.speed = 20.0;
    b.device.axes[0].value = 1.0f;
    b.run(1.0);
    check(b.cab.now[2].asked == 6, "to VI on the move, by the real handle");
    b.device.axes[0].value = 1.0f / 6.0f;
    b.run(1.0);
    check(b.cab.now[2].asked == 1, "and back to II");
    // The mouse moved it: back where the real one stands.
    b.cab.by_hand(2, 4);
    b.run(0.3);
    check(b.cab.now[2].asked == 4, "not at once");
    b.run(1.0);
    check(b.cab.now[2].asked == 1, "back after the mouse");
    // The cab moved it: it knows better.
    b.cab.by_itself(0, 2);
    b.device.axes[1].value = 0.0f;
    b.run(1.5);
    check(b.cab.now[0].asked == 2 && b.desk.status(0).state == DeskControls::State::taken, "moved by the cab itself: left");
    b.device.axes[1].value = 0.5f;
    b.run(1.0);
    check(b.cab.now[0].asked == 4, "till the real one moves");
}

void pickup() {
    // Plugged in on the move with its valve in VI: no emergency braking.
    Bench b;
    b.speed = 25.0;
    b.assign({axis("train_brake", "X"), axis("throttle", "Y")});
    b.device.axes[0].value = 1.0f;
    b.device.axes[1].value = 0.0f;
    b.run(1.0);
    check(b.cab.now[2].asked == 1 && b.desk.status(2).state == DeskControls::State::waits, "on the move: it waits in II");
    check(b.notes.size() == 1, "said once: " + std::to_string(b.notes.size()));
    check(b.desk.status(0).state == DeskControls::State::follows, "a handle that stands right works at once");
    b.device.axes[0].value = 0.5f;
    b.run(0.5);
    check(b.cab.now[2].asked == 1, "still past II: waits");
    b.device.axes[0].value = 1.0f / 6.0f;
    b.run(0.5);
    check(b.desk.status(2).state == DeskControls::State::follows, "through II: taken");
    b.device.axes[0].value = 0.5f;
    b.run(0.5);
    check(b.cab.now[2].asked == 3, "and works from there");
    // Unplugged on the move: all stays; the horn lets go.
    b.assign({axis("train_brake", "X"), axis("throttle", "Y"), button("horn", "9", DeskBinding::Does::at, "1")});
    b.press(9, true);
    b.run(0.5);
    check(b.cab.now[4].asked == 1, "the horn blows");
    b.plugged = false;
    b.run(1.0);
    check(b.cab.now[4].asked == 0, "unplugged: the horn is let go");
    check(b.cab.now[2].asked == 3 && b.cab.now[0].asked == 0, "unplugged: the handles stay");
    check(b.desk.status(2).state == DeskControls::State::away, "it is away");
    check(!b.cab.held[2], "its springs are the cab's again");
    // Back in with the valve moved meanwhile, further on: safe, waits still
    // (nobody moved it now); moved to more braking: taken.
    b.device = board(2);
    b.device.axes[0].value = 4.0f / 6.0f;
    b.device.axes[1].value = 1.0f;
    b.plugged = true;
    b.run(1.0);
    check(b.cab.now[2].asked == 3 && b.cab.now[0].asked == 0, "back on the move: both wait");
    b.device.axes[0].value = 5.0f / 6.0f;
    b.device.axes[1].value = 0.75f;
    b.run(1.0);
    check(b.cab.now[2].asked == 5, "more braking by hand: taken at once");
    check(b.cab.now[0].asked == 0 && b.desk.status(0).state == DeskControls::State::waits, "the controller at 6 of 8 is still no traction");
    b.speed = 0.0;
    b.run(1.0);
    check(b.cab.now[0].asked == 6, "the train stands: taken");
}

void position_buttons() {
    // A button for each position, down while the handle is there.
    Bench b;
    std::vector<DeskBinding> all;
    for (std::size_t p = 0; p < valve_395.size(); ++p) all.push_back(button("train_brake", std::to_string(p + 1), DeskBinding::Does::at, valve_395[p]));
    all.push_back(button("reverser", "10", DeskBinding::Does::at, "forward"));
    all.push_back(button("reverser", "11", DeskBinding::Does::at, "0"));
    all.push_back(button("reverser", "12", DeskBinding::Does::at, std::string(key_out_name)));
    b.assign(all);
    b.press(3, true);
    b.run(1.0);
    check(b.cab.now[2].asked == 2, "III by its button");
    b.press(3, false);
    b.run(1.0);
    check(b.cab.now[2].asked == 2, "between two positions: it stays");
    b.press(5, true);
    b.press(6, true);
    b.run(1.0);
    const int first = b.cab.now[2].asked;
    b.press(5, false);
    b.run(1.0);
    check((first == 4 || first == 5) && b.cab.now[2].asked == 5, "two at once at the detent: the one that stays down");
    // The reverser's key.
    b.cab.by_itself(1, key_out);
    b.press(11, true);
    b.run(1.0);
    check(b.cab.now[1].asked == key_out, "the real reverser at 0, the key out: as it is");
    b.press(11, false);
    b.press(10, true);
    b.run(1.0);
    check(b.cab.now[1].asked == 2, "forward: the key in, then forward");
    b.press(10, false);
    b.press(12, true);
    b.run(1.0);
    check(b.cab.now[1].asked == key_out, "the key out by its button");
    // Plugged in on the move between two positions: the first one it shows waits.
    Bench m;
    m.speed = 20.0;
    m.assign(std::vector<DeskBinding>(all.begin(), all.begin() + 7));
    m.run(1.0);
    m.press(7, true);
    m.run(1.0);
    check(m.cab.now[2].asked == 1, "on the move VI by a lever's button: waits");
    m.press(7, false);
    m.press(2, true);
    m.run(0.5);
    m.press(2, false);
    m.press(6, true);
    m.run(1.0);
    check(m.cab.now[2].asked == 5, "through II, then V");
}

void buttons() {
    Bench b;
    b.speed = 15.0;
    b.assign({button("horn", "1", DeskBinding::Does::at, "1"), button("throttle", "2", DeskBinding::Does::up), button("throttle", "3", DeskBinding::Does::down),
              {.control = "LIGHT", .label = "Headlight", .role = false, .device = "f0f0:0001", .button = "4", .does = DeskBinding::Does::flip},
              button("epk", "5", DeskBinding::Does::flip)});
    b.run(0.2);
    // A press shorter than a frame still blows.
    ++b.device.buttons[0].presses;
    b.run(0.1);
    check(b.cab.now[4].asked == 1 || !b.cab.log.empty(), "a press shorter than a frame");
    b.run(1.0);
    check(b.cab.now[4].asked == 0, "and is let go");
    // An encoder's three clicks in one frame.
    b.device.buttons[1].presses += 3;
    b.run(1.0);
    check(b.cab.now[0].asked == 3, "three clicks of an encoder: three positions");
    b.device.buttons[2].presses += 5;
    b.run(1.0);
    check(b.cab.now[0].asked == 0, "down, and no further than the end");
    b.press(4, true);
    b.run(0.5);
    b.press(4, false);
    b.run(0.5);
    check(b.cab.now[5].asked == 1, "each press turns it over: on");
    b.press(4, true);
    b.run(0.5);
    check(b.cab.now[5].asked == 0, "and off");
    // A real switch: on while it is closed; standing it is set at once.
    Bench s;
    s.assign({{.control = "LIGHT", .label = "Headlight", .role = false, .device = "f0f0:0001", .button = "4", .does = DeskBinding::Does::on_off}});
    s.device.buttons[3].down = true;
    s.run(1.0);
    check(s.cab.now[5].asked == 1, "a switch found on: on");
    s.press(4, false);
    s.run(1.0);
    check(s.cab.now[5].asked == 0, "off with it");
}

void locked() {
    Bench b;
    b.cab.reverser_locks = true;
    b.cab.by_itself(0, 4);
    b.cab.by_itself(1, 2);
    b.assign({axis("reverser", "X")});
    b.device.axes[0].value = 0.5f;
    b.run(2.0);
    check(b.cab.now[1].asked == 2 && b.desk.status(1).state == DeskControls::State::refused, "the cab does not let the reverser");
    check(b.notes.size() == 1 && b.notes[0].find("controller") != std::string::npos, "and says what is in the way, once");
    check(b.cab.refusals < 12, "asked now and then, not every frame: " + std::to_string(b.cab.refusals));
    b.cab.by_itself(0, 0);
    b.run(1.5);
    check(b.cab.now[1].asked == 1, "the controller at 0: it goes");
    // A cab that sends the controller elsewhere each time: tried twice, not
    // turned round and round (a ЧС would gather positions so).
    Bench t;
    t.cab.sends_on = 3;
    t.assign({axis("throttle", "X")});
    t.device.axes[0].value = 0.5f;
    t.run(3.0);
    check(t.cab.log.size() <= 6 && t.desk.status(0).state == DeskControls::State::taken, "sent back each time: " + std::to_string(t.cab.log.size()) + " steps");
}

void smooth() {
    Bench b;
    b.assign({axis("independent_brake", "Z")});
    b.device.axes[2].value = 0.5f;
    b.run(1.0);
    check(near(b.cab.now[3].exact, 2.5f, 0.03f), "between two steps: " + std::to_string(b.cab.now[3].exact));
    // The trembling is not followed, a slow turn is.
    float low = 9.0f, high = -9.0f;
    for (int i = 0; i < 200; ++i) {
        b.device.axes[2].value = 0.5f + 0.003f * std::sin(static_cast<float>(i) * 2.1f);
        b.run(0.02);
        low = (std::min)(low, b.cab.now[3].exact);
        high = (std::max)(high, b.cab.now[3].exact);
    }
    check(high - low < 0.02f, "a potentiometer's trembling: " + std::to_string(high - low));
    b.device.axes[2].value = 1.0f;
    b.run(1.0);
    check(near(b.cab.now[3].exact, 5.0f), "the end exactly");
    // By steps when told to.
    b.desk.edit()[0].smooth = false;
    b.desk.changed();
    b.device.axes[2].value = 0.5f;
    b.run(1.0);
    check(near(b.cab.now[3].exact, std::round(b.cab.now[3].exact)), "by steps");
    // The 254 between its steps, in openRTS's brakes.
    simulation::CabBrakeControls c;
    simulation::set_independent_between(c, 0.0f);
    check(c.independent == simulation::IndependentPosition::release && c.independent_between < 0.0f, "the 254 at its release");
    simulation::set_independent_between(c, 1.0f);
    check(c.independent == simulation::IndependentPosition::running && c.independent_between < 0.0f, "in running");
    simulation::set_independent_between(c, 3.5f);
    check(near(c.independent_between, 2.5f), "between the second and the third step");
}

void cabs() {
    // An assignment by a role works in every cab; one for a cab only there;
    // a helper's cab is not taken over.
    Bench b;
    auto everywhere = axis("throttle", "X"), here = axis("throttle", "Y");
    here.cab = "folder/cab.sd";
    b.assign({everywhere, here});
    check(b.desk.bindings_of(b.cab, 0) == std::vector<std::size_t>{1}, "the cab's own goes first");
    FakeCab other(valve_395, "another/cab.sd");
    check(b.desk.bindings_of(other, 0) == std::vector<std::size_t>{0}, "another cab: the one for all");
    Bench h;
    h.helping = true;
    h.assign({axis("throttle", "X")});
    h.device.axes[0].value = 1.0f;
    h.run(1.0);
    check(h.cab.now[0].asked == 0, "a helper: nothing moves by itself");
    h.device.axes[0].value = 0.5f;
    h.run(1.0);
    check(h.cab.now[0].asked == 4, "his hand moves it");
    // Off: nothing at all, and what it held let go.
    h.desk.set_enabled(false);
    h.device.axes[0].value = 0.0f;
    h.run(1.0);
    check(h.cab.now[0].asked == 4 && !h.cab.held[0], "switched off");
}

void files() {
    DeskControls a;
    auto x = axis("train_brake", "X");
    x.low = 0.12f;
    x.high = 0.9f;
    x.inverted = true;
    x.smooth = false;
    x.layouts.push_back(even_layout(positions(valve_395), 0.9f, 0.12f));
    a.edit() = {x, button("throttle", "7", DeskBinding::Does::at, "5"), button("horn", "Hat up", DeskBinding::Does::at, "1"),
                {.control = "SW \"1\"", .label = "Прожектор", .role = false, .cab = "folder/cab.sd", .device = "f0f0:0001#2", .button = "3", .does = DeskBinding::Does::on_off}};
    const std::vector<DeskRegistry::Known> known{{.id = "f0f0:0001", .serial = "A1", .path = "\\\\?\\hid#vid", .name = "Пульт"}};
    const auto text = a.save(known);
    DeskControls b;
    std::vector<DeskRegistry::Known> read;
    std::string error;
    check(b.load(text, read, error), "the file is read: " + error);
    check(b.bindings().size() == 4 && read.size() == 1 && read[0].path == known[0].path && read[0].name == "Пульт", "all of it");
    check(b.save(read) == text, "and written the same");
    check(b.bindings()[1] == a.bindings()[1] && b.bindings()[3] == a.bindings()[3], "the assignments as they were");
    // What cannot be: left out, the rest read.
    check(b.load(R"({ format: 1, enabled: false, assignments: [
        { role: "no such role", device: "a", axis: "X" },
        { role: "throttle", device: "", axis: "X" },
        { role: "throttle", device: "a", axis: "X", button: "1" },
        { role: "throttle", device: "a", button: "1", does: "dance" },
        { role: "throttle", device: "a", button: "1", does: "at" },
        { role: "throttle", device: "a", axis: "X", from: 0.5, to: 0.5, divisions: [ { positions: ["0", "1"], points: [0.1], borders: [] }, { positions: ["0", "1"], points: [0.1, 0.9], borders: [0.95] } ] },
        "nonsense", 5 ] })", read, error), "a file with nonsense in it");
    check(b.bindings().size() == 1 && !b.enabled(), "one of them is good: " + std::to_string(b.bindings().size()));
    check(near(b.bindings()[0].high, 1.0f) && b.bindings()[0].layouts.size() == 1 && near(b.bindings()[0].layouts[0].borders[0], 0.5f), "mended");
    check(!b.load("{ format: ", read, error) && !error.empty(), "a broken file says so");
}

void devices() {
    // Two boards of one make: by their serials, else by the sockets.
    DeskRegistry r;
    check(r.take(0x2341, 0x8037, "", "usb1", "Board", {}) == "2341:8037", "the first");
    check(r.take(0x2341, 0x8037, "", "usb2", "Board", {"2341:8037"}) == "2341:8037#2", "the second");
    DeskRegistry later;
    later.set_known(r.known());
    check(later.take(0x2341, 0x8037, "", "usb2", "Board", {}) == "2341:8037#2", "the second alone is still the second");
    check(later.take(0x2341, 0x8037, "", "usb9", "Board", {"2341:8037#2"}) == "2341:8037", "the first in another socket");
    DeskRegistry s;
    (void)s.take(1, 2, "A", "p1", "", {});
    (void)s.take(1, 2, "B", "p2", "", {"0001:0002"});
    check(s.take(1, 2, "B", "p1", "", {}) == "0001:0002#2", "the serial before the socket");
    // The scripted desk.
    std::string error;
    auto script = ScriptedDesks::parse(R"({ devices: [ { id: "f0f0:0001", name: "Test", axes: ["X"], buttons: 2 } ],
        events: [ { at: 1, axis: "X", to: 0.2 }, { at: 2, axis: "X", to: 0.8, over: 2 }, { at: 2.5, button: "2", down: true }, { at: 5, here: false }, { at: 6, here: true } ] })", error);
    check(script != nullptr, "a script: " + error);
    if (!script) return;
    std::vector<DeskDevice> now;
    check(script->read(now) && now.size() == 1 && !now[0].axes[0].value, "the axis is not known yet");
    check(!script->read(now), "nothing new");
    script->set_time(1.0);
    check(script->read(now) && near(*now[0].axes[0].value, 0.2f), "its first word");
    script->set_time(3.0);
    check(script->read(now) && near(*now[0].axes[0].value, 0.5f) && now[0].buttons[1].presses == 1, "on its way");
    script->set_time(5.0);
    check(script->read(now) && now.empty(), "unplugged");
    script->set_time(6.0);
    check(script->read(now) && now.size() == 1 && now[0].session == 2 && near(*now[0].axes[0].value, 0.8f), "back, another time");
    check(!ScriptedDesks::parse("{ devices: [], events: [ { at: 1, here: true } ] }", error), "an event of no device");
}

void cab_files() {
    // The cabs' own controls: by their keys, one way whatever their States' way.
    formats::CabDescription d;
    const auto add = [&](const std::uint32_t id, const std::string& hint, const std::vector<std::string>& hints, const std::vector<std::string>& keys,
                         const std::uint32_t flags, const std::uint32_t initial) {
        formats::CabSwitch s;
        s.id = id;
        s.name = "S" + std::to_string(id);
        s.hint = hint;
        s.state_hints = hints;
        s.num_states = static_cast<std::uint32_t>(hints.size());
        s.initial_state = initial;
        s.flags = flags;
        s.keys = keys;
        d.switches.push_back(s);
    };
    add(0, "Контроллер:", {"[2]", "[1]", "[0]"}, {"D", "A"}, formats::cab_controller_x, 2);
    add(1, "Реверсор", {"[Назад]", "[0]", "[Вперёд]"}, {"W", "S"}, formats::cab_key, 1);
    add(2, "Кран", {"[VI]", "[V]", "[VЭ]", "[IV]", "[III]", "[II]", "[I]"}, {";", "'"}, formats::cab_controller_x, 5);
    add(3, "КВТ", {"[Торможение 4]", "[Торможение 3]", "[Торможение 2]", "[Торможение 1]", "[Поездное]", "[Буфер]"}, {"[", "]"}, formats::cab_controller_y, 4);
    add(4, "Тифон", {"", ""}, {"Space"}, formats::cab_non_fixed, 0);
    // The keys changed over: the words go first.
    add(6, "Контроллер", {"[+]", "[+1]", " ", "[0]", "[-1]", "[-]"}, {"D", "A"}, formats::cab_controller_x, 3);
    // No words: by the keys alone.
    add(7, "Контроллер", {"", "", "", ""}, {"D", "A"}, formats::cab_controller_x, 0);
    add(5, "Шторка", std::vector<std::string>(100), {}, formats::cab_precise, 0);
    const auto c = cab_controls(d, true);
    check(c.size() == 8, "all of them");
    if (c.size() != 8) return;
    check(c[0].role == CabRole::throttle && c[0].positions[0].label == "0" && c[0].positions[2].label == "2" && c[0].positions[0].state == 2 && c[0].neutral == 0,
          "the controller from 0 up, its States the other way");
    check(c[0].label == "Контроллер", "its name without the colon");
    check(c[1].role == CabRole::reverser && c[1].key && c[1].positions[2].key == "forward" && c[1].positions[2].state == 3 && c[1].neutral == 1, "the reverser and its key");
    check(c[2].role == CabRole::train_brake && c[2].positions[0].key == "I" && c[2].positions[4].key == "Va" && c[2].positions[6].key == "VI" && c[2].positions[6].state == 0,
          "the valve from I to VI");
    check(c[3].role == CabRole::independent_brake && c[3].smooth && c[3].positions[0].key == "release" && c[3].positions[5].key == "4" && c[3].positions[5].state == 0,
          "the 254 from its release up");
    check(c[4].role == CabRole::horn && c[4].rest == 0, "the horn springs back");
    check(c[5].role == CabRole::throttle && c[5].positions.back().label == "+" && c[5].positions.back().state == 0 && !c[5].positions[3].named,
          "\"+\" is more traction whatever the keys");
    check(c[6].role == CabRole::throttle && c[6].neutral == 0 && c[6].positions[3].state == 3, "a controller by its keys: D is more");
    check(c[7].role == CabRole::none && c[7].smooth && c[7].positions.size() == 100, "a blind is smooth");
}

} // namespace

int main() {
    set_ui_language(UiLanguage::english);
    layouts();
    unnamed();
    like_layouts();
    controllers();
    follows();
    pickup();
    position_buttons();
    buttons();
    locked();
    smooth();
    cabs();
    files();
    devices();
    cab_files();
    if (failures == 0) std::cout << "control desks: all good\n";
    return failures == 0 ? 0 : 1;
}

// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The player's control desk at work (docs/control-desk.md): which axis or
// button of it is which control of the cab, and the cab's controls kept
// where the real handles stand. The devices are desk_devices.hpp's, the
// cab's controls cab_hands.hpp's; no window and no Windows here
// (tests/desk_controls_test.cpp).
//
// What it does with a handle:
// - an axis divided into the control's positions, each with its place on
//   the axis, a border between two and a margin over it (a potentiometer
//   trembles); a smooth control takes the axis's value between them;
// - or a button for each position, down while the handle is there; between
//   two neither is, and the control stays;
// - or buttons that step it up and down (an encoder), turn it over, press it.
//
// When the desk comes, the player sits down in the cab or changes it, the
// controls take the places of the real handles: at once with the train
// standing. On the move a control whose real handle stands elsewhere waits
// where it is (the driver's valve in VI of a desk just plugged in is no
// emergency braking) till the handle passes the cab's position, or is moved
// further the safe way (more braking, less traction); said on the screen.
//
// Where the handle is and where it is drawn are two things (a tester,
// 2026-12-29). With `follow_axis` the handle in the cab is drawn where the
// axis is this frame, between the positions of a stepped control too, with
// no smoothing; the cab is told its positions, as without it. The cab not
// where the axis has it nor on its way there (it refuses, the mouse moved
// the handle, it waits as above, the desk is gone): drawn where the cab has
// it (drawn()).

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "cab_hands.hpp"
#include "desk_devices.hpp"

namespace openrts::viewer {

// An axis divided for controls with the same positions: where on the axis
// (0 .. 1) each is, and the borders between them, in the points' order along
// the axis.
struct DeskLayout {
    std::vector<std::string> positions; // CabPosition::key
    std::vector<float> points;          // one for each; not_on_handle: the handle has no such place
    std::vector<float> borders;         // one fewer than the points on the handle
    bool operator==(const DeskLayout&) const = default;
};
inline constexpr float not_on_handle = -1.0f;
// The positions evenly from `low` to `high` (the first at `low`); those the
// cab does not name are not on the handle.
[[nodiscard]] DeskLayout even_layout(const std::vector<CabPosition>& positions, float low, float high);
// Position `position` is at `at`; the borders beside it halfway again.
void set_layout_point(DeskLayout& layout, std::size_t position, float at);
// The handle has a place for `position`, between its neighbours, or has none
// (one is always left).
void set_layout_used(DeskLayout& layout, std::size_t position, bool used);
// The indexes of the points on the handle, along the axis.
[[nodiscard]] std::vector<std::size_t> layout_order(const DeskLayout& layout);
// The position at `value`; `now`: the one it is in (-1 none), left only
// past the border by a margin.
[[nodiscard]] int layout_position(const DeskLayout& layout, float value, int now);
// Between the positions, from 0 (a smooth control's).
[[nodiscard]] float layout_exact(const DeskLayout& layout, float value);

struct DeskBinding {
    // What it works: a role (cab_role_key), or a control of a cab by its
    // name and what the cab calls it (the locomotives of one family have the
    // same). In every cab that has it, or in one: there it goes before the
    // ones for every cab.
    std::string control;
    std::string label; // no role: CabControl::label
    bool role = true;
    std::string cab;   // CabHands::cab; "" every cab
    // What works it.
    std::string device;
    std::string axis;   // one of the two
    std::string button;
    // An axis: the ends of the handle's travel, the other way round, between
    // the positions (not said: as the control is), the divisions kept.
    float low = 0.0f, high = 1.0f;
    bool inverted = false;
    std::optional<bool> smooth;
    // The cab's handle drawn where the axis is (drawn()); nothing else
    // changes. Off when not said: with the places of a real handle's
    // detents not marked out it would stand beside its positions.
    bool follow_axis = false;
    std::vector<DeskLayout> layouts;
    // A button.
    enum class Does : std::uint8_t {
        at,     // at `position` while it is down (a button of the cab: pressed)
        on_off, // a switch: down the last position, up the first
        flip,   // each press: over to the other end
        up,     // each press: a position up
        down,   // ... down
    };
    Does does = Does::at;
    std::string position; // CabPosition::key, key_out_name
    bool operator==(const DeskBinding&) const = default;
};
[[nodiscard]] std::string_view desk_does_key(DeskBinding::Does does) noexcept;

// The division of an axis for this control: the one kept for the same
// positions, one kept for more of the like (a valve without Va, a controller
// with braking below its 0), else even.
[[nodiscard]] DeskLayout binding_layout(const DeskBinding& binding, const CabControl& control);
[[nodiscard]] bool binding_smooth(const DeskBinding& binding, const CabControl& control);

class DeskControls {
public:
    // --- what is assigned ---
    [[nodiscard]] const std::vector<DeskBinding>& bindings() const noexcept { return bindings_; }
    // Changed by hand (the window): `changed` after it.
    [[nodiscard]] std::vector<DeskBinding>& edit() noexcept { return bindings_; }
    void changed();
    [[nodiscard]] bool enabled() const noexcept { return enabled_; }
    void set_enabled(bool on);
    // There is something to read a desk for.
    [[nodiscard]] bool wanted() const noexcept { return enabled_ && !bindings_.empty(); }

    // The file (JSON5): the assignments and the devices known. False: not
    // read, `error` says why.
    [[nodiscard]] std::string save(const std::vector<DeskRegistry::Known>& known) const;
    bool load(std::string_view text, std::vector<DeskRegistry::Known>& known, std::string& error);

    // --- at work ---
    // The devices as they are now (only when something changed).
    void devices(const std::vector<DeskDevice>& now);
    [[nodiscard]] const std::vector<DeskDevice>& devices() const noexcept { return devices_; }
    struct Moment {
        double dt = 0.0;    // s since the last call
        double speed = 0.0; // of the train, m/s
        // He helps at another's controls: a control moves only when the real
        // handle does, and is not brought back.
        bool helping = false;
    };
    // The cab he is at (null: none now; what was held is let go in `leave`).
    void update(CabHands* hands, const Moment& moment);
    // Before `hands` goes: its buttons and springs let go.
    void leave(CabHands& hands);

    // What happened, for the screen (a control waits, the cab refuses, a
    // device came or went).
    [[nodiscard]] std::vector<std::string> take_notes() { return std::exchange(notes_, {}); }
    enum class State : std::uint8_t {
        none,    // nothing of the desk works it here
        away,    // its device is not here
        between, // the real handle between two positions, or a button up
        follows, // where the real handle is
        moving,  // on its way there
        waits,   // on the move: not where the real handle is, see above
        refused, // the cab does not let it
        taken,   // the cab took it back itself
    };
    struct Status {
        State state = State::none;
        std::string text; // what is in the way
    };
    [[nodiscard]] Status status(std::size_t control) const;
    // Where a control of `hands` is drawn, in positions from 0, as of the
    // last update: the axis's place, see the top. None: where the cab has it.
    [[nodiscard]] std::optional<float> drawn(const CabHands& hands, std::size_t control) const;
    // The assignments of a control of this cab, by index in bindings().
    [[nodiscard]] std::vector<std::size_t> bindings_of(const CabHands& hands, std::size_t control) const;

private:
    struct Wish { // where the real handles want a control
        bool here = false;
        int position = 0;
        float exact = 0.0f;
        std::optional<float> drawn; // by an axis with `follow_axis`: its place now
    };
    struct Source { // one assignment on a control
        std::size_t binding = 0;
        // An axis.
        DeskLayout layout;
        bool smooth = false;
        std::optional<float> value; // past the potentiometer's trembling
        int position = -1;
        double ready = 0.0; // not before
        // A button.
        std::uint32_t presses = 0;
        bool down = false;
        double pulse = 0.0; // held till then, a press shorter than a frame
        int at = -2;        // its position here (-2 none)
        std::uint32_t session = 0;
        bool here = false;
    };
    struct Track { // a control with assignments
        std::size_t control = 0;
        std::vector<Source> sources;
        bool lever = false;    // an axis or a button for each position: it always stands somewhere
        bool anew = true;      // not taken yet
        bool waiting = false;  // see the top
        bool quiet = false;    // a helper's: not moved yet
        Wish found, last;      // the wish it waits with; the last one
        std::optional<int> goal; // a step's or a turn-over's, till it is there
        double goal_until = 0.0;
        bool pressing = false; // a button of the cab this holds
        bool held = false;     // CabHands::hold
        // On the way.
        int sent = -2, sent_from = -2;
        double sent_at = -1.0, next_at = 0.0;
        float wished = 0.0f;  // a smooth one's `exact` when its wish last changed
        int turned_away = 0; // the cab sent it elsewhere than asked, since the wish
        double refused_since = -1.0;
        bool refused_said = false;
        bool arrived = false;
        std::uint32_t touched = 0; // the mouse's and the keys' moves when it arrived
        double off_since = -1.0;
        Status status;
        CabWay way;                 // for the picture alone
        std::optional<float> drawn; // drawn()
    };

    void rebuild(const CabHands& hands);
    [[nodiscard]] bool stale(const CabHands& hands) const;
    // What the buttons that change it did since the last call.
    struct Change {
        int steps = 0;
        bool turned = false;
    };
    [[nodiscard]] Wish wish(Track& track, const CabControl& control, Change& change);
    void work(Track& track, CabHands& hands, const Moment& moment);
    void go(Track& track, CabHands& hands, const Wish& wish, const CabControlState& now, bool helping);
    void let_go(Track& track, CabHands& hands);
    [[nodiscard]] const DeskDevice* device(std::string_view id) const noexcept;

    std::vector<DeskBinding> bindings_;
    bool enabled_ = true;
    std::vector<DeskDevice> devices_;
    bool known_devices_ = false; // read once: what comes after is news
    std::vector<std::string> notes_;
    std::vector<Track> tracks_;
    std::uint32_t cab_ = 0; // CabHands::serial
    int roles_[cab_role_count] = {};
    bool rebuild_ = true;
    double clock_ = 0.0;
};

} // namespace openrts::viewer

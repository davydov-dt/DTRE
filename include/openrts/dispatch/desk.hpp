// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// АРМ ДСП in work (docs/native-signalling-implementation.md, "АРМ ДСП",
// sheets 01-12): a station's console over a session with the interlocking.
// Each frame the Console (console.hpp) is filled from the mirrored state and
// drawn by the same windows as the plan's screens; what the dispatcher does
// on it becomes commands:
//   a directive of the command bar (a train route is the default), the
//   object(s) by the left button, the right button on the diagram to
//   confirm, Esc to drop; the middle button opens an object's menu, whose
//   items (and the object panel's buttons) pick the directive and the object
//   at once. A variant button («В2», signalling/variants.hpp) clicked between
//   a route's start and its end takes another way than the main one.
//   A responsible command then opens its own window: what will
//   happen, the reason, the counter, «Подтвердить». An invitation is lit
//   while the right button is held on the diagram.
// Refusals are lines of the messages window (the server writes them); the
// strip over the diagram repeats the last answer and can outline what blocks.
//
// The ДНЦ's «station opened» (sheet 21) is the same desk on a station under
// central control.

#include <openrts/dispatch/client.hpp>
#include <openrts/dispatch/console.hpp>
#include <openrts/signalling/chain.hpp>

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace openrts::dispatch {

enum class Directive : std::uint8_t {
    train_route,
    shunting_route,
    cancel,
    invitation,
    switches,
    release,
    close_track,
    direction,
    auto_working,
    other, // picked from an object's menu: blocking, reopening
    beyond_entry, // «Выезд за входной»: a shunting move out past an entry signal (responsible)
};

class Desk {
public:
    Desk(Client& client, signalling::StationId station, const diagram::Layout& layout);

    // Once a frame after Client::pump(): the answers to this desk's commands, the invitation's hold.
    void update();
    // The console's windows (the command bar, the station, the object, the
    // queue, the messages), the object's menu and the responsible command's
    // window. The host docks the windows by their names (console.hpp).
    // bar: the command bar and its keys are this desk's (the ДНЦ's line has
    // the bar while its own tab is the one shown).
    void draw(const Fonts& fonts, double time, bool bar = true);
    // A state to look at, not to work with (case_review.hpp; `view_only`): the diagram alone in the current
    // window, a click on it chooses an object; then the chosen object's panel in the current window.
    void look(const Fonts& fonts, double time, bool still);
    void look_object(const Fonts& fonts, double time, bool still);

    [[nodiscard]] signalling::StationId station() const noexcept { return station_; }
    [[nodiscard]] bool commands() const { return client_.commands(station_); }
    // The object chosen on the diagram (the simulator's faults act on it).
    [[nodiscard]] const std::optional<diagram::Pick>& selected() const noexcept { return selected_; }
    [[nodiscard]] std::string key_of(const diagram::Pick& pick) const { return key(pick.key); }
    // Chooses an object as a click with no directive would (a host's start-up option).
    void select(const diagram::Pick& pick) { selected_ = pick; }
    // "Why so?" of a signal (why_block.hpp): may the diagram show this object, and marks it there (again: no more)
    // while the signal chosen now is.
    [[nodiscard]] bool can_show(const signalling::ObjectRef& object) const;
    void show_object(const signalling::ObjectRef& object);
    [[nodiscard]] std::optional<signalling::ObjectRef> object_shown() const;
    // A card that is no object of the diagram (a mark of the graph) in the «Объект» panel: its title
    // and its words in full, until an object is chosen.
    void show_note(std::string title, std::string text) {
        selected_.reset();
        note_ = {std::move(title), std::move(text)};
    }
    // What the mouse does, by name: "desk.click:signal:Н" (a left click on
    // the diagram's object), "desk.confirm" (the right button), "desk.menu:
    // switch:5" (the middle one), or an action of the windows' buttons
    // ("desk.cancel:<key>", …). For a host's script: a still picture of a
    // state, a test.
    void perform(const std::string& action);
    // Esc has something to drop: a pick begun, a responsible command's window, an invitation held, a notice.
    [[nodiscard]] bool escapable() const { return !pending_.empty() || confirm_.open || hold_.has_value() || notice_.has_value(); }

    // The desk of the hump yard's duty officer (hump_desk.hpp): the hump's part of the station, its commands alone. A
    // click on a switch of the hump throws it at once. Once, before the first frame.
    void for_hump(const signalling::Hump& hump);
    // Another drawing of the same objects from now on (the hump's two looks): where they lie, and the edges on it.
    void show_layout(const diagram::Layout& layout, const std::map<std::uint32_t, std::vector<diagram::Point>>* on);
    // A command of a window beside this desk's own: the strip over the diagram has its answer. `quiet`: only a refusal.
    void give(signalling::CommandBody body, bool quiet = false) { send(std::move(body), {}, 0, quiet); }

    Console console;
    bool hint_ends = true; // «Подсказывать концы маршрута» (the view's setting)
    // «Выезд за входной»: this instance waits for a consent this seat gives.
    [[nodiscard]] bool consent_asked(const signalling::RouteInstance& instance) const;
    bool view_only = false;  // no commands, no word of what the console waits for
    bool can_report = false; // the server takes reports of wrong signals: the signal's panel has the button
    std::string report_asked; // ... pressed: the signal's key (the host takes it)
    bool real_line = false; // a real route's line: a station nobody holds keeps what was set, no automation is promised
    // ... and where the graph's edges lie on this diagram (sim::StationView::shapes); null: at their nodes' x, y.
    const std::map<std::uint32_t, std::vector<diagram::Point>>* shapes = nullptr;

private:
    struct Act {
        std::string text;
        std::string action;
        std::string reason; // why it is not available
        bool disabled = false;
        bool responsible = false;
        bool separator = false;
    };
    // What is picked for the directive so far.
    struct Pending {
        signalling::SignalId start = signalling::SignalId::none; // a route's start, its end not yet
        std::vector<signalling::VariantId> through; // the variant buttons pressed after it
        // The start is a group signal (GroupSignal): the track the train leaves from; none: with no track, from the
        // signal alone. `ask_track`: it is not said yet, no command is made till it is.
        signalling::SectionId from = signalling::SectionId::none;
        bool ask_track = false;
        signalling::RouteEnd end;                   // its end, once picked: a button pressed then takes another way there
        std::vector<signalling::SectionId> sections;             // an artificial release's
        std::optional<signalling::CommandBody> command;          // complete: the right button sends it
        signalling::RouteId route = signalling::RouteId::none;   // the route it would set
        signalling::RouteChain chain; // ... or a compound one's routes, once the interlocking has found the way
        std::uint64_t preview = 0;                               // the preview asked for it
        bool previewed = false;
        std::vector<signalling::Reason> reasons; // what would stand against it now
        // The window's button that chose it ("desk.cancel:<signal>"): it is the one that confirms, by a second
        // press (the testers, 2026-12-18: «the cancel button does not cancel» — it only chose the command).
        std::string action;
        [[nodiscard]] bool empty() const { return start == signalling::SignalId::none && sections.empty() && !command; }
    };
    struct Sent {
        std::uint64_t id = 0;
        signalling::CommandBody body;
        std::string text;
        bool quiet = false; // an invitation's hold: only a refusal is shown
    };
    // The responsible command's window.
    struct Confirm {
        bool open = false;
        signalling::CommandBody body;
        std::string what;
        std::uint64_t token = 0;
        std::vector<signalling::Reason> effects;
        bool changed = false; // the state changed since the check: confirm again
        signalling::Tick asked = 0;
        int reason = 0;
        char other[200] = "";
        bool appearing = false;
    };
    struct Hold {
        signalling::SignalId signal = signalling::SignalId::none;
        signalling::RouteEnd end;
        signalling::Tick beat = 0;
        bool pressed = false;
        signalling::Tick lit_since = 0; // since when the light burns under this hold; 0: it does not
    };
    struct Notice {
        std::string lead;
        std::string text;
        Tone tone = Tone::info;
        std::vector<signalling::ObjectRef> objects; // what blocks
        double until = 0.0;                         // 0: until the next action
        signalling::RouteId route = signalling::RouteId::none; // the route refused: another way there may be free
        signalling::SectionId from = signalling::SectionId::none; // ... and the track picked for it at a group signal
    };

    void take_lenses(); // a signal that can show two yellows is drawn with two yellow lenses
    void build(double time);
    void build_state();
    void build_bar();
    void build_hint();
    void build_queue();
    void build_journal();
    void build_status();
    void build_object();
    [[nodiscard]] std::vector<Act> acts(const diagram::Pick& pick) const;
    [[nodiscard]] std::string routes_over(signalling::RoadId road) const;

    void set_directive(Directive directive);
    // The directive the bar goes back to: a train route, on the hump a shunting one.
    [[nodiscard]] Directive usual() const { return hump_ ? Directive::shunting_route : Directive::train_route; }
    // The permission to shunt beyond this entry signal that stands (or is being set); null: none.
    [[nodiscard]] const signalling::RouteInstance* beyond_past(signalling::SignalId entry) const;
    // The strip's words for a signal with no lunar-white lens: no invitation is asked there (rules 16).
    void no_invitation_light(signalling::SignalId signal);
    void click(const diagram::Pick& pick);
    void confirm();
    void drop();
    void act(const std::string& action);
    void ready(signalling::CommandBody body, signalling::RouteId route = signalling::RouteId::none);
    void send(signalling::CommandBody body, std::string reason = {}, std::uint64_t token = 0, bool quiet = false);
    void answer(const Sent& sent, const signalling::Reply& reply);
    [[nodiscard]] const Sent* waits_for_clock() const; // a command given on pause, not answered yet
    void confirm_window();
    void menu_popup(const Fonts& fonts);

    [[nodiscard]] std::string key(std::string_view name) const;
    [[nodiscard]] const signalling::RouteInstance* instance_from(signalling::SignalId signal, bool waiting_too) const;
    [[nodiscard]] std::optional<diagram::Pick> pick_of(const signalling::ObjectRef& object) const;
    // A train route may be set past the first signal here (the station's setting, StationState::compound).
    [[nodiscard]] bool compound() const;
    // The routes of a compound one from the signal picked to an end: the best way free now, or the best one; empty: none.
    [[nodiscard]] signalling::RouteChain far_way(const signalling::RouteEnd& end);

    // The variant buttons (signalling/variants.hpp): start, buttons, end.
    [[nodiscard]] signalling::VariantId variant(std::string_view name) const; // this station's; none: it has no such one
    // Those that can be pressed now: over each there is another way from the start and through those pressed
    // already, to the end where it is picked. Found once for them, not each frame.
    [[nodiscard]] const std::vector<signalling::VariantId>& variants_open();
    void press(signalling::VariantId button); // a second press lets it go
    // The start of a route picked: at a group signal the track the train leaves from is asked, one occupied track among
    // its own is taken at once.
    void begin(signalling::SignalId signal);
    // The ways of the group signal that is the start picked, for the directive's kind of route; none: it is an ordinary one.
    [[nodiscard]] std::vector<const signalling::GroupSignal::Way*> ways_to_start() const;
    void leave_from(signalling::SectionId track); // the track picked; none: with no track
    // The strip's buttons for it: its tracks and «Без пути».
    void track_buttons();
    // The command for the route from the start over the buttons pressed to this end; false: there is none.
    bool lead(const signalling::RouteEnd& end);
    // ... and what a start is called with them: "Н через В2", "М38 с пути 30".
    [[nodiscard]] std::string start_name() const;
    // A route that cannot be set now while another way between its ends is free: in words, which. The
    // interlocking says it (previews, asked anew while the line is shown). Empty: no other way, none free.
    [[nodiscard]] std::string way_round(signalling::RouteId route, signalling::SectionId from = signalling::SectionId::none);

    Client& client_;
    signalling::StationId station_;
    const signalling::Hump* hump_ = nullptr; // for_hump
    diagram::Layout layout_; // its own copy: the stretches' arrows follow their direction
    // The arrows past the station's borders: the block each is drawn for, by its name on this diagram.
    // On a short stretch the farther one is the neighbour's block and has another name there; a stretch
    // of one block has none for it, and its arrow still follows the stretch's direction.
    struct Stub {
        std::string name;
        signalling::SectionId section = signalling::SectionId::none;
        signalling::StretchId stretch = signalling::StretchId::none;
        std::uint8_t track = 0;
        bool farther = false; // the last block drawn past this border: the track's control stands over it
        int out = 0;          // the way off the station here: +1 to the right, -1 to the left (0: not told)
        int odd = +1;         // the way the stretch's odd direction (StretchTrack::dir +1) runs here on the diagram
    };
    std::vector<Stub> stubs_;
    [[nodiscard]] const std::string* drawn_as(signalling::SectionId section) const; // its name on this diagram; none: not drawn
    // The way the interlocking's odd direction runs over the section on this diagram: +1 to the right, -1 to the left.
    [[nodiscard]] int odd_on_diagram(signalling::SectionId section) const;
    Directive directive_ = Directive::train_route;
    std::vector<Directive> bar_; // the bar's buttons in their order
    Pending pending_;
    std::vector<Sent> sent_;
    Confirm confirm_;
    std::optional<Hold> hold_;
    bool scripted_hold_ = false; // perform("desk.confirm") holds the button, not the mouse
    bool scripted_confirm_ = false; // perform("desk.responsible"): the window's «Подтвердить»
    std::optional<Notice> notice_;
    bool show_blockers_ = false;
    std::optional<diagram::Pick> selected_;
    bool why_open_ = false; // "Why so?": the conditions are unfolded
    std::optional<std::pair<diagram::Pick, signalling::ObjectRef>> why_shown_; // of which signal's card, what
    std::optional<std::pair<std::string, std::string>> note_; // show_note: a title and words
    std::optional<diagram::Pick> menu_for_;
    bool menu_open_ = false;
    std::uint64_t previews_ = 0;
    // What a compound route can lead to from the signal picked: found once for it, not each frame.
    struct Far {
        signalling::SignalId start = signalling::SignalId::none;
        std::vector<signalling::VariantId> through;
        std::vector<signalling::RouteId> ends; // the last routes of its ways
        signalling::SignalId to_start = signalling::SignalId::none;
        signalling::RouteEnd to; // the end the mouse is on, and the ways there
        std::vector<signalling::VariantId> to_through;
        std::vector<signalling::RouteChain> ways;
    };
    Far far_;
    struct Open { // variants_open: what it was found for
        signalling::SignalId start = signalling::SignalId::none;
        signalling::RouteKind kind = signalling::RouteKind::train;
        bool compound = false;
        std::vector<signalling::VariantId> through;
        signalling::RouteEnd end;
        std::vector<signalling::VariantId> list;
    };
    Open open_;
    struct Round { // way_round: a route's other ways as the interlocking last said
        double asked = -1.0;                                                     // when; under 0: not yet
        double shown = 0.0;                                                      // when it was last wanted
        std::vector<std::pair<std::uint64_t, signalling::RouteId>> previews;     // on the way
        std::vector<signalling::RouteId> coming;                                 // free ones of those answered
        std::vector<signalling::RouteId> free;
    };
    std::map<std::pair<signalling::RouteId, signalling::SectionId>, Round> rounds_;
    signalling::RouteInstanceId queue_selected_ = signalling::RouteInstanceId::none;
    std::vector<signalling::RouteInstanceId> queue_ids_;
    double time_ = 0.0;
};

} // namespace openrts::dispatch

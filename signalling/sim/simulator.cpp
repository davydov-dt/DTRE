// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The АРМ's simulator (include/openrts/signalling/sim/simulator.hpp): the
// step, the train engine, the faults, the bots and the automation, and its
// canonical form.
//
// The trains are simple on purpose: whole numbers (millimetres, millimetres a
// second), one acceleration and one braking for all, a stop before a closed
// signal, a slow run over a switch's minus way. They exist to occupy and free
// the sections as real ones would.
//
// A scenario with `dynamics` (format 3 on; a real route opened in the trainer)
// runs them as trains: each gathers speed and brakes by its own strength
// (timetables/running.hpp: its kind, mass and power), keeps the line's speed
// limits over its whole length, slows down in time for a lower one, and feels
// the grades (Line::profile). The interlocking's side is the same.

#include <openrts/signalling/sim/simulator.hpp>

#include "graph_watch.hpp"

#include <openrts/signalling/canonical.hpp>
#include <openrts/signalling/graph_marks.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <array>
#include <limits>
#include <map>
#include <set>
#include <tuple>

namespace openrts::signalling::sim {

using core::json5::Value;
using ui::tr;
using ui::trf;

namespace {

constexpr int tps = ticks_per_second;
constexpr std::int32_t accel_step = 300 / tps;     // 0.3 m/s²
constexpr std::int32_t brake_step = 700 / tps;     // 0.7 m/s²
constexpr std::int64_t brake_mm_s2 = 700;
constexpr std::int64_t signal_margin = 15000;      // it stops this far before a signal
constexpr std::int64_t end_margin = 10000;         // and before a dead end
constexpr std::int64_t joint_margin = 2000;        // the nearest a shunting move comes to the joint its route ends at
constexpr std::int64_t tail_clear = 3000;          // and how far its tail stands past the joint behind it
constexpr std::int64_t look_ahead_mm = 3000000;
constexpr std::int64_t body_gap = 10000;           // a train stands this far before another one on its way (rules 12)
constexpr std::int64_t touch = 300;                // within that of the cars it is at them
constexpr std::int32_t loco_mm = 20000;            // a locomotive and a car of a train given as one piece
constexpr std::int32_t car_mm = 14000;
constexpr std::int64_t nowhere = std::numeric_limits<std::int64_t>::max();
constexpr Tick dnc_bot_delay = 30;    // the ДНЦ bot answers a request after 3 s
constexpr Tick dsp_bot_delay = 20;    // a bot ДСП accepts a directive after 2 s
constexpr Tick automation_period = 10;
constexpr Tick ask_again = 600;       // the automation asks for a direction again a minute after it was refused
// A person's word on a stretch's track stands (rules 14): after a ДСП, the ДНЦ or the server (a
// player's way) asked to change its direction, the automation asks nothing of it for 5 minutes, or
// until a train has gone onto it and left it; after a person refused the automation's request, it asks
// again 5 minutes later at the soonest, and only if its train still waits.
constexpr Tick hand_hold = 3000;
constexpr Tick refusal_hold = 3000;
constexpr std::uint8_t shunting_kind = 3; // TrainMark::kind of a shunting train

constexpr std::int32_t mm_s(int kmh) {
    return kmh * 2500 / 9;
}

struct ActionName {
    SimAction::Kind kind;
    const char* name;
};
constexpr ActionName action_names[] = {
    {SimAction::Kind::false_occupancy, "false_occupancy"}, {SimAction::Kind::switch_control, "switch_control"},
    {SimAction::Kind::run_through, "run_through"},         {SimAction::Kind::repair_switch, "repair_switch"},
    {SimAction::Kind::lamp_fault, "lamp_fault"},           {SimAction::Kind::link, "link"},
    {SimAction::Kind::add_train, "add_train"},             {SimAction::Kind::remove_train, "remove_train"},
    {SimAction::Kind::hold_train, "hold_train"},           {SimAction::Kind::reverse_train, "reverse_train"},
    {SimAction::Kind::shunting_train, "shunting_train"},   {SimAction::Kind::dnc, "dnc"},
    {SimAction::Kind::bot_request, "bot_request"},         {SimAction::Kind::set_control, "set_control"},
    {SimAction::Kind::rules, "rules"},                     {SimAction::Kind::uncouple_train, "uncouple"},
    {SimAction::Kind::couple_train, "couple"},             {SimAction::Kind::order_train, "order"},
    {SimAction::Kind::compound, "compound"},
    {SimAction::Kind::hump, "hump"},
};

const char* lamp_name(LampFault f) {
    return f == LampFault::red ? "red" : f == LampFault::permissive ? "permissive" : "none";
}

std::string short_name(const std::string& key) {
    const auto colon = key.rfind(':');
    return colon == std::string::npos ? key : key.substr(colon + 1);
}

} // namespace

Value action_value(const SimAction& a) {
    Value v = canon::object();
    for (const auto& n : action_names)
        if (n.kind == a.kind) canon::put(v, "sim", canon::text(n.name));
    using K = SimAction::Kind;
    switch (a.kind) {
    case K::false_occupancy:
        canon::put(v, "section", canon::text(a.object));
        canon::put(v, "on", canon::boolean(a.on));
        break;
    case K::switch_control:
        canon::put(v, "switch", canon::text(a.object));
        canon::put(v, "lost", canon::boolean(a.on));
        break;
    case K::run_through:
    case K::repair_switch: canon::put(v, "switch", canon::text(a.object)); break;
    case K::lamp_fault:
        canon::put(v, "signal", canon::text(a.object));
        canon::put(v, "lamp", canon::text(lamp_name(a.lamp)));
        break;
    case K::link: canon::put(v, "up", canon::boolean(a.on)); break;
    case K::add_train: canon::put(v, "train", train_plan_value(a.train)); break;
    case K::remove_train:
    case K::reverse_train: canon::put(v, "number", canon::text(a.number)); break;
    case K::hold_train:
    case K::shunting_train:
        canon::put(v, "number", canon::text(a.number));
        canon::put(v, "on", canon::boolean(a.on));
        break;
    case K::dnc:
        canon::put(v, "who", canon::text(a.object));
        if (!a.section.empty()) canon::put(v, "section", canon::text(a.section));
        break;
    case K::bot_request: canon::put(v, "station", canon::text(a.object)); break;
    case K::set_control:
        canon::put(v, "station", canon::text(a.object));
        canon::put(v, "control", canon::text(a.control == Control::dsp ? "dsp" : a.control == Control::dc ? "dc" : "nobody"));
        if (a.user != 0) canon::put(v, "user", canon::number(a.user));
        break;
    case K::rules: canon::put(v, "professional", canon::boolean(a.on)); break;
    case K::uncouple_train:
        canon::put(v, "number", canon::text(a.number));
        canon::put(v, "cars", canon::number(a.cars));
        if (a.side != 0) canon::put(v, "side", canon::number(a.side));
        break;
    case K::couple_train:
        canon::put(v, "number", canon::text(a.number));
        canon::put(v, "on", canon::boolean(a.on));
        break;
    case K::order_train:
        canon::put(v, "number", canon::text(a.number));
        canon::put(v, "cars", canon::number(a.cars));
        break;
    case K::compound:
        canon::put(v, "station", canon::text(a.object));
        canon::put(v, "on", canon::boolean(a.on));
        break;
    case K::hump:
        canon::put(v, "station", canon::text(a.object));
        canon::put(v, "user", canon::number(a.user));
        break;
    }
    return v;
}

std::string action_from(const Value& v, SimAction& a) {
    a = {};
    const auto name = canon::string(v.find("sim"));
    bool known = false;
    for (const auto& n : action_names)
        if (name == n.name) {
            a.kind = n.kind;
            known = true;
        }
    if (!known) return trf("an unknown action of the simulator «%s» (%s)", name.c_str(), v.where().c_str());
    using K = SimAction::Kind;
    switch (a.kind) {
    case K::false_occupancy:
        a.object = canon::string(v.find("section"));
        a.on = canon::flag(v.find("on"), true);
        break;
    case K::switch_control:
        a.object = canon::string(v.find("switch"));
        a.on = canon::flag(v.find("lost"), true);
        break;
    case K::run_through:
    case K::repair_switch: a.object = canon::string(v.find("switch")); break;
    case K::lamp_fault: {
        a.object = canon::string(v.find("signal"));
        const auto lamp = canon::string(v.find("lamp"), "none");
        if (lamp != "none" && lamp != "red" && lamp != "permissive") return trf("an unknown word «%s» (%s)", lamp.c_str(), v.where().c_str());
        a.lamp = lamp == "red" ? LampFault::red : lamp == "permissive" ? LampFault::permissive : LampFault::none;
        break;
    }
    case K::link: a.on = canon::flag(v.find("up"), true); break;
    case K::add_train:
        if (const Value* t = v.find("train")) {
            if (auto error = train_plan_from(*t, a.train); !error.empty()) return error;
        } else {
            return trf("a train is not an object (%s)", v.where().c_str());
        }
        break;
    case K::remove_train:
    case K::reverse_train: a.number = canon::string(v.find("number")); break;
    case K::hold_train:
    case K::shunting_train:
        a.number = canon::string(v.find("number"));
        a.on = canon::flag(v.find("on"), true);
        break;
    case K::dnc:
        a.object = canon::string(v.find("who"), "none");
        if (a.object != "none" && a.object != "bot" && a.object != "player")
            return trf("an unknown word «%s» (%s)", a.object.c_str(), v.where().c_str());
        a.section = canon::string(v.find("section"));
        // A bot is the whole line's: a section has a person or nobody.
        if (!a.section.empty() && a.object == "bot") return trf("an unknown word «%s» (%s)", a.object.c_str(), v.where().c_str());
        break;
    case K::bot_request: a.object = canon::string(v.find("station")); break;
    case K::set_control: {
        a.object = canon::string(v.find("station"));
        const auto control = canon::string(v.find("control"), "nobody");
        if (control != "nobody" && control != "dc" && control != "dsp") return trf("an unknown word «%s» (%s)", control.c_str(), v.where().c_str());
        a.control = control == "dsp" ? Control::dsp : control == "dc" ? Control::dc : Control::nobody;
        a.user = static_cast<std::uint32_t>(canon::integer(v.find("user")));
        break;
    }
    case K::rules: a.on = canon::flag(v.find("professional")); break;
    case K::uncouple_train: {
        a.number = canon::string(v.find("number"));
        a.cars = static_cast<std::int32_t>(canon::integer(v.find("cars")));
        const auto side = canon::integer(v.find("side"));
        a.side = side > 0 ? std::int8_t{+1} : side < 0 ? std::int8_t{-1} : std::int8_t{0};
        break;
    }
    case K::couple_train:
        a.number = canon::string(v.find("number"));
        a.on = canon::flag(v.find("on"), true);
        break;
    case K::order_train:
        a.number = canon::string(v.find("number"));
        a.cars = static_cast<std::int32_t>(std::clamp<std::int64_t>(canon::integer(v.find("cars")), 0, 200));
        break;
    case K::compound:
        a.object = canon::string(v.find("station"));
        a.on = canon::flag(v.find("on"), true);
        break;
    case K::hump:
        a.object = canon::string(v.find("station"));
        a.user = static_cast<std::uint32_t>(canon::integer(v.find("user")));
        break;
    }
    return {};
}

Consist consist(const Train& t) {
    if (t.cars > 0) return {t.cars, t.cars_mm, t.ahead};
    if (!t.loco || t.kind == 2 || t.kind == 3) return {}; // a multiple unit and a shunting unit are not taken apart
    const std::int32_t own = std::min(t.length_mm, loco_mm);
    const std::int32_t cars = (t.length_mm - own) / car_mm;
    return {cars, cars > 0 ? t.length_mm - own : 0, 0};
}

std::string describe(const SimAction& a) {
    using K = SimAction::Kind;
    const auto name = short_name(a.object);
    switch (a.kind) {
    case K::false_occupancy:
        return a.on ? trf("false occupancy of %s: on", name.c_str()) : trf("false occupancy of %s: off", name.c_str());
    case K::switch_control:
        return a.on ? trf("switch %s: the control of its position is lost", name.c_str()) : trf("switch %s: the control is restored", name.c_str());
    case K::run_through: return trf("switch %s: run through", name.c_str());
    case K::repair_switch: return trf("switch %s: repaired after the run-through", name.c_str());
    case K::lamp_fault:
        if (a.lamp == LampFault::red) return trf("signal %s: the red lamp has burnt out", name.c_str());
        if (a.lamp == LampFault::permissive) return trf("signal %s: a permissive lamp has burnt out", name.c_str());
        return trf("signal %s: the lamps are replaced", name.c_str());
    case K::link: return a.on ? tr("the link to the server is restored") : tr("the link to the server is lost");
    case K::add_train: return trf("train %s is added", a.train.number.c_str());
    case K::remove_train: return trf("train %s is taken off the line", a.number.c_str());
    case K::hold_train: return a.on ? trf("train %s: stand", a.number.c_str()) : trf("train %s: go", a.number.c_str());
    case K::reverse_train: return trf("train %s turns round", a.number.c_str());
    case K::shunting_train:
        return a.on ? trf("train %s runs by the shunting signals", a.number.c_str()) : trf("train %s runs by the train signals", a.number.c_str());
    case K::dnc:
        if (!a.section.empty()) {
            if (a.object != "player") return trf("section «%s»: no DNC, the server answers the requests", a.section.c_str());
            return a.number.empty() ? trf("section «%s»: you sit as its DNC", a.section.c_str())
                                    : trf("section «%s»: %s sits as its DNC", a.section.c_str(), a.number.c_str());
        }
        if (a.object == "bot") return tr("a DNC sits on the line: the simulator's bot");
        // A server's line names the person (the action's `number`).
        if (a.object == "player") return a.number.empty() ? std::string(tr("you sit as the DNC")) : trf("%s sits as the DNC", a.number.c_str());
        return tr("no DNC on the line");
    case K::bot_request: return trf("the bot DSP of %s asks for control", name.c_str());
    case K::set_control:
        if (a.control == Control::dsp)
            return a.user >= dsp_bot_user ? trf("station %s: a bot DSP holds it", name.c_str()) : trf("station %s: you hold it as its DSP", name.c_str());
        if (a.control == Control::dc) return trf("station %s: central control", name.c_str());
        return trf("station %s: nobody, the automation", name.c_str());
    case K::rules: return a.on ? tr("the rules: «Профессиональные»") : tr("the rules: «Игровые»");
    case K::uncouple_train:
        if (a.side > 0) return trf("train %s: %d car(s) uncoupled on the right", a.number.c_str(), static_cast<int>(a.cars));
        if (a.side < 0) return trf("train %s: %d car(s) uncoupled on the left", a.number.c_str(), static_cast<int>(a.cars));
        return trf("train %s: %d car(s) uncoupled", a.number.c_str(), static_cast<int>(a.cars));
    case K::couple_train:
        return a.on ? trf("train %s runs up to the cars before it and couples to them", a.number.c_str())
                    : trf("train %s: the coupling is called off", a.number.c_str());
    case K::order_train:
        return a.cars > 0 ? trf("train %s: run %d car(s) on and stand", a.number.c_str(), static_cast<int>(a.cars))
                          : trf("train %s: the order is called off", a.number.c_str());
    case K::compound:
        return a.on ? trf("station %s: routes to a far signal are on", name.c_str()) : trf("station %s: routes to a far signal are off", name.c_str());
    case K::hump: return a.user != 0 ? trf("station %s: the hump's DSP sits down at the console", name.c_str()) : trf("station %s: nobody is at the hump's console now", name.c_str());
    }
    return {};
}

struct Simulator::Impl {
    std::shared_ptr<const Line> line;
    const Infrastructure& in;
    World world;
    std::int64_t start_s = 0;

    // The trains run by their own dynamics (Scenario::dynamics); the line's speeds and grades, if it has them.
    bool dynamics = false;
    const LineProfile* profile = nullptr;

    // The state (all of it in the canonical form).
    std::vector<Train> trains;      // by id
    std::vector<TrainPlan> waiting; // by the time they are due, then as given
    std::vector<TrainPlan> plans;   // every train given (Simulator::plans): not the state's
    std::uint64_t next_train = 1;
    std::uint64_t next_command = 1;
    std::uint64_t next_cut = 1; // the cars left standing are named by it: «В1», «В2»
    std::vector<Task> tasks;      // the scenario's
    std::vector<Tick> tasks_done; // for each, the tick it was done in (0: not yet)
    std::set<SectionId> false_occ;
    std::set<SwitchId> lost;
    std::set<SwitchId> trailed;
    std::map<SignalId, LampFault> lamps;
    bool link = true;
    std::string dnc = "none";
    std::vector<Tick> directive_due; // per station: the ДНЦ bot answers its request then
    std::set<std::uint64_t> consent_said; // the requests to shunt beyond an entry signal the ДНЦ bot has answered
    std::vector<Tick> accept_due;    // per station: its bot ДСП answers the directive then
    std::map<std::pair<std::uint16_t, std::uint8_t>, Tick> ask_after; // a stretch's track: the automation asks for its direction again then
    // A stretch's track whose direction a person asked to change (rules 14): the automation keeps
    // off it until then, or until a train has been on it (`used`) and it is free again.
    struct HandHold {
        Tick until = 0;
        bool used = false;
    };
    std::map<std::pair<std::uint16_t, std::uint8_t>, HandHold> hand_holds;
    // This step's commands of a person about a direction (note_hand): taken only if the interlocking
    // does them (hand_done). Not the state: a step's own.
    struct HandCommand {
        std::uint64_t id = 0;
        std::pair<std::uint16_t, std::uint8_t> key;
        bool refusal = false; // a refused consent, else a change asked
    };
    std::vector<HandCommand> hand_pending;
    // A bot ДСП's artificial arrival checked once, its second step for the next tick: the stretch's track, the bot, the token.
    struct BotArrival {
        std::pair<std::uint16_t, std::uint8_t> key;
        std::uint32_t user = 0;
        std::uint64_t token = 0;
    };
    std::vector<BotArrival> bot_arrivals;
    // The trains waiting to depart onto a stretch's track by a route the automation sets, at the
    // stations it runs: by the track and the way (the stretch's track, its index, the direction),
    // the tick the first of them was seen waiting (rules 14).
    std::map<std::tuple<std::uint16_t, std::uint8_t, std::int8_t>, Tick> waits;

    // A real route's line: the field is given, not found from the trains here.
    bool outside = false;
    Field outside_field;
    std::set<StationId> automated; // outside: the stations whose routes the automation sets

    // The session's own.
    Value start;
    std::vector<Input> inputs;
    struct Queued {
        std::optional<Command> command;
        std::optional<SimAction> action;
    };
    std::vector<Queued> queue;
    StepOutput out;
    std::vector<JournalEntry> notes;
    std::vector<TrainId> leaving;

    // The train graph: not the simulator's state (simulator.hpp).
    GraphWatch watch;
    std::vector<GraphEvent> graph_log;
    std::uint64_t graph_dropped = 0;
    std::vector<GraphMark> mark_log;
    std::uint64_t marks_dropped = 0;
    std::vector<GraphMark> marks;
    std::uint64_t next_mark = 1;
    std::vector<JournalEntry> mark_notes; // the journal's lines about the marks, and those told by say(), for the next step

    // The receiving tracks, by the way their trains run (bit 0: dir +1, bit 1: dir -1): where a
    // train route of reception ends, a track with a train signal at its far end. A timetable's
    // stop is made there and nowhere else: a throat's section behind the entry signal is a track
    // by its kind too, and a train must not stand for its passengers there.
    std::vector<std::uint8_t> receiving;

    Impl(std::shared_ptr<const Line> l, const Settings& settings, std::uint64_t seed)
        : line(std::move(l)), in(*line->infra), world(line->infra, settings, seed), directive_due(in.stations.size(), 0),
          accept_due(in.stations.size(), 0), watch(in, *line), receiving(in.sections.size(), 0) {
        for (const auto& r : in.routes)
            if (r.kind == RouteKind::train && r.cls == RouteClass::reception && r.destination != SectionId::none && !r.to_signal())
                receiving[ix(r.destination)] |= r.end_dir() > 0 ? 1 : 2;
    }

    // Is the edge, run over going `dir`, on a track where this train makes the stop of its timetable?
    [[nodiscard]] bool stop_track(const Train& t, const Train::Stop& stop, std::uint32_t edge, int dir) const {
        const auto id = in.edges[edge].section;
        return !t.shunting && in.at(id).station == stop.station && (receiving[ix(id)] & (dir > 0 ? 1 : 2)) != 0;
    }

    [[nodiscard]] std::int32_t length(std::uint32_t edge) const { return in.edges[edge].length_mm; }
    [[nodiscard]] const Section& section_of(std::uint32_t edge) const { return in.at(in.edges[edge].section); }

    void note(JournalKind kind, StationId station, std::string text) {
        JournalEntry e;
        e.kind = kind;
        e.station = station;
        e.role = Role::server;
        e.text = outside ? text : trf("Simulator: %s", text.c_str()); // a real line has no simulator to name
        notes.push_back(std::move(e));
    }

    [[nodiscard]] Train* train_numbered(const std::string& number) {
        for (auto& t : trains)
            if (t.number == number) return &t;
        return nullptr;
    }

    // --- Where a train is

    [[nodiscard]] std::int64_t at_mm(const Train& t) const {
        const auto& e = in.edges[t.edges.front()];
        const auto a = in.nodes[e.a].at_mm, b = in.nodes[e.b].at_mm;
        const auto len = std::max<std::int64_t>(1, e.length_mm);
        const auto along = (b - a) * t.head_mm / len;
        return t.dir > 0 ? a + along : b - along;
    }

    // The way the train runs over one of its edges: its own (Train::dir) is its head's, behind a turn of the
    // direction (Node::turns) it is the other one.
    [[nodiscard]] int way_on(const Train& t, std::size_t i) const {
        int dir = t.dir;
        for (std::size_t k = 0; k < i; ++k)
            if (in.nodes[in.far_node(t.edges[k], -dir)].turns) dir = -dir;
        return dir;
    }

    // The edge a move going `dir` over `edge` comes onto; `dir` is then its way over that one.
    [[nodiscard]] std::uint32_t next_edge(std::uint32_t edge, int& dir) const {
        const auto node = in.far_node(edge, dir);
        const auto o = in.ways(node, dir, edge);
        if (o[1] == no_edge) return o[0];
        if (o[0] == no_edge) return o[1];
        const auto sw = in.nodes[node].sw;
        if (sw == SwitchId::none) return o[0];
        // A facing switch: the way its points lie.
        return world.state().switches[ix(sw)].minus ? in.at(sw).minus : in.at(sw).plus;
    }

    // Does a train turn off a switch onto this edge, or off it (Infrastructure::diverges)?
    [[nodiscard]] bool minus_way(std::uint32_t edge) const {
        for (const auto node : {in.edges[edge].a, in.edges[edge].b}) {
            const auto sw = in.nodes[node].sw;
            if (sw != SwitchId::none && (in.at(sw).straight_minus ? in.at(sw).plus : in.at(sw).minus) == edge) return true;
        }
        return false;
    }

    // Does the signal stop this train?
    [[nodiscard]] bool stops(const Train& t, SignalId id) const {
        const auto& g = in.at(id);
        const auto shown = world.state().signals[ix(id)].shown;
        if (t.shunting) return shown != Aspect::white && !(g.inward && shown == Aspect::green);
        if (g.kind == SignalKind::shunt || g.through) return false; // a train route runs past them, a block does
        // A whole line (a scenario with `dynamics`): a block signal that stands inside a station's
        // borders belongs to no stretch, so nothing lights it; a train runs past it by the sections
        // (the route's data names them: timetable_line.cpp).
        if (dynamics && g.kind == SignalKind::block && g.stretch == StretchId::none) return false;
        return !(train_aspect(shown) || shown == Aspect::invitation);
    }

    // A shunting move goes only where a shunting route leads it (rules 4): into a section locked in one,
    // and on to the track or the section that route leads to. Past that, and past the station's boundary
    // onto a stretch always, it stands: the testers (2026-12-18) sent М5 by Ч5 → НП and it ran out behind
    // the entry signal onto the stretch's track, against a train, with no signal to bring it back.
    [[nodiscard]] bool shunting_way(std::uint32_t from, std::uint32_t to) const {
        const auto a = in.edges[from].section, b = in.edges[to].section;
        if (a == b) return true;
        const auto& st = world.state();
        if (in.at(b).stretch != StretchId::none) {
            // The station ends here; «Выезд за входной» lets a move out onto the first section past
            // the entry signal, from the track before it, while its permission stands.
            for (const auto& inst : st.routes) {
                const auto& r = in.at(inst.route);
                if (r.beyond_entry && inst.phase != Phase::waiting && r.destination == a && in.at(r.end_signal).behind == b) return true;
            }
            return false;
        }
        const auto route_of = [&](SectionId id) -> const Route* {
            const auto* inst = st.instance(st.sections[ix(id)].locked_by);
            if (!inst) return nullptr;
            const auto& r = in.at(inst->route);
            return r.kind == RouteKind::shunting ? &r : nullptr;
        };
        if (route_of(b)) return true;
        const auto* r = route_of(a);
        return r && r->destination == b;
    }

    [[nodiscard]] const Train::Stop* pending(const Train& t) const {
        for (const auto& s : t.stops)
            if (!s.done) return &s;
        return nullptr;
    }

    // The line's end past this edge: the train leaves the simulator there.
    [[nodiscard]] bool line_end(std::uint32_t edge) const {
        const auto& s = section_of(edge);
        if (s.stretch == StretchId::none) return false;
        const auto& stretch = in.at(s.stretch);
        return stretch.a == StationId::none || stretch.b == StationId::none;
    }

    struct Look {
        std::int64_t stop = nowhere; // to where it must stand
        std::int64_t slow = nowhere; // to a switch's minus way
        std::int64_t call = nowhere; // to a signal lit with the invitation
        SignalId behind = SignalId::none; // the stop is the one behind this shunting signal (rules 7)
        std::int64_t body = nowhere;      // to another train or to cars on its way, when they are before that stop
        TrainId body_train = TrainId::none;
        TrainId room_for = TrainId::none; // behind that signal already, it runs on for this one to come in after it (rules 15)
    };

    // --- Other trains and cars on the way (rules 12)

    // Where a train's body lies on one of its edges, along the edge the way the train runs.
    struct Span {
        std::int64_t lo = 0, hi = 0;
    };
    [[nodiscard]] Span span(const Train& o, std::size_t i) const {
        if (i == 0) return {std::max<std::int64_t>(0, static_cast<std::int64_t>(o.head_mm) - o.length_mm), o.head_mm};
        std::int64_t behind = static_cast<std::int64_t>(o.length_mm) - o.head_mm; // of the body, behind its first edge
        for (std::size_t k = 1; k < i; ++k) behind -= length(o.edges[k]);
        const std::int64_t len = length(o.edges[i]);
        return {std::max<std::int64_t>(0, len - std::max<std::int64_t>(0, behind)), len};
    }

    // The nearest end of another train's body before this one's head, the way the switches lie, no
    // farther than `limit`. A body the head is inside of is not before it: two trains that stand one
    // in the other (a recording of the rules before 12) part as they did.
    [[nodiscard]] std::pair<std::int64_t, const Train*> body_ahead(const Train& t, std::int64_t limit) const {
        std::pair<std::int64_t, const Train*> found{nowhere, nullptr};
        std::uint32_t e = t.edges.front();
        int dir = t.dir;
        std::int64_t start = -static_cast<std::int64_t>(t.head_mm); // where e begins, from the head
        for (int steps = 0; steps < 64 && start <= limit; ++steps) {
            const std::int64_t len = length(e);
            for (const auto& o : trains) {
                if (o.id == t.id) continue;
                for (std::size_t i = 0; i < o.edges.size(); ++i) {
                    if (o.edges[i] != e) continue;
                    const auto s = span(o, i);
                    if (s.hi <= s.lo) continue;
                    const std::int64_t d = start + (way_on(o, i) == dir ? s.lo : len - s.hi);
                    if (d >= 0 && d < found.first) found = {d, &o};
                }
            }
            if (found.second) break;
            const auto next = next_edge(e, dir);
            if (next == no_edge) break;
            start += len;
            e = next;
        }
        if (found.first > limit) return {nowhere, nullptr};
        return found;
    }

    // What is before the train: the signals and the ends of its way, and another train or cars standing
    // on it. It stands 10 m before those; told to couple, it runs up to them.
    [[nodiscard]] Look bodies_ahead(const Train& t) const {
        Look l = signals_ahead(t);
        const auto [dist, other] = body_ahead(t, l.stop == nowhere ? look_ahead_mm : l.stop + touch);
        if (!other) return l;
        l.body = dist;
        l.body_train = other->id;
        // Past the place it stands at anyway they are not its concern.
        if (l.stop == nowhere || dist < l.stop) {
            l.stop = std::max<std::int64_t>(0, dist - (t.coupling ? 0 : body_gap));
            l.behind = SignalId::none;
            l.room_for = TrainId::none;
        }
        return l;
    }

    // ... and no farther than its driver was told to run.
    [[nodiscard]] Look look(const Train& t) const {
        Look l = bodies_ahead(t);
        if (t.order_mm > 0 && (l.stop == nowhere || t.order_mm < l.stop)) {
            l.stop = t.order_mm;
            l.behind = SignalId::none;
        }
        return l;
    }

    // The shunting signal a move has run behind: it stands at the joint where the move came into this
    // section, facing back (the signal that brings the move back, М3 for «Ч5 → за М3»). Not on a
    // station track: a move onto a track runs along it. `dir`: the move's way past the joint.
    [[nodiscard]] SignalId back_signal(std::uint32_t entry_node, int dir, std::uint32_t edge) const {
        if (!section_of(edge).track.empty()) return SignalId::none;
        const auto sig = in.signal_at(entry_node, -dir);
        return sig != SignalId::none && in.at(sig).kind == SignalKind::shunt ? sig : SignalId::none;
    }

    // Where a shunting move stands goes by the switches' sections: a throat's part with no switch
    // (Section::plain) is a piece of the one it was cut off, of two the one the move comes from. Going dir
    // from an edge to the next: do both lie in one section so taken?
    [[nodiscard]] bool one_place(const std::uint32_t from, const std::uint32_t to, const int dir) const {
        const auto a = in.edges[from].section, b = in.edges[to].section;
        if (a == b) return true;
        const auto signalled = [&](const std::uint32_t node) { return in.signal_at(node, dir) != SignalId::none || in.signal_at(node, -dir) != SignalId::none; };
        const bool into = in.at(b).plain();
        if (in.at(a).plain() == into || in.at(into ? a : b).switches.empty() || signalled(in.far_node(from, dir))) return false;
        if (into) return true;
        // Out of such a part: the switch's own where the part begins at a signal or a buffer.
        auto edge = from;
        int back = -dir;
        for (int steps = 0; steps < 16; ++steps) {
            const auto node = in.far_node(edge, back);
            const auto prev = next_edge(edge, back);
            if (prev == no_edge || in.edges[prev].section != a) return prev == no_edge || signalled(node);
            edge = prev;
        }
        return false;
    }

    // The room a move standing behind that signal leaves between its tail and the signal (rules 15): the
    // shunting moves on their way in after it, each with its length and the 10 m a train stands before
    // another. They are looked for back along the track from its tail, over the joints a shunting move may
    // pass toward it now: those that stand behind it already, and the one a route has been set for. The last
    // of them is named for the protocol. Cars, a train turned round or one that runs by the train signals
    // come in after nobody, and nothing comes in past them.
    [[nodiscard]] std::pair<std::int64_t, TrainId> room_behind(const Train& t) const {
        std::pair<std::int64_t, TrainId> room{0, TrainId::none};
        std::uint32_t e = t.edges.back();
        int dir = way_on(t, t.edges.size() - 1); // over e
        std::int64_t tail = span(t, t.edges.size() - 1).lo; // along e the way it runs: what lies behind it is before that
        std::int64_t back = 0;
        for (int steps = 0; steps < 64 && back < look_ahead_mm; ++steps) {
            const Train* after = nullptr;
            bool follows = false; // it runs the same way
            std::int64_t nose = -1;
            for (const auto& o : trains) {
                if (o.id == t.id) continue;
                for (std::size_t i = 0; i < o.edges.size(); ++i) {
                    if (o.edges[i] != e) continue;
                    const auto s = span(o, i);
                    const bool same = way_on(o, i) == dir;
                    const std::int64_t front = same ? s.hi : length(e) - s.lo;
                    if (s.hi > s.lo && front <= tail && front > nose) {
                        nose = front;
                        after = &o;
                        follows = same;
                    }
                }
            }
            if (after) {
                if (!follows || !after->loco || !after->shunting) break;
                room.first += after->length_mm + body_gap;
                room.second = after->id;
                e = after->edges.back();
                dir = way_on(*after, after->edges.size() - 1);
                tail = span(*after, after->edges.size() - 1).lo;
                continue;
            }
            const auto node = in.far_node(e, -dir);
            int behind = -dir;
            const auto prev = next_edge(e, behind);
            int on = -behind;
            if (prev == no_edge || next_edge(prev, on) != e || !shunting_way(prev, e)) break;
            if (const auto sig = in.signal_at(node, dir); sig != SignalId::none && stops(t, sig)) break;
            back += length(e);
            e = prev;
            dir = -behind;
            tail = length(e);
        }
        return room;
    }

    [[nodiscard]] Look signals_ahead(const Train& t) const {
        Look l;
        const auto* stop = pending(t);
        std::uint32_t e = t.edges.front();
        int dir = t.dir; // over e
        std::int64_t dist = length(e) - t.head_mm;
        // Where the section of e begins, from the head (behind it: negative).
        std::int64_t entered = -static_cast<std::int64_t>(t.head_mm);
        std::uint32_t back = e;
        int came = dir; // over `back`
        for (std::size_t i = 1; i < t.edges.size() && one_place(t.edges[i], back, way_on(t, i)); ++i) {
            back = t.edges[i];
            came = way_on(t, i);
            entered -= length(back);
        }
        // The joint it came into that section by, and where it is from the head. With the tail in the
        // section too, the joint is past the train's own edges: found along the track.
        std::int64_t begun = entered;
        std::uint32_t entry = in.far_node(back, -came);
        if (back == t.edges.back())
            for (int k = 0; k < 16; ++k) {
                int behind = -came;
                const auto prev = next_edge(back, behind);
                if (prev == no_edge || !one_place(prev, back, -behind)) break;
                back = prev;
                came = -behind;
                begun -= length(prev);
                entry = in.far_node(prev, -came);
            }
        bool here = true; // still in the section the head is in
        for (int steps = 0; steps < 64 && dist - length(e) < look_ahead_mm; ++steps) {
            const auto node = in.far_node(e, dir);
            int past = dir; // over `next`
            const auto next = next_edge(e, past);
            // The stop of its timetable: at the far end of the receiving track, by its exit signal.
            if (stop && stop_track(t, *stop, e, dir) && (next == no_edge || in.edges[next].section != in.edges[e].section)) {
                l.stop = std::max<std::int64_t>(0, dist - signal_margin);
                return l;
            }
            const auto sig = in.signal_at(node, dir);
            const bool closed = sig != SignalId::none && stops(t, sig);
            // A shunting move that ends its way in a section it came into past a shunting signal facing
            // back stands right behind that signal, its tail 3 m past the joint (rules 7): there it is
            // turned round and brought back by that signal. The testers (2026-12-19): М5 sent behind М3
            // ran on along НП to the entry signal, was stopped by hand («Стоять») as soon as its mark
            // stood on НП, its tail 3 m short of М3, and no route from М3 could be set. Rules 6 took it
            // to 15 m before the section's far joint. That place is where it stands with no word to its driver
            // and nobody after it (rules 15, the testers of 2026-12-24: a second engine sent behind М3 stood
            // across it, and the first one took no order to run on): a move that comes in after it is left its
            // room, and the driver's order runs on past that place, as far as the way itself lets it.
            const bool told = t.order_mm > 0 && !t.held;
            if (t.shunting && !told && (closed || next == no_edge || !shunting_way(e, next))) {
                if (const auto behind = back_signal(entry, came, e); behind != SignalId::none) {
                    const auto least = closed ? signal_margin : next == no_edge ? end_margin : joint_margin;
                    // Held it stands where it is: it makes room for nobody.
                    const auto [room, after] = t.held ? std::pair<std::int64_t, TrainId>{0, TrainId::none} : room_behind(t);
                    l.stop = std::max<std::int64_t>(0, dist - std::max<std::int64_t>(least, dist - begun - t.length_mm - tail_clear - room));
                    l.behind = behind;
                    if (here) l.room_for = after;
                    return l;
                }
            }
            if (sig != SignalId::none) {
                if (closed) {
                    l.stop = std::max<std::int64_t>(0, dist - signal_margin);
                    return l;
                }
                if (l.call == nowhere && world.state().signals[ix(sig)].shown == Aspect::invitation) l.call = dist;
            }
            if (next == no_edge) {
                if (!line_end(e)) l.stop = std::max<std::int64_t>(0, dist - end_margin);
                return l;
            }
            // The end of a shunting route with no signal of its own: before the next section's joint, and
            // near enough to it for the whole train to stand in the route's last section, where it fits
            // there (rules 6). The testers (2026-12-18): М5 sent behind М1 stood with its tail before the
            // signal, on the throat's section, and no route from М1 could bring it back. A train longer
            // than the section stands at the joint ahead with its tail in the throat, for all to see.
            if (t.shunting && !shunting_way(e, next)) {
                const auto margin = std::clamp<std::int64_t>(dist - entered - t.length_mm - tail_clear, joint_margin, signal_margin);
                l.stop = std::max<std::int64_t>(0, dist - margin);
                return l;
            }
            if (l.slow == nowhere && minus_way(next)) l.slow = dist;
            if (!one_place(e, next, dir)) {
                here = false;
                entered = dist;
                begun = dist;
                entry = node;
                came = past;
            }
            dist += length(next);
            e = next;
            dir = past;
        }
        return l;
    }

    void graph(GraphEvent::Kind kind, const Train& t, StationId station, std::int64_t at, const std::string& track = {}) {
        GraphEvent g;
        g.kind = kind;
        g.tick = world.state().tick + 1; // the tick this step makes
        g.train = t.id;
        g.number = t.number;
        g.train_kind = t.kind;
        g.dir = t.dir;
        g.station = station;
        g.track = track;
        g.at_mm = at;
        out.graph.push_back(std::move(g));
    }

    // --- The line's speeds and grades (a scenario with `dynamics`)

    // The lowest limit over the train's length and the mean grade under it.
    [[nodiscard]] Simulator::Under under(const Train& t) const {
        Simulator::Under u;
        if (!profile || t.edges.empty() || t.length_mm <= 0) return u;
        std::int64_t rise = 0;
        std::int64_t left = t.length_mm;
        for (std::size_t i = 0; i < t.edges.size() && left > 0; ++i) {
            const auto e = t.edges[i];
            const std::int64_t len = length(e);
            // The body's part on this edge, the way the train runs, then from the edge's a.
            const std::int64_t hi = i == 0 ? t.head_mm : len;
            const std::int64_t lo = std::max<std::int64_t>(0, hi - left);
            left -= hi - lo;
            const int dir = way_on(t, i);
            const std::int64_t from = dir > 0 ? lo : len - hi, to = dir > 0 ? hi : len - lo;
            const auto limit = profile->limit_over(e, from, to, dir, t.kind);
            if (limit > 0 && (u.limit_mm_s == 0 || limit < u.limit_mm_s)) u.limit_mm_s = limit;
            rise += profile->rise_over(e, from, to) * (dir > 0 ? 1 : -1);
        }
        u.grade_ppm = static_cast<std::int32_t>(rise / t.length_mm);
        return u;
    }

    // The most it may run at now for the lower limits ahead, the way the switches lie.
    [[nodiscard]] std::int32_t cap_ahead(const Train& t, std::int32_t v, std::int32_t brake) const {
        std::int32_t cap = timetables::no_cap;
        if (!profile) return cap;
        const std::int64_t margin = v / tps + 300;
        const std::int64_t reach = timetables::braking_distance(v, 0, brake) + margin;
        std::uint32_t e = t.edges.front();
        int dir = t.dir;
        std::int64_t base = 0; // from the head to where the walk stands on e
        std::int64_t from = dir > 0 ? t.head_mm : length(e) - t.head_mm;
        for (int steps = 0; steps < 64 && base <= reach; ++steps) {
            const std::int64_t len = length(e);
            profile->limits_ahead(e, from, static_cast<std::int32_t>(len), dir, t.kind, [&](std::int64_t away, std::int32_t limit) {
                const std::int64_t dist = base + away;
                if (dist <= 0 || dist > reach || limit <= 0 || limit >= v) return;
                cap = std::min(cap, timetables::speed_for(dist - margin, limit, brake));
            });
            base += dir > 0 ? len - from : from;
            const auto next = next_edge(e, dir);
            if (next == no_edge) break;
            e = next;
            from = dir > 0 ? 0 : length(e);
        }
        return cap;
    }

    void trim(Train& t) const {
        std::int64_t behind = static_cast<std::int64_t>(t.length_mm) - t.head_mm;
        std::size_t keep = 1;
        while (behind > 0 && keep < t.edges.size()) {
            behind -= length(t.edges[keep]);
            ++keep;
        }
        t.edges.resize(keep);
    }

    // Held («Стоять») with its head already behind the shunting signal its way ends at and not yet at
    // the place it would stand at by itself, its tail 3 m past that signal: the move first pulls on to
    // that place and stands there (rules 7; before, it stood at once, across the signal's joint). 300 mm:
    // within that of its place a train stands (move()).
    [[nodiscard]] bool clearing(const Train& t, const Look& ahead) const {
        return t.held && t.shunting && ahead.behind != SignalId::none && ahead.stop != nowhere && ahead.stop > 300 &&
               ahead.stop <= static_cast<std::int64_t>(t.length_mm) + tail_clear;
    }

    void move(Train& t, Tick now) {
        if (t.edges.empty()) return;
        if (!t.loco) return; // cars with no locomotive stand
        const bool was_moving = t.speed_mm_s > 0;
        const auto* stop = pending(t);
        // A stop on the timetable: it stands on the receiving track for its time, then the stop is done.
        if (stop && !was_moving && stop_track(t, *stop, t.edges.front(), t.dir)) {
            if (!t.dwelling) {
                t.dwelling = true;
                t.dwell_until = now + stop->dwell_ticks;
            } else if (now >= t.dwell_until && now >= stop->depart_tick) {
                t.dwelling = false;
                t.dwell_until = 0;
                const bool ended = stop->end;
                const auto station = stop->station;
                for (auto& s : t.stops)
                    if (!s.done) {
                        s.done = true;
                        break;
                    }
                // Its run ends here: the train is taken off the line.
                if (ended) {
                    note(JournalKind::event, station, trf("train %s has ended its run at %s and is taken off the line", t.number.c_str(), in.at(station).name.c_str()));
                    graph(GraphEvent::Kind::left, t, station, in.at(station).at_mm, section_of(t.edges.front()).track);
                    leaving.push_back(t.id);
                    return;
                }
            }
        }
        auto ahead = look(t);
        if ((t.held && !clearing(t, ahead)) || t.dwelling) ahead.stop = 0;

        std::int32_t limit = t.vmax_mm_s;
        if (t.shunting) limit = std::min(limit, mm_s(25));
        if (t.restricted) limit = std::min(limit, mm_s(20));
        const std::int32_t diverging = mm_s(40);
        for (const auto e : t.edges)
            if (minus_way(e)) limit = std::min(limit, diverging);

        std::int64_t v = t.speed_mm_s;
        const std::int64_t creeping = mm_s(20);
        if (t.dynamic) {
            // As a train runs: by its own strength, under the line's limits, on its grades.
            const auto here = under(t);
            if (here.limit_mm_s > 0) limit = std::min(limit, here.limit_mm_s);
            const std::int32_t brake = timetables::planned_braking(t.dyn, here.grade_ppm);
            const std::int64_t margin = v / tps + 300;
            std::int32_t cap = cap_ahead(t, static_cast<std::int32_t>(v), brake);
            if (ahead.stop != nowhere) cap = std::min(cap, timetables::speed_for(ahead.stop - margin, 0, brake));
            if (ahead.slow != nowhere) cap = std::min(cap, timetables::speed_for(ahead.slow - margin, diverging, brake));
            if (ahead.call != nowhere) cap = std::min(cap, timetables::speed_for(ahead.call - margin, static_cast<std::int32_t>(creeping), brake));
            v = timetables::next_speed(t.dyn, static_cast<std::int32_t>(v), {limit, here.grade_ppm, cap});
        } else {
            const auto braking = [&](std::int64_t to) { return (v * v - to * to) / (2 * brake_mm_s2); };
            const bool slow_ahead = ahead.slow != nowhere && v > diverging && ahead.slow <= braking(diverging) + v / tps + 300;
            const bool call_ahead = ahead.call != nowhere && v > creeping && ahead.call <= braking(creeping) + v / tps + 300;
            if (ahead.stop != nowhere && ahead.stop <= braking(0) + v / tps + 300) v = std::max<std::int64_t>(0, v - brake_step);
            else if (v > limit) v = std::max<std::int64_t>(limit, v - brake_step);
            else if (call_ahead) v = std::max<std::int64_t>(creeping, v - brake_step);
            else if (slow_ahead) v = std::max<std::int64_t>(diverging, v - brake_step);
            else v = std::min<std::int64_t>(limit, v + accel_step);
        }
        std::int64_t step = v / tps;
        // A signal closed right before it: it stands at the signal (the model has no overrun).
        if (ahead.stop != nowhere && step >= ahead.stop) {
            step = ahead.stop;
            v = 0;
        }
        t.speed_mm_s = static_cast<std::int32_t>(v);

        const auto before = at_mm(t);
        const auto ran = t.dir;
        bool left = false;
        const std::int64_t asked = step;
        std::int64_t lost = 0; // of the step, at the end of the track
        while (step > 0) {
            const auto e = t.edges.front();
            const std::int64_t rest = length(e) - t.head_mm;
            if (step < rest) {
                t.head_mm += static_cast<std::int32_t>(step);
                break;
            }
            step -= rest;
            const auto node = in.far_node(e, t.dir);
            int past = t.dir;
            const auto next = next_edge(e, past);
            if (next == no_edge) {
                t.head_mm = length(e);
                lost = step;
                if (line_end(e)) left = true;
                else t.speed_mm_s = 0;
                break;
            }
            if (const auto sig = in.signal_at(node, t.dir); sig != SignalId::none && in.at(sig).kind != SignalKind::shunt)
                t.restricted = world.state().signals[ix(sig)].shown == Aspect::invitation;
            // Trailing a switch that lies the other way: it is run through.
            if (const auto sw = in.nodes[node].sw; sw != SwitchId::none) {
                const auto& def = in.at(sw);
                if ((e == def.plus || e == def.minus) && (e == def.minus) != world.state().switches[ix(sw)].minus && trailed.insert(sw).second)
                    note(JournalKind::alarm, def.station, trf("train %s has run through switch %s", t.number.c_str(), def.number.c_str()));
            }
            t.edges.insert(t.edges.begin(), next);
            t.head_mm = 0;
            t.dir = static_cast<std::int8_t>(past);
            // A block signal passed on a stretch (inside a station the thread has the station's own events).
            if (in.edges[next].section != in.edges[e].section && in.at(in.edges[next].section).kind == SectionKind::block &&
                in.at(in.edges[e].section).kind == SectionKind::block)
                graph(GraphEvent::Kind::passed, t, StationId::none, in.nodes[node].at_mm);
        }
        trim(t);
        if (left) {
            graph(GraphEvent::Kind::left, t, StationId::none, at_mm(t));
            leaving.push_back(t.id);
            return;
        }
        const auto after = at_mm(t);
        // A station's axis passed without a stop there (its way along the line is told by one direction).
        for (std::size_t i = 0; i < in.stations.size() && t.dir == ran; ++i) {
            const auto axis = in.stations[i].at_mm;
            const bool crossed = t.dir > 0 ? (before < axis && axis <= after) : (after <= axis && axis < before);
            const auto station = static_cast<StationId>(i);
            if (!crossed || t.last_station == station) continue;
            if (stop && stop->station == station) continue; // it will arrive there
            t.last_station = station;
            graph(GraphEvent::Kind::passed, t, station, axis, section_of(t.edges.front()).track);
        }
        const bool moving = t.speed_mm_s > 0;
        if (!was_moving && moving && ahead.room_for != TrainId::none) {
            const auto newcomer = std::find_if(trains.begin(), trains.end(), [&](const Train& o) { return o.id == ahead.room_for; });
            if (newcomer != trains.end())
                note(JournalKind::event, station_of(t), trf("train %s runs on to leave room for train %s", t.number.c_str(), newcomer->number.c_str()));
        }
        // The driver's order: so far and no farther, then it stands held.
        if (t.order_mm > 0) {
            t.order_mm = static_cast<std::int32_t>(std::max<std::int64_t>(0, t.order_mm - (asked - lost)));
            if (t.order_mm <= touch && !moving) {
                t.order_mm = 0;
                t.held = true;
                note(JournalKind::event, station_of(t), trf("train %s has run as far as it was told and stands", t.number.c_str()));
            }
        }
        // The shunter's report: it has stopped before cars or another train.
        if (was_moving && !moving && !t.coupling) {
            if (const auto now_ahead = bodies_ahead(t); now_ahead.body != nowhere && now_ahead.body <= body_gap + 2 * touch) {
                const auto other = std::find_if(trains.begin(), trains.end(), [&](const Train& o) { return o.id == now_ahead.body_train; });
                if (other != trains.end()) {
                    const int metres = static_cast<int>((now_ahead.body + 500) / 1000);
                    note(JournalKind::event, station_of(t),
                         other->loco ? trf("train %s has stopped before train %s: %d m to it", t.number.c_str(), other->number.c_str(), metres)
                                     : trf("train %s has stopped before cars %s: %d m to them", t.number.c_str(), other->number.c_str(), metres));
                }
            }
        }
        if (was_moving && !moving) {
            const auto& sec = section_of(t.edges.front());
            const auto station = sec.kind == SectionKind::track ? sec.station : StationId::none;
            if (station != StationId::none) t.last_station = station;
            t.stood = true;
            graph(GraphEvent::Kind::arrived, t, station, station != StationId::none ? in.at(station).at_mm : after, sec.track);
        } else if (!was_moving && moving && t.stood) {
            const auto& sec = section_of(t.edges.front());
            const auto station = sec.kind == SectionKind::track ? sec.station : StationId::none;
            t.stood = false;
            graph(GraphEvent::Kind::departed, t, station, station != StationId::none ? in.at(station).at_mm : before, sec.track);
        }
    }

    // --- Trains coming and going

    [[nodiscard]] bool place(const TrainPlan& plan) {
        Train t;
        t.number = plan.number;
        t.kind = plan.kind;
        t.dir = plan.dir;
        t.length_mm = plan.length_m * 1000;
        t.vmax_mm_s = mm_s(plan.speed_kmh);
        t.held = plan.held;
        t.shunting = plan.kind == 3;
        for (const auto& s : plan.stops) {
            const auto station = in.station(s.station);
            if (station == StationId::none || s.pass) continue; // a pass is its plan's alone
            Train::Stop stop{station, s.dwell_s * static_cast<std::uint32_t>(tps), false};
            if (s.depart_s > 0) stop.depart_tick = static_cast<Tick>(s.depart_s) * tps;
            stop.end = s.end;
            stop.technical = s.technical;
            t.stops.push_back(stop);
        }
        if (dynamics && plan.loco) {
            t.dynamic = true;
            const auto category = static_cast<timetables::Category>(std::min<std::uint8_t>(plan.kind, 4));
            t.dyn = timetables::dynamics_of(category, {plan.length_m, plan.cars, plan.mass_t, plan.power_kw, plan.speed_kmh});
        }
        // Its cars, when the plan counts them.
        t.loco = plan.loco;
        if (plan.cars > 0 || !plan.loco) {
            t.cars = plan.cars > 0 ? plan.cars : std::max<std::int32_t>(1, t.length_mm / car_mm);
            t.cars_mm = plan.loco ? t.length_mm - std::min(t.length_mm, loco_mm) : t.length_mm;
            if (t.cars_mm <= 0) t.cars = 0, t.cars_mm = 0;
        }
        if (!t.loco) {
            if (plan.where.empty()) {
                note(JournalKind::alarm, StationId::none, trf("cars %s with no locomotive are put on a section only", plan.number.c_str()));
                return true; // dropped
            }
            t.kind = 3;
            t.held = false;
            t.shunting = false;
            t.stops.clear();
        }
        const auto& st = world.state();
        if (!plan.where.empty()) {
            const auto sec = in.section(plan.where);
            if (sec == SectionId::none || in.at(sec).edges.empty()) {
                note(JournalKind::alarm, StationId::none, trf("train %s: no section «%s» on this line", plan.number.c_str(), plan.where.c_str()));
                return true; // dropped
            }
            if (st.sections[ix(sec)].occupancy != Occupancy::free) return false;
            // On its longest piece, the head by the far end.
            std::uint32_t edge = in.at(sec).edges.front();
            for (const auto e : in.at(sec).edges)
                if (length(e) > length(edge)) edge = e;
            t.edges = {edge};
            t.head_mm = static_cast<std::int32_t>(std::max<std::int64_t>(0, length(edge) - signal_margin));
            t.stood = true;
            if (in.at(sec).kind == SectionKind::track) t.last_station = in.at(sec).station;
        } else {
            // From the line's end, by the track that runs its way.
            std::uint32_t edge = no_edge;
            for (std::size_t i = 0; i < in.stretches.size() && edge == no_edge; ++i) {
                const auto& stretch = in.stretches[i];
                if ((plan.dir > 0 ? stretch.a : stretch.b) != StationId::none) continue;
                for (std::size_t k = 0; k < stretch.tracks.size(); ++k) {
                    const auto& track = stretch.tracks[k];
                    if (track.normal_dir != plan.dir || track.sections.empty()) continue;
                    if (st.stretches[i][k].dir != plan.dir) continue;
                    const auto first = plan.dir > 0 ? track.sections.front() : track.sections.back();
                    if (st.sections[ix(first)].occupancy != Occupancy::free) return false;
                    edge = in.at(first).edges.front();
                    break;
                }
            }
            if (edge == no_edge) return false;
            t.edges = {edge};
            t.head_mm = 0;
            t.speed_mm_s = std::min(t.vmax_mm_s, mm_s(40));
        }
        t.id = static_cast<TrainId>(next_train++);
        if (t.loco) graph(GraphEvent::Kind::appeared, t, t.last_station, at_mm(t), section_of(t.edges.front()).track);
        trains.push_back(std::move(t));
        return true;
    }

    void arrivals(Tick now) {
        for (std::size_t i = 0; i < waiting.size();) {
            if (static_cast<Tick>(waiting[i].at_s) * tps > now) break;
            if (place(waiting[i])) waiting.erase(waiting.begin() + static_cast<std::ptrdiff_t>(i));
            else ++i;
        }
    }

    void reverse(Train& t) {
        std::int64_t behind = static_cast<std::int64_t>(t.length_mm) - t.head_mm;
        std::int32_t head = 0;
        if (t.edges.size() == 1) {
            head = static_cast<std::int32_t>(std::clamp<std::int64_t>(length(t.edges.front()) + behind, 0, length(t.edges.front())));
        } else {
            std::size_t i = 1;
            while (i + 1 < t.edges.size() && behind > length(t.edges[i])) {
                behind -= length(t.edges[i]);
                ++i;
            }
            t.edges.resize(i + 1);
            head = static_cast<std::int32_t>(std::clamp<std::int64_t>(behind, 0, length(t.edges.back())));
        }
        t.dir = static_cast<std::int8_t>(-way_on(t, t.edges.size() - 1));
        std::reverse(t.edges.begin(), t.edges.end());
        t.head_mm = head;
        t.speed_mm_s = 0;
        t.restricted = false;
        if (t.loco) t.ahead = t.cars - t.ahead; // the cars that were behind the locomotive are before it now
        // The length now lies behind the new head.
        std::int64_t have = t.head_mm;
        for (std::size_t k = 1; k < t.edges.size(); ++k) have += length(t.edges[k]);
        if (have < t.length_mm && t.edges.size() == 1) t.head_mm = static_cast<std::int32_t>(std::min<std::int64_t>(length(t.edges.front()), t.length_mm));
    }

    // --- Cars: left standing, and coupled to

    [[nodiscard]] StationId station_of(const Train& t) const { return t.edges.empty() ? StationId::none : section_of(t.edges.front()).station; }

    // The place `back` behind a train's head: which of its edges, and how far along it.
    [[nodiscard]] std::pair<std::size_t, std::int32_t> point(const Train& t, std::int64_t back) const {
        std::int64_t pos = static_cast<std::int64_t>(t.head_mm) - back;
        std::size_t i = 0;
        while (pos < 0 && i + 1 < t.edges.size()) {
            ++i;
            pos += length(t.edges[i]);
        }
        return {i, static_cast<std::int32_t>(std::max<std::int64_t>(0, pos))};
    }

    [[nodiscard]] std::string cut_name() {
        for (;;) {
            std::string name = "В" + std::to_string(next_cut++);
            const bool waits = std::any_of(waiting.begin(), waiting.end(), [&](const TrainPlan& p) { return p.number == name; });
            if (!waits && !train_numbered(name)) return name;
        }
    }

    // So many cars of a standing train stay where they are, as cars with no locomotive: those at its
    // head or those at its tail. The train is the rest.
    [[nodiscard]] Train uncouple(Train& t, const Consist& c, std::int32_t n, bool at_head) {
        const std::int32_t cut_mm = n == c.cars ? c.cars_mm : c.cars_mm / c.cars * n;
        Train cut;
        cut.id = static_cast<TrainId>(next_train++);
        cut.number = cut_name();
        cut.kind = 3;
        cut.dir = t.dir;
        cut.length_mm = cut_mm;
        cut.vmax_mm_s = t.vmax_mm_s;
        cut.loco = false;
        cut.cars = n;
        cut.cars_mm = cut_mm;
        cut.stood = true;
        if (at_head) {
            // The cars keep the head; the train's is where they end.
            cut.edges = t.edges;
            cut.head_mm = t.head_mm;
            const auto [i, mm] = point(t, cut_mm);
            t.dir = static_cast<std::int8_t>(way_on(t, i));
            t.edges.erase(t.edges.begin(), t.edges.begin() + static_cast<std::ptrdiff_t>(i));
            t.head_mm = mm;
            t.length_mm -= cut_mm;
        } else {
            const auto [i, mm] = point(t, static_cast<std::int64_t>(t.length_mm) - cut_mm);
            cut.dir = static_cast<std::int8_t>(way_on(t, i));
            cut.edges.assign(t.edges.begin() + static_cast<std::ptrdiff_t>(i), t.edges.end());
            cut.head_mm = mm;
            t.length_mm -= cut_mm;
        }
        trim(cut);
        trim(t);
        t.cars = c.cars - n;
        t.cars_mm = t.cars > 0 ? c.cars_mm - cut_mm : 0;
        t.ahead = at_head ? c.ahead - n : c.ahead;
        t.coupling = false;
        return cut;
    }

    // Do the cars before the train's head lie its way?
    [[nodiscard]] bool lies_along(const Train& t, const Train& cut) const {
        auto e = t.edges.front();
        int dir = t.dir;
        for (int steps = 0; steps < 64 && e != no_edge; ++steps) {
            for (std::size_t i = 0; i < cut.edges.size(); ++i)
                if (cut.edges[i] == e) return way_on(cut, i) == dir;
            e = next_edge(e, dir);
        }
        return cut.dir == t.dir;
    }

    // The train has run up to cars standing before its head: one train from now on, the cars first.
    void join(Train& t, Train cut) {
        if (!lies_along(t, cut)) reverse(cut);
        const auto mine = consist(t);
        std::vector<std::uint32_t> edges = cut.edges;
        for (const auto e : t.edges)
            if (edges.back() != e) edges.push_back(e);
        t.edges = std::move(edges);
        t.dir = cut.dir;
        t.head_mm = cut.head_mm;
        t.length_mm += cut.length_mm;
        t.cars = mine.cars + cut.cars;
        t.cars_mm = mine.cars_mm + cut.cars_mm;
        t.ahead = mine.ahead + cut.cars;
        t.coupling = false;
        t.speed_mm_s = 0;
        trim(t);
    }

    // The trains told to couple that stand at the cars.
    void couplings() {
        for (std::size_t i = 0; i < trains.size(); ++i) {
            if (!trains[i].coupling || trains[i].speed_mm_s != 0 || trains[i].edges.empty()) continue;
            const auto ahead = look(trains[i]);
            if (ahead.body == nowhere || ahead.body > touch) continue;
            const auto other = std::find_if(trains.begin(), trains.end(), [&](const Train& o) { return o.id == ahead.body_train; });
            if (other == trains.end()) continue;
            Train& t = trains[i];
            if (other->loco) {
                t.coupling = false;
                note(JournalKind::alarm, station_of(t), trf("train %s does not couple to train %s: that one has its own locomotive", t.number.c_str(), other->number.c_str()));
                continue;
            }
            const Train cut = *other;
            join(t, cut);
            note(JournalKind::event, station_of(t), trf("train %s is coupled to cars %s: %d car(s) in it now", t.number.c_str(), cut.number.c_str(), static_cast<int>(t.cars)));
            const auto kept = t.id;
            std::erase_if(trains, [&](const Train& o) { return o.id == cut.id; });
            // The places moved: on from the train that coupled.
            for (i = 0; i < trains.size() && trains[i].id != kept; ++i) {}
        }
    }

    // --- The scenario's tasks

    [[nodiscard]] bool holds(const Task& k) const {
        const auto& st = world.state();
        const auto within = [&](const Train& t, SectionId sec) {
            return !t.edges.empty() && std::all_of(t.edges.begin(), t.edges.end(), [&](std::uint32_t e) { return in.edges[e].section == sec; });
        };
        if (!k.cars_on.empty()) {
            const auto sec = in.section(k.cars_on);
            std::int32_t count = 0;
            for (const auto& t : trains)
                if (!t.loco && within(t, sec)) count += t.cars;
            if (sec == SectionId::none || count < std::max<std::int32_t>(1, k.cars)) return false;
        }
        if (!k.gone.empty()) {
            const auto is = [&](const auto& t) { return t.number == k.gone; };
            if (std::any_of(trains.begin(), trains.end(), is) || std::any_of(waiting.begin(), waiting.end(), is)) return false;
        }
        if (!k.free.empty()) {
            const auto sec = in.section(k.free);
            if (sec == SectionId::none || st.sections[ix(sec)].occupancy != Occupancy::free) return false;
        }
        if (!k.train.empty()) {
            const auto t = std::find_if(trains.begin(), trains.end(), [&](const Train& o) { return o.number == k.train; });
            if (t == trains.end() || t->speed_mm_s != 0 || !within(*t, in.section(k.train_on))) return false;
        }
        return true;
    }

    // After a tick: the tasks that have just come true are done, each once, with a line in the protocol.
    void tasks_after() {
        const auto now = world.state().tick;
        for (std::size_t i = 0; i < tasks.size(); ++i) {
            const Task& k = tasks[i];
            if (tasks_done[i] != 0) continue;
            if (k.after > 0 && (static_cast<std::size_t>(k.after) > tasks.size() || tasks_done[static_cast<std::size_t>(k.after) - 1] == 0)) continue;
            if (!holds(k)) continue;
            tasks_done[i] = now;
            const bool late = k.by_s != 0 && start_s + static_cast<std::int64_t>(now / tps) > k.by_s;
            JournalEntry e;
            e.kind = JournalKind::event;
            e.role = Role::server;
            e.tick = now;
            e.text = late ? trf("Simulator: task %d is done later than asked: %s", static_cast<int>(i + 1), k.text.c_str())
                          : trf("Simulator: task %d is done: %s", static_cast<int>(i + 1), k.text.c_str());
            out.world.journal.push_back(std::move(e));
        }
    }

    // --- The menu's actions

    void apply(const SimAction& a) {
        using K = SimAction::Kind;
        StationId station = StationId::none;
        JournalKind kind = JournalKind::event;
        const auto missing = [&] { note(JournalKind::alarm, StationId::none, trf("nothing named «%s» on this line", a.object.c_str())); };
        switch (a.kind) {
        case K::false_occupancy: {
            const auto id = in.section(a.object);
            if (id == SectionId::none) return missing();
            if (a.on) false_occ.insert(id);
            else false_occ.erase(id);
            station = in.at(id).station;
            kind = a.on ? JournalKind::alarm : JournalKind::event;
            break;
        }
        case K::switch_control:
        case K::run_through:
        case K::repair_switch: {
            const auto id = in.sw(a.object);
            if (id == SwitchId::none) return missing();
            if (a.kind == K::switch_control) {
                if (a.on) lost.insert(id);
                else lost.erase(id);
            } else if (a.kind == K::run_through) {
                trailed.insert(id);
            } else {
                trailed.erase(id);
            }
            station = in.at(id).station;
            kind = a.kind == K::repair_switch || (a.kind == K::switch_control && !a.on) ? JournalKind::event : JournalKind::alarm;
            break;
        }
        case K::lamp_fault: {
            const auto id = in.signal(a.object);
            if (id == SignalId::none) return missing();
            if (a.lamp == LampFault::none) lamps.erase(id);
            else lamps[id] = a.lamp;
            station = in.at(id).station;
            kind = a.lamp == LampFault::none ? JournalKind::event : JournalKind::alarm;
            break;
        }
        case K::link:
            link = a.on;
            kind = a.on ? JournalKind::event : JournalKind::alarm;
            break;
        case K::add_train: {
            TrainPlan plan = a.train;
            plan.at_s = static_cast<std::uint32_t>(world.state().tick / tps);
            plans.push_back(plan);
            waiting.insert(waiting.begin(), std::move(plan));
            break;
        }
        case K::remove_train: {
            const auto before = trains.size() + waiting.size();
            std::erase_if(trains, [&](const Train& t) { return t.number == a.number; });
            std::erase_if(waiting, [&](const TrainPlan& t) { return t.number == a.number; });
            if (before == trains.size() + waiting.size()) return note(JournalKind::alarm, StationId::none, trf("no train %s on the line", a.number.c_str()));
            break;
        }
        case K::hold_train:
        case K::reverse_train:
        case K::shunting_train:
        case K::couple_train:
        case K::order_train:
        case K::uncouple_train: {
            auto* t = train_numbered(a.number);
            if (!t) return note(JournalKind::alarm, StationId::none, trf("no train %s on the line", a.number.c_str()));
            if (!t->loco) return note(JournalKind::alarm, station_of(*t), trf("cars %s stand with no locomotive: no command is for them", a.number.c_str()));
            if (a.kind == K::couple_train) {
                station = station_of(*t);
                t->coupling = a.on;
                break;
            }
            if (a.kind == K::order_train) {
                station = station_of(*t);
                if (a.cars <= 0) {
                    t->order_mm = 0;
                    break;
                }
                // A car's length: of its own cars, or 14 m.
                const auto c = consist(*t);
                t->order_mm = (c.cars > 0 ? c.cars_mm / c.cars : car_mm) * std::min<std::int32_t>(a.cars, 200);
                t->held = false;
                note(kind, station, describe(a));
                // Nowhere to go now (a closed signal, the end of its way, a train or cars): the order stands till
                // the way opens, and its driver says so.
                if (const auto way = bodies_ahead(*t); way.stop != nowhere && way.stop <= 2 * touch)
                    note(JournalKind::event, station, trf("train %s has nowhere to run yet: the order waits", t->number.c_str()));
                return;
            }
            if (a.kind == K::uncouple_train) {
                station = station_of(*t);
                if (t->speed_mm_s != 0) return note(JournalKind::alarm, station, trf("train %s must stand for its cars to be uncoupled", a.number.c_str()));
                const auto c = consist(*t);
                const bool at_head = a.side != 0 ? a.side == t->dir : c.cars == c.ahead;
                const auto there = at_head ? c.ahead : c.cars - c.ahead;
                if (there == 0) return note(JournalKind::alarm, station, trf("train %s has no cars at that end", a.number.c_str()));
                if (a.cars < 1 || a.cars > there)
                    return note(JournalKind::alarm, station, trf("train %s has %d car(s) at that end, not %d", a.number.c_str(), static_cast<int>(there), static_cast<int>(a.cars)));
                Train cut = uncouple(*t, c, a.cars, at_head);
                const bool right = (at_head ? t->dir : -t->dir) > 0;
                note(JournalKind::event, station,
                     right ? trf("train %s: %d car(s) uncoupled on the right, they stand as %s", a.number.c_str(), static_cast<int>(a.cars), cut.number.c_str())
                           : trf("train %s: %d car(s) uncoupled on the left, they stand as %s", a.number.c_str(), static_cast<int>(a.cars), cut.number.c_str()));
                trains.push_back(std::move(cut));
                return;
            }
            if (a.kind == K::hold_train) {
                t->held = a.on;
                if (const auto ahead = look(*t); clearing(*t, ahead) && ahead.stop > tail_clear)
                    note(JournalKind::event, in.at(ahead.behind).station,
                         trf("train %s will stand behind signal %s: its tail is still before the signal", t->number.c_str(), in.at(ahead.behind).name.c_str()));
            }
            else if (a.kind == K::shunting_train) t->shunting = a.on;
            else if (t->speed_mm_s == 0) reverse(*t);
            else return note(JournalKind::alarm, StationId::none, trf("train %s must stand to turn round", a.number.c_str()));
            break;
        }
        case K::dnc:
            if (a.section.empty()) {
                dnc = a.object;
                world.set_dnc_present(dnc != "none");
            } else {
                // One dispatch section's ДНЦ, on a line of several: a person came to it or left it.
                const auto it = std::find_if(line->sections.begin(), line->sections.end(), [&](const DispatchSection& s) { return s.name == a.section; });
                if (it == line->sections.end() || a.object == "bot")
                    return note(JournalKind::alarm, StationId::none, trf("nothing named «%s» on this line", a.section.c_str()));
                const bool on = a.object == "player";
                if (on && dnc == "bot") world.set_dnc_present(false); // the bot leaves the whole line to the people
                for (const auto id : it->stations) world.set_dnc(id, on);
                const auto& stations = world.state().stations;
                if (on) dnc = "player";
                else if (dnc == "player" && std::none_of(stations.begin(), stations.end(), [](const StationState& s) { return s.dnc; })) dnc = "none";
            }
            break;
        case K::bot_request: {
            const auto id = in.station(a.object);
            if (id == StationId::none) return missing();
            station = id;
            bot(Actor{dsp_bot_user + static_cast<std::uint32_t>(ix(id)), 0, Role::dsp}, RequestControl{id, true});
            break;
        }
        case K::set_control: {
            const auto id = in.station(a.object);
            if (id == StationId::none) return missing();
            station = id;
            world.set_control(id, a.control, a.control == Control::dsp ? a.user : 0);
            break;
        }
        case K::rules: world.set_rules(a.on); break;
        case K::compound: {
            const auto id = in.station(a.object);
            if (id == StationId::none) return missing();
            station = id;
            world.set_compound(id, a.on);
            break;
        }
        case K::hump: {
            const auto id = in.station(a.object);
            if (id == StationId::none || !in.hump_of(id)) return missing();
            station = id;
            world.set_hump(id, a.user);
            break;
        }
        }
        // A real line: a station nobody holds keeps what was set, the automation is the server's to switch on.
        if (outside && a.kind == K::set_control && a.control == Control::nobody)
            return note(kind, station, trf("station %s: nobody holds it now", a.object.c_str()));
        note(kind, station, describe(a));
    }

    // --- The bots and the automation

    // A command given by a person (not the automation, not a bot of the trainer) about a stretch's
    // direction: the automation keeps off that track for a while (rules 14, hand_hold, refusal_hold).
    void note_hand(const Command& c) {
        const auto& a = c.actor;
        if (a.role == Role::automation || (a.role == Role::dsp && a.user >= dsp_bot_user) || (a.role == Role::dnc && a.user == dnc_bot_user)) return;
        const auto fits = [&](const StretchId id, const std::uint8_t k) { return id != StretchId::none && ix(id) < in.stretches.size() && k < in.at(id).tracks.size(); };
        if (const auto* d = std::get_if<ChangeDirection>(&c.body); d && fits(d->stretch, d->track))
            hand_pending.push_back({c.id, {static_cast<std::uint16_t>(d->stretch), d->track}, false});
        else if (const auto* g = std::get_if<GiveConsent>(&c.body); g && !g->on && fits(g->stretch, g->track))
            hand_pending.push_back({c.id, {static_cast<std::uint16_t>(g->stretch), g->track}, true});
        // The same by a semi-automatic block: a consent asked or given, one refused or taken back.
        else if (const auto* b = std::get_if<SendBlockSignal>(&c.body); b && fits(b->stretch, b->track) && b->signal <= BlockSignal::withdraw)
            hand_pending.push_back({c.id, {static_cast<std::uint16_t>(b->stretch), b->track}, b->signal == BlockSignal::withdraw});
    }
    // The interlocking did them (a refused command changes nothing): the automation keeps off.
    void hand_done(const TickOutput& output, const Tick now) {
        for (const auto& h : hand_pending)
            for (const auto& reply : output.replies) {
                if (reply.command != h.id || reply.outcome != Outcome::done) continue;
                if (h.refusal) {
                    auto& after = ask_after[h.key];
                    after = std::max(after, now + refusal_hold);
                } else {
                    hand_holds[h.key] = HandHold{now + hand_hold, false};
                }
            }
        hand_pending.clear();
        for (const auto& ask : bot_asks)
            for (const auto& reply : output.replies)
                if (reply.command == ask.token && reply.outcome == Outcome::needs_confirmation)
                    bot_arrivals.push_back({ask.key, ask.user, reply.confirm_token});
        bot_asks.clear();
    }
    std::vector<BotArrival> bot_asks; // this step's first steps of them: `token` is the command's number

    // What a bot ДСП does by a semi-automatic block (StretchTrack::semi_automatic): it gives the consent it is asked for,
    // the arrival of a train that is in, and the artificial one where the departure was cancelled with no train gone.
    void bot_block(const StretchId id, const std::uint8_t k) {
        const auto& st = world.state();
        const auto& t = st.stretches[ix(id)][k];
        const auto key = std::pair{static_cast<std::uint16_t>(id), k};
        const int way = t.asked != 0 && !t.taken() ? t.asked : t.dir;
        const auto receiver = way > 0 ? in.at(id).b : in.at(id).a;
        const auto& s = st.stations[ix(receiver)];
        if (s.control != Control::dsp || s.user < dsp_bot_user) return;
        const Actor actor{s.user, 0, Role::dsp};
        if (t.asked != 0 && !t.taken()) return bot(actor, SendBlockSignal{id, k, receiver, BlockSignal::consent});
        if (t.block == LineBlock::arrived) return bot(actor, SendBlockSignal{id, k, receiver, BlockSignal::arrival});
        if (t.block != LineBlock::sent) return;
        for (const auto& inst : st.routes) {
            const auto& r = in.at(inst.route);
            if (inst.phase != Phase::waiting && r.cls == RouteClass::departure && r.stretch == id && r.stretch_track == k) return;
        }
        bot_asks.push_back({key, s.user, next_command});
        bot(actor, SendBlockSignal{id, k, receiver, BlockSignal::artificial_arrival});
    }

    void bot(const Actor& actor, CommandBody body) {
        Command c;
        c.id = next_command++;
        c.actor = actor;
        c.body = std::move(body);
        world.submit(std::move(c));
    }

    void bots(Tick now) {
        const auto& st = world.state();
        for (const auto& a : std::exchange(bot_arrivals, {})) {
            const auto id = static_cast<StretchId>(a.key.first);
            const int dir = st.stretches[a.key.first][a.key.second].dir;
            Command c;
            c.id = next_command++;
            c.actor = Actor{a.user, 0, Role::dsp};
            c.body = SendBlockSignal{id, a.key.second, dir > 0 ? in.at(id).b : in.at(id).a, BlockSignal::artificial_arrival};
            c.confirm = a.token;
            c.reason = tr("the departure was cancelled");
            world.submit(std::move(c));
        }
        // «Выезд за входной»: the bot ДНЦ gives its consent, once for each request.
        for (const auto& inst : st.routes) {
            if (!inst.consent_wanted) continue;
            const auto id = static_cast<std::uint64_t>(inst.id);
            if (dnc == "bot" && (inst.consent_missing & 1) != 0 && consent_said.insert(id * 4 + 1).second)
                bot(Actor{dnc_bot_user, 0, Role::dnc}, ConsentBeyond{inst.id, true});
            // ... and the bot ДСП of the station the stretch leads to.
            const auto neighbour = beyond_neighbour(in, in.at(inst.route).end_signal);
            if ((inst.consent_missing & 2) == 0 || neighbour == StationId::none) continue;
            const auto& there = st.stations[ix(neighbour)];
            if (there.control == Control::dsp && there.user >= dsp_bot_user && consent_said.insert(id * 4 + 2).second)
                bot(Actor{there.user, 0, Role::dsp}, ConsentBeyond{inst.id, true});
        }
        for (std::size_t i = 0; i < in.stations.size(); ++i) {
            const auto& s = st.stations[i];
            const auto station = static_cast<StationId>(i);
            if (dnc == "bot" && s.request_user != 0 && !s.directive) {
                if (directive_due[i] == 0) directive_due[i] = now + dnc_bot_delay;
                else if (now >= directive_due[i]) {
                    bot(Actor{dnc_bot_user, 0, Role::dnc}, Handover{station, s.request_user, Role::dsp});
                    directive_due[i] = 0;
                }
            } else {
                directive_due[i] = 0;
            }
            if (s.directive && s.directive_user >= dsp_bot_user) {
                if (accept_due[i] == 0) accept_due[i] = now + dsp_bot_delay;
                else if (now >= accept_due[i]) {
                    bot(Actor{s.directive_user, 0, Role::dsp}, AcceptControl{station, true});
                    accept_due[i] = 0;
                }
            } else {
                accept_due[i] = 0;
            }
        }
    }

    // The stations nobody sits at (and the bots' own) run themselves: the
    // through routes of the main tracks stay set with auto working; a train
    // that stands on another track gets its route when it is there, one that
    // comes by the wrong track as soon as it is on that track of the stretch or
    // its departure onto it is set at the other end (rules 13), and no departure
    // goes onto a track a train comes in by; a stretch's track that was turned
    // round is asked back to its normal direction once it is free.
    // --- The automation of a whole line (a scenario with `dynamics`, format 3 on)
    //
    // The scenarios before keep the automation they were recorded with: the through routes of the
    // main tracks and a departure for a train that stands at an exit signal. A real route needs more
    // of it for a timetable's trains to run where nobody sits: a station's route signals (a big
    // station's parks stand one after another), and a stretch's track that both ways run on (a single
    // track): its direction is asked for the train that stands before it, its exit opened for a train
    // only. And a reception is set for the train that comes, not kept: a train with a technical stop
    // there is received on a side track that leads on, any other on the main track, and on a side
    // track when the main one is taken (so a train is overtaken where its timetable says so).

    // Does a train signal lead on to a stretch: by a departure, or by a route to a signal that does.
    std::vector<std::int8_t> leads; // by the signal: 0 unknown, 1 yes, 2 no
    [[nodiscard]] bool leads_out(const SignalId sig, const int depth = 6) {
        if (sig == SignalId::none) return false;
        if (leads.size() != in.signals.size()) leads.assign(in.signals.size(), 0);
        if (leads[ix(sig)] != 0) return leads[ix(sig)] == 1;
        bool out = false;
        const auto station = in.at(sig).station;
        if (station != StationId::none)
            for (const auto id : in.at(station).routes) {
                const auto& r = in.at(id);
                if (r.start != sig || r.kind != RouteKind::train || in.switched_off(id)) continue;
                if (r.cls == RouteClass::departure || (depth > 0 && r.next_signal != sig && leads_out(r.next_signal, depth - 1))) {
                    out = true;
                    break;
                }
            }
        if (depth == 6) leads[ix(sig)] = out ? 1 : 2; // a cut search is not the answer
        return out;
    }
    // A stretch's track that the trains of both ways run on: there is none of the other way beside it.
    [[nodiscard]] bool shared(const StretchId id, const std::uint8_t k) const {
        const auto& stretch = in.at(id);
        if (k >= stretch.tracks.size() || stretch.tracks[k].one_way) return false;
        for (const auto& t : stretch.tracks)
            if (t.normal_dir == -stretch.tracks[k].normal_dir) return false;
        return true;
    }

    // A station of a whole line: each route for the train that needs it, none kept.
    template <class TryRoute, class MayAsk>
    void whole_station(const Actor& actor, const StationId id, const Tick now, const TryRoute& try_route, const MayAsk& may_ask) {
        const auto& st = world.state();
        const auto& station = in.at(id);
        const auto set_from = [&](const SignalId sig) {
            for (const auto& inst : st.routes)
                if (in.at(inst.route).start == sig && inst.phase != Phase::beyond) return true;
            return false;
        };
        const auto train_of = [&](const SectionId sec, const int dir) -> const Train* {
            const auto* mark = sec == SectionId::none ? nullptr : st.train_in(sec);
            if (!mark || mark->dir != dir) return nullptr;
            for (const auto& t : trains)
                if (t.id == mark->id && t.loco && !t.shunting) return &t;
            return nullptr;
        };
        const auto section_mm = [&](const SectionId sec) {
            std::int64_t mm = 0;
            for (const auto e : in.at(sec).edges) mm += length(e);
            return mm;
        };
        // Has it still to stand here for its timetable?
        const auto stops_here = [&](const Train& t) {
            const auto* stop = pending(t);
            return stop && stop->station == id;
        };
        // A way on from a signal for a train that stands or runs before it: a departure (onto a track both
        // ways run on by its direction, asked when it is the other), or a route to the station's next park.
        const auto onward = [&](const SignalId sig, const bool straight_only) {
            if (sig == SignalId::none || set_from(sig)) return;
            bool done = false;
            for (int pass = 0; pass < 4 && !done; ++pass)
                for (const auto rid : station.routes) {
                    const auto& r = in.at(rid);
                    if (done || r.start != sig || r.kind != RouteKind::train || r.wrong_track || in.switched_off(rid)) continue;
                    const bool leads = r.cls == RouteClass::departure || leads_out(r.next_signal);
                    if (leads != (pass < 2) || r.diverging != (pass % 2 == 1)) continue;
                    if (straight_only && r.diverging) continue;
                    done = try_route(actor, r, false);
                }
            if (done || straight_only) return;
            for (const auto rid : station.routes) {
                const auto& r = in.at(rid);
                if (r.start != sig || r.kind != RouteKind::train || r.cls != RouteClass::departure || r.stretch == StretchId::none || in.switched_off(rid)) continue;
                if (!shared(r.stretch, r.stretch_track)) continue;
                const auto& t = st.stretches[ix(r.stretch)][r.stretch_track];
                const bool semi = in.at(r.stretch).tracks[r.stretch_track].semi_automatic;
                if (semi ? t.consent_for(r.end_dir()) : t.dir == r.end_dir()) {
                    if (try_route(actor, r, false)) return;
                    continue;
                }
                const auto key = std::pair{static_cast<std::uint16_t>(r.stretch), r.stretch_track};
                if (!may_ask(r.stretch, r.stretch_track, r.end_dir())) return;
                ask_after[key] = now + ask_again;
                if (semi) bot(actor, SendBlockSignal{r.stretch, r.stretch_track, id, BlockSignal::ask});
                else bot(actor, ChangeDirection{r.stretch, r.stretch_track});
                return;
            }
        };
        for (const auto sig : station.signals) {
            const auto& g = in.at(sig);
            if (g.kind == SignalKind::entry) {
                if (set_from(sig)) continue;
                // The reception for the train that comes.
                const Train* coming = nullptr;
                for (const auto sec : g.approach)
                    if ((coming = train_of(sec, g.dir)) != nullptr) break;
                if (!coming) continue;
                const auto* stop = pending(*coming);
                const bool here = stops_here(*coming);
                const bool side = here && stop->technical;
                std::vector<const Route*> straight, others;
                for (const auto rid : station.routes) {
                    const auto& r = in.at(rid);
                    if (r.start != sig || r.kind != RouteKind::train || r.cls == RouteClass::departure || r.wrong_track || in.switched_off(rid)) continue;
                    if (!r.diverging) straight.push_back(&r);
                    else if (r.destination != SectionId::none && leads_out(r.next_signal)) others.push_back(&r);
                }
                // The side tracks it fits on first.
                const std::int64_t need = static_cast<std::int64_t>(coming->length_mm) + 30000;
                std::stable_sort(others.begin(), others.end(),
                                 [&](const Route* a, const Route* b) { return (section_mm(a->destination) >= need) > (section_mm(b->destination) >= need); });
                std::vector<const Route*> order = side ? others : straight;
                order.insert(order.end(), (side ? straight : others).begin(), (side ? straight : others).end());
                for (const auto* r : order) {
                    if (!try_route(actor, *r, false)) continue;
                    // A train that does not stop here runs through by the main track: its way on at once.
                    if (!here && !r->diverging) onward(r->next_signal, true);
                    break;
                }
            } else if (g.kind == SignalKind::exit || g.kind == SignalKind::route) {
                // The way on for a train before the signal that has no more to stand here.
                const auto* t = train_of(g.behind, g.dir);
                if (!t || t->dwelling || t->held) continue;
                if (const auto* stop = pending(*t); stop && stop->station == id && stop_track(*t, *stop, t->edges.front(), t->dir)) continue;
                onward(sig, false);
            }
        }
    }

    void automation(Tick now) {
        if (now % automation_period != 0) return;
        const auto& st = world.state();
        const bool whole_line = dynamics;
        // A stretch's track with nothing on it and no departure set onto it.
        const auto track_free = [&](const StretchId id, const std::size_t k) {
            for (const auto sec : in.at(id).tracks[k].sections)
                if (st.sections[ix(sec)].occupancy != Occupancy::free) return false;
            for (const auto& inst : st.routes) {
                const auto& r = in.at(inst.route);
                if (inst.phase != Phase::waiting && r.cls == RouteClass::departure && r.stretch == id && r.stretch_track == k) return false;
            }
            return true;
        };
        std::erase_if(ask_after, [&](const auto& entry) { return entry.second <= now; });
        const auto set_from = [&](SignalId sig) {
            for (const auto& inst : st.routes)
                if (in.at(inst.route).start == sig && inst.phase != Phase::beyond) return true;
            return false;
        };
        // Who runs a station's routes here: the automation, a bot ДСП of the trainer, or nobody of
        // the simulator's (a person, or a server's station not handed to the automation).
        const auto runner = [&](const std::size_t i) -> std::optional<Actor> {
            const auto& s = st.stations[i];
            if (outside && !automated.contains(static_cast<StationId>(i))) return std::nullopt;
            if (s.control == Control::nobody) return Actor{0, 0, Role::automation};
            if (s.control == Control::dsp && s.user >= dsp_bot_user) return Actor{s.user, 0, Role::dsp};
            return std::nullopt;
        };
        // A departure the automation sets: onto the right track (and in a whole line onto a track both
        // ways run on, by its direction).
        const auto sendable = [&](const Route& r) {
            return r.cls == RouteClass::departure && r.kind == RouteKind::train && r.stretch != StretchId::none &&
                   (!r.wrong_track || (whole_line && shared(r.stretch, r.stretch_track)) || in.at(r.stretch).tracks[r.stretch_track].semi_automatic);
        };
        // The trains waiting to depart (rules 14): at an exit signal of a station the automation runs (in
        // a whole line at a route signal too: a big station's park), running its way, no route set from
        // it, the signal with such a departure onto the track. Since when the first of them waits there,
        // by the track and the way.
        {
            std::set<std::tuple<std::uint16_t, std::uint8_t, std::int8_t>> now_waiting;
            for (std::size_t i = 0; i < in.stations.size(); ++i) {
                if (!runner(i)) continue;
                for (const auto sig : in.stations[i].signals) {
                    const auto& g = in.at(sig);
                    const bool from_here = g.kind == SignalKind::exit || (whole_line && g.kind == SignalKind::route);
                    if (!from_here || g.behind == SectionId::none || set_from(sig)) continue;
                    const auto* t = st.train_in(g.behind);
                    if (!t || t->dir != g.dir || t->kind == shunting_kind) continue;
                    for (const auto rid : in.stations[i].routes) {
                        const auto& r = in.at(rid);
                        if (r.start == sig && !in.switched_off(rid) && sendable(r)) now_waiting.insert({static_cast<std::uint16_t>(r.stretch), r.stretch_track, static_cast<std::int8_t>(r.end_dir())});
                    }
                }
            }
            std::erase_if(waits, [&](const auto& entry) { return !now_waiting.contains(entry.first); });
            for (const auto& key : now_waiting) waits.emplace(key, now);
        }
        // A person's change of a track's direction stands until a train has been on it and left it, or
        // for hand_hold with no train.
        for (auto it = hand_holds.begin(); it != hand_holds.end();) {
            const auto id = static_cast<StretchId>(it->first.first);
            bool busy = false;
            for (const auto sec : in.at(id).tracks[it->first.second].sections) busy = busy || st.sections[ix(sec)].occupancy != Occupancy::free;
            it->second.used = it->second.used || busy;
            if (now >= it->second.until || (it->second.used && track_free(id, it->first.second))) it = hand_holds.erase(it);
            else ++it;
        }
        // The other way's train has waited longer for the track (on a tie the track's normal way goes
        // first): it is given the track once it is free, and no departure the other way is set onto it.
        const auto waits_longer = [&](const StretchId id, const std::uint8_t k, const int dir) {
            const auto theirs = waits.find({static_cast<std::uint16_t>(id), k, static_cast<std::int8_t>(-dir)});
            if (theirs == waits.end()) return false;
            const auto mine = waits.find({static_cast<std::uint16_t>(id), k, static_cast<std::int8_t>(dir)});
            if (mine == waits.end() || theirs->second < mine->second) return true;
            return theirs->second == mine->second && in.at(id).tracks[k].normal_dir == -dir;
        };
        // Ask for a track's direction to send by it (rules 14): only for a train of this station that
        // waits to depart onto it, never while a request stands or the track is turning, not while a
        // person's change of it stands or after his refusal (hand_holds, ask_after), only when no train
        // is on it and no departure is set onto it, and not before the other way's train that waited
        // longer. The interlocking checks the change as it checks any (ChangeDirection).
        const auto may_ask = [&](const StretchId id, const std::uint8_t k, const int sends) {
            const auto key = std::pair{static_cast<std::uint16_t>(id), k};
            const auto& t = st.stretches[ix(id)][k];
            if (in.at(id).tracks[k].semi_automatic) {
                if (t.taken() || t.asked != 0 || t.consent_for(sends)) return false;
            } else if (t.dir == sends || t.asked != 0 || t.changing_until != 0) return false;
            if (ask_after.contains(key) || hand_holds.contains(key)) return false;
            if (!waits.contains({static_cast<std::uint16_t>(id), k, static_cast<std::int8_t>(sends)})) return false;
            if (!track_free(id, k)) return false;
            return !waits_longer(id, k, sends);
        };
        // A train (not a shunting one) on a stretch's track running `dir`.
        const auto runs_on = [&](const StretchId id, const std::size_t k, const int dir) {
            for (const auto sec : in.at(id).tracks[k].sections)
                if (const auto* t = st.train_in(sec); t && t->dir == dir && t->kind != shunting_kind) return true;
            return false;
        };
        const auto try_route = [&](const Actor& actor, const Route& r, bool auto_working) {
            // Never a departure onto a track a train comes in by (one run against its direction), nor
            // onto one the other way's train has waited for longer (rules 14).
            if (r.cls == RouteClass::departure && r.stretch != StretchId::none &&
                (runs_on(r.stretch, r.stretch_track, -r.end_dir()) || waits_longer(r.stretch, r.stretch_track, r.end_dir())))
                return false;
            SetRoute request;
            request.start = r.start;
            request.kind = r.kind;
            if (r.to_signal()) request.end.signal = r.next_signal;
            else request.end.section = r.cls == RouteClass::departure ? r.beyond : r.destination;
            request.queue_if_waiting = false;
            request.auto_working = auto_working;
            const auto preview = world.preview(request);
            if (preview.route == RouteId::none || &in.at(preview.route) != &r || !preview.reasons.empty()) return false;
            bot(actor, request);
            return true;
        };
        // A train coming to an entry signal from the wrong track (НД, ЧД) by the stretch's track
        // behind it: on any of its sections, running the signal's way, or about to leave onto it
        // at the other end (its departure set there). A track's block signals stand for its normal
        // way; the other way is run by the cab signal (made borders, no masts: Томусинская —
        // Тальжино's II on Novokuznetsk), and in the game the cab signal reads the next signal
        // facing the train, this one, kilometres off. Asked only two blocks before it (its
        // approach), the reception left such a train a closed signal ahead over the free stretch
        // (rules 13; request 2026-12-20-2). A move let out past the signal («Выезд за входной»)
        // and a shunting train are no train for a reception.
        const auto coming_by_wrong_track = [&](const SignalId sig) {
            const auto& g = in.at(sig);
            if (!g.wrong_track || g.approach.empty()) return false;
            const auto& behind = in.at(g.approach.front());
            const auto stretch = behind.stretch;
            const auto k = behind.stretch_track;
            if (stretch == StretchId::none || k >= in.at(stretch).tracks.size()) return false;
            bool departure = false;
            for (const auto& inst : st.routes) {
                const auto& r = in.at(inst.route);
                if (inst.phase == Phase::waiting) continue;
                if (r.beyond_entry && r.end_signal == sig) return false;
                departure = departure || (r.cls == RouteClass::departure && r.stretch == stretch && r.stretch_track == k && r.end_dir() == g.dir);
            }
            return departure || runs_on(stretch, k, g.dir);
        };
        // Such a train coming against the track's direction (put there, or let onto it by hand) finds
        // the station's own departure by auto working onto the same track in its way: no train has
        // come to that departure, and it gives way as it gives way to a change of the direction.
        const auto give_way = [&](const Actor& actor, const SignalId sig) {
            const auto& g = in.at(sig);
            const auto& behind = in.at(g.approach.front());
            for (const auto& inst : st.routes) {
                const auto& r = in.at(inst.route);
                if (r.cls != RouteClass::departure || r.station != g.station || r.stretch != behind.stretch || r.stretch_track != behind.stretch_track) continue;
                if (!inst.auto_working || inst.entered() || inst.timer_until != 0 || inst.by.role != actor.role || inst.by.user != actor.user) continue;
                if (inst.phase == Phase::waiting || inst.phase == Phase::beyond) continue;
                bot(actor, CancelRoute{inst.id});
            }
        };
        for (std::size_t i = 0; i < in.stations.size(); ++i) {
            const auto& station = in.stations[i];
            const auto run_by = runner(i);
            if (!run_by) continue;
            const Actor actor = *run_by;
            // The main track each way: the reception that runs straight, and the exit signal it leads to.
            std::vector<SignalId> through_exits;
            for (const auto id : station.routes) {
                const auto& r = in.at(id);
                if (r.cls != RouteClass::reception || r.diverging || in.switched_off(id)) continue;
                const auto& entry = in.at(r.start);
                if (entry.kind == SignalKind::entry && !entry.wrong_track && r.next_signal != SignalId::none) through_exits.push_back(r.next_signal);
            }
            if (whole_line) {
                whole_station(actor, static_cast<StationId>(i), now, try_route, may_ask);
            } else {
                for (const auto sig : station.signals) {
                    const auto& g = in.at(sig);
                    if (g.kind != SignalKind::entry && g.kind != SignalKind::exit) continue;
                    if (set_from(sig)) continue;
                    const bool through = g.kind == SignalKind::entry ? !g.wrong_track
                                                                     : std::find(through_exits.begin(), through_exits.end(), sig) != through_exits.end();
                    bool wrong_way = false; // a train comes by the wrong track
                    if (!through) {
                        // Only for a train that is there.
                        bool here = false;
                        if (g.kind == SignalKind::entry) {
                            for (const auto sec : g.approach)
                                if (const auto* t = st.train_in(sec); t && t->dir == g.dir) here = true;
                            if (coming_by_wrong_track(sig)) {
                                here = true;
                                wrong_way = true;
                            }
                        } else if (g.behind != SectionId::none) {
                            if (const auto* t = st.train_in(g.behind); t && t->dir == g.dir && t->standing) here = true;
                        }
                        if (!here) continue;
                    }
                    // The straight route first, then the others.
                    bool done = false;
                    for (const bool straight : {true, false}) {
                        for (const auto id : station.routes) {
                            const auto& r = in.at(id);
                            const bool semi = r.cls == RouteClass::departure && r.stretch != StretchId::none && in.at(r.stretch).tracks[r.stretch_track].semi_automatic;
                            if (done || r.start != sig || r.kind != RouteKind::train || (r.wrong_track && !semi) || r.diverging == straight || in.switched_off(id)) continue;
                            if (through && !straight) continue;
                            done = try_route(actor, r, through);
                        }
                    }
                    if (!done && wrong_way) give_way(actor, sig);
                }
            }
            // A track of its stretches that this station sends by and that runs the other way: asked back
            // for a train of its own that waits to depart onto it (rules 14; under rules 1 to 13 at once,
            // as soon as the track was free, a train or none).
            for (const auto id : in.stretches_of(static_cast<StationId>(i))) {
                const auto& stretch = in.at(id);
                const std::int8_t sends = stretch.a == static_cast<StationId>(i) ? std::int8_t{+1} : std::int8_t{-1};
                for (std::size_t k = 0; k < stretch.tracks.size(); ++k) {
                    const auto key = std::pair{static_cast<std::uint16_t>(id), static_cast<std::uint8_t>(k)};
                    // A whole line: a track both ways run on is asked from its exit signal (whole_station).
                    if (whole_line && shared(id, static_cast<std::uint8_t>(k))) continue;
                    const bool semi = stretch.tracks[k].semi_automatic; // both ways, each train by a consent
                    if ((!semi && stretch.tracks[k].normal_dir != sends) || !may_ask(id, static_cast<std::uint8_t>(k), sends)) continue;
                    ask_after[key] = now + ask_again;
                    if (semi) bot(actor, SendBlockSignal{id, static_cast<std::uint8_t>(k), static_cast<StationId>(i), BlockSignal::ask});
                    else bot(actor, ChangeDirection{id, static_cast<std::uint8_t>(k)});
                }
            }
        }
        // A bot ДСП gives its consent to a change asked of its station.
        for (std::size_t i = 0; i < in.stretches.size(); ++i)
            for (std::size_t k = 0; k < in.stretches[i].tracks.size(); ++k) {
                const auto& t = st.stretches[i][k];
                if (in.stretches[i].tracks[k].semi_automatic) {
                    bot_block(static_cast<StretchId>(i), static_cast<std::uint8_t>(k));
                    continue;
                }
                if (t.asked == 0 || t.changing_until != 0) continue;
                const auto sender = t.dir > 0 ? in.stretches[i].a : in.stretches[i].b;
                if (sender == StationId::none) continue;
                const auto& s = st.stations[ix(sender)];
                if (s.control == Control::dsp && s.user >= dsp_bot_user)
                    bot(Actor{s.user, 0, Role::dsp}, GiveConsent{static_cast<StretchId>(i), static_cast<std::uint8_t>(k), true});
            }
    }

    // --- The step

    void step() {
        out = {};
        notes = std::move(mark_notes);
        mark_notes.clear();
        leaving.clear();
        const auto now = world.state().tick;
        std::uint32_t n = 0;
        for (auto& q : queue) {
            Input input;
            input.tick = now;
            input.n = n++;
            if (q.command) {
                input.command = *q.command;
                note_hand(*q.command);
                world.submit(std::move(*q.command));
            } else if (q.action) {
                input.action = *q.action;
                apply(*q.action);
            }
            if (!outside) inputs.push_back(std::move(input));
        }
        queue.clear();
        if (outside) {
            bots(now);
            automation(now);
            world.tick(outside_field, out.world);
            hand_done(out.world, now);
            for (auto& e : notes) {
                e.tick = world.state().tick;
                out.world.journal.push_back(std::move(e));
            }
            graph_after();
            return;
        }
        arrivals(now);
        bots(now);
        automation(now);
        for (auto& t : trains) move(t, now);
        if (!leaving.empty()) std::erase_if(trains, [&](const Train& t) { return std::find(leaving.begin(), leaving.end(), t.id) != leaving.end(); });
        couplings();

        Field field;
        for (const auto& t : trains) {
            TrainExtent e;
            e.train = t.id;
            e.number = t.number;
            e.kind = t.kind;
            e.dir = t.loco ? t.dir : std::int8_t{0}; // cars with no locomotive run no way
            e.standing = t.speed_mm_s == 0;
            e.edges = t.edges;
            // How far each of them is under it: `along` the way it runs, from the head back.
            std::int64_t left = t.length_mm;
            for (std::size_t i = 0; i < e.edges.size(); ++i) {
                const std::int64_t length = in.edges[e.edges[i]].length_mm, head = i == 0 ? t.head_mm : length;
                const auto high = std::clamp<std::int64_t>(head, 0, length), low = std::clamp<std::int64_t>(head - left, 0, high);
                e.covers.push_back(way_on(t, i) > 0 ? std::array{static_cast<std::int32_t>(low), static_cast<std::int32_t>(high)}
                                             : std::array{static_cast<std::int32_t>(length - high), static_cast<std::int32_t>(length - low)});
                left -= head;
            }
            field.extents.push_back(std::move(e));
        }
        for (const auto sec : false_occ) {
            TrainExtent e;
            e.edges = in.at(sec).edges;
            field.extents.push_back(std::move(e));
        }
        field.no_control.assign(lost.begin(), lost.end());
        field.run_through.assign(trailed.begin(), trailed.end());
        field.lamp_faults.assign(lamps.begin(), lamps.end());
        world.tick(field, out.world);
        hand_done(out.world, now);
        for (auto& e : notes) {
            e.tick = world.state().tick;
            out.world.journal.push_back(std::move(e));
        }
        graph_after();
        if (!tasks.empty()) tasks_after();
    }

    // --- The train graph

    // A mark as it is now: into the log, and among those that stand.
    void keep(const GraphMark& m) {
        mark_log.push_back(m);
        constexpr std::size_t limit = 20000;
        if (mark_log.size() > limit) {
            const std::size_t gone = limit / 2;
            mark_log.erase(mark_log.begin(), mark_log.begin() + static_cast<std::ptrdiff_t>(gone));
            marks_dropped += gone;
        }
        const auto it = std::find_if(marks.begin(), marks.end(), [&](const GraphMark& other) { return other.id == m.id; });
        if (m.removed) {
            if (it != marks.end()) marks.erase(it);
        } else if (it != marks.end()) {
            *it = m;
        } else {
            marks.push_back(m);
        }
    }

    // After a tick: the watch's events and marks, and the logs.
    void graph_after() {
        watch.step(world.state(), outside, out.graph, out.marks, next_mark);
        graph_log.insert(graph_log.end(), out.graph.begin(), out.graph.end());
        constexpr std::size_t limit = 60000;
        if (graph_log.size() > limit) {
            const std::size_t gone = limit / 3;
            graph_log.erase(graph_log.begin(), graph_log.begin() + static_cast<std::ptrdiff_t>(gone));
            graph_dropped += gone;
        }
        for (const auto& m : out.marks) keep(m);
        // An automatic event that came after all: the mark by hand in its place goes.
        if (!out.graph.empty() && std::any_of(marks.begin(), marks.end(), [](const GraphMark& m) { return m.kind == GraphMark::Kind::hand; }))
            (void)written(automatic_came(book(), out.graph));
    }

    // What a dispatcher asks of the graph (graph_marks.hpp): done at once, its line of the journal goes
    // with the next step's.
    [[nodiscard]] std::string mark(const GraphMark& m, const Actor& from, const std::string& author, const StationId seat) {
        return written(ask_mark(book(), m, from, author, seat));
    }

    [[nodiscard]] GraphBook book() const { return {in, world.state(), marks, graph_log, start_s}; }

    std::string written(MarkAnswer answer) {
        for (auto& m : answer.written) {
            if (m.id == 0) m.id = next_mark++;
            keep(m);
        }
        for (auto& e : answer.journal) mark_notes.push_back(std::move(e));
        return std::move(answer.refused);
    }

    // --- The canonical form

    [[nodiscard]] Value value() const {
        Value v = canon::object();
        canon::put(v, "start_s", canon::number(static_cast<double>(start_s)));
        canon::put(v, "world", world.save());
        canon::put(v, "next_train", canon::number(static_cast<double>(next_train)));
        canon::put(v, "next_command", canon::number(static_cast<double>(next_command)));
        if (next_cut != 1) canon::put(v, "next_cut", canon::number(static_cast<double>(next_cut)));
        if (dynamics) canon::put(v, "dynamics", canon::boolean(true));
        if (profile) canon::put(v, "profile", canon::text(profile->hash));
        if (!tasks.empty()) {
            Value list = canon::array();
            for (std::size_t i = 0; i < tasks.size(); ++i) {
                Value one = task_value(tasks[i]);
                if (tasks_done[i] != 0) canon::put(one, "done", canon::number(static_cast<double>(tasks_done[i])));
                list.items.push_back(std::move(one));
            }
            canon::put(v, "tasks", std::move(list));
        }
        if (!link) canon::put(v, "link", canon::boolean(false));
        canon::put(v, "dnc", canon::text(dnc));
        const auto keys = [&](const auto& set, const auto& key_of) {
            Value list = canon::array();
            for (const auto id : set) list.items.push_back(canon::text(key_of(id)));
            return list;
        };
        if (!false_occ.empty()) canon::put(v, "false_occupancy", keys(false_occ, [&](SectionId id) { return in.at(id).key; }));
        if (!lost.empty()) canon::put(v, "no_control", keys(lost, [&](SwitchId id) { return in.at(id).key; }));
        if (!trailed.empty()) canon::put(v, "run_through", keys(trailed, [&](SwitchId id) { return in.at(id).key; }));
        if (!lamps.empty()) {
            Value list = canon::object();
            for (const auto& [id, fault] : lamps) canon::put(list, in.at(id).key, canon::text(lamp_name(fault)));
            canon::put(v, "lamps", std::move(list));
        }
        const auto dues = [&](const std::vector<Tick>& due) {
            Value list = canon::object();
            for (std::size_t i = 0; i < due.size(); ++i)
                if (due[i] != 0) canon::put(list, in.stations[i].name, canon::number(static_cast<double>(due[i])));
            return list;
        };
        if (std::any_of(directive_due.begin(), directive_due.end(), [](Tick t) { return t != 0; })) canon::put(v, "directive_due", dues(directive_due));
        if (std::any_of(accept_due.begin(), accept_due.end(), [](Tick t) { return t != 0; })) canon::put(v, "accept_due", dues(accept_due));
        if (!ask_after.empty()) {
            Value asks = canon::array();
            for (const auto& [key, tick] : ask_after) {
                Value one = canon::array();
                one.items.push_back(canon::text(in.stretches[key.first].name));
                one.items.push_back(canon::text(in.stretches[key.first].tracks[key.second].name));
                one.items.push_back(canon::number(static_cast<double>(tick)));
                asks.items.push_back(std::move(one));
            }
            canon::put(v, "ask_after", std::move(asks));
        }
        if (!hand_holds.empty()) {
            Value holds = canon::array();
            for (const auto& [key, hold] : hand_holds) {
                Value one = canon::array();
                one.items.push_back(canon::text(in.stretches[key.first].name));
                one.items.push_back(canon::text(in.stretches[key.first].tracks[key.second].name));
                one.items.push_back(canon::number(static_cast<double>(hold.until)));
                one.items.push_back(canon::number(hold.used ? 1 : 0));
                holds.items.push_back(std::move(one));
            }
            canon::put(v, "hand_holds", std::move(holds));
        }
        if (!bot_arrivals.empty()) {
            Value list = canon::array();
            for (const auto& a : bot_arrivals) {
                Value one = canon::array();
                one.items.push_back(canon::text(in.stretches[a.key.first].name));
                one.items.push_back(canon::text(in.stretches[a.key.first].tracks[a.key.second].name));
                one.items.push_back(canon::number(a.user));
                one.items.push_back(canon::hex(a.token));
                list.items.push_back(std::move(one));
            }
            canon::put(v, "bot_arrivals", std::move(list));
        }
        if (!waits.empty()) {
            Value list = canon::array();
            for (const auto& [key, since] : waits) {
                const auto& [id, k, dir] = key;
                Value one = canon::array();
                one.items.push_back(canon::text(in.stretches[id].name));
                one.items.push_back(canon::text(in.stretches[id].tracks[k].name));
                one.items.push_back(canon::number(dir));
                one.items.push_back(canon::number(static_cast<double>(since)));
                list.items.push_back(std::move(one));
            }
            canon::put(v, "waits", std::move(list));
        }
        Value list = canon::array();
        for (const auto& t : trains) {
            Value o = canon::object();
            canon::put(o, "id", canon::number(static_cast<double>(t.id)));
            canon::put(o, "number", canon::text(t.number));
            canon::put(o, "kind", canon::number(t.kind));
            canon::put(o, "dir", canon::number(t.dir));
            canon::put(o, "length", canon::number(t.length_mm));
            canon::put(o, "vmax", canon::number(t.vmax_mm_s));
            Value edges = canon::array();
            for (const auto e : t.edges) edges.items.push_back(canon::number(e));
            canon::put(o, "edges", std::move(edges));
            canon::put(o, "head", canon::number(t.head_mm));
            if (t.speed_mm_s != 0) canon::put(o, "speed", canon::number(t.speed_mm_s));
            if (!t.stops.empty()) {
                Value stops = canon::array();
                for (const auto& s : t.stops) {
                    Value one = canon::array();
                    one.items.push_back(canon::text(in.at(s.station).name));
                    one.items.push_back(canon::number(s.dwell_ticks));
                    one.items.push_back(canon::boolean(s.done));
                    if (s.depart_tick != 0 || s.end || s.technical) {
                        one.items.push_back(canon::number(static_cast<double>(s.depart_tick)));
                        one.items.push_back(canon::boolean(s.end));
                        one.items.push_back(canon::boolean(s.technical));
                    }
                    stops.items.push_back(std::move(one));
                }
                canon::put(o, "stops", std::move(stops));
            }
            if (t.dwelling) canon::put(o, "dwell_until", canon::number(static_cast<double>(t.dwell_until)));
            if (t.held) canon::put(o, "held", canon::boolean(true));
            if (t.shunting) canon::put(o, "shunting", canon::boolean(true));
            if (t.restricted) canon::put(o, "restricted", canon::boolean(true));
            if (t.stood) canon::put(o, "stood", canon::boolean(true));
            if (t.last_station != StationId::none) canon::put(o, "last_station", canon::text(in.at(t.last_station).name));
            if (t.cars != 0) {
                canon::put(o, "cars", canon::number(t.cars));
                canon::put(o, "cars_mm", canon::number(t.cars_mm));
                if (t.ahead != 0) canon::put(o, "ahead", canon::number(t.ahead));
            }
            if (!t.loco) canon::put(o, "loco", canon::boolean(false));
            if (t.coupling) canon::put(o, "coupling", canon::boolean(true));
            if (t.order_mm != 0) canon::put(o, "order", canon::number(t.order_mm));
            if (t.dynamic) {
                Value dyn = canon::array();
                for (const auto n : {t.dyn.vmax_mm_s, t.dyn.accel_mm_s2, t.dyn.brake_mm_s2, t.dyn.power_w_t, t.dyn.resist_mm_s2, t.dyn.resist100_mm_s2})
                    dyn.items.push_back(canon::number(n));
                canon::put(o, "dyn", std::move(dyn));
            }
            list.items.push_back(std::move(o));
        }
        if (!list.items.empty()) canon::put(v, "trains", std::move(list));
        if (!waiting.empty()) {
            Value w = canon::array();
            for (const auto& t : waiting) w.items.push_back(train_plan_value(t));
            canon::put(v, "waiting", std::move(w));
        }
        return v;
    }

    [[nodiscard]] std::string load(const Value& v) {
        if (!v.is_object()) return trf("the simulator's state is not an object (%s)", v.where().c_str());
        const Value* w = v.find("world");
        if (!w) return trf("the simulator's state has no interlocking (%s)", v.where().c_str());
        if (auto error = world.load(*w); !error.empty()) return error;
        start_s = canon::integer(v.find("start_s"), 8 * 3600);
        next_train = static_cast<std::uint64_t>(canon::integer(v.find("next_train"), 1));
        next_command = static_cast<std::uint64_t>(canon::integer(v.find("next_command"), 1));
        next_cut = static_cast<std::uint64_t>(canon::integer(v.find("next_cut"), 1));
        dynamics = canon::flag(v.find("dynamics"));
        profile = dynamics && line->profile && !line->profile->empty() ? line->profile.get() : nullptr;
        if (const auto made = canon::string(v.find("profile")); made != (profile ? profile->hash : std::string()))
            return trf("the state was made with other speeds and grades of the line (%s, here %s)", made.empty() ? "-" : made.c_str(),
                       profile ? profile->hash.c_str() : "-");
        if (const Value* list = v.find("tasks"); list && list->is_array())
            for (const auto& one : list->items) {
                Task t;
                if (auto error = task_from(one, t); !error.empty()) return error;
                tasks.push_back(std::move(t));
                tasks_done.push_back(static_cast<Tick>(canon::integer(one.find("done"))));
            }
        link = canon::flag(v.find("link"), true);
        dnc = canon::string(v.find("dnc"), "none");
        std::string error;
        const auto fail = [&](const std::string& key, const Value& at) {
            if (error.empty()) error = trf("«%s» is not on this line (%s)", key.c_str(), at.where().c_str());
        };
        if (const Value* list = v.find("false_occupancy"); list && list->is_array())
            for (const auto& item : list->items) {
                const auto id = in.section(item.string);
                if (id == SectionId::none) fail(item.string, item);
                else false_occ.insert(id);
            }
        const auto switches = [&](const char* name, std::set<SwitchId>& set) {
            if (const Value* list = v.find(name); list && list->is_array())
                for (const auto& item : list->items) {
                    const auto id = in.sw(item.string);
                    if (id == SwitchId::none) fail(item.string, item);
                    else set.insert(id);
                }
        };
        switches("no_control", lost);
        switches("run_through", trailed);
        if (const Value* list = v.find("lamps"); list && list->is_object())
            for (const auto& [key, fault] : list->members) {
                const auto id = in.signal(key);
                if (id == SignalId::none) fail(key, fault);
                else lamps[id] = fault.string == "red" ? LampFault::red : LampFault::permissive;
            }
        const auto dues = [&](const char* name, std::vector<Tick>& due) {
            if (const Value* list = v.find(name); list && list->is_object())
                for (const auto& [key, tick] : list->members) {
                    const auto id = in.station(key);
                    if (id == StationId::none) fail(key, tick);
                    else due[ix(id)] = static_cast<Tick>(canon::integer(&tick));
                }
        };
        dues("directive_due", directive_due);
        dues("accept_due", accept_due);
        if (const Value* asks = v.find("ask_after"); asks && asks->is_array())
            for (const auto& one : asks->items) {
                if (!one.is_array() || one.items.size() != 3) continue;
                const auto id = in.stretch(one.items[0].string);
                if (id == StretchId::none) {
                    fail(one.items[0].string, one);
                    continue;
                }
                const auto& tracks = in.at(id).tracks;
                for (std::size_t k = 0; k < tracks.size(); ++k)
                    if (tracks[k].name == one.items[1].string)
                        ask_after[{static_cast<std::uint16_t>(id), static_cast<std::uint8_t>(k)}] = static_cast<Tick>(canon::integer(&one.items[2]));
            }
        // A stretch's track by its name and its track's: its key, or none (said).
        const auto track_key = [&](const Value& one) -> std::optional<std::pair<std::uint16_t, std::uint8_t>> {
            const auto id = in.stretch(one.items[0].string);
            if (id == StretchId::none) {
                fail(one.items[0].string, one);
                return std::nullopt;
            }
            const auto& tracks = in.at(id).tracks;
            for (std::size_t k = 0; k < tracks.size(); ++k)
                if (tracks[k].name == one.items[1].string) return std::pair{static_cast<std::uint16_t>(id), static_cast<std::uint8_t>(k)};
            fail(one.items[1].string, one);
            return std::nullopt;
        };
        if (const Value* holds = v.find("hand_holds"); holds && holds->is_array())
            for (const auto& one : holds->items) {
                if (!one.is_array() || one.items.size() != 4) continue;
                if (const auto key = track_key(one))
                    hand_holds[*key] = HandHold{static_cast<Tick>(canon::integer(&one.items[2])), canon::integer(&one.items[3]) != 0};
            }
        if (const Value* list = v.find("bot_arrivals"); list && list->is_array())
            for (const auto& one : list->items) {
                if (!one.is_array() || one.items.size() != 4) continue;
                BotArrival a;
                if (const auto key = track_key(one); key && canon::read_hex(&one.items[3], a.token)) {
                    a.key = *key;
                    a.user = static_cast<std::uint32_t>(canon::integer(&one.items[2]));
                    bot_arrivals.push_back(a);
                }
            }
        if (const Value* list = v.find("waits"); list && list->is_array())
            for (const auto& one : list->items) {
                if (!one.is_array() || one.items.size() != 4) continue;
                if (const auto key = track_key(one))
                    waits[{key->first, key->second, static_cast<std::int8_t>(canon::integer(&one.items[2]))}] = static_cast<Tick>(canon::integer(&one.items[3]));
            }
        if (const Value* list = v.find("trains"); list && list->is_array())
            for (const auto& o : list->items) {
                Train t;
                t.id = static_cast<TrainId>(canon::integer(o.find("id")));
                t.number = canon::string(o.find("number"));
                t.kind = static_cast<std::uint8_t>(canon::integer(o.find("kind")));
                t.dir = static_cast<std::int8_t>(canon::integer(o.find("dir"), 1));
                t.length_mm = static_cast<std::int32_t>(canon::integer(o.find("length")));
                t.vmax_mm_s = static_cast<std::int32_t>(canon::integer(o.find("vmax")));
                if (const Value* edges = o.find("edges"); edges && edges->is_array())
                    for (const auto& e : edges->items) {
                        const auto edge = static_cast<std::uint32_t>(canon::integer(&e, -1));
                        if (edge >= in.edges.size()) fail(t.number, e);
                        else t.edges.push_back(edge);
                    }
                if (t.edges.empty()) {
                    fail(t.number, o);
                    continue;
                }
                t.head_mm = static_cast<std::int32_t>(canon::integer(o.find("head")));
                t.speed_mm_s = static_cast<std::int32_t>(canon::integer(o.find("speed")));
                if (const Value* stops = o.find("stops"); stops && stops->is_array())
                    for (const auto& one : stops->items) {
                        if (!one.is_array() || (one.items.size() != 3 && one.items.size() != 6)) continue;
                        const auto station = in.station(one.items[0].string);
                        if (station == StationId::none) {
                            fail(one.items[0].string, one);
                            continue;
                        }
                        Train::Stop stop{station, static_cast<std::uint32_t>(one.items[1].number), one.items[2].boolean};
                        if (one.items.size() == 6) {
                            stop.depart_tick = static_cast<Tick>(canon::integer(&one.items[3]));
                            stop.end = one.items[4].boolean;
                            stop.technical = one.items[5].boolean;
                        }
                        t.stops.push_back(stop);
                    }
                if (const Value* until = o.find("dwell_until")) {
                    t.dwelling = true;
                    t.dwell_until = static_cast<Tick>(canon::integer(until));
                }
                t.held = canon::flag(o.find("held"));
                t.shunting = canon::flag(o.find("shunting"));
                t.restricted = canon::flag(o.find("restricted"));
                t.stood = canon::flag(o.find("stood"));
                if (const Value* last = o.find("last_station")) {
                    t.last_station = in.station(last->string);
                    if (t.last_station == StationId::none) fail(last->string, *last);
                }
                t.cars = static_cast<std::int32_t>(canon::integer(o.find("cars")));
                t.cars_mm = static_cast<std::int32_t>(canon::integer(o.find("cars_mm")));
                t.ahead = static_cast<std::int32_t>(canon::integer(o.find("ahead")));
                t.loco = canon::flag(o.find("loco"), true);
                t.coupling = canon::flag(o.find("coupling"));
                t.order_mm = static_cast<std::int32_t>(canon::integer(o.find("order")));
                if (const Value* dyn = o.find("dyn"); dyn && dyn->is_array() && dyn->items.size() == 6) {
                    t.dynamic = true;
                    std::int32_t* fields[] = {&t.dyn.vmax_mm_s, &t.dyn.accel_mm_s2, &t.dyn.brake_mm_s2, &t.dyn.power_w_t, &t.dyn.resist_mm_s2, &t.dyn.resist100_mm_s2};
                    for (std::size_t k = 0; k < 6; ++k) *fields[k] = static_cast<std::int32_t>(canon::integer(&dyn->items[k]));
                }
                trains.push_back(std::move(t));
            }
        if (const Value* list = v.find("waiting"); list && list->is_array())
            for (const auto& item : list->items) {
                TrainPlan plan;
                if (auto e = train_plan_from(item, plan); !e.empty()) return e;
                waiting.push_back(std::move(plan));
            }
        return error;
    }
};

Simulator::Simulator(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

namespace {
Settings rules_of(const Scenario& scenario) {
    auto settings = scenario.professional ? professional_settings() : game_settings();
    settings.beyond_consent = !scenario.no_beyond_consent;
    if (scenario.quick_release)
        settings.cancel_train = settings.cancel_shunting = settings.release_train = settings.release_shunting = settings.cancel_free;
    return settings;
}
} // namespace

Simulator::Simulator(std::shared_ptr<const Line> line, const Scenario& scenario)
    : impl_(std::make_unique<Impl>(std::move(line), rules_of(scenario), scenario.seed)) {
    auto& m = *impl_;
    m.start_s = scenario.start_s;
    m.dynamics = scenario.dynamics;
    m.profile = m.dynamics && m.line->profile && !m.line->profile->empty() ? m.line->profile.get() : nullptr;
    m.world.set_rules(scenario.professional);
    m.dnc = scenario.dnc_bot ? "bot" : "none";
    m.world.set_dnc_present(scenario.dnc_bot);
    for (const auto& hold : scenario.controls) {
        const auto station = m.in.station(hold.station);
        if (station != StationId::none) m.world.set_control(station, hold.control, hold.control == Control::dsp ? hold.user : 0);
    }
    for (const auto& name : scenario.compound)
        if (const auto station = m.in.station(name); station != StationId::none) m.world.set_compound(station, true);
    m.waiting = scenario.trains;
    m.plans = scenario.trains;
    m.tasks = scenario.tasks;
    m.tasks_done.assign(m.tasks.size(), 0);
    std::stable_sort(m.waiting.begin(), m.waiting.end(), [](const TrainPlan& a, const TrainPlan& b) { return a.at_s < b.at_s; });
    m.start = canon::object();
    canon::put(m.start, "scenario", scenario_value(scenario));
}

Simulator::~Simulator() = default;

std::unique_ptr<Simulator> Simulator::restore(std::shared_ptr<const Line> line, const Value& snapshot, std::string& error) {
    const Value* sim = snapshot.is_object() ? snapshot.find("sim") : nullptr;
    if (!sim) {
        error = trf("the snapshot has no state (%s)", snapshot.where().c_str());
        return nullptr;
    }
    if (const auto hash = canon::string(snapshot.find("infra")); hash != line->infra->hash) {
        error = trf("the snapshot is of another line (its track differs: %s, here %s)", hash.c_str(), line->infra->hash.c_str());
        return nullptr;
    }
    auto impl = std::make_unique<Impl>(std::move(line), game_settings(), 0);
    error = impl->load(*sim);
    if (!error.empty()) return nullptr;
    impl->plans = impl->waiting;
    impl->start = canon::object();
    canon::put(impl->start, "snapshot", snapshot);
    return std::unique_ptr<Simulator>(new Simulator(std::move(impl)));
}

std::unique_ptr<Simulator> Simulator::go_on(std::shared_ptr<const Line> line, const HistoryPlayer& at) {
    auto impl = std::make_unique<Impl>(std::move(line), at.world().settings(), 0);
    const auto& in = impl->in;
    impl->world.assign(*at.world().copy());
    impl->start_s = at.start_s();
    const auto& field = at.field();
    std::set<TrainId> ids;
    for (const auto& one : field.trains) {
        const auto& e = one.extent;
        if (e.edges.empty()) continue;
        if (e.train == TrainId::none || !ids.insert(e.train).second) {
            for (const auto edge : e.edges) impl->false_occ.insert(in.edges[edge].section);
            continue;
        }
        Train t;
        t.id = e.train;
        t.number = e.number.empty() ? "id " + std::to_string(static_cast<std::uint64_t>(e.train)) : e.number;
        t.kind = e.kind;
        t.edges = e.edges;
        // The way it runs over its first edge: off the node it shares with the second one.
        t.dir = e.dir != 0 ? e.dir : std::int8_t{1};
        if (e.edges.size() > 1) {
            const auto& next = in.edges[e.edges[1]];
            for (const std::int8_t dir : {std::int8_t{1}, std::int8_t{-1}})
                if (const auto from = in.far_node(e.edges[0], -dir); from == next.a || from == next.b) {
                    t.dir = dir;
                    break;
                }
        }
        // So much of an edge as the history says; of the whole of it, all but a bit before its end.
        constexpr std::int32_t bit = 1000;
        const auto covered = [&](const std::size_t i) -> std::array<std::int32_t, 2> { // along the way it runs
            const auto length = in.edges[e.edges[i]].length_mm;
            auto [low, high] = i < e.covers.size() ? e.covers[i] : std::array<std::int32_t, 2>{0, length};
            low = std::clamp(low, 0, length);
            high = std::clamp(high, low, length);
            if (impl->way_on(t, i) < 0) std::tie(low, high) = std::pair{length - high, length - low};
            if (i == 0 && high == length) high = std::max(low + (length - low) / 2, length - bit);
            if (i + 1 == e.edges.size() && low == 0 && i != 0) low = std::max(high / 2, high - bit);
            return {low, high};
        };
        t.head_mm = std::max(1, covered(0)[1]);
        std::int64_t length = 0;
        for (std::size_t i = 0; i < e.edges.size(); ++i) {
            const auto [low, high] = covered(i);
            length += i + 1 == e.edges.size() ? high - low : i == 0 ? t.head_mm : in.edges[e.edges[i]].length_mm;
        }
        t.length_mm = static_cast<std::int32_t>(std::clamp<std::int64_t>(length, 1, 3'000'000));
        t.vmax_mm_s = mm_s(t.kind == 0 ? 100 : t.kind == 3 ? 40 : 80);
        t.held = e.standing;
        t.shunting = t.kind == 3;
        t.stood = e.standing;
        impl->next_train = std::max(impl->next_train, static_cast<std::uint64_t>(t.id) + 1);
        impl->trains.push_back(std::move(t));
    }
    std::sort(impl->trains.begin(), impl->trains.end(), [](const Train& a, const Train& b) { return a.id < b.id; });
    impl->lost.insert(field.faults.no_control.begin(), field.faults.no_control.end());
    impl->trailed.insert(field.faults.run_through.begin(), field.faults.run_through.end());
    impl->lamps.insert(field.faults.lamps.begin(), field.faults.lamps.end());
    impl->start = canon::object();
    std::unique_ptr<Simulator> sim(new Simulator(std::move(impl)));
    canon::put(sim->impl_->start, "snapshot", sim->snapshot());
    return sim;
}

const Line& Simulator::line() const {
    return *impl_->line;
}
std::shared_ptr<const Line> Simulator::line_ptr() const {
    return impl_->line;
}
const World& Simulator::world() const {
    return impl_->world;
}
const Infrastructure& Simulator::infra() const {
    return impl_->in;
}
Tick Simulator::tick() const {
    return impl_->world.state().tick;
}
std::int64_t Simulator::start_s() const {
    return impl_->start_s;
}
std::int64_t Simulator::middle_mm(const Train& train) const {
    if (train.edges.empty()) return 0;
    return impl_->at_mm(train) - static_cast<std::int64_t>(train.dir) * train.length_mm / 2;
}

const std::vector<Train>& Simulator::trains() const {
    return impl_->trains;
}
const std::vector<TrainPlan>& Simulator::waiting() const {
    return impl_->waiting;
}
const std::vector<Task>& Simulator::tasks() const {
    return impl_->tasks;
}
const std::vector<Tick>& Simulator::tasks_done() const {
    return impl_->tasks_done;
}
bool Simulator::dynamics() const {
    return impl_->dynamics;
}
Simulator::Under Simulator::under(const Train& train) const {
    return impl_->under(train);
}
const std::vector<TrainPlan>& Simulator::plans() const {
    return impl_->plans;
}
bool Simulator::false_occupancy(SectionId section) const {
    return impl_->false_occ.contains(section);
}
bool Simulator::no_control(SwitchId sw) const {
    return impl_->lost.contains(sw);
}
bool Simulator::run_through(SwitchId sw) const {
    return impl_->trailed.contains(sw);
}
LampFault Simulator::lamp(SignalId signal) const {
    const auto found = impl_->lamps.find(signal);
    return found == impl_->lamps.end() ? LampFault::none : found->second;
}
bool Simulator::link_up() const {
    return impl_->link;
}
const std::string& Simulator::dnc() const {
    return impl_->dnc;
}

std::uint64_t Simulator::submit(const Actor& actor, CommandBody body, std::string reason, std::uint64_t confirm) {
    Command c;
    c.id = impl_->next_command++;
    c.actor = actor;
    c.body = std::move(body);
    c.reason = std::move(reason);
    c.confirm = confirm;
    const auto id = c.id;
    impl_->queue.push_back({std::move(c), std::nullopt});
    return id;
}

void Simulator::act(SimAction action) {
    impl_->queue.push_back({std::nullopt, std::move(action)});
}

void Simulator::say(const JournalKind kind, const StationId station, std::string text) {
    impl_->note(kind, station, std::move(text));
    // Told between the steps: with those of the next one.
    impl_->mark_notes.push_back(std::move(impl_->notes.back()));
    impl_->notes.pop_back();
}

void Simulator::replay(const Input& input) {
    if (input.command) (void)submit(input.command->actor, input.command->body, input.command->reason, input.command->confirm);
    else if (input.action) act(*input.action);
}

std::size_t Simulator::queued() const { return impl_->queue.size(); }

const StepOutput& Simulator::last() const {
    return impl_->out;
}

const std::vector<GraphEvent>& Simulator::graph_log() const { return impl_->graph_log; }
std::uint64_t Simulator::graph_dropped() const { return impl_->graph_dropped; }
const std::vector<GraphMark>& Simulator::mark_log() const { return impl_->mark_log; }
std::uint64_t Simulator::marks_dropped() const { return impl_->marks_dropped; }
const std::vector<GraphMark>& Simulator::marks() const { return impl_->marks; }
std::string Simulator::mark(const GraphMark& mark, const Actor& from, const std::string& author, const StationId seat) {
    return impl_->mark(mark, from, author, seat);
}

void Simulator::set_watcher(WorldWatcher* const watcher) {
    impl_->world.set_watcher(watcher);
}

void Simulator::set_outside() {
    impl_->outside = true;
    impl_->inputs.clear();
}

bool Simulator::outside() const {
    return impl_->outside;
}

void Simulator::set_field(Field field) {
    impl_->outside_field = std::move(field);
}

void Simulator::set_switch(const SwitchId sw, const bool minus) {
    impl_->world.set_switch(sw, minus);
}

void Simulator::set_automation(const StationId station, const bool on) {
    if (on) impl_->automated.insert(station);
    else impl_->automated.erase(station);
}

bool Simulator::automation(const StationId station) const {
    return impl_->automated.contains(station);
}

void Simulator::set_start_s(const std::int64_t start_s) {
    impl_->start_s = start_s;
}

const StepOutput& Simulator::step() {
    impl_->step();
    return impl_->out;
}

Value Simulator::snapshot() const {
    Value v = canon::object();
    canon::put(v, "format", canon::number(format_version));
    canon::put(v, "rules", canon::number(rules_version));
    canon::put(v, "line", canon::text(impl_->line->file));
    canon::put(v, "infra", canon::text(impl_->in.hash));
    canon::put(v, "sim", impl_->value());
    return v;
}

std::string Simulator::state_text() const {
    return canonical_text(impl_->value());
}

std::string Simulator::hash() const {
    return hash_text(state_text());
}

const Value& Simulator::start() const {
    return impl_->start;
}

const std::vector<Input>& Simulator::inputs() const {
    return impl_->inputs;
}

} // namespace openrts::signalling::sim

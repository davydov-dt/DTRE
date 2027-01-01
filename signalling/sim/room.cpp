// A line with several people at its consoles (include/openrts/signalling/sim/room.hpp).

#include <openrts/signalling/sim/room.hpp>

#include <openrts/signalling/canonical.hpp>
#include <openrts/signalling/sim/recording.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <variant>

namespace openrts::signalling::sim {

using core::json5::Value;
using ui::tr;
using ui::trf;

namespace {

constexpr int most_steps_a_call = 40;  // the time slows down rather than skip
constexpr Tick trains_period = 10;     // the trainer's trains go out once a second
constexpr int fastest = 10;            // the most a console may ask of a line the room itself steps

Value parse(const std::string_view text, const char* what, std::string& error) {
    auto parsed = core::json5::parse(text);
    if (!parsed.ok() || !parsed.value->is_object()) {
        error = trf("a «%s» message does not read (%s)", what, parsed.ok() ? tr("not an object") : parsed.error.c_str());
        return canon::object();
    }
    return std::move(*parsed.value);
}

template <class Id, class KeyOf> Value keys_value(const std::vector<Id>& list, KeyOf key_of) {
    Value v = canon::array();
    for (const auto id : list) v.items.push_back(canon::text(key_of(id)));
    return v;
}

template <class Id, class Find> void keys_from(const Value* v, std::vector<Id>& list, Find find) {
    list.clear();
    if (!v || !v->is_array()) return;
    for (const auto& item : v->items) {
        if (!item.is_string()) continue;
        if (const Id id = find(item.string); id != Id::none) list.push_back(id);
    }
}

} // namespace

// --- The trainer's own state

bool TrainerState::has_false_occupancy(const SectionId id) const {
    return std::find(false_occupancy.begin(), false_occupancy.end(), id) != false_occupancy.end();
}
bool TrainerState::has_no_control(const SwitchId id) const {
    return std::find(no_control.begin(), no_control.end(), id) != no_control.end();
}
bool TrainerState::has_run_through(const SwitchId id) const {
    return std::find(run_through.begin(), run_through.end(), id) != run_through.end();
}
LampFault TrainerState::lamp(const SignalId id) const {
    for (const auto& [signal, fault] : lamps)
        if (signal == id) return fault;
    return LampFault::none;
}

TrainerState trainer_state(const Simulator& sim) {
    const auto& in = sim.infra();
    TrainerState s;
    for (std::size_t i = 0; i < in.sections.size(); ++i)
        if (sim.false_occupancy(static_cast<SectionId>(i))) s.false_occupancy.push_back(static_cast<SectionId>(i));
    for (std::size_t i = 0; i < in.switches.size(); ++i) {
        if (sim.no_control(static_cast<SwitchId>(i))) s.no_control.push_back(static_cast<SwitchId>(i));
        if (sim.run_through(static_cast<SwitchId>(i))) s.run_through.push_back(static_cast<SwitchId>(i));
    }
    for (std::size_t i = 0; i < in.signals.size(); ++i)
        if (const auto fault = sim.lamp(static_cast<SignalId>(i)); fault != LampFault::none) s.lamps.emplace_back(static_cast<SignalId>(i), fault);
    s.link_up = sim.link_up();
    s.dnc = sim.dnc();
    for (const auto& t : sim.trains()) {
        TrainerTrain train;
        train.number = t.number;
        train.dir = t.dir;
        if (!t.edges.empty()) train.section = in.edges[t.edges.front()].section;
        train.speed_kmh = static_cast<std::int32_t>(std::lround(t.speed_mm_s * 0.0036));
        train.held = t.held;
        train.dwelling = t.dwelling;
        train.shunting = t.shunting;
        train.length_m = t.length_mm / 1000;
        const auto cars = consist(t);
        train.cars = cars.cars;
        train.ahead = cars.ahead;
        train.loco = t.loco;
        train.coupling = t.coupling;
        train.at_mm = sim.middle_mm(t);
        train.order_m = (t.order_mm + 999) / 1000;
        s.trains.push_back(std::move(train));
    }
    s.waiting = static_cast<std::uint32_t>(sim.waiting().size());
    if (!sim.waiting().empty()) {
        s.next_number = sim.waiting().front().number;
        s.next_at_s = sim.waiting().front().at_s;
    }
    s.queued = static_cast<std::uint32_t>(sim.queued());
    for (std::size_t i = 0; i < sim.tasks().size(); ++i) s.tasks.push_back({sim.tasks()[i].text, sim.tasks()[i].by_s, sim.tasks_done()[i]});
    return s;
}

std::string trainer_text(const TrainerState& s, const Infrastructure& in) {
    Value v = canon::object();
    if (!s.false_occupancy.empty()) canon::put(v, "false_occupancy", keys_value(s.false_occupancy, [&](SectionId id) { return in.at(id).key; }));
    if (!s.no_control.empty()) canon::put(v, "no_control", keys_value(s.no_control, [&](SwitchId id) { return in.at(id).key; }));
    if (!s.run_through.empty()) canon::put(v, "run_through", keys_value(s.run_through, [&](SwitchId id) { return in.at(id).key; }));
    if (!s.lamps.empty()) {
        Value lamps = canon::object();
        for (const auto& [signal, fault] : s.lamps) canon::put(lamps, in.at(signal).key, canon::text(fault == LampFault::red ? "red" : "permissive"));
        canon::put(v, "lamps", std::move(lamps));
    }
    if (!s.link_up) canon::put(v, "link", canon::boolean(false));
    canon::put(v, "dnc", canon::text(s.dnc));
    Value trains = canon::array();
    for (const auto& t : s.trains) {
        Value one = canon::object();
        canon::put(one, "number", canon::text(t.number));
        canon::put(one, "dir", canon::number(t.dir));
        if (t.section != SectionId::none) canon::put(one, "section", canon::text(in.at(t.section).key));
        if (t.speed_kmh != 0) canon::put(one, "kmh", canon::number(t.speed_kmh));
        if (t.held) canon::put(one, "held", canon::boolean(true));
        if (t.dwelling) canon::put(one, "dwelling", canon::boolean(true));
        if (t.shunting) canon::put(one, "shunting", canon::boolean(true));
        if (t.length_m > 0) canon::put(one, "length", canon::number(t.length_m));
        if (t.cars != 0) canon::put(one, "cars", canon::number(t.cars));
        if (t.ahead != 0) canon::put(one, "ahead", canon::number(t.ahead));
        if (!t.loco) canon::put(one, "loco", canon::boolean(false));
        if (t.coupling) canon::put(one, "coupling", canon::boolean(true));
        if (t.at_mm != 0) canon::put(one, "at", canon::number(static_cast<double>(t.at_mm)));
        if (t.order_m != 0) canon::put(one, "order", canon::number(t.order_m));
        trains.items.push_back(std::move(one));
    }
    canon::put(v, "trains", std::move(trains));
    if (s.waiting != 0) {
        canon::put(v, "waiting", canon::number(s.waiting));
        canon::put(v, "next", canon::text(s.next_number));
        canon::put(v, "next_at", canon::number(s.next_at_s));
    }
    if (s.queued != 0) canon::put(v, "queued", canon::number(s.queued));
    if (!s.tasks.empty()) {
        Value tasks = canon::array();
        for (const auto& t : s.tasks) {
            Value one = canon::object();
            canon::put(one, "text", canon::text(t.text));
            if (t.by_s != 0) canon::put(one, "by", canon::number(static_cast<double>(t.by_s)));
            if (t.done != 0) canon::put(one, "done", canon::number(static_cast<double>(t.done)));
            tasks.items.push_back(std::move(one));
        }
        canon::put(v, "tasks", std::move(tasks));
    }
    return core::json5::write(v);
}

std::string trainer_from(const std::string_view text, const Infrastructure& in, TrainerState& out) {
    std::string error;
    const Value v = parse(text, "sig_trainer", error);
    if (!error.empty()) return error;
    TrainerState s;
    keys_from(v.find("false_occupancy"), s.false_occupancy, [&](const std::string& k) { return in.section(k); });
    keys_from(v.find("no_control"), s.no_control, [&](const std::string& k) { return in.sw(k); });
    keys_from(v.find("run_through"), s.run_through, [&](const std::string& k) { return in.sw(k); });
    if (const Value* lamps = v.find("lamps"); lamps && lamps->is_object())
        for (const auto& [key, fault] : lamps->members)
            if (const auto id = in.signal(key); id != SignalId::none)
                s.lamps.emplace_back(id, canon::string(&fault) == "red" ? LampFault::red : LampFault::permissive);
    s.link_up = canon::flag(v.find("link"), true);
    s.dnc = canon::string(v.find("dnc"), "none");
    if (const Value* trains = v.find("trains"); trains && trains->is_array())
        for (const auto& one : trains->items) {
            TrainerTrain t;
            t.number = canon::string(one.find("number"));
            t.dir = static_cast<std::int8_t>(canon::integer(one.find("dir"), 1));
            t.section = in.section(canon::string(one.find("section")));
            t.speed_kmh = static_cast<std::int32_t>(canon::integer(one.find("kmh")));
            t.held = canon::flag(one.find("held"));
            t.dwelling = canon::flag(one.find("dwelling"));
            t.shunting = canon::flag(one.find("shunting"));
            t.length_m = static_cast<std::int32_t>(canon::integer(one.find("length")));
            t.cars = static_cast<std::int32_t>(canon::integer(one.find("cars")));
            t.ahead = static_cast<std::int32_t>(canon::integer(one.find("ahead")));
            t.loco = canon::flag(one.find("loco"), true);
            t.coupling = canon::flag(one.find("coupling"));
            t.at_mm = canon::integer(one.find("at"));
            t.order_m = static_cast<std::int32_t>(canon::integer(one.find("order")));
            s.trains.push_back(std::move(t));
        }
    s.waiting = static_cast<std::uint32_t>(canon::integer(v.find("waiting")));
    s.next_number = canon::string(v.find("next"));
    s.next_at_s = static_cast<std::uint32_t>(canon::integer(v.find("next_at")));
    s.queued = static_cast<std::uint32_t>(canon::integer(v.find("queued")));
    if (const Value* tasks = v.find("tasks"); tasks && tasks->is_array())
        for (const auto& one : tasks->items)
            s.tasks.push_back({canon::string(one.find("text")), canon::integer(one.find("by")), static_cast<Tick>(canon::integer(one.find("done")))});
    out = std::move(s);
    return {};
}

// --- A real line's trains

namespace {

// 1 to be loaded, 2 to be unloaded; anything else: nowhere.
[[nodiscard]] std::uint8_t work_action(const Value* v) {
    const auto action = canon::integer(v);
    return static_cast<std::uint8_t>(action == 1 || action == 2 ? action : 0);
}

} // namespace

std::string trains_text(const std::vector<LineTrain>& trains, const Infrastructure& in, const diagram::CrossingStates& crossings) {
    Value v = canon::object();
    Value list = canon::array();
    for (const auto& t : trains) {
        Value row = canon::array();
        row.items = {canon::number(static_cast<double>(t.id)),
                     canon::text(t.number),
                     canon::number(t.kind),
                     canon::number(static_cast<double>(t.who)),
                     canon::text(t.driver),
                     canon::number(static_cast<double>(t.state)),
                     canon::text(t.section == SectionId::none ? std::string() : in.at(t.section).key),
                     canon::number(t.dir),
                     canon::number(t.speed_kmh),
                     // Since the train's card: an older console reads the nine above and stops.
                     canon::number(t.length_m),
                     canon::number(t.mass_t),
                     canon::number(t.axles),
                     canon::number(t.cars),
                     canon::number(t.engines),
                     canon::text(t.loco)};
        // Where its cars go, when some do: an older console stops before it. And its place after them,
        // the list empty when they go nowhere.
        if (!t.works.empty() || t.at_mm) {
            Value works = canon::array();
            for (const auto& w : t.works) {
                Value one = canon::array();
                one.items = {canon::number(w.action), canon::text(w.name), canon::text(w.tracks), canon::number(w.cars), canon::boolean(w.by_hand)};
                works.items.push_back(std::move(one));
            }
            row.items.push_back(std::move(works));
        }
        if (t.at_mm) row.items.push_back(canon::number(static_cast<double>(*t.at_mm)));
        list.items.push_back(std::move(row));
    }
    canon::put(v, "trains", std::move(list));
    if (!crossings.empty()) {
        Value rows = canon::array();
        for (const auto& [id, state] : crossings) {
            Value row = canon::array();
            row.items = {canon::number(id), canon::number(static_cast<double>(state))};
            rows.items.push_back(std::move(row));
        }
        canon::put(v, "crossings", std::move(rows));
    }
    return core::json5::write(v);
}

std::string trains_from(const std::string_view text, const Infrastructure& in, std::vector<LineTrain>& out, diagram::CrossingStates* crossings) {
    std::string error;
    const Value v = parse(text, "sig_trains", error);
    if (!error.empty()) return error;
    std::vector<LineTrain> trains;
    if (const Value* list = v.find("trains"); list && list->is_array())
        for (const auto& row : list->items) {
            if (!row.is_array() || row.items.size() < 9) continue;
            LineTrain t;
            t.id = static_cast<std::uint64_t>(canon::integer(&row.items[0]));
            t.number = canon::string(&row.items[1]);
            t.kind = static_cast<std::uint8_t>(canon::integer(&row.items[2]));
            t.who = static_cast<LineTrain::Who>(std::clamp<std::int64_t>(canon::integer(&row.items[3]), 0, 2));
            t.driver = canon::string(&row.items[4]);
            t.state = static_cast<LineTrain::State>(std::clamp<std::int64_t>(canon::integer(&row.items[5]), 0, 2));
            t.section = in.section(canon::string(&row.items[6]));
            t.dir = static_cast<std::int8_t>(canon::integer(&row.items[7]));
            t.speed_kmh = static_cast<std::int32_t>(canon::integer(&row.items[8]));
            if (row.items.size() >= 15) {
                const auto count = [&](const std::size_t i) { return static_cast<std::int32_t>(std::clamp<std::int64_t>(canon::integer(&row.items[i]), 0, 1000000)); };
                t.length_m = count(9);
                t.mass_t = count(10);
                t.axles = count(11);
                t.cars = count(12);
                t.engines = count(13);
                t.loco = canon::string(&row.items[14]);
            }
            if (row.items.size() >= 16 && row.items[15].is_array())
                for (const auto& one : row.items[15].items) {
                    if (!one.is_array() || one.items.size() < 5) continue;
                    t.works.push_back({.action = work_action(&one.items[0]),
                                       .name = canon::string(&one.items[1]),
                                       .tracks = canon::string(&one.items[2]),
                                       .cars = static_cast<std::int32_t>(std::clamp<std::int64_t>(canon::integer(&one.items[3]), 0, 100000)),
                                       .by_hand = canon::flag(&one.items[4])});
                }
            if (row.items.size() >= 17 && row.items[16].is_number()) t.at_mm = canon::integer(&row.items[16]);
            trains.push_back(std::move(t));
        }
    out = std::move(trains);
    if (crossings) {
        crossings->clear();
        if (const Value* list = v.find("crossings"); list && list->is_array())
            for (const auto& row : list->items) {
                if (!row.is_array() || row.items.size() < 2) continue;
                const auto state = canon::integer(&row.items[1]);
                if (state == 1 || state == 2) (*crossings)[static_cast<int>(canon::integer(&row.items[0]))] = static_cast<diagram::CrossingState>(state);
            }
    }
    return {};
}

std::string number_ask_text(const NumberAsk& ask) {
    Value v = canon::object();
    canon::put(v, "train", canon::number(static_cast<double>(ask.train)));
    canon::put(v, "number", canon::text(ask.number));
    return core::json5::write(v);
}

std::string number_ask_from(const std::string_view text, NumberAsk& out) {
    std::string error;
    const Value v = parse(text, "sig_train_number", error);
    if (!error.empty()) return error;
    out.train = static_cast<std::uint64_t>(canon::integer(v.find("train")));
    out.number = canon::string(v.find("number"));
    return {};
}

std::string destination_ask_text(const DestinationAsk& ask) {
    constexpr const char* words[] = {"places", "send", "none", "auto"};
    Value v = canon::object();
    canon::put(v, "train", canon::number(static_cast<double>(ask.train)));
    canon::put(v, "what", canon::text(words[static_cast<std::size_t>(ask.what) & 3u]));
    if (ask.what == DestinationAsk::What::send) {
        canon::put(v, "place", canon::text(ask.place));
        canon::put(v, "action", canon::number(ask.action));
    }
    return core::json5::write(v);
}

std::string destination_ask_from(const std::string_view text, DestinationAsk& out) {
    std::string error;
    const Value v = parse(text, "sig_destinations", error);
    if (!error.empty()) return error;
    out = {.train = static_cast<std::uint64_t>(canon::integer(v.find("train")))};
    const auto what = canon::string(v.find("what"));
    if (what == "send") out.what = DestinationAsk::What::send;
    else if (what == "none") out.what = DestinationAsk::What::nowhere;
    else if (what == "auto") out.what = DestinationAsk::What::by_itself;
    else if (what != "places") return "sig_destinations: what is asked?";
    out.place = canon::string(v.find("place"));
    out.action = work_action(v.find("action"));
    if (out.what == DestinationAsk::What::send && out.action == 0) return "sig_destinations: to be loaded or unloaded there?";
    return {};
}

std::string destination_offer_text(const DestinationOffer& offer) {
    Value v = canon::object();
    canon::put(v, "train", canon::number(static_cast<double>(offer.train)));
    Value places = canon::array();
    for (const auto& p : offer.places) {
        Value row = canon::array();
        row.items = {canon::text(p.key),       canon::text(p.name),   canon::text(p.tracks),       canon::text(p.purpose), canon::number(p.action),
                     canon::boolean(p.other_cargo), canon::number(p.km), canon::number(p.cars), canon::number(p.going)};
        places.items.push_back(std::move(row));
    }
    canon::put(v, "places", std::move(places));
    if (!offer.error.empty()) canon::put(v, "error", canon::text(offer.error));
    return core::json5::write(v);
}

std::string destination_offer_from(const std::string_view text, DestinationOffer& out) {
    std::string error;
    const Value v = parse(text, "sig_destinations", error);
    if (!error.empty()) return error;
    DestinationOffer offer{.train = static_cast<std::uint64_t>(canon::integer(v.find("train"))), .error = canon::string(v.find("error"))};
    if (const Value* places = v.find("places"); places && places->is_array())
        for (const auto& row : places->items) {
            if (!row.is_array() || row.items.size() < 9) continue;
            const auto count = [&](const std::size_t i) { return static_cast<std::int32_t>(std::clamp<std::int64_t>(canon::integer(&row.items[i]), 0, 100000)); };
            offer.places.push_back({.key = canon::string(&row.items[0]),
                                    .name = canon::string(&row.items[1]),
                                    .tracks = canon::string(&row.items[2]),
                                    .purpose = canon::string(&row.items[3]),
                                    .action = work_action(&row.items[4]),
                                    .other_cargo = canon::flag(&row.items[5]),
                                    .km = row.items[6].is_number() ? row.items[6].number : 0.0,
                                    .cars = count(7),
                                    .going = count(8)});
        }
    out = std::move(offer);
    return {};
}

// --- The line's offer, a file asked for

std::string line_text(const LineOffer& offer) {
    Value v = canon::object();
    canon::put(v, "main", canon::text(offer.files.main));
    Value files = canon::array();
    for (const auto& [name, text] : offer.files.texts) {
        Value one = canon::array();
        one.items.push_back(canon::text(name));
        one.items.push_back(canon::text(text));
        files.items.push_back(std::move(one));
    }
    canon::put(v, "files", std::move(files));
    canon::put(v, "infra", canon::text(offer.infra));
    canon::put(v, "you", canon::number(offer.you));
    canon::put(v, "name", canon::text(offer.your_name));
    canon::put(v, "trainer", canon::boolean(offer.trainer));
    return core::json5::write(v);
}

std::string line_from(const std::string_view text, LineOffer& out) {
    std::string error;
    const Value v = parse(text, "sig_line", error);
    if (!error.empty()) return error;
    LineOffer offer;
    offer.files.main = canon::string(v.find("main"));
    if (const Value* files = v.find("files"); files && files->is_array())
        for (const auto& one : files->items)
            if (one.is_array() && one.items.size() == 2) offer.files.texts.emplace_back(canon::string(&one.items[0]), canon::string(&one.items[1]));
    offer.infra = canon::string(v.find("infra"));
    offer.you = static_cast<std::uint32_t>(canon::integer(v.find("you")));
    offer.your_name = canon::string(v.find("name"));
    offer.trainer = canon::flag(v.find("trainer"));
    out = std::move(offer);
    return {};
}

std::string save_text(const SaveAsk& ask) {
    Value v = canon::object();
    canon::put(v, "snapshot", canon::boolean(ask.snapshot));
    if (!ask.title.empty()) canon::put(v, "title", canon::text(ask.title));
    return core::json5::write(v);
}

std::string save_from(const std::string_view text, SaveAsk& out) {
    std::string error;
    const Value v = parse(text, "sig_save", error);
    if (!error.empty()) return error;
    out.snapshot = canon::flag(v.find("snapshot"));
    out.title = canon::string(v.find("title"));
    return {};
}

std::string saved_text(const Saved& saved) {
    Value v = canon::object();
    canon::put(v, "snapshot", canon::boolean(saved.snapshot));
    canon::put(v, "text", canon::text(saved.text));
    return core::json5::write(v);
}

std::string saved_from(const std::string_view text, Saved& out) {
    std::string error;
    const Value v = parse(text, "sig_saved", error);
    if (!error.empty()) return error;
    out.snapshot = canon::flag(v.find("snapshot"));
    out.text = canon::string(v.find("text"));
    return {};
}

// --- The room

struct Room::Impl {
    Room& room;
    std::shared_ptr<const Line> line;
    Options options;
    std::unique_ptr<Simulator> sim;

    struct Member {
        std::uint32_t user = 0;
        std::string name;
        bool joined = false; // it asked for the line
        int level = 1;       // what its console understands (session.hpp, console_level): its `join` says
        bool seated = false;
        Role role = Role::dsp;
        StationId station = StationId::none;
        std::vector<std::size_t> sections; // a ДНЦ's, by their index on the line
        std::unique_ptr<LocalSession> session;
        std::map<std::uint64_t, std::uint64_t> asks; // the simulator's number of a command: the console's own
        std::optional<Clock> clock;                  // the last one sent
        std::int64_t start_s = 0;                    // the clock at tick 0 as it was told last
        // The flow's limit (room.hpp).
        double allowance = flow_burst;        // messages it may send now
        std::uint32_t left = 0;               // left since the journal's last line about it
        double told_ago = flow_log_seconds;   // seconds since that line
    };
    // By pointer: a LocalSession's call back into the room may come while the list is walked.
    std::vector<std::unique_ptr<Member>> members;
    std::vector<Outgoing> out;
    std::vector<std::string> log;
    int speed = 1;
    bool paused = false;
    double carry = 0.0;
    int steps = 0;
    std::uint64_t next_session = 2;
    bool people_changed = false;
    TrainerState trainer_sent;
    bool trainer_known = false;
    Tick trains_sent_at = 0;
    // A real line's trains: the host's last list, what the consoles have, the numbers asked.
    std::vector<LineTrain> real_trains;
    diagram::CrossingStates real_crossings, crossings_sent;
    std::vector<LineTrain> real_sent;
    bool real_known = false;
    Tick real_sent_at = 0;
    std::vector<NumberGiven> numbers;
    std::vector<DestinationAsked> destination_asks;
    std::vector<PapersAsked> papers_asks;

    Impl(Room& r, std::shared_ptr<const Line> l, Options o) : room(r), line(std::move(l)), options(o) { fresh(); }

    [[nodiscard]] const Infrastructure& in() const { return *line->infra; }

    // The line's scenario from its start; the stations it gives to «the person» are a bot ДСП's here
    // (the people take theirs by sitting down and asking).
    void fresh() {
        sim = std::make_unique<Simulator>(line, line->scenario);
        if (options.outside) sim->set_outside();
        const auto& st = sim->world().state();
        for (std::size_t i = 0; i < st.stations.size(); ++i) {
            if (st.stations[i].control != Control::dsp || st.stations[i].user != player_user) continue;
            const bool person = std::any_of(members.begin(), members.end(), [&](const auto& m) {
                return m->seated && m->role == Role::dsp && ix(m->station) == i;
            });
            SimAction a;
            a.kind = SimAction::Kind::set_control;
            a.object = in().stations[i].name;
            a.control = person ? Control::nobody : Control::dsp;
            a.user = person ? 0 : dsp_bot_user + static_cast<std::uint32_t>(i);
            sim->act(std::move(a));
        }
        // They act in a tick: the line starts with it made, before anyone sees its state.
        (void)sim->step();
        trainer_known = false;
    }

    [[nodiscard]] Member* find(const std::uint32_t user) {
        for (auto& m : members)
            if (m->user == user) return m.get();
        return nullptr;
    }

    void say(std::string line_text) { log.push_back(std::move(line_text)); }

    void send(const Member& m, const wire::Type type, std::string text) { out.push_back({m.user, type, std::move(text)}); }

    // The flow's limit. `seconds` have passed (the line's own at ×1): every console may send that much more.
    void refill(const double seconds) {
        for (auto& m : members) {
            m->allowance = std::min(flow_burst, m->allowance + flow_a_second * seconds);
            m->told_ago += seconds;
            if (m->left > 0 && m->told_ago >= flow_log_seconds) {
                say(trf("signalling: %s: %u more messages over the limit were left", m->name.c_str(), m->left));
                m->left = 0;
                m->told_ago = 0.0;
            }
        }
    }

    // False: the console sends too fast, this message is left.
    [[nodiscard]] bool within_flow(Member& m, const double cost) {
        if (m.allowance >= cost) {
            m.allowance -= cost;
            return true;
        }
        if (m.told_ago >= flow_log_seconds) {
            // The first one after a quiet time: said at once; the rest are counted for the next line.
            say(trf("signalling: %s sends faster than the limit (%d messages a second, %d at once): the excess is left, its commands are refused",
                    m.name.c_str(), static_cast<int>(flow_a_second), static_cast<int>(flow_burst)));
            m.told_ago = 0.0;
            m.left = 0;
        } else {
            ++m.left;
        }
        return false;
    }

    // A command over the limit: its console is told why it was not taken (by the console's own number of it).
    void refuse_flow(const Member& m, const std::string_view text) {
        if (text.size() > 4096) return; // no command is that long
        const auto parsed = core::json5::parse(text);
        if (!parsed.ok() || !parsed.value->is_object()) return;
        Reply reply;
        reply.command = static_cast<std::uint64_t>(canon::integer(parsed.value->find("ask")));
        if (reply.command == 0) return;
        reply.actor.user = m.user;
        reply.actor.role = m.role;
        reply.outcome = Outcome::refused;
        Reason why;
        why.code = ReasonCode::too_many_commands;
        reply.reasons.push_back(why);
        wire::Type type{};
        std::string out_text;
        if (wire::encode(Message{reply}, in(), type, out_text)) send(m, type, std::move(out_text));
    }

    [[nodiscard]] std::vector<wire::Person> people() const {
        std::vector<wire::Person> list;
        for (const auto& m : members) {
            wire::Person p;
            p.user = m->user;
            p.name = m->name;
            p.seated = m->seated;
            p.role = m->role;
            p.station = m->seated && m->role == Role::dsp ? m->station : StationId::none;
            if (m->seated && m->role == Role::dnc)
                for (const auto s : m->sections) p.sections.push_back(line->sections[s].name);
            list.push_back(std::move(p));
        }
        return list;
    }

    [[nodiscard]] bool person_is_dnc() const {
        return std::any_of(members.begin(), members.end(), [](const auto& m) { return m->seated && m->role == Role::dnc; });
    }

    // What a person leaves is nobody's again: the automation runs it.
    void unseat(Member& m) {
        if (!m.seated) return;
        const auto& st = sim->world().state();
        const auto free_station = [&](const std::size_t i) {
            SimAction a;
            a.kind = SimAction::Kind::set_control;
            a.object = in().stations[i].name;
            a.control = Control::nobody;
            sim->act(std::move(a));
        };
        if (m.role == Role::dsp) {
            const auto& s = st.stations[ix(m.station)];
            if (s.control == Control::dsp && s.user == m.user) free_station(ix(m.station));
            say(trf("signalling: %s has left the seat of the DSP of %s", m.name.c_str(), in().at(m.station).name.c_str()));
        } else {
            for (const auto section : m.sections) {
                for (const auto station : line->sections[section].stations)
                    if (st.stations[ix(station)].control == Control::dc) free_station(ix(station));
                dnc_seat(section, false, {});
            }
            say(trf("signalling: %s has left the seat of the DNC", m.name.c_str()));
        }
        m.seated = false;
        m.session.reset();
        m.asks.clear();
        m.clock.reset();
        m.sections.clear();
        m.station = StationId::none;
        people_changed = true;
    }

    // A dispatch section's ДНЦ came or went: a ДНЦ answers for its stations, or the server does.
    // A line of one section says it as a simulator does, for the whole line.
    void dnc_seat(const std::size_t section, const bool on, const std::string& name) {
        SimAction a;
        a.kind = SimAction::Kind::dnc;
        a.object = on ? "player" : "none";
        a.number = name;
        if (line->sections.size() > 1) a.section = line->sections[section].name;
        sim->act(std::move(a));
    }

    void seat_session(Member& m) {
        SeatOf seat;
        seat.user = m.user;
        seat.session = next_session++;
        seat.name = m.name;
        seat.people = &room;
        seat.level = m.level;
        // What the seat answers for: a ДСП for his station, a ДНЦ for the stations of his sections.
        if (m.role == Role::dsp) seat.districts = {m.station};
        else
            for (const auto s : m.sections) seat.districts.insert(seat.districts.end(), line->sections[s].stations.begin(), line->sections[s].stations.end());
        m.asks.clear();
        m.clock.reset();
        m.session = std::make_unique<LocalSession>(*sim, m.role, m.role == Role::dsp ? m.station : StationId::none, std::move(seat));
        wire::Seated answer;
        answer.ok = true;
        const auto& hello = m.session->hello();
        answer.you = hello.you;
        answer.name = hello.your_name;
        answer.station = hello.station;
        for (const auto s : m.sections) answer.sections.push_back(line->sections[s].name);
        answer.settings = hello.settings;
        answer.start_s = m.start_s = hello.start_s;
        answer.simulator = true;
        answer.voice = options.voice;
        send(m, wire::Type::seated, wire::seated_text(answer, in()));
    }

    void refuse_seat(const Member& m, std::string why) {
        say(trf("signalling: %s: the seat is refused (%s)", m.name.c_str(), why.c_str()));
        wire::Seated answer;
        answer.why = std::move(why);
        send(m, wire::Type::seated, wire::seated_text(answer, in()));
    }

    void take_seat(Member& m, const wire::SeatAsk& ask) {
        if (ask.leave) {
            unseat(m);
            send(m, wire::Type::seated, wire::seated_text(wire::Seated{}, in()));
            return;
        }
        if (ask.role == Role::dsp) {
            if (ask.station == StationId::none || ix(ask.station) >= in().stations.size()) return refuse_seat(m, tr("no such station on the line"));
            for (const auto& other : members)
                if (other.get() != &m && other->seated && other->role == Role::dsp && other->station == ask.station)
                    return refuse_seat(m, trf("station %s: %s sits there as its DSP", in().at(ask.station).name.c_str(), other->name.c_str()));
            // The seat he has, asked again (a console back on its link): the station he holds stays his.
            if (m.seated && m.role == Role::dsp && m.station == ask.station) return seat_session(m);
            unseat(m);
            m.role = Role::dsp;
            m.station = ask.station;
            m.seated = true;
            // A bot ДСП gives the station up to the person who came: he asks for it the game's way.
            const auto& s = sim->world().state().stations[ix(ask.station)];
            if (s.control == Control::dsp && s.user >= dsp_bot_user) {
                SimAction a;
                a.kind = SimAction::Kind::set_control;
                a.object = in().at(ask.station).name;
                a.control = Control::nobody;
                sim->act(std::move(a));
            }
            say(trf("signalling: %s sits as the DSP of %s", m.name.c_str(), in().at(ask.station).name.c_str()));
        } else if (ask.role == Role::dnc) {
            std::vector<std::size_t> wanted;
            for (const auto& name : ask.sections) {
                const auto it = std::find_if(line->sections.begin(), line->sections.end(), [&](const DispatchSection& s) { return s.name == name; });
                if (it == line->sections.end()) return refuse_seat(m, trf("no section «%s» on the line", name.c_str()));
                const auto index = static_cast<std::size_t>(it - line->sections.begin());
                if (std::find(wanted.begin(), wanted.end(), index) == wanted.end()) wanted.push_back(index);
            }
            if (wanted.empty()) return refuse_seat(m, tr("a DNC's seat needs a section"));
            for (const auto& other : members) {
                if (other.get() == &m || !other->seated || other->role != Role::dnc) continue;
                for (const auto index : wanted)
                    if (std::find(other->sections.begin(), other->sections.end(), index) != other->sections.end())
                        return refuse_seat(m, trf("section %s: %s is its DNC", line->sections[index].name.c_str(), other->name.c_str()));
            }
            if (m.seated && m.role == Role::dnc && std::is_permutation(wanted.begin(), wanted.end(), m.sections.begin(), m.sections.end()))
                return seat_session(m);
            unseat(m);
            m.role = Role::dnc;
            m.sections = std::move(wanted);
            m.seated = true;
            for (const auto s : m.sections) dnc_seat(s, true, m.name);
            std::string names;
            for (const auto s : m.sections) names += (names.empty() ? "" : ", ") + line->sections[s].name;
            say(trf("signalling: %s sits as the DNC of %s", m.name.c_str(), names.c_str()));
        } else {
            return refuse_seat(m, tr("a console sits as a DSP or as a DNC"));
        }
        // The seat's own actions take a tick, also while the time stands.
        if (paused) ++steps;
        seat_session(m);
        people_changed = true;
    }

    // A trainer's action from a console: what a person may not do by it is left.
    [[nodiscard]] std::string check(SimAction& a) const {
        using K = SimAction::Kind;
        const auto& st = sim->world().state();
        switch (a.kind) {
        case K::link: return tr("the link's fault is the simulator's own, a server's line has none");
        case K::dnc:
            if (a.object == "player") return tr("a DNC's seat is taken at the console, not by the trainer's menu");
            if (person_is_dnc()) return tr("a person sits as the DNC");
            a.section.clear(); // the menu's bot is the whole line's
            a.number.clear();
            break;
        case K::set_control: {
            const auto id = in().station(a.object);
            if (id == StationId::none) return tr("no such station on the line");
            const auto& s = st.stations[ix(id)];
            if (s.control == Control::dsp && s.user < dnc_bot_user) return trf("station %s: a person holds it", a.object.c_str());
            if (a.control == Control::dsp) a.user = dsp_bot_user + static_cast<std::uint32_t>(ix(id));
            else a.user = 0;
            break;
        }
        case K::compound:
            if (in().station(a.object) == StationId::none) return tr("no such station on the line");
            break;
        default: break;
        }
        return {};
    }

    void receive(Member& m, const std::uint32_t type, const std::string_view text) {
        using T = wire::Type;
        const auto kind = static_cast<T>(type);
        if (!within_flow(m, kind == T::join || kind == T::resync || kind == T::save ? flow_heavy : 1.0)) {
            if (kind == T::command && m.seated) refuse_flow(m, text);
            return;
        }
        if (kind == T::join) {
            m.joined = true;
            m.level = wire::join_level(text);
            LineOffer offer;
            offer.files = *line->files;
            offer.infra = in().hash;
            offer.you = m.user;
            offer.your_name = m.name;
            offer.trainer = options.trainer;
            send(m, T::line, line_text(offer));
            send(m, T::people, wire::people_text(people(), in()));
            if (options.trainer) send(m, T::trainer, trainer_text(trainer_state(*sim), in()));
            if (options.outside) send(m, T::trains, trains_text(real_trains, in(), real_crossings));
            if (m.seated) seat_session(m); // the console came anew on its seat
            return;
        }
        if (!m.joined) return;
        if (kind == T::seat) {
            wire::SeatAsk ask;
            if (auto error = wire::seat_from(text, in(), ask); !error.empty()) return refuse_seat(m, std::move(error));
            take_seat(m, ask);
            return;
        }
        if (kind == T::train_number) {
            NumberAsk ask;
            if (!options.outside || !number_ask_from(text, ask).empty()) return;
            if (!m.seated || m.role != Role::dnc) {
                say(trf("signalling: %s: a train's number is the DNC's to give", m.name.c_str()));
                return;
            }
            numbers.push_back({m.user, m.name, std::move(ask)});
            return;
        }
        if (kind == T::destinations) {
            DestinationAsk ask;
            if (!options.outside || !destination_ask_from(text, ask).empty()) return;
            // The game's cars: a dispatcher's to send, a ДСП's or a ДНЦ's
            // seat; a console that only looks on sends none.
            if (!m.seated) {
                say(trf("signalling: %s: the cars' destinations are for a DSP or a DNC to set", m.name.c_str()));
                return;
            }
            destination_asks.push_back({m.user, m.name, std::move(ask)});
            return;
        }
        if (kind == T::papers) {
            PapersAsk ask;
            if (!options.outside || !papers_ask_from(text, ask).empty()) return;
            if (ask.writes() && !m.seated) {
                say(trf("signalling: %s: a train's cars are for a DSP or a DNC to write of", m.name.c_str()));
                return;
            }
            // One answer to what is asked again before it came.
            if (!ask.writes())
                std::erase_if(papers_asks, [&](const PapersAsked& a) { return a.user == m.user && a.ask.what == ask.what && a.ask.train == ask.train; });
            papers_asks.push_back({m.user, m.name, std::move(ask)});
            return;
        }
        if (kind == T::act || kind == T::set_clock) {
            if (!options.trainer) {
                say(trf("signalling: %s: the trainer's menu is closed to the consoles", m.name.c_str()));
                return;
            }
            if (kind == T::set_clock) {
                wire::ClockAsk ask;
                if (!wire::clock_ask_from(text, ask).empty()) return;
                speed = std::clamp(ask.speed, 1, fastest);
                paused = ask.paused;
                steps += std::clamp(ask.steps, 0, 600);
                return;
            }
            std::string error;
            const Value v = parse(text, "sig_act", error);
            SimAction action;
            if (error.empty()) error = action_from(v, action);
            if (error.empty()) error = check(action);
            if (!error.empty()) {
                say(trf("signalling: %s: the trainer's action is left (%s)", m.name.c_str(), error.c_str()));
                return;
            }
            say(trf("signalling: %s, the trainer: %s", m.name.c_str(), describe(action).c_str()));
            sim->act(std::move(action));
            return;
        }
        if (kind == T::save) {
            SaveAsk ask;
            if (!save_from(text, ask).empty()) return;
            // A real line keeps no inputs: a snapshot is all it can give.
            if (options.outside) ask.snapshot = true;
            Saved saved;
            saved.snapshot = ask.snapshot;
            saved.text = ask.snapshot ? write_snapshot(*sim) : write_recording(make_recording(*sim, ask.title), *sim);
            send(m, T::saved, saved_text(saved));
            return;
        }
        if (!m.seated || !m.session) return;
        wire::Ask ask;
        if (auto error = wire::decode(kind, text, in(), ask); !error.empty()) {
            say(trf("signalling: %s: a message is left (%s)", m.name.c_str(), error.c_str()));
            return;
        }
        struct Visitor {
            Member& m;
            void operator()(wire::CommandAsk& a) const {
                const auto id = m.session->send(std::move(a.body), std::move(a.reason), a.confirm);
                if (id != 0) m.asks[id] = a.id;
            }
            void operator()(const wire::PreviewAsk& a) const { m.session->preview(a.id, a.route); }
            void operator()(const wire::Resync&) const { m.session->resync(); }
            void operator()(const VoiceAction& a) const { m.session->voice(a); }
            void operator()(Document& d) const { m.session->send_document(std::move(d)); }
            void operator()(GraphMark& mark) const { m.session->mark(std::move(mark)); }
        };
        std::visit(Visitor{m}, ask);
    }

    // What the sessions have to say goes out.
    void flush() {
        std::vector<Message> messages;
        // The selector: what one console did, the others see.
        for (auto& m : members)
            if (m->seated && m->session) m->session->refresh();
        for (auto& m : members) {
            if (!m->seated || !m->session) continue;
            m->session->set_clock(speed, paused);
            messages.clear();
            m->session->poll(messages);
            for (auto& message : messages) {
                if (auto* reply = std::get_if<Reply>(&message)) {
                    const auto it = m->asks.find(reply->command);
                    if (it == m->asks.end()) continue; // not asked through this seat
                    reply->command = it->second;
                    m->asks.erase(it); // a command has one reply
                } else if (auto* clock = std::get_if<Clock>(&message)) {
                    // The clock at tick 0 goes only when it is another.
                    if (clock->start_s == m->start_s) clock->start_s = -1;
                    else m->start_s = clock->start_s;
                    if (clock->start_s < 0 && m->clock && m->clock->tick == clock->tick && m->clock->speed == clock->speed && m->clock->paused == clock->paused)
                        continue;
                    m->clock = *clock;
                }
                wire::Type type{};
                std::string text;
                if (wire::encode(message, in(), type, text)) send(*m, type, std::move(text));
            }
        }
        if (people_changed) {
            people_changed = false;
            const auto text = wire::people_text(people(), in());
            for (const auto& m : members)
                if (m->joined) send(*m, wire::Type::people, text);
        }
        if (options.outside) {
            // Who is where goes out at once, a moving train's speed and place once a second.
            const auto steady = [](std::vector<LineTrain> list) {
                for (auto& t : list) {
                    t.speed_kmh = 0;
                    t.section = SectionId::none;
                    t.dir = 0;
                    t.at_mm.reset();
                }
                return list;
            };
            const bool changed = !(real_trains == real_sent);
            const bool due = !real_known || real_crossings != crossings_sent || (changed && (sim->tick() >= real_sent_at + trains_period || !(steady(real_trains) == steady(real_sent))));
            if (due) {
                real_known = true;
                real_sent_at = sim->tick();
                real_sent = real_trains;
                crossings_sent = real_crossings;
                const auto text = trains_text(real_trains, in(), real_crossings);
                for (const auto& m : members)
                    if (m->joined) send(*m, wire::Type::trains, text);
            }
        }
        if (options.trainer) {
            auto now = trainer_state(*sim);
            // The trains move every tick: they go out once a second, the faults at once.
            auto faults_now = now, faults_sent = trainer_sent;
            faults_now.trains.clear();
            faults_sent.trains.clear();
            const bool due = !trainer_known || !(faults_now == faults_sent) || (!(now == trainer_sent) && sim->tick() >= trains_sent_at + trains_period);
            if (due) {
                trainer_known = true;
                trains_sent_at = sim->tick();
                const auto text = trainer_text(now, in());
                trainer_sent = std::move(now);
                for (const auto& m : members)
                    if (m->joined) send(*m, wire::Type::trainer, text);
            }
        }
    }

    // A request or a directive is about a person at the station's seat. A console that left with one
    // on the way (or a directive given a moment after he left) would leave a station nobody can ask
    // for: what is addressed to somebody who does not sit there is void. And a request nobody will
    // answer, its section's ДНЦ gone and no bot one, gets the server's own directive, as on a line
    // without a ДНЦ. All of it the game's way, by commands: a recording plays them as it plays the people's.
    void settle() {
        const auto& st = sim->world().state();
        const Actor server{0, 0, Role::server};
        for (std::size_t i = 0; i < st.stations.size(); ++i) {
            const auto station = static_cast<StationId>(i);
            const auto& s = st.stations[i];
            const auto person = [](const std::uint32_t user) { return user < dnc_bot_user; };
            const auto sits = [&](const std::uint32_t user) {
                return std::any_of(members.begin(), members.end(),
                                   [&](const auto& m) { return m->seated && m->role == Role::dsp && m->station == station && m->user == user; });
            };
            if (s.directive && person(s.directive_user) && !sits(s.directive_user)) {
                // To the ДСП: he is not there to take it. To central control: nobody is there to keep it back.
                const bool to_dsp = s.directive_to == Control::dsp;
                say(to_dsp ? trf("signalling: station %s: the directive is void, its DSP is not at the console", in().stations[i].name.c_str())
                           : trf("signalling: station %s goes to central control, its DSP is not at the console", in().stations[i].name.c_str()));
                (void)sim->submit(Actor{s.directive_user, 0, Role::dsp}, AcceptControl{station, !to_dsp});
            } else if (s.request_user != 0 && person(s.request_user) && !sits(s.request_user)) {
                say(trf("signalling: station %s: the request for control is void, who asked is not at the console", in().stations[i].name.c_str()));
                (void)sim->submit(server, RequestControl{station, false});
            } else if (s.request_user != 0 && !s.directive && sim->dnc() != "bot") {
                const auto section = line->section_of(station);
                const bool answered = std::any_of(members.begin(), members.end(), [&](const auto& m) {
                    return m->seated && m->role == Role::dnc && std::find(m->sections.begin(), m->sections.end(), section) != m->sections.end();
                });
                if (!answered) {
                    say(trf("signalling: station %s: no DNC to answer the request, the server gives the directive", in().stations[i].name.c_str()));
                    (void)sim->submit(server, Handover{station, s.request_user, Role::dsp});
                }
            }
        }
    }

    void step() {
        settle();
        const auto& output = sim->step();
        for (auto& m : members)
            if (m->seated && m->session) m->session->on_step(output);
        flush();
    }
};

Room::Room(std::shared_ptr<const Line> line, Options options) : impl_(std::make_unique<Impl>(*this, std::move(line), options)) {}
Room::~Room() = default;

void Room::enter(const std::uint32_t user, std::string name) {
    if (auto* m = impl_->find(user)) {
        m->name = std::move(name);
        return;
    }
    auto m = std::make_unique<Impl::Member>();
    m->user = user;
    m->name = std::move(name);
    impl_->say(trf("signalling: the console of %s has come to the line", m->name.c_str()));
    impl_->members.push_back(std::move(m));
    impl_->people_changed = true;
}

void Room::leave(const std::uint32_t user) {
    auto& members = impl_->members;
    const auto it = std::find_if(members.begin(), members.end(), [&](const auto& m) { return m->user == user; });
    if (it == members.end()) return;
    impl_->unseat(**it);
    impl_->say(trf("signalling: the console of %s has left the line", (*it)->name.c_str()));
    members.erase(it);
    impl_->people_changed = true;
    if (impl_->paused) ++impl_->steps; // what he held goes to the automation now
}

bool Room::has(const std::uint32_t user) const {
    return impl_->find(user) != nullptr;
}

void Room::receive(const std::uint32_t user, const std::uint32_t type, const std::string_view text) {
    if (auto* m = impl_->find(user)) impl_->receive(*m, type, text);
}

void Room::advance(const double seconds) {
    auto& m = *impl_;
    // The flow's limit goes by the line's time at its speed, and on while the line stands.
    m.refill(std::clamp(seconds, 0.0, 0.5) * std::min(m.speed, fastest));
    if (!m.paused) m.carry += std::clamp(seconds, 0.0, 0.5) * m.speed * ticks_per_second;
    const int whole = std::min(static_cast<int>(m.carry), most_steps_a_call);
    m.carry -= whole;
    if (m.carry > most_steps_a_call) m.carry = 0.0;
    // A line stepped by its host (a real route's) makes no tick here.
    const int n = m.options.outside ? 0 : whole + m.steps;
    if (!m.options.outside) m.steps = 0;
    for (int i = 0; i < n; ++i) m.step();
    if (n == 0) m.flush();
}

void Room::step() {
    impl_->refill(1.0 / ticks_per_second);
    if (impl_->options.outside && impl_->steps > 0) --impl_->steps;
    impl_->step();
}

bool Room::step_wanted() const noexcept {
    return impl_->steps > 0;
}

void Room::set_clock(const int speed, const bool paused) {
    // A line stepped by its host only tells the consoles how fast the host's time goes.
    impl_->speed = impl_->options.outside ? std::max(speed, 1) : std::clamp(speed, 1, fastest);
    impl_->paused = paused;
}

int Room::speed() const noexcept {
    return impl_->speed;
}

bool Room::paused() const noexcept {
    return impl_->paused;
}

void Room::restart() {
    auto& m = *impl_;
    for (auto& member : m.members) member->session.reset();
    m.fresh();
    m.carry = 0.0;
    m.steps = 0;
    for (auto& member : m.members) {
        if (!member->seated) continue;
        if (member->role == Role::dnc)
            for (const auto s : member->sections) m.dnc_seat(s, true, member->name);
        m.seat_session(*member);
    }
    m.say(tr("signalling: the trainer's scenario is started anew"));
}

void Room::set_trains(std::vector<LineTrain> trains) {
    impl_->real_trains = std::move(trains);
}

void Room::set_crossings(diagram::CrossingStates crossings) {
    impl_->real_crossings = std::move(crossings);
}

std::vector<Room::NumberGiven> Room::take_numbers() {
    return std::exchange(impl_->numbers, {});
}

std::vector<Room::DestinationAsked> Room::take_destination_asks() {
    return std::exchange(impl_->destination_asks, {});
}

void Room::offer(const std::uint32_t user, const DestinationOffer& offer) {
    if (auto* m = impl_->find(user); m && m->joined) impl_->send(*m, wire::Type::destinations, destination_offer_text(offer));
}

std::vector<Room::PapersAsked> Room::take_papers_asks() {
    return std::exchange(impl_->papers_asks, {});
}

void Room::tell(const std::uint32_t user, const TrainPapers& papers) {
    if (auto* m = impl_->find(user); m && m->joined) impl_->send(*m, wire::Type::papers, papers_text(papers));
}

bool Room::free_seat(const std::uint32_t user) {
    auto* m = impl_->find(user);
    if (!m || !m->seated) return false;
    impl_->unseat(*m);
    impl_->send(*m, wire::Type::seated, wire::seated_text(wire::Seated{}, impl_->in()));
    if (impl_->paused) ++impl_->steps;
    return true;
}

std::vector<Room::Outgoing> Room::take() {
    return std::exchange(impl_->out, {});
}

std::vector<std::string> Room::take_log() {
    return std::exchange(impl_->log, {});
}

const Line& Room::line() const {
    return *impl_->line;
}

Simulator& Room::simulator() {
    return *impl_->sim;
}

const Simulator& Room::simulator() const {
    return *impl_->sim;
}

std::vector<wire::Person> Room::people() const {
    return impl_->people();
}

std::vector<std::uint32_t> Room::hears(const std::uint32_t user) const {
    const auto* m = impl_->find(user);
    return m && m->seated && m->session ? m->session->listeners() : std::vector<std::uint32_t>{};
}

void Room::set_voice(const bool on) {
    impl_->options.voice = on;
}

std::string Room::name_of(const std::uint32_t user) const {
    const auto* m = impl_->find(user);
    return m ? m->name : std::string();
}

VoiceParty Room::dnc_of(const StationId station) const {
    const auto section = station == StationId::none ? std::optional<std::size_t>{} : std::optional<std::size_t>{impl_->line->section_of(station)};
    for (const auto& m : impl_->members) {
        if (!m->seated || m->role != Role::dnc) continue;
        if (section && std::find(m->sections.begin(), m->sections.end(), *section) == m->sections.end()) continue;
        return VoiceParty{StationId::none, m->user, m->name, false};
    }
    return {};
}

LocalSession* Room::console_of(const std::uint32_t user) {
    auto* m = impl_->find(user);
    return m && m->seated ? m->session.get() : nullptr;
}

VoiceParty Room::dsp_of(const StationId station) const {
    for (const auto& m : impl_->members)
        if (m->seated && m->role == Role::dsp && m->station == station) return VoiceParty{station, m->user, m->name, false};
    return {};
}

std::vector<LocalSession*> Room::consoles() {
    std::vector<LocalSession*> all;
    for (const auto& m : impl_->members)
        if (m->seated && m->session) all.push_back(m->session.get());
    return all;
}

} // namespace openrts::signalling::sim

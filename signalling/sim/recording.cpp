// Recordings and snapshots (include/openrts/signalling/sim/recording.hpp).

#include <openrts/signalling/sim/recording.hpp>

#include <openrts/signalling/canonical.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <map>
#include <sstream>

namespace openrts::signalling::sim {

using core::json5::Value;
using ui::trf;

namespace {

void set(Value& object, std::string_view key, Value value) {
    for (auto& [k, v] : object.members)
        if (k == key) {
            v = std::move(value);
            return;
        }
    canon::put(object, key, std::move(value));
}

constexpr const char* recording_header =
    "// openRTS АРМ: a recording of a simulator's session (docs/signalling-recordings.md).\n"
    "// inputs: every command and every action of the simulator's menu, by tick and by\n"
    "// its place in the tick (n); time is for reading only. end: the tick and the hash\n"
    "// of the state it must end in when played again.\n";

constexpr const char* snapshot_header = "// openRTS АРМ: a snapshot of a simulator's session (docs/signalling-recordings.md).\n";

} // namespace

const std::vector<Migration>& recording_migrations() {
    // A new format adds its step here: {N, [](Value& root) { ...; return std::string(); }}.
    // 1 → 2: format 2 added the trains' cars (the actions `uncouple` and `couple`, a train's `cars`,
    // `cars_mm`, `ahead`, `loco`, `coupling`, the state's `next_cut`), all of them left out where
    // there are none: a file of format 1 is a file of format 2 with no cars, nothing in it changes.
    // 2 → 3: format 3 added the trains that run as trains (a scenario's `dynamics` and `profile`, a
    // plan's stops with their timetable's times, its `mass` and `power`, a train's `dyn`, a stop's
    // departure and end), again all left out where there are none: nothing in a file of format 2 changes.
    static const std::vector<Migration> table{{1, [](Value&) { return std::string(); }}, {2, [](Value&) { return std::string(); }}};
    return table;
}

const std::vector<Migration>& snapshot_migrations() {
    static const std::vector<Migration> table{{1, [](Value&) { return std::string(); }}, {2, [](Value&) { return std::string(); }}};
    return table;
}

std::string migrate(Value& root, int current, const std::vector<Migration>& table, std::vector<std::string>* notes) {
    if (!root.is_object()) return trf("the file is not an object (%s)", root.where().c_str());
    const Value* f = root.find("format");
    if (!f || !f->is_number()) return trf("the file does not say its format's version (%s)", root.where().c_str());
    int format = static_cast<int>(f->number);
    if (format > current)
        return trf("the file is of format %d, made by a newer program: this one reads up to format %d", format, current);
    while (format < current) {
        const auto step = std::find_if(table.begin(), table.end(), [&](const Migration& m) { return m.from == format; });
        if (step == table.end()) return trf("the file is of format %d: this program has no way from it to format %d", format, format + 1);
        if (auto error = step->apply(root); !error.empty()) return trf("the file of format %d cannot be brought to format %d: %s", format, format + 1, error.c_str());
        if (notes) notes->push_back(trf("brought from format %d to format %d", format, format + 1));
        ++format;
    }
    set(root, "format", canon::number(format));
    return {};
}

Recording make_recording(const Simulator& sim, std::string title) {
    Recording r;
    r.format = format_version;
    r.rules = rules_version;
    r.title = std::move(title);
    r.line = sim.line().file;
    r.infra = sim.infra().hash;
    r.start = sim.start();
    r.inputs = sim.inputs();
    r.end_tick = sim.tick();
    r.end_hash = sim.hash();
    const auto snapshot = sim.snapshot();
    if (const Value* state = snapshot.find("sim")) r.end_state = *state;
    return r;
}

std::string write_recording(const Recording& r, const Infrastructure& infra, std::int64_t start_s) {
    Value root = canon::object();
    canon::put(root, "format", canon::number(r.format));
    canon::put(root, "rules", canon::number(r.rules));
    if (!r.title.empty()) canon::put(root, "title", canon::text(r.title));
    canon::put(root, "line", canon::text(r.line));
    canon::put(root, "infra", canon::text(r.infra));
    canon::put(root, "start", r.start);
    Value inputs = canon::array();
    for (const auto& input : r.inputs) {
        Value body = input.command ? command_value(*input.command, infra) : input.action ? action_value(*input.action) : canon::object();
        Value line = canon::object();
        canon::put(line, "tick", canon::number(static_cast<double>(input.tick)));
        canon::put(line, "n", canon::number(input.n));
        canon::put(line, "time", canon::text(clock_text(input.tick, start_s, true)));
        for (auto& member : body.members) line.members.push_back(std::move(member));
        inputs.items.push_back(std::move(line));
    }
    // An empty list is still a list of lines.
    canon::put(root, "inputs", std::move(inputs));
    Value end = canon::object();
    canon::put(end, "tick", canon::number(static_cast<double>(r.end_tick)));
    canon::put(end, "time", canon::text(clock_text(r.end_tick, start_s, true)));
    canon::put(end, "hash", canon::text(r.end_hash));
    if (r.end_state.is_object()) canon::put(end, "state", r.end_state);
    canon::put(root, "end", std::move(end));
    return std::string(recording_header) + canonical_text(root);
}

std::string write_recording(const Recording& recording, const Simulator& sim) {
    return write_recording(recording, sim.infra(), sim.start_s());
}

ReadResult read_recording(std::string_view text, const Line& line) {
    ReadResult result;
    auto parsed = core::json5::parse(text);
    if (!parsed.ok()) {
        result.error = trf("the recording cannot be read: %s", parsed.error.c_str());
        return result;
    }
    Value root = std::move(*parsed.value);
    if (auto error = migrate(root, format_version, recording_migrations(), &result.notes); !error.empty()) {
        result.error = std::move(error);
        return result;
    }
    Recording r;
    r.format = format_version;
    r.rules = static_cast<int>(canon::integer(root.find("rules"), 0));
    if (r.rules > rules_version) {
        result.error = trf("the recording is of the rules' version %d, made by a newer program: this one has version %d", r.rules, rules_version);
        return result;
    }
    if (r.rules < rules_version)
        result.notes.push_back(trf("made under the rules' version %d (now %d): its end may differ", r.rules, rules_version));
    r.title = canon::string(root.find("title"));
    r.line = canon::string(root.find("line"));
    r.infra = canon::string(root.find("infra"));
    if (r.infra != line.infra->hash) {
        result.error = trf("the recording is of another line (its track differs: %s, here %s)", r.infra.c_str(), line.infra->hash.c_str());
        return result;
    }
    const Value* start = root.find("start");
    if (!start || !start->is_object() || (!start->find("scenario") && !start->find("snapshot"))) {
        result.error = trf("the recording does not say what it starts from (%s)", root.where().c_str());
        return result;
    }
    r.start = *start;
    if (const Value* inputs = root.find("inputs"); inputs && inputs->is_array())
        for (const auto& item : inputs->items) {
            Input input;
            input.tick = static_cast<Tick>(canon::integer(item.find("tick")));
            input.n = static_cast<std::uint32_t>(canon::integer(item.find("n")));
            std::string error;
            if (item.find("cmd")) {
                Command command;
                error = command_from(item, *line.infra, command);
                input.command = std::move(command);
            } else if (item.find("sim")) {
                SimAction action;
                error = action_from(item, action);
                input.action = std::move(action);
            } else {
                error = trf("an input is neither a command nor an action of the simulator (%s)", item.where().c_str());
            }
            if (!error.empty()) {
                result.error = std::move(error);
                return result;
            }
            r.inputs.push_back(std::move(input));
        }
    std::stable_sort(r.inputs.begin(), r.inputs.end(), [](const Input& a, const Input& b) { return a.tick != b.tick ? a.tick < b.tick : a.n < b.n; });
    const Value* end = root.find("end");
    if (!end || !end->is_object() || !end->find("tick")) {
        result.error = trf("the recording does not say where it ends (%s)", root.where().c_str());
        return result;
    }
    r.end_tick = static_cast<Tick>(canon::integer(end->find("tick")));
    r.end_hash = canon::string(end->find("hash"));
    if (const Value* state = end->find("state")) r.end_state = *state;
    result.recording = std::move(r);
    return result;
}

std::unique_ptr<Simulator> start_from(const Value& start, std::shared_ptr<const Line> line, std::string& error) {
    if (const Value* scenario = start.find("scenario")) {
        Scenario s;
        error = scenario_from(*scenario, s);
        if (!error.empty()) return nullptr;
        // The speeds and grades it was made with: a train runs by them, so they must be the line's.
        if (const std::string here = line && line->profile ? line->profile->hash : std::string(); !s.profile.empty() && s.profile != here) {
            error = trf("the recording was made with other speeds and grades of the line (%s, here %s)", s.profile.c_str(), here.empty() ? "-" : here.c_str());
            return nullptr;
        }
        return std::make_unique<Simulator>(std::move(line), s);
    }
    if (const Value* snapshot = start.find("snapshot")) {
        Value copy = *snapshot;
        error = migrate(copy, format_version, snapshot_migrations());
        if (!error.empty()) return nullptr;
        return Simulator::restore(std::move(line), copy, error);
    }
    error = trf("the recording does not say what it starts from (%s)", start.where().c_str());
    return nullptr;
}

ReplayResult replay(const Recording& recording, std::shared_ptr<const Line> line, const std::function<void(const Simulator&, const StepOutput&)>& on_step) {
    ReplayResult result;
    auto sim = start_from(recording.start, std::move(line), result.error);
    if (!sim) return result;
    if (sim->tick() > recording.end_tick) {
        result.error = trf("the recording ends at tick %llu, before its own start (tick %llu)", static_cast<unsigned long long>(recording.end_tick),
                           static_cast<unsigned long long>(sim->tick()));
        return result;
    }
    std::size_t next = 0;
    while (next < recording.inputs.size() && recording.inputs[next].tick < sim->tick()) ++next;
    while (sim->tick() < recording.end_tick) {
        while (next < recording.inputs.size() && recording.inputs[next].tick == sim->tick()) sim->replay(recording.inputs[next++]);
        const auto& out = sim->step();
        if (on_step) on_step(*sim, out);
    }
    result.tick = sim->tick();
    result.hash = sim->hash();
    result.matches = result.hash == recording.end_hash;
    result.sim = std::move(sim);
    return result;
}

std::string write_snapshot(const Simulator& sim) {
    return std::string(snapshot_header) + canonical_text(sim.snapshot());
}

std::unique_ptr<Simulator> read_snapshot(std::string_view text, std::shared_ptr<const Line> line, std::string& error) {
    auto parsed = core::json5::parse(text);
    if (!parsed.ok()) {
        error = trf("the snapshot cannot be read: %s", parsed.error.c_str());
        return nullptr;
    }
    Value root = std::move(*parsed.value);
    error = migrate(root, format_version, snapshot_migrations());
    if (!error.empty()) return nullptr;
    if (const auto rules = canon::integer(root.find("rules"), 0); rules > rules_version) {
        error = trf("the snapshot is of the rules' version %d, made by a newer program: this one has version %d", static_cast<int>(rules), rules_version);
        return nullptr;
    }
    return Simulator::restore(std::move(line), root, error);
}

std::vector<std::string> state_difference(const std::string& before, const std::string& after, std::size_t limit) {
    const auto lines = [](const std::string& text) {
        std::vector<std::string> out;
        std::istringstream in(text);
        for (std::string line; std::getline(in, line);) {
            const auto first = line.find_first_not_of(' ');
            if (first != std::string::npos) out.push_back(line.substr(first));
        }
        return out;
    };
    const auto a = lines(before), b = lines(after);
    std::map<std::string, int> count;
    for (const auto& line : a) ++count[line];
    for (const auto& line : b) --count[line];
    std::vector<std::string> out;
    for (const auto& line : a)
        if (count[line] > 0) {
            --count[line];
            out.push_back("- " + line);
        }
    for (const auto& line : b)
        if (count[line] < 0) {
            ++count[line];
            out.push_back("+ " + line);
        }
    if (out.size() > limit) {
        const auto more = out.size() - limit;
        out.resize(limit);
        out.push_back(trf("… and %d more lines", static_cast<int>(more)));
    }
    return out;
}

} // namespace openrts::signalling::sim

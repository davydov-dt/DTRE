// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The simulator's line from its file (include/openrts/signalling/sim/line.hpp).

#include <openrts/signalling/sim/line.hpp>

#include <openrts/signalling/canonical.hpp>
#include <openrts/signalling/plan.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string_view>

namespace openrts::signalling::sim {

using core::json5::Value;
using ui::tr;
using ui::trf;

namespace {

constexpr std::array<std::string_view, 5> kind_names{"passenger", "freight", "suburban", "shunting", "other"};

std::string read_file(const std::filesystem::path& file, bool& ok) {
    std::ifstream in(file, std::ios::binary);
    ok = static_cast<bool>(in);
    if (!ok) return {};
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

std::filesystem::path utf8_path(const std::string& name) {
    return std::filesystem::path(std::u8string(name.begin(), name.end()));
}

std::string utf8_name(const std::filesystem::path& path) {
    const auto u = path.u8string();
    return {reinterpret_cast<const char*>(u.data()), u.size()};
}

std::string comma(double km) {
    char buffer[32];
    std::snprintf(buffer, sizeof buffer, "%.1f", km);
    std::string text = buffer;
    for (auto& ch : text)
        if (ch == '.') ch = ',';
    return text;
}

StationPlan plan_of(const StationView& view, double axis) {
    StationPlan p;
    p.name = view.name;
    p.km = view.km;
    p.axis_x = axis;
    for (const auto& piece : view.layout.pieces) p.pieces.push_back({piece.section, piece.a.x, piece.a.y, piece.b.x, piece.b.y, piece.stretch_dir});
    for (const auto& w : view.layout.switches)
        p.switches.push_back({w.number, w.at.x, w.at.y, w.stem.x, w.stem.y, w.plus.x, w.plus.y, w.minus.x, w.minus.y});
    for (const auto& g : view.layout.signals) {
        StationPlan::Sig s;
        s.name = g.name;
        s.x = g.at.x;
        s.y = g.at.y;
        s.dir = g.dir;
        switch (g.kind) {
        case diagram::SignalKind::entry: s.kind = SignalKind::entry; break;
        case diagram::SignalKind::exit: s.kind = SignalKind::exit; break;
        case diagram::SignalKind::block: s.kind = SignalKind::block; break;
        case diagram::SignalKind::shunt: s.kind = SignalKind::shunt; break;
        case diagram::SignalKind::route: s.kind = SignalKind::route; break;
        }
        s.wrong_track = g.wrong_track;
        s.lenses = g.lenses;
        p.signals.push_back(std::move(s));
    }
    for (const auto& label : view.layout.track_labels) {
        if (label.section.empty()) continue;
        p.tracks.emplace_back(label.section, label.text.substr(0, label.text.find(' ')));
    }
    return p;
}

std::int64_t clock_from(const Value* v, std::int64_t fallback) {
    if (!v) return fallback;
    if (v->is_number()) return static_cast<std::int64_t>(v->number);
    if (!v->is_string()) return fallback;
    // "08:00" or "08:00:30".
    int part[3] = {0, 0, 0};
    int count = 0;
    bool digits = false;
    for (const char ch : v->string) {
        if (ch >= '0' && ch <= '9') {
            part[count] = part[count] * 10 + (ch - '0');
            digits = true;
        } else if (ch == ':' && digits && count < 2) {
            ++count;
            digits = false;
        } else {
            return fallback;
        }
    }
    if (count < 1 || !digits) return fallback;
    return part[0] * 3600 + part[1] * 60 + part[2];
}

} // namespace

const char* train_kind_name(std::uint8_t kind) noexcept {
    return kind < kind_names.size() ? kind_names[kind].data() : "other";
}

Value train_plan_value(const TrainPlan& t) {
    Value v = canon::object();
    canon::put(v, "number", canon::text(t.number));
    canon::put(v, "kind", canon::text(train_kind_name(t.kind)));
    canon::put(v, "dir", canon::number(t.dir));
    if (t.at_s != 0) canon::put(v, "at", canon::number(t.at_s));
    if (!t.where.empty()) canon::put(v, "where", canon::text(t.where));
    if (!t.stops.empty()) {
        Value stops = canon::object();
        for (const auto& s : t.stops) {
            if (!s.timed()) {
                canon::put(stops, s.station, canon::number(s.dwell_s));
                continue;
            }
            // With its timetable there (format 3).
            Value one = canon::object();
            if (s.pass) {
                canon::put(one, "pass", canon::number(s.depart_s));
            } else {
                canon::put(one, "dwell", canon::number(s.dwell_s));
                if (s.arrive_s >= 0) canon::put(one, "arrive", canon::number(s.arrive_s));
                if (s.depart_s >= 0) canon::put(one, "depart", canon::number(s.depart_s));
                if (s.technical) canon::put(one, "technical", canon::boolean(true));
                if (s.end) canon::put(one, "end", canon::boolean(true));
            }
            canon::put(stops, s.station, std::move(one));
        }
        canon::put(v, "stops", std::move(stops));
    }
    canon::put(v, "length", canon::number(t.length_m));
    canon::put(v, "speed", canon::number(t.speed_kmh));
    if (t.held) canon::put(v, "held", canon::boolean(true));
    if (t.cars != 0) canon::put(v, "cars", canon::number(t.cars));
    if (!t.loco) canon::put(v, "loco", canon::boolean(false));
    if (t.mass_t != 0) canon::put(v, "mass", canon::number(t.mass_t));
    if (t.power_kw != 0) canon::put(v, "power", canon::number(t.power_kw));
    return v;
}

std::string train_plan_from(const Value& v, TrainPlan& t) {
    if (!v.is_object()) return trf("a train is not an object (%s)", v.where().c_str());
    t = {};
    t.number = canon::string(v.find("number"));
    if (t.number.empty()) return trf("a train has no number (%s)", v.where().c_str());
    const auto kind = canon::string(v.find("kind"), "freight");
    bool known = false;
    for (std::size_t i = 0; i < kind_names.size(); ++i)
        if (kind_names[i] == kind) {
            t.kind = static_cast<std::uint8_t>(i);
            known = true;
        }
    if (!known) return trf("an unknown word «%s» (%s)", kind.c_str(), v.where().c_str());
    t.dir = canon::integer(v.find("dir"), +1) < 0 ? std::int8_t{-1} : std::int8_t{+1};
    t.at_s = static_cast<std::uint32_t>(canon::integer(v.find("at")));
    t.where = canon::string(v.find("where"));
    if (const Value* stops = v.find("stops"); stops && stops->is_object())
        for (const auto& [station, dwell] : stops->members) {
            TrainPlan::Stop s;
            s.station = station;
            if (dwell.is_object()) {
                if (const Value* pass = dwell.find("pass")) {
                    s.pass = true;
                    s.dwell_s = 0;
                    s.depart_s = static_cast<std::int32_t>(canon::integer(pass, -1));
                } else {
                    s.dwell_s = static_cast<std::uint32_t>(std::max<std::int64_t>(0, canon::integer(dwell.find("dwell"), 60)));
                    s.arrive_s = static_cast<std::int32_t>(canon::integer(dwell.find("arrive"), -1));
                    s.depart_s = static_cast<std::int32_t>(canon::integer(dwell.find("depart"), -1));
                    s.technical = canon::flag(dwell.find("technical"));
                    s.end = canon::flag(dwell.find("end"));
                }
            } else {
                s.dwell_s = static_cast<std::uint32_t>(canon::integer(&dwell, 60));
            }
            t.stops.push_back(std::move(s));
        }
    t.length_m = static_cast<std::int32_t>(canon::integer(v.find("length"), 300));
    t.speed_kmh = static_cast<std::int32_t>(canon::integer(v.find("speed"), 80));
    t.held = canon::flag(v.find("held"));
    t.cars = static_cast<std::int32_t>(canon::integer(v.find("cars")));
    t.loco = canon::flag(v.find("loco"), true);
    t.mass_t = static_cast<std::int32_t>(canon::integer(v.find("mass")));
    t.power_kw = static_cast<std::int32_t>(canon::integer(v.find("power")));
    if (t.mass_t < 0 || t.mass_t > 20000 || t.power_kw < 0 || t.power_kw > 60000)
        return trf("train %s: its mass or power is out of range (%s)", t.number.c_str(), v.where().c_str());
    if (t.length_m < 10 || t.length_m > 2000 || t.speed_kmh < 5 || t.speed_kmh > 200)
        return trf("train %s: its length or speed is out of range (%s)", t.number.c_str(), v.where().c_str());
    if (t.cars < 0 || t.cars > 200) return trf("train %s: the number of its cars is out of range (%s)", t.number.c_str(), v.where().c_str());
    return {};
}

Value task_value(const Task& t) {
    Value v = canon::object();
    canon::put(v, "text", canon::text(t.text));
    if (!t.cars_on.empty()) {
        Value cars = canon::object();
        canon::put(cars, "on", canon::text(t.cars_on));
        if (t.cars != 0) canon::put(cars, "count", canon::number(t.cars));
        canon::put(v, "cars", std::move(cars));
    }
    if (!t.gone.empty()) canon::put(v, "gone", canon::text(t.gone));
    if (!t.free.empty()) canon::put(v, "free", canon::text(t.free));
    if (!t.train.empty()) {
        Value train = canon::object();
        canon::put(train, "number", canon::text(t.train));
        canon::put(train, "on", canon::text(t.train_on));
        canon::put(v, "train", std::move(train));
    }
    if (t.by_s != 0) canon::put(v, "by", canon::number(static_cast<double>(t.by_s)));
    if (t.after != 0) canon::put(v, "after", canon::number(t.after));
    return v;
}

std::string task_from(const Value& v, Task& t) {
    if (!v.is_object()) return trf("a task is not an object (%s)", v.where().c_str());
    t = {};
    t.text = canon::string(v.find("text"));
    if (t.text.empty()) return trf("a task has no text (%s)", v.where().c_str());
    if (const Value* cars = v.find("cars"); cars && cars->is_object()) {
        t.cars_on = canon::string(cars->find("on"));
        t.cars = static_cast<std::int32_t>(canon::integer(cars->find("count")));
    }
    t.gone = canon::string(v.find("gone"));
    t.free = canon::string(v.find("free"));
    if (const Value* train = v.find("train"); train && train->is_object()) {
        t.train = canon::string(train->find("number"));
        t.train_on = canon::string(train->find("on"));
    }
    t.by_s = clock_from(v.find("by"), 0);
    t.after = static_cast<std::int32_t>(canon::integer(v.find("after")));
    if (t.cars_on.empty() && t.gone.empty() && t.free.empty() && t.train.empty())
        return trf("task «%s» names nothing to check (%s)", t.text.c_str(), v.where().c_str());
    return {};
}

Value scenario_value(const Scenario& s) {
    Value v = canon::object();
    canon::put(v, "start", canon::number(static_cast<double>(s.start_s)));
    canon::put(v, "seed", canon::number(static_cast<double>(s.seed)));
    canon::put(v, "rules", canon::text(s.professional ? "professional" : "game"));
    if (s.dnc_bot) canon::put(v, "dnc", canon::boolean(true));
    if (s.no_beyond_consent) canon::put(v, "beyond_consent", canon::boolean(false));
    if (s.quick_release) canon::put(v, "release_delay", canon::boolean(false));
    if (s.dynamics) canon::put(v, "dynamics", canon::boolean(true));
    if (!s.profile.empty()) canon::put(v, "profile", canon::text(s.profile));
    Value controls = canon::object();
    for (const auto& h : s.controls) {
        if (h.control == Control::nobody) continue;
        if (h.control == Control::dc) canon::put(controls, h.station, canon::text("dc"));
        else if (h.user == player_user) canon::put(controls, h.station, canon::text("dsp"));
        else canon::put(controls, h.station, canon::number(h.user));
    }
    canon::put(v, "controls", std::move(controls));
    if (!s.compound.empty()) {
        Value stations = canon::array();
        for (const auto& station : s.compound) stations.items.push_back(canon::text(station));
        canon::put(v, "compound", std::move(stations));
    }
    Value trains = canon::array();
    for (const auto& t : s.trains) trains.items.push_back(train_plan_value(t));
    canon::put(v, "trains", std::move(trains));
    if (!s.tasks.empty()) {
        Value tasks = canon::array();
        for (const auto& t : s.tasks) tasks.items.push_back(task_value(t));
        canon::put(v, "tasks", std::move(tasks));
    }
    return v;
}

std::string scenario_from(const Value& v, Scenario& s) {
    if (!v.is_object()) return trf("the scenario is not an object (%s)", v.where().c_str());
    s = {};
    s.start_s = clock_from(v.find("start"), 8 * 3600);
    s.seed = static_cast<std::uint64_t>(canon::integer(v.find("seed"), 1));
    const auto rules = canon::string(v.find("rules"), "game");
    if (rules != "game" && rules != "professional") return trf("an unknown word «%s» (%s)", rules.c_str(), v.where().c_str());
    s.professional = rules == "professional";
    s.dnc_bot = canon::flag(v.find("dnc"));
    if (const Value* consent = v.find("beyond_consent")) s.no_beyond_consent = !canon::flag(consent);
    if (const Value* delay = v.find("release_delay")) s.quick_release = !canon::flag(delay);
    s.dynamics = canon::flag(v.find("dynamics"));
    s.profile = canon::string(v.find("profile"));
    if (const Value* controls = v.find("controls"); controls && controls->is_object())
        for (const auto& [station, who] : controls->members) {
            Scenario::Hold h;
            h.station = station;
            if (who.is_number()) {
                h.control = Control::dsp;
                h.user = static_cast<std::uint32_t>(who.number);
            } else if (who.is_string() && who.string == "dsp") {
                h.control = Control::dsp;
                h.user = player_user;
            } else if (who.is_string() && who.string == "dc") {
                h.control = Control::dc;
            } else if (who.is_string() && who.string == "nobody") {
                continue;
            } else {
                return trf("an unknown word «%s» (%s)", who.string.c_str(), who.where().c_str());
            }
            s.controls.push_back(std::move(h));
        }
    if (const Value* stations = v.find("compound"); stations && stations->is_array())
        for (const auto& station : stations->items) s.compound.push_back(canon::string(&station));
    if (const Value* trains = v.find("trains"); trains && trains->is_array())
        for (const auto& item : trains->items) {
            TrainPlan t;
            if (auto error = train_plan_from(item, t); !error.empty()) return error;
            s.trains.push_back(std::move(t));
        }
    if (const Value* tasks = v.find("tasks"); tasks && tasks->is_array())
        for (const auto& item : tasks->items) {
            Task t;
            if (auto error = task_from(item, t); !error.empty()) return error;
            s.tasks.push_back(std::move(t));
        }
    return {};
}

const std::string* LineFiles::find(const std::string_view name) const {
    for (const auto& [file, text] : texts)
        if (file == name) return &text;
    return nullptr;
}

std::uint32_t Line::run_norm(const StretchId stretch, const std::uint8_t kind, const std::int8_t dir, const bool from_stop, const bool to_stop) const {
    if (stretch == StretchId::none || ix(stretch) >= running.size() || kind >= running[ix(stretch)].size() || dir == 0) return 0;
    const RunNorm& norm = running[ix(stretch)][kind];
    const std::uint32_t run = norm.run_s[dir > 0 ? 0 : 1];
    if (run == 0) return 0;
    return run + (from_stop ? norm.start_s : 0) + (to_stop ? norm.stop_s : 0);
}

std::vector<PlannedStop> planned_times(const Line& line, const TrainPlan& plan) {
    std::vector<PlannedStop> out;
    if (!line.infra || !line.route.empty() || plan.kind == 3) return out;
    const auto& in = *line.infra;
    // Its timetable's own times, where the plan carries them.
    if (std::any_of(plan.stops.begin(), plan.stops.end(), [](const TrainPlan::Stop& s) { return s.arrive_s >= 0 || s.depart_s >= 0; })) {
        for (const auto& s : plan.stops) {
            const auto station = in.station(s.station);
            if (station == StationId::none || (s.arrive_s < 0 && s.depart_s < 0)) continue;
            out.push_back({station, s.pass ? -1 : s.arrive_s, s.depart_s});
        }
        return out;
    }
    const std::int8_t dir = plan.dir >= 0 ? std::int8_t{+1} : std::int8_t{-1};
    const auto dwell_at = [&](const StationId station) -> std::int32_t {
        for (const auto& stop : plan.stops)
            if (in.station(stop.station) == station) return static_cast<std::int32_t>(stop.dwell_s);
        return -1;
    };
    double t = plan.at_s;
    StationId at = StationId::none;
    bool from_stop = false;
    const auto come = [&](const StationId station) {
        at = station;
        const auto dwell = dwell_at(station);
        const auto now = static_cast<std::int32_t>(std::lround(t));
        if (dwell >= 0) {
            out.push_back({station, now, now + dwell});
            t += dwell;
        } else {
            out.push_back({station, -1, now});
        }
        from_stop = dwell >= 0;
    };
    if (!plan.where.empty()) {
        // It stands at a station from the start and leaves it then.
        const auto sec = in.section(plan.where);
        if (sec == SectionId::none || in.at(sec).station == StationId::none || in.at(sec).stretch != StretchId::none) return out;
        at = in.at(sec).station;
        out.push_back({at, -1, static_cast<std::int32_t>(plan.at_s)});
        from_stop = true;
    } else {
        // From the line's end: it appears at the far end of the end stretch's first block at 40 km/h
        // and gathers its speed at 0.3 m/s² (the simulator's own: simulator.cpp, place and accel_step).
        for (const auto& stretch : in.stretches) {
            if ((dir > 0 ? stretch.a : stretch.b) != StationId::none) continue;
            const auto first = dir > 0 ? stretch.b : stretch.a;
            if (first == StationId::none) continue;
            for (const auto& track : stretch.tracks) {
                if (track.normal_dir != dir || track.sections.empty()) continue;
                const auto& edge = in.edges[in.at(dir > 0 ? track.sections.front() : track.sections.back()).edges.front()];
                const double far_mm = static_cast<double>(std::llabs(in.at(first).at_mm - in.nodes[dir > 0 ? edge.a : edge.b].at_mm));
                const double vmax = plan.speed_kmh * 1000.0 / 3.6, v0 = std::min(vmax, 40 * 1000.0 / 3.6), accel = 300.0; // mm/s, mm/s²
                const double gathering_mm = (vmax * vmax - v0 * v0) / (2.0 * accel);
                t += far_mm <= gathering_mm ? (std::sqrt(v0 * v0 + 2.0 * accel * far_mm) - v0) / accel : (vmax - v0) / accel + (far_mm - gathering_mm) / vmax;
                come(first);
                break;
            }
            if (at != StationId::none) break;
        }
        if (at == StationId::none) return out;
    }
    for (std::size_t guard = 0; guard < in.stations.size(); ++guard) {
        const auto stretch = dir > 0 ? in.at(at).right : in.at(at).left;
        if (stretch == StretchId::none) break;
        const auto next = dir > 0 ? in.at(stretch).b : in.at(stretch).a;
        if (next == StationId::none) break;
        const auto norm = line.run_norm(stretch, plan.kind, dir, from_stop, dwell_at(next) >= 0);
        if (norm == 0) break;
        t += norm;
        come(next);
    }
    return out;
}

namespace {

// A kind's running time: 300, [420, 450] or {run: …, start: …, stop: …}.
void run_times(const Value& v, RunNorm& norm) {
    const auto seconds = [](const Value& n) { return n.is_number() && n.number > 0.0 ? static_cast<std::uint32_t>(std::lround(n.number)) : 0u; };
    const auto pair = [&](const Value& n) {
        if (n.is_array() && n.items.size() == 2) norm.run_s = {seconds(n.items[0]), seconds(n.items[1])};
        else norm.run_s = {seconds(n), seconds(n)};
    };
    if (v.is_object()) {
        if (const Value* run = v.find("run")) pair(*run);
        if (const Value* start = v.find("start")) norm.start_s = seconds(*start);
        if (const Value* stop = v.find("stop")) norm.stop_s = seconds(*stop);
    } else {
        pair(v);
    }
}

} // namespace

std::size_t Line::section_of(const StationId station) const {
    for (std::size_t i = 0; i < sections.size(); ++i)
        for (const auto id : sections[i].stations)
            if (id == station) return i;
    return 0;
}

LineFiles read_line_files(const std::filesystem::path& file, std::string& error) {
    LineFiles files;
    bool ok = false;
    auto text = read_file(file, ok);
    if (!ok) {
        error = trf("cannot read %s", utf8_name(file).c_str());
        return files;
    }
    files.main = utf8_name(file.filename());
    const auto parsed = core::json5::parse(text);
    files.texts.emplace_back(files.main, std::move(text));
    if (!parsed.ok() || !parsed.value->is_object()) return files; // load_line says what is wrong with it
    if (const Value* stations = parsed.value->find("stations"); stations && stations->is_array())
        for (const auto& item : stations->items) {
            const std::string name = canon::string(item.find("layout"));
            if (name.empty() || files.find(name)) continue;
            auto layout = read_file(file.parent_path() / utf8_path(name), ok);
            if (!ok) {
                error = trf("cannot read %s", name.c_str());
                return files;
            }
            files.texts.emplace_back(name, std::move(layout));
        }
    return files;
}

LineResult load_line(const std::filesystem::path& file) {
    std::string error;
    auto files = read_line_files(file, error);
    if (!error.empty()) {
        LineResult result;
        result.error = std::move(error);
        return result;
    }
    return load_line(std::move(files));
}

LineResult load_line(LineFiles given) {
    LineResult result;
    const auto files = std::make_shared<const LineFiles>(std::move(given));
    const std::string* text = files->find(files->main);
    if (!text) {
        result.error = trf("cannot read %s", files->main.c_str());
        return result;
    }
    const auto parsed = core::json5::parse(*text);
    if (!parsed.ok() || !parsed.value->is_object()) {
        result.error = trf("%s: %s", files->main.c_str(), parsed.ok() ? tr("the file is not a JSON5 object") : parsed.error.c_str());
        return result;
    }
    const Value& root = *parsed.value;
    auto line = std::make_shared<Line>();
    line->name = canon::string(root.find("name"));
    line->file = files->main.substr(0, files->main.rfind('.'));
    line->files = files;
    LinePlan plan;
    std::vector<double> axes;
    if (const Value* stations = root.find("stations"); stations && stations->is_array())
        for (const auto& item : stations->items) {
            StationView view;
            view.name = canon::string(item.find("name"));
            const Value* km = item.find("km");
            view.km = km && km->is_number() ? km->number : 0.0;
            const std::string layout_name = canon::string(item.find("layout"));
            const std::string* layout_text = files->find(layout_name);
            if (!layout_text) {
                result.error = trf("cannot read %s", layout_name.c_str());
                return result;
            }
            auto loaded = diagram::parse_layout(*layout_text);
            if (!loaded.ok()) {
                result.error = trf("%s: %s", layout_name.c_str(), loaded.error.c_str());
                return result;
            }
            view.layout = std::move(*loaded.layout);
            // The edges' places on the diagram: rows of an edge and its points' x, y.
            if (const Value* shapes = item.find("shapes"); shapes && shapes->is_array())
                for (const auto& row : shapes->items) {
                    if (!row.is_array() || row.items.size() < 5 || row.items.size() % 2 == 0 || !row.items.front().is_number()) continue;
                    auto& points = view.shapes[static_cast<std::uint32_t>(row.items.front().number)];
                    for (std::size_t k = 1; k + 1 < row.items.size(); k += 2)
                        if (row.items[k].is_number() && row.items[k + 1].is_number())
                            points.push_back({static_cast<float>(row.items[k].number), static_cast<float>(row.items[k + 1].number)});
                }
            view.layout.station = view.name;
            const Value* axis = item.find("axis");
            axes.push_back(axis && axis->is_number() ? axis->number : 0.0);
            line->stations.push_back(std::move(view));
        }
    if (line->stations.empty()) {
        result.error = trf("%s: the line has no stations", files->main.c_str());
        return result;
    }
    // The neighbours' names at a diagram's edges, where its file leaves them empty (a line drawn
    // by hand: its stations lie in a row; a real route's diagrams carry their own).
    for (std::size_t i = 0; i < line->stations.size() && !root.find("infrastructure"); ++i) {
        auto& ends = line->stations[i].layout.stretch_ends;
        for (auto& end : ends) {
            if (!end.name.empty()) continue;
            const bool right = end.right;
            const bool edge = right ? i + 1 == line->stations.size() : i == 0;
            if (edge) {
                end.name = right ? "за участком →" : "← за участком";
                end.info = "АБ";
                continue;
            }
            const auto& other = line->stations[right ? i + 1 : i - 1];
            end.name = right ? other.name + " →" : "← " + other.name;
            end.info = "перегон " + comma(std::abs(other.km - line->stations[i].km)) + " км · АБ";
        }
    }
    line->route = canon::string(root.find("route"));
    // A real route's line: its graph is not the layouts', it came whole.
    const std::string infra_name = canon::string(root.find("infrastructure"));
    if (!infra_name.empty()) {
        const std::string* infra_text = files->find(infra_name);
        if (!infra_text) {
            result.error = trf("cannot read %s", infra_name.c_str());
            return result;
        }
        const auto infra_parsed = core::json5::parse(*infra_text);
        if (!infra_parsed.ok()) {
            result.error = trf("%s: %s", infra_name.c_str(), infra_parsed.error.c_str());
            return result;
        }
        std::shared_ptr<Infrastructure> infra;
        if (auto error = infrastructure_from(*infra_parsed.value, infra); !error.empty()) {
            result.error = trf("%s: %s", infra_name.c_str(), error.c_str());
            return result;
        }
        if (infra->stations.size() != line->stations.size()) {
            result.error = trf("%s: the line's file names %zu stations, its infrastructure has %zu", files->main.c_str(), line->stations.size(),
                               infra->stations.size());
            return result;
        }
        for (std::size_t i = 0; i < line->stations.size(); ++i)
            if (line->stations[i].name != infra->stations[i].name) {
                result.error = trf("%s: station «%s» is not the infrastructure's «%s»", files->main.c_str(), line->stations[i].name.c_str(),
                                   infra->stations[i].name.c_str());
                return result;
            }
        line->infra = std::move(infra);
    }
    if (!line->infra)
        for (std::size_t i = 0; i < line->stations.size(); ++i) plan.stations.push_back(plan_of(line->stations[i], axes[i]));
    std::vector<std::pair<std::string, StretchNorms>> norms;
    if (const Value* stretches = root.find("stretches"); stretches && stretches->is_array())
        for (const auto& item : stretches->items) {
            if (const Value* running = item.find("running"); running && running->is_object()) {
                StretchNorms kinds{};
                for (std::size_t k = 0; k < kind_names.size(); ++k)
                    if (const Value* one = running->find(kind_names[k])) run_times(*one, kinds[k]);
                norms.emplace_back(canon::string(item.find("name")), kinds);
            }
            StretchPlan sp;
            sp.name = canon::string(item.find("name"));
            sp.a = canon::string(item.find("a"));
            sp.b = canon::string(item.find("b"));
            sp.middle = static_cast<int>(canon::integer(item.find("middle"), 1));
            const Value* block = item.find("block_m");
            if (block && block->is_number()) sp.block_m = block->number;
            sp.one_way = canon::flag(item.find("one_way"));
            sp.semi_automatic = canon::flag(item.find("semi_automatic"));
            plan.stretches.push_back(std::move(sp));
        }
    if (!line->infra) {
        auto built = build(plan);
        if (!built.ok()) {
            result.error = trf("%s: %s", files->main.c_str(), built.error.c_str());
            return result;
        }
        line->infra = std::move(built.infra);
    }
    for (const auto& [stretch, kinds] : norms) {
        const auto id = line->infra->stretch(stretch);
        if (id == StretchId::none) {
            result.error = trf("%s: running times are given for «%s», and the line has no such stretch", files->main.c_str(), stretch.c_str());
            return result;
        }
        line->running.resize(line->infra->stretches.size());
        line->running[ix(id)] = kinds;
    }
    if (const Value* scenario = root.find("scenario")) {
        if (auto error = scenario_from(*scenario, line->scenario); !error.empty()) {
            result.error = trf("%s: %s", files->main.c_str(), error.c_str());
            return result;
        }
    }
    // The dispatch sections: the file's, each station in one; without them the whole line is one.
    std::vector<bool> placed(line->stations.size(), false);
    if (const Value* sections = root.find("sections"); sections && sections->is_array())
        for (const auto& item : sections->items) {
            DispatchSection section;
            section.name = canon::string(item.find("name"));
            if (const Value* names = item.find("stations"); names && names->is_array())
                for (const auto& name : names->items) {
                    const auto id = name.is_string() ? line->infra->station(name.string) : StationId::none;
                    if (id == StationId::none || placed[ix(id)]) {
                        result.error = trf("%s: section «%s»: station «%s» is not on the line or is in another section", files->main.c_str(),
                                           section.name.c_str(), name.is_string() ? name.string.c_str() : "");
                        return result;
                    }
                    placed[ix(id)] = true;
                    section.stations.push_back(id);
                }
            if (section.name.empty() || section.stations.empty()) {
                result.error = trf("%s: a section needs a name and stations", files->main.c_str());
                return result;
            }
            line->sections.push_back(std::move(section));
        }
    if (line->sections.empty()) line->sections.push_back({line->name, {}});
    // A station the file's sections leave out goes to the first one.
    for (std::size_t i = 0; i < placed.size(); ++i)
        if (!placed[i]) line->sections.front().stations.push_back(static_cast<StationId>(i));
    result.line = std::move(line);
    return result;
}

} // namespace openrts::signalling::sim

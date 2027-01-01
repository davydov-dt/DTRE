// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The ГИД, the train graph (include/openrts/dispatch/graph.hpp), and the
// blocks of its sheets (25-29, 50, 51), registered by name for {kind: "…"}
// in a scene.
//
// {kind: "graph", …}: the tools' row, the graph and its legend, a window's whole content:
//   time: ["12:00", "14:00"], now: "12:42", day: ["00:00", "24:00"]
//   scale: 2, scroll: 0.4            the height (1: every station in the window) and where it is scrolled to, 0..1
//   names: 198, track_step: 16       the names' column's width, px between an opened station's tracks
//   plan, actual, forecast, edit     the tools' toggles (true, true, true, false)
//   tools: false, legend: false      without the tools' row, without the legend
//   hint: "…", hint_tone             the tools' row's right
//   stations: [{name, km, tracks: ["6", "4", "II"], opened, control: "ДСП", tone: "info"}]
//   trains: [{number, kind, plan: [<point>, …], actual, forecast, label: ["12:04", "actual", 1],
//             run: [<point>, …]      what it runs and will run, cut at `now` into actual and forecast
//             late: 3}]              or the plan this many minutes later, cut the same way
//   windows: [{station, tracks: ["3", "5"], time: ["12:50", "13:30"]}, {between: ["Липовая", "Кедровая"], odd: true, time}]
//   alarms: [{at: <point>, text, text_at: [dx, dy], pulse, card: "float:id"}]
//   ghosts: [{thread: [<point>, …], tone, width, number, label: ["13:00", -1], selected}]
//   notes: [{arrow: [<point>, <point>], tone, dx, dy}, {handle: <point>, tone}, {cursor: <point>, dx, dy},
//           {tag: "на 4П", at: <point>, tone, dx, dy}]
//   selected: "train:2406"
//   legend_marks: [["ghost", "warn", "сдвинута правкой"], …]   the legend's third row
// <point>: ["12:38", "Берёзово", "3"] (a station, its track), ["12:42", 6.6] (a stretch, by km);
// a time is "12:42", "12:42:30" or minutes.
//
// {kind: "graph_mini", …}: the line's mini-diagram beside the graph:
//   stations: [["Сосновка", 0], ["Берёзово", 7.4], …], blocks: [4, 5, 4], selected: "2406"
//   trains: [{number, stretch: 0, track: "II", block: 2, delay: "+3"}, {number, station: "Берёзово", track: "IIП", dy}]

#include "blocks_internal.hpp"
#include "sheets.hpp"

#include <openrts/dispatch/graph.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <map>
#include <numbers>
#include <unordered_map>

namespace openrts::dispatch {

using core::json5::Value;
using ui::tr;
using ui::trf;
using namespace detail;

namespace {

constexpr ImU32 rgb(const int r, const int g, const int b) {
    return IM_COL32(r, g, b, 255);
}

// The grid's own greys and the possessions' colours (the mock-ups' gid_d_base.py).
constexpr ImU32 tick_colour = rgb(112, 120, 134);       // a minute's and five minutes' tick on a station's axis
constexpr ImU32 tick_major_colour = rgb(176, 184, 198); // an hour's and a half hour's
constexpr ImU32 hour_colour = rgb(96, 104, 118);        // the hour's line through the graph
constexpr ImU32 axis_colour = rgb(70, 76, 88);
constexpr ImU32 track_colour = rgb(58, 64, 76);
constexpr ImU32 window_line = rgb(232, 234, 240);
constexpr ImU32 window_dash = rgb(236, 204, 70);
constexpr ImU32 window_fill = rgb(58, 54, 36);
constexpr ImU32 halo_colour = rgb(210, 228, 255); // under the chosen train's thread

constexpr float ruler_height = 35.0f; // the time ruler, pinned at the top
constexpr float ruler_axis = 26.0f;
constexpr float top_margin = 16.0f;   // the first station's axis under the ruler
constexpr float bottom_margin = 12.0f;

ImVec2 operator+(const ImVec2 a, const ImVec2 b) noexcept { return {a.x + b.x, a.y + b.y}; }
ImVec2 operator-(const ImVec2 a, const ImVec2 b) noexcept { return {a.x - b.x, a.y - b.y}; }
ImVec2 operator*(const ImVec2 a, const float k) noexcept { return {a.x * k, a.y * k}; }
float length(const ImVec2 v) noexcept { return std::sqrt(v.x * v.x + v.y * v.y); }

// ---------------------------------------------------------------- kinds of trains

struct KindRange {
    int first;
    int last;
    GraphKind kind;
};
constexpr GraphKind other_kind{"other", "plan", false, false};
// Sections 1.1-1.7 of the numbering table: a train's number says its kind.
constexpr KindRange kind_ranges[] = {
    {1, 998, {"passenger", "red", false, false}},     {1001, 1998, {"special", "brown", true, false}},
    {2001, 2998, {"through", "lblue", false, false}}, {3001, 3398, {"district", "yellow", false, false}},
    {3401, 3498, {"pickup", "lblue", false, true}},   {3501, 3998, {"trip", "brown", false, false}},
    {4001, 4998, {"locomotive", "blue", false, true}}, {5001, 5998, {"technical", "yellow", false, false}},
    {6001, 7628, {"suburban", "red", false, false}},  {7631, 7998, {"technical", "yellow", false, false}},
    {8001, 8048, {"recovery", "green", false, false}}, {9201, 9798, {"heavy", "blue", true, false}},
};

// ---------------------------------------------------------------- reading a scene

std::string text_in(const Value& o, const char* key) {
    const auto* v = o.is_object() ? o.find(key) : nullptr;
    return v && v->is_string() ? v->string : std::string();
}
double number_in(const Value& o, const char* key, const double fallback) {
    const auto* v = o.is_object() ? o.find(key) : nullptr;
    return v && v->is_number() ? v->number : fallback;
}
bool flag_in(const Value& o, const char* key, const bool fallback) {
    const auto* v = o.is_object() ? o.find(key) : nullptr;
    return v && v->is_boolean() ? v->boolean : fallback;
}
const std::vector<Value>& list_in(const Value& o, const char* key) {
    static const std::vector<Value> none;
    const auto* v = o.is_object() ? o.find(key) : nullptr;
    return v && v->is_array() ? v->items : none;
}
std::string string_of(const Value& v) {
    if (v.is_string()) return v.string;
    if (v.is_number()) {
        const auto whole = static_cast<long long>(v.number);
        return static_cast<double>(whole) == v.number ? std::to_string(whole) : std::to_string(v.number);
    }
    return {};
}
double time_of(const Value* v, const double fallback) {
    if (!v) return fallback;
    if (v->is_number()) return v->number;
    if (v->is_string()) return graph_time(v->string);
    return fallback;
}

GraphPoint point_of(const Value& v) {
    GraphPoint p;
    if (v.is_array()) {
        if (!v.items.empty()) p.time = time_of(&v.items[0], 0.0);
        if (v.items.size() > 1) {
            if (v.items[1].is_number()) p.km = v.items[1].number;
            else p.station = string_of(v.items[1]);
        }
        if (v.items.size() > 2) p.track = string_of(v.items[2]);
    } else if (v.is_object()) {
        p.time = time_of(v.find("time"), 0.0);
        p.station = text_in(v, "station");
        if (const auto* t = v.find("track")) p.track = string_of(*t);
        p.km = number_in(v, "km", 0.0);
    }
    return p;
}

GraphThread thread_of(const Value* v) {
    GraphThread out;
    if (v && v->is_array())
        for (const auto& p : v->items) out.push_back(point_of(p));
    return out;
}

// ["12:04", "actual", 1] or ["13:00", -1].
std::optional<GraphLabel> label_of(const Value* v) {
    if (!v || !v->is_array() || v->items.empty()) return std::nullopt;
    GraphLabel label;
    label.time = time_of(&v->items[0], 0.0);
    for (std::size_t i = 1; i < v->items.size(); ++i) {
        if (v->items[i].is_string()) label.layer = v->items[i].string;
        else if (v->items[i].is_number()) label.side = v->items[i].number < 0 ? -1 : +1;
    }
    return label;
}

void time_pair(const Value* v, double& begin, double& end) {
    if (!v || !v->is_array() || v->items.size() < 2) return;
    begin = time_of(&v->items[0], begin);
    end = time_of(&v->items[1], end);
}

double km_of(const GraphView& view, const GraphPoint& p) {
    if (p.station.empty()) return p.km;
    for (const auto& s : view.stations)
        if (s.name == p.station) return s.km;
    return p.km;
}

// A run cut at `now`: what is behind is the actual thread, the rest the
// forecast; the cut lies on a stretch by its distance, or in a station.
void cut_run(const GraphView& view, const GraphThread& run, const double now, GraphThread& actual, GraphThread& forecast) {
    if (run.empty()) return;
    if (run.front().time >= now) {
        forecast = run;
        return;
    }
    if (run.back().time <= now) {
        actual = run;
        return;
    }
    for (std::size_t i = 0; i + 1 < run.size(); ++i) {
        const auto& a = run[i];
        const auto& b = run[i + 1];
        if (a.time > now || now > b.time) continue;
        GraphPoint cut;
        cut.time = now;
        if (!a.station.empty() && a.station == b.station) {
            cut.station = a.station;
            cut.track = a.track;
        } else {
            const double ka = km_of(view, a);
            const double kb = km_of(view, b);
            cut.km = b.time > a.time ? ka + (now - a.time) / (b.time - a.time) * (kb - ka) : ka;
        }
        actual.assign(run.begin(), run.begin() + static_cast<std::ptrdiff_t>(i) + 1);
        actual.push_back(cut);
        forecast.push_back(cut);
        forecast.insert(forecast.end(), run.begin() + static_cast<std::ptrdiff_t>(i) + 1, run.end());
        return;
    }
}

GraphNote note_of(const Value& o) {
    GraphNote note;
    note.tone = tone_from(text_in(o, "tone"));
    note.dx = static_cast<float>(number_in(o, "dx", 0.0));
    note.dy = static_cast<float>(number_in(o, "dy", 0.0));
    if (const auto* a = o.find("arrow"); a && a->is_array() && a->items.size() >= 2) {
        note.kind = "arrow";
        note.from = point_of(a->items[0]);
        note.to = point_of(a->items[1]);
    } else if (const auto* h = o.find("handle")) {
        note.kind = "handle";
        note.from = point_of(*h);
    } else if (const auto* c = o.find("cursor")) {
        note.kind = "cursor";
        note.from = point_of(*c);
    } else if (const auto* t = o.find("tag")) {
        note.kind = "tag";
        note.text = string_of(*t);
        if (const auto* at = o.find("at")) note.from = point_of(*at);
    }
    return note;
}

} // namespace

// ---------------------------------------------------------------- the public pieces

const GraphKind& graph_kind(const std::string_view number, const std::string_view key) {
    if (!key.empty()) {
        for (const auto& r : kind_ranges)
            if (r.kind.key == key) return r.kind;
        return other_kind;
    }
    int n = 0;
    if (number.empty() || number.size() > 6) return other_kind;
    for (const char c : number) {
        if (c < '0' || c > '9') return other_kind;
        n = n * 10 + (c - '0');
    }
    for (const auto& r : kind_ranges)
        if (r.first <= n && n <= r.last) return r.kind;
    return other_kind;
}

const char* graph_kind_name(const GraphKind& kind) {
    const std::string_view k = kind.key;
    if (k == "passenger") return tr("passenger");
    if (k == "special") return tr("specialised freight");
    if (k == "through") return tr("through freight");
    if (k == "district") return tr("district freight");
    if (k == "pickup") return tr("pick-up freight");
    if (k == "trip") return tr("trip or transfer train");
    if (k == "locomotive") return tr("light locomotive");
    if (k == "technical") return tr("technical train");
    if (k == "suburban") return tr("suburban");
    if (k == "recovery") return tr("recovery train");
    if (k == "heavy") return tr("joined or heavy freight");
    return tr("other");
}

unsigned int graph_colour(const std::string_view name) {
    struct Named {
        std::string_view name;
        ImU32 colour;
    };
    static constexpr Named table[] = {
        {"red", rgb(255, 98, 92)},     {"yellow", rgb(236, 204, 70)}, {"brown", rgb(200, 136, 84)}, {"blue", rgb(92, 132, 255)},
        {"lblue", rgb(110, 202, 255)}, {"green", rgb(98, 214, 122)},  {"plan", rgb(176, 180, 188)}, {"now", rgb(255, 98, 66)},
        {"alarm", rgb(255, 64, 64)},   {"ghost", rgb(210, 216, 230)}, {"limit", rgb(56, 112, 255)},
    };
    for (const auto& n : table)
        if (n.name == name) return n.colour;
    return diagram::colour(name);
}

double graph_time(const std::string_view text) {
    double parts[3] = {0.0, 0.0, 0.0};
    int n = 0;
    double value = 0.0;
    double scale = 0.0; // above zero: after the decimal point
    bool any = false;
    const auto close = [&] {
        if (n < 3) parts[n++] = value;
        value = 0.0;
        scale = 0.0;
    };
    for (const char c : text) {
        if (c >= '0' && c <= '9') {
            any = true;
            if (scale > 0.0) {
                value += (c - '0') * scale;
                scale /= 10.0;
            } else {
                value = value * 10.0 + (c - '0');
            }
        } else if (c == ':') {
            close();
        } else if (c == '.' || c == ',') {
            scale = 0.1;
        }
    }
    if (!any) return 0.0;
    close();
    if (n == 1) return parts[0]; // minutes as they are
    return parts[0] * 60.0 + parts[1] + parts[2] / 60.0;
}

std::string graph_time_text(const double minutes, const bool with_seconds) {
    const auto total = static_cast<long long>(std::floor(minutes * 60.0 + 1e-6));
    const long long day = 24LL * 3600LL;
    const long long s = ((total % day) + day) % day;
    char buffer[32];
    if (with_seconds)
        std::snprintf(buffer, sizeof buffer, "%02d:%02d:%02d", static_cast<int>(s / 3600), static_cast<int>(s / 60 % 60), static_cast<int>(s % 60));
    else std::snprintf(buffer, sizeof buffer, "%02d:%02d", static_cast<int>(s / 3600), static_cast<int>(s / 60 % 60));
    return buffer;
}

std::optional<int> typed_clock(const std::string_view text) {
    // Hours and minutes with anything of ":.,- " between them, or the four (three) digits together.
    std::string digits[2];
    int part = 0;
    for (const char c : text) {
        if (c >= '0' && c <= '9') digits[part] += c;
        else if (c == ' ' && digits[part].empty()) continue;
        else if ((c == ':' || c == '.' || c == ',' || c == '-' || c == ' ') && part == 0) part = 1;
        else if (c != ' ') return std::nullopt;
    }
    if (part == 0 || digits[1].empty()) {
        if (part == 1 || digits[0].size() < 3 || digits[0].size() > 4) return std::nullopt;
        digits[1] = digits[0].substr(digits[0].size() - 2);
        digits[0].resize(digits[0].size() - 2);
    }
    if (digits[0].empty() || digits[0].size() > 2 || digits[1].size() != 2) return std::nullopt;
    const int hours = std::stoi(digits[0]), minutes = std::stoi(digits[1]);
    if (hours > 24 || minutes > 59 || (hours == 24 && minutes > 0)) return std::nullopt;
    return (hours % 24) * 60 + minutes;
}

double clock_near(const int clock, const double near_by) {
    constexpr double day = 24.0 * 60.0;
    return clock + std::round((near_by - clock) / day) * day;
}

double clock_after(const int clock, const double after) {
    constexpr double day = 24.0 * 60.0;
    return clock + (std::floor((after - clock) / day) + 1.0) * day;
}

bool odd_track(const std::string_view name, const int normal_dir) {
    // I, III, V, 1, 3 are the odd ones; II, IV, 2, 4 the even ones.
    if (!name.empty() && name.find_first_not_of("IV") == std::string_view::npos) {
        if (name == "II" || name == "IV" || name == "VI") return false;
        return true;
    }
    if (!name.empty() && name.back() >= '0' && name.back() <= '9') return (name.back() - '0') % 2 != 0;
    return normal_dir >= 0;
}

std::string graph_place_text(const GraphView& view, const GraphPoint& point) {
    const std::string time = graph_time_text(point.time);
    if (!point.station.empty()) {
        std::string out = time + " · " + point.station;
        if (!point.track.empty()) out += ", " + trf("track %s", point.track.c_str());
        return out;
    }
    const auto& st = view.stations;
    for (std::size_t i = 0; i + 1 < st.size(); ++i)
        if (point.km >= st[i].km && point.km <= st[i + 1].km) return time + " · " + st[i].name + " — " + st[i + 1].name;
    return time;
}

GraphView graph_from(const Value& value) {
    GraphView view;
    if (!value.is_object()) return view;
    time_pair(value.find("time"), view.begin, view.end);
    time_pair(value.find("day"), view.day_begin, view.day_end);
    if (const auto* now = value.find("now")) view.now = time_of(now, 0.0);
    view.height_scale = number_in(value, "scale", 1.0);
    view.scroll = number_in(value, "scroll", 0.0);
    view.names_width = static_cast<float>(number_in(value, "names", view.names_width));
    view.track_step = static_cast<float>(number_in(value, "track_step", view.track_step));
    view.show_plan = flag_in(value, "plan", true);
    view.show_actual = flag_in(value, "actual", true);
    view.show_forecast = flag_in(value, "forecast", true);
    view.edit = flag_in(value, "edit", false);
    view.hint = text_in(value, "hint");
    if (value.find("hint_tone")) view.hint_tone = tone_from(text_in(value, "hint_tone"));
    view.selected = text_in(value, "selected");
    for (const auto& s : list_in(value, "stations")) {
        GraphStation station;
        if (s.is_array()) { // ["Сосновка", 0]
            if (!s.items.empty()) station.name = string_of(s.items[0]);
            if (s.items.size() > 1 && s.items[1].is_number()) station.km = s.items[1].number;
        } else {
            station.name = text_in(s, "name");
            station.km = number_in(s, "km", 0.0);
            for (const auto& t : list_in(s, "tracks")) station.tracks.push_back(string_of(t));
            station.opened = flag_in(s, "opened", false);
            station.control = text_in(s, "control");
            if (s.find("tone")) station.control_tone = tone_from(text_in(s, "tone"));
        }
        view.stations.push_back(std::move(station));
    }
    for (const auto& t : list_in(value, "trains")) {
        GraphTrain train;
        train.number = t.find("number") ? string_of(*t.find("number")) : std::string();
        train.kind = text_in(t, "kind");
        train.plan = thread_of(t.find("plan"));
        train.actual = thread_of(t.find("actual"));
        train.forecast = thread_of(t.find("forecast"));
        train.label = label_of(t.find("label"));
        // The shorthands: a whole run, or the plan so many minutes late, cut at `now`.
        GraphThread run = thread_of(t.find("run"));
        bool by_plan = false;
        if (run.empty() && t.find("late") && train.actual.empty() && train.forecast.empty()) {
            run = train.plan;
            const double late = number_in(t, "late", 0.0);
            for (auto& p : run) p.time += late;
            by_plan = true;
        }
        if (!run.empty() && view.now) cut_run(view, run, *view.now, train.actual, train.forecast);
        // A train that has not started yet has its plan and nothing else to say.
        if (by_plan && train.actual.empty()) train.forecast.clear();
        view.trains.push_back(std::move(train));
    }
    for (const auto& w : list_in(value, "windows")) {
        GraphWindow window;
        window.station = text_in(w, "station");
        for (const auto& t : list_in(w, "tracks")) window.tracks.push_back(string_of(t));
        if (const auto* t = w.find("track")) window.tracks.push_back(string_of(*t));
        if (const auto& between = list_in(w, "between"); between.size() >= 2) {
            window.from = string_of(between[0]);
            window.to = string_of(between[1]);
        }
        window.odd = flag_in(w, "odd", true);
        time_pair(w.find("time"), window.begin, window.end);
        view.windows.push_back(std::move(window));
    }
    for (const auto& a : list_in(value, "alarms")) {
        GraphAlarm alarm;
        if (const auto* at = a.find("at")) alarm.at = point_of(*at);
        alarm.text = text_in(a, "text");
        if (const auto& at = list_in(a, "text_at"); at.size() >= 2 && at[0].is_number() && at[1].is_number()) {
            alarm.text_dx = static_cast<float>(at[0].number);
            alarm.text_dy = static_cast<float>(at[1].number);
        }
        alarm.pulse = flag_in(a, "pulse", false);
        alarm.card = text_in(a, "card");
        view.alarms.push_back(std::move(alarm));
    }
    for (const auto& g : list_in(value, "ghosts")) {
        GraphGhost ghost;
        ghost.thread = thread_of(g.find("thread"));
        ghost.tone = tone_from(text_in(g, "tone"));
        ghost.width = static_cast<float>(number_in(g, "width", ghost.width));
        if (const auto* n = g.find("number")) ghost.number = string_of(*n);
        ghost.label = label_of(g.find("label"));
        ghost.selected = flag_in(g, "selected", false);
        view.ghosts.push_back(std::move(ghost));
    }
    for (const auto& n : list_in(value, "notes"))
        if (n.is_object()) view.notes.push_back(note_of(n));
    view.legend_marks = legend_from(value.find("legend_marks"));
    return view;
}

GraphMini graph_mini_from(const Value& value) {
    GraphMini mini;
    for (const auto& s : list_in(value, "stations")) {
        GraphStation station;
        if (s.is_array()) {
            if (!s.items.empty()) station.name = string_of(s.items[0]);
            if (s.items.size() > 1 && s.items[1].is_number()) station.km = s.items[1].number;
        } else {
            station.name = text_in(s, "name");
            station.km = number_in(s, "km", 0.0);
        }
        mini.stations.push_back(std::move(station));
    }
    for (const auto& b : list_in(value, "blocks"))
        if (b.is_number()) mini.blocks.push_back(std::max(1, static_cast<int>(b.number)));
    for (const auto& t : list_in(value, "trains")) {
        GraphMiniTrain train;
        if (const auto* n = t.find("number")) train.number = string_of(*n);
        train.kind = text_in(t, "kind");
        train.stretch = static_cast<int>(number_in(t, "stretch", -1.0));
        train.block = static_cast<int>(number_in(t, "block", 0.0));
        train.station = text_in(t, "station");
        if (const auto* track = t.find("track")) train.track = string_of(*track);
        train.dy = static_cast<float>(number_in(t, "dy", 0.0));
        train.delay = text_in(t, "delay");
        mini.trains.push_back(std::move(train));
    }
    mini.selected = text_in(value, "selected");
    return mini;
}

// ---------------------------------------------------------------- drawing

namespace {

void dashed(ImDrawList* list, const std::vector<ImVec2>& points, const ImU32 colour, const float width, const float dash, const float gap) {
    bool on = true;
    float left = dash;
    for (std::size_t i = 0; i + 1 < points.size(); ++i) {
        ImVec2 a = points[i];
        const ImVec2 b = points[i + 1];
        float rest = length(b - a);
        if (rest <= 0.0f) continue;
        const ImVec2 u = (b - a) * (1.0f / rest);
        while (rest > 0.0f) {
            const float step = std::min(left, rest);
            const ImVec2 c = a + u * step;
            if (on) list->AddLine(a, c, colour, width);
            a = c;
            rest -= step;
            left -= step;
            if (left <= 0.0f) {
                on = !on;
                left = on ? dash : gap;
            }
        }
    }
}

void solid(ImDrawList* list, const std::vector<ImVec2>& points, const ImU32 colour, const float width) {
    if (points.size() >= 2) list->AddPolyline(points.data(), static_cast<int>(points.size()), colour, ImDrawFlags_None, width);
}

// One line of text turned to `angle` (radians, the screen's y down),
// centred beside the point: side +1 above the line, -1 below it; a thin halo
// of the background keeps it readable over the lines. Returns its box
// (`draw` false: only measured).
ImRect text_along(ImDrawList* list, const Face& font, const ImVec2 at, const std::string& s, const float angle, const ImU32 colour,
                  const ImU32 halo, const int side, const float gap, const bool draw) {
    const char* begin = s.c_str();
    const char* end = begin + s.size();
    const ImVec2 size = font.font->CalcTextSizeA(font.size, FLT_MAX, 0.0f, begin, end);
    const float half = size.y / 2;
    const float sn = std::sin(angle);
    const float cs = std::cos(angle);
    const ImVec2 centre{at.x + sn * static_cast<float>(side) * (half + gap), at.y - cs * static_cast<float>(side) * (half + gap)};
    const ImVec2 extent{std::abs(cs) * size.x / 2 + std::abs(sn) * half, std::abs(sn) * size.x / 2 + std::abs(cs) * half};
    const ImRect box{centre - extent, centre + extent};
    if (!draw) return box;
    const int first = list->VtxBuffer.Size;
    const ImVec2 p{centre.x - size.x / 2, centre.y - size.y / 2};
    // The list's own clip rectangle still cuts it; this one only keeps the font from dropping letters that are
    // inside it after the turn.
    const ImVec4 everywhere{-100000.0f, -100000.0f, 100000.0f, 100000.0f};
    static constexpr float around[][2] = {{-1.5f, 0.0f}, {1.5f, 0.0f}, {0.0f, -1.5f}, {0.0f, 1.5f}, {-1.0f, -1.0f}, {1.0f, -1.0f}, {-1.0f, 1.0f}, {1.0f, 1.0f}};
    for (const auto& o : around) font.font->RenderText(list, font.size, {p.x + o[0], p.y + o[1]}, halo, everywhere, begin, end);
    font.font->RenderText(list, font.size, p, colour, everywhere, begin, end);
    for (int i = first; i < list->VtxBuffer.Size; ++i) {
        ImVec2& v = list->VtxBuffer[i].pos;
        const ImVec2 d = v - centre;
        v = {centre.x + d.x * cs - d.y * sn, centre.y + d.x * sn + d.y * cs};
    }
    return box;
}

void text_centred(ImDrawList* list, const Face& font, const ImVec2 centre, const ImU32 colour, const char* s) {
    const ImVec2 size = font.font->CalcTextSizeA(font.size, FLT_MAX, 0.0f, s);
    list->AddText(font.font, font.size, {std::floor(centre.x - size.x / 2 + 0.5f), std::floor(centre.y - size.y / 2 + 0.5f)}, colour, s);
}

// A text cut to a width, «…» in place of what did not fit.
std::string fitted(const Face& f, const std::string& text, const float width) {
    if (f.font->CalcTextSizeA(f.size, FLT_MAX, 0.0f, text.c_str()).x <= width) return text;
    static const std::string dots = "…";
    std::string cut = text;
    while (!cut.empty()) {
        // One UTF-8 character off the end: its continuation bytes, then its first one.
        while (!cut.empty() && (static_cast<unsigned char>(cut.back()) & 0xC0) == 0x80) cut.pop_back();
        if (!cut.empty()) cut.pop_back();
        const std::string shown = cut + dots;
        if (f.font->CalcTextSizeA(f.size, FLT_MAX, 0.0f, shown.c_str()).x <= width) return shown;
    }
    return dots;
}

// The interface's fonts as the graph uses them.
struct Faces {
    Face plain;
    Face bold;
    Face small;      // track names
    Face small_bold; // chips, tags
};
Faces faces_of(const Context& context) {
    Faces f;
    f.plain = {ImGui::GetFont(), ImGui::GetFontSize()};
    f.bold = f.plain;
    f.small = {f.plain.font, 13.0f};
    f.small_bold = f.small;
    if (context.fonts) {
        if (context.fonts->bold) f.bold = {context.fonts->bold, context.fonts->bold->FontSize};
        if (context.fonts->diagram.mono_bold) f.small_bold = {context.fonts->diagram.mono_bold, context.fonts->diagram.mono_bold->FontSize};
    }
    return f;
}

// A train's number in a frame of its colour with its direction's triangle
// and its delay; `right`: its right middle at `at`, else its left middle.
ImVec2 badge_size(const Faces& f, const std::string& number, const int dir, const std::string& delay) {
    const float tw = f.bold.font->CalcTextSizeA(f.bold.size, FLT_MAX, 0.0f, number.c_str()).x;
    const float aw = dir ? 10.0f : 0.0f;
    const float dw = delay.empty() ? 0.0f : f.small_bold.font->CalcTextSizeA(f.small_bold.size, FLT_MAX, 0.0f, delay.c_str()).x + 7.0f;
    return {tw + 10.0f + aw + dw, f.bold.size + 6.0f};
}

ImRect badge(ImDrawList* list, const Faces& f, const ImVec2 at, const bool right, const std::string& number, const int dir, const ImU32 col,
             const std::string& delay, const bool selected) {
    const ImU32 background = rgb(12, 13, 16);
    const float aw = dir ? 10.0f : 0.0f;
    const float dw = delay.empty() ? 0.0f : f.small_bold.font->CalcTextSizeA(f.small_bold.size, FLT_MAX, 0.0f, delay.c_str()).x + 7.0f;
    const ImVec2 size = badge_size(f, number, dir, delay);
    const float w = size.x;
    const float h = size.y;
    const ImVec2 p0{std::floor(right ? at.x - w : at.x), std::floor(at.y - h / 2)};
    if (selected) list->AddRect(p0 - ImVec2{3, 3}, p0 + ImVec2{w + 3, h + 3}, diagram::colour("selected"), 3.0f, 0, 2.0f);
    list->AddRectFilled(p0, p0 + ImVec2{w, h}, background, 2.0f);
    list->AddRect(p0, p0 + ImVec2{w, h}, col, 2.0f, 0, 1.5f);
    const float tx = p0.x + 5.0f + (dir < 0 ? aw : 0.0f);
    list->AddText(f.bold.font, f.bold.size, {tx, std::floor(p0.y + (h - f.bold.size) / 2)}, col, number.c_str());
    if (dir) {
        const float ax = dir > 0 ? p0.x + w - 5.0f - dw - 3.0f : p0.x + 7.0f;
        const float ay = p0.y + h / 2;
        const float d = dir > 0 ? 1.0f : -1.0f;
        list->AddTriangleFilled({ax - 3.5f * d, ay - 4.5f}, {ax + 3.5f * d, ay}, {ax - 3.5f * d, ay + 4.5f}, col);
    }
    if (!delay.empty()) {
        const bool early = delay.starts_with("-") || delay.starts_with("\xE2\x88\x92");
        int minutes = 0;
        for (const char ch : delay)
            if (ch >= '0' && ch <= '9') minutes = minutes * 10 + (ch - '0');
        const ImU32 dcol = early ? diagram::colour("ok") : minutes >= 5 ? diagram::colour("error") : diagram::colour("warn");
        list->AddLine({p0.x + w - dw - 1, p0.y + 3}, {p0.x + w - dw - 1, p0.y + h - 3}, diagram::mix(col, background, 0.5f));
        const float dx = p0.x + w - 4 - (dw - 7.0f);
        list->AddText(f.small_bold.font, f.small_bold.size, {dx, std::floor(p0.y + (h - f.small_bold.size) / 2)}, dcol, delay.c_str());
    }
    return {p0, p0 + ImVec2{w, h}};
}

// ---------------------------------------------------------------- the graph's geometry

struct Band {
    float top = 0.0f; // its first track's (or its axis') y on the screen
    float bottom = 0.0f;
    bool opened = false;
    std::vector<float> tracks;
};

struct Spot {
    float x = 0.0f;
    float y = 0.0f;
    int station = -1; // -1: on a stretch
};

struct Geometry {
    const GraphView* view = nullptr;
    ImRect rect;  // all of it
    ImRect rows;  // the stations' rows under the ruler: what the threads are cut to
    float x0 = 0.0f; // the time shown, left to right
    float x1 = 0.0f;
    double t0 = 0.0;
    double t1 = 1.0;
    float view_height = 0.0f;    // the rows' height
    float content_height = 0.0f; // the whole line's at this scale
    float offset = 0.0f;         // how far it is scrolled, px
    std::vector<Band> bands;
    std::unordered_map<std::string_view, int> index;

    [[nodiscard]] float x(const double t) const { return x0 + static_cast<float>((t - t0) / (t1 - t0)) * (x1 - x0); }
    [[nodiscard]] float per_minute() const { return (x1 - x0) / static_cast<float>(t1 - t0); }
    [[nodiscard]] int station(const std::string_view name) const {
        const auto it = index.find(name);
        return it == index.end() ? -1 : it->second;
    }
    [[nodiscard]] float y_km(const double km) const {
        const auto& st = view->stations;
        if (km <= st.front().km) return bands.front().top;
        if (km >= st.back().km) return bands.back().bottom;
        const auto next = std::upper_bound(st.begin(), st.end(), km, [](const double k, const GraphStation& s) { return k < s.km; });
        const auto i = static_cast<std::size_t>(next - st.begin());
        const double span = st[i].km - st[i - 1].km;
        const float ya = bands[i - 1].bottom;
        const float yb = bands[i].top;
        return span > 0.0 ? ya + static_cast<float>((km - st[i - 1].km) / span) * (yb - ya) : ya;
    }
    [[nodiscard]] float y_station(const int s, const std::string& track) const {
        const Band& band = bands[static_cast<std::size_t>(s)];
        if (band.opened && !track.empty()) {
            const auto& tracks = view->stations[static_cast<std::size_t>(s)].tracks;
            for (std::size_t i = 0; i < tracks.size() && i < band.tracks.size(); ++i)
                if (tracks[i] == track) return band.tracks[i];
        }
        return (band.top + band.bottom) / 2;
    }
    [[nodiscard]] Spot spot(const GraphPoint& p) const {
        const int s = p.station.empty() ? -1 : station(p.station);
        if (s < 0) return {x(p.time), y_km(p.km), -1};
        return {x(p.time), y_station(s, p.track), s};
    }
    [[nodiscard]] ImVec2 at(const GraphPoint& p) const {
        const Spot s = spot(p);
        return {s.x, s.y};
    }
    // The point of the graph under a place of the screen: a station (its track when it is
    // opened) within a few px of its line, else a place of the stretch between two.
    [[nodiscard]] GraphPoint point_at(const ImVec2 p) const {
        GraphPoint out;
        out.time = t0 + static_cast<double>((p.x - x0) / (x1 - x0)) * (t1 - t0);
        const auto& st = view->stations;
        for (std::size_t i = 0; i < bands.size(); ++i) {
            const Band& band = bands[i];
            if (p.y < band.top - 7.0f || p.y > band.bottom + 7.0f) continue;
            out.station = st[i].name;
            out.km = st[i].km;
            if (band.opened) {
                std::size_t best = 0;
                for (std::size_t t = 1; t < band.tracks.size(); ++t)
                    if (std::abs(band.tracks[t] - p.y) < std::abs(band.tracks[best] - p.y)) best = t;
                if (best < st[i].tracks.size()) out.track = st[i].tracks[best];
            }
            return out;
        }
        for (std::size_t i = 0; i + 1 < bands.size(); ++i) {
            const float ya = bands[i].bottom;
            const float yb = bands[i + 1].top;
            if (p.y <= ya || p.y >= yb) continue;
            out.km = st[i].km + static_cast<double>((p.y - ya) / (yb - ya)) * (st[i + 1].km - st[i].km);
            return out;
        }
        const auto& end = p.y < bands.front().top ? st.front() : st.back();
        out.station = end.name;
        out.km = end.km;
        return out;
    }
};

// The stations' places down a height by their distances along the line, no two nearer than `gap`:
// the px per km is found so that the whole takes the height (stations that lie close on a real
// line, a junction's two yards, would else be written over one another). Where the gaps alone need
// more than the height the last place is beyond it.
std::vector<float> spread(const std::vector<double>& km, const float height, const float gap) {
    std::vector<float> at(km.size(), 0.0f);
    if (km.size() < 2) return at;
    const auto total = [&](const double k) {
        double sum = 0.0;
        for (std::size_t i = 1; i < km.size(); ++i) sum += std::max(static_cast<double>(gap), (km[i] - km[i - 1]) * k);
        return sum;
    };
    double lo = 0.0;
    double hi = static_cast<double>(height) / std::max(1e-9, km.back() - km.front());
    for (int i = 0; i < 40; ++i) {
        const double mid = (lo + hi) / 2;
        (total(mid) > static_cast<double>(height) ? hi : lo) = mid;
    }
    for (std::size_t i = 1; i < km.size(); ++i) at[i] = at[i - 1] + static_cast<float>(std::max(static_cast<double>(gap), (km[i] - km[i - 1]) * lo));
    return at;
}

// A train's card beside the pointer (or beside `at`, a script's pointer): its title, then rows of a
// label and a value. A train without a card: its number and kind, as before.
void train_card_tip(const GraphTrain& train, const Faces& faces, const ImVec2* at) {
    // A script's pointer: the card is kept inside the window by its size of the frame before (the
    // mouse's own tooltip is kept there by ImGui).
    static ImVec2 last_size{0.0f, 0.0f};
    if (at) {
        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        const ImVec2 lo{viewport->WorkPos.x + 4.0f, viewport->WorkPos.y + 4.0f};
        const ImVec2 hi{viewport->WorkPos.x + viewport->WorkSize.x - last_size.x - 4.0f, viewport->WorkPos.y + viewport->WorkSize.y - last_size.y - 4.0f};
        ImGui::SetNextWindowPos({std::max(lo.x, std::min(at->x + 14.0f, hi.x)), std::max(lo.y, std::min(at->y + 16.0f, hi.y))});
    }
    ImGui::SetNextWindowBgAlpha(1.0f); // over the legend and the threads: nothing shows through its rows
    ImGui::BeginTooltip();
    (void)faces;
    ImGui::TextUnformatted(train.card_title.empty() ? train.number.c_str() : train.card_title.c_str());
    ImGui::Separator();
    if (train.card.empty()) {
        ImGui::TextUnformatted(graph_kind_name(graph_kind(train.number, train.kind)));
    } else if (ImGui::BeginTable("##train_card", 2, ImGuiTableFlags_SizingFixedFit)) {
        ImGui::TableSetupColumn("label", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 17.0f);
        for (const auto& [label, value] : train.card) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextDisabled("%s", label.c_str());
            ImGui::TableNextColumn();
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetFontSize() * 17.0f);
            ImGui::TextUnformatted(value.c_str());
            ImGui::PopTextWrapPos();
        }
        ImGui::EndTable();
    }
    if (!train.schedule.empty()) {
        ImGui::SeparatorText(tr("Schedule (a train's card)"));
        draw_train_schedule(train.schedule, std::max(200.0f, ImGui::GetMainViewport()->WorkSize.x - 80.0f));
    }
    if (at) last_size = ImGui::GetWindowSize();
    ImGui::EndTooltip();
}

Geometry lay_out(const GraphView& view, const ImRect& rect, const float bar, const float names) {
    Geometry g;
    g.view = &view;
    g.rect = rect;
    g.t0 = view.begin;
    g.t1 = view.end;
    const float rows_top = rect.Min.y + ruler_height;
    g.view_height = std::max(1.0f, rect.Max.y - bar - 4.0f - rows_top);
    g.content_height = std::floor(g.view_height * static_cast<float>(view.height_scale));
    float extra = 0.0f;
    for (const auto& s : view.stations)
        if (s.opened && s.tracks.size() > 1) extra += static_cast<float>(s.tracks.size() - 1) * view.track_step;
    std::vector<double> kms;
    for (const auto& s : view.stations) kms.push_back(s.km);
    const float room = std::max(0.0f, g.content_height - top_margin - bottom_margin - extra);
    const std::vector<float> places = spread(kms, room, graph_station_gap);
    // More stations than the height holds at that gap: the rest is scrolled to («по окну» too:
    // the rows are never squeezed nearer than the gap).
    if (places.back() > room) g.content_height = std::ceil(places.back() + top_margin + bottom_margin + extra);
    g.offset = std::floor(static_cast<float>(view.scroll) * std::max(0.0f, g.content_height - g.view_height));
    // The stations' scroll bar at the right when there is anything to scroll.
    const bool tall = g.content_height > g.view_height + 1.0f;
    g.x0 = rect.Min.x + names;
    g.x1 = rect.Max.x - 10.0f - (tall ? bar + 2.0f : 0.0f);
    g.rows = {{rect.Min.x, rows_top}, {g.x1 + 1.0f, rows_top + g.view_height}};
    float shift = 0.0f;
    const float start = g.rows.Min.y - g.offset + top_margin;
    g.bands.reserve(view.stations.size());
    for (std::size_t i = 0; i < view.stations.size(); ++i) {
        const auto& s = view.stations[i];
        Band band;
        band.top = std::floor(start + places[i] + shift) + 0.5f;
        band.bottom = band.top;
        if (s.opened && !s.tracks.empty()) {
            band.opened = true;
            for (std::size_t t = 0; t < s.tracks.size(); ++t) band.tracks.push_back(band.top + static_cast<float>(t) * view.track_step);
            band.bottom = band.tracks.back();
            shift += static_cast<float>(s.tracks.size() - 1) * view.track_step;
        }
        g.bands.push_back(std::move(band));
        g.index.emplace(std::string_view(s.name), static_cast<int>(i));
    }
    return g;
}

// A thread's line on the screen, what of it is in the time shown (and a
// point each side): a station opened into its tracks is entered through its
// band's edge, the stop runs along its track.
std::vector<ImVec2> polyline(const Geometry& g, const GraphThread& thread) {
    std::vector<ImVec2> out;
    const std::size_t n = thread.size();
    if (n < 2) return out;
    const auto by_time = [](const GraphPoint& p, const double t) { return p.time < t; };
    const auto first_in = static_cast<std::size_t>(std::lower_bound(thread.begin(), thread.end(), g.t0, by_time) - thread.begin());
    const auto first_after = static_cast<std::size_t>(std::upper_bound(thread.begin(), thread.end(), g.t1, [](const double t, const GraphPoint& p) { return t < p.time; }) - thread.begin());
    const std::size_t i0 = first_in > 0 ? first_in - 1 : 0;
    const std::size_t i1 = std::min(n - 1, first_after);
    if (i0 >= i1) return out;
    bool last_stretch = false;
    const auto push = [&](const ImVec2 p, const bool stretch, const bool must) {
        if (!out.empty()) {
            const ImVec2 d = p - out.back();
            if (std::abs(d.x) < 0.01f && std::abs(d.y) < 0.01f) return;
            // A run sampled densely (the simulator's) needs no point per sample.
            if (!must && stretch && last_stretch && std::abs(d.x) < 0.75f && std::abs(d.y) < 0.75f) return;
        }
        out.push_back(p);
        last_stretch = stretch;
    };
    for (std::size_t i = i0; i <= i1; ++i) {
        const Spot s = g.spot(thread[i]);
        const bool edge = i == i0 || i == i1;
        if (s.station >= 0 && g.bands[static_cast<std::size_t>(s.station)].opened) {
            const Band& band = g.bands[static_cast<std::size_t>(s.station)];
            if (i > 0) {
                const Spot prev = g.spot(thread[i - 1]);
                if (prev.station != s.station) push({s.x, prev.y < band.top ? band.top : band.bottom}, false, true);
            }
            push({s.x, s.y}, false, true);
            if (i + 1 < n) {
                const Spot next = g.spot(thread[i + 1]);
                if (next.station != s.station) push({s.x, next.y < band.top ? band.top : band.bottom}, false, true);
            }
        } else {
            push({s.x, s.y}, s.station < 0, edge);
        }
    }
    if (out.size() < 2) out.clear();
    return out;
}

struct OnLine {
    ImVec2 at;
    float angle = 0.0f;
};
// The line's point above `x` and its slant there (the stations' upright pieces aside).
std::optional<OnLine> on_line(const std::vector<ImVec2>& points, const float x) {
    for (std::size_t i = 0; i + 1 < points.size(); ++i) {
        const ImVec2 a = points[i];
        const ImVec2 b = points[i + 1];
        if (b.x - a.x < 0.01f) continue;
        if (x < a.x - 0.01f || x > b.x + 0.01f) continue;
        return OnLine{{x, a.y + (x - a.x) / (b.x - a.x) * (b.y - a.y)}, std::atan2(b.y - a.y, b.x - a.x)};
    }
    return std::nullopt;
}

float distance_to(const std::vector<ImVec2>& points, const ImVec2 p) {
    float best = FLT_MAX;
    for (std::size_t i = 0; i + 1 < points.size(); ++i) {
        const ImVec2 a = points[i];
        const ImVec2 d = points[i + 1] - a;
        const float len2 = d.x * d.x + d.y * d.y;
        const float t = len2 > 0.0f ? std::clamp(((p.x - a.x) * d.x + (p.y - a.y) * d.y) / len2, 0.0f, 1.0f) : 0.0f;
        best = std::min(best, length(p - (a + d * t)));
    }
    return best;
}

bool inside(const ImVec2 quad[4], const ImVec2 p) {
    bool positive = false;
    bool negative = false;
    for (int i = 0; i < 4; ++i) {
        const ImVec2 a = quad[i];
        const ImVec2 b = quad[(i + 1) % 4];
        const float cross = (b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x);
        (cross >= 0.0f ? positive : negative) = true;
    }
    return !(positive && negative);
}

// A possession's outline: a white line with yellow dashes over it.
void window_edge(ImDrawList* list, const ImVec2 a, const ImVec2 b, const float width) {
    list->AddLine(a, b, window_line, width);
    dashed(list, {a, b}, window_dash, width, 7.0f, 7.0f);
}

struct Lines {
    std::vector<ImVec2> plan;
    std::vector<ImVec2> actual;
    std::vector<ImVec2> forecast;
};

// The ruler's and the axes' steps for this many px to a minute.
int label_step(const float per_minute) {
    for (const int step : {10, 15, 20, 30, 60, 120, 180, 240, 360})
        if (static_cast<float>(step) * per_minute >= 56.0f) return step;
    return 720;
}

const double height_levels[] = {1.0, 1.5, 2.0, 3.0, 4.0, 6.0};

std::string scale_text(const double scale) {
    char buffer[32];
    std::snprintf(buffer, sizeof buffer, "%g", std::round(scale * 100.0) / 100.0);
    std::string out = buffer;
    if (ui::ui_language() == ui::UiLanguage::russian) std::replace(out.begin(), out.end(), '.', ',');
    return out;
}

// Moves the time shown, kept inside the day the bar scrolls over.
void set_time(GraphView& view, double begin, const double span) {
    const double room = view.day_end - view.day_begin;
    const double s = std::clamp(span, 5.0, std::max(5.0, room));
    begin = std::clamp(begin, view.day_begin, std::max(view.day_begin, view.day_end - s));
    view.begin = begin;
    view.end = begin + s;
}

ImU32 ghost_colour(const Tone tone) {
    return tone == Tone::normal ? graph_colour("ghost") : tone_colour(tone);
}

} // namespace

void draw_graph(GraphView& view, Context& context, const ImVec2 size) {
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    if (size.x < 2 * view.names_width || size.y < 120.0f || view.stations.empty()) {
        view.rows = {};
        ImGui::Dummy(size);
        return;
    }
    auto* list = ImGui::GetWindowDrawList();
    const ImGuiStyle& style = ImGui::GetStyle();
    const ImGuiIO& io = ImGui::GetIO();
    const ImU32 bg = ImGui::GetColorU32(ImGuiCol_WindowBg);
    const ImU32 ink = ImGui::GetColorU32(ImGuiCol_Text);
    const ImU32 dim_colour = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    const Faces faces = faces_of(context);
    const float bar = style.ScrollbarSize;
    const ImRect rect{origin, origin + size};

    view.height_scale = std::clamp(view.height_scale, 1.0, height_levels[std::size(height_levels) - 1]);
    view.scroll = std::clamp(view.scroll, 0.0, 1.0);
    if (view.end - view.begin < 5.0) view.end = view.begin + 5.0;

    // The names' column: as wide as asked, wider for a long name with its chip
    // (up to a third of the view; a longer name is cut with «…»).
    float names = view.names_width;
    for (const auto& s : view.stations) {
        float need = 24.0f + faces.bold.font->CalcTextSizeA(faces.bold.size, FLT_MAX, 0.0f, s.name.c_str()).x + 12.0f;
        if (!s.control.empty()) need += 8.0f + faces.small_bold.font->CalcTextSizeA(faces.small_bold.size, FLT_MAX, 0.0f, s.control.c_str()).x + 12.0f;
        if (!s.tracks.empty()) need += 26.0f; // the tracks' names at the graph's edge
        names = std::max(names, need);
    }
    names = std::floor(std::min(names, size.x * 0.34f));

    // The mouse: one item over the graph (the bars beside it are their own).
    ImGui::PushID("graph");
    const bool pressed = ImGui::InvisibleButton("##area", {size.x - bar - 2.0f, size.y - bar - 4.0f});
    const bool hovered = ImGui::IsItemHovered();
    const ImVec2 mouse = io.MousePos;
    if (hovered) {
        // The wheel is the graph's here, not the window's.
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
        if (io.MouseWheel != 0.0f) {
            // The section's height as it is laid out: «по окну» scrolls too when its rows need more than the window.
            const Geometry before = lay_out(view, rect, bar, names);
            const float view_height = before.view_height;
            const float content = before.content_height;
            const float offset = before.offset;
            if (io.KeyCtrl) {
                // The height, the place under the mouse kept where it is.
                const int levels = static_cast<int>(std::size(height_levels));
                int level = 0;
                for (int i = 0; i < levels; ++i)
                    if (view.height_scale >= height_levels[i] - 0.01) level = i;
                level = std::clamp(level + (io.MouseWheel > 0.0f ? 1 : -1), 0, levels - 1);
                const float under = std::clamp(mouse.y - before.rows.Min.y, 0.0f, view_height);
                const float part = content > 0.0f ? (offset + under) / content : 0.0f;
                view.height_scale = height_levels[level];
                const float grown = lay_out(view, rect, bar, names).content_height;
                view.scroll = grown > view_height + 1.0f ? std::clamp(static_cast<double>((part * grown - under) / (grown - view_height)), 0.0, 1.0) : 0.0;
            } else if (io.KeyShift) {
                const double span = view.end - view.begin;
                set_time(view, view.begin - static_cast<double>(io.MouseWheel) * span / 8.0, span);
            } else if (content > view_height + 1.0f) {
                view.scroll = std::clamp(static_cast<double>((offset - io.MouseWheel * 60.0f) / (content - view_height)), 0.0, 1.0);
            }
        }
    }
    const Geometry g = lay_out(view, rect, bar, names);
    // Where the rows are, for what is drawn beside the graph in step with it.
    {
        GraphRows& rows = view.rows;
        rows.top = g.rows.Min.y;
        rows.bottom = g.rows.Max.y;
        rows.content = g.content_height;
        rows.shown = g.view_height;
        rows.offset = g.offset;
        rows.first.clear();
        rows.last.clear();
        rows.seen = 0;
        for (const Band& band : g.bands) {
            rows.first.push_back(band.top);
            rows.last.push_back(band.bottom);
            if (band.top >= rows.top - 0.5f && band.bottom <= rows.bottom + 0.5f) ++rows.seen;
        }
    }
    const float per_minute = g.per_minute();
    const auto first_minute = static_cast<long long>(std::ceil(g.t0 - 1e-6));
    const auto last_minute = static_cast<long long>(std::floor(g.t1 + 1e-6));
    const ImVec2 clip_min{g.x0, g.rows.Min.y};
    const ImVec2 clip_max{g.x1 + 1.0f, g.rows.Max.y};

    // ---- the time ruler, pinned at the top: a number each ten minutes (as many as fit), a tick each minute
    {
        const float base = rect.Min.y + ruler_axis + 8.0f;
        const int step = label_step(per_minute);
        const int major = step < 30 ? 30 : 60;
        const int minor = per_minute >= 2.5f ? 1 : per_minute * 5.0f >= 2.5f ? 5 : per_minute * 10.0f >= 2.5f ? 10 : 30;
        ImRect now_box;
        const std::string now_text = view.now ? trf("now %s", graph_time_text(*view.now).c_str()) : std::string();
        const bool now_seen = view.now && *view.now >= g.t0 && *view.now <= g.t1;
        if (now_seen) {
            const float w = faces.bold.font->CalcTextSizeA(faces.bold.size, FLT_MAX, 0.0f, now_text.c_str()).x + 12.0f;
            const float nx = g.x(*view.now);
            now_box = {{nx - w / 2, rect.Min.y + 3.0f}, {nx + w / 2, rect.Min.y + 24.0f}};
        }
        for (long long m = first_minute; m <= last_minute; ++m) {
            const float x = std::floor(g.x(static_cast<double>(m))) + 0.5f;
            if (m % 30 == 0) list->AddLine({x, base - 10.0f}, {x, base}, tick_major_colour, 2.0f);
            else if (m % 10 == 0) list->AddLine({x, base - 7.0f}, {x, base}, tick_colour, 1.0f);
            else if (m % minor == 0) list->AddLine({x, base - 4.0f}, {x, base}, diagram::mix(tick_colour, bg, 0.3f), 1.0f);
            if (m % step != 0) continue;
            const bool bold = m % major == 0;
            const Face& font = bold ? faces.bold : faces.plain;
            const std::string label = graph_time_text(static_cast<double>(m));
            const float w = font.font->CalcTextSizeA(font.size, FLT_MAX, 0.0f, label.c_str()).x;
            const float lx = std::clamp(x - w / 2, rect.Min.x + 2.0f, rect.Max.x - 2.0f - w);
            if (now_seen && lx < now_box.Max.x + 4.0f && lx + w > now_box.Min.x - 4.0f) continue; // «сейчас» stands over it
            list->AddText(font.font, font.size, {std::floor(lx), rect.Min.y + 5.0f}, bold ? ink : dim_colour, label.c_str());
        }
        list->AddLine({g.x0, base + 0.5f}, {g.x1, base + 0.5f}, diagram::mix(axis_colour, bg, 0.3f));
    }

    // ---- over the names: when the section is more than the window holds, how much of it is seen
    if (g.content_height > g.view_height + 1.0f) {
        const GraphRows& rows = view.rows;
        const ImVec2 a{rect.Min.x + 6.0f, rect.Min.y + 3.0f};
        const ImVec2 b{std::max(a.x + 40.0f, g.x0 - 28.0f), g.rows.Min.y - 2.0f}; // clear of a time's number at the graph's edge
        const Face& f = faces.small;
        const float width = b.x - a.x;
        const auto lines_of = [&](const std::string& s) { return f.font->CalcTextSizeA(f.size, FLT_MAX, width, s.c_str()).y; };
        const int total = static_cast<int>(view.stations.size());
        std::string text = trf("Stations seen: %d of %d; the wheel scrolls", rows.seen, total);
        if (lines_of(text) > b.y - a.y) text = trf("Stations seen: %d of %d", rows.seen, total);
        if (lines_of(text) > b.y - a.y) text = fitted(f, text, width);
        list->PushClipRect(a, b, true);
        list->AddText(f.font, f.size, a, diagram::colour("callout"), text.c_str(), nullptr, width);
        list->PopClipRect();
    }

    // ---- the stations' names, who sets their routes, the opened ones' tracks
    struct NameRow {
        float y = 0.0f;
        std::size_t station = 0;
    };
    std::vector<NameRow> name_rows;
    list->PushClipRect({rect.Min.x, g.rows.Min.y}, {g.x0, g.rows.Max.y}, true);
    for (std::size_t i = 0; i < view.stations.size(); ++i) {
        const auto& s = view.stations[i];
        const Band& band = g.bands[i];
        if (band.bottom < g.rows.Min.y - 20.0f || band.top > g.rows.Max.y + 20.0f) continue;
        const float cy = band.top;
        name_rows.push_back({cy, i});
        const float ax = rect.Min.x + 12.0f;
        if (band.opened) list->AddTriangleFilled({ax - 4.0f, cy - 2.5f}, {ax + 4.0f, cy - 2.5f}, {ax, cy + 3.5f}, ink);
        else list->AddTriangleFilled({ax - 2.5f, cy - 4.0f}, {ax + 3.5f, cy}, {ax - 2.5f, cy + 4.0f}, s.tracks.empty() ? dim_colour : ink);
        const float nx = rect.Min.x + 24.0f;
        // Who sets its routes: a chip on the name's line; the name takes what is left.
        const float chip_w = s.control.empty() ? 0.0f : faces.small_bold.font->CalcTextSizeA(faces.small_bold.size, FLT_MAX, 0.0f, s.control.c_str()).x + 12.0f;
        const float room = g.x0 - nx - (s.control.empty() ? 0.0f : 8.0f + chip_w) - (s.tracks.empty() ? 6.0f : 26.0f);
        const std::string shown = fitted(faces.bold, s.name, room);
        const float nw = faces.bold.font->CalcTextSizeA(faces.bold.size, FLT_MAX, 0.0f, shown.c_str()).x;
        list->AddText(faces.bold.font, faces.bold.size, {nx, std::floor(cy - faces.bold.size / 2)}, ink, shown.c_str());
        if (!s.control.empty()) {
            // As tall as the row leaves: the chips of two stations at the least gap never touch.
            float gap = 2.0f * 9.0f + 4.0f;
            if (i > 0) gap = std::min(gap, cy - g.bands[i - 1].top);
            if (i + 1 < g.bands.size()) gap = std::min(gap, g.bands[i + 1].top - cy);
            const float ch = std::max(faces.small_bold.size + 2.0f, std::min(18.0f, std::floor(gap) - 3.0f));
            const ImU32 col = tone_colour(s.control_tone);
            const float w = chip_w;
            const ImVec2 a{nx + nw + 8.0f, std::floor(cy - ch / 2)};
            list->AddRectFilled(a, {a.x + w, a.y + ch}, diagram::mix(col, bg, 0.78f), ch / 2);
            list->AddRect(a, {a.x + w, a.y + ch}, diagram::mix(col, bg, 0.35f), ch / 2);
            list->AddText(faces.small_bold.font, faces.small_bold.size, {a.x + 6.0f, std::floor(a.y + (ch - faces.small_bold.size) / 2)},
                          diagram::mix(col, IM_COL32_WHITE, 0.4f), s.control.c_str());
        }
        if (band.opened)
            for (std::size_t t = 0; t < band.tracks.size(); ++t) {
                const std::string& name = s.tracks[t];
                const float w = faces.small.font->CalcTextSizeA(faces.small.size, FLT_MAX, 0.0f, name.c_str()).x;
                list->AddText(faces.small.font, faces.small.size, {std::floor(g.x0 - 6.0f - w), std::floor(band.tracks[t] - faces.small.size / 2)}, dim_colour, name.c_str());
            }
    }
    list->PopClipRect();

    list->PushClipRect(clip_min, clip_max, true);

    // ---- the axes with the time's ticks: a dot each minute, a short tick each five, a long one each half hour;
    // only the hours are lines through the graph
    {
        const bool dots = per_minute >= 3.0f;
        const bool fives = per_minute * 5.0f >= 3.0f;
        const bool halves = per_minute * 30.0f >= 4.0f;
        const auto ticks = [&](const float y) {
            if (y < g.rows.Min.y - 8.0f || y > g.rows.Max.y + 8.0f) return;
            for (long long m = first_minute; m <= last_minute; ++m) {
                const float x = g.x(static_cast<double>(m));
                if (m % 30 == 0) {
                    if (halves || m % 60 == 0) list->AddLine({std::floor(x), y - 6.5f}, {std::floor(x), y + 6.5f}, tick_major_colour, 2.0f);
                } else if (m % 5 == 0) {
                    if (fives) list->AddLine({std::floor(x) + 0.5f, y - 3.5f}, {std::floor(x) + 0.5f, y + 3.5f}, tick_colour, 1.5f);
                } else if (dots) {
                    list->AddRectFilled({std::floor(x), y - 0.5f}, {std::floor(x) + 2.0f, y + 1.5f}, tick_colour);
                }
            }
        };
        for (std::size_t i = 0; i < view.stations.size(); ++i) {
            const Band& band = g.bands[i];
            if (band.opened) {
                const float half = view.track_step / 2;
                list->AddRectFilled({g.x0, band.top - half}, {g.x1, band.bottom + half}, diagram::mix(rgb(40, 48, 62), bg, 0.55f));
                for (const float y : band.tracks) list->AddLine({g.x0, y}, {g.x1, y}, track_colour);
            } else {
                list->AddLine({g.x0, band.top}, {g.x1, band.top}, axis_colour);
            }
        }
        for (long long m = first_minute; m <= last_minute; ++m)
            if (m % 60 == 0) {
                const float x = std::floor(g.x(static_cast<double>(m))) + 0.5f;
                list->AddLine({x, g.rows.Min.y}, {x, g.rows.Max.y}, hour_colour, 1.5f);
            }
        for (const Band& band : g.bands) {
            if (band.opened)
                for (const float y : band.tracks) ticks(y);
            else ticks(band.top);
        }
    }

    // ---- the possessions
    std::vector<GraphShape>& window_boxes = view.shapes;
    window_boxes.clear();
    for (std::size_t w = 0; w < view.windows.size(); ++w) {
        const auto& window = view.windows[w];
        const bool chosen = view.selected == "window:" + std::to_string(w);
        const float xa = g.x(window.begin);
        const float xb = g.x(window.end);
        if (xb < g.x0 || xa > g.x1) continue;
        const float half = view.track_step / 2;
        if (!window.station.empty()) {
            const int s = g.station(window.station);
            if (s < 0) continue;
            const Band& band = g.bands[static_cast<std::size_t>(s)];
            const auto& tracks = view.stations[static_cast<std::size_t>(s)].tracks;
            if (band.opened) {
                // A rectangle over each run of the works' tracks that lie side by side.
                std::vector<bool> closed(tracks.size(), window.tracks.empty());
                for (const auto& name : window.tracks)
                    for (std::size_t t = 0; t < tracks.size(); ++t)
                        if (tracks[t] == name) closed[t] = true;
                for (std::size_t t = 0; t < tracks.size();) {
                    if (!closed[t]) {
                        ++t;
                        continue;
                    }
                    std::size_t last = t;
                    while (last + 1 < tracks.size() && closed[last + 1]) ++last;
                    const float ya = band.tracks[t] - half + 2.0f;
                    const float yb = band.tracks[last] + half - 2.0f;
                    list->AddRectFilled({xa, ya}, {xb, yb}, window_fill);
                    for (std::size_t k = t; k <= last; ++k)
                        list->AddLine({xa, band.tracks[k]}, {xb, band.tracks[k]}, diagram::mix(track_colour, window_dash, 0.25f));
                    const float width = chosen ? 3.2f : 2.2f;
                    window_edge(list, {xa, ya}, {xb, ya}, width);
                    window_edge(list, {xa, yb}, {xb, yb}, width);
                    window_edge(list, {xa, ya}, {xa, yb}, width);
                    window_edge(list, {xb, ya}, {xb, yb}, width);
                    window_boxes.push_back({w, {{xa, ya}, {xb, ya}, {xb, yb}, {xa, yb}}});
                    t = last + 1;
                }
            } else {
                // Folded: a bar along its axis.
                const float y = band.top;
                const float width = chosen ? 6.5f : 5.0f;
                list->AddLine({xa, y}, {xb, y}, window_line, width);
                dashed(list, {{xa, y}, {xb, y}}, window_dash, width, 7.0f, 7.0f);
                list->AddLine({xa, y - 7.0f}, {xa, y + 7.0f}, window_dash, 2.0f);
                list->AddLine({xb, y - 7.0f}, {xb, y + 7.0f}, window_dash, 2.0f);
                window_boxes.push_back({w, {{xa, y - 7.0f}, {xb, y - 7.0f}, {xb, y + 7.0f}, {xa, y + 7.0f}}});
            }
        } else {
            // On a stretch: a dashed parallelogram over its time, «\» for the odd track, «/» for the even one.
            const int a = g.station(window.from);
            const int b = g.station(window.to);
            if (a < 0 || b < 0) continue;
            const Band& upper = g.bands[static_cast<std::size_t>(std::min(a, b))];
            const Band& lower = g.bands[static_cast<std::size_t>(std::max(a, b))];
            const float ya = upper.bottom + half + 6.0f;
            const float yb = lower.top - half - 6.0f;
            if (yb <= ya) continue;
            const float lean = 0.32f * (yb - ya) * (window.odd ? -1.0f : 1.0f);
            const std::vector<ImVec2> points{{xa + lean / 2, ya}, {xb + lean / 2, ya}, {xb - lean / 2, yb}, {xa - lean / 2, yb}, {xa + lean / 2, ya}};
            dashed(list, points, chosen ? IM_COL32_WHITE : window_line, chosen ? 3.0f : 2.2f, 8.0f, 5.0f);
            window_boxes.push_back({w, {points[0], points[1], points[2], points[3]}});
        }
    }

    // ---- the warnings: a blue line from the time each begins to the time it ends (a dispatcher among the
    // testers, 2026-12-25: «Это линия синего цвета. Начало и конец линии соответствует времени начала и
    // окончания действия предупреждения»), a pale band behind it where its kilometres are taller than the line
    view.limit_bands.clear();
    view.limit_plates.clear();
    for (std::size_t i = 0; i < view.limits.size(); ++i) {
        const auto& limit = view.limits[i];
        const bool chosen = view.selected == "limit:" + std::to_string(i);
        const float xa = g.x(limit.begin);
        const float xb = limit.end ? g.x(*limit.end) : g.x1 + 8.0f;
        if (xb < g.x0 || xa > g.x1) continue;
        const ImU32 col = graph_colour("limit");
        const auto band_at = [&](const float ya, const float yb) {
            const ImRect box{{xa, ya}, {std::max(xb, xa + 2.0f), yb}};
            const float y = std::floor((ya + yb) / 2) + 0.5f, half = 2.0f;
            if (yb - ya > 7.0f) list->AddRectFilled(box.Min, box.Max, (col & ~IM_COL32_A_MASK) | (static_cast<ImU32>(56) << IM_COL32_A_SHIFT));
            if (chosen) list->AddRectFilled({xa - 1.5f, y - half - 1.5f}, {box.Max.x + 1.5f, y + half + 1.5f}, IM_COL32_WHITE);
            list->AddRectFilled({xa, y - half}, {box.Max.x, y + half}, col);
            view.limit_bands.emplace_back(i, box);
        };
        if (limit.station.empty()) {
            const float a = g.y_km(limit.km_from), b = g.y_km(limit.km_to);
            // A few hundred metres are under a pixel on a long line: never thinner than can be seen.
            const float centre = (a + b) / 2, half = std::max(2.5f, std::abs(b - a) / 2);
            band_at(centre - half, centre + half);
            continue;
        }
        const int s = g.station(limit.station);
        if (s < 0) continue;
        const Band& band = g.bands[static_cast<std::size_t>(s)];
        const auto& tracks = view.stations[static_cast<std::size_t>(s)].tracks;
        if (!band.opened || tracks.empty()) {
            band_at(band.top - 3.5f, band.bottom + 3.5f);
            continue;
        }
        for (std::size_t t = 0; t < tracks.size() && t < band.tracks.size(); ++t)
            if (limit.tracks.empty() || std::find(limit.tracks.begin(), limit.tracks.end(), tracks[t]) != limit.tracks.end())
                band_at(band.tracks[t] - 3.5f, band.tracks[t] + 3.5f);
    }

    // ---- the threads
    std::vector<Lines> lines(view.trains.size());
    for (std::size_t i = 0; i < view.trains.size(); ++i) {
        const auto& train = view.trains[i];
        if (view.show_plan) lines[i].plan = polyline(g, train.plan);
        if (view.show_actual) lines[i].actual = polyline(g, train.actual);
        if (view.show_forecast) lines[i].forecast = polyline(g, train.forecast);
    }
    const bool over_graph = hovered && mouse.x >= clip_min.x && mouse.x <= clip_max.x && mouse.y >= clip_min.y && mouse.y <= clip_max.y;
    int under_mouse = -1; // the train whose thread is under the mouse
    if (over_graph) {
        float best = 6.0f;
        for (std::size_t i = 0; i < lines.size(); ++i) {
            // What the train has run and will run is taken before a plan beside it.
            const float d = std::min({distance_to(lines[i].actual, mouse), distance_to(lines[i].forecast, mouse), distance_to(lines[i].plan, mouse) + 1.5f});
            if (d < best) {
                best = d;
                under_mouse = static_cast<int>(i);
            }
        }
    }
    const auto thread_of_train = [&](const std::size_t i, const bool chosen, const bool pointed) {
        const auto& train = view.trains[i];
        const GraphKind& kind = graph_kind(train.number, train.kind);
        ImU32 col = graph_colour(kind.colour);
        if (chosen) col = diagram::mix(col, IM_COL32_WHITE, 0.3f);
        const float wide = kind.thick ? 1.7f : 1.0f;
        if (chosen || pointed) {
            const ImU32 halo = diagram::mix(halo_colour, bg, chosen ? 0.6f : 0.78f);
            solid(list, lines[i].actual, halo, 9.0f * wide);
            solid(list, lines[i].forecast, halo, 9.0f * wide);
            if (lines[i].actual.empty() && lines[i].forecast.empty()) solid(list, lines[i].plan, halo, 7.0f);
        }
        solid(list, lines[i].plan, diagram::mix(graph_colour("plan"), bg, 0.3f), 1.3f);
        if (kind.dashed) dashed(list, lines[i].actual, col, 3.2f * wide, 10.0f, 5.0f);
        else solid(list, lines[i].actual, col, 3.2f * wide);
        dashed(list, lines[i].forecast, col, 2.2f * wide, 6.0f, 5.0f);
    };
    int chosen_train = -1;
    for (std::size_t i = 0; i < view.trains.size(); ++i)
        if (view.selected == "train:" + view.trains[i].number) chosen_train = static_cast<int>(i);
    for (std::size_t i = 0; i < view.trains.size(); ++i)
        if (static_cast<int>(i) != chosen_train) thread_of_train(i, false, static_cast<int>(i) == under_mouse);
    if (chosen_train >= 0) thread_of_train(static_cast<std::size_t>(chosen_train), true, false);

    // ---- «сейчас»
    const bool now_seen = view.now && *view.now >= g.t0 && *view.now <= g.t1;
    const float now_x = now_seen ? std::floor(g.x(*view.now)) : 0.0f;
    if (now_seen) list->AddLine({now_x, g.rows.Min.y}, {now_x, g.rows.Max.y}, graph_colour("now"), 2.0f);

    // ---- the trains' numbers along their threads, each clear of the others
    struct NumberBox {
        ImRect box;
        std::size_t train = 0;
    };
    std::vector<NumberBox> number_boxes; // a click on a number chooses its train as one on its thread
    {
        std::vector<ImRect> taken;
        const auto keep = [&](const ImRect& box, const std::size_t i) {
            taken.push_back(box);
            number_boxes.push_back({box, i});
        };
        const auto place = [&](const std::size_t i) {
            const auto& train = view.trains[i];
            const bool chosen = static_cast<int>(i) == chosen_train;
            const GraphKind& kind = graph_kind(train.number, train.kind);
            ImU32 col = graph_colour(kind.colour);
            if (chosen) col = diagram::mix(col, IM_COL32_WHITE, 0.45f);
            const Face font{faces.bold.font, chosen ? 15.0f : 14.0f};
            const auto layer = [&](const std::string_view name) -> const std::vector<ImVec2>& {
                return name == "plan" ? lines[i].plan : name == "forecast" ? lines[i].forecast : lines[i].actual;
            };
            if (train.label) {
                const auto on = on_line(layer(train.label->layer), g.x(train.label->time));
                if (!on) return;
                keep(text_along(list, font, on->at, train.number, on->angle, col, bg, train.label->side, 3.0f, true), i);
                return;
            }
            // Found by itself: at the beginning of the thread and at its end, wherever they are (testers,
            // 2026-12-18: a ДСП's ГИД has the number at both ends), each moved inwards along it while another
            // number is in the way; one in the middle of a thread too short for two. The thread is what the
            // train has run and its forecast, else its plan.
            const std::vector<ImVec2>* order[] = {&lines[i].actual, &lines[i].forecast, &lines[i].plan};
            const bool run = !lines[i].actual.empty() || !lines[i].forecast.empty();
            float xa = FLT_MAX;
            float xb = -FLT_MAX;
            for (const auto* points : order)
                if (!points->empty() && (points != &lines[i].plan || !run)) {
                    xa = std::min(xa, points->front().x);
                    xb = std::max(xb, points->back().x);
                }
            xa = std::max(xa, g.x0 + 4.0f);
            xb = std::min(xb, g.x1 - 4.0f);
            if (xb - xa < 24.0f) return;
            int digits = 0;
            bool odd = true;
            for (const char c : train.number)
                if (c >= '0' && c <= '9') {
                    ++digits;
                    odd = (c - '0') % 2 == 1;
                }
            const int side = odd ? +1 : -1;
            // The number at `x` on the thread: where, its box and its side (its own, else the other: by a
            // station at the graph's edge); none when it would leave the graph or the thread's own stretch of x.
            struct Spot {
                OnLine on;
                ImRect box;
                int side = 1;
            };
            const auto at_x = [&](const float x) -> std::optional<Spot> {
                std::optional<OnLine> on;
                for (const auto* points : order) {
                    if (points->empty() || x < points->front().x || x > points->back().x) continue;
                    on = on_line(*points, x);
                    if (on) break;
                }
                if (!on) return std::nullopt;
                for (const int s : {side, -side}) {
                    const ImRect box = text_along(list, font, on->at, train.number, on->angle, col, bg, s, 3.0f, false);
                    if (box.Min.y < g.rows.Min.y + 2.0f || box.Max.y > g.rows.Max.y - 2.0f || box.Min.x < g.x0 || box.Max.x > g.x1) continue;
                    if (box.Min.x < xa - 6.0f || box.Max.x > xb + 6.0f) continue;
                    return Spot{*on, box, s};
                }
                return std::nullopt;
            };
            // Clear of the other numbers by a gap: side by side they read as one («302 6303», testers 2026-12-18).
            const auto clear = [&](ImRect box) {
                box.Expand(10.0f);
                for (const auto& other : taken)
                    if (box.Overlaps(other)) return false;
                return true;
            };
            // Tries the places in turn: the first clear one, else the first that fits at all.
            const auto put = [&](const auto& places) {
                std::optional<Spot> fallback;
                for (const float x : places) {
                    const auto found = at_x(x);
                    if (!found) continue;
                    if (!fallback) fallback = found;
                    if (!clear(found->box)) continue;
                    keep(text_along(list, font, found->on.at, train.number, found->on.angle, col, bg, found->side, 3.0f, true), i);
                    return;
                }
                if (fallback) keep(text_along(list, font, fallback->on.at, train.number, fallback->on.angle, col, bg, fallback->side, 3.0f, true), i);
            };
            const float span = xb - xa;
            if (span < 80.0f) {
                std::vector<float> middle;
                for (const float part : {0.5f, 0.35f, 0.65f, 0.2f, 0.8f}) middle.push_back(xa + span * part);
                put(middle);
                return;
            }
            static constexpr float inwards[] = {6.0f, 14.0f, 24.0f, 36.0f, 50.0f, 66.0f, 84.0f, 104.0f, 128.0f, 156.0f};
            std::vector<float> from_start;
            std::vector<float> from_end;
            for (const float d : inwards)
                if (d < span * 0.45f) {
                    from_start.push_back(xa + d);
                    from_end.push_back(xb - d);
                }
            put(from_start);
            put(from_end);
        };
        if (chosen_train >= 0) place(static_cast<std::size_t>(chosen_train));
        for (std::size_t i = 0; i < view.trains.size(); ++i)
            if (view.trains[i].label && static_cast<int>(i) != chosen_train) place(i);
        for (std::size_t i = 0; i < view.trains.size(); ++i)
            if (!view.trains[i].label && static_cast<int>(i) != chosen_train) place(i);
    }

    // ---- threads dragged or proposed
    for (const auto& ghost : view.ghosts) {
        const auto points = polyline(g, ghost.thread);
        if (points.empty()) continue;
        const ImU32 col = ghost_colour(ghost.tone);
        solid(list, points, diagram::mix(col, bg, 0.86f), ghost.width + 5.0f);
        dashed(list, points, col, ghost.width, 7.0f, 4.0f);
    }
    for (const auto& ghost : view.ghosts) {
        if (ghost.number.empty() || !ghost.label) continue;
        const auto on = on_line(polyline(g, ghost.thread), g.x(ghost.label->time));
        if (!on) continue;
        ImU32 col = graph_colour(graph_kind(ghost.number).colour);
        if (ghost.selected) col = diagram::mix(col, IM_COL32_WHITE, 0.45f);
        text_along(list, {faces.bold.font, ghost.selected ? 15.0f : 14.0f}, on->at, ghost.number, on->angle, col, bg, ghost.label->side, 3.0f, true);
    }

    // ---- what an edit draws over the graph
    for (const auto& note : view.notes) {
        const ImVec2 a = g.at(note.from) + ImVec2{note.dx, note.dy};
        if (note.kind == "arrow") {
            const ImU32 col = note.tone == Tone::normal ? diagram::colour("callout") : tone_colour(note.tone);
            const ImVec2 b = g.at(note.to) + ImVec2{note.dx, note.dy};
            const float len = length(b - a);
            if (len < 4.0f) continue;
            const ImVec2 u = (b - a) * (1.0f / len);
            const ImVec2 side{-u.y, u.x};
            const ImVec2 tip = b - u * 1.5f;
            const ImVec2 back = tip - u * 8.0f;
            list->AddLine(a, back + u * 2.0f, col, 2.0f);
            list->AddTriangleFilled(tip, back + side * 4.5f, back - side * 4.5f, col);
        } else if (note.kind == "handle") {
            const ImU32 col = ghost_colour(note.tone);
            list->AddCircleFilled(a, 7.0f, bg, 20);
            list->AddCircle(a, 7.0f, col, 20, 2.2f);
            list->AddCircleFilled(a, 2.6f, col, 12);
        } else if (note.kind == "cursor") {
            const ImVec2 points[] = {a, a + ImVec2{0.0f, 17.0f}, a + ImVec2{4.2f, 13.2f}, a + ImVec2{7.2f, 19.6f},
                                     a + ImVec2{10.0f, 18.4f}, a + ImVec2{7.1f, 12.1f}, a + ImVec2{12.3f, 12.1f}};
            list->AddConcavePolyFilled(points, 7, rgb(250, 250, 250));
            list->AddPolyline(points, 7, rgb(10, 10, 10), ImDrawFlags_Closed, 1.2f);
        } else if (note.kind == "tag") {
            const ImU32 col = ghost_colour(note.tone);
            const float w = faces.small_bold.font->CalcTextSizeA(faces.small_bold.size, FLT_MAX, 0.0f, note.text.c_str()).x + 10.0f;
            const ImVec2 p{std::floor(a.x), std::floor(a.y - 9.0f)};
            list->AddRectFilled(p, {p.x + w, p.y + 18.0f}, bg, 3.0f);
            list->AddRect(p, {p.x + w, p.y + 18.0f}, col, 3.0f);
            list->AddText(faces.small_bold.font, faces.small_bold.size, {p.x + 5.0f, std::floor(p.y + (18.0f - faces.small_bold.size) / 2)}, col, note.text.c_str());
        }
    }

    // ---- the marks: the dispatchers' words, a train held before an entry signal, a running time over its norm
    struct SignBox {
        ImRect box;
        std::size_t index = 0;
    };
    std::vector<SignBox> sign_boxes;
    {
        const Face& face = faces.small_bold;
        const auto width_of = [&](const std::string& s) { return face.font->CalcTextSizeA(face.size, FLT_MAX, 0.0f, s.c_str()).x; };
        // A box inside the graph (one that would run out at the right is turned to the left of its
        // point, one that would run out at the top is put under it) and clear of those placed before
        // it: moved by its height until it is.
        const auto clear_of = [&](ImRect box, const ImVec2 point) {
            if (box.Max.x > clip_max.x - 2.0f && point.x - box.GetWidth() - 9.0f > clip_min.x) box.TranslateX(point.x - 9.0f - box.Max.x);
            const bool under = box.Min.y < clip_min.y + 2.0f;
            if (under) box.TranslateY(point.y + 7.0f - box.Min.y);
            for (int tries = 0; tries < 6; ++tries) {
                bool hit = false;
                for (const auto& other : sign_boxes) hit = hit || other.box.Overlaps(box);
                if (!hit) break;
                box.TranslateY((under ? 1.0f : -1.0f) * (box.GetHeight() + 2.0f));
            }
            return box;
        };
        const auto boxed = [&](const ImRect& box, const std::string& s, const ImU32 col, const float rounding, const bool chosen) {
            list->AddRectFilled(box.Min, box.Max, diagram::mix(col, bg, 0.84f), rounding);
            list->AddRect(box.Min, box.Max, chosen ? IM_COL32_WHITE : col, rounding, 0, chosen ? 2.0f : 1.0f);
            list->AddText(face.font, face.size, {box.Min.x + 5.0f, std::floor(box.Min.y + (box.GetHeight() - face.size) / 2)}, diagram::mix(col, IM_COL32_WHITE, 0.6f), s.c_str());
        };
        // The warnings' plates: each over the beginning of its band, or over the window's edge when it began before.
        for (std::size_t i = 0; i < view.limits.size(); ++i) {
            const auto band = std::find_if(view.limit_bands.begin(), view.limit_bands.end(), [&](const auto& b) { return b.first == i; });
            if (band == view.limit_bands.end() || view.limits[i].text.empty()) continue;
            const ImRect& on = band->second;
            const float w = width_of(view.limits[i].text) + 10.0f;
            const ImVec2 a{std::max(on.Min.x, clip_min.x), on.Min.y};
            const ImVec2 p{std::floor(a.x + 3.0f), std::floor(a.y - 20.0f)};
            const ImRect box = clear_of({p, {p.x + w, p.y + 18.0f}}, {a.x, on.Max.y});
            boxed(box, view.limits[i].text, graph_colour("limit"), 3.0f, view.selected == "limit:" + std::to_string(i));
            view.limit_plates.emplace_back(i, box);
            sign_boxes.push_back({box, view.signs.size() + i});
        }
        for (std::size_t i = 0; i < view.signs.size(); ++i) {
            const auto& sign = view.signs[i];
            const ImVec2 a = g.at(sign.at);
            const bool chosen = view.selected == "mark:" + sign.id;
            if (sign.kind == "held") {
                const ImU32 col = graph_colour("alarm");
                const double end = sign.until ? *sign.until : view.now ? std::max(*view.now, sign.at.time) : sign.at.time;
                const float xb = std::max(a.x + 4.0f, g.x(end));
                if (xb < clip_min.x || a.x > clip_max.x) continue;
                const float y = a.y - 6.0f;
                list->AddLine({a.x, y}, {xb, y}, col, 3.0f);
                list->AddLine({a.x, y - 4.0f}, {a.x, a.y}, col, 2.0f);
                list->AddLine({xb, y - 4.0f}, {xb, a.y}, col, 2.0f);
                const ImVec2 p{std::floor(a.x), std::floor(y - 23.0f)};
                const ImRect box = clear_of({p, {p.x + width_of(sign.text) + 10.0f, p.y + 18.0f}}, a);
                boxed(box, sign.text, col, 3.0f, chosen);
                sign_boxes.push_back({box, i});
                sign_boxes.push_back({ImRect{{a.x - 2.0f, y - 5.0f}, {xb + 2.0f, a.y + 1.0f}}, i});
            } else if (sign.kind == "hand") {
                if (a.x < clip_min.x - 6.0f || a.x > clip_max.x + 6.0f) continue;
                list->AddCircleFilled(a, 5.5f, bg, 16);
                list->AddCircle(a, 5.5f, chosen ? IM_COL32_WHITE : diagram::colour("callout"), 16, 2.2f);
                sign_boxes.push_back({ImRect{{a.x - 8.0f, a.y - 8.0f}, {a.x + 8.0f, a.y + 8.0f}}, i});
            } else if (sign.kind == "overtime") {
                if (a.x < clip_min.x - 4.0f || a.x > clip_max.x + 4.0f) continue;
                const ImU32 col = tone_colour(Tone::warn);
                list->AddCircleFilled(a, 3.5f, col, 12);
                const ImVec2 p{std::floor(a.x + 6.0f), std::floor(a.y + 5.0f)};
                const ImRect box = clear_of({p, {p.x + width_of(sign.text) + 10.0f, p.y + 18.0f}}, a);
                boxed(box, sign.text, col, 9.0f, chosen);
                sign_boxes.push_back({box, i});
            } else {
                if (a.x < clip_min.x - 4.0f || a.x > clip_max.x + 4.0f) continue;
                const ImU32 col = diagram::colour("callout");
                const std::string shown = fitted(face, sign.text, 260.0f);
                const ImVec2 p{std::floor(a.x + 9.0f), std::floor(a.y - 31.0f)};
                const ImRect box = clear_of({p, {p.x + width_of(shown) + 10.0f, p.y + 18.0f}}, a);
                list->AddLine(a, {a.x < box.Min.x ? box.Min.x + 2.0f : box.Max.x - 2.0f, a.y < box.Min.y ? box.Min.y : box.Max.y}, col, 1.4f);
                list->AddCircleFilled(a, 3.5f, col, 12);
                boxed(box, shown, col, 3.0f, chosen);
                sign_boxes.push_back({box, i});
                sign_boxes.push_back({ImRect{{a.x - 5.0f, a.y - 5.0f}, {a.x + 5.0f, a.y + 5.0f}}, i});
            }
        }
    }

    // ---- the forecast's alarms
    std::vector<ImVec2> alarm_at(view.alarms.size());
    for (std::size_t i = 0; i < view.alarms.size(); ++i) {
        const auto& alarm = view.alarms[i];
        const ImVec2 c = g.at(alarm.at);
        alarm_at[i] = c;
        const ImU32 col = graph_colour("alarm");
        if (!alarm.card.empty())
            if (const auto card = context.rects.find(alarm.card); card != context.rects.end())
                list->AddLine({c.x + 14.0f, c.y - 6.0f}, {card->second.Min.x, card->second.Min.y + 40.0f}, col, 1.4f);
        if (!alarm.text.empty()) {
            const float w = ImGui::CalcTextSize(alarm.text.c_str()).x + 12.0f;
            const ImVec2 t{std::floor(c.x + alarm.text_dx), std::floor(c.y + alarm.text_dy)};
            const float len = length(t - c);
            if (len > 14.0f) list->AddLine(c + (t - c) * (11.0f / len), t, col, 1.6f);
            list->AddRectFilled({t.x, t.y - 10.0f}, {t.x + w, t.y + 10.0f}, diagram::mix(col, bg, 0.8f), 3.0f);
            list->AddRect({t.x, t.y - 10.0f}, {t.x + w, t.y + 10.0f}, col, 3.0f);
            list->AddText({t.x + 6.0f, std::floor(t.y - ImGui::GetTextLineHeight() / 2)}, diagram::mix(col, IM_COL32_WHITE, 0.55f), alarm.text.c_str());
        }
        if (alarm.pulse) {
            // The one being decided: a ring that breathes (still in a still picture).
            const float r = context.still ? 17.0f : 15.0f + 4.0f * static_cast<float>(0.5 + 0.5 * std::sin(context.time * 4.0));
            std::vector<ImVec2> ring;
            for (int k = 0; k <= 36; ++k) {
                const float t = static_cast<float>(k) / 18.0f * std::numbers::pi_v<float>;
                ring.push_back({c.x + r * std::cos(t), c.y + r * std::sin(t)});
            }
            dashed(list, ring, col, 1.6f, 4.0f, 3.0f);
        }
        const bool chosen = view.selected == "alarm:" + std::to_string(i);
        list->AddCircleFilled(c, 11.0f, diagram::mix(col, bg, 0.75f), 24);
        list->AddCircle(c, 11.0f, chosen ? IM_COL32_WHITE : col, 24, 2.4f);
        text_centred(list, faces.bold, c, IM_COL32_WHITE, "!");
    }
    list->PopClipRect();

    // ---- «сейчас» on the ruler, over the numbers
    if (now_seen) {
        const ImU32 col = graph_colour("now");
        const std::string label = trf("now %s", graph_time_text(*view.now).c_str());
        const float w = faces.bold.font->CalcTextSizeA(faces.bold.size, FLT_MAX, 0.0f, label.c_str()).x + 12.0f;
        list->AddLine({now_x, rect.Min.y + ruler_axis - 2.0f}, {now_x, g.rows.Min.y}, col, 2.0f);
        const ImVec2 a{std::floor(now_x - w / 2), rect.Min.y + 3.0f};
        list->AddRectFilled(a, {a.x + w, a.y + 21.0f}, diagram::mix(col, bg, 0.25f), 3.0f);
        text_centred(list, faces.bold, {a.x + w / 2, a.y + 10.5f}, IM_COL32_WHITE, label.c_str());
    }

    // ---- what the mouse points at and chooses
    int name_under = -1;
    if (hovered && mouse.x < g.x0 && mouse.y >= g.rows.Min.y && mouse.y <= g.rows.Max.y)
        for (const auto& row : name_rows)
            if (std::abs(mouse.y - row.y) <= 10.0f && !view.stations[row.station].tracks.empty()) name_under = static_cast<int>(row.station);
    int alarm_under = -1;
    int window_under = -1;
    int sign_under = -1;
    int limit_under = -1;
    if (over_graph)
        for (const auto& sign : sign_boxes)
            if (sign.box.Contains(mouse)) {
                const bool limit = sign.index >= view.signs.size();
                sign_under = limit ? -1 : static_cast<int>(sign.index);
                limit_under = limit ? static_cast<int>(sign.index - view.signs.size()) : -1;
            }
    if (over_graph) {
        for (std::size_t i = 0; i < alarm_at.size(); ++i)
            if (length(mouse - alarm_at[i]) <= 12.0f) alarm_under = static_cast<int>(i);
        for (const auto& box : window_boxes)
            if (inside(box.quad, mouse)) window_under = static_cast<int>(box.index);
    }
    // A train: its thread under the mouse, else its number.
    int train_under = under_mouse;
    if (train_under < 0 && over_graph)
        for (const auto& number : number_boxes)
            if (number.box.Contains(mouse)) train_under = static_cast<int>(number.train);
    if (name_under >= 0 || alarm_under >= 0 || train_under >= 0 || sign_under >= 0 || limit_under >= 0 || (window_under >= 0 && !view.edit)) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    const bool picking = view.edit && over_graph && name_under < 0 && alarm_under < 0 && sign_under < 0 && limit_under < 0;
    if (sign_under >= 0) {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0f);
        ImGui::TextUnformatted(view.signs[static_cast<std::size_t>(sign_under)].card.c_str());
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    } else if (picking) {
        // «Правка мышью»: where a click would put a mark, in words beside the pointer.
        GraphPick pick;
        pick.at = g.point_at(mouse);
        std::string words = graph_place_text(view, pick.at);
        if (train_under >= 0) words += " · " + trf("train %s", view.trains[static_cast<std::size_t>(train_under)].number.c_str());
        const float w = faces.small_bold.font->CalcTextSizeA(faces.small_bold.size, FLT_MAX, 0.0f, words.c_str()).x + 10.0f;
        ImVec2 p{std::floor(mouse.x + 14.0f), std::floor(mouse.y + 16.0f)};
        if (p.x + w > clip_max.x) p.x = std::floor(mouse.x - 8.0f - w);
        if (p.y + 18.0f > clip_max.y) p.y = std::floor(mouse.y - 24.0f);
        const ImU32 col = diagram::colour("callout");
        list->AddLine({mouse.x - 7.0f, mouse.y}, {mouse.x + 7.0f, mouse.y}, col, 1.2f);
        list->AddLine({mouse.x, mouse.y - 7.0f}, {mouse.x, mouse.y + 7.0f}, col, 1.2f);
        list->AddRectFilled(p, {p.x + w, p.y + 18.0f}, bg, 3.0f);
        list->AddRect(p, {p.x + w, p.y + 18.0f}, col, 3.0f);
        list->AddText(faces.small_bold.font, faces.small_bold.size, {p.x + 5.0f, std::floor(p.y + (18.0f - faces.small_bold.size) / 2)}, col, words.c_str());
    } else if (train_under >= 0 && alarm_under < 0) {
        // Its card opens by a click, in a window of the console's (testers 2026-12-22: none under the
        // pointer); the hand is set above.
    } else if (!view.hover.empty()) {
        // A script's pointer: the card of that train beside the end of its thread.
        for (std::size_t i = 0; i < view.trains.size(); ++i) {
            if (view.trains[i].number != view.hover || lines[i].actual.empty()) continue;
            const ImVec2 at = lines[i].actual.back();
            train_card_tip(view.trains[i], faces, &at);
        }
    }
    if (pressed) {
        if (name_under >= 0) {
            auto& station = view.stations[static_cast<std::size_t>(name_under)];
            station.opened = !station.opened;
            context.actions.push_back((station.opened ? "graph.open:" : "graph.fold:") + station.name);
        } else if (sign_under >= 0) {
            const auto& id = view.signs[static_cast<std::size_t>(sign_under)].id;
            view.selected = "mark:" + id;
            context.actions.push_back("graph.mark:" + id);
        } else if (limit_under >= 0) {
            view.selected = "limit:" + std::to_string(limit_under);
            context.actions.push_back("graph.select:" + view.selected);
        } else if (alarm_under >= 0) {
            view.selected = "alarm:" + std::to_string(alarm_under);
            context.actions.push_back("graph.select:" + view.selected);
        } else if (picking) {
            GraphPick pick;
            pick.at = g.point_at(mouse);
            if (train_under >= 0) pick.number = view.trains[static_cast<std::size_t>(train_under)].number;
            view.pick = std::move(pick);
            context.actions.push_back("graph.mark.at");
        } else if (train_under >= 0) {
            view.selected = "train:" + view.trains[static_cast<std::size_t>(train_under)].number;
            context.actions.push_back("graph.select:" + view.selected);
        } else if (window_under >= 0) {
            view.selected = "window:" + std::to_string(window_under);
            context.actions.push_back("graph.select:" + view.selected);
        }
    }

    // ---- the bars: the time under the graph (where in the day), the stations at its right (where on the line)
    {
        const double span = view.end - view.begin;
        ImS64 at = static_cast<ImS64>(std::llround((view.begin - view.day_begin) * 60.0));
        const ImS64 before = at;
        const ImRect box{{g.x0, rect.Max.y - bar - 1.0f}, {g.x1, rect.Max.y - 1.0f}};
        ImGui::ScrollbarEx(box, ImGui::GetID("##time"), ImGuiAxis_X, &at, static_cast<ImS64>(std::llround(span * 60.0)),
                           static_cast<ImS64>(std::llround((view.day_end - view.day_begin) * 60.0)), ImDrawFlags_RoundCornersAll);
        if (at != before) set_time(view, view.day_begin + static_cast<double>(at) / 60.0, span);
    }
    if (g.content_height > g.view_height + 1.0f) {
        ImS64 at = static_cast<ImS64>(g.offset);
        const ImS64 before = at;
        const ImRect box{{rect.Max.x - bar - 1.0f, g.rows.Min.y}, {rect.Max.x - 1.0f, g.rows.Max.y}};
        ImGui::ScrollbarEx(box, ImGui::GetID("##stations"), ImGuiAxis_Y, &at, static_cast<ImS64>(g.view_height), static_cast<ImS64>(g.content_height),
                           ImDrawFlags_RoundCornersAll);
        if (at != before) view.scroll = std::clamp(static_cast<double>(at) / static_cast<double>(g.content_height - g.view_height), 0.0, 1.0);
    }
    ImGui::PopID();
    ImGui::SetCursorScreenPos(origin);
    ImGui::Dummy(size);
}

// ---------------------------------------------------------------- the tools' row

void draw_graph_tools(GraphView& view, Context& context) {
    std::vector<Item> items;
    const auto toggle = [&](const char* name, const bool on) {
        Item it;
        it.kind = "toggle";
        it.text = name;
        it.on = on;
        items.push_back(std::move(it));
    };
    toggle(tr("Plan"), view.show_plan);
    toggle(tr("Actual"), view.show_actual);
    toggle(tr("Forecast"), view.show_forecast);
    toggle(tr("Edit by mouse"), view.edit);

    // The time shown: its length is chosen here, the bar under the graph and Shift+wheel move it.
    static constexpr double spans[] = {30.0, 60.0, 120.0, 240.0, 480.0, 720.0, 1440.0};
    Item window;
    window.kind = "combo";
    window.text = trf("Window: %s–%s", graph_time_text(view.begin).c_str(), graph_time_text(view.end).c_str());
    window.options = {tr("30 minutes"), tr("1 hour"), tr("2 hours"), tr("4 hours"), tr("8 hours"), tr("12 hours"), tr("The whole day")};
    window.width = ImGui::CalcTextSize(window.text.c_str()).x + 44.0f;
    const std::string window_shown = window.text;
    items.push_back(std::move(window));

    Item height;
    height.kind = "combo";
    const std::string fit = tr("Height: all stations in the window");
    height.options.push_back(fit);
    for (std::size_t i = 1; i < std::size(height_levels); ++i) height.options.push_back(trf("Height: ×%s, scrolling", scale_text(height_levels[i]).c_str()));
    height.text = view.height_scale <= 1.001 ? fit : trf("Height: ×%s, scrolling", scale_text(view.height_scale).c_str());
    height.width = ImGui::CalcTextSize(height.text.c_str()).x + 44.0f;
    const std::string height_shown = height.text;
    items.push_back(std::move(height));

    Item now;
    now.kind = "button";
    now.text = tr("To «now»");
    now.action = "graph.now";
    now.disabled = !view.now;
    items.push_back(std::move(now));

    for (const auto& [text, action] : view.buttons) {
        Item it;
        it.kind = "button";
        it.text = text;
        it.action = action;
        items.push_back(std::move(it));
    }

    if (!view.hint.empty()) {
        Item right;
        right.kind = "right";
        items.push_back(std::move(right));
        Item mark;
        mark.kind = "chip";
        mark.text = view.hint;
        mark.tone = view.hint_tone;
        items.push_back(std::move(mark));
    }

    const std::size_t asked = context.actions.size();
    ImGui::PushID("graph_tools");
    draw_items(items, context);
    ImGui::PopID();

    view.show_plan = items[0].on;
    view.show_actual = items[1].on;
    view.show_forecast = items[2].on;
    if (items[3].on != view.edit) {
        view.edit = items[3].on;
        context.actions.push_back(view.edit ? "graph.edit:on" : "graph.edit:off");
    }
    if (items[4].text != window_shown)
        for (std::size_t i = 0; i < items[4].options.size() && i < std::size(spans); ++i)
            if (items[4].options[i] == items[4].text) {
                // «Сейчас» stays where it is on the screen when it is seen, else the middle does.
                const double old = view.end - view.begin;
                const double anchor = view.now && *view.now >= view.begin && *view.now <= view.end ? *view.now : view.begin + old / 2;
                const double part = (anchor - view.begin) / old;
                set_time(view, anchor - part * spans[i], spans[i]);
            }
    if (items[5].text != height_shown)
        for (std::size_t i = 0; i < items[5].options.size() && i < std::size(height_levels); ++i)
            if (items[5].options[i] == items[5].text) {
                view.height_scale = height_levels[i];
                if (i == 0) view.scroll = 0.0;
            }
    for (std::size_t i = asked; i < context.actions.size(); ++i)
        if (context.actions[i] == "graph.now" && view.now) {
            const double span = view.end - view.begin;
            set_time(view, *view.now - span * 0.35, span);
        }
}

// ---------------------------------------------------------------- the legend

namespace {

constexpr float legend_row = 22.0f;
constexpr float legend_symbol = 36.0f;

std::vector<LegendItem> legend_items(const GraphView& view) {
    std::vector<LegendItem> items{
        {"thin", {"plan"}, tr("plan (colourless)")},
        {"thick", {"lblue"}, tr("actual: the colour by the kind")},
        {"dashed", {"lblue"}, tr("forecast, dashed")},
        {"sel", {}, tr("the chosen train")},
        {"now", {"now"}, tr("now")},
        {"alarm", {"alarm"}, tr("a forecast alarm")},
        {"kind", {"6812"}, tr("passenger, suburban")},
        {"kind", {"2406"}, tr("through freight trains")},
        {"kind", {"3402"}, tr("pick-up trains")},
        {"kind", {"4401"}, tr("locomotives")},
        {"kind", {"3001"}, tr("district trains")},
        {"kind", {"9501"}, tr("heavy trains")},
    };
    if (!view.legend_marks.empty()) {
        items.insert(items.end(), view.legend_marks.begin(), view.legend_marks.end());
    } else {
        items.push_back({"pos_odd", {}, tr("possession: track I")});
        items.push_back({"pos_even", {}, tr("possession: track II")});
        items.push_back({"pos_box", {}, tr("possession: a station's tracks")});
        items.push_back({"pos_st", {}, tr("possession: a folded station")});
        items.push_back({"limit", {}, tr("a warning: the track and the speed")});
        items.push_back({"ticks", {}, tr("half an hour, 5 min, a minute")});
        items.push_back({"number", {}, tr("the number along the thread")});
        items.push_back({"mark_text", {}, tr("a dispatcher's mark")});
        items.push_back({"mark_held", {}, tr("held before a closed entry signal")});
        items.push_back({"mark_over", {}, tr("running time over the norm")});
        items.push_back({"mark_hand", {}, tr("a mark by hand")});
    }
    return items;
}

int legend_columns(const std::vector<LegendItem>& items, const float width) {
    float widest = 0.0f;
    for (const auto& item : items) widest = std::max(widest, ImGui::CalcTextSize(item.text.c_str()).x);
    return std::clamp(static_cast<int>(width / (legend_symbol + 8.0f + widest + 14.0f)), 1, 6);
}

void legend_symbol_at(ImDrawList* list, const LegendItem& item, const float x, const float y, const Faces& faces, const ImU32 bg) {
    const float cy = y + 11.0f;
    const float x1 = x + legend_symbol;
    const std::string first = item.colours.empty() ? std::string() : item.colours.front();
    const ImU32 col = first.empty() ? graph_colour("plan") : graph_colour(first);
    const std::string& k = item.symbol;
    if (k == "thin") {
        list->AddLine({x, cy}, {x1, cy}, col, 1.3f);
    } else if (k == "thick") {
        list->AddLine({x, cy}, {x1, cy}, col, 3.2f);
    } else if (k == "dashed") {
        dashed(list, {{x, cy}, {x1, cy}}, col, 2.2f, 6.0f, 5.0f);
    } else if (k == "sel") {
        list->AddLine({x, cy}, {x1, cy}, diagram::mix(halo_colour, bg, 0.6f), 9.0f);
        list->AddLine({x, cy}, {x1, cy}, diagram::mix(graph_colour("lblue"), IM_COL32_WHITE, 0.3f), 3.2f);
    } else if (k == "now") {
        list->AddLine({x + 18.0f, y}, {x + 18.0f, y + 22.0f}, col, 2.0f);
    } else if (k == "alarm") {
        list->AddCircle({x + 18.0f, cy}, 8.0f, col, 20, 2.2f);
        text_centred(list, faces.small_bold, {x + 18.0f, cy}, col, "!");
    } else if (k == "kind") { // a kind's line, by a number of that kind
        const GraphKind& kind = graph_kind(first);
        const float wide = kind.thick ? 1.7f : 1.0f;
        if (kind.dashed) dashed(list, {{x, cy}, {x1, cy}}, graph_colour(kind.colour), 3.2f * wide, 10.0f, 5.0f);
        else list->AddLine({x, cy}, {x1, cy}, graph_colour(kind.colour), 3.2f * wide);
    } else if (k == "pos_odd" || k == "pos_even") {
        const float lean = k == "pos_odd" ? -6.0f : 6.0f;
        dashed(list, {{x + 6 + lean, y + 3}, {x + 32 + lean, y + 3}, {x + 32 - lean, y + 19}, {x + 6 - lean, y + 19}, {x + 6 + lean, y + 3}}, window_line, 1.8f, 5.0f, 3.0f);
    } else if (k == "pos_box") {
        list->AddRectFilled({x + 3, y + 3}, {x + 33, y + 19}, window_fill);
        list->AddLine({x + 3, cy}, {x + 33, cy}, diagram::mix(track_colour, window_dash, 0.25f));
        list->AddRect({x + 3, y + 3}, {x + 33, y + 19}, window_line, 0.0f, 0, 2.0f);
        dashed(list, {{x + 3, y + 3}, {x + 33, y + 3}, {x + 33, y + 19}, {x + 3, y + 19}, {x + 3, y + 3}}, window_dash, 2.0f, 5.0f, 5.0f);
    } else if (k == "pos_st") {
        list->AddLine({x + 2, cy}, {x + 34, cy}, window_line, 5.0f);
        dashed(list, {{x + 2, cy}, {x + 34, cy}}, window_dash, 5.0f, 7.0f, 7.0f);
        list->AddLine({x + 1, cy - 7}, {x + 1, cy + 7}, window_dash, 2.0f);
        list->AddLine({x + 34, cy - 7}, {x + 34, cy + 7}, window_dash, 2.0f);
    } else if (k == "limit") {
        const ImU32 blue = graph_colour("limit");
        list->AddRectFilled({x + 2, y + 16}, {x1 - 1, y + 20}, blue);
        list->AddRectFilled({x + 2, y + 1}, {x + 26, y + 13}, diagram::mix(blue, bg, 0.84f), 3.0f);
        list->AddRect({x + 2, y + 1}, {x + 26, y + 13}, blue, 3.0f);
        text_centred(list, faces.small_bold, {x + 14.0f, y + 7.0f}, diagram::mix(blue, IM_COL32_WHITE, 0.6f), "40");
    } else if (k == "ticks") {
        list->AddLine({x, cy}, {x1, cy}, axis_colour);
        for (int i = 0; i <= 10; ++i) {
            const float tx = std::floor(x + 1.0f + static_cast<float>(i) * 3.4f);
            if (i == 0 || i == 10) list->AddLine({tx, cy - 6.5f}, {tx, cy + 6.5f}, tick_major_colour, 2.0f);
            else if (i == 5) list->AddLine({tx + 0.5f, cy - 3.5f}, {tx + 0.5f, cy + 3.5f}, tick_colour, 1.5f);
            else list->AddRectFilled({tx, cy - 0.5f}, {tx + 2.0f, cy + 1.5f}, tick_colour);
        }
    } else if (k == "number") {
        const ImU32 blue = graph_colour("lblue");
        list->AddLine({x, y + 19}, {x1, y + 5}, blue, 2.2f);
        text_along(list, faces.small_bold, {x + 20, y + 11}, "24", std::atan2(-14.0f, 36.0f), blue, bg, +1, 1.0f, true);
    } else if (k == "ghost") {
        const ImU32 ghost = first.empty() ? graph_colour("ghost") : col;
        list->AddLine({x, cy}, {x1, cy}, diagram::mix(ghost, bg, 0.86f), 7.6f);
        dashed(list, {{x, cy}, {x1, cy}}, ghost, 2.6f, 7.0f, 4.0f);
    } else if (k == "mark_text") {
        const ImU32 violet = diagram::colour("callout");
        list->AddCircleFilled({x + 5, y + 17}, 3.0f, violet, 12);
        list->AddLine({x + 5, y + 17}, {x + 12, y + 12}, violet, 1.4f);
        list->AddRectFilled({x + 11, y + 3}, {x1 - 1, y + 14}, diagram::mix(violet, bg, 0.84f), 3.0f);
        list->AddRect({x + 11, y + 3}, {x1 - 1, y + 14}, violet, 3.0f);
    } else if (k == "mark_held") {
        const ImU32 red = graph_colour("alarm");
        list->AddLine({x + 2, cy + 5}, {x1 - 2, cy + 5}, graph_colour("lblue"), 2.6f);
        list->AddLine({x + 8, cy - 1}, {x1 - 8, cy - 1}, red, 3.0f);
        list->AddLine({x + 8, cy - 5}, {x + 8, cy + 5}, red, 2.0f);
        list->AddLine({x1 - 8, cy - 5}, {x1 - 8, cy + 5}, red, 2.0f);
    } else if (k == "mark_hand") {
        list->AddLine({x + 2, y + 17}, {x1 - 2, y + 5}, graph_colour("lblue"), 2.6f);
        list->AddCircleFilled({x + 18, cy}, 5.5f, bg, 16);
        list->AddCircle({x + 18, cy}, 5.5f, diagram::colour("callout"), 16, 2.2f);
    } else if (k == "mark_over") {
        const ImU32 amber = tone_colour(Tone::warn);
        list->AddRectFilled({x + 4, y + 3}, {x1 - 4, y + 19}, diagram::mix(amber, bg, 0.84f), 8.0f);
        list->AddRect({x + 4, y + 3}, {x1 - 4, y + 19}, amber, 8.0f);
        text_centred(list, faces.small_bold, {x + 18.0f, cy}, diagram::mix(amber, IM_COL32_WHITE, 0.6f), "+3");
    } else if (k == "chip") {
        list->AddRectFilled({x + 2, y + 4}, {x1 - 2, y + 18}, diagram::mix(col, bg, 0.78f), 7.0f);
        list->AddRect({x + 2, y + 4}, {x1 - 2, y + 18}, col, 7.0f);
    } else {
        any_icon(list, k, {x + 18.0f, cy}, 15.0f, col, bg);
    }
}

} // namespace

float graph_legend_height(const GraphView& view, const float width) {
    const auto items = legend_items(view);
    const int columns = legend_columns(items, width);
    return static_cast<float>((static_cast<int>(items.size()) + columns - 1) / columns) * legend_row;
}

void draw_graph_legend(const GraphView& view, Context& context) {
    const auto items = legend_items(view);
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    const int columns = legend_columns(items, width);
    const float column = width / static_cast<float>(columns);
    auto* list = ImGui::GetWindowDrawList();
    const ImU32 bg = ImGui::GetColorU32(ImGuiCol_WindowBg);
    const Faces faces = faces_of(context);
    for (std::size_t i = 0; i < items.size(); ++i) {
        const float x = std::floor(start.x + static_cast<float>(i % static_cast<std::size_t>(columns)) * column);
        const float y = start.y + static_cast<float>(i / static_cast<std::size_t>(columns)) * legend_row;
        legend_symbol_at(list, items[i], x, y, faces, bg);
        list->PushClipRect({x, y}, {x + column - 6.0f, y + legend_row}, true);
        list->AddText({x + legend_symbol + 8.0f, std::floor(y + 11.0f - ImGui::GetTextLineHeight() / 2)}, ImGui::GetColorU32(ImGuiCol_Text), items[i].text.c_str());
        list->PopClipRect();
    }
    ImGui::Dummy({width, graph_legend_height(view, width)});
}

// ---------------------------------------------------------------- the line's mini-diagram

namespace {

constexpr float plate_half = 92.0f;   // a station's plate, each side of the middle
constexpr float plate_most = 26.0f;   // its height where there is room
constexpr float track_dx = 16.0f;     // each track from the middle
constexpr float near_dx = 14.0f;      // a stretch's train beside its track
constexpr float outer_dx = 100.0f;    // a station's train beyond the plates (and a stretch's where it has no room)
constexpr float badge_gap = 4.0f;     // between two badges, a chosen one's frame included

bool even_number(const std::string& number) {
    for (auto it = number.rbegin(); it != number.rend(); ++it)
        if (*it >= '0' && *it <= '9') return (*it - '0') % 2 == 0;
    return false;
}

void shift(ImRect& r, const float dy) {
    r.Min.y += dy;
    r.Max.y += dy;
}

// Badges of one column moved apart so that none lies on another: down from the first, then
// up from `hi` where the last went past it. False: they do not fit between lo and hi.
bool apart(std::vector<ImRect*>& boxes, const float lo, const float hi) {
    std::sort(boxes.begin(), boxes.end(), [](const ImRect* a, const ImRect* b) { return a->Min.y < b->Min.y; });
    for (std::size_t k = 1; k < boxes.size(); ++k)
        if (const float over = boxes[k - 1]->Max.y + badge_gap - boxes[k]->Min.y; over > 0.0f) shift(*boxes[k], over);
    float limit = hi;
    for (std::size_t k = boxes.size(); k-- > 0;) {
        if (boxes[k]->Max.y > limit) shift(*boxes[k], limit - boxes[k]->Max.y);
        limit = boxes[k]->Min.y - badge_gap;
    }
    return boxes.empty() || boxes.front()->Min.y >= lo - 0.5f;
}

// Badges beyond the plates, top to bottom, each moved down past whatever of its side it would lie
// on: the badges beside the tracks (`fixed`) and those already settled.
void settle(std::vector<ImRect*> boxes, std::vector<ImRect> fixed) {
    std::stable_sort(boxes.begin(), boxes.end(), [](const ImRect* a, const ImRect* b) { return a->Min.y < b->Min.y; });
    for (ImRect* box : boxes) {
        for (bool moved = true; moved;) {
            moved = false;
            for (const ImRect& f : fixed)
                if (box->Min.x < f.Max.x && f.Min.x < box->Max.x && box->Min.y < f.Max.y + badge_gap && f.Min.y < box->Max.y + badge_gap) {
                    shift(*box, f.Max.y + badge_gap - box->Min.y);
                    moved = true;
                }
        }
        fixed.push_back(*box);
    }
}

} // namespace

GraphMiniLayout graph_mini_layout(const GraphMini& mini, const Context& context, const ImVec2 origin, const ImVec2 size, const GraphRows* rows) {
    GraphMiniLayout out;
    const std::size_t n = mini.stations.size();
    const Faces faces = faces_of(context);
    out.xc = std::floor(origin.x + size.x / 2);
    out.x_even = out.xc - track_dx; // track II, the even trains': up the picture
    out.x_odd = out.xc + track_dx;
    if (n == 0) return out;

    // The stations' lines: the graph's, or spread over the height as the graph would.
    std::vector<float> first;
    std::vector<float> last;
    if (rows && rows->first.size() == n && rows->last.size() == n) {
        out.header = std::max(0.0f, rows->top - origin.y);
        out.top = rows->top;
        out.bottom = rows->bottom;
        first = rows->first;
        last = rows->last;
    } else {
        out.header = 24.0f;
        out.top = origin.y + out.header;
        out.bottom = origin.y + size.y;
        const float edge = plate_most / 2 + 12.0f; // and room for two trains' badges at the last station
        std::vector<double> kms;
        for (const auto& s : mini.stations) kms.push_back(s.km);
        const auto places = spread(kms, std::max(0.0f, out.bottom - out.top - 2 * edge), graph_station_gap);
        for (const float place : places) {
            first.push_back(std::floor(out.top + edge + place) + 0.5f);
            last.push_back(first.back());
        }
    }

    // The plates: each on its line (an opened station's over all its tracks), as tall as the
    // room to its neighbours leaves, never over one another.
    out.plates.resize(n);
    for (std::size_t i = 0; i < n; ++i) {
        float room = plate_most + 2.0f;
        if (i > 0) room = std::min(room, first[i] - last[i - 1]);
        if (i + 1 < n) room = std::min(room, first[i + 1] - last[i]);
        const float h = std::clamp(std::floor(room) - 2.0f, 6.0f, plate_most);
        out.plates[i] = {{out.xc - plate_half, first[i] - h / 2}, {out.xc + plate_half, last[i] + h / 2}};
    }
    for (std::size_t i = 0; i + 1 < n; ++i) {
        // Lines nearer than the plates' least height (a graph laid out elsewhere): the two meet halfway.
        ImRect& a = out.plates[i];
        ImRect& b = out.plates[i + 1];
        if (a.Max.y + 1.0f > b.Min.y) {
            const float mid = std::floor((last[i] + first[i + 1]) / 2);
            a.Max.y = std::max(a.Min.y + 1.0f, mid - 0.5f);
            b.Min.y = std::min(b.Max.y - 1.0f, mid + 0.5f);
        }
    }

    // The stretches: what the room between two plates holds of their block sections.
    const float count_least = faces.small.size + 2.0f;
    for (std::size_t i = 0; i + 1 < n; ++i) {
        GraphMiniLayout::Stretch s;
        s.top = out.plates[i].Max.y + 2.0f;
        s.bottom = out.plates[i + 1].Min.y - 2.0f;
        s.blocks = std::max(1, i < mini.blocks.size() ? mini.blocks[i] : 4);
        const float room = s.bottom - s.top;
        using B = GraphMiniLayout::Blocks;
        // Each section at least 10 px with its joint, and the arrows' 4 px at each end.
        s.shown = room >= std::max(28.0f, static_cast<float>(s.blocks) * 10.0f + 8.0f) ? B::all
                  : room >= count_least                                                  ? B::count
                  : room >= 3.0f                                                         ? B::tracks
                                                                                         : B::none;
        out.stretches.push_back(s);
    }

    // The trains: on a stretch beside its track at its block where the room holds the badge,
    // else beyond the plates as a station's; badges of one column never on one another.
    out.badges.assign(mini.trains.size(), ImRect{});
    out.anchors.assign(mini.trains.size(), ImVec2{});
    std::map<std::pair<std::size_t, bool>, std::vector<std::size_t>> near; // (stretch, even) → trains
    std::vector<std::size_t> outer[2];                                     // [odd, even]
    const auto place = [&](const std::size_t k, const float x, const float y, const bool right) {
        const auto& t = mini.trains[k];
        const bool even = right;
        const ImVec2 sz = badge_size(faces, t.number, even ? -1 : +1, t.delay);
        const float x0 = std::floor(right ? x - sz.x : x);
        const float y0 = std::floor(y - sz.y / 2);
        out.badges[k] = {{x0, y0}, {x0 + sz.x, y0 + sz.y}};
    };
    for (std::size_t k = 0; k < mini.trains.size(); ++k) {
        const auto& t = mini.trains[k];
        if (t.stretch >= 0 && static_cast<std::size_t>(t.stretch) + 1 < n) {
            const auto si = static_cast<std::size_t>(t.stretch);
            const auto& s = out.stretches[si];
            const bool even = t.track == "II";
            const float y = s.top + (static_cast<float>(std::clamp(t.block, 0, s.blocks - 1)) + 0.5f) * (s.bottom - s.top) / static_cast<float>(s.blocks);
            out.anchors[k] = {even ? out.x_even : out.x_odd, y};
            const float h = faces.bold.size + 6.0f;
            if (s.shown != GraphMiniLayout::Blocks::none && s.bottom - s.top >= h + 2.0f * badge_gap) {
                place(k, even ? out.x_even - near_dx : out.x_odd + near_dx, std::clamp(y, s.top + badge_gap + h / 2, s.bottom - badge_gap - h / 2), even);
                near[{si, even}].push_back(k);
            } else {
                place(k, even ? out.xc - outer_dx : out.xc + outer_dx, y, even);
                outer[even ? 1 : 0].push_back(k);
            }
        } else {
            std::size_t at = n;
            for (std::size_t s = 0; s < n; ++s)
                if (mini.stations[s].name == t.station) at = s;
            if (at == n) continue; // nowhere on this line
            const float y = (first[at] + last[at]) / 2 + t.dy;
            const bool even = even_number(t.number);
            out.anchors[k] = {even ? out.xc - plate_half : out.xc + plate_half, (first[at] + last[at]) / 2};
            place(k, even ? out.xc - outer_dx : out.xc + outer_dx, y, even);
            outer[even ? 1 : 0].push_back(k);
        }
    }
    std::vector<ImRect> beside[2]; // [odd, even]: the badges that stay beside their tracks
    for (auto& [key, trains] : near) {
        const auto& s = out.stretches[key.first];
        const bool even = key.second;
        std::vector<ImRect*> boxes;
        for (const auto k : trains) boxes.push_back(&out.badges[k]);
        if (apart(boxes, s.top + badge_gap, s.bottom - badge_gap)) {
            for (const auto k : trains) beside[even ? 1 : 0].push_back(out.badges[k]);
            continue;
        }
        // More trains on the track than its room holds: beyond the plates with the others.
        for (const auto k : trains) {
            place(k, even ? out.xc - outer_dx : out.xc + outer_dx, out.anchors[k].y, even);
            outer[even ? 1 : 0].push_back(k);
        }
    }
    for (int side = 0; side < 2; ++side) {
        std::vector<ImRect*> boxes;
        for (const auto k : outer[side]) boxes.push_back(&out.badges[k]);
        settle(std::move(boxes), beside[side]);
    }
    return out;
}

void draw_graph_mini(GraphMini& mini, Context& context, const ImVec2 size, GraphView* graph) {
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    if (mini.stations.size() < 2 || size.x < 200.0f || size.y < 120.0f) {
        ImGui::Dummy(size);
        return;
    }
    auto* list = ImGui::GetWindowDrawList();
    const Faces faces = faces_of(context);
    const ImU32 dim = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    const ImU32 bg = ImGui::GetColorU32(ImGuiCol_WindowBg);
    const GraphRows* rows = graph && graph->rows.first.size() == mini.stations.size() ? &graph->rows : nullptr;
    const GraphMiniLayout lay = graph_mini_layout(mini, context, origin, size, rows);
    const float xc = lay.xc;
    using B = GraphMiniLayout::Blocks;
    const ImRect clip{{origin.x, lay.top}, {origin.x + size.x, lay.bottom}};
    const auto seen = [&](const float a, const float b) { return b >= clip.Min.y && a <= clip.Max.y; };
    ImGui::PushID("graph_mini");

    // The header over the rows: the tracks' names with their directions (even trains up by II,
    // odd ones down by I), and above them what the rows seen draw simpler than in full.
    {
        const float ty = std::floor(lay.top - faces.small.size - 4.0f);
        if (ty >= origin.y) {
            const float w2 = faces.small.font->CalcTextSizeA(faces.small.size, FLT_MAX, 0.0f, "II").x;
            list->AddText(faces.small.font, faces.small.size, {lay.x_even - 9.0f - w2, ty}, dim, "II");
            list->AddText(faces.small.font, faces.small.size, {lay.x_odd + 9.0f, ty}, dim, "I");
            const float cy = ty + faces.small.size / 2;
            list->AddTriangleFilled({lay.x_even - 5.0f, cy + 4.0f}, {lay.x_even, cy - 4.0f}, {lay.x_even + 5.0f, cy + 4.0f}, rgb(176, 184, 196));
            list->AddTriangleFilled({lay.x_odd - 5.0f, cy - 4.0f}, {lay.x_odd, cy + 4.0f}, {lay.x_odd + 5.0f, cy - 4.0f}, rgb(176, 184, 196));
        }
        bool hidden = false;
        bool counted = false;
        for (const auto& s : lay.stretches) {
            if (!seen(s.top, s.bottom)) continue;
            // A stretch of one section drawn as its tracks has lost nothing but its arrows.
            hidden = hidden || s.shown == B::none || (s.shown == B::tracks && s.blocks > 1);
            counted = counted || s.shown == B::count;
        }
        // The numbers want their word more than the hidden ones (they show they are not there).
        const char* note = counted ? tr("The number between the tracks: block sections") : hidden ? tr("Where there is little room, block sections are hidden") : nullptr;
        const ImVec2 a{origin.x + 6.0f, origin.y + 2.0f};
        const ImVec2 b{origin.x + size.x - 6.0f, ty - 1.0f};
        if (note && b.y - a.y >= faces.small.size) {
            const std::string text = fitted(faces.small, note, b.x - a.x);
            const float w = faces.small.font->CalcTextSizeA(faces.small.size, FLT_MAX, 0.0f, text.c_str()).x;
            list->PushClipRect(a, b, true);
            list->AddText(faces.small.font, faces.small.size, {std::floor(xc - w / 2), a.y}, diagram::colour("callout"), text.c_str());
            list->PopClipRect();
        }
    }

    list->PushClipRect(clip.Min, clip.Max, true);
    // The stretches: two tracks in block sections, the occupied ones red; simpler where there is less room.
    for (std::size_t i = 0; i < lay.stretches.size(); ++i) {
        const auto& s = lay.stretches[i];
        if (s.shown == B::none || !seen(s.top, s.bottom)) continue;
        const int n = s.blocks;
        const bool full = s.shown == B::all;
        const float ya = full ? s.top + 4.0f : s.top;
        const float yb = full ? s.bottom - 4.0f : s.bottom;
        const float step = (yb - ya) / static_cast<float>(n);
        for (int side = 0; side < 2; ++side) {
            const bool even = side == 0;
            const float x = even ? lay.x_even : lay.x_odd;
            const auto occupied = [&](const int k) {
                for (const auto& t : mini.trains)
                    if (t.stretch == static_cast<int>(i) && t.block == k && (t.track == "II") == even) return true;
                return false;
            };
            if (full) {
                for (int k = 0; k < n; ++k)
                    list->AddLine({x, ya + static_cast<float>(k) * step + 2.0f}, {x, ya + static_cast<float>(k + 1) * step - 2.0f},
                                  diagram::colour(occupied(k) ? "occupied" : "track"), 4.0f);
                for (int k = 1; k < n; ++k)
                    list->AddLine({x - 6.0f, ya + static_cast<float>(k) * step}, {x + 6.0f, ya + static_cast<float>(k) * step}, diagram::colour("joint"), 1.5f);
                // The direction: even trains up by II, odd ones down by I.
                const float d = even ? -1.0f : 1.0f;
                const float ay = even ? ya - 1.0f : yb + 1.0f;
                list->AddTriangleFilled({x - 5.0f, ay - 6.0f * d}, {x, ay + 2.0f * d}, {x + 5.0f, ay - 6.0f * d}, rgb(176, 184, 196));
            } else {
                // One line a track, red over the sections a train is in, no joints.
                list->AddLine({x, ya}, {x, yb}, diagram::colour("track"), 4.0f);
                for (int k = 0; k < n; ++k)
                    if (occupied(k)) list->AddLine({x, ya + static_cast<float>(k) * step}, {x, ya + static_cast<float>(k + 1) * step}, diagram::colour("occupied"), 4.0f);
            }
        }
        if (s.shown == B::count) {
            const std::string number = std::to_string(n);
            list->AddRectFilled({xc - 9.0f, std::floor((s.top + s.bottom) / 2 - faces.small.size / 2)}, {xc + 9.0f, std::floor((s.top + s.bottom) / 2 + faces.small.size / 2)}, bg);
            text_centred(list, faces.small, {xc, (s.top + s.bottom) / 2}, dim, number.c_str());
        }
    }
    // A train beside the plates on a stretch with no room for it: a leader to where it is.
    for (std::size_t k = 0; k < mini.trains.size(); ++k) {
        const auto& t = mini.trains[k];
        const ImRect& at = lay.badges[k];
        if (t.stretch < 0 || at.GetWidth() <= 0.0f) continue;
        const bool even = t.track == "II";
        const ImVec2 from{even ? at.Max.x : at.Min.x, (at.Min.y + at.Max.y) / 2};
        if (std::abs(from.x - lay.anchors[k].x) > near_dx + 2.0f) list->AddLine(from, lay.anchors[k], diagram::mix(dim, bg, 0.3f), 1.0f);
    }
    // The plates: the name cut to its width (a click gives it in full).
    for (std::size_t i = 0; i < lay.plates.size(); ++i) {
        const ImRect& p = lay.plates[i];
        if (!seen(p.Min.y, p.Max.y)) continue;
        const auto& name = mini.stations[i].name;
        const bool chosen = !mini.selected_station.empty() && name == mini.selected_station;
        list->AddRectFilled(p.Min, p.Max, rgb(18, 20, 26), 4.0f);
        list->AddRect(p.Min, p.Max, chosen ? diagram::colour("selected") : rgb(78, 84, 96), 4.0f, 0, chosen ? 2.0f : 1.0f);
        list->PushClipRect(p.Min, p.Max, true);
        text_centred(list, faces.bold, p.GetCenter(), rgb(232, 236, 244), fitted(faces.bold, name, plate_half * 2 - 12.0f).c_str());
        list->PopClipRect();
        ImGui::SetCursorScreenPos({p.Min.x, std::max(p.Min.y, clip.Min.y)});
        ImGui::PushID(static_cast<int>(i));
        const float h = std::min(p.Max.y, clip.Max.y) - std::max(p.Min.y, clip.Min.y);
        if (h >= 1.0f && ImGui::InvisibleButton("##station", {p.GetWidth(), h})) {
            mini.selected_station = name;
            context.actions.push_back("graph.select:station:" + name);
        }
        if (h >= 1.0f && ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        ImGui::PopID();
    }
    // The trains' badges.
    for (std::size_t k = 0; k < mini.trains.size(); ++k) {
        const auto& t = mini.trains[k];
        const ImRect& at = lay.badges[k];
        if (at.GetWidth() <= 0.0f || !seen(at.Min.y, at.Max.y)) continue;
        const bool even = t.stretch >= 0 ? t.track == "II" : even_number(t.number);
        badge(list, faces, {at.Min.x, (at.Min.y + at.Max.y) / 2}, false, t.number, even ? -1 : +1, graph_colour(graph_kind(t.number, t.kind).colour), t.delay, t.number == mini.selected);
        if (t.stretch < 0 && !t.track.empty()) {
            // The station's track it stands on («4П»), beyond the badge.
            const std::string& name = t.track;
            const float w = faces.small.font->CalcTextSizeA(faces.small.size, FLT_MAX, 0.0f, name.c_str()).x;
            list->AddText(faces.small.font, faces.small.size, {even ? at.Min.x - 6.0f - w : at.Max.x + 6.0f, std::floor((at.Min.y + at.Max.y) / 2 - faces.small.size / 2)}, dim,
                          name.c_str());
        }
        ImGui::SetCursorScreenPos(at.Min);
        ImGui::PushID(static_cast<int>(1000000 + k));
        if (ImGui::InvisibleButton("##train", at.GetSize())) {
            mini.selected = t.number;
            context.actions.push_back("graph.select:train:" + t.number);
        }
        ImGui::PopID();
    }
    list->PopClipRect();
    // The wheel over it scrolls the graph beside it: the rows stay in step.
    const ImGuiIO& io = ImGui::GetIO();
    if (rows && io.MouseWheel != 0.0f && !io.KeyCtrl && !io.KeyShift && ImGui::IsWindowHovered() && ImRect(origin, origin + size).Contains(io.MousePos) &&
        rows->scrolls())
        graph->scroll = std::clamp(static_cast<double>((rows->offset - io.MouseWheel * 60.0f) / (rows->content - rows->shown)), 0.0, 1.0);
    ImGui::PopID();
    ImGui::SetCursorScreenPos(origin);
    ImGui::Dummy(size);
}

// ---------------------------------------------------------------- the blocks

void register_graph_blocks() {
    // The ГИД: its tools, the graph, its legend; the window's rest unless a height is given.
    register_block("graph", [](Block& b, Context& context) {
        if (!b.model && b.data) b.model = std::make_shared<GraphView>(graph_from(*b.data));
        auto* view = static_cast<GraphView*>(b.model.get());
        if (!view) return;
        const bool tools = !b.data || flag_in(*b.data, "tools", true);
        const bool legend = !b.data || flag_in(*b.data, "legend", true);
        if (tools) draw_graph_tools(*view, context);
        const ImVec2 avail = ImGui::GetContentRegionAvail();
        const float under = legend ? graph_legend_height(*view, avail.x) + ImGui::GetStyle().ItemSpacing.y : 0.0f;
        float height = b.height > 0.0f ? b.height : avail.y + b.height - under;
        height = std::max(height, 140.0f);
        draw_graph(*view, context, {avail.x, height});
        if (legend) draw_graph_legend(*view, context);
    });
    register_block("graph_mini", [](Block& b, Context& context) {
        if (!b.model && b.data) b.model = std::make_shared<GraphMini>(graph_mini_from(*b.data));
        auto* mini = static_cast<GraphMini*>(b.model.get());
        if (!mini) return;
        const ImVec2 avail = ImGui::GetContentRegionAvail();
        const float height = b.height > 0.0f ? b.height : std::max(140.0f, avail.y + b.height);
        draw_graph_mini(*mini, context, {avail.x, height});
    });
}

} // namespace openrts::dispatch

// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// A station diagram's layout: its geometry (pieces, joints, directions) and
// its file (include/openrts/diagram/layout.hpp).

#include <openrts/diagram/layout.hpp>

#include <openrts/core/json5.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>
#include <map>
#include <sstream>

namespace openrts::diagram {
namespace {

double distance(const Point a, const Point b) noexcept { return std::hypot(a.x - b.x, a.y - b.y); }

bool same(const Point a, const Point b) noexcept { return distance(a, b) < 1e-6; }

// Where p falls along a..b (0 at a, 1 at b) and how far off the line it is.
std::pair<double, double> along(const Point p, const Point a, const Point b) noexcept {
    const double dx = b.x - a.x;
    const double dy = b.y - a.y;
    const double l2 = dx * dx + dy * dy;
    if (l2 <= 0.0) return {0.0, distance(p, a)};
    const double t = ((p.x - a.x) * dx + (p.y - a.y) * dy) / l2;
    return {t, std::hypot(a.x + t * dx - p.x, a.y + t * dy - p.y)};
}

} // namespace

const SwitchGlyph* Layout::find_switch(const std::string_view number) const noexcept {
    for (const auto& s : switches)
        if (s.number == number) return &s;
    return nullptr;
}

const SignalGlyph* Layout::find_signal(const std::string_view name) const noexcept {
    for (const auto& s : signals)
        if (s.name == name) return &s;
    return nullptr;
}

const RouteDef* Layout::find_route(const std::string_view name) const noexcept {
    for (const auto& r : routes)
        if (r.name == name) return &r;
    return nullptr;
}

const SwitchGlyph* Layout::switch_at(const Point p) const noexcept {
    for (const auto& s : switches)
        if (same(s.at, p)) return &s;
    return nullptr;
}

const SwitchGlyph* Layout::slip_partner(const SwitchGlyph& sw) const noexcept {
    // Its minus way leaves it along its plus way; the other line's switch is a row off in its column, its ways
    // so too, one of the two going to the other's row (another slip's switch may stand a row off as well).
    const auto along_plus = [](const SwitchGlyph& s) {
        const double px = s.plus.x - s.at.x, py = s.plus.y - s.at.y, mx = s.minus.x - s.at.x, my = s.minus.y - s.at.y;
        return std::abs(px * my - py * mx) < 1e-6 && px * mx + py * my > 1e-6;
    };
    if (!along_plus(sw)) return nullptr;
    for (const auto& other : switches)
        if (std::abs(other.at.x - sw.at.x) < 1e-6 && std::abs(std::abs(other.at.y - sw.at.y) - 1.0) < 1e-6 && (other.plus.x - other.at.x) * (sw.plus.x - sw.at.x) > 0.0 &&
            (std::abs(sw.plus.y - other.at.y) < 1e-6 || std::abs(other.plus.y - sw.at.y) < 1e-6) && along_plus(other))
            return &other;
    return nullptr;
}

Point Layout::number_away_from(const SwitchGlyph& sw) const noexcept {
    const auto* other = slip_partner(sw);
    return other ? other->at : sw.minus;
}

double SwitchGlyph::clear_of_minus(const Point u, const Point m, const double off, const Point half) noexcept {
    // The normals: of the plus to the minus's side, of the minus to the plus's.
    Point n{-u.y, u.x}, q{-m.y, m.x};
    if (n.x * m.x + n.y * m.y < 0.0) n = {-n.x, -n.y};
    if (q.x * u.x + q.y * u.y < 0.0) q = {-q.x, -q.y};
    const double along = std::max(0.05, q.x * u.x + q.y * u.y);
    const double box = std::abs(q.x) * half.x + std::abs(q.y) * half.y;
    return std::max(0.0, (box - off * (q.x * n.x + q.y * n.y)) / along);
}

Branch Layout::branch_of(const SwitchGlyph& sw, const Point from, const Point to) noexcept {
    const double dx = to.x - from.x;
    const double dy = to.y - from.y;
    const double n = std::max(1e-9, std::hypot(dx, dy));
    Branch best = Branch::stem;
    double best_dot = -2.0;
    for (const auto& [branch, p] : {std::pair{Branch::stem, sw.stem}, std::pair{Branch::plus, sw.plus}, std::pair{Branch::minus, sw.minus}}) {
        const double ex = p.x - from.x;
        const double ey = p.y - from.y;
        const double m = std::max(1e-9, std::hypot(ex, ey));
        const double dot = (dx * ex + dy * ey) / (n * m);
        if (dot > best_dot) {
            best_dot = dot;
            best = branch;
        }
    }
    return best;
}

Point Layout::track_direction(const Point p) const noexcept {
    double sx = 0.0;
    double sy = 0.0;
    for (const auto& t : tracks) {
        const auto [s, off] = along(p, t.a, t.b);
        if (s < -1e-6 || s > 1.0 + 1e-6 || off > 1e-3) continue;
        const double l = std::max(1e-9, distance(t.a, t.b));
        double ux = (t.b.x - t.a.x) / l;
        double uy = (t.b.y - t.a.y) / l;
        if (ux < 0.0 || (ux == 0.0 && uy < 0.0)) {
            ux = -ux;
            uy = -uy;
        }
        sx += ux;
        sy += uy;
    }
    const double l = std::hypot(sx, sy);
    if (l < 1e-9) return {1.0, 0.0};
    return {sx / l, sy / l};
}

std::optional<Point> Layout::section_middle(const std::string_view section) const {
    std::optional<std::pair<double, Point>> best;
    for (const auto& piece : pieces) {
        if (piece.section != section) continue;
        const double l = distance(piece.a, piece.b) * (piece.a.y == piece.b.y ? 1.0 : 0.5);
        if (!best || l > best->first + 1e-6) best = std::pair{l, Point{(piece.a.x + piece.b.x) / 2, (piece.a.y + piece.b.y) / 2}};
    }
    if (!best) return std::nullopt;
    return best->second;
}

bool Layout::on_path(const Point p, const std::vector<std::vector<Point>>& paths, const double tol) noexcept {
    for (const auto& path : paths)
        for (std::size_t i = 0; i + 1 < path.size(); ++i) {
            const auto [t, off] = along(p, path[i], path[i + 1]);
            if (t >= -0.001 && t <= 1.001 && off < tol) return true;
        }
    return false;
}

std::vector<Layout::Piece> Layout::cut(const std::vector<Point>& extra) const {
    std::vector<Point> cuts;
    for (const auto& s : switches) cuts.push_back(s.at);
    cuts.insert(cuts.end(), extra.begin(), extra.end());
    std::vector<Piece> out;
    for (const auto& t : tracks) {
        // A route's points come as float: one a hair off a switch at column 52.1 is the switch's own place. Cut
        // apart from it, a piece of no length lay there, and its gap was drawn as a stub in the route's colour
        // along the way not set (found 2026-12-29, Березовский's switch 6). The switches' places go first.
        const double l = std::max(1e-9, distance(t.a, t.b));
        std::vector<double> ts{0.0, 1.0};
        for (const auto& p : cuts) {
            const auto [s, off] = along(p, t.a, t.b);
            if (off > 1e-3 || s < 0.0 || s > 1.0) continue;
            if (std::none_of(ts.begin(), ts.end(), [&, at = s](const double o) { return std::abs(at - o) * l < 1e-3; })) ts.push_back(s);
        }
        std::sort(ts.begin(), ts.end());
        for (std::size_t i = 0; i + 1 < ts.size(); ++i) {
            const auto at = [&](double s) { return Point{t.a.x + (t.b.x - t.a.x) * s, t.a.y + (t.b.y - t.a.y) * s}; };
            out.push_back({t.section, at(ts[i]), at(ts[i + 1]), t.stretch_dir});
        }
    }
    return out;
}

void Layout::finish() {
    pieces = cut();
    // A joint: an end of two sections' tracks, not a switch's point.
    struct End {
        Point at;
        std::vector<std::string_view> sections;
        std::vector<Point> ways; // the ways its tracks leave it
        bool along_another = false; // two of them the same way
    };
    std::vector<End> ends;
    for (const auto& t : tracks)
        for (const auto& [p, far] : {std::pair{t.a, t.b}, std::pair{t.b, t.a}}) {
            auto it = std::find_if(ends.begin(), ends.end(), [&, at = p](const End& e) { return std::abs(e.at.x - at.x) < 1e-3 && distance(e.at, at) < 1e-3; });
            if (it == ends.end()) it = ends.insert(ends.end(), End{p, {}, {}});
            if (std::find(it->sections.begin(), it->sections.end(), t.section) == it->sections.end()) it->sections.push_back(t.section);
            const double l = std::max(1e-9, distance(far, p));
            const Point way{(far.x - p.x) / l, (far.y - p.y) / l};
            it->along_another = it->along_another || std::any_of(it->ways.begin(), it->ways.end(), [&](const Point w) { return distance(w, way) < 1e-3; });
            it->ways.push_back(way);
        }
    // Inside a double slip its four switches' sections meet only on the drawing: no joint is there
    // (a console's photograph from a dispatcher among the testers, 2026-12-28).
    std::vector<const SwitchGlyph*> of_slips;
    for (const auto& s : switches)
        if (slip_partner(s)) of_slips.push_back(&s);
    const auto in_slip = [&](const Point p) {
        return std::any_of(of_slips.begin(), of_slips.end(), [&](const SwitchGlyph* s) {
            const auto [t, off] = along(p, s->at, s->minus);
            return off < 1e-3 && t > -1e-6 && t < 1.0 + 1e-3;
        });
    };
    joints.clear();
    crossings.clear();
    for (const auto& e : ends) {
        if (e.sections.size() < 2 || switch_at(e.at) || in_slip(e.at)) continue;
        joints.push_back(e.at);
        // Four ends, each its own way: a line that lies along another one is no crossing.
        if (e.ways.size() == 4 && !e.along_another) crossings.push_back(e.at);
    }
}

std::optional<SignalKind> signal_kind_from(const std::string_view name) noexcept {
    if (name == "entry") return SignalKind::entry;
    if (name == "exit") return SignalKind::exit;
    if (name == "block") return SignalKind::block;
    if (name == "shunt") return SignalKind::shunt;
    if (name == "route") return SignalKind::route;
    return std::nullopt;
}

std::optional<Branch> branch_from(const std::string_view name) noexcept {
    if (name == "plus") return Branch::plus;
    if (name == "minus") return Branch::minus;
    if (name == "stem") return Branch::stem;
    return std::nullopt;
}

namespace {

using core::json5::Value;

struct Reader {
    std::string error;

    bool fail(const Value& at, const std::string& what) {
        if (error.empty()) error = at.where() + ": " + what;
        return false;
    }
    bool point(const Value* v, Point& out) {
        if (!v || !v->is_array() || v->items.size() != 2 || !v->items[0].is_number() || !v->items[1].is_number())
            return v ? fail(*v, "a point is [x, y]") : false;
        out = {v->items[0].number, v->items[1].number};
        return true;
    }
    bool point_of(const Value& o, const char* key, Point& out) {
        const auto* v = o.find(key);
        if (!v) return fail(o, std::string("no \"") + key + "\"");
        return point(v, out);
    }
    static std::string text(const Value& o, const char* key, const char* fallback = "") {
        const auto* v = o.find(key);
        return v && v->is_string() ? v->string : std::string(fallback);
    }
    static double number(const Value& o, const char* key, double fallback) {
        const auto* v = o.find(key);
        return v && v->is_number() ? v->number : fallback;
    }
    static bool flag(const Value& o, const char* key) {
        const auto* v = o.find(key);
        return v && v->is_boolean() && v->boolean;
    }
};

// The lenses of a kind when the file names none (top to bottom).
std::string default_lenses(const SignalKind kind) {
    switch (kind) {
    case SignalKind::entry: return "ЖЗКЖБ";
    case SignalKind::exit: return "ЗЖКБ";
    case SignalKind::block: return "ЖЗК";
    case SignalKind::shunt: return "СБ";
    case SignalKind::route: return "ЗЖКБ";
    }
    return "К";
}

} // namespace

LoadResult parse_layout(const std::string_view text) {
    LoadResult result;
    const auto parsed = core::json5::parse(text);
    if (!parsed.ok()) {
        result.error = parsed.error;
        return result;
    }
    const Value& root = *parsed.value;
    if (!root.is_object()) {
        result.error = "the layout is an object";
        return result;
    }
    Reader r;
    Layout layout;
    layout.station = Reader::text(root, "station");
    if (const auto* v = root.find("view"); v && v->is_array() && v->items.size() == 4)
        for (int i = 0; i < 4; ++i) layout.view[i] = v->items[static_cast<std::size_t>(i)].number;
    if (const auto* v = root.find("scale"); v && v->is_array() && v->items.size() >= 2) {
        layout.xscale = v->items[0].number;
        layout.yscale = v->items[1].number;
        if (v->items.size() >= 3) layout.unit = v->items[2].number;
    }
    const auto each = [&](const char* key, auto&& read) {
        const auto* list = root.find(key);
        if (!list) return;
        if (!list->is_array()) {
            r.fail(*list, std::string("\"") + key + "\" is a list");
            return;
        }
        for (const auto& item : list->items) {
            if (!r.error.empty()) return;
            read(item);
        }
    };
    each("tracks", [&](const Value& o) {
        TrackPiece t;
        t.section = Reader::text(o, "section");
        if (!r.point_of(o, "a", t.a) || !r.point_of(o, "b", t.b)) return;
        t.stretch_dir = static_cast<int>(Reader::number(o, "stretch", 0.0));
        layout.tracks.push_back(std::move(t));
    });
    each("switches", [&](const Value& o) {
        SwitchGlyph s;
        s.number = Reader::text(o, "number");
        if (!r.point_of(o, "at", s.at) || !r.point_of(o, "stem", s.stem) || !r.point_of(o, "plus", s.plus) ||
            !r.point_of(o, "minus", s.minus))
            return;
        if (const auto* v = o.find("stroke"); v && v->is_array() && v->items.size() == 2) {
            s.stroke_from = static_cast<float>(v->items[0].number);
            s.stroke_to = static_cast<float>(v->items[1].number);
        }
        s.between = Reader::flag(o, "between");
        s.other_side = Reader::flag(o, "other_side");
        s.trap = Reader::flag(o, "trap");
        layout.switches.push_back(std::move(s));
    });
    each("signals", [&](const Value& o) {
        SignalGlyph s;
        s.name = Reader::text(o, "name");
        if (!r.point_of(o, "at", s.at)) return;
        s.dir = Reader::number(o, "dir", 1.0) < 0 ? -1 : +1;
        const auto kind = signal_kind_from(Reader::text(o, "kind", "exit"));
        if (!kind) {
            r.fail(o, "a signal's kind is entry, exit, block, shunt or route");
            return;
        }
        s.kind = *kind;
        s.lenses = Reader::text(o, "lenses");
        if (s.lenses.empty()) s.lenses = default_lenses(s.kind);
        s.wrong_track = Reader::flag(o, "wrong_track");
        s.name_ahead = Reader::flag(o, "name_ahead");
        s.other_side = Reader::flag(o, "other_side");
        layout.signals.push_back(std::move(s));
    });
    const auto labels = [&](const char* key, std::vector<Label>& out) {
        each(key, [&](const Value& o) {
            Label l;
            l.text = Reader::text(o, "text");
            l.section = Reader::text(o, "section");
            if (l.text.empty()) l.text = l.section;
            if (!r.point_of(o, "at", l.at)) return;
            l.small = Reader::flag(o, "small");
            l.below = Reader::flag(o, "below");
            out.push_back(std::move(l));
        });
    };
    labels("track_labels", layout.track_labels);
    labels("section_labels", layout.section_labels);
    each("platforms", [&](const Value& o) {
        Platform p;
        if (!r.point_of(o, "a", p.a) || !r.point_of(o, "b", p.b)) return;
        p.text = Reader::text(o, "text");
        layout.platforms.push_back(std::move(p));
    });
    each("buffers", [&](const Value& o) {
        Point p;
        if (r.point(&o, p)) layout.buffers.push_back(p);
    });
    each("stretch_ends", [&](const Value& o) {
        StretchEnd e;
        e.name = Reader::text(o, "name");
        e.info = Reader::text(o, "info");
        if (!r.point_of(o, "at", e.at)) return;
        e.right = Reader::flag(o, "right");
        layout.stretch_ends.push_back(std::move(e));
    });
    each("direction_marks", [&](const Value& o) {
        DirectionMark m;
        m.stretch = Reader::text(o, "stretch");
        m.track = Reader::text(o, "track");
        if (!r.point_of(o, "at", m.at)) return;
        m.normal_dir = Reader::number(o, "normal", 1.0) < 0 ? -1 : +1;
        layout.direction_marks.push_back(std::move(m));
    });
    {
        const auto wire = Reader::text(root, "wire");
        layout.wire = wire == "whole" ? WireCover::whole : wire == "parts" ? WireCover::parts : wire == "none" ? WireCover::none : WireCover::unknown;
    }
    each("bare", [&](const Value& o) {
        if (!o.is_array() || o.items.size() != 4 || !std::all_of(o.items.begin(), o.items.end(), [](const Value& v) { return v.is_number(); })) {
            r.fail(o, "a stretch with no wire is [x0, y0, x1, y1]");
            return;
        }
        layout.bare.push_back({{o.items[0].number, o.items[1].number}, {o.items[2].number, o.items[3].number}});
    });
    each("level_crossings", [&](const Value& o) {
        LevelCrossing crossing;
        crossing.id = static_cast<int>(Reader::number(o, "id", -1.0));
        crossing.text = Reader::text(o, "text");
        const auto* at = o.find("at");
        if (!at || !at->is_array() || at->items.empty()) {
            r.fail(o, "a level crossing has its places on the tracks, at: [[x, y], ...]");
            return;
        }
        for (const auto& p : at->items) {
            Point pt;
            if (!r.point(&p, pt)) return;
            crossing.at.push_back(pt);
        }
        layout.level_crossings.push_back(std::move(crossing));
    });
    each("routes", [&](const Value& o) {
        RouteDef route;
        route.name = Reader::text(o, "name");
        route.shunting = Reader::flag(o, "shunting");
        if (const auto* path = o.find("path"); path && path->is_array()) {
            for (const auto& p : path->items) {
                Point pt;
                if (!r.point(&p, pt)) return;
                route.path.push_back(pt);
            }
        }
        if (const auto* sw = o.find("switches"); sw && sw->is_object()) {
            for (const auto& [number, position] : sw->members) {
                const auto branch = position.is_string() ? branch_from(position.string) : std::nullopt;
                if (!branch) {
                    r.fail(position, "a switch's position is plus or minus");
                    return;
                }
                route.switches.emplace_back(number, *branch);
            }
        }
        layout.routes.push_back(std::move(route));
    });
    if (!r.error.empty()) {
        result.error = r.error;
        return result;
    }
    layout.finish();
    result.layout = std::move(layout);
    return result;
}

LoadResult load_layout(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        LoadResult result;
        result.error = "cannot read " + file.string();
        return result;
    }
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return parse_layout(text);
}

} // namespace openrts::diagram

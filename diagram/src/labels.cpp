// The labels (builder.hpp): their room on the grid while the columns are
// found (signals' heads and names, track numbers, switch numbers, the
// neighbours' names as the console's drawing puts them, at 100 %), and the
// count of overlapping labels on a finished layout. Arial's advance widths
// stand for the fonts (draw.cpp loads Arial; its ImGui size is 1.117 em).

#include "builder_work.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <string>
#include <utility>

namespace openrts::diagram {
namespace {

constexpr double arial = 1.117;

// Arial's advances, em.
double glyph(const std::string_view ch) {
    static const std::map<std::string_view, double> table = {
        {" ", 0.278}, {".", 0.278}, {",", 0.278}, {"-", 0.333}, {"(", 0.333}, {")", 0.333}, {"/", 0.278}, {":", 0.278},
        {"←", 1.0},   {"→", 1.0},   {"–", 0.556}, {"—", 1.0},   {"«", 0.556}, {"»", 0.556}, {"№", 1.0},
        {"I", 0.278}, {"V", 0.667}, {"X", 0.667}, {"A", 0.667}, {"B", 0.667}, {"C", 0.722}, {"D", 0.722}, {"E", 0.667},
        {"F", 0.611}, {"G", 0.778}, {"H", 0.722}, {"K", 0.667}, {"L", 0.556}, {"M", 0.833}, {"N", 0.722}, {"O", 0.778},
        {"P", 0.667}, {"R", 0.722}, {"S", 0.667}, {"T", 0.611}, {"U", 0.722}, {"W", 0.944}, {"Y", 0.667}, {"Z", 0.611},
        {"А", 0.667}, {"Б", 0.656}, {"В", 0.667}, {"Г", 0.542}, {"Д", 0.677}, {"Е", 0.667}, {"Ё", 0.667}, {"Ж", 0.923},
        {"З", 0.604}, {"И", 0.719}, {"Й", 0.719}, {"К", 0.583}, {"Л", 0.656}, {"М", 0.833}, {"Н", 0.719}, {"О", 0.778},
        {"П", 0.719}, {"Р", 0.667}, {"С", 0.722}, {"Т", 0.611}, {"У", 0.635}, {"Ф", 0.760}, {"Х", 0.667}, {"Ц", 0.740},
        {"Ч", 0.667}, {"Ш", 0.917}, {"Щ", 0.938}, {"Ъ", 0.792}, {"Ы", 0.885}, {"Ь", 0.656}, {"Э", 0.719}, {"Ю", 1.010},
        {"Я", 0.719}, {"а", 0.556}, {"б", 0.573}, {"в", 0.531}, {"г", 0.365}, {"д", 0.583}, {"е", 0.556}, {"ё", 0.556},
        {"ж", 0.669}, {"з", 0.458}, {"и", 0.559}, {"й", 0.559}, {"к", 0.438}, {"л", 0.583}, {"м", 0.688}, {"н", 0.552},
        {"о", 0.556}, {"п", 0.542}, {"р", 0.556}, {"с", 0.500}, {"т", 0.458}, {"у", 0.500}, {"ф", 0.823}, {"х", 0.500},
        {"ц", 0.573}, {"ч", 0.521}, {"ш", 0.802}, {"щ", 0.823}, {"ъ", 0.625}, {"ы", 0.719}, {"ь", 0.521}, {"э", 0.510},
        {"ю", 0.750}, {"я", 0.542}, {"і", 0.222}, {"І", 0.278}, {"ї", 0.278}, {"є", 0.510}, {"Є", 0.722},
    };
    if (ch.size() == 1 && ch[0] >= '0' && ch[0] <= '9') return 0.556;
    if (const auto it = table.find(ch); it != table.end()) return it->second;
    if (ch.size() == 1 && ch[0] >= 'a' && ch[0] <= 'z') return 0.5;
    return 0.65;
}

std::vector<std::string_view> utf8_letters(const std::string_view s) {
    std::vector<std::string_view> out;
    for (std::size_t i = 0; i < s.size();) {
        const auto c = static_cast<unsigned char>(s[i]);
        const std::size_t n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : 4;
        out.push_back(s.substr(i, std::min(n, s.size() - i)));
        i += n;
    }
    return out;
}

// draw.cpp loads its fonts at these ImGui sizes and draws at the nearest.
double picked(const double want, const bool bold) {
    static constexpr double sans[] = {14, 15, 16, 17, 18, 19, 21};
    static constexpr double sans_bold[] = {14, 15, 16, 17, 18, 19, 21, 23, 25};
    double best = want, gap = 1e300;
    if (bold) {
        for (const double s : sans_bold)
            if (std::abs(s - want) < gap) {
                gap = std::abs(s - want);
                best = s;
            }
    } else {
        for (const double s : sans)
            if (std::abs(s - want) < gap) {
                gap = std::abs(s - want);
                best = s;
            }
    }
    return best;
}

struct Box {
    double x0, y0, x1, y1;
    [[nodiscard]] bool overlaps(const Box& o, const double tol = 0.5) const {
        return std::min(x1, o.x1) - std::max(x0, o.x0) > tol && std::min(y1, o.y1) - std::max(y0, o.y0) > tol;
    }
};

// The ink of a text drawn at `at` with an anchor as draw.cpp's text().
Box ink(const std::string_view text, const double size, const bool bold, const double x, const double y, const char* anchor) {
    const double wpx = detail::text_width_em(text, bold) * size / arial;
    double left = x, top = y;
    if (anchor[0] == 'm') left -= wpx / 2;
    else if (anchor[0] == 'r') left -= wpx;
    if (anchor[1] == 'm') top -= size / 2;
    else if (anchor[1] == 'b') top -= size;
    const double bottom = top + size * (detail::has_descender(text) ? 0.95 : 0.81);
    return {left + 0.5, top + size * 0.17, left + wpx - 0.5, bottom};
}

} // namespace

namespace detail {

double text_width_em(const std::string_view text, const bool bold) {
    double w = 0.0;
    for (const auto ch : utf8_letters(text)) {
        const double g = glyph(ch);
        const bool digit = ch.size() == 1 && ch[0] >= '0' && ch[0] <= '9';
        w += bold && !digit ? g * 1.06 : g;
    }
    return w;
}

bool has_descender(const std::string_view text) {
    for (const auto ch : utf8_letters(text))
        if (ch == "Д" || ch == "Ц" || ch == "Щ" || ch == "д" || ch == "ц" || ch == "щ" || ch == "у" || ch == "р" || ch == "ф" || ch == "(" || ch == ")" ||
            ch == "g" || ch == "j" || ch == "p" || ch == "q" || ch == "y" || ch == ",")
            return true;
    return false;
}

double signal_head_px(const std::size_t lenses, const double unit) {
    const double r = std::clamp(unit * 0.22, 4.0, 7.0);
    const double step = 2 * r + 1.2;
    const double n = static_cast<double>(std::max<std::size_t>(lenses, 1));
    return unit * 0.2 + 2 * r + (n - 1) * step;
}

namespace {

std::size_t lens_count(const std::string& lenses, const SignalKind kind) {
    if (!lenses.empty()) return utf8_letters(lenses).size();
    switch (kind) {
    case SignalKind::entry: return 5;
    case SignalKind::exit: return 4;
    case SignalKind::block: return 3;
    case SignalKind::shunt: return 2;
    case SignalKind::route: return 4;
    }
    return 3;
}

} // namespace

// The labels' room on the grid at 100 % (reference_unit px per column).
void label_items(Work& w) {
    const Slice& sl = *w.slice;
    // A spaced layout: at its own unit, the columns and the rows as its console draws them.
    const bool spaced = w.options.spaced();
    const double U = spaced ? w.options.unit : reference_unit;
    const double UX = spaced ? U * w.options.xscale : U; // px per column
    const double UY = spaced ? U * w.options.yscale : reference_unit * reference_yscale;
    const double LW = std::clamp(U * 0.2, 3.0, 8.0);
    const double f_sig = picked(std::clamp(U * 0.58, 13.0, 17.0) * arial, false);
    const double f_track = picked(std::clamp(U * 0.72, 14.0, 22.0) * arial, true);
    const double f_sw = picked(std::clamp(U * 0.58, 13.0, 17.0) * arial, true);
    const double f_st = picked(std::clamp(U * 0.75, 15.0, 21.0) * arial, true);
    const double pad = 3.0 / UX;
    w.band_items.clear();
    // Signals: the head ahead of the mast, the name behind it; below the
    // track for +1, above for -1, an entry from the wrong track the other side.
    for (std::uint32_t si = 0; si < sl.signals.size(); ++si) {
        const auto node = w.signal_node[si];
        if (node < 0 || w.signal_hidden[si]) continue;
        const auto& s = sl.signals[si];
        if (s.kind == SignalKind::block) continue; // not on the ДСП's console
        const int d = w.signal_dir[si];
        int side = d > 0 ? 1 : -1; // +1 below
        if (s.wrong_track) side = -side;
        const auto& n = w.nodes[static_cast<std::size_t>(node)];
        const double r = std::clamp(U * 0.22, 4.0, 7.0) * (s.kind == SignalKind::shunt ? 0.9 : 1.0);
        const double head = signal_head_px(lens_count(s.lenses, s.kind), U) - (std::clamp(U * 0.22, 4.0, 7.0) - r) * 2;
        const double name = 4.0 + text_width_em(s.name, false) * f_sig / arial;
        BandItem it;
        it.var = static_cast<std::uint32_t>(node);
        it.s = n.s;
        it.band = side > 0 ? n.row - 1 : n.row;
        it.text = s.name;
        it.owner = node;
        it.half = spaced ? (side > 0 ? +1 : -1) : 0;
        if (d > 0) {
            it.lo = -name / UX;
            it.hi = head / UX;
        } else {
            it.lo = -head / UX;
            it.hi = name / UX;
        }
        w.band_items.push_back(it);
    }
    // Switch numbers: by the plus way's stroke, on the side away from the minus.
    for (std::uint32_t v = 0; v < w.nodes.size(); ++v) {
        const auto& n = w.nodes[v];
        if (n.kind != Node::Kind::switch_ || n.number.empty() || n.ports[1] == none || n.ports[2] == none) continue;
        // The first step of a way from the switch, on the grid (columns, rows).
        const auto first_step = [&](const std::uint32_t e) -> std::array<double, 2> {
            const auto& E = w.edges[e];
            const auto o = w.other(E, v);
            const double sx = w.nodes[o].s >= n.s ? 1.0 : -1.0;
            const int target = E.home != n.row ? E.home : w.nodes[o].row;
            const double dy = target > n.row ? 1.0 : target < n.row ? -1.0 : 0.0;
            return {sx, dy};
        };
        const auto plus = first_step(n.ports[1]);
        const auto minus = first_step(n.ports[2]);
        // Screen px, y down.
        double ux = plus[0] * UX, uy = -plus[1] * UY;
        const double lp = std::hypot(ux, uy);
        ux /= lp;
        uy /= lp;
        double nx = -uy, ny = ux;
        const double mx = minus[0] * UX, my = -minus[1] * UY;
        if (nx * mx + ny * my > 0) {
            nx = -nx;
            ny = -ny;
        }
        const double wpx = text_width_em(n.number, true) * f_sw / arial;
        const double cap = f_sw * 0.62;
        const double off = std::max(5.0, U * 0.26);
        const double reach = std::abs(nx) * wpx / 2 + std::abs(ny) * cap / 2 + 3.0;
        const double along = U * (0.32 + 1.0) * 0.5;
        const double cx = ux * along + nx * (off + reach);
        const double cy = uy * along + ny * (off + reach); // px, down
        const double row_at = n.row - cy / UY;
        BandItem it;
        it.var = v;
        it.s = n.s + cx / UX * 0.01;
        it.band = static_cast<int>(std::floor(row_at));
        it.half = spaced ? (row_at - std::floor(row_at) < 0.5 ? -1 : +1) : 0;
        it.lo = (cx - wpx / 2 - (spaced ? 2.0 : 0.0)) / UX;
        it.hi = (cx + wpx / 2 + (spaced ? 2.0 : 0.0)) / UX;
        it.text = n.number;
        w.band_items.push_back(it);
    }
    // Track numbers: a variable each, over the longest level stretch of its track.
    w.track_labels.clear();
    std::vector<std::pair<double, std::uint32_t>> best(sl.tracks.size(), {0.0, none});
    for (std::uint32_t e = 0; e < w.edges.size(); ++e) {
        const auto& E = w.edges[e];
        if (E.track < 0) continue;
        const auto L = w.low(E), H = w.high(E);
        // A level piece between its ends first.
        const bool level = w.nodes[L].row == E.home && w.nodes[H].row == E.home;
        const double len = E.length + (level ? 1e6 : 0.0);
        if (len > best[static_cast<std::size_t>(E.track)].first) best[static_cast<std::size_t>(E.track)] = {len, e};
    }
    for (std::size_t t = 0; t < sl.tracks.size(); ++t) {
        if (best[t].second == none) continue;
        const auto& E = w.edges[best[t].second];
        Work::TrackLabel tl;
        tl.track = static_cast<int>(t);
        tl.left = w.low(E);
        tl.right = w.high(E);
        tl.row = E.home;
        tl.text = t < w.label_edits_track.size() && !w.label_edits_track[t].empty() ? w.label_edits_track[t] : sl.tracks[t].number;
        tl.width = text_width_em(tl.text, true) * f_track / arial / UX;
        tl.var = static_cast<std::uint32_t>(w.nodes.size() + w.bend_count + w.track_labels.size());
        w.track_labels.push_back(tl);
    }
    for (const auto& tl : w.track_labels) {
        BandItem it;
        it.var = tl.var;
        it.lo = -tl.width / 2 - pad;
        it.hi = tl.width / 2 + pad;
        it.band = tl.row;
        it.half = spaced ? -1 : 0; // over its track's line
        it.s = (w.nodes[tl.left].s + w.nodes[tl.right].s) / 2;
        it.text = tl.text;
        w.band_items.push_back(it);
    }
    // The neighbours' names past the stubs' outer ends, one per neighbour
    // and side by its topmost stub (build.cpp draws them so).
    std::map<std::pair<std::string, int>, std::uint32_t> top;
    for (std::uint32_t v = 0; v < w.nodes.size(); ++v) {
        const auto& n = w.nodes[v];
        if (n.stub == 0 || n.slice_node == none) continue;
        const auto& name = sl.nodes[n.slice_node].beyond;
        if (name.empty()) continue;
        const auto key = std::pair{name, n.stub};
        const auto it = top.find(key);
        if (it == top.end() || w.nodes[it->second].row < n.row) top[key] = v;
    }
    for (const auto& [key, v] : top) {
        const std::string text = key.second < 0 ? "← " + key.first : key.first + " →";
        const double wpx = text_width_em(text, true) * f_st / arial;
        BandItem it;
        it.var = v;
        it.band = w.nodes[v].row;
        it.s = w.nodes[v].s;
        it.text = text;
        if (spaced) {
            // Over the stub, from its outer end inward, in the upper part of
            // the band over its row (build.cpp draws it so): the entry
            // signal's head and name keep the lower part.
            it.half = +1;
            if (key.second < 0) {
                it.lo = -stub_columns;
                it.hi = -stub_columns + wpx / UX + pad;
            } else {
                it.lo = stub_columns - wpx / UX - pad;
                it.hi = stub_columns;
            }
            w.band_items.push_back(it);
            continue;
        }
        // Past the stub's outer end, out of the station's way.
        if (key.second < 0) {
            it.lo = -stub_columns - wpx / U - pad;
            it.hi = -stub_columns;
        } else {
            it.lo = stub_columns;
            it.hi = stub_columns + wpx / U + pad;
        }
        w.band_items.push_back(it);
    }
    (void)LW;
}

} // namespace detail

LabelCount count_labels(const Layout& layout, const LabelView& view) {
    LabelCount out;
    const std::array<double, 4> v = view.view.value_or(std::array<double, 4>{layout.view[0], layout.view[1], layout.view[2], layout.view[3]});
    const double vx = v[2] - v[0], vy = v[3] - v[1];
    const double xscale = view.xscale > 0.0 ? view.xscale : 1.0;
    // The drawing's unit (draw.cpp: the lamps and the texts by it), the columns and the rows apart.
    const double U = std::min(view.width / (vx * xscale), view.height / (vy * view.yscale));
    const double UX = U * xscale;
    const double UY = U * view.yscale;
    const double ox = (view.width - vx * UX) / 2 - v[0] * UX;
    const double oy = view.height / 2 + (v[1] + v[3]) / 2 * UY;
    const auto G = [&](const Point p) { return std::array<double, 2>{ox + p.x * UX, oy - p.y * UY}; };
    const double LW = std::clamp(U * 0.2, 3.0, 8.0);
    const double f_track = picked(std::clamp(U * 0.72, 14.0, 22.0) * arial, true);
    const double f_sig = picked(std::clamp(U * 0.58, 13.0, 17.0) * arial, false);
    const double f_sw = picked(std::clamp(U * 0.58, 13.0, 17.0) * arial, true);
    const double f_sec = picked(std::clamp(U * 0.5, 13.0, 15.0) * arial, false);
    const double f_st = picked(std::clamp(U * 0.75, 15.0, 21.0) * arial, true);
    out.unit = UX;
    out.glyph = U;
    out.track_px = f_track;
    out.signal_px = f_sig;
    out.switch_px = f_sw;
    struct Text {
        Box box;
        std::string text;
    };
    std::vector<Text> texts;
    std::vector<Box> lamps;
    const auto inside = [&](const Box& b) { return b.x1 >= 0 && b.x0 <= view.width && b.y1 >= 0 && b.y0 <= view.height; };
    // Switch numbers, as draw.cpp slides them along their plus way while they clash.
    std::vector<Box> placed;
    for (const auto& s : layout.switches) {
        const auto at = G(s.at);
        const auto plus = G(s.plus);
        const auto minus = G(s.minus);
        const double lp = std::max(1e-6, std::hypot(plus[0] - at[0], plus[1] - at[1]));
        const double ux = (plus[0] - at[0]) / lp, uy = (plus[1] - at[1]) / lp;
        double nx = -uy, ny = ux;
        if (nx * (minus[0] - at[0]) + ny * (minus[1] - at[1]) > 0) {
            nx = -nx;
            ny = -ny;
        }
        const double off = std::max(5.0, U * 0.26);
        const double wpx = detail::text_width_em(s.number, true) * f_sw / arial;
        const double cap = f_sw * 0.62;
        const double reach = std::abs(nx) * wpx / 2 + std::abs(ny) * cap / 2 + 3.0;
        double from = s.stroke_from, to = s.stroke_to;
        for (int attempt = 0; attempt < 3; ++attempt) {
            const double cx = at[0] + ux * (U * (from + to) * 0.5) + nx * (off + reach);
            const double cy = at[1] + uy * (U * (from + to) * 0.5) + ny * (off + reach);
            const Box nb{cx - wpx / 2 - 2, cy - cap / 2 - 2, cx + wpx / 2 + 2, cy + cap / 2 + 2};
            bool clash = false;
            for (const auto& b : placed) clash = clash || b.overlaps(nb, 0.0);
            if (!clash) break;
            from += 0.75f;
            to += 0.75f;
        }
        const double mx = at[0] + ux * (U * (from + to) * 0.5) + nx * off + nx * reach;
        const double my = at[1] + uy * (U * (from + to) * 0.5) + ny * off + ny * reach;
        const Box tb = ink(s.number, f_sw, true, mx, my, "mm");
        const double size_y = f_sw;
        placed.push_back({mx - wpx / 2, my - size_y / 2, mx + wpx / 2, my + size_y / 2});
        if (view.switch_numbers && inside(tb)) texts.push_back({tb, s.number});
    }
    // Signals (the ДСП's console: no block signals).
    const double r_l = std::clamp(U * 0.22, 4.0, 7.0);
    for (const auto& s : layout.signals) {
        if (s.kind == SignalKind::block) continue;
        const auto base = G(s.at);
        int side = s.dir > 0 ? 1 : -1;
        if (s.wrong_track) side = -side;
        const double d = s.dir;
        const double r = r_l * (s.kind == SignalKind::shunt ? 0.9 : 1.0);
        const double sy = base[1] + side * (LW / 2 + U * 0.62);
        const double arm = U * 0.2;
        const std::size_t n = std::max<std::size_t>(1, detail::lens_count(s.lenses, s.kind));
        const double step = 2 * r + 1.2;
        const double c0 = base[0] + d * (arm + r);
        const double c1 = base[0] + d * (arm + r + static_cast<double>(n - 1) * step);
        const Box head{std::min(c0, c1) - r, sy - r, std::max(c0, c1) + r, sy + r};
        lamps.push_back(head);
        Box nb;
        if (s.name_ahead) nb = ink(s.name, f_sig, false, (d > 0 ? head.x1 : head.x0) + d * 4, sy, d > 0 ? "lm" : "rm");
        else nb = ink(s.name, f_sig, false, base[0] - d * 4, sy, d > 0 ? "rm" : "lm");
        if (inside(nb)) texts.push_back({nb, s.name});
    }
    for (const auto& l : layout.track_labels) {
        const double f = l.small ? picked(std::clamp(U * 0.58, 13.0, 17.0) * arial, true) : f_track;
        const auto p = G(l.at);
        const Box b = ink(l.text, f, true, p[0], p[1] - LW / 2 - 3, "mb");
        if (inside(b)) texts.push_back({b, l.text});
    }
    for (const auto& l : layout.section_labels) {
        const auto p = G(l.at);
        const Box b = ink(l.text.empty() ? l.section : l.text, f_sec, false, p[0], p[1], "mm");
        if (inside(b)) texts.push_back({b, l.text.empty() ? l.section : l.text});
    }
    // A segment through a box (Liang-Barsky).
    const auto crosses = [](const Box& b, std::array<double, 2> p, std::array<double, 2> q) {
        double t0 = 0.0, t1 = 1.0;
        const double dx = q[0] - p[0], dy = q[1] - p[1];
        const double pk[4] = {-dx, dx, -dy, dy};
        const double qk[4] = {p[0] - b.x0, b.x1 - p[0], p[1] - b.y0, b.y1 - p[1]};
        for (int k = 0; k < 4; ++k) {
            if (std::abs(pk[k]) < 1e-12) {
                if (qk[k] < 0) return false;
                continue;
            }
            const double t = qk[k] / pk[k];
            if (pk[k] < 0) t0 = std::max(t0, t);
            else t1 = std::min(t1, t);
            if (t0 > t1) return false;
        }
        return true;
    };
    for (const auto& e : layout.stretch_ends) {
        if (e.name.empty()) continue;
        const auto a = G(e.at);
        const Box b = ink(e.name, f_st, true, a[0], a[1], e.right ? "rb" : "lb");
        if (!inside(b)) continue;
        texts.push_back({b, e.name});
        const Box core{b.x0 + 1, b.y0 + 1, b.x1 - 1, b.y1 - 1};
        for (const auto& t : layout.tracks)
            if (crosses(core, G(t.a), G(t.b))) {
                ++out.over_tracks;
                break;
            }
    }
    out.labels = texts.size();
    for (std::size_t i = 0; i < texts.size(); ++i) {
        for (std::size_t j = i + 1; j < texts.size(); ++j)
            if (texts[i].box.overlaps(texts[j].box)) {
                ++out.overlaps;
                if (out.pairs.size() < 16) out.pairs.push_back(texts[i].text + " / " + texts[j].text);
            }
        for (const auto& l : lamps)
            if (texts[i].box.overlaps(l, 1.0)) {
                ++out.over_lamps;
                break;
            }
    }
    return out;
}

} // namespace openrts::diagram

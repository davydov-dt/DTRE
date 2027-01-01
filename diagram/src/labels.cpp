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

// Each UTF-8 letter of a text in turn, until `letter` returns true.
template <class Letter>
bool any_letter(const std::string_view s, const Letter& letter) {
    for (std::size_t i = 0; i < s.size();) {
        const auto c = static_cast<unsigned char>(s[i]);
        const std::size_t n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : 4;
        if (letter(s.substr(i, std::min(n, s.size() - i)))) return true;
        i += n;
    }
    return false;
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
    any_letter(text, [&](const std::string_view ch) {
        const double g = glyph(ch);
        const bool digit = ch.size() == 1 && ch[0] >= '0' && ch[0] <= '9';
        w += bold && !digit ? g * 1.06 : g;
        return false;
    });
    return w;
}

bool has_descender(const std::string_view text) {
    return any_letter(text, [](const std::string_view ch) {
        return ch == "Д" || ch == "Ц" || ch == "Щ" || ch == "д" || ch == "ц" || ch == "щ" || ch == "у" || ch == "р" || ch == "ф" || ch == "(" || ch == ")" ||
               ch == "g" || ch == "j" || ch == "p" || ch == "q" || ch == "y" || ch == ",";
    });
}

double signal_head_px(const std::size_t lenses, const double unit) {
    const double r = std::clamp(unit * 0.22, 4.0, 7.0);
    const double step = 2 * r + 1.2;
    const double n = static_cast<double>(std::max<std::size_t>(lenses, 1));
    return unit * 0.2 + 2 * r + (n - 1) * step;
}

namespace {

std::size_t lens_count(const std::string& lenses, const SignalKind kind) {
    if (!lenses.empty()) {
        std::size_t count = 0;
        any_letter(lenses, [&](std::string_view) {
            ++count;
            return false;
        });
        return count;
    }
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
    w.signal_other_side.assign(sl.signals.size(), 0);
    // A line's labels on its side with no platform's bar near them
    // (labels_off_platforms; dispatchers 2026-12-24: an island's bar in a gap
    // of one row between its two tracks, the two tracks' labels on their
    // outer sides). A label at `row`, at s along the station, on the side `up`
    // (+1 over its line, -1 under) has a bar near it where a bar on that side
    // has its middle less than a row off the line (rows.cpp, place_platforms:
    // a side bar, or an island's in a gap of one row; in a gap of two the
    // island's bar stands in the middle, a row off each line, and the labels
    // keep their side, between the line and the bar) and the label
    // stands within 60 m of the bar's platform along the station;
    // it goes to the other side where that side has none, and where the gap
    // on that side has room: two lines one row apart never both put labels
    // into the gap between them (dispatchers 2026-12-24: tracks 5 and 6 of
    // Краснодар-1, 5's bar over it and 6's under it, their labels on one
    // another there). Where the next line on that side is one row away
    // beside the label (a unit of that row within 60 m of it) and would move
    // its own labels there too, at that place, neither does: each keeps its
    // labels on its bar's side (on their backing, draw.cpp).
    const auto bar_near = [&](const int row, const double s, const int up) {
        for (const auto& pp : w.platform_places) {
            if (!pp.placed || s < pp.s_lo - 60.0 || s > pp.s_hi + 60.0) continue;
            const bool on_side = up > 0 ? pp.y0 >= row - 1e-9 : pp.y1 <= row + 1e-9;
            if (on_side && std::abs((pp.y0 + pp.y1) / 2 - row) < 1.0 - 1e-9) return true;
        }
        return false;
    };
    const auto moves = [&](const int row, const double s, const int up) { return bar_near(row, s, up) && !bar_near(row, s, -up); };
    const auto line_at = [&](const int row, const double s) {
        for (const auto& u : w.units)
            if (u.row == row && s >= u.s_lo - 60.0 && s <= u.s_hi + 60.0) return true;
        return false;
    };
    const auto side_for = [&](const int row, const double s, const int up) {
        if (!w.labels_off_platforms || !moves(row, s, up)) return up;
        // The next row on the other side, its labels from side -up over to +up: into the same gap.
        if (const int next = row - up; line_at(next, s) && moves(next, s, -up)) return up;
        return -up;
    };
    // Signals: the head ahead of the mast, the name behind it; below the
    // track for +1, above for -1, an entry from the wrong track the other side
    // (and the other side again away from a platform's bar).
    for (std::uint32_t si = 0; si < sl.signals.size(); ++si) {
        const auto node = w.signal_node[si];
        if (node < 0 || w.signal_hidden[si]) continue;
        const auto& s = sl.signals[si];
        if (s.kind == SignalKind::block) continue; // not on the ДСП's console
        const int d = w.signal_dir[si];
        int side = d > 0 ? 1 : -1; // +1 below
        if (s.wrong_track) side = -side;
        const auto& n = w.nodes[static_cast<std::size_t>(node)];
        if (const int up = side_for(n.row, n.s, -side); up != -side) {
            side = -up;
            w.signal_other_side[si] = 1;
        }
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
        // A trap switch's plus is its dead end, whichever way of the track's that is.
        const auto trap = n.slice_node != none ? sl.nodes[n.slice_node].trap : std::uint8_t{0};
        const auto plus = first_step(n.ports[trap == 2 ? 2 : 1]);
        const auto minus = first_step(n.ports[trap == 2 ? 1 : 2]);
        const std::string number = trap != 0 ? n.number + "СС" : n.number; // SwitchGlyph::text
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
        const double wpx = text_width_em(number, true) * f_sw / arial;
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
        it.text = number;
        w.band_items.push_back(it);
    }
    // Track numbers: a variable each, over the longest level stretch of its track. A station may have two
    // tracks of one number (Успенская's 43, 44, 48-50: one of the yard's, one of the depot's): on the finished
    // drawing each that lies on a line of its own and meets the other nowhere has the number (Work::numbers).
    w.track_labels.clear();
    constexpr double own_track = 30.0; // metres, of the second one
    struct Stretch {
        double length = 0.0; // with a million for a level one: those first
        std::uint32_t edge = none;
    };
    std::vector<std::vector<Stretch>> best(sl.tracks.size()); // the longest first
    std::vector<std::uint32_t> meets(w.nodes.size()); // by node: the first of those its track's pieces join it to
    const auto root = [&](std::uint32_t v) {
        while (meets[v] != v) v = meets[v] = meets[meets[v]];
        return v;
    };
    for (std::uint32_t e = 0; e < w.edges.size(); ++e) {
        const auto& E = w.edges[e];
        if (E.track < 0) continue;
        const auto L = w.low(E), H = w.high(E);
        // A level piece between its ends first.
        const bool level = w.nodes[L].row == E.home && w.nodes[H].row == E.home;
        if (E.length > 0.0) best[static_cast<std::size_t>(E.track)].push_back({E.length + (level ? 1e6 : 0.0), e});
    }
    std::vector<std::pair<std::size_t, std::uint32_t>> labelled; // by the slice's track: the edges with its number
    for (std::size_t t = 0; t < sl.tracks.size(); ++t) {
        auto& list = best[t];
        if (list.empty()) continue;
        std::stable_sort(list.begin(), list.end(), [](const Stretch& a, const Stretch& b) { return a.length > b.length; });
        labelled.emplace_back(t, list.front().edge);
        if (w.numbers == Work::Numbers::one) continue;
        const std::size_t first = labelled.size() - 1;
        const auto unit = [&](const std::uint32_t e) { return w.edges[e].run == none ? -1 : w.runs[w.edges[e].run].unit; };
        if (std::all_of(list.begin(), list.end(), [&](const Stretch& x) { return unit(x.edge) == unit(list.front().edge); })) continue;
        for (std::uint32_t v = 0; v < meets.size(); ++v) meets[v] = v;
        for (const auto& x : list) meets[root(w.edges[x.edge].a)] = root(w.edges[x.edge].b);
        for (const auto& x : list) {
            if (w.edges[x.edge].length < own_track || unit(x.edge) < 0 || (x.length < 1e6 && w.numbers == Work::Numbers::level)) continue;
            if (std::none_of(labelled.begin() + static_cast<std::ptrdiff_t>(first), labelled.end(), [&](const auto& l) {
                    return unit(l.second) == unit(x.edge) || root(w.edges[l.second].a) == root(w.edges[x.edge].a);
                }))
                labelled.emplace_back(t, x.edge);
        }
    }
    for (const auto& [t, edge] : labelled) {
        const auto& E = w.edges[edge];
        Work::TrackLabel tl;
        tl.track = static_cast<int>(t);
        tl.left = w.low(E);
        tl.right = w.high(E);
        tl.row = E.home;
        tl.text = t < w.label_edits_track.size() && !w.label_edits_track[t].empty() ? w.label_edits_track[t] : sl.tracks[t].number;
        tl.width = text_width_em(tl.text, true) * f_track / arial / UX;
        tl.var = static_cast<std::uint32_t>(w.nodes.size() + w.bend_count + w.track_labels.size());
        tl.below = side_for(tl.row, (w.nodes[tl.left].s + w.nodes[tl.right].s) / 2, +1) < 0;
        w.track_labels.push_back(tl);
    }
    for (const auto& tl : w.track_labels) {
        BandItem it;
        it.var = tl.var;
        it.lo = -tl.width / 2 - pad;
        it.hi = tl.width / 2 + pad;
        it.band = tl.below ? tl.row - 1 : tl.row;
        it.half = spaced ? (tl.below ? +1 : -1) : 0; // over its track's line (under it)
        it.s = (w.nodes[tl.left].s + w.nodes[tl.right].s) / 2;
        it.text = tl.text;
        w.band_items.push_back(it);
    }
    // A console's own layout: the tracks' diagonals take their room in the
    // bands they cross, half a band at a time, so that no signal's head or
    // name, no switch's or track's number lies over one (Власово: М4's head
    // over the crossover into switch 4). Owner -2: a track, kept from the
    // labels only (columns.cpp), never from another track.
    if (spaced) {
        const auto put = [&](const std::uint32_t var, const double x0, const int r0, const int r1, const double s) {
            const int d = r1 > r0 ? 1 : -1;
            for (int k = 0; k < std::abs(r1 - r0); ++k) {
                const int band = std::min(r0 + k * d, r0 + (k + 1) * d);
                // Where it meets the band's lower row and its upper row.
                const double at_lower = d > 0 ? x0 + k : x0 + k + 1;
                const double at_upper = d > 0 ? x0 + k + 1 : x0 + k;
                const double mid = (at_lower + at_upper) / 2;
                for (const int part : {-1, +1}) {
                    BandItem it;
                    it.var = var;
                    it.band = band;
                    it.half = part;
                    const double a = part < 0 ? at_lower : mid, b = part < 0 ? mid : at_upper;
                    it.lo = std::min(a, b) - pad;
                    it.hi = std::max(a, b) + pad;
                    it.s = s + 0.001 * k;
                    it.owner = -2;
                    w.band_items.push_back(it);
                }
            }
        };
        for (const auto& E : w.edges) {
            if (E.a == E.b) continue;
            const auto L = w.low(E), H = w.high(E);
            const int rl = w.nodes[L].row, rh = w.nodes[H].row;
            if (E.bend != none) {
                put(E.bend, 0.0, rl, rh, E.bend_s);
                continue;
            }
            if (rl != E.home) put(L, 0.0, rl, E.home, w.nodes[L].s);
            if (rh != E.home) put(H, -std::abs(rh - E.home), E.home, rh, w.nodes[H].s);
        }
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
        if (ends_access(w, v)) {
            // Past the track's end, by its level (build.cpp).
            it.half = -1;
            if (names_two(w, v)) {
                it.half = 0;
                --it.band;
            }
            const double from = access_columns + 0.25, to = from + wpx / UX + pad;
            it.lo = key.second < 0 ? -to : access_columns;
            it.hi = key.second < 0 ? -access_columns : to;
            w.band_items.push_back(it);
            continue;
        }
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

std::string signal_label_id(const SignalGlyph& s) {
    return "s" + s.name + "@" + std::to_string(std::llround(s.at.x * 1000)) + "," + std::to_string(std::llround(s.at.y * 1000));
}

std::string switch_label_id(const SwitchGlyph& s) {
    return "w" + s.number + "@" + std::to_string(std::llround(s.at.x * 1000)) + "," + std::to_string(std::llround(s.at.y * 1000));
}

std::string track_label_id(const Label& l) {
    return "t" + l.section + "|" + l.text + "@" + std::to_string(std::llround(l.at.y * 1000));
}

} // namespace detail

namespace {

// count_labels; `who`: each overlapping pair by its labels' names (overlapping_labels: only these,
// no texts over lines counted then); `on_lamps`: each text over lamps, by its name, with `who` only.
LabelCount count_texts(const Layout& layout, const LabelView& view, std::vector<std::pair<std::string, std::string>>* who,
                       std::vector<std::string>* on_lamps = nullptr) {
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
        std::string id; // overlapping_labels
    };
    std::vector<Text> texts;
    std::vector<Box> lamps, masts;
    const auto inside = [&](const Box& b) { return b.x1 >= 0 && b.x0 <= view.width && b.y1 >= 0 && b.y0 <= view.height; };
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
    // The tracks' lines in the window, the ones well off a box passed by.
    struct Line {
        std::array<double, 2> p, q;
    };
    std::vector<Line> lines;
    lines.reserve(layout.tracks.size());
    for (const auto& t : layout.tracks) lines.push_back({G(t.a), G(t.b)});
    const auto over = [&](const Box& core) {
        if (who) return false;
        constexpr double apart = 1e-3;
        for (const auto& l : lines) {
            if (std::max(l.p[0], l.q[0]) < core.x0 - apart || std::min(l.p[0], l.q[0]) > core.x1 + apart || std::max(l.p[1], l.q[1]) < core.y0 - apart ||
                std::min(l.p[1], l.q[1]) > core.y1 + apart)
                continue;
            if (crosses(core, l.p, l.q)) return true;
        }
        return false;
    };
    // A label over a track's line (its core: a line along its edge is not over it).
    std::size_t on_tracks = 0;
    const auto on_track = [&](const Box& b) {
        const Box core{b.x0 + 1.5, b.y0 + 1.5, b.x1 - 1.5, b.y1 - 1.5};
        if (core.x0 >= core.x1 || core.y0 >= core.y1) return;
        if (over(core)) ++on_tracks;
    };
    // Switch numbers, as draw.cpp slides them along their plus way while they clash.
    std::vector<Box> placed;
    for (const auto& s : layout.switches) {
        const auto at = G(s.at);
        const auto plus = G(s.plus);
        const auto minus = G(layout.number_away_from(s));
        const double lp = std::max(1e-6, std::hypot(plus[0] - at[0], plus[1] - at[1]));
        const double ux = (plus[0] - at[0]) / lp, uy = (plus[1] - at[1]) / lp;
        double nx = -uy, ny = ux;
        if (nx * (minus[0] - at[0]) + ny * (minus[1] - at[1]) > 0) {
            nx = -nx;
            ny = -ny;
        }
        const double off = std::max(5.0, U * 0.26);
        const auto number = s.text();
        const double wpx = detail::text_width_em(number, true) * f_sw / arial;
        const double cap = f_sw * 0.62;
        const double reach = std::abs(nx) * wpx / 2 + std::abs(ny) * cap / 2 + 3.0;
        double from = s.stroke_from, to = s.stroke_to;
        const double sd = s.other_side ? -1.0 : 1.0; // mirrored through the point
        for (int attempt = 0; attempt < 3; ++attempt) {
            const double cx = at[0] + sd * (ux * (U * (from + to) * 0.5) + nx * (off + reach));
            const double cy = at[1] + sd * (uy * (U * (from + to) * 0.5) + ny * (off + reach));
            const Box nb{cx - wpx / 2 - 2, cy - cap / 2 - 2, cx + wpx / 2 + 2, cy + cap / 2 + 2};
            bool clash = false;
            for (const auto& b : placed) clash = clash || b.overlaps(nb, 0.0);
            if (!clash) break;
            from += 0.75f;
            to += 0.75f;
        }
        const double mx = at[0] + sd * (ux * (U * (from + to) * 0.5) + nx * off + nx * reach);
        const double my = at[1] + sd * (uy * (U * (from + to) * 0.5) + ny * off + ny * reach);
        const Box tb = ink(number, f_sw, true, mx, my, "mm");
        const double size_y = f_sw;
        placed.push_back({mx - wpx / 2, my - size_y / 2, mx + wpx / 2, my + size_y / 2});
        if (view.switch_numbers && inside(tb)) {
            texts.push_back({tb, number, who ? detail::switch_label_id(s) : std::string{}});
            on_track(tb);
        }
    }
    // Signals (the ДСП's console: no block signals).
    const double r_l = std::clamp(U * 0.22, 4.0, 7.0);
    for (const auto& s : layout.signals) {
        if (s.kind == SignalKind::block) continue;
        const auto base = G(s.at);
        int side = s.dir > 0 ? 1 : -1;
        if (s.wrong_track) side = -side;
        if (s.other_side) side = -side;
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
        masts.push_back({base[0] - 1.0, std::min(base[1], sy), base[0] + 1.0, std::max(base[1], sy)});
        if (inside(head)) on_track(head);
        Box nb;
        if (s.name_ahead) nb = ink(s.name, f_sig, false, (d > 0 ? head.x1 : head.x0) + d * 4, sy, d > 0 ? "lm" : "rm");
        else nb = ink(s.name, f_sig, false, base[0] - d * 4, sy, d > 0 ? "rm" : "lm");
        if (inside(nb)) {
            texts.push_back({nb, s.name, who ? detail::signal_label_id(s) : std::string{}});
            on_track(nb);
        }
    }
    for (const auto& l : layout.track_labels) {
        const double f = l.small ? picked(std::clamp(U * 0.58, 13.0, 17.0) * arial, true) : f_track;
        const auto p = G(l.at);
        const Box b = l.below ? ink(l.text, f, true, p[0], p[1] + LW / 2 + 3, "mt") : ink(l.text, f, true, p[0], p[1] - LW / 2 - 3, "mb");
        if (inside(b)) {
            texts.push_back({b, l.text, who ? detail::track_label_id(l) : std::string{}});
            on_track(b);
        }
    }
    for (const auto& l : layout.section_labels) {
        const auto p = G(l.at);
        const Box b = ink(l.text.empty() ? l.section : l.text, f_sec, false, p[0], p[1], "mm");
        if (inside(b)) texts.push_back({b, l.text.empty() ? l.section : l.text, "c" + l.section});
    }
    for (const auto& e : layout.stretch_ends) {
        if (e.name.empty()) continue;
        const auto a = G(e.at);
        const Box b = ink(e.name, f_st, true, a[0], a[1], e.right ? "rb" : "lb");
        if (!inside(b)) continue;
        texts.push_back({b, e.name, "e" + e.name});
        const Box core{b.x0 + 1, b.y0 + 1, b.x1 - 1, b.y1 - 1};
        if (over(core)) ++out.over_tracks;
    }
    out.labels = texts.size();
    out.on_tracks = on_tracks;
    const auto grid = [&](const Box& b) { return std::array<double, 4>{(b.x0 - ox) / UX, (oy - b.y1) / UY, (b.x1 - ox) / UX, (oy - b.y0) / UY}; };
    for (const auto& t : texts) out.boxes.push_back(grid(t.box));
    for (const auto& b : lamps) out.boxes.push_back(grid(b));
    for (const auto& b : masts) out.boxes.push_back(grid(b));
    for (std::size_t i = 0; i < texts.size(); ++i) {
        for (std::size_t j = i + 1; j < texts.size(); ++j)
            if (texts[i].box.overlaps(texts[j].box)) {
                ++out.overlaps;
                if (out.pairs.size() < 16) out.pairs.push_back(texts[i].text + " / " + texts[j].text);
                if (who) who->emplace_back(texts[i].id, texts[j].id);
            }
        for (const auto& l : lamps)
            if (texts[i].box.overlaps(l, 1.0)) {
                ++out.over_lamps;
                if (on_lamps) on_lamps->push_back(texts[i].id);
                break;
            }
    }
    return out;
}

} // namespace

LabelCount count_labels(const Layout& layout, const LabelView& view) { return count_texts(layout, view, nullptr); }

namespace detail {

std::vector<std::pair<std::string, std::string>> overlapping_labels(const Layout& layout, const LabelView& view) {
    std::vector<std::pair<std::string, std::string>> who;
    (void)count_texts(layout, view, &who);
    return who;
}

std::vector<std::string> labels_over_lamps(const Layout& layout, const LabelView& view) {
    std::vector<std::pair<std::string, std::string>> who;
    std::vector<std::string> on_lamps;
    (void)count_texts(layout, view, &who, &on_lamps);
    return on_lamps;
}

} // namespace detail

} // namespace openrts::diagram

// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The labels (builder.hpp): their room on the grid while the columns are
// found (signals' heads and names, track numbers, switch numbers, the
// neighbours' names as the console's drawing puts them, at 100 %), and the
// count of overlapping labels on a finished layout. Arial's advance widths
// stand for the fonts (draw.cpp loads Arial; its ImGui size is 1.117 em).

#include "builder_work.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <string>
#include <utility>

namespace openrts::diagram {
namespace {

constexpr double arial = 1.117;

// A letter of one byte or two as its number, any other past them all.
std::size_t letter_code(const std::string_view ch) {
    const auto byte = [&](const std::size_t i) { return static_cast<std::size_t>(static_cast<unsigned char>(ch[i])); };
    if (ch.size() == 1 && byte(0) < 0x80) return byte(0);
    if (ch.size() == 2 && byte(0) >= 0xC2 && byte(0) < 0xE0 && (byte(1) & 0xC0) == 0x80) return ((byte(0) & 0x1F) << 6) | (byte(1) & 0x3F);
    return static_cast<std::size_t>(-1);
}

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
    const auto one = [](const std::string_view letter) {
        if (letter.size() == 1 && letter[0] >= '0' && letter[0] <= '9') return 0.556;
        if (const auto it = table.find(letter); it != table.end()) return it->second;
        if (letter.size() == 1 && letter[0] >= 'a' && letter[0] <= 'z') return 0.5;
        return 0.65;
    };
    // The letters of one byte and of two, every one the names are written with, found once.
    static const auto quick = [&] {
        std::array<double, 0x800> q{};
        for (unsigned c = 0; c < q.size(); ++c) {
            const char bytes[2] = {static_cast<char>(c < 0x80 ? c : 0xC0 | (c >> 6)), static_cast<char>(0x80 | (c & 0x3F))};
            q[c] = one({bytes, c < 0x80 ? std::size_t{1} : std::size_t{2}});
        }
        return q;
    }();
    if (const auto c = letter_code(ch); c < quick.size()) return quick[c];
    return one(ch);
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

using Box = detail::LabelBox;

// The ink of a text (its width, a letter of it under the line) drawn at x, y with an anchor as draw.cpp's text().
Box ink(const double em, const bool descends, const double size, const double x, const double y, const char* anchor) {
    const double wpx = em * size / arial;
    double left = x, top = y;
    if (anchor[0] == 'm') left -= wpx / 2;
    else if (anchor[0] == 'r') left -= wpx;
    if (anchor[1] == 'm') top -= size / 2;
    else if (anchor[1] == 'b') top -= size;
    const double bottom = top + size * (descends ? 0.95 : 0.81);
    return {left + 0.5, top + size * 0.17, left + wpx - 0.5, bottom};
}

} // namespace

namespace detail {

Report::Effort& effort() {
    thread_local Report::Effort here;
    return here;
}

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
    const auto low = [](const std::string_view ch) {
        return ch == "Д" || ch == "Ц" || ch == "Щ" || ch == "д" || ch == "ц" || ch == "щ" || ch == "у" || ch == "р" || ch == "ф" || ch == "(" || ch == ")" ||
               ch == "g" || ch == "j" || ch == "p" || ch == "q" || ch == "y" || ch == ",";
    };
    static const auto quick = [&] { // as glyph()'s
        std::array<char, 0x800> q{};
        for (unsigned c = 0; c < q.size(); ++c) {
            const char bytes[2] = {static_cast<char>(c < 0x80 ? c : 0xC0 | (c >> 6)), static_cast<char>(0x80 | (c & 0x3F))};
            q[c] = low({bytes, c < 0x80 ? std::size_t{1} : std::size_t{2}}) ? 1 : 0;
        }
        return q;
    }();
    return any_letter(text, [&](const std::string_view ch) {
        const auto c = letter_code(ch);
        return c < quick.size() ? quick[c] != 0 : low(ch);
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
    std::vector<char> stub(w.edges.size(), 0); // a trap switch's dead end: too short on the drawing for its number
    for (std::uint32_t v = 0; v < w.nodes.size(); ++v)
        if (const auto e = w.trap_stub(v); e != none) stub[e] = 1;
    for (std::uint32_t e = 0; e < w.edges.size(); ++e) {
        const auto& E = w.edges[e];
        if (E.track < 0 || stub[e] != 0) continue;
        const auto L = w.low(E), H = w.high(E);
        // A level piece between its ends first; last one off the track's row, by the switch it comes from (LowThroat).
        const bool low = w.nodes[L].low && w.nodes[H].low, level = w.nodes[L].row == E.home && w.nodes[H].row == E.home;
        if (E.length > 0.0) best[static_cast<std::size_t>(E.track)].push_back({low ? 1e-3 * E.length : E.length + (level ? 1e6 : 0.0), e});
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
        tl.row = w.nodes[tl.left].low ? w.nodes[tl.right].row : E.home;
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
            if (rl != E.home && !turn_arc(w, L)) put(L, 0.0, rl, E.home, w.nodes[L].s);
            if (rh != E.home && !turn_arc(w, H)) put(H, -std::abs(rh - E.home), E.home, rh, w.nodes[H].s);
        }
        // A line's turn back: its arc, where it passes the labels' heights.
        for (std::uint32_t v = 0; v < w.nodes.size(); ++v) {
            const auto arc = turn_arc(w, v);
            if (!arc) continue;
            for (int band = arc->below; band < arc->above; ++band)
                for (const int part : {-1, +1}) {
                    const double one = arc->side * arc->off(band + (part < 0 ? 0.15 : 0.5)), other = arc->side * arc->off(band + (part < 0 ? 0.5 : 0.85));
                    BandItem it;
                    it.var = v;
                    it.band = band;
                    it.half = part;
                    it.lo = std::min(one, other) - pad;
                    it.hi = std::max(one, other) + pad;
                    it.s = w.nodes[v].s;
                    it.owner = -2;
                    w.band_items.push_back(it);
                }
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

namespace detail {

std::size_t LabelBoard::Shelves::row(const double y) const {
    const double at = (y - low) / height;
    return !(at > 0.0) ? 0 : at >= static_cast<double>(rows - 1) ? rows - 1 : static_cast<std::size_t>(at);
}

LabelBoard::LabelBoard(const Layout& layout, const LabelView& view) : layout_(&layout), view_(view) {
    const std::array<double, 4> v = view.view.value_or(std::array<double, 4>{layout.view[0], layout.view[1], layout.view[2], layout.view[3]});
    const double vx = v[2] - v[0], vy = v[3] - v[1];
    const double xscale = view.xscale > 0.0 ? view.xscale : 1.0;
    // The drawing's unit (draw.cpp: the lamps and the texts by it), the columns and the rows apart.
    const double U = std::min(view.width / (vx * xscale), view.height / (vy * view.yscale));
    u_ = U;
    ux_ = U * xscale;
    uy_ = U * view.yscale;
    ox_ = (view.width - vx * ux_) / 2 - v[0] * ux_;
    oy_ = view.height / 2 + (v[1] + v[3]) / 2 * uy_;
    lw_ = std::clamp(U * 0.2, 3.0, 8.0);
    f_track_ = picked(std::clamp(U * 0.72, 14.0, 22.0) * arial, true);
    f_small_ = picked(std::clamp(U * 0.58, 13.0, 17.0) * arial, true);
    f_sig_ = picked(std::clamp(U * 0.58, 13.0, 17.0) * arial, false);
    f_sw_ = picked(std::clamp(U * 0.58, 13.0, 17.0) * arial, true);
    f_sec_ = picked(std::clamp(U * 0.5, 13.0, 15.0) * arial, false);
    f_st_ = picked(std::clamp(U * 0.75, 15.0, 21.0) * arial, true);
    const auto size_of = [](const std::string_view text, const bool bold) { return Size{text_width_em(text, bold), has_descender(text)}; };
    for (const auto& s : layout.signals) {
        signals_.push_back(s.kind == SignalKind::block ? Size{} : size_of(s.name, false));
        lenses_.push_back(s.kind == SignalKind::block ? 0 : std::max<std::size_t>(1, lens_count(s.lenses, s.kind)));
    }
    for (const auto& l : layout.track_labels) track_labels_.push_back(size_of(l.text, true));
    for (const auto& l : layout.section_labels) section_labels_.push_back(size_of(l.text.empty() ? l.section : l.text, false));
    for (const auto& e : layout.stretch_ends) stretch_ends_.push_back(size_of(e.name, true));
}

bool LabelBoard::inside(const Box& b) const { return b.x1 >= 0 && b.x0 <= view_.width && b.y1 >= 0 && b.y0 <= view_.height; }

// A track's line through a box.
bool LabelBoard::over_a_line(const Box& core) {
    constexpr double apart = 1e-3;
    if (!lines_ready_) {
        lines_ready_ = true;
        std::vector<Line> lines;
        lines.reserve(layout_->tracks.size());
        double lo = 1e300, hi = -1e300;
        for (const auto& t : layout_->tracks) {
            lines.push_back({grid(t.a), grid(t.b)});
            lo = std::min({lo, lines.back().p[1], lines.back().q[1]});
            hi = std::max({hi, lines.back().p[1], lines.back().q[1]});
        }
        line_shelves_ = {lo, std::max(uy_, 1e-9), 1};
        if (hi > lo) line_shelves_.rows = static_cast<std::size_t>(std::clamp((hi - lo) / line_shelves_.height + 1.0, 1.0, 4096.0));
        const auto rows = [&](const Line& l) {
            return std::pair{line_shelves_.row(std::min(l.p[1], l.q[1])), line_shelves_.row(std::max(l.p[1], l.q[1]))};
        };
        first_line_.assign(line_shelves_.rows + 1, 0);
        for (const auto& l : lines)
            for (auto [r, last] = rows(l); r <= last; ++r) ++first_line_[r + 1];
        for (std::size_t r = 0; r < line_shelves_.rows; ++r) first_line_[r + 1] += first_line_[r];
        lines_.resize(first_line_.back());
        std::vector<std::uint32_t> at(first_line_.begin(), first_line_.end() - 1);
        for (const auto& l : lines)
            for (auto [r, last] = rows(l); r <= last; ++r) lines_[at[r]++] = l;
    }
    // A segment through a box (Liang-Barsky).
    const auto crosses = [](const Box& b, const std::array<double, 2>& p, const std::array<double, 2>& q) {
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
    // The ones well off the box passed by.
    for (std::size_t k = first_line_[line_shelves_.row(core.y0 - apart)], end = first_line_[line_shelves_.row(core.y1 + apart) + 1]; k < end; ++k) {
        const auto& l = lines_[k];
        if (std::max(l.p[0], l.q[0]) < core.x0 - apart || std::min(l.p[0], l.q[0]) > core.x1 + apart || std::max(l.p[1], l.q[1]) < core.y0 - apart ||
            std::min(l.p[1], l.q[1]) > core.y1 + apart)
            continue;
        if (crosses(core, l.p, l.q)) return true;
    }
    return false;
}

LabelBox LabelBoard::track_box(const Label& l, const Size& size, const double x) const {
    const double f = l.small ? f_small_ : f_track_;
    const auto p = grid({x, l.at.y});
    return l.below ? ink(size.em, size.descends, f, p[0], p[1] + lw_ / 2 + 3, "mt") : ink(size.em, size.descends, f, p[0], p[1] - lw_ / 2 - 3, "mb");
}

LabelBox LabelBoard::end_box(const StretchEnd& e, const Size& size) const {
    const auto a = grid(e.at);
    return ink(size.em, size.descends, f_st_, a[0], a[1], e.right ? "rb" : "lb");
}

void LabelBoard::read(const bool switches, const bool tracks) {
    const Layout& layout = *layout_;
    const double U = u_, LW = lw_;
    effort().labels += (switches ? layout.switches.size() : 0) + layout.signals.size() + layout.track_labels.size() + layout.section_labels.size() + layout.stretch_ends.size();
    count_ = {};
    texts_.clear();
    lamps_.clear();
    masts_.clear();
    // A label over a track's line (its core: a line along its edge is not over it).
    const auto on_track = [&](const Box& b) {
        if (!tracks) return;
        const Box core{b.x0 + 1.5, b.y0 + 1.5, b.x1 - 1.5, b.y1 - 1.5};
        if (core.x0 >= core.x1 || core.y0 >= core.y1) return;
        if (over_a_line(core)) ++count_.on_tracks;
    };
    // Switch numbers, as draw.cpp slides them along their plus way while they clash.
    if (switches) {
        const double off = std::max(5.0, U * 0.26);
        const double cap = f_sw_ * 0.62;
        if (switches_.size() != layout.switches.size()) {
            switches_.clear();
            for (const auto& s : layout.switches) {
                SwitchPlace p;
                p.at = grid(s.at);
                const auto plus = grid(s.plus);
                p.minus = grid(layout.number_away_from(s));
                p.lp = std::max(1e-6, std::hypot(plus[0] - p.at[0], plus[1] - p.at[1]));
                p.ux = (plus[0] - p.at[0]) / p.lp;
                p.uy = (plus[1] - p.at[1]) / p.lp;
                p.nx = -p.uy;
                p.ny = p.ux;
                if (p.nx * (p.minus[0] - p.at[0]) + p.ny * (p.minus[1] - p.at[1]) > 0) {
                    p.nx = -p.nx;
                    p.ny = -p.ny;
                }
                const auto number = s.text();
                p.size = {text_width_em(number, true), has_descender(number)};
                p.wpx = p.size.em * f_sw_ / arial;
                p.reach = std::abs(p.nx) * p.wpx / 2 + std::abs(p.ny) * cap / 2 + 3.0;
                switches_.push_back(p);
            }
        }
        // The window's shelves, and one past it on each side: what lies farther out goes there.
        const Shelves shelves{-uy_, std::max(uy_, 1e-9), static_cast<std::size_t>(std::clamp(view_.height / std::max(uy_, 1e-9) + 3.0, 1.0, 4096.0))};
        placed_.resize(shelves.rows);
        for (auto& p : placed_) p.clear();
        for (std::size_t i = 0; i < layout.switches.size(); ++i) {
            const auto& s = layout.switches[i];
            const auto& p = switches_[i];
            const auto& at = p.at;
            const auto& minus = p.minus;
            const double ux = p.ux, uy = p.uy, wpx = p.wpx, reach = p.reach;
            double nx = p.nx, ny = p.ny;
            double from = s.stroke_from, to = s.stroke_to;
            if (s.between) {
                nx = -nx;
                ny = -ny;
                const double lm = std::max(1e-6, std::hypot(minus[0] - at[0], minus[1] - at[1]));
                const double clear = SwitchGlyph::clear_of_minus({ux, uy}, {(minus[0] - at[0]) / lm, (minus[1] - at[1]) / lm}, off + reach, {wpx / 2 + 5.0, cap / 2 + 5.0}) / U;
                const double more = std::max(0.0, clear - (from + to) * 0.5);
                from += more;
                to += more;
            }
            const double sd = s.other_side ? -1.0 : 1.0; // mirrored through the point
            for (int attempt = 0; attempt < 3; ++attempt) {
                const double cx = at[0] + sd * (ux * (U * (from + to) * 0.5) + nx * (off + reach));
                const double cy = at[1] + sd * (uy * (U * (from + to) * 0.5) + ny * (off + reach));
                const Box nb{cx - wpx / 2 - 2, cy - cap / 2 - 2, cx + wpx / 2 + 2, cy + cap / 2 + 2};
                bool clash = false;
                for (std::size_t r = shelves.row(nb.y0), last = shelves.row(nb.y1); r <= last && !clash; ++r)
                    clash = std::any_of(placed_[r].begin(), placed_[r].end(), [&](const Box& b) { return b.overlaps(nb, 0.0); });
                if (!clash) break;
                from += 0.75f;
                to += 0.75f;
            }
            if (s.between && U * (from + to) * 0.5 > p.lp) ++count_.past_branch;
            const double mx = at[0] + sd * (ux * (U * (from + to) * 0.5) + nx * off + nx * reach);
            const double my = at[1] + sd * (uy * (U * (from + to) * 0.5) + ny * off + ny * reach);
            const Box tb = ink(p.size.em, p.size.descends, f_sw_, mx, my, "mm");
            const double size_y = f_sw_;
            const Box stands{mx - wpx / 2, my - size_y / 2, mx + wpx / 2, my + size_y / 2};
            for (std::size_t r = shelves.row(stands.y0), last = shelves.row(stands.y1); r <= last; ++r) placed_[r].push_back(stands);
            if (view_.switch_numbers && inside(tb)) {
                texts_.push_back({tb, switch_number, static_cast<std::uint32_t>(i)});
                on_track(tb);
            }
        }
    }
    // Signals (the ДСП's console: no block signals).
    const double r_l = std::clamp(U * 0.22, 4.0, 7.0);
    for (std::size_t i = 0; i < layout.signals.size(); ++i) {
        const auto& s = layout.signals[i];
        if (s.kind == SignalKind::block) continue;
        const auto base = grid(s.at);
        int side = s.dir > 0 ? 1 : -1;
        if (s.wrong_track) side = -side;
        if (s.other_side) side = -side;
        const double d = s.dir;
        const double r = r_l * (s.kind == SignalKind::shunt ? 0.9 : 1.0);
        const double sy = base[1] + side * (LW / 2 + U * 0.62);
        const double arm = U * 0.2;
        const std::size_t n = lenses_[i];
        const double step = 2 * r + 1.2;
        const double c0 = base[0] + d * (arm + r);
        const double c1 = base[0] + d * (arm + r + static_cast<double>(n - 1) * step);
        const Box head{std::min(c0, c1) - r, sy - r, std::max(c0, c1) + r, sy + r};
        lamps_.push_back(head);
        masts_.push_back({base[0] - 1.0, std::min(base[1], sy), base[0] + 1.0, std::max(base[1], sy)});
        if (inside(head)) on_track(head);
        const auto& size = signals_[i];
        Box nb;
        if (s.name_ahead) nb = ink(size.em, size.descends, f_sig_, (d > 0 ? head.x1 : head.x0) + d * 4, sy, d > 0 ? "lm" : "rm");
        else nb = ink(size.em, size.descends, f_sig_, base[0] - d * 4, sy, d > 0 ? "rm" : "lm");
        if (inside(nb)) {
            texts_.push_back({nb, signal_name, static_cast<std::uint32_t>(i)});
            on_track(nb);
        }
    }
    for (std::size_t i = 0; i < layout.track_labels.size(); ++i) {
        const Box b = track_box(layout.track_labels[i], track_labels_[i], layout.track_labels[i].at.x);
        if (inside(b)) {
            texts_.push_back({b, track_number, static_cast<std::uint32_t>(i)});
            on_track(b);
        }
    }
    for (std::size_t i = 0; i < layout.section_labels.size(); ++i) {
        const auto p = grid(layout.section_labels[i].at);
        const Box b = ink(section_labels_[i].em, section_labels_[i].descends, f_sec_, p[0], p[1], "mm");
        if (inside(b)) texts_.push_back({b, section_name, static_cast<std::uint32_t>(i)});
    }
    for (std::size_t i = 0; i < layout.stretch_ends.size(); ++i) {
        const auto& e = layout.stretch_ends[i];
        if (e.name.empty()) continue;
        const Box b = end_box(e, stretch_ends_[i]);
        if (!inside(b)) continue;
        texts_.push_back({b, end_name, static_cast<std::uint32_t>(i)});
        if (tracks && over_a_line({b.x0 + 1, b.y0 + 1, b.x1 - 1, b.y1 - 1})) ++count_.over_tracks;
    }
}

// The texts over one another and over the lamps: each looked for among those by its height.
void LabelBoard::find_pairs() {
    pairs_.clear();
    on_lamps_.clear();
    const auto by_foot = [](const auto& of) { return [&of](const std::uint32_t a, const std::uint32_t b) { return of(a) < of(b); }; };
    by_height_.resize(texts_.size());
    for (std::uint32_t i = 0; i < by_height_.size(); ++i) by_height_[i] = i;
    const auto text_foot = [&](const std::uint32_t i) { return texts_[i].box.y0; };
    std::sort(by_height_.begin(), by_height_.end(), by_foot(text_foot));
    for (std::size_t a = 0; a < by_height_.size(); ++a) {
        const auto& box = texts_[by_height_[a]].box;
        for (std::size_t b = a + 1; b < by_height_.size() && box.y1 - texts_[by_height_[b]].box.y0 > 0.5; ++b)
            if (box.overlaps(texts_[by_height_[b]].box)) pairs_.emplace_back(std::min(by_height_[a], by_height_[b]), std::max(by_height_[a], by_height_[b]));
    }
    std::sort(pairs_.begin(), pairs_.end());
    count_.overlaps = pairs_.size();
    by_height_.resize(lamps_.size());
    for (std::uint32_t i = 0; i < by_height_.size(); ++i) by_height_[i] = i;
    const auto lamp_foot = [&](const std::uint32_t i) { return lamps_[i].y0; };
    std::sort(by_height_.begin(), by_height_.end(), by_foot(lamp_foot));
    double tallest = 0.0;
    for (const auto& l : lamps_) tallest = std::max(tallest, l.y1 - l.y0);
    for (std::uint32_t i = 0; i < texts_.size(); ++i) {
        const auto& box = texts_[i].box;
        auto it = std::partition_point(by_height_.begin(), by_height_.end(), [&](const std::uint32_t l) { return lamps_[l].y0 < box.y0 - tallest - 1.0; });
        for (; it != by_height_.end() && lamps_[*it].y0 < box.y1; ++it)
            if (box.overlaps(lamps_[*it], 1.0)) {
                on_lamps_.push_back(i);
                break;
            }
    }
    count_.over_lamps = on_lamps_.size();
}

LabelBoard::Count LabelBoard::count(const bool tracks) {
    read(view_.switch_numbers, tracks);
    find_pairs();
    return count_;
}

std::string LabelBoard::text_of(const Text& t) const {
    switch (static_cast<Kind>(t.kind)) {
    case switch_number: return layout_->switches[t.index].text();
    case signal_name: return layout_->signals[t.index].name;
    case track_number: return layout_->track_labels[t.index].text;
    case section_name: return layout_->section_labels[t.index].text.empty() ? layout_->section_labels[t.index].section : layout_->section_labels[t.index].text;
    case end_name: return layout_->stretch_ends[t.index].name;
    }
    return {};
}

std::string LabelBoard::name_of(const Text& t) const {
    switch (static_cast<Kind>(t.kind)) {
    case switch_number: return switch_label_id(layout_->switches[t.index]);
    case signal_name: return signal_label_id(layout_->signals[t.index]);
    case track_number: return track_label_id(layout_->track_labels[t.index]);
    case section_name: return "c" + layout_->section_labels[t.index].section;
    case end_name: return "e" + layout_->stretch_ends[t.index].name;
    }
    return {};
}

std::vector<std::pair<std::string, std::string>> LabelBoard::pairs() const {
    std::vector<std::pair<std::string, std::string>> who;
    for (const auto& [a, b] : pairs_) who.emplace_back(name_of(texts_[a]), name_of(texts_[b]));
    return who;
}

std::vector<std::string> LabelBoard::over_lamps() const {
    std::vector<std::string> who;
    for (const auto i : on_lamps_) who.push_back(name_of(texts_[i]));
    return who;
}

std::vector<std::string> LabelBoard::pair_texts() const {
    std::vector<std::string> out;
    for (std::size_t k = 0; k < pairs_.size() && k < 16; ++k) out.push_back(text_of(texts_[pairs_[k].first]) + " / " + text_of(texts_[pairs_[k].second]));
    return out;
}

bool LabelBoard::room_for(const StretchEnd& end, const bool tracks) {
    if (end.name.empty()) return true;
    const Box b = end_box(end, {text_width_em(end.name, true), has_descender(end.name)});
    if (!inside(b)) return true;
    if (std::any_of(texts_.begin(), texts_.end(), [&](const Text& t) { return t.box.overlaps(b); })) return false;
    return !tracks || !over_a_line({b.x0 + 1, b.y0 + 1, b.x1 - 1, b.y1 - 1});
}

std::vector<std::size_t> LabelBoard::overlaps_along(const std::size_t track_label, const std::vector<double>& columns) const {
    const auto& l = layout_->track_labels[track_label];
    const auto& size = track_labels_[track_label];
    std::size_t others = pairs_.size();
    for (const auto& [a, b] : pairs_)
        for (const auto i : {a, b})
            if (texts_[i].kind == track_number && texts_[i].index == track_label) --others;
    // The ones by its height: it goes along its line.
    const Box here = track_box(l, size, l.at.x);
    std::vector<Box> beside;
    for (const auto& t : texts_)
        if (!(t.kind == track_number && t.index == track_label) && std::min(t.box.y1, here.y1) - std::max(t.box.y0, here.y0) > 0.5) beside.push_back(t.box);
    std::vector<std::size_t> out;
    out.reserve(columns.size());
    effort().labels += columns.size();
    for (const double x : columns) {
        const Box b = track_box(l, size, x);
        out.push_back(others + (inside(b) ? static_cast<std::size_t>(std::count_if(beside.begin(), beside.end(), [&](const Box& o) { return o.overlaps(b); })) : 0));
    }
    return out;
}

LabelCount LabelBoard::whole() {
    LabelCount out;
    out.unit = ux_;
    out.glyph = u_;
    out.track_px = f_track_;
    out.signal_px = f_sig_;
    out.switch_px = f_sw_;
    read(true, true);
    find_pairs();
    out.labels = texts_.size();
    out.overlaps = count_.overlaps;
    out.over_lamps = count_.over_lamps;
    out.over_tracks = count_.over_tracks;
    out.on_tracks = count_.on_tracks;
    out.past_branch = count_.past_branch;
    out.pairs = pair_texts();
    const auto on_grid = [&](const Box& b) { return std::array<double, 4>{(b.x0 - ox_) / ux_, (oy_ - b.y1) / uy_, (b.x1 - ox_) / ux_, (oy_ - b.y0) / uy_}; };
    for (const auto& t : texts_) out.boxes.push_back(on_grid(t.box));
    for (const auto& b : lamps_) out.boxes.push_back(on_grid(b));
    for (const auto& b : masts_) out.boxes.push_back(on_grid(b));
    return out;
}

} // namespace detail

LabelCount count_labels(const Layout& layout, const LabelView& view) { return detail::LabelBoard(layout, view).whole(); }

namespace detail {

std::vector<std::pair<std::string, std::string>> overlapping_labels(const Layout& layout, const LabelView& view) {
    LabelBoard board(layout, view);
    (void)board.count(false);
    return board.pairs();
}

std::vector<std::string> labels_over_lamps(const Layout& layout, const LabelView& view) {
    LabelBoard board(layout, view);
    (void)board.count(false);
    return board.over_lamps();
}

} // namespace detail

} // namespace openrts::diagram

// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The builder's passes in their order (builder.hpp), the switches'
// numbers, the sections, the layout with what each of its things stands
// for, and a park's view.

#include "builder_work.hpp"

#include <openrts/core/virtual_path.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <chrono>
#include <cmath>
#include <future>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <tuple>

namespace openrts::diagram {
namespace {

using detail::Node;
using detail::none;
using detail::Work;

// Odd from the odd end (left) toward the station's axis, even from the
// other end toward it (the CIS rule; no file holds the real numbers).
void number_switches(Work& w) {
    std::vector<std::uint32_t> sw;
    for (std::uint32_t v = 0; v < w.nodes.size(); ++v)
        if (w.nodes[v].kind == Node::Kind::switch_) sw.push_back(v);
    if (sw.empty()) return;
    double lo = 1e300, hi = -1e300;
    for (const auto v : sw) {
        lo = std::min(lo, w.nodes[v].number_s);
        hi = std::max(hi, w.nodes[v].number_s);
    }
    double axis = (lo + hi) / 2;
    // Amid the switches, unless nine in ten of them are on one side of that and it is past an end of the station's
    // longest main track: both its throats as one, odd or even (Немцово with two dead ends 700 m past its even
    // throat, the army's sidings off its console; 2026-12-29). Then amid that track. Not where fewer are: the
    // numbers the dispatchers know stay so.
    double longest = 0.0, from = 0.0, to = 0.0;
    for (const auto& R : w.runs) {
        if (R.track < 0 || !w.slice || !w.slice->tracks[static_cast<std::size_t>(R.track)].main || R.length <= longest) continue;
        longest = R.length;
        std::tie(from, to) = std::minmax({w.nodes[R.first].number_s, w.nodes[R.last].number_s});
    }
    const auto before = static_cast<std::size_t>(std::count_if(sw.begin(), sw.end(), [&](const auto v) { return w.nodes[v].number_s < axis; }));
    const bool as_one = std::max(before, sw.size() - before) * 10 >= sw.size() * 9;
    if (as_one && longest > 0.0 && (axis < from || axis > to)) axis = (from + to) / 2;
    std::vector<std::uint32_t> left, right;
    for (const auto v : sw) (w.nodes[v].number_s < axis ? left : right).push_back(v);
    // A works' switch the console leaves out (Slice::Node::left_out) has its number in its place all the same, as on
    // the ground: Немцово's 8 and 4 stay so with the hand one, 2, past them.
    std::map<std::uint32_t, std::uint32_t> left_out; // by its TDB node: the nearest cut to it
    for (std::uint32_t v = 0; w.slice && v < w.nodes.size(); ++v) {
        const auto& n = w.nodes[v];
        if (n.kind != Node::Kind::cut || n.slice_node == none) continue;
        if (const auto tdb = w.slice->nodes[n.slice_node].left_out; tdb != 0) {
            const auto [it, first] = left_out.emplace(tdb, v);
            if (!first && std::abs(n.number_s - axis) > std::abs(w.nodes[it->second].number_s - axis)) it->second = v;
        }
    }
    for (const auto& [tdb, v] : left_out) (w.nodes[v].number_s < axis ? left : right).push_back(v);
    std::sort(left.begin(), left.end(), [&](const auto a, const auto b) { return std::tie(w.nodes[a].number_s, a) < std::tie(w.nodes[b].number_s, b); });
    std::sort(right.begin(), right.end(), [&](const auto a, const auto b) { return std::tie(w.nodes[b].number_s, a) < std::tie(w.nodes[a].number_s, b); });
    int odd = 1, even = 2;
    for (const auto v : left) {
        if (w.nodes[v].kind == Node::Kind::switch_) w.nodes[v].number = std::to_string(odd);
        odd += 2;
    }
    for (const auto v : right) {
        if (w.nodes[v].kind == Node::Kind::switch_) w.nodes[v].number = std::to_string(even);
        even += 2;
    }
}

void set_stubs(Work& w) {
    for (std::uint32_t v = 0; v < w.nodes.size(); ++v) {
        auto& n = w.nodes[v];
        n.stub = 0;
        if (n.kind != Node::Kind::cut || w.adjacent[v].empty()) continue;
        const auto& e = w.edges[w.adjacent[v].front()];
        n.stub = w.low(e) == v ? -1 : +1;
    }
}

std::string track_section(const Slice& sl, const int track) { return sl.tracks[static_cast<std::size_t>(track)].number + "П"; }

// A polyline cut at `d` grid units along it.
std::pair<std::vector<Point>, std::vector<Point>> split(const std::vector<Point>& pts, double d) {
    std::vector<Point> a{pts.front()}, b;
    for (std::size_t i = 1; i < pts.size(); ++i) {
        const double seg = std::hypot(pts[i].x - pts[i - 1].x, pts[i].y - pts[i - 1].y);
        if (b.empty() && d <= seg + 1e-9) {
            const double f = seg > 0 ? std::clamp(d / seg, 0.0, 1.0) : 0.0;
            const Point m{pts[i - 1].x + (pts[i].x - pts[i - 1].x) * f, pts[i - 1].y + (pts[i].y - pts[i - 1].y) * f};
            a.push_back(m);
            b.push_back(m);
            b.push_back(pts[i]);
            d = 1e300;
            continue;
        }
        if (b.empty()) {
            a.push_back(pts[i]);
            d -= seg;
        } else
            b.push_back(pts[i]);
    }
    if (b.empty()) b.push_back(a.back());
    return {a, b};
}

double length_of(const std::vector<Point>& pts) {
    double l = 0.0;
    for (std::size_t i = 1; i < pts.size(); ++i) l += std::hypot(pts[i].x - pts[i - 1].x, pts[i].y - pts[i - 1].y);
    return l;
}

std::string cut_section(const Work& w, const std::uint32_t v, const std::uint32_t tdb) {
    const auto& n = w.nodes[v];
    if (n.slice_node != none) {
        const auto sig = w.slice->nodes[n.slice_node].signal;
        if (sig >= 0) return w.slice->signals[static_cast<std::size_t>(sig)].name + "П";
    }
    return "К" + std::to_string(tdb);
}

std::string stub_base(const Work& w, const std::uint32_t v) {
    const auto& n = w.nodes[v];
    if (n.slice_node != none) {
        const auto sig = w.slice->nodes[n.slice_node].signal;
        if (sig >= 0) return w.slice->signals[static_cast<std::size_t>(sig)].name;
    }
    const auto& e = w.edges[w.adjacent[v].front()];
    return "К" + std::to_string(w.slice->edges[e.slice_edge].tdb);
}

// The platforms (testers 2026-12-21: none on the consoles; the builder
// drew none, only an author's layout file had them). Each along the level
// line of its track (its unit's row; rows.cpp, place_platforms, puts its
// bar), the stretch of its TDB items mapped on the drawn line as the
// sections are: its length the platform's along its track on the track's own
// columns per metre. An island's bars one bar island_bar thick in the middle
// of the gap between its two tracks (platform_margin of a row off each line in
// a gap of one row; testers 2026-12-24: «слишком широкие платформы получились
// посередине»), a side platform's
// platform_bar thick with its near edge that margin off its line, in the gaps
// the rows leave (dispatchers 2026-12-24: «сделаны криво», then «одна
// островная - одна линия», no empty rows for them, then «на схеме 3, 4 путь
// без платформ»). Where a level line runs between an island's two lines over
// one of its platforms (the columns draw a line longer than its stretch on the
// ground), each of the island's platforms is a side bar by its own line. Bars
// on one line (with the same lower and upper edge: an island's, or a track's
// side) that overlap or touch, or whose platforms lie within 30 m of each
// other along the station, are one bar, end to end. A bar as a console draws one (testers 2026-12-21:
// «платформа для карликов», the «п.6, п.4» texts «дичь»). No text when its
// name only says the station and the track («Тимашевская-1 п.II»: the
// track's number stands by the line); a name of its own is its text.
void emit_platforms(const Work& w, const std::vector<detail::Polyline>& lines, Layout& layout) {
    const Slice& sl = *w.slice;
    // The track's name, as the stations read it («<станция> п.<путь>
    // (<назначение>)»: «п.II», «п. 3», «п.3П (Пассажирский парк)»), is no
    // name of its own. Nor in other spellings (Kievskij_hod's platforms on the
    // route database's tracks): the station's name, perhaps cut short, with a
    // space for a hyphen or a note in brackets, or none, then the track's
    // number, «путь» before or after it («Внуково 3 путь», «Калуга-2 6А путь»,
    // «Нара (Наро-Фоминск) 9 путь», «Имшана путь 3б», «Живодовка I» by its
    // track 1); nor the station's name alone. Another place's name stays
    // («Терминал 1»).
    const auto plain = [](const std::string_view text) { // folded; no spaces, hyphens, dots, commas, brackets or what round ones hold
        std::string out;
        int depth = 0;
        for (const char c : core::fold_case(text)) {
            if (c == '(') ++depth;
            else if (c == ')') depth = std::max(0, depth - 1);
            else if (depth == 0 && c != ' ' && c != '-' && c != '.' && c != ',' && c != '[' && c != ']') out += c;
        }
        return out;
    };
    const auto same_number = [](const std::string& word, const std::string& number) {
        const auto a = core::fold_case(word), b = core::fold_case(number);
        if (a == b || a == b + core::fold_case("П")) return true;
        static const std::pair<const char*, const char*> roman[] = {{"i", "1"}, {"ii", "2"}, {"iii", "3"}, {"iv", "4"}, {"v", "5"}};
        for (const auto& [r, d] : roman)
            if ((a == r && b == d) || (a == d && b == r)) return true;
        return false;
    };
    const auto own_name = [&](const std::size_t pi) -> std::string {
        const auto& P = sl.platforms[pi];
        if (P.track >= 0 && static_cast<std::size_t>(P.track) < sl.tracks.size()) {
            const std::string& number = sl.tracks[static_cast<std::size_t>(P.track)].number;
            const std::string_view marker = " п.";
            if (const auto at = P.text.find(marker); !number.empty() && at != std::string::npos) {
                std::size_t b = at + marker.size();
                while (b < P.text.size() && P.text[b] == ' ') ++b;
                std::size_t e = b;
                while (e < P.text.size() && P.text[e] != ' ' && P.text[e] != '(' && P.text[e] != '[' && P.text[e] != ',') ++e;
                const std::string token = P.text.substr(b, e - b);
                if (token == number || token == number + "П" || token == number + "п") return {};
            }
            std::vector<std::string> words;
            for (std::size_t i = 0; i < P.text.size();) {
                while (i < P.text.size() && P.text[i] == ' ') ++i;
                std::size_t j = i;
                while (j < P.text.size() && P.text[j] != ' ') ++j;
                if (j > i) words.push_back(P.text.substr(i, j - i));
                i = j;
            }
            const auto track_word = [](const std::string& word) {
                const auto f = core::fold_case(word);
                return f == core::fold_case("путь") || f == core::fold_case("п.") || f == core::fold_case("п");
            };
            if (!words.empty() && track_word(words.back())) words.pop_back();
            if (!number.empty() && !words.empty() && same_number(words.back(), number)) {
                words.pop_back();
                if (!words.empty() && track_word(words.back())) words.pop_back();
                std::string rest;
                for (const auto& word : words) rest += word;
                const auto head = plain(rest), name = plain(sl.station);
                if (name.compare(0, head.size(), head) == 0) return {};
            }
        }
        // Nor the station's name alone («Аэропорт» at Аэропорт).
        if (!P.text.empty() && plain(P.text) == plain(sl.station)) return {};
        return P.text;
    };
    struct Bar {
        double x0 = 0.0, x1 = 0.0, y0 = 0.0, y1 = 0.0;
        double s_lo = 0.0, s_hi = 0.0; // its platforms' stretch along the station
        std::vector<std::size_t> platforms;
    };
    // Each platform's bar before the bars on one line are joined: its place, its extent along
    // its line, the shift to the row it is drawn along (not its own: the row it covers most).
    struct Placed {
        std::size_t platform = 0;
        Work::PlatformPlace pp;
        double x0 = 0.0, x1 = 0.0, shift = 0.0;
    };
    std::vector<Placed> placed;
    for (std::size_t pi = 0; pi < sl.platforms.size(); ++pi) {
        // Not placed (on no unit's line: no row of its own known): a side bar on the row it covers most.
        Work::PlatformPlace pp = pi < w.platform_places.size() ? w.platform_places[pi] : Work::PlatformPlace{};
        const auto& P = sl.platforms[pi];
        std::map<double, std::pair<double, double>> extent; // by row
        std::map<double, double> covered;                   // by row: the line's length
        for (std::uint32_t e = 0; e < w.edges.size() && e < lines.size(); ++e) {
            const auto& E = w.edges[e];
            if (E.a == E.b || E.slice_edge == none) continue;
            const auto& se = sl.edges[E.slice_edge];
            const bool forward = w.low(E) == E.a;
            const double a0 = se.from + (forward ? E.from : E.to);
            const double a1 = se.from + (forward ? E.to : E.from);
            if (std::abs(a1 - a0) < 1e-9) continue;
            const auto& pts = lines[e].points;
            const double total = length_of(pts);
            for (const auto& span : P.spans) {
                if (span.tdb != se.tdb) continue;
                const double lo = std::max(span.from, std::min(a0, a1)), hi = std::min(span.to, std::max(a0, a1));
                if (hi <= lo) continue;
                const double f0 = (lo - a0) / (a1 - a0), f1 = (hi - a0) / (a1 - a0);
                const double arc0 = std::min(f0, f1) * total, arc1 = std::max(f0, f1) * total;
                double at = 0.0;
                for (std::size_t i = 1; i < pts.size(); ++i) {
                    const Point a = pts[i - 1], b = pts[i];
                    const double l = std::hypot(b.x - a.x, b.y - a.y);
                    const double s0 = std::max(arc0, at), s1 = std::min(arc1, at + l);
                    if (l > 1e-9 && s1 > s0 && std::abs(b.y - a.y) < 1e-9) {
                        const double xa = a.x + (b.x - a.x) * (s0 - at) / l, xb = a.x + (b.x - a.x) * (s1 - at) / l;
                        const auto [it, fresh] = extent.try_emplace(a.y, std::min(xa, xb), std::max(xa, xb));
                        if (!fresh) {
                            it->second.first = std::min({it->second.first, xa, xb});
                            it->second.second = std::max({it->second.second, xa, xb});
                        }
                        covered[a.y] += s1 - s0;
                    }
                    at += l;
                }
            }
        }
        if (covered.empty()) continue;
        if (!pp.placed) {
            pp.row = static_cast<int>(std::lround(
                std::max_element(covered.begin(), covered.end(), [](const auto& a, const auto& b) { return a.second < b.second; })->first));
            pp.y0 = pp.side < 0 ? pp.row - platform_margin - platform_bar : pp.row + platform_margin;
            pp.y1 = pp.y0 + platform_bar;
        }
        // Along its track's line; where that has none of it, the row it covers most, the bar as far off.
        double row = pp.row;
        auto found = extent.find(row);
        if (found == extent.end()) {
            row = std::max_element(covered.begin(), covered.end(), [](const auto& a, const auto& b) { return a.second < b.second; })->first;
            found = extent.find(row);
        }
        auto [x0, x1] = found->second;
        if (x1 - x0 < 0.5) { // a short one still seen
            const double c = (x0 + x1) / 2;
            x0 = c - 0.25;
            x1 = c + 0.25;
        }
        placed.push_back({pi, pp, x0, x1, row - pp.row});
    }
    // The islands with a level line between their two lines over one of their platforms.
    std::set<int> broken;
    for (const auto& q : placed) {
        if (q.pp.island < 0 || broken.contains(q.pp.island)) continue;
        const double lo = q.pp.y0 - platform_margin + q.shift, hi = q.pp.y1 + platform_margin + q.shift; // its two lines
        bool between = false;
        for (std::size_t e = 0; e < lines.size() && !between; ++e) {
            const auto& pts = lines[e].points;
            for (std::size_t i = 1; i < pts.size() && !between; ++i) {
                const Point a = pts[i - 1], b = pts[i];
                if (std::abs(a.y - b.y) > 1e-9 || a.y <= lo + 1e-6 || a.y >= hi - 1e-6) continue;
                between = std::max(a.x, b.x) > q.x0 + 1e-6 && std::min(a.x, b.x) < q.x1 - 1e-6;
            }
        }
        if (between) broken.insert(q.pp.island);
    }
    // The bars by their line: their lower and upper edges' heights (thousandths of a row).
    std::map<std::pair<long long, long long>, std::vector<Bar>> by_line;
    for (auto& q : placed) {
        auto& pp = q.pp;
        if (pp.island >= 0 && broken.contains(pp.island)) {
            const bool over = pp.y0 > pp.row; // the island over its line
            pp.y0 = over ? pp.row + platform_margin : pp.row - platform_margin - platform_bar;
            pp.y1 = pp.y0 + platform_bar;
        }
        const std::pair<long long, long long> key{std::llround((pp.y0 + q.shift) * 1000.0), std::llround((pp.y1 + q.shift) * 1000.0)};
        by_line[key].push_back({q.x0, q.x1, pp.y0 + q.shift, pp.y1 + q.shift, pp.s_lo, pp.s_hi, {q.platform}});
    }
    for (auto& [key, bars] : by_line) {
        std::sort(bars.begin(), bars.end(), [](const Bar& a, const Bar& b) { return a.x0 < b.x0; });
        std::vector<Bar> one;
        for (const auto& b : bars) {
            if (!one.empty()) {
                auto& m = one.back();
                const bool touching = b.x0 <= m.x1 + 0.35;
                const bool near_on_ground = std::max(b.s_lo - m.s_hi, m.s_lo - b.s_hi) <= 30.0;
                if (touching || near_on_ground) {
                    m.x1 = std::max(m.x1, b.x1);
                    m.s_lo = std::min(m.s_lo, b.s_lo);
                    m.s_hi = std::max(m.s_hi, b.s_hi);
                    m.platforms.insert(m.platforms.end(), b.platforms.begin(), b.platforms.end());
                    continue;
                }
            }
            one.push_back(b);
        }
        for (const auto& m : one) {
            std::string text;
            for (const auto pi : m.platforms)
                if (const auto t = own_name(pi); !t.empty() && text.find(t) == std::string::npos) text += (text.empty() ? "" : ", ") + t;
            layout.platforms.push_back({{m.x0, m.y0}, {m.x1, m.y1}, text});
        }
    }
}

// The view a layout's labels are counted on: a console's own layout as its
// console draws it at the unit its labels have their room at (a station too
// large for the window scrolls at that unit; a smaller one is drawn larger),
// the switches' numbers with the rest.
LabelView whole_view(const Layout& layout, const BuildOptions& options) {
    LabelView view;
    if (!options.spaced()) return view;
    view.xscale = options.xscale;
    view.yscale = options.yscale;
    view.width = (layout.view[2] - layout.view[0]) * options.xscale * options.unit;
    view.height = (layout.view[3] - layout.view[1]) * options.yscale * options.unit;
    view.switch_numbers = true;
    return view;
}

// The platforms' bars clear of every line (testers 2026-12-21: the bars
// covered the numbers of tracks I, 4 and 9 and ran into М13): a bar is cut
// where a line crosses it, pieces shorter than 12 px dropped. Texts and
// signals do not move or cut it (dispatchers 2026-12-24: «платформы
// короткие», cut around them a bar kept 40-60 % of its platform; then
// «сделаны криво», bars moved and narrowed by the labels): a bar keeps its
// side, offset and thickness (emit_platforms), and a text over it, the
// exception now that a line's labels go to its side with no bar near them
// (labels.cpp), stands on a backing (draw.cpp).
void clear_platforms(Layout& layout, const LabelView& view) {
    if (layout.platforms.empty()) return;
    const double per_column = detail::LabelBoard(layout, view).unit();
    const double unit = per_column > 0.0 ? per_column : 30.0; // px per column
    const double gap = 3.0 / unit, shortest = 12.0 / unit;
    struct Piece {
        double x0, x1;
    };
    // The bar's free pieces between y0 and y1 over x0..x1: of the lines.
    const auto pieces = [&](const double x0, const double x1, const double y0, const double y1) {
        std::vector<Piece> taken;
        for (const auto& t : layout.tracks) {
            double lo = 0.0, hi = 0.0;
            if (std::abs(t.b.y - t.a.y) < 1e-9) {
                if (t.a.y <= y0 || t.a.y >= y1) continue;
                lo = std::min(t.a.x, t.b.x);
                hi = std::max(t.a.x, t.b.x);
            } else {
                const double ta = std::clamp((y0 - t.a.y) / (t.b.y - t.a.y), 0.0, 1.0);
                const double tb = std::clamp((y1 - t.a.y) / (t.b.y - t.a.y), 0.0, 1.0);
                if (std::abs(ta - tb) < 1e-12) continue;
                const double xa = t.a.x + (t.b.x - t.a.x) * ta, xb = t.a.x + (t.b.x - t.a.x) * tb;
                lo = std::min(xa, xb);
                hi = std::max(xa, xb);
            }
            if (hi > x0 && lo < x1) taken.push_back({lo - gap, hi + gap});
        }
        std::sort(taken.begin(), taken.end(), [](const Piece& a, const Piece& b) { return a.x0 < b.x0; });
        std::vector<Piece> out;
        double at = x0;
        for (const auto& t : taken) {
            if (t.x0 - at >= shortest) out.push_back({at, std::min(t.x0, x1)});
            at = std::max(at, t.x1);
        }
        if (x1 - at >= shortest) out.push_back({at, x1});
        return out;
    };
    std::vector<Platform> out;
    for (const auto& p : layout.platforms) {
        const double x0 = std::min(p.a.x, p.b.x), x1 = std::max(p.a.x, p.b.x);
        const double y0 = std::min(p.a.y, p.b.y), y1 = std::max(p.a.y, p.b.y);
        const auto kept = pieces(x0, x1, y0, y1);
        std::size_t longest = 0;
        for (std::size_t i = 1; i < kept.size(); ++i)
            if (kept[i].x1 - kept[i].x0 > kept[longest].x1 - kept[longest].x0) longest = i;
        for (std::size_t i = 0; i < kept.size(); ++i)
            out.push_back({{kept[i].x0, y0}, {kept[i].x1, y1}, i == longest ? p.text : std::string{}});
    }
    layout.platforms = std::move(out);
}

// A layout's pieces by their ends (to a thousandth of a column), the same for all its parks' views.
struct PieceEnds {
    using Key = std::pair<long long, long long>;
    std::vector<Key> keys;                            // of the ends, each once, in order
    std::vector<std::array<std::uint32_t, 2>> of;     // by piece: its two
    std::vector<std::uint32_t> first, pieces;         // by end: pieces[first[e]] .. pieces[first[e + 1]], in their order
    static Key key(const Point p) { return {std::llround(p.x * 1000), std::llround(p.y * 1000)}; }

    explicit PieceEnds(const Layout& L) {
        keys.reserve(L.tracks.size() * 2);
        for (const auto& t : L.tracks) {
            keys.push_back(key(t.a));
            keys.push_back(key(t.b));
        }
        const auto all = keys;
        std::sort(keys.begin(), keys.end());
        keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
        first.assign(keys.size() + 1, 0);
        for (std::size_t i = 0; i < L.tracks.size(); ++i) {
            of.push_back({find(all[2 * i]), find(all[2 * i + 1])});
            for (const auto e : of.back()) ++first[e + 1];
        }
        for (std::size_t e = 0; e < keys.size(); ++e) first[e + 1] += first[e];
        pieces.resize(first.back());
        auto at = first;
        for (std::size_t i = 0; i < of.size(); ++i)
            for (const auto e : of[i]) pieces[at[e]++] = static_cast<std::uint32_t>(i);
    }
    [[nodiscard]] std::uint32_t find(const Key& k) const { // none: no piece ends there
        const auto it = std::lower_bound(keys.begin(), keys.end(), k);
        return it != keys.end() && *it == k ? static_cast<std::uint32_t>(it - keys.begin()) : none;
    }
};

// A park's part of its station's layout (park_view): its pieces and the throats' next to them, the stubs out of it.
struct ParkPart {
    std::vector<char> state; // by piece: 1 in, 2 a stub
    std::vector<char> ends;  // by PieceEnds: of a piece that is in
    std::vector<std::pair<std::size_t, Point>> stubs; // a piece, the point it leaves from
    double px0 = 1e300, px1 = -1e300;
    bool empty = true;

    ParkPart(const BuildResult& built, const Slice& slice, const std::string_view park, const PieceEnds& at) {
        const Layout& L = built.layout;
        const auto& src = built.source.pieces;
        const auto in_park = [&](const int track) { return track >= 0 && slice.tracks[static_cast<std::size_t>(track)].park == park; };
        state.assign(L.tracks.size(), 0);
        ends.assign(at.keys.size(), 0);
        std::vector<std::size_t> queue;
        for (std::size_t i = 0; i < L.tracks.size(); ++i)
            if (i < src.size() && in_park(src[i].track)) {
                state[i] = 1;
                queue.push_back(i);
                px0 = std::min({px0, L.tracks[i].a.x, L.tracks[i].b.x});
                px1 = std::max({px1, L.tracks[i].a.x, L.tracks[i].b.x});
            }
        if (queue.empty()) return;
        empty = false;
        // Through the throats (pieces of no track) as far as 12 columns past the park's tracks.
        for (std::size_t qi = 0; qi < queue.size(); ++qi) {
            const auto i = queue[qi];
            for (const auto end : {0u, 1u}) {
                const Point p = end == 0 ? L.tracks[i].a : L.tracks[i].b;
                for (std::uint32_t k = at.first[at.of[i][end]]; k < at.first[at.of[i][end] + 1]; ++k) {
                    const std::size_t j = at.pieces[k];
                    if (state[j] != 0) continue;
                    const int track = j < src.size() ? src[j].track : -1;
                    const auto& t = L.tracks[j];
                    const bool near_park = std::max(t.a.x, t.b.x) >= px0 - 12 && std::min(t.a.x, t.b.x) <= px1 + 12;
                    if ((track < 0 || in_park(track)) && near_park && t.stretch_dir == 0) {
                        state[j] = 1;
                        queue.push_back(j);
                    } else {
                        state[j] = 2;
                        stubs.emplace_back(j, p);
                    }
                }
            }
        }
        for (const auto i : queue)
            for (const auto e : at.of[i]) ends[e] = 1;
    }

    [[nodiscard]] static Layout blank(const Layout& L) {
        Layout out;
        out.station = L.station;
        out.xscale = L.xscale;
        out.yscale = L.yscale;
        out.unit = L.unit;
        return out;
    }
    [[nodiscard]] bool at_an_end(const PieceEnds& at, const Point p) const {
        const auto e = at.find(PieceEnds::key(p));
        return e != none && ends[e] != 0;
    }
    // A track's number over a piece kept whole (a stub shows where it goes instead).
    [[nodiscard]] bool over_its_piece(const Layout& L, const Label& l) const {
        for (std::size_t i = 0; i < L.tracks.size(); ++i) {
            const auto& t = L.tracks[i];
            if (state[i] == 1 && std::abs(t.a.y - t.b.y) < 1e-6 && std::abs(t.a.y - l.at.y) < 1.0 && std::min(t.a.x, t.b.x) <= l.at.x + 1e-6 &&
                std::max(t.a.x, t.b.x) >= l.at.x - 1e-6 && t.section == l.section)
                return true;
        }
        return false;
    }
    // The view, but for what Layout::finish finds: no label needs that.
    [[nodiscard]] Layout view(const BuildResult& built, const Slice& slice, const PieceEnds& at) const;
};

Layout ParkPart::view(const BuildResult& built, const Slice& slice, const PieceEnds& at) const {
    const Layout& L = built.layout;
    const auto& src = built.source.pieces;
    Layout out = blank(L);
    auto taken = state;
    for (std::size_t i = 0; i < L.tracks.size(); ++i)
        if (state[i] == 1) out.tracks.push_back(L.tracks[i]);
    std::map<std::string, std::vector<std::pair<Point, int>>> neighbours; // each stub toward it
    // A stub: 1.5 columns of the way out, along as many pieces as that takes.
    for (const auto& [j0, p0] : stubs) {
        double remaining = 1.5;
        std::size_t j = j0;
        Point p = p0, end = p0;
        int track = -1;
        int stretch = L.tracks[j0].stretch_dir;
        for (int guard = 0; guard < 64; ++guard) {
            const auto& t = L.tracks[j];
            if (track < 0 && j < src.size()) track = src[j].track;
            const bool from_a = std::abs(t.a.x - p.x) < 1e-9 && std::abs(t.a.y - p.y) < 1e-9;
            const Point other = from_a ? t.b : t.a;
            const double len = std::hypot(other.x - p.x, other.y - p.y);
            const double f = len > remaining ? remaining / len : 1.0;
            end = {p.x + (other.x - p.x) * f, p.y + (other.y - p.y) * f};
            out.tracks.push_back({t.section, p.x <= end.x ? p : end, p.x <= end.x ? end : p, t.stretch_dir});
            taken[j] = 2;
            remaining -= len * f;
            if (remaining <= 1e-6) break;
            // On through a plain joint only.
            std::size_t next = L.tracks.size();
            int ways = 0;
            const auto e = at.of[j][from_a ? 1 : 0];
            for (std::uint32_t k = at.first[e]; k < at.first[e + 1]; ++k)
                if (at.pieces[k] != j) {
                    ++ways;
                    next = at.pieces[k];
                }
            if (ways != 1 || taken[next] != 0) break;
            j = next;
            p = other;
        }
        std::string name;
        if (stretch == 0 && track >= 0) {
            const auto& tr = slice.tracks[static_cast<std::size_t>(track)];
            name = tr.park.empty() ? ui::trf("track %s", tr.number.c_str()) : tr.park;
        }
        if (!name.empty()) neighbours[name].push_back({end, end.x < p0.x ? -1 : +1});
    }
    for (const auto& s : L.switches)
        if (at_an_end(at, s.at)) out.switches.push_back(s);
    for (const auto& s : L.signals)
        if (at_an_end(at, s.at)) out.signals.push_back(s);
    for (const auto& l : L.track_labels)
        if (over_its_piece(L, l)) out.track_labels.push_back(l);
    for (const auto& b : L.buffers)
        if (at_an_end(at, b)) out.buffers.push_back(b);
    for (const auto& e : L.stretch_ends) {
        const double x = e.right ? e.at.x - 1 : e.at.x + 1;
        if (x >= px0 - 12 && x <= px1 + 12) out.stretch_ends.push_back(e);
    }
    double x0 = 1e300, x1 = -1e300, y0 = 1e300, y1 = -1e300;
    for (const auto& t : out.tracks)
        for (const Point p : {t.a, t.b}) {
            x0 = std::min(x0, p.x);
            x1 = std::max(x1, p.x);
            y0 = std::min(y0, p.y);
            y1 = std::max(y1, p.y);
        }
    out.view[0] = x0 - 2.5;
    out.view[1] = y0 - 1.2;
    out.view[2] = x1 + 2.5;
    out.view[3] = y1 + 1.4;
    // The neighbours' names: each over the first of its stubs where it
    // overlaps no other label; none where it would everywhere (the stub
    // itself shows the way). A track's own number in the view names it already.
    std::set<std::string> numbers;
    for (const auto& l : out.track_labels) numbers.insert(l.text);
    for (auto& [name, places] : neighbours) {
        bool shown_number = false;
        for (const auto& n : numbers)
            if (name == ui::trf("track %s", n.c_str())) shown_number = true;
        if (shown_number) continue;
        std::stable_sort(places.begin(), places.end(), [](const auto& a, const auto& b) { return a.first.y > b.first.y; });
        // Past the stub's end (the view widened for it) or back over it; first
        // where it clashes with no text and crosses no track, else with no text.
        std::optional<StretchEnd> found;
        {
            detail::LabelBoard board(out, LabelView{});
            (void)board.count(false);
            for (const bool strict : {true, false})
                for (const auto& [end, side] : places)
                    for (const bool outward : {true, false}) {
                        if (found) break;
                        StretchEnd se;
                        se.name = side < 0 ? "← " + name : name + " →";
                        se.at = {end.x, end.y + 0.05};
                        se.right = outward ? side < 0 : side > 0;
                        if (board.room_for(se, strict)) found = std::move(se);
                    }
        }
        if (!found) continue;
        out.stretch_ends.push_back(std::move(*found));
        // Room for a name past the view's edge (the unit shrinks with it: twice).
        for (int pass = 0; pass < 2; ++pass) {
            const double U = detail::LabelBoard(out, LabelView{}).unit();
            const double size = std::clamp(U * 0.75, 15.0, 21.0); // draw.cpp's stretch names, em px
            for (const auto& e : out.stretch_ends) {
                const double width = detail::text_width_em(e.name, true) * size / U + 0.4;
                if (e.right) out.view[0] = std::min(out.view[0], e.at.x - width);
                else out.view[2] = std::max(out.view[2], e.at.x + width);
            }
        }
    }
    // A track's number in a clash: along its level piece to where it clashes least, nearest its place.
    detail::LabelBoard board(out, LabelView{});
    auto count = board.count(false);
    auto texts = board.pair_texts();
    for (std::size_t i = 0; i < out.track_labels.size() && count.overlaps > 0; ++i) {
        auto& l = out.track_labels[i];
        const bool in_clash = std::any_of(texts.begin(), texts.end(), [&](const std::string& p) {
            return p.starts_with(l.text + " / ") || p.ends_with(" / " + l.text);
        });
        if (!in_clash) continue;
        double lo = 0.0, hi = -1.0;
        for (const auto& t : out.tracks)
            if (std::abs(t.a.y - l.at.y) < 1e-6 && std::abs(t.b.y - l.at.y) < 1e-6 && std::min(t.a.x, t.b.x) <= l.at.x + 1e-6 &&
                std::max(t.a.x, t.b.x) >= l.at.x - 1e-6) {
                lo = std::min(t.a.x, t.b.x);
                hi = std::max(t.a.x, t.b.x);
            }
        if (hi < lo) continue;
        const double start = l.at.x;
        std::vector<double> columns;
        for (double d = 0.5; d <= hi - lo; d += 0.5)
            for (const double sign : {-1.0, 1.0})
                if (const double x = start + sign * d; !(x < lo + 0.8 || x > hi - 0.8)) columns.push_back(x);
        const auto overlaps = board.overlaps_along(i, columns);
        const auto least = std::min_element(overlaps.begin(), overlaps.end());
        if (least == overlaps.end() || *least >= count.overlaps) continue;
        l.at.x = columns[static_cast<std::size_t>(least - overlaps.begin())];
        count = board.count(false);
        texts = board.pair_texts();
    }
    // A signal's name in a clash still: on the other side of its line (its
    // head with it, as draw.cpp draws other_side) where the view has fewer
    // pairs over one another so and no more texts over lamps. The rows lie
    // closer between neighbours now (build: the second way of the rows), and
    // a throat's labels that the station's columns give no room (columns.cpp:
    // a park's tracks and the throats next to them only) may meet in a park's
    // view (the builder's test 2026-12-24: М56 over М74 in Краснодар-1's Парк
    // прибытия, one over a line's row, one under the next).
    for (auto& s : out.signals) {
        if (count.overlaps == 0) break;
        if (s.kind == SignalKind::block) continue;
        const bool in_clash = std::any_of(texts.begin(), texts.end(), [&](const std::string& p) {
            return p.starts_with(s.name + " / ") || p.ends_with(" / " + s.name);
        });
        if (!in_clash) continue;
        s.other_side = !s.other_side;
        if (const auto now = board.count(false); now.overlaps < count.overlaps && now.over_lamps <= count.over_lamps) {
            count = now;
            texts = board.pair_texts();
        } else s.other_side = !s.other_side;
    }
    return out;
}

// The labels moved off the platforms' bars (labels.cpp, label_items) put no
// more pairs of labels over one another in any view of the station (the
// whole station, each of its parks) than the same drawing with every label
// on its own side (dispatchers 2026-12-24). In a view with more, a moved
// label in a pair that drawing has not goes back over its bar (on its
// backing, draw.cpp), one label of each such pair; again until no view has
// more. The columns stay: only where the labels are drawn changes. A park's
// view with none of the moved labels in it is the same either way.
void keep_label_sides(BuildResult& out, const Slice& slice, const BuildOptions& options) {
    Layout& L = out.layout;
    // The moved labels by their names (labels.cpp): a signal's index, a track number's past the signals'.
    std::map<std::string, std::vector<std::size_t>> moved;
    for (std::size_t i = 0; i < L.signals.size(); ++i)
        if (L.signals[i].other_side) moved[detail::signal_label_id(L.signals[i])].push_back(i);
    for (std::size_t j = 0; j < L.track_labels.size(); ++j)
        if (L.track_labels[j].below) moved[detail::track_label_id(L.track_labels[j])].push_back(L.signals.size() + j);
    if (moved.empty()) return;
    const auto put = [&](const std::vector<std::size_t>& labels, const bool away) {
        for (const auto k : labels) {
            if (k < L.signals.size()) L.signals[k].other_side = away;
            else L.track_labels[k - L.signals.size()].below = away;
        }
    };
    LabelView park; // a park's view as the console's tests count it, at the layout's scales
    if (L.xscale > 0.0) park.xscale = L.xscale;
    if (L.yscale > 0.0) park.yscale = L.yscale;
    using Pairs = std::multiset<std::pair<std::string, std::string>>;
    const auto pairs_of = [](const Layout& layout, const LabelView& view) {
        Pairs p;
        for (const auto& [a, b] : detail::overlapping_labels(layout, view)) p.insert(a < b ? std::make_pair(a, b) : std::make_pair(b, a));
        return p;
    };
    struct View {
        std::optional<ParkPart> part;    // a park's; none: the whole station's
        std::vector<std::size_t> moved;  // the moved labels in it (`moved`)
        Pairs own, now;
    };
    std::vector<View> views(1);
    const PieceEnds ends(L);
    for (const auto& name : slice.parks) {
        ParkPart part(out, slice, name, ends);
        if (part.empty) continue;
        View v;
        for (const auto& [id, labels] : moved)
            for (const auto k : labels)
                if (k < L.signals.size() ? part.at_an_end(ends, L.signals[k].at) : part.over_its_piece(L, L.track_labels[k - L.signals.size()])) v.moved.push_back(k);
        if (v.moved.empty()) continue;
        v.part.emplace(std::move(part));
        views.push_back(std::move(v));
    }
    const auto pairs_in = [&](const View& v) { return v.part ? pairs_of(v.part->view(out, slice, ends), park) : pairs_of(L, whole_view(L, options)); };
    for (const auto& [id, labels] : moved) put(labels, false);
    for (auto& v : views) v.own = pairs_in(v);
    for (const auto& [id, labels] : moved) put(labels, true);
    for (auto& v : views) v.now = pairs_in(v);
    for (;;) {
        bool more = false;
        std::set<std::string> back;
        for (const auto& v : views) {
            if (v.now.size() <= v.own.size()) continue;
            more = true;
            for (const auto& p : v.now) {
                if (v.own.contains(p) || back.contains(p.first) || back.contains(p.second)) continue;
                if (moved.contains(p.first)) back.insert(p.first);
                else if (moved.contains(p.second)) back.insert(p.second);
            }
        }
        if (!more) break;
        if (back.empty()) {
            // No moved label in a pair of its own there (a park's view places its neighbours' names by the rest): all back.
            for (const auto& [id, labels] : moved) put(labels, false);
            break;
        }
        std::set<std::size_t> changed;
        for (const auto& id : back) {
            const auto& labels = moved.at(id);
            put(labels, false);
            changed.insert(labels.begin(), labels.end());
            moved.erase(id);
        }
        for (auto& v : views)
            if (!v.part || std::any_of(v.moved.begin(), v.moved.end(), [&](const std::size_t k) { return changed.contains(k); })) v.now = pairs_in(v);
    }
}

// A console's labels over one another in its window (Краснодар-1's console
// 2026-12-24: switch 152's number over Г1's name, the only pair the sorting
// tracks 19-24 at the station's scale brought, so the length rule left them
// short): a switch's number in a pair goes to the other side of its
// switch (SwitchGlyph::other_side: its place mirrored through the point), else
// a signal's name in it to the other side of its line (other_side), each kept
// where the window then has fewer pairs and no more texts over lamps or over a
// line. Then the same for a switch's number over a signal's lamps, where it
// slid along its line past its crossover's other number (Краснодар-1's 28 over
// М100): it, else that other one, kept where the window then has fewer texts
// over lamps and no more pairs or texts over a line. build() does it on a
// console's finished layout, and its labels' counts (label_pairs, the length
// rule's) count after it.
void ease_label_pairs(Layout& L, const LabelView& view) {
    detail::LabelBoard board(L, view);
    auto count = board.count();
    if (count.overlaps == 0 && count.over_lamps == 0) return;
    std::map<std::string, std::size_t> switch_of, signal_of;
    for (std::size_t i = 0; i < L.switches.size(); ++i) switch_of.emplace(detail::switch_label_id(L.switches[i]), i);
    for (std::size_t i = 0; i < L.signals.size(); ++i) signal_of.emplace(detail::signal_label_id(L.signals[i]), i);
    const auto flip = [&](bool& other_side) {
        other_side = !other_side;
        const auto now = board.count();
        if (now.overlaps < count.overlaps && now.over_lamps <= count.over_lamps && now.on_tracks <= count.on_tracks) {
            count = now;
            return true;
        }
        other_side = !other_side;
        return false;
    };
    for (const auto& [a, b] : board.pairs()) {
        if (count.overlaps == 0) break;
        bool eased = false;
        for (const std::string* id : {&a, &b})
            if (const auto it = switch_of.find(*id); !eased && it != switch_of.end()) eased = flip(L.switches[it->second].other_side);
        for (const std::string* id : {&a, &b})
            if (const auto it = signal_of.find(*id); !eased && it != signal_of.end()) eased = flip(L.signals[it->second].other_side);
    }
    if (count.over_lamps == 0) return;
    const auto off_lamps = [&](bool& other_side) {
        other_side = !other_side;
        const auto now = board.count();
        if (now.over_lamps < count.over_lamps && now.overlaps <= count.overlaps && now.on_tracks <= count.on_tracks) {
            count = now;
            return true;
        }
        other_side = !other_side;
        return false;
    };
    (void)board.count(false);
    for (const auto& id : board.over_lamps()) {
        const auto it = switch_of.find(id);
        if (it == switch_of.end() || off_lamps(L.switches[it->second].other_side)) continue;
        const auto at = L.switches[it->second].at;
        for (auto& s : L.switches)
            if (&s != &L.switches[it->second] && s.at.y == at.y && std::abs(s.at.x - at.x) <= 2.0 && off_lamps(s.other_side)) break;
    }
}

// The numbers ease_label_pairs put on the other side of their switches, away from their strokes, each with its stroke
// between its plus and its minus instead (SwitchGlyph::between), and a number still in a pair there too: kept where the
// window has no more pairs, texts over lamps or over a line, and the number stands by its own branch («номера стрелок у черты должен быть», a dispatcher among the
// testers). On the finished layout only: which drawing is kept does not hang on it.
void numbers_by_strokes(Layout& L, const LabelView& view) {
    detail::LabelBoard board(L, view);
    std::optional<detail::LabelBoard::Count> count;
    const auto now = [&]() -> const detail::LabelBoard::Count& {
        if (!count) count = board.count();
        return *count;
    };
    const auto no_more = [&](const std::size_t pairs) {
        const auto after = board.count();
        if (after.overlaps > pairs || after.over_lamps > now().over_lamps || after.on_tracks > now().on_tracks || after.past_branch > 0) return false;
        count = after;
        return true;
    };
    for (auto& s : L.switches) {
        if (!s.other_side) continue;
        (void)now();
        s.other_side = false;
        s.between = true;
        if (no_more(now().overlaps)) continue;
        s.other_side = true;
        s.between = false;
    }
    if (now().overlaps == 0) return;
    for (const auto& [a, b] : detail::overlapping_labels(L, view))
        for (auto& s : L.switches) {
            if (now().overlaps == 0) return;
            if (s.other_side || s.between) continue;
            if (const auto id = detail::switch_label_id(s); id != a && id != b) continue;
            s.between = true;
            if (!no_more(now().overlaps - 1)) s.between = false;
        }
}

// Where two lines cross, or one bends on the other: so far along each; not at their ends.
std::optional<std::pair<double, double>> crossing_of(const std::vector<Point>& a, const std::vector<Point>& b) {
    constexpr double eps = 1e-6;
    const double whole_a = length_of(a), whole_b = length_of(b);
    double done_a = 0.0;
    for (std::size_t i = 0; i + 1 < a.size(); ++i) {
        const double ux = a[i + 1].x - a[i].x, uy = a[i + 1].y - a[i].y, la = std::hypot(ux, uy);
        double done_b = 0.0;
        for (std::size_t j = 0; j + 1 < b.size(); ++j) {
            const double vx = b[j + 1].x - b[j].x, vy = b[j + 1].y - b[j].y, lb = std::hypot(vx, vy);
            if (const double d = ux * vy - uy * vx; std::abs(d) > eps) {
                const double qx = b[j].x - a[i].x, qy = b[j].y - a[i].y;
                const double t = (qx * vy - qy * vx) / d, s = (qx * uy - qy * ux) / d;
                const double at_a = done_a + t * la, at_b = done_b + s * lb;
                if (t > -eps && t < 1.0 + eps && s > -eps && s < 1.0 + eps && at_a > 0.1 && at_a < whole_a - 0.1 && at_b > 0.1 && at_b < whole_b - 0.1)
                    return std::pair{at_a, at_b};
            }
            done_b += lb;
        }
        done_a += la;
    }
    return std::nullopt;
}

// The layout with what each of its things stands for. Not for a console yet but to be counted by (its texts, its rows):
// without what Layout::finish finds, `finished` has that too.
void emit(Work& w, Layout& layout, LayoutSource& source, const bool finished = false) {
    const Slice& sl = *w.slice;
    layout = Layout{};
    source = LayoutSource{};
    layout.station = sl.station;
    auto lines = detail::drawn_edges(w, true);
    const auto trap_of = [&](const std::uint32_t v) {
        return v < w.nodes.size() && w.nodes[v].slice_node != none ? sl.nodes[w.nodes[v].slice_node].trap : std::uint8_t{0};
    };
    // A trap switch's dead end: half a row off the switch's, or a column of its row.
    std::vector<char> trap_end(w.nodes.size(), 0);
    for (std::uint32_t v = 0; v < w.nodes.size(); ++v) {
        const auto e = w.trap_stub(v);
        if (e == none || lines[e].points.size() < 2) continue;
        const auto far = w.other(w.edges[e], v);
        auto& pts = lines[e].points;
        const bool low = w.low(w.edges[e]) == v;
        if (!low) std::reverse(pts.begin(), pts.end());
        const double dx = pts[1].x - pts[0].x, dy = pts[1].y - pts[0].y;
        const double keep = std::min(1.0, std::abs(dy) > 1e-6 ? 0.5 / std::abs(dy) : 1.0 / std::max(1e-9, std::abs(dx)));
        pts = {pts[0], {pts[0].x + dx * keep, pts[0].y + dy * keep}};
        if (!low) std::reverse(pts.begin(), pts.end());
        trap_end[far] = 1;
    }
    const auto sw_section = [&](const std::uint32_t v) { return w.nodes[v].number + "СП"; };
    const auto is_switch = [&](const std::uint32_t v) { return w.nodes[v].kind == Node::Kind::switch_; };
    // A crossover that crosses another one on site: its two switches' sections meet at the crossing, there
    // its joint is (Layout::crossings); else halfway.
    std::vector<double> crossed(w.edges.size(), -1.0);
    if (w.real_edge_pairs) {
        const auto crossover = [&](const std::uint32_t e) {
            const auto& E = w.edges[e];
            return E.a != E.b && E.track < 0 && !E.slip_cross && !E.slip_curve && is_switch(E.a) && is_switch(E.b) && crossed[e] < 0.0;
        };
        for (const auto& [a, b] : *w.real_edge_pairs)
            if (a != b && crossover(a) && crossover(b))
                if (const auto at = crossing_of(lines[a].points, lines[b].points)) {
                    crossed[a] = at->first;
                    crossed[b] = at->second;
                }
    }
    const auto add_part = [&](const std::uint32_t e, const std::vector<Point>& pts, const std::string& section, const double f0, const double f1) {
        const auto& E = w.edges[e];
        const auto& se = sl.edges[E.slice_edge];
        // Along the TDB piece: the low end's offset to the high end's.
        const bool forward = w.low(E) == E.a;
        const double a0 = se.from + (forward ? E.from : E.to);
        const double a1 = se.from + (forward ? E.to : E.from);
        // Each stretch of it its own metres: a section's joint in a bent part is one joint, not one on each.
        const double whole = std::max(1e-9, length_of(pts));
        double done = 0.0;
        for (std::size_t i = 1; i < pts.size(); ++i) {
            const double l = std::hypot(pts[i].x - pts[i - 1].x, pts[i].y - pts[i - 1].y);
            if (l < 1e-9) continue;
            const double g0 = f0 + (f1 - f0) * (done / whole), g1 = f0 + (f1 - f0) * ((done + l) / whole);
            done += l;
            layout.tracks.push_back({section, pts[i - 1], pts[i], 0});
            LayoutSource::Piece p;
            p.edge = E.slice_edge;
            p.tdb = se.tdb;
            p.from = a0 + (a1 - a0) * g0;
            p.to = a0 + (a1 - a0) * g1;
            p.track = E.track;
            source.pieces.push_back(p);
        }
    };
    for (std::uint32_t e = 0; e < w.edges.size(); ++e) {
        const auto& E = w.edges[e];
        if (E.a == E.b) continue;
        const auto& pts = lines[e].points;
        const double total = length_of(pts);
        const auto L = w.low(E), H = w.high(E);
        const int c1 = std::abs(w.nodes[L].row - E.home), c2 = std::abs(w.nodes[H].row - E.home);
        const double d1 = c1 * std::sqrt(2.0) + 0.5, d2 = c2 * std::sqrt(2.0) + 0.5;
        const std::uint32_t tdb = sl.edges[E.slice_edge].tdb;
        std::string middle = E.track >= 0 ? track_section(sl, E.track) : "К" + std::to_string(tdb);
        const bool sl_sw = is_switch(L), sh_sw = is_switch(H);
        const bool l_cut = w.nodes[L].kind == Node::Kind::cut, h_cut = w.nodes[H].kind == Node::Kind::cut;
        if (E.track < 0 && !sl_sw && !sh_sw) {
            if (l_cut) middle = cut_section(w, L, tdb);
            else if (h_cut) middle = cut_section(w, H, tdb);
            // Past a turn back (Node::Kind::turn) from a switch's own piece: its section still, there is no joint at the turn.
            for (const auto v : {L, H}) {
                const auto& n = w.nodes[v];
                if (n.kind != Node::Kind::turn || l_cut || h_cut) continue;
                const auto& on = w.edges[n.ports[0] == e ? n.ports[1] : n.ports[0]];
                if (const auto far = w.other(on, v); on.track < 0 && is_switch(far)) middle = sw_section(far);
            }
        }
        // The parts: [low end's, middle, high end's] by their lengths along the line.
        double cut_lo = 0.0, cut_hi = total;
        bool half_way = false; // the cut is the middle of the piece on site, wherever it is drawn
        std::string lo_name, hi_name;
        if (E.track >= 0) {
            if (sl_sw && d1 < total) {
                cut_lo = std::min(d1, total / 2);
                lo_name = sw_section(L);
            }
            if (sh_sw && d2 < total) {
                cut_hi = std::max(total - d2, total / 2);
                hi_name = sw_section(H);
            }
        } else if (sl_sw && sh_sw) {
            cut_lo = cut_hi = crossed[e] > 0.0 ? crossed[e] : total / 2;
            half_way = true;
            lo_name = sw_section(L);
            hi_name = sw_section(H);
        } else if (sl_sw) {
            if (h_cut) {
                cut_lo = cut_hi = total / 2;
                lo_name = sw_section(L);
                hi_name = cut_section(w, H, tdb);
            } else {
                cut_lo = cut_hi = total;
                lo_name = sw_section(L);
            }
        } else if (sh_sw) {
            if (l_cut) {
                cut_lo = cut_hi = total / 2;
                lo_name = cut_section(w, L, tdb);
                hi_name = sw_section(H);
            } else {
                cut_lo = cut_hi = 0.0;
                hi_name = sw_section(H);
            }
        }
        std::vector<Point> rest = pts;
        double done = 0.0;
        const auto share = [&](const double at, const double none_there) { return half_way ? 0.5 : total > 0 ? at / total : none_there; };
        if (!lo_name.empty() && cut_lo > 1e-9) {
            auto [a, b] = split(rest, cut_lo);
            add_part(e, a, lo_name, 0.0, share(cut_lo, 0.0));
            rest = b;
            done = cut_lo;
        }
        if (!hi_name.empty() && cut_hi < total - 1e-9) {
            auto [a, b] = split(rest, cut_hi - done);
            if (cut_hi - done > 1e-9) add_part(e, a, middle, share(done, 0.0), share(cut_hi, 1.0));
            add_part(e, b, hi_name, share(cut_hi, 1.0), 1.0);
        } else if (total - done > 1e-9 || pts.size() == 1) {
            add_part(e, rest, middle, done > 0.0 ? share(done, 0.0) : 0.0, 1.0);
        }
    }
    emit_platforms(w, lines, layout);
    for (const auto& pp : w.platform_places) source.platform_sides.push_back(pp.side);
    // The stretches past the cuts: two arrows the way their trains run. A way to a works or a depot is no
    // stretch: its track runs on plain, to where the station's part of it ends.
    for (std::uint32_t v = 0; v < w.nodes.size(); ++v) {
        const auto& n = w.nodes[v];
        if (n.stub == 0) continue;
        if (n.slice_node != none && sl.nodes[n.slice_node].access) {
            const Point at{n.col, static_cast<double>(n.row)}, end{n.col + n.stub * detail::past_the_cut(w, v), static_cast<double>(n.row)};
            const auto touches = [&](const Point& p) { return std::abs(p.x - at.x) < 1e-6 && std::abs(p.y - at.y) < 1e-6; };
            const auto edge = w.edges[w.adjacent[v].front()].slice_edge;
            for (std::size_t k = 0; k < layout.tracks.size(); ++k) {
                const auto t = layout.tracks[k];
                if (source.pieces[k].edge != edge || (!touches(t.a) && !touches(t.b))) continue;
                auto p = source.pieces[k];
                // The last metre of it, the way the piece is drawn: left to right.
                const double last = touches(t.b) ? p.to : p.from, other = touches(t.b) ? p.from : p.to;
                const double inner = last + std::clamp(other - last, -1.0, 1.0);
                p.from = n.stub > 0 ? inner : last;
                p.to = n.stub > 0 ? last : inner;
                layout.tracks.push_back({t.section, n.stub > 0 ? at : end, n.stub > 0 ? end : at, 0});
                source.pieces.push_back(p);
                break;
            }
            continue;
        }
        int dir = n.stub; // outward: trains leaving
        if (n.slice_node != none) {
            const auto sig = sl.nodes[n.slice_node].signal;
            if (sig >= 0 && !sl.signals[static_cast<std::size_t>(sig)].wrong_track) {
                const int d = w.signal_dir[static_cast<std::size_t>(sig)];
                if (d == -n.stub) dir = d; // its own entry: trains coming in
            }
        }
        const auto base = stub_base(w, v);
        const double half = detail::stub_columns / 2;
        const Point p0{n.col, static_cast<double>(n.row)};
        const Point p1{n.col + n.stub * half, static_cast<double>(n.row)};
        const Point p2{n.col + n.stub * 2 * half, static_cast<double>(n.row)};
        const auto put = [&](const Point a, const Point b, const std::string& section) {
            const Point lo = a.x <= b.x ? a : b, hi = a.x <= b.x ? b : a;
            layout.tracks.push_back({section, lo, hi, dir});
            source.pieces.push_back({});
        };
        put(p0, p1, base + "-1");
        put(p1, p2, base + "-2");
    }
    // Switches: each way's next corner.
    for (std::uint32_t v = 0; v < w.nodes.size(); ++v) {
        const auto& n = w.nodes[v];
        if (n.kind != Node::Kind::switch_) continue;
        SwitchGlyph g;
        g.number = n.number;
        g.at = {n.col, static_cast<double>(n.row)};
        const auto way = [&](const std::uint32_t e) {
            if (e == none) return g.at;
            const auto& pts = lines[e].points;
            if (pts.size() < 2) return g.at;
            return w.low(w.edges[e]) == v ? pts[1] : pts[pts.size() - 2];
        };
        g.stem = way(n.ports[0]);
        const auto trap = trap_of(v);
        g.trap = trap != 0;
        g.plus = way(n.ports[trap == 2 ? 2 : 1]);
        g.minus = way(n.ports[trap == 2 ? 1 : 2]);
        layout.switches.push_back(g);
        LayoutSource::Switch s;
        s.node = n.slice_node;
        if (n.slice_node != none) {
            const auto& sn = sl.nodes[n.slice_node];
            s.tdb = sn.tdb;
            s.tile_x = sn.tile_x;
            s.tile_z = sn.tile_z;
            s.uid = sn.uid;
        }
        source.switches.push_back(s);
    }
    // Signals.
    for (std::uint32_t si = 0; si < sl.signals.size(); ++si) {
        const auto node = w.signal_node[si];
        if (node < 0 || w.signal_hidden[si]) continue;
        const auto& s = sl.signals[si];
        const auto& n = w.nodes[static_cast<std::size_t>(node)];
        SignalGlyph g;
        g.name = s.name;
        g.at = {n.col, static_cast<double>(n.row)};
        g.dir = w.signal_dir[si] >= 0 ? +1 : -1;
        g.kind = s.kind;
        g.lenses = s.lenses;
        g.wrong_track = s.wrong_track;
        g.other_side = si < w.signal_other_side.size() && w.signal_other_side[si] != 0;
        layout.signals.push_back(g);
        source.signals.push_back({si, s.items});
    }
    for (const auto& tl : w.track_labels) {
        Label l{tl.text, {w.x[tl.var], static_cast<double>(tl.row)}, track_section(sl, tl.track), false};
        l.below = tl.below;
        layout.track_labels.push_back(std::move(l));
    }
    for (std::uint32_t v = 0; v < w.nodes.size(); ++v)
        if (w.nodes[v].kind == Node::Kind::end && !trap_end[v]) layout.buffers.push_back({w.nodes[v].col, static_cast<double>(w.nodes[v].row)});
    // The neighbours' names over their topmost stub.
    std::vector<std::pair<double, double>> names; // a console's: where each begins, and its px from there (left: below 0)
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
        std::string text = key.second < 0 ? "← " + key.first : key.first + " →";
        for (const auto& [beyond, t] : w.label_edits_exit)
            if (beyond == key.first) text = t;
        const auto& n = w.nodes[v];
        StretchEnd se;
        se.name = text;
        se.at = {n.col + key.second * detail::stub_columns, n.row + 0.05};
        se.right = key.second < 0; // the name's right end at a left stub's end: outward
        if (w.options.spaced()) {
            // A console's own layout: over the stub, from its outer end inward (labels.cpp keeps its room).
            se.at.y = n.row + 0.56;
            se.right = key.second > 0;
            // An access track's: past its end, by the track's level.
            if (detail::ends_access(w, v)) {
                se.at = {n.col + key.second * (detail::access_columns + 0.25), n.row - (detail::names_two(w, v) ? 0.53 : 0.03)};
                se.right = key.second < 0;
            }
            names.emplace_back(se.at.x, (se.right ? -15.0 : 15.0) * detail::text_width_em(text, true)); // labels.cpp's size at 100 %
        }
        layout.stretch_ends.push_back(se);
    }
    // The author's names of the sections.
    for (const auto& [mine, theirs] : w.section_names) {
        std::size_t found = 0;
        for (auto& t : layout.tracks)
            if (t.section == mine) {
                t.section = theirs;
                ++found;
            }
        for (auto& l : layout.track_labels)
            if (l.section == mine) l.section = theirs;
        for (auto& l : layout.section_labels)
            if (l.section == mine) l.section = theirs;
        if (!w.report) continue;
        if (found) ++w.report->edits_applied;
        else {
            ++w.report->edits_lost;
            const std::string key = "section:" + mine;
            w.report->lines.push_back(ui::trf("the edit of «%s» is not applied: the station has no such object now", key.c_str()));
        }
    }
    // The view: everything with the labels' room at 100 %.
    double x0 = 1e300, x1 = -1e300, y0 = 1e300, y1 = -1e300;
    const auto grow = [&](const Point p) {
        x0 = std::min(x0, p.x);
        x1 = std::max(x1, p.x);
        y0 = std::min(y0, p.y);
        y1 = std::max(y1, p.y);
    };
    for (const auto& t : layout.tracks) {
        grow(t.a);
        grow(t.b);
    }
    for (const auto& it : w.band_items) {
        grow({w.x[it.var] + it.lo, static_cast<double>(it.band) + 0.5});
        grow({w.x[it.var] + it.hi, static_cast<double>(it.band) + 0.5});
    }
    // A neighbour's name is no smaller with the whole station in a window (1920 px): room for it by the edge then.
    for (const auto& [from, px] : names) {
        const double columns = (x1 - x0) * px / (1920.0 - std::min(std::abs(px), 960.0));
        x0 = std::min(x0, from + columns);
        x1 = std::max(x1, from + columns);
    }
    if (x0 > x1) x0 = x1 = y0 = y1 = 0.0;
    layout.view[0] = x0 - 0.6;
    layout.view[1] = y0 - 0.9;
    layout.view[2] = x1 + 0.6;
    layout.view[3] = y1 + 1.1;
    if (w.options.spaced()) {
        // Its rows are far apart: under the lowest a signal's head, over the highest a neighbour's name.
        layout.view[1] = y0 - 0.75;
        layout.view[3] = y1 + 1.15;
        layout.xscale = w.options.xscale;
        layout.yscale = w.options.yscale;
        layout.unit = w.options.unit;
    }
    if (finished) layout.finish();
}

// A station's drawing, its slips' lines given (build() below: `prepared`, and what its report has so far),
// and what its rows cost (detail::rows_cost).
struct Drawing {
    BuildResult result;
    long long rows_cost = 0;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> joints; // where its main lines step (detail::main_steps)
    std::size_t slips = 0; // drawn as slips
    bool given_up = false; // left halfway, worse than the faults it had to keep to: nothing of it holds
    std::shared_ptr<Drawing> level; // the same with the lines that run straight on level (detail::straight_ways), no worse
    Report::Effort effort; // it took
};

// Finished, this drawing instead of that one: nothing the reports count worse, no wider, no taller, fewer ways going back.
bool straighter(const Drawing& a, const Drawing& b) {
    const Report &r = a.result.report, &q = b.result.report;
    return r.back_switches < q.back_switches && r.extra_crossings <= q.extra_crossings && r.bad_switches <= q.bad_switches && r.overlaps <= q.overlaps &&
           r.main_lines.turns <= q.main_lines.turns && r.main_lines.steps_left <= q.main_lines.steps_left && r.columns <= q.columns && r.rows <= q.rows &&
           r.whole.overlaps <= q.whole.overlaps && r.whole.over_lamps <= q.whole.over_lamps && r.whole.on_tracks <= q.whole.on_tracks &&
           r.near_gaps.metres_left <= q.near_gaps.metres_left + 1.0 && r.roads.straight >= q.roads.straight && r.abreast.straight >= q.abreast.straight &&
           r.streets.straight >= q.streets.straight && a.rows_cost <= b.rows_cost;
}

// A switch the drawing comes to by a slant, one of its ways going back beside it (Report::back_switches).
bool goes_back(const SwitchGlyph& s) {
    const double came = s.at.y - s.stem.y;
    return !s.trap && std::min((s.plus.y - s.at.y) * came, (s.minus.y - s.at.y) * came) < -1e-6;
}

// With `most`: extra crossings, bad switches, overlaps. A drawing with more of any before its rows are
// closed up is given up there: that no longer takes one away (259 stations, 2026-12-28).
Drawing draw(const Work& prepared, const Report& found, const std::vector<std::vector<std::uint32_t>>& mains, const std::span<const Edit> edits,
             const std::tuple<std::size_t, std::size_t, std::size_t>* const most_faults = nullptr) {
    Drawing drawing;
    BuildResult& out = drawing.result;
    out.report = found;
    Report& rep = out.report;
    Work w = prepared;
    w.report = &rep;
    const Slice& slice = *w.slice;
    const BuildOptions options = w.options;
    // The rows two ways (dispatchers 2026-12-24, «Что происходит с
    // междупутьем?»): every line kept whole, and lines that may step a row at
    // a dead end's tail or a piece that curves away (rows.cpp, soft_joins:
    // there blocks of units move a row too). Where a line would step more
    // than 6 rows its tail or curve is joined to it again and the rows found
    // again (twice at most). The second way is laid out too only where its
    // rows lie closer between neighbours (row_energy: the empty rows squared,
    // so that rows spread evenly count less than one wide gap; both ways
    // measured on the second way's relations, the first way's rows unit by
    // unit through their runs: the second way has more units, so more
    // relations of its own) in at most one row more; and kept only where its
    // drawing has no more extra crossings, no more bad switches and no more
    // overlaps (soft_rows: what decided it, and the overlaps it had).
    const Work before_rows = w;
    detail::assign_rows(w);
    // Each way's rows with the platforms' gaps closed (rows.cpp, close_platform_gaps) and its
    // report as its drawing starts: laid out after the choice of the way, where a block moved.
    // The same with the islands' gaps one row at most (island_most 1), tried after.
    detail::PlatformGapMoves hard_gaps, soft_gaps, hard_island_gaps, soft_island_gaps;
    std::optional<Work> hard_closed = detail::close_platform_gaps(w, hard_gaps), soft_closed;
    std::optional<Work> hard_islands = detail::close_platform_gaps(w, hard_island_gaps, 1), soft_islands;
    std::optional<Report> hard_closed_rep, soft_closed_rep, hard_islands_rep, soft_islands_rep;
    if (hard_closed) hard_closed_rep = rep;
    if (hard_islands) hard_islands_rep = rep;
    const auto rows_of = [](const Work& x) {
        int lo = 0, hi = 0;
        for (std::size_t u = 0; u < x.units.size(); ++u) {
            lo = u == 0 ? x.units[u].row : std::min(lo, x.units[u].row);
            hi = u == 0 ? x.units[u].row : std::max(hi, x.units[u].row);
        }
        return hi - lo + 1;
    };
    constexpr int step_limit = 6;
    Work soft;
    Report soft_rep;
    std::set<std::pair<std::uint32_t, std::uint32_t>> rejoin;
    int step = 0; // the most rows a line steps
    for (int attempt = 0; attempt < 3; ++attempt) {
        soft = before_rows;
        soft_rep = rep; // what the passes so far found
        soft.report = &soft_rep;
        soft.soft_joins = true;
        soft.joined_runs = rejoin;
        detail::assign_rows(soft);
        step = 0;
        bool too_far = false;
        for (std::size_t k = 0; k < soft.soft_links.size(); ++k) {
            const auto [f, l] = soft.soft_links[k];
            const int st = std::abs(soft.units[static_cast<std::size_t>(f)].row - soft.units[static_cast<std::size_t>(l)].row);
            step = std::max(step, st);
            if (st > step_limit && k < soft.soft_link_runs.size()) {
                too_far = rejoin.insert(soft.soft_link_runs[k]).second || too_far;
            }
        }
        if (!too_far) break;
    }
    auto& sr = soft_rep.soft_rows;
    sr.links = soft.soft_links.size();
    sr.rejoined = rejoin.size();
    sr.step = step;
    sr.rows = rows_of(soft);
    sr.rows_whole = rows_of(w);
    sr.energy = detail::row_energy(soft);
    sr.energy_whole = detail::row_energy(soft, &w);
    using SoftResult = Report::SoftRows::Result;
    sr.result = soft.soft_links.empty()                    ? SoftResult::no_links
                : sr.rows > sr.rows_whole + 1             ? SoftResult::taller
                : !(sr.energy < sr.energy_whole - 1e-6)   ? SoftResult::not_closer
                                                          : SoftResult::not_tried;
    const bool try_soft = sr.result == SoftResult::not_tried;
    // A drawing's columns, end to end.
    const auto columns_of = [](const Work& x) {
        const auto [lo, hi] = std::minmax_element(x.nodes.begin(), x.nodes.end(), [](const auto& a, const auto& b) { return a.col < b.col; });
        return hi->col - lo->col;
    };
    // A drawing's extra crossings, bad switches and overlaps.
    const auto faults = [](const Work& x) { return detail::count_faults(x); };
    const auto no_worse = [](const auto& a, const auto& b) {
        return std::get<0>(a) <= std::get<0>(b) && std::get<1>(a) <= std::get<1>(b) && std::get<2>(a) <= std::get<2>(b);
    };
    // A console's labels over one another in its window (Report::whole's count) on a drawing as
    // build() finishes it: emitted, its labels kept from overlaps (keep_label_sides). An overview's
    // labels hide by its zoom (its parks have views of their own): 0.
    const auto label_pairs = [&](Work& x, std::size_t* const lamps = nullptr, std::size_t* const lines = nullptr) -> std::size_t { // `lamps`, `lines`: its texts over those
        if (!options.spaced()) return 0;
        Report* const keep = x.report;
        x.report = nullptr; // the edits' remarks: the finished layout's only
        BuildResult trial;
        emit(x, trial.layout, trial.source);
        x.report = keep;
        keep_label_sides(trial, slice, options);
        const auto view = whole_view(trial.layout, options);
        ease_label_pairs(trial.layout, view);
        const auto labels = count_labels(trial.layout, view);
        if (lamps) *lamps = labels.over_lamps;
        if (lines) *lines = labels.on_tracks;
        return labels.overlaps;
    };
    // The same as the labels stand, moved ones included (the length rule's count of each try,
    // Work::label_pairs: the solution's columns as they are, no view of the parks).
    const std::function<std::size_t(Work&)> drawn_pairs = [&](Work& x) -> std::size_t {
        Report* const keep = x.report;
        x.report = nullptr;
        Layout layout;
        LayoutSource source;
        emit(x, layout, source);
        x.report = keep;
        const auto view = whole_view(layout, options);
        ease_label_pairs(layout, view);
        return count_labels(layout, view).overlaps;
    };
    // The rest of the layout on one way of the rows. With `most` given the drawing is left before
    // the last solution (most of its time) where it has more faults than those: false. `check`: left
    // there anyway.
    using Faults = std::tuple<std::size_t, std::size_t, std::size_t>;
    const auto lay_out = [&](Work& x, Report& r, const Faults* most = nullptr, const bool check = false) {
        ++detail::effort().layouts;
        number_switches(x);
        detail::read_edits(x, edits, r);
        detail::apply_row_edits(x);
        detail::place_free_nodes(x);
        detail::place_platforms(x);
        // Two ways to draw the branches; a quick try of each without the labels'
        // room, the one with fewer extra crossings and bad switches kept.
        const auto score = [&](const bool level_branches, const bool keep_blocks) {
            x.keep_blocks = keep_blocks;
            detail::choose_drawing(x, level_branches);
            set_stubs(x);
            x.band_items.clear();
            x.track_labels.clear();
            detail::assign_columns(x);
            const auto [extra, bad, overlaps] = detail::count_faults(x);
            return extra * 4 + bad * 3 + overlaps + detail::main_turns(x);
        };
        const std::size_t plain = score(false, false);
        const std::size_t levelled = score(true, false);
        const bool level_branches = levelled <= plain;
        // The drawing with the labels' room, the order the quick try found kept (the last one made, where it is that one).
        // none: with each block kept whole nothing differs.
        const auto finish = [&](const bool keep_blocks) -> std::optional<std::size_t> {
            if (keep_blocks) {
                x.if_blocks_move = true;
                score(level_branches, true);
                x.if_blocks_move = false;
                if (!x.blocks_moved) return std::nullopt;
            } else if (!level_branches) score(false, false);
            x.column_order.assign(x.x.begin(), x.x.begin() + static_cast<std::ptrdiff_t>(x.nodes.size() + x.bend_count));
            detail::label_items(x);
            detail::assign_columns(x, &x.column_order);
            const auto [extra, bad, overlaps] = detail::count_faults(x);
            return extra * 4 + bad * 3 + overlaps + detail::main_turns(x);
        };
        // Then the rows' order with each node's block kept whole: kept where the
        // finished drawing is better so (the quick try alone missed it: testers
        // 2026-12-22, Краснодар-2's tracks 18 and 24 crossing with the labels'
        // room only).
        if (const std::size_t as_is = *finish(false); as_is > 0) {
            Work kept = x;
            const std::size_t dropped = r.dropped_constraints;
            if (finish(true).value_or(as_is) >= as_is) {
                x = std::move(kept);
                r.dropped_constraints = dropped;
            }
        }
        // So far the drawing as before the station's scale and the labels' sides
        // (dispatchers 2026-12-24: no station worse than that). Its last solution
        // again, with the same order along the rows: the labels off the platforms'
        // bars (label_items) and every track at the station's scale (columns.cpp,
        // length_rule: taking back what adds a fault, and on a console what adds
        // labels over one another in its window, Work::label_pairs), kept where the
        // drawing has no more extra crossings, no more bad switches, no more overlaps
        // and no more constraints dropped than before, and on a console no more labels
        // over one another (label_pairs). Else the tracks' lengths alone (no worse by
        // their rule's own test, its labels' count included), and on a console the
        // labels off the bars on those columns (keep_label_sides takes back each one
        // that adds a pair), kept where it has no more labels over one another so;
        // else the lengths alone; else the drawing as it was.
        const auto before = faults(x);
        if (most && !no_worse(before, *most)) return false;
        if (check) return true;
        const std::size_t dropped_before = r.dropped_constraints;
        const std::size_t labels_before = label_pairs(x);
        const std::vector<double> order = x.column_order;
        r.last_pass = 0;
        x.sides_after = false;
        r.labels_before_last = r.labels_last = labels_before;
        if (!x.platform_places.empty()) {
            Work y = x;
            y.labels_off_platforms = true;
            detail::label_items(y);
            y.length_rule = true;
            if (options.spaced()) y.label_pairs = drawn_pairs;
            detail::assign_columns(y, &order);
            y.length_rule = false;
            y.label_pairs = nullptr;
            if (no_worse(faults(y), before) && r.dropped_constraints <= dropped_before) {
                if (const std::size_t labels = label_pairs(y); labels <= labels_before) {
                    x = std::move(y);
                    r.last_pass = 2;
                    r.labels_last = labels;
                }
            }
            if (r.last_pass == 0) r.dropped_constraints = dropped_before;
        }
        if (r.last_pass == 0) {
            Work z = x;
            z.length_rule = true;
            if (options.spaced()) z.label_pairs = drawn_pairs;
            detail::assign_columns(z, &order);
            z.length_rule = false;
            z.label_pairs = nullptr;
            if (const std::size_t labels = label_pairs(z); labels <= labels_before) {
                r.last_pass = 1;
                r.labels_last = labels;
                if (options.spaced() && !z.platform_places.empty()) {
                    // A console's labels off the bars on these columns: no solution again.
                    Work moved = z;
                    moved.labels_off_platforms = true;
                    detail::label_items(moved);
                    if (const std::size_t with_moved = label_pairs(moved); with_moved <= labels_before) {
                        z = std::move(moved);
                        z.sides_after = true;
                        r.last_pass = 2;
                        r.labels_last = with_moved;
                    }
                }
                x = std::move(z);
            } else {
                r.dropped_constraints = dropped_before;
            }
        }
        return true;
    };
    // The rows kept, as they stood before their drawing: what the last step below starts from.
    Work rows_kept = w;
    Report rows_kept_rep = rep;
    if (most_faults) {
        // Some go with the choice of the rows and the platforms' gaps, below: up to two of each here. Where
        // many lines cross already (Нижневолжск: 32) none, its drawing takes a second and more.
        const auto& [extra, bad, over] = *most_faults;
        const Faults first{extra + (extra < 8 ? 2 : 0), bad + 2, over + 2};
        if (!lay_out(w, rep, &first)) {
            drawing.given_up = true;
            return drawing;
        }
    } else {
        lay_out(w, rep);
    }
    if (try_soft) {
        std::tie(sr.extra_whole, sr.bad_whole, sr.overlaps_whole) = faults(w);
        soft_closed = detail::close_platform_gaps(soft, soft_gaps);
        if (soft_closed) soft_closed_rep = soft_rep;
        soft_islands = detail::close_platform_gaps(soft, soft_island_gaps, 1);
        if (soft_islands) soft_islands_rep = soft_rep;
        Work soft_rows = soft;
        Report soft_rows_rep = soft_rep;
        lay_out(soft, soft_rep);
        std::tie(sr.extra, sr.bad, sr.overlaps) = faults(soft);
        {
            Report c;
            detail::count_crossings(soft, c);
            sr.overlap_places = c.overlap_places;
        }
        // And on a console no more labels over one another in its window (label_pairs, as the last
        // solution of each way left it).
        sr.labels = soft_rep.labels_last;
        sr.labels_whole = rep.labels_last;
        const bool no_more_faults = sr.extra <= sr.extra_whole && sr.bad <= sr.bad_whole && sr.overlaps <= sr.overlaps_whole;
        const bool keep = no_more_faults && sr.labels <= sr.labels_whole;
        sr.result = keep ? SoftResult::kept : !no_more_faults ? SoftResult::more_faults : SoftResult::more_labels;
        if (keep) {
            w = std::move(soft);
            rep = std::move(soft_rep);
            w.report = &rep;
            rows_kept = std::move(soft_rows);
            rows_kept_rep = std::move(soft_rows_rep);
        }
    }
    if (rep.soft_rows.result != SoftResult::kept) rep.soft_rows = soft_rep.soft_rows; // what decided it, either way
    // The platforms' gaps at most two rows (dispatchers 2026-12-24, «между 2 и 3 путём междупутье
    // всё ещё большое»; rows.cpp, close_platform_gaps): the way kept laid out again on its rows so
    // moved, kept where that drawing has no more extra crossings, no more bad switches and no
    // more overlaps, on a console no more labels over one another in its window (label_pairs, as
    // its last solution left them), and a last pass no less (the tracks' lengths kept). Then the
    // islands a row apart (testers 2026-12-24: «слишком широкие платформы получились посередине,
    // сделай их более узкими»; close_platform_gaps with island_most 1: an island's gap one row at
    // most, any other platform's two): the way's rows so moved laid out, kept where that drawing
    // is no worse by the same tests than the one kept so far (so no worse than the way without
    // a move either); not where its rows are those already tried, nor where they leave as many
    // islands over one row as the drawing kept so far (rows.cpp, wide_islands).
    {
        using GapResult = Report::PlatformGaps::Result;
        const bool soft_kept = rep.soft_rows.result == SoftResult::kept;
        const detail::PlatformGapMoves& gaps = soft_kept ? soft_gaps : hard_gaps;
        std::optional<Work>& closed = soft_kept ? soft_closed : hard_closed;
        std::optional<Report>& closed_rep = soft_kept ? soft_closed_rep : hard_closed_rep;
        const detail::PlatformGapMoves& island_gaps = soft_kept ? soft_island_gaps : hard_island_gaps;
        std::optional<Work>& islands = soft_kept ? soft_islands : hard_islands;
        std::optional<Report>& islands_rep = soft_kept ? soft_islands_rep : hard_islands_rep;
        const auto rows_list = [](const Work& x) {
            std::vector<int> r;
            r.reserve(x.units.size());
            for (const auto& u : x.units) r.push_back(u.row);
            return r;
        };
        const std::vector<int> tried = closed ? rows_list(*closed) : rows_list(w);
        Report::PlatformGaps pg;
        pg.wide = gaps.wide;
        pg.moves = gaps.moves;
        pg.left = gaps.left;
        if (closed && closed_rep) {
            Work& g = *closed;
            Report& g_rep = *closed_rep;
            g.report = &g_rep;
            Work g_rows = g;
            Report g_rows_rep = g_rep;
            lay_out(g, g_rep);
            pg.result = !no_worse(faults(g), faults(w))         ? GapResult::more_faults
                        : g_rep.labels_last > rep.labels_last ? GapResult::more_labels
                        : g_rep.last_pass < rep.last_pass     ? GapResult::lengths_lost
                                                              : GapResult::kept;
            if (pg.result == GapResult::kept) {
                const Report::SoftRows decided = rep.soft_rows;
                w = std::move(g);
                rep = std::move(g_rep);
                w.report = &rep;
                rep.soft_rows = decided;
                rows_kept = std::move(g_rows);
                rows_kept_rep = std::move(g_rows_rep);
            }
        }
        rep.platform_gaps = pg;
        Report::PlatformGaps ig;
        ig.wide = island_gaps.wide;
        ig.moves = island_gaps.moves;
        ig.left = island_gaps.left;
        if (islands && islands_rep && rows_list(*islands) == tried) {
            ig.result = pg.result;
        } else if (islands && islands_rep && detail::wide_islands(*islands) >= detail::wide_islands(w)) {
            ig.result = GapResult::no_closer;
        } else if (islands && islands_rep) {
            Work& g = *islands;
            Report& g_rep = *islands_rep;
            g.report = &g_rep;
            Work g_rows = g;
            Report g_rows_rep = g_rep;
            lay_out(g, g_rep);
            ig.result = !no_worse(faults(g), faults(w))         ? GapResult::more_faults
                        : g_rep.labels_last > rep.labels_last ? GapResult::more_labels
                        : g_rep.last_pass < rep.last_pass     ? GapResult::lengths_lost
                                                              : GapResult::kept;
            if (ig.result == GapResult::kept) {
                const Report::SoftRows decided = rep.soft_rows;
                w = std::move(g);
                rep = std::move(g_rep);
                w.report = &rep;
                rep.soft_rows = decided;
                rep.platform_gaps = pg;
                rows_kept = std::move(g_rows);
                rows_kept_rep = std::move(g_rows_rep);
            }
        }
        rep.island_gaps = ig;
    }
    // A drawing's faults by their places, and the ones a try has over the drawing kept: the lines at
    // those hold the rows between them at the next (with none new, every line past the ones met again).
    const auto fault_places = [](const Work& x) {
        Report c;
        detail::DrawnFaults f;
        detail::count_crossings(x, c, &f);
        return f;
    };
    const auto hold_new = [&](const Work& tried, detail::HeldFaults& held) {
        const auto now = fault_places(tried), was = fault_places(w);
        bool more_held = false;
        for (const int times : {1, 2}) {
            for (const auto& p : now.lines)
                if (!was.lines.contains(p) && held.lines[p] < times) {
                    held.lines[p] = times;
                    more_held = true;
                }
            for (const auto v : now.switches)
                if (!was.switches.contains(v) && held.switches[v] < times) {
                    held.switches[v] = times;
                    more_held = true;
                }
            if (more_held) break;
        }
        return more_held;
    };
    // The main tracks level through the station (a dispatcher among the testers, 2026-12-27, on
    // Околицы's 2БВ and 1БВ; main_lines.cpp, straighten_mains; at the switches choose_drawing keeps
    // them straight whatever the rows): the rows kept with the main
    // lines on one row wherever what is above what allows it, the station taller where it must be
    // («лучше пусть станция не влезает, чем будет каша»); kept where that drawing has no more extra
    // crossings, bad switches or overlaps. The lines at new faults hold their rows, eight drawings at
    // most. All the main lines at once first; what steps are left, each line by itself, then each
    // place it steps at.
    {
        using MainResult = Report::MainLines::Result;
        Report::MainLines ml;
        ml.lines = mains.size();
        ml.steps = detail::main_steps(rows_kept, mains);
        ml.rows = ml.rows_now = rows_of(rows_kept);
        for (const auto& line : mains) {
            auto& names = ml.tracks.emplace_back();
            for (const auto r : line)
                for (const auto& e : rows_kept.edges)
                    if (e.run == r && e.track >= 0)
                        if (const auto& number = slice.tracks[static_cast<std::size_t>(e.track)].number; names.empty() || names.back() != number)
                            names.push_back(number);
        }
        ml.labels = ml.labels_now = rep.labels_last;
        const auto level = [&](const std::uint32_t only, const std::uint32_t joint, const int most_tries) {
            detail::HeldFaults held;
            const auto near = detail::near_runs(rows_kept);
            const bool kept = ml.result == MainResult::kept;
            for (int attempt = 0; attempt < most_tries; ++attempt) {
                detail::NearGapMoves moves;
                auto moved = detail::straighten_mains(rows_kept, near, moves, held, mains, only, joint);
                if (!moved) {
                    if (attempt == 0 && ml.result == MainResult::none) ml.result = MainResult::no_straighter;
                    return;
                }
                Report g_rep = rows_kept_rep;
                Work& g = *moved;
                g.report = &g_rep;
                Work g_rows = g;
                Report g_rows_rep = g_rep;
                const Faults most = faults(w);
                const bool laid_out = lay_out(g, g_rep, &most);
                ++ml.tries;
                if (!laid_out || !no_worse(faults(g), most)) {
                    if (!kept) ml.result = MainResult::more_faults;
                    if (!hold_new(g, held)) return;
                    continue;
                }
                ml.result = MainResult::kept;
                ml.rows_now = rows_of(g_rows);
                ml.labels_now = g_rep.labels_last;
                const Report was = rep;
                rows_kept_rep = std::move(g_rows_rep);
                w = std::move(g);
                rep = std::move(g_rep);
                w.report = &rep;
                rep.soft_rows = was.soft_rows;
                rep.platform_gaps = was.platform_gaps;
                rep.island_gaps = was.island_gaps;
                rows_kept = std::move(g_rows);
                return;
            }
        };
        const std::uint32_t all = detail::none;
        if (ml.steps > 0) level(all, all, 8);
        for (std::uint32_t l = 0; l < mains.size() && mains.size() > 1; ++l)
            if (detail::main_steps(rows_kept, {mains[l]}) > 0) level(l, all, 4);
        std::vector<std::pair<std::uint32_t, std::uint32_t>> joints;
        if (detail::main_steps(rows_kept, mains, &joints) > 0 && joints.size() > 1)
            for (std::size_t j = 0; j < joints.size() && j < 12; ++j) level(joints[j].first, joints[j].second, 3);
        rep.main_lines = ml;
    }
    // The empty rows between near neighbours closed (testers 2026-12-25, Краснодар-1's right
    // throat: 2 and 1 two rows apart, «зачем увеличил междупутье?»; near_rows.cpp): the rows kept
    // so moved, a line stepping a row at a switch where that is worth it, laid out and kept where
    // that drawing is no worse by the same tests, no more of its islands are over one row and
    // fewer metres of near neighbours have an empty row between them (spacing_gaps). Where it has
    // faults the drawing kept has not, the lines at those keep the rows between them and the rows
    // are found again, six drawings at most.
    if (most_faults && !no_worse(faults(w), *most_faults)) {
        drawing.given_up = true;
        return drawing;
    }
    // The drawing as it was before its lines that run straight on were drawn level (detail::straight_ways).
    struct Plain {
        Work w;
        Report rep;
        Report::NearGaps ng;
        Plain(const Work& a, const Report& b, const Report::NearGaps& c) : w(a), rep(b), ng(c) {}
    };
    std::optional<Plain> plain;
    {
        using GapResult = Report::NearGaps::Result;
        Report::NearGaps ng;
        const auto empty_rows = [&](Work& x) {
            Report* const keep = x.report;
            x.report = nullptr;
            Layout layout;
            LayoutSource source;
            emit(x, layout, source);
            x.report = keep;
            std::pair<std::size_t, double> sum{0, 0.0};
            for (const auto& g : spacing_gaps(slice, layout, source)) {
                ++sum.first;
                sum.second += g.metres;
            }
            return sum;
        };
        const auto before = empty_rows(w);
        ng.wide = ng.left = before.first;
        ng.metres = ng.metres_left = before.second;
        detail::HeldFaults held;
        const auto near = before.first > 0 ? detail::near_runs(rows_kept) : std::vector<detail::NearRuns>{};
        std::optional<Work> near_kept, climbed; // the rows of the drawing kept, before it was drawn
        Report near_kept_rep;
        for (int attempt = 0; attempt < 6 && before.first > 0; ++attempt) {
            detail::NearGapMoves moves;
            auto moved = detail::close_near_gaps(rows_kept, near, moves, held, mains);
            if (!moved) break;
            Report g_rep = rows_kept_rep;
            Work& g = *moved;
            g.report = &g_rep;
            Work g_rows = g;
            Report g_rows_rep = g_rep;
            const std::size_t islands_over = detail::wide_islands(g);
            const Faults most = faults(w);
            const bool laid_out = lay_out(g, g_rep, &most);
            const bool more = !laid_out || !no_worse(faults(g), most);
            const auto after = more ? before : empty_rows(g);
            ng.tries = static_cast<std::size_t>(attempt) + 1;
            ng.result = more                                             ? GapResult::more_faults
                        : g_rep.labels_last > rep.labels_last           ? GapResult::more_labels
                        : g_rep.last_pass < rep.last_pass               ? GapResult::lengths_lost
                        : islands_over > detail::wide_islands(rows_kept) ? GapResult::wider_islands
                        : after.second >= before.second                 ? GapResult::no_closer
                                                                        : GapResult::kept;
            if (ng.result == GapResult::more_faults) {
                if (!hold_new(g, held)) break;
                continue;
            }
            if (ng.result != GapResult::kept) break;
            ng.moves = moves.moves;
            ng.steps = moves.steps;
            ng.left = after.first;
            ng.metres_left = after.second;
            const Report was = rep;
            w = std::move(g);
            rep = std::move(g_rep);
            w.report = &rep;
            rep.soft_rows = was.soft_rows;
            rep.platform_gaps = was.platform_gaps;
            rep.island_gaps = was.island_gaps;
            rep.main_lines = was.main_lines;
            near_kept = std::move(g_rows);
            near_kept_rep = std::move(g_rows_rep);
            break;
        }
        // Then the ways no higher than they must be (near_rows.cpp, close_climbs), from the rows drawn now:
        // kept where that drawing is no worse by the same tests, no more metres of near neighbours have
        // an empty row between them, and its ways climb less.
        {
            using ClimbResult = Report::Climbs::Result;
            Report::Climbs cl;
            Work& start = near_kept ? *near_kept : rows_kept;
            const Report& start_rep = near_kept ? near_kept_rep : rows_kept_rep;
            cl.rows = cl.rows_left = detail::climbs(w);
            detail::HeldFaults held_climbs;
            const auto beside = cl.rows > 0 ? detail::near_runs(start) : std::vector<detail::NearRuns>{};
            const double metres = ng.metres_left;
            for (int attempt = 0; attempt < 6 && cl.rows > 0; ++attempt) {
                detail::NearGapMoves moves;
                auto moved = detail::close_climbs(start, beside, moves, held_climbs, mains);
                if (!moved) break;
                Report g_rep = start_rep;
                Work& g = *moved;
                g.report = &g_rep;
                Work g_rows = g;
                const std::size_t islands_over = detail::wide_islands(g);
                const Faults most = faults(w);
                const bool laid_out = lay_out(g, g_rep, &most);
                const bool more = !laid_out || !no_worse(faults(g), most);
                const auto after = more ? before : empty_rows(g);
                const std::size_t left = more ? cl.rows : detail::climbs(g);
                ++cl.tries;
                cl.result = more                                         ? ClimbResult::more_faults
                            : g_rep.labels_last > rep.labels_last       ? ClimbResult::more_labels
                            : islands_over > detail::wide_islands(start) ? ClimbResult::wider_islands
                            : after.second > metres + 1.0                ? ClimbResult::farther
                            : left >= cl.rows                            ? ClimbResult::no_lower
                                                                         : ClimbResult::kept;
                if (cl.result == ClimbResult::more_faults) {
                    if (!hold_new(g, held_climbs)) break;
                    continue;
                }
                if (cl.result != ClimbResult::kept) break;
                cl.rows_left = left;
                ng.left = after.first;
                ng.metres_left = after.second;
                const Report was = rep;
                w = std::move(g);
                rep = std::move(g_rep);
                w.report = &rep;
                rep.soft_rows = was.soft_rows;
                rep.platform_gaps = was.platform_gaps;
                rep.island_gaps = was.island_gaps;
                rep.main_lines = was.main_lines;
                climbed = std::move(g_rows);
                break;
            }
            rep.climbs = cl;
        }
        std::vector<detail::Street> ladders;
        // A ladder's switches on one line, from one of its first on (straighten_streets). A way that is a slant itself
        // on that drawing (Work::Slants::links) has no row there: the ladder is not drawn by it.
        const auto on_line = [](const Work& x, const detail::Street& s) -> std::size_t {
            const auto no_row = [&](const std::uint32_t run) { return x.runs[run].unit < 0; };
            if (no_row(s.last)) return 0;
            detail::Street part = s;
            auto& at = part.switches;
            const auto off = std::find_if(at.rbegin(), at.rend(), [&](const auto& y) { return no_row(y.run) || x.nodes[y.node].row != detail::street_row(x, y); });
            at.erase(at.begin(), off.base());
            return at.size() >= std::min(detail::least_ladder, s.switches.size()) && detail::street_in_order(x, part) ? at.size() : 0;
        };
        const auto on_lines = [&](const Work& x, Report::Streets& st) {
            st.straight = 0;
            st.ladders.clear();
            for (const auto& s : ladders) {
                auto& at = st.ladders.emplace_back();
                for (const auto& k : s.switches) at.switches += (at.switches.empty() ? "" : "-") + x.nodes[k.node].number;
                at.count = s.switches.size();
                at.on_line = on_line(x, s);
                if (at.on_line == at.count) ++st.straight;
            }
        };
        // Then the ladders of switches as slanting lines (streets.cpp; near_rows.cpp, straighten_streets), from
        // the rows drawn now: all of them, kept where that drawing is no worse by the same tests. Where it has
        // faults the drawing kept has not, the lines at those keep the rows between them, as above, three
        // drawings at most: a ladder that needs them otherwise is left out, the others stay. Else the ladders
        // one after another, the longest first, each checked up to the last solution, twelve drawings at most
        // (a big station's takes a second), and the ones that pass together. A console's drawing only: its
        // labels are what the tests count, and an overview is no console's.
        if (options.spaced()) {
            using StreetResult = Report::Streets::Result;
            Report::Streets st;
            const Work start = climbed ? *climbed : near_kept ? *near_kept : rows_kept;
            const Report& start_rep = near_kept ? near_kept_rep : rows_kept_rep;
            const auto count = [&](const std::vector<detail::Street>& all) {
                return static_cast<std::size_t>(std::count_if(all.begin(), all.end(), [&](const auto& s) { return on_line(w, s) == s.switches.size(); }));
            };
            ladders = detail::find_streets(start);
            st.found = ladders.size();
            st.before = st.straight = count(ladders);
            const auto beside = st.before < st.found ? detail::near_runs(start) : std::vector<detail::NearRuns>{};
            detail::HeldFaults held_streets;
            bool more_held = false; // the last drawing's faults, held for the next
            const long long with_none = detail::rows_cost(w, mains); // no drawing's rows cost more
            long long least = with_none;
            // The ladders of the drawings kept, each as it was then and as it is now: none loses a switch to a later one.
            std::vector<std::pair<detail::Street, detail::Street>> drawn;
            // `check`: up to the last solution only (lay_out), nothing kept of it.
            const auto draw_once = [&](const std::vector<detail::Street>& set, const bool check) {
                detail::NearGapMoves moves;
                auto moved = detail::straighten_streets(start, beside, moves, held_streets, mains, set);
                if (!moved) {
                    st.result = StreetResult::no_room;
                    return false;
                }
                Report g_rep = start_rep;
                Work& g = *moved;
                g.report = &g_rep;
                Work g_rows = g;
                const std::size_t islands_over = detail::wide_islands(g);
                const Faults most = faults(w);
                const bool laid_out = lay_out(g, g_rep, &most, check);
                const bool more = !laid_out || !no_worse(faults(g), most) || detail::main_turns(g) > detail::main_turns(w) ||
                                  detail::main_steps(g, mains) > detail::main_steps(w, mains);
                const auto after = more || check ? before : empty_rows(g);
                const long long cost = detail::rows_cost(g, mains);
                std::size_t lamps = 0, lamps_now = 0; // a console's texts over a signal's lamps
                if (!more && !check) {
                    (void)label_pairs(w, &lamps);
                    (void)label_pairs(g, &lamps_now);
                }
                ++st.tries;
                const bool labels = !check && (g_rep.labels_last > rep.labels_last || lamps_now > lamps);
                const bool broken = std::any_of(drawn.begin(), drawn.end(), [&](const auto& s) { return on_line(g, s.second) < on_line(w, s.first); });
                st.result = more                                         ? StreetResult::more_faults
                            : broken                                     ? StreetResult::no_room
                            : labels                                     ? StreetResult::more_labels
                            : islands_over > detail::wide_islands(start) ? StreetResult::wider_islands
                            : cost > least                               ? StreetResult::dearer
                                                                         : StreetResult::kept;
                if (st.result == StreetResult::more_faults) more_held = hold_new(g, held_streets);
                if (st.result != StreetResult::kept) return false;
                least = cost;
                if (check) return true;
                ng.left = after.first;
                ng.metres_left = after.second;
                const Report was = rep;
                w = std::move(g);
                rep = std::move(g_rep);
                w.report = &rep;
                rep.soft_rows = was.soft_rows;
                rep.platform_gaps = was.platform_gaps;
                rep.island_gaps = was.island_gaps;
                rep.main_lines = was.main_lines;
                rep.climbs = was.climbs;
                climbed = std::move(g_rows);
                return true;
            };
            // The long ladders first, then those of two switches, then the switches by themselves (find_streets),
            // each over the drawing the ones before gave: together a short one that does not pass took the
            // long ones' places with it, and the drawings to try. Each time found anew: a way sent off to a
            // shorter ladder's switch lies on that one's row, once it is drawn.
            const auto straighten = [&](const std::size_t least_size, const std::size_t most_size, const std::size_t most_tries) {
                std::vector<detail::Street> add, before_it;
                for (const auto& s : detail::find_streets(start, least_size)) {
                    const auto was = std::find_if(drawn.begin(), drawn.end(), [&](const auto& d) { return d.first.switches.front().node == s.switches.front().node; });
                    if (was != drawn.end()) {
                        was->second = s;
                        before_it.push_back(s);
                    } else if (s.switches.size() <= most_size) {
                        add.push_back(s);
                    }
                }
                // On one line already (Work::slants) and drawn as such: nothing to do. Else its columns too are a ladder's.
                const auto as_ladder = [&](const detail::Street& s) {
                    return s.switches.size() < 2 || std::any_of(w.streets.begin(), w.streets.end(), [&](const auto& d) { return d.switches.front().node == s.switches.front().node; });
                };
                if (count(add) == add.size() && std::all_of(add.begin(), add.end(), as_ladder)) return;
                least = with_none;
                auto set = before_it;
                set.insert(set.end(), add.begin(), add.end());
                bool done = false;
                for (int attempt = 0; attempt < 3 && !done; ++attempt) {
                    done = draw_once(set, false);
                    if (st.result != StreetResult::more_faults || !more_held) break;
                }
                if (!done && add.size() > 1) {
                    set = before_it;
                    for (const auto& s : add) {
                        if (st.tries >= most_tries) break;
                        set.push_back(s);
                        if (!draw_once(set, true)) set.pop_back();
                    }
                    least = with_none;
                    for (int attempt = 0; attempt < 3 && set.size() > before_it.size() && !done; ++attempt) {
                        done = draw_once(set, false);
                        if (!done) set.pop_back();
                    }
                }
                if (!done) return;
                drawn.clear();
                for (const auto& s : set) drawn.emplace_back(s, s);
            };
            straighten(3, detail::none, 12);
            straighten(2, 2, st.tries + 8);
            straighten(1, 1, st.tries + 8);
            on_lines(w, st);
            rep.streets = st;
            rep.climbs.rows_left = detail::climbs(w);
        }
        // The ends of lines by the switch they come from (rows.cpp, LowThroat): all of them, else each by itself, kept
        // where that drawing is no worse by the same tests and no wider.
        if (const auto throats = options.spaced() ? detail::low_throats(w) : std::vector<detail::LowThroat>{}; !throats.empty()) {
            rep.low_throats.found = throats.size();
            const Work start = climbed ? *climbed : near_kept ? *near_kept : rows_kept;
            const Report& start_rep = near_kept ? near_kept_rep : rows_kept_rep;
            const auto low = [&](const std::set<std::uint32_t>& set) {
                Work g = start;
                Report g_rep = start_rep;
                g.report = &g_rep;
                g.low_throats = set;
                const Faults most = faults(w);
                if (!lay_out(g, g_rep, &most) || !no_worse(faults(g), most) || detail::main_turns(g) > detail::main_turns(w) || columns_of(g) > columns_of(w) + 1e-6) return false;
                std::size_t lamps = 0, lamps_now = 0;
                (void)label_pairs(w, &lamps);
                (void)label_pairs(g, &lamps_now);
                const auto after = empty_rows(g);
                if (g_rep.labels_last > rep.labels_last || lamps_now > lamps || after.second > ng.metres_left + 1.0) return false;
                std::tie(ng.left, ng.metres_left) = after;
                const Report was = rep;
                w = std::move(g);
                rep = std::move(g_rep);
                w.report = &rep;
                rep.soft_rows = was.soft_rows;
                rep.platform_gaps = was.platform_gaps;
                rep.island_gaps = was.island_gaps;
                rep.main_lines = was.main_lines;
                rep.climbs = was.climbs;
                rep.streets = was.streets;
                rep.low_throats = {throats.size(), set.size()};
                return true;
            };
            std::set<std::uint32_t> all, kept;
            for (const auto& t : throats) all.insert(t.throat);
            if (!low(all) && all.size() > 1)
                for (const auto v : all) {
                    kept.insert(v);
                    if (!low(kept)) kept.erase(v);
                }
        }
        // The switches one way of which goes back beside another here (goes_back), on the layout as it would be written.
        const auto back = [&](Work& x) {
            Report* const keep = x.report;
            x.report = nullptr;
            Layout layout;
            LayoutSource source;
            emit(x, layout, source);
            x.report = keep;
            std::vector<std::uint32_t> out;
            for (std::size_t i = 0; i < layout.switches.size(); ++i)
                if (goes_back(layout.switches[i]))
                    for (std::uint32_t v = 0; v < x.nodes.size(); ++v)
                        if (x.nodes[v].kind == detail::Node::Kind::switch_ && x.nodes[v].slice_node == source.switches[i].node) out.push_back(v);
            return out;
        };
        // The scissors' switches off their track's row (rows.cpp, BentScissors): on it, all of them, else each by itself,
        // kept where that drawing is no worse by the same tests and no wider.
        if (auto bent = options.spaced() ? detail::bent_scissors(w) : std::vector<detail::BentScissors>{}; !bent.empty()) {
            const std::size_t all_bent = bent.size();
            rep.scissors.found = all_bent;
            const Work start = climbed ? *climbed : near_kept ? *near_kept : rows_kept;
            const Report start_rep = near_kept ? near_kept_rep : rows_kept_rep;
            // What the rows alone say, before the columns are found (most of a drawing's time): the ones that stay off it.
            {
                Work rows = start;
                rows.low_throats = w.low_throats;
                for (const auto& b : bent) rows.on_track.insert(b.node);
                detail::place_free_nodes(rows);
                std::erase_if(bent, [&](const auto& b) { return rows.nodes[b.node].row != rows.nodes[b.to].row; });
            }
            const auto on_track = [&](const std::set<std::uint32_t>& set) {
                ++rep.scissors.tries;
                Work g = start;
                Report g_rep = start_rep;
                g.report = &g_rep;
                g.low_throats = w.low_throats;
                g.on_track = set;
                g.scale_most = w.track_scale;
                const Faults most = faults(w);
                if (!lay_out(g, g_rep, &most) || !no_worse(faults(g), most) || detail::main_turns(g) > detail::main_turns(w) || columns_of(g) > columns_of(w) + 1e-6 || back(g).size() > back(w).size()) return false;
                // Two rows apart the tracks have their crossing in the row between them: not an empty one.
                double crossing = 0.0;
                for (const auto& b : bent) {
                    if (!set.contains(b.node)) continue;
                    if (g.nodes[b.node].row != g.nodes[b.to].row) return false;
                    for (const auto r : b.runs) crossing += w.runs[r].length;
                }
                std::size_t lamps = 0, lamps_now = 0;
                (void)label_pairs(w, &lamps);
                (void)label_pairs(g, &lamps_now);
                const auto after = empty_rows(g);
                if (g_rep.labels_last > rep.labels_last || lamps_now > lamps || after.second > ng.metres_left + crossing + 1.0) return false;
                std::tie(ng.left, ng.metres_left) = after;
                const Report was = rep;
                w = std::move(g);
                rep = std::move(g_rep);
                w.report = &rep;
                rep.soft_rows = was.soft_rows;
                rep.platform_gaps = was.platform_gaps;
                rep.island_gaps = was.island_gaps;
                rep.main_lines = was.main_lines;
                rep.climbs = was.climbs;
                rep.streets = was.streets;
                rep.low_throats = was.low_throats;
                rep.scissors = {all_bent, was.scissors.tries, set.size()};
                return true;
            };
            std::set<std::uint32_t> all, kept;
            for (const auto& b : bent) all.insert(b.node);
            if (!all.empty() && !on_track(all) && all.size() > 1)
                for (const auto v : all) {
                    kept.insert(v);
                    if (!on_track(kept)) kept.erase(v);
                }
        }
        // The lines that run straight on over a switch on the ground and leave their row for it here, a way beside them
        // going back (near_rows.cpp, straight_ways): level over it, all of them, else each by itself, kept where that
        // drawing is no worse by the same tests, no wider, no taller, and has fewer such switches.
        if (options.spaced()) {
            auto backs = back(w);
            const auto ways = backs.empty() ? std::vector<detail::StraightWay>{} : detail::straight_ways(w, backs);
            rep.straight_ways.found = ways.size();
            for (const auto& way : ways) rep.straight_ways.switches.push_back(w.nodes[way.node].number);
            if (!ways.empty()) {
                const Work start = climbed ? *climbed : near_kept ? *near_kept : rows_kept;
                const Report start_rep = near_kept ? near_kept_rep : rows_kept_rep;
                const auto beside = detail::near_runs(start);
                const auto level = [&](const std::vector<detail::StraightWay>& set, const bool whole, const bool slants) {
                    detail::NearGapMoves moves;
                    auto moved = detail::level_ways(start, beside, moves, mains, set, whole, slants);
                    if (!moved) return false;
                    Work& g = *moved;
                    Report g_rep = start_rep;
                    g.report = &g_rep;
                    g.low_throats = w.low_throats;
                    g.on_track = w.on_track;
                    const auto by_switch = [](const Work& x) { return std::count_if(x.nodes.begin(), x.nodes.end(), [](const auto& n) { return n.low; }); };
                    // What the rows alone say, before the columns are found (most of a drawing's time).
                    {
                        Work rows = g;
                        detail::place_free_nodes(rows);
                        if (rows.max_row - rows.min_row > w.max_row - w.min_row || detail::rows_cost(rows, mains) > detail::rows_cost(w, mains) ||
                            detail::main_steps(rows, mains) > detail::main_steps(w, mains) || by_switch(rows) < by_switch(w))
                            return false;
                    }
                    ++rep.straight_ways.tries;
                    const Faults most = faults(w);
                    if (!lay_out(g, g_rep, &most) || !no_worse(faults(g), most) || detail::main_turns(g) > detail::main_turns(w) || columns_of(g) > columns_of(w) + 1e-6 ||
                        g_rep.labels_last > rep.labels_last)
                        return false;
                    const auto after = empty_rows(g);
                    const auto now = back(g);
                    std::size_t lamps = 0, lamps_now = 0;
                    (void)label_pairs(w, &lamps);
                    (void)label_pairs(g, &lamps_now);
                    if (lamps_now > lamps || after.second > ng.metres_left + 1.0 || now.size() >= backs.size()) return false;
                    if (!plain) plain.emplace(w, rep, ng);
                    std::tie(ng.left, ng.metres_left) = after;
                    backs = now;
                    const Report was = rep;
                    w = std::move(g);
                    rep = std::move(g_rep);
                    w.report = &rep;
                    rep.soft_rows = was.soft_rows;
                    rep.platform_gaps = was.platform_gaps;
                    rep.island_gaps = was.island_gaps;
                    rep.main_lines = was.main_lines;
                    rep.climbs = was.climbs;
                    rep.climbs.rows_left = detail::climbs(w);
                    rep.streets = was.streets;
                    on_lines(w, rep.streets);
                    rep.low_throats = was.low_throats;
                    rep.scissors = was.scissors;
                    rep.straight_ways = was.straight_ways;
                    rep.straight_ways.level = set.size();
                    return true;
                };
                // The straighter first: the whole line on one row, then what lies at the switch only.
                const auto any = [&](const std::vector<detail::StraightWay>& set) {
                    for (const bool whole : {true, false})
                        for (const bool slants : {false, true})
                            if ((!slants || std::any_of(set.begin(), set.end(), [](const auto& s) { return !s.beside.empty(); })) && level(set, whole, slants)) return true;
                    return false;
                };
                if (!any(ways) && ways.size() > 1) {
                    std::vector<detail::StraightWay> kept;
                    for (const auto& way : ways) {
                        kept.push_back(way);
                        if (!any(kept)) kept.pop_back();
                    }
                }
            }
        }
        const auto explain = [&](const Work& on, Report& r, const Report::NearGaps& gaps) {
            r.climbs.humps = detail::humps(on, 300.0);
            r.near_gaps = gaps;
            if (!options.explain || before.first == 0) return;
            Work x = on;
            x.report = nullptr;
            Layout layout;
            LayoutSource source;
            emit(x, layout, source);
            r.near_gaps.gaps = spacing_gaps(slice, layout, source);
            if (climbed) detail::near_gap_reasons(*climbed, near, {}, false, r.near_gaps.gaps);
            else detail::near_gap_reasons(rows_kept, near, held, ng.result == GapResult::kept, r.near_gaps.gaps);
        };
        explain(w, rep, ng);
        if (plain) explain(plain->w, plain->rep, plain->ng);
    }
    const auto finish = [&] {
        // The finished drawing's last solution again with the number over each of two tracks that have the same one
        // (labels.cpp, Work::numbers), kept where it has no more faults and no more labels over one another, over
        // lamps or over a line: chosen before, such a label more or less took another drawing's rows (Нижневолжск).
        const auto again = [&](Work& y, Report& y_rep) {
            y.report = &y_rep;
            y.length_rule = true;
            y.label_pairs = drawn_pairs;
            const std::vector<double> order = y.column_order;
            if (y.sides_after) {
                y.labels_off_platforms = false;
                detail::label_items(y);
            }
            detail::assign_columns(y, &order);
            if (y.sides_after) {
                y.labels_off_platforms = true;
                detail::label_items(y);
            }
            y.length_rule = false;
            y.label_pairs = nullptr;
        };
        const auto labels_of = [&](Work& x) {
            std::size_t lamps = 0, lines = 0;
            const std::size_t pairs = label_pairs(x, &lamps, &lines);
            return std::array<std::size_t, 3>{pairs, lamps, lines};
        };
        const auto as_good = [&](Work& y, const Report& y_rep) {
            if (!no_worse(faults(y), faults(w)) || y_rep.dropped_constraints > rep.dropped_constraints || detail::main_turns(y) > detail::main_turns(w)) return false;
            // Where the labels' sides came after the columns none of these was ever kept: one more label's room asked
            // for in them read as a constraint dropped. Kept there now, but not for a wider station.
            if (y.sides_after && columns_of(y) > columns_of(w) + 1e-6) return false;
            const auto now = labels_of(y), was = labels_of(w);
            return now[0] <= was[0] && now[1] <= was[1] && now[2] <= was[2];
        };
        // A dead end that runs on through lines it does not cross on the ground (a tester, 2026-12-31,
        // Краснодарская's 27, which turns away from the station there: «что за несуществующее пересечение?») stops
        // short of them, of the nearest to its switch that can be: along the station it then ends before that line,
        // and its length is not asked for. The last solution once more so, kept where it has fewer extra crossings.
        if (options.spaced() && std::get<0>(faults(w)) > 0) {
            int tries = 0;
            for (const auto& d : detail::dead_ends_across(w)) {
                for (const auto& at : d.slants) {
                    const double s = at.s + (d.right ? -0.5 : 0.5);
                    if (d.right ? s <= w.nodes[d.before].s + 0.5 : s >= w.nodes[d.before].s - 0.5) continue; // its signal stands past the line
                    if (++tries > 8) break;
                    Work y = w;
                    Report y_rep = rep;
                    y.nodes[d.stop].s = s;
                    if (d.stop < y.column_order.size() && at.var < y.column_order.size())
                        y.column_order[d.stop] = y.column_order[at.var] + at.off + (d.right ? -1.0 : 1.0);
                    y.cut_short.insert(d.run);
                    again(y, y_rep);
                    if (std::get<0>(faults(y)) >= std::get<0>(faults(w)) || !as_good(y, y_rep)) continue;
                    rep.dropped_constraints = y_rep.dropped_constraints;
                    w = std::move(y);
                    w.report = &rep;
                    break;
                }
            }
        }
        for (const auto numbers : {Work::Numbers::each, Work::Numbers::level}) {
            if (!options.spaced()) break;
            Work y = w;
            Report y_rep = rep;
            y.numbers = numbers;
            detail::label_items(y);
            if (y.track_labels.size() == w.track_labels.size()) break; // no such tracks
            again(y, y_rep);
            if (!as_good(y, y_rep)) continue;
            rep.dropped_constraints = y_rep.dropped_constraints;
            w = std::move(y);
            w.report = &rep;
            break;
        }
        // The level crossings' roads each in one column (columns.cpp, road_rule): the finished drawing's last
        // solution once more with them, kept where it has no more faults, no more constraints dropped and no more
        // labels over one another.
        if (options.spaced() && !slice.roads.empty()) {
            Work y = w;
            Report y_rep = rep;
            y.road_rule = true;
            again(y, y_rep);
            y.road_rule = false;
            rep.roads = {};
            std::size_t in_line = 0;
            for (const auto& road : y.roads_drawn) {
                if (road.tracks < 2) continue;
                ++rep.roads.found;
                if (road.in_line > 0) ++in_line;
                if (road.in_line == road.tracks) ++rep.roads.straight;
            }
            if (in_line > 0 && as_good(y, y_rep)) {
                rep.dropped_constraints = y_rep.dropped_constraints;
                rep.roads.kept = true;
                w = std::move(y);
                w.report = &rep;
            }
            if (!rep.roads.kept) rep.roads.straight = 0;
        }
        // The signals abreast before a throat each group in one column (columns.cpp, abreast_rule), the same way: kept
        // where more of the groups stand so, no road is bent for it and nothing else is worse.
        if (options.spaced()) {
            const auto groups = detail::abreast_signals(w);
            rep.abreast = {};
            rep.abreast.found = groups.size();
            rep.abreast.before = rep.abreast.straight = detail::abreast_in_column(w, groups);
            if (rep.abreast.before < groups.size()) {
                Work y = w;
                Report y_rep = rep;
                y.road_rule = rep.roads.kept;
                y.abreast_rule = true;
                again(y, y_rep);
                y.road_rule = y.abreast_rule = false;
                bool roads = true;
                for (std::size_t r = 0; rep.roads.kept && r < w.roads_drawn.size(); ++r) roads = roads && r < y.roads_drawn.size() && y.roads_drawn[r].in_line >= w.roads_drawn[r].in_line;
                const std::size_t straight = detail::abreast_in_column(y, groups);
                if (roads && straight > rep.abreast.before && as_good(y, y_rep)) {
                    rep.dropped_constraints = y_rep.dropped_constraints;
                    rep.abreast.straight = straight;
                    rep.abreast.kept = true;
                    w = std::move(y);
                    w.report = &rep;
                }
            }
        }
        drawing.rows_cost = detail::rows_cost(w, mains);
        rep.main_lines.steps_left = detail::main_steps(w, mains, &drawing.joints);
        drawing.slips = w.slips.size();
        rep.main_lines.turns = detail::main_turns(w, &rep.main_lines.turns_at);
        detail::count_crossings(w, rep);
        emit(w, out.layout, out.source, true);
        clear_platforms(out.layout, whole_view(out.layout, options));
        keep_label_sides(out, slice, options);
        if (options.spaced()) {
            ease_label_pairs(out.layout, whole_view(out.layout, options));
            numbers_by_strokes(out.layout, whole_view(out.layout, options));
        }

        for (const auto& n : slice.nodes)
            if (n.kind == Slice::Node::Kind::switch_) ++rep.switches;
        rep.switches_placed = out.layout.switches.size();
        rep.back_switches = 0;
        for (const auto& s : out.layout.switches)
            if (goes_back(s)) ++rep.back_switches;
        rep.tracks = slice.tracks.size();
        // A track is placed with a piece of its own, or by its parts: «5» drawn
        // as «5А» and «5Б».
        std::set<std::string> placed;
        for (const auto& tl : w.track_labels) placed.insert(slice.tracks[static_cast<std::size_t>(tl.track)].number);
        const auto by_parts = [&](const std::string& number) {
            for (const char* letter : {"А", "Б", "В", "Г"})
                if (placed.contains(number + letter)) return true;
            return false;
        };
        rep.tracks_placed = 0;
        for (const auto& t : slice.tracks)
            if (placed.contains(t.number) || by_parts(t.number)) ++rep.tracks_placed;
        rep.signals = slice.signals.size();
        rep.signals_placed = out.layout.signals.size();
        double c0 = 1e300, c1 = -1e300;
        for (const auto& t : out.layout.tracks) {
            c0 = std::min({c0, t.a.x, t.b.x});
            c1 = std::max({c1, t.a.x, t.b.x});
        }
        rep.columns = c0 <= c1 ? static_cast<int>(std::lround(c1 - c0)) : 0;
        rep.rows = w.max_row - w.min_row + 1;
        rep.whole = count_labels(out.layout, whole_view(out.layout, options));
        for (const auto& t : slice.tracks)
            if (!placed.contains(t.number) && !by_parts(t.number))
                rep.lines.push_back(ui::trf("track %s has no piece of its own on the diagram", t.number.c_str()));
    };
    finish();
    // The drawing chosen among the ways to draw the station is the plain one; the straighter stands beside it.
    if (plain) {
        auto level = std::make_shared<Drawing>(std::move(drawing));
        drawing = {};
        rep = std::move(plain->rep);
        w = std::move(plain->w);
        w.report = &rep;
        finish();
        if (straighter(*level, drawing)) drawing.level = std::move(level);
    }
    return drawing;
}

// The same, with what it took.
Drawing draw_counted(const Work& prepared, const Report& found, const std::vector<std::vector<std::uint32_t>>& mains, const std::span<const Edit> edits,
                     const std::tuple<std::size_t, std::size_t, std::size_t>* const most_faults = nullptr) {
    detail::effort() = {.drawings = 1};
    Drawing d = draw(prepared, found, mains, edits, most_faults);
    d.effort = detail::effort();
    return d;
}

// These of the station's double slips with their other line level.
void turn_slips(Work& w, const std::vector<std::size_t>& turned) {
    for (const auto k : turned) detail::set_slip_lines(w, w.slips[k], w.slips[k].cross, w.slips[k].level);
}

// The double slips' lines to try level (each: the slips turned): the slip whose rows cost the least
// with its other line level, the second one, and as many of them together as cost less so; `better`: the
// slips that cost less each by itself. By the rows as they are found (assign_rows), no columns: some
// milliseconds each.
std::vector<std::vector<std::size_t>> slips_to_turn(const Work& prepared, const std::vector<std::vector<std::uint32_t>>& mains, std::size_t& better) {
    better = 0;
    std::vector<std::vector<std::size_t>> out;
    if (prepared.slips.empty()) return out;
    const auto cost = [&](const std::vector<std::size_t>& turned) {
        Work w = prepared;
        w.report = nullptr;
        w.join_slips = true;
        turn_slips(w, turned);
        detail::assign_rows(w);
        detail::place_free_nodes(w);
        return detail::rows_cost(w, mains);
    };
    const long long as_is = cost({});
    std::vector<std::pair<long long, std::size_t>> each;
    for (std::size_t k = 0; k < prepared.slips.size(); ++k)
        if (const auto c = cost({k}); c < as_is) each.emplace_back(c, k);
    std::sort(each.begin(), each.end());
    better = each.size();
    for (std::size_t k = 0; k < each.size() && k < 2; ++k) out.push_back({each[k].second});
    if (each.size() < 2) return out;
    std::vector<std::size_t> together{each.front().second};
    long long least = each.front().first;
    for (std::size_t k = 1; k < each.size(); ++k) {
        together.push_back(each[k].second);
        if (const auto c = cost(together); c < least) least = c;
        else together.pop_back();
    }
    if (together.size() > 1) out.push_back(std::move(together));
    return out;
}

} // namespace

BuildResult build(const Slice& slice, const std::span<const Edit> edits, const BuildOptions& options) {
    const auto started = std::chrono::steady_clock::now();
    Report found;
    Work w;
    w.slice = &slice;
    w.options = options;
    w.report = &found;
    detail::prepare(w);
    // The plan's crossings, the same for every drawing tried below (crossings.cpp): worked out once.
    w.real_edge_pairs = std::make_shared<std::set<std::pair<std::uint32_t, std::uint32_t>>>(detail::real_crossing_edges(w));
    detail::find_runs(w);
    w.real_runs = std::make_shared<const std::vector<std::pair<std::uint32_t, std::uint32_t>>>(detail::real_crossing_runs(w, *w.real_edge_pairs));
    detail::find_slips(w);
    w.near_on_ground = std::make_shared<const std::vector<detail::NearRuns>>(detail::near_on_ground(w));
    const auto mains = detail::main_lines(w);
    w.main_edges.assign(w.edges.size(), 0);
    for (std::size_t e = 0; e < w.edges.size(); ++e)
        for (const auto& line : mains)
            if (w.edges[e].run != detail::none && std::find(line.begin(), line.end(), w.edges[e].run) != line.end()) w.main_edges[e] = 1;
    // A double slip's level line is the one along the station's way there; the other one where the station
    // lies better so (a dispatcher among the testers, 2026-12-28, on Околицы's 38-34: a dead-end track that
    // must lie over its neighbours held the slip level with it, and the way through it climbed four rows
    // and came down again). Drawn as they are found first. Then with each of slips_to_turn's turned, and with
    // none where the first drawing has a slip that is no slip on it: a slip's level line one line through it
    // (Work::join_slips), the lines that cross on site free of any order (Work::free_crossings: Околицы's
    // 40-32 kept past 38-28 had switch 28 drawn a column from 40 and their numbers by each other's switch);
    // side by side (a big station's drawing takes a second), the main lines stepping only where the first one's do.
    // Of the ones with no more extra crossings, bad switches and overlaps together, turns and steps of a main line
    // or labels over one another than the first has, the one that costs the least, by its rows and those faults.
    Report::Slips slips;
    slips.found = w.slips.size();
    Report::Effort effort;
    const auto took = [&](const Drawing& d) {
        effort.drawings += d.effort.drawings;
        effort.layouts += d.effort.layouts;
        effort.solutions += d.effort.solutions;
        effort.constraints += d.effort.constraints;
        effort.labels += d.effort.labels;
    };
    std::vector<std::vector<std::size_t>> sets;
    // Three of them to begin with, side by side: the switches as their tracks lie, those at a slant's end on the
    // nearer way's row, and the short ways between them slants as well (Work::slants). The first, unless another
    // has fewer faults, a switch with a way going back beside the slant one of them, and costs less by its rows and
    // those faults together (by the rows alone the third always would: a slant has no row to climb to). A main line
    // turns at no more switches for it. A console's drawing only, as the ladders.
    using Slants = Work::Slants;
    constexpr long long fault = 2000; // metre-rows
    Drawing best;
    {
        const auto faults = [&](const Drawing& d) {
            const Report& r = d.result.report;
            return fault * static_cast<long long>(r.extra_crossings + r.bad_switches + r.overlaps + r.main_lines.turns) +
                   fault / 2 * static_cast<long long>(r.whole.overlaps + r.back_switches) + fault / 4 * static_cast<long long>(r.whole.on_tracks);
        };
        const auto drawn = [&w, &found, &mains, edits](const Slants slants) {
            Work t = w;
            t.slants = slants;
            return draw_counted(t, found, mains, edits);
        };
        // And beside them the slips to turn: from what is found so far, as they are.
        auto to_turn = std::async(std::launch::async, [&w, &mains, &slips] { return slips_to_turn(w, mains, slips.better); });
        std::vector<std::pair<Slants, std::future<Drawing>>> other;
        for (const auto s : {Slants::switches, Slants::links})
            if (options.spaced()) other.emplace_back(s, std::async(std::launch::async, drawn, s));
        best = drawn(Slants::none);
        took(best);
        sets = to_turn.get();
        for (auto& [slants, drawing] : other) {
            Drawing d = drawing.get();
            took(d);
            if (d.result.report.main_lines.turns <= best.result.report.main_lines.turns && faults(d) < faults(best) && d.rows_cost + faults(d) < best.rows_cost + faults(best)) {
                best = std::move(d);
                w.slants = slants;
            }
        }
    }
    bool pair = false; // two slips whose ways cross (slip_ways_cross)
    for (std::size_t i = 0; i < w.slips.size(); ++i)
        for (std::size_t j = i + 1; j < w.slips.size(); ++j) pair = pair || detail::slip_ways_cross(w, w.slips[i], w.slips[j]);
    if (best.slips < w.slips.size() || pair) sets.emplace_back();
    slips.tries = sets.size();
    const std::set<std::pair<std::uint32_t, std::uint32_t>> joints(best.joints.begin(), best.joints.end());
    const std::size_t bad_or_over = best.result.report.bad_switches + best.result.report.overlaps;
    const auto most_faults = std::make_tuple(best.result.report.extra_crossings, bad_or_over, bad_or_over);
    std::vector<std::future<Drawing>> others;
    for (std::size_t k = 0; k < sets.size(); ++k) {
        const auto& set = sets[k];
        others.push_back(std::async(std::launch::async, [&w, &found, &mains, &joints, &most_faults, edits, &set] {
            Work t = w;
            turn_slips(t, set);
            t.main_joints = joints;
            t.free_crossings = true;
            t.join_slips = true;
            return draw_counted(t, found, mains, edits, &most_faults);
        }));
    }
    {
        const Report as_is = best.result.report;
        const auto cost = [&](const Drawing& d) {
            const Report& r = d.result.report;
            return d.rows_cost + fault * static_cast<long long>(r.extra_crossings + r.bad_switches + r.overlaps);
        };
        long long least = cost(best);
        for (std::size_t k = 0; k < others.size(); ++k) {
            Drawing other = others[k].get();
            took(other);
            if (other.given_up) continue;
            const Report& r = other.result.report;
            if (r.extra_crossings > as_is.extra_crossings || r.bad_switches + r.overlaps > bad_or_over ||
                r.main_lines.turns > as_is.main_lines.turns || r.labels_last > as_is.labels_last || r.whole.overlaps > as_is.whole.overlaps ||
                other.joints.size() > joints.size() || cost(other) >= least)
                continue;
            least = cost(other);
            best = std::move(other);
            slips.turned = sets[k].size();
        }
    }
    if (best.level) best = Drawing(*best.level);
    best.result.report.slips = slips;
    best.result.report.effort = effort;
    best.result.report.milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    return std::move(best.result);
}

Layout park_view(const BuildResult& built, const Slice& slice, const std::string_view park) {
    const PieceEnds ends(built.layout);
    const ParkPart part(built, slice, park, ends);
    if (part.empty) return part.blank(built.layout);
    Layout out = part.view(built, slice, ends);
    out.finish();
    return out;
}

const char* to_string(const PlatformCheck::Fault fault) {
    switch (fault) {
    case PlatformCheck::Fault::none: return "drawn";
    case PlatformCheck::Fault::missing: return "missing";
    case PlatformCheck::Fault::wrong_side: return "wrong side";
    case PlatformCheck::Fault::off_line: return "off its line";
    case PlatformCheck::Fault::short_bar: return "short";
    }
    return "?";
}

std::vector<PlatformCheck> check_platforms(const Slice& slice, const BuildResult& built) {
    const Layout& l = built.layout;
    const auto& src = built.source.pieces;
    // The drawn parts of the slice's pieces: runs of the layout's pieces with one source (an
    // edge between two offsets along its TDB piece), end to end; a platform's metres mapped on
    // each by its length along the run, as emit_platforms maps them.
    struct Part {
        std::uint32_t edge = no_edge, tdb = 0;
        double from = 0.0, to = 0.0;
        std::vector<std::size_t> pieces; // Layout::tracks
    };
    std::vector<Part> parts;
    for (std::size_t i = 0; i < l.tracks.size() && i < src.size(); ++i) {
        const auto& s = src[i];
        if (s.edge == no_edge) continue;
        if (!parts.empty()) {
            auto& p = parts.back();
            const auto& last = l.tracks[p.pieces.back()];
            const bool joined = std::abs(last.b.x - l.tracks[i].a.x) < 1e-6 && std::abs(last.b.y - l.tracks[i].a.y) < 1e-6;
            if (joined && p.edge == s.edge && p.tdb == s.tdb && std::abs(p.from - s.from) < 1e-9 && std::abs(p.to - s.to) < 1e-9) {
                p.pieces.push_back(i);
                continue;
            }
        }
        parts.push_back({s.edge, s.tdb, s.from, s.to, {i}});
    }
    struct Segment {
        double y = 0.0, x0 = 0.0, x1 = 0.0; // a level stretch of the platform's track's line
    };
    constexpr double rounding = 0.03; // rows
    // The columns of a segment the bars beside it on `side` cover, their near edge `most` rows
    // off the line at most, or (`middles`) an island's bar in the middle of its gap: halfway to
    // the next level line on that side (within the rounding), two rows off at most (testers
    // 2026-12-24: the islands narrow, in the middle of a gap of two). Each bar wholly on that
    // side, no other level line between them over their common columns, its near edge within 2.5
    // rows (the nearest such edge into `nearest`).
    const auto beside = [&](const Segment& g, const int side, const double most, const bool middles, double* nearest) {
        std::vector<std::pair<double, double>> cover;
        for (const auto& p : l.platforms) {
            const double bx0 = std::min(p.a.x, p.b.x), bx1 = std::max(p.a.x, p.b.x);
            const double by0 = std::min(p.a.y, p.b.y), by1 = std::max(p.a.y, p.b.y);
            const double c0 = std::max(g.x0, bx0), c1 = std::min(g.x1, bx1);
            if (c1 <= c0) continue;
            if (side > 0 ? by0 < g.y - 1e-9 : by1 > g.y + 1e-9) continue;
            const double near_edge = side > 0 ? by0 - g.y : g.y - by1;
            if (near_edge > 2.5) continue;
            bool between = false;
            double next = 0.0; // the next level line on that side over their common columns (0: none)
            for (const auto& t : l.tracks) {
                if (std::abs(t.a.y - t.b.y) > 1e-9 || std::max(t.a.x, t.b.x) <= c0 || std::min(t.a.x, t.b.x) >= c1) continue;
                const double d = (t.a.y - g.y) * side;
                if (d > 1e-9 && d < near_edge - 1e-9) between = true;
                if (d > 1e-9 && (next == 0.0 || d < next)) next = d;
            }
            if (between) continue;
            if (nearest && (*nearest < 0.0 || near_edge < *nearest)) *nearest = near_edge;
            const bool middle = middles && next > 0.0 && next <= 2.0 + 1e-9 && std::abs(((by0 + by1) / 2 - g.y) * side - next / 2) <= rounding;
            if (near_edge <= most || middle) cover.emplace_back(c0, c1);
        }
        std::sort(cover.begin(), cover.end());
        double sum = 0.0, at = g.x0;
        for (const auto& [c0, c1] : cover) {
            const double from = std::max(at, c0);
            if (c1 > from) sum += c1 - from;
            at = std::max(at, c1);
        }
        return sum;
    };
    std::vector<PlatformCheck> out;
    for (std::size_t pi = 0; pi < slice.platforms.size(); ++pi) {
        const auto& P = slice.platforms[pi];
        PlatformCheck c;
        c.platform = pi;
        c.side = pi < built.source.platform_sides.size() ? built.source.platform_sides[pi] : 0;
        std::vector<Segment> segments;
        for (const auto& part : parts) {
            if (std::abs(part.to - part.from) < 1e-9) continue;
            double total = 0.0;
            for (const auto i : part.pieces) total += std::hypot(l.tracks[i].b.x - l.tracks[i].a.x, l.tracks[i].b.y - l.tracks[i].a.y);
            for (const auto& span : P.spans) {
                if (span.tdb != part.tdb) continue;
                const double lo = std::max(span.from, std::min(part.from, part.to)), hi = std::min(span.to, std::max(part.from, part.to));
                if (hi <= lo) continue;
                const double f0 = (lo - part.from) / (part.to - part.from), f1 = (hi - part.from) / (part.to - part.from);
                const double arc0 = std::min(f0, f1) * total, arc1 = std::max(f0, f1) * total;
                double at = 0.0;
                for (const auto i : part.pieces) {
                    const auto& t = l.tracks[i];
                    const double len = std::hypot(t.b.x - t.a.x, t.b.y - t.a.y);
                    const double s0 = std::max(arc0, at), s1 = std::min(arc1, at + len);
                    if (len > 1e-9 && s1 > s0 && std::abs(t.b.y - t.a.y) < 1e-9) {
                        const double xa = t.a.x + (t.b.x - t.a.x) * (s0 - at) / len, xb = t.a.x + (t.b.x - t.a.x) * (s1 - at) / len;
                        segments.push_back({t.a.y, std::min(xa, xb), std::max(xa, xb)});
                    }
                    at += len;
                }
            }
        }
        double above = 0.0, below = 0.0, above_any = 0.0, below_any = 0.0, near_above = -1.0, near_below = -1.0;
        for (const auto& g : segments) {
            c.want += g.x1 - g.x0;
            above += beside(g, +1, platform_margin + rounding, true, nullptr);
            below += beside(g, -1, platform_margin + rounding, true, nullptr);
            above_any += beside(g, +1, 2.5, false, &near_above);
            below_any += beside(g, -1, 2.5, false, &near_below);
        }
        const int side = c.side != 0 ? c.side : above_any >= below_any ? +1 : -1;
        c.drawn = side > 0 ? above : below;
        c.any = side > 0 ? above_any : below_any;
        c.nearest = side > 0 ? near_above : near_below;
        const double other = side > 0 ? below_any : above_any;
        const double need = 0.75 * c.want - 1e-6;
        using Fault = PlatformCheck::Fault;
        if (segments.empty()) c.fault = Fault::missing;
        else if (c.drawn >= need) c.fault = Fault::none;
        else if (c.any >= need) c.fault = Fault::off_line;
        else if (c.side != 0 && other >= need) c.fault = Fault::wrong_side;
        else if (c.any <= 1e-9 && other <= 1e-9) c.fault = Fault::missing;
        else c.fault = Fault::short_bar;
        out.push_back(c);
    }
    return out;
}

} // namespace openrts::diagram

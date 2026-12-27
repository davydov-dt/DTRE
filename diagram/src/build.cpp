// The builder's passes in their order (builder.hpp), the switches'
// numbers, the sections, the layout with what each of its things stands
// for, and a park's view.

#include "builder_work.hpp"

#include <openrts/core/virtual_path.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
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
    const double axis = (lo + hi) / 2;
    std::vector<std::uint32_t> left, right;
    for (const auto v : sw) (w.nodes[v].number_s < axis ? left : right).push_back(v);
    std::sort(left.begin(), left.end(), [&](const auto a, const auto b) { return std::tie(w.nodes[a].number_s, a) < std::tie(w.nodes[b].number_s, b); });
    std::sort(right.begin(), right.end(), [&](const auto a, const auto b) { return std::tie(w.nodes[b].number_s, a) < std::tie(w.nodes[a].number_s, b); });
    int odd = 1, even = 2;
    for (const auto v : left) {
        w.nodes[v].number = std::to_string(odd);
        odd += 2;
    }
    for (const auto v : right) {
        w.nodes[v].number = std::to_string(even);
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
    const auto count = count_labels(layout, view);
    const double unit = count.unit > 0.0 ? count.unit : 30.0; // px per column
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

// The labels moved off the platforms' bars (labels.cpp, label_items) put no
// more pairs of labels over one another in any view of the station (the
// whole station, each of its parks) than the same drawing with every label
// on its own side (dispatchers 2026-12-24). In a view with more, a moved
// label in a pair that drawing has not goes back over its bar (on its
// backing, draw.cpp), one label of each such pair; again until no view has
// more. The columns stay: only where the labels are drawn changes.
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
    const auto views = [&] {
        std::vector<Pairs> all;
        const auto add = [&](const Layout& layout, const LabelView& view) {
            Pairs p;
            for (const auto& [a, b] : detail::overlapping_labels(layout, view)) p.insert(a < b ? std::make_pair(a, b) : std::make_pair(b, a));
            all.push_back(std::move(p));
        };
        add(L, whole_view(L, options));
        for (const auto& name : slice.parks) add(park_view(out, slice, name), park);
        return all;
    };
    for (const auto& [id, labels] : moved) put(labels, false);
    const auto own = views();
    for (const auto& [id, labels] : moved) put(labels, true);
    for (;;) {
        const auto now = views();
        bool more = false;
        std::set<std::string> back;
        for (std::size_t v = 0; v < now.size() && v < own.size(); ++v) {
            if (now[v].size() <= own[v].size()) continue;
            more = true;
            for (const auto& p : now[v]) {
                if (own[v].contains(p) || back.contains(p.first) || back.contains(p.second)) continue;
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
        for (const auto& id : back) {
            put(moved.at(id), false);
            moved.erase(id);
        }
    }
}

// A console's labels over one another in its window (Краснодар-1's console
// 2026-12-24: switch 152's number over Г1's name, the only pair the sorting
// tracks 19-24 at the station's scale brought, so the length rule left them
// short): a switch's number in a pair goes to the other side of its
// switch (SwitchGlyph::other_side: its place mirrored through the point), else
// a signal's name in it to the other side of its line (other_side), each kept
// where the window then has fewer pairs and no more texts over lamps or over a
// line. build() does it on a console's finished layout, and its labels' counts
// (label_pairs, the length rule's) count after it.
void ease_label_pairs(Layout& L, const LabelView& view) {
    auto count = count_labels(L, view);
    if (count.overlaps == 0) return;
    std::map<std::string, std::size_t> switch_of, signal_of;
    for (std::size_t i = 0; i < L.switches.size(); ++i) switch_of.emplace(detail::switch_label_id(L.switches[i]), i);
    for (std::size_t i = 0; i < L.signals.size(); ++i) signal_of.emplace(detail::signal_label_id(L.signals[i]), i);
    const auto flip = [&](bool& other_side) {
        other_side = !other_side;
        auto now = count_labels(L, view);
        if (now.overlaps < count.overlaps && now.over_lamps <= count.over_lamps && now.on_tracks <= count.on_tracks) {
            count = std::move(now);
            return true;
        }
        other_side = !other_side;
        return false;
    };
    for (const auto& [a, b] : detail::overlapping_labels(L, view)) {
        if (count.overlaps == 0) break;
        bool eased = false;
        for (const std::string* id : {&a, &b})
            if (const auto it = switch_of.find(*id); !eased && it != switch_of.end()) eased = flip(L.switches[it->second].other_side);
        for (const std::string* id : {&a, &b})
            if (const auto it = signal_of.find(*id); !eased && it != signal_of.end()) eased = flip(L.signals[it->second].other_side);
    }
}

void emit(Work& w, Layout& layout, LayoutSource& source) {
    const Slice& sl = *w.slice;
    layout = Layout{};
    source = LayoutSource{};
    layout.station = sl.station;
    const auto lines = detail::drawn_edges(w);
    const auto sw_section = [&](const std::uint32_t v) { return w.nodes[v].number + "СП"; };
    const auto is_switch = [&](const std::uint32_t v) { return w.nodes[v].kind == Node::Kind::switch_; };
    const auto add_part = [&](const std::uint32_t e, const std::vector<Point>& pts, const std::string& section, const double f0, const double f1) {
        const auto& E = w.edges[e];
        const auto& se = sl.edges[E.slice_edge];
        // Along the TDB piece: the low end's offset to the high end's.
        const bool forward = w.low(E) == E.a;
        const double a0 = se.from + (forward ? E.from : E.to);
        const double a1 = se.from + (forward ? E.to : E.from);
        for (std::size_t i = 1; i < pts.size(); ++i) {
            if (std::hypot(pts[i].x - pts[i - 1].x, pts[i].y - pts[i - 1].y) < 1e-9) continue;
            layout.tracks.push_back({section, pts[i - 1], pts[i], 0});
            LayoutSource::Piece p;
            p.edge = E.slice_edge;
            p.tdb = se.tdb;
            p.from = a0 + (a1 - a0) * f0;
            p.to = a0 + (a1 - a0) * f1;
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
        }
        // The parts: [low end's, middle, high end's] by their lengths along the line.
        double cut_lo = 0.0, cut_hi = total;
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
            cut_lo = cut_hi = total / 2;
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
        if (!lo_name.empty() && cut_lo > 1e-9) {
            auto [a, b] = split(rest, cut_lo);
            add_part(e, a, lo_name, 0.0, total > 0 ? cut_lo / total : 0.0);
            rest = b;
            done = cut_lo;
        }
        if (!hi_name.empty() && cut_hi < total - 1e-9) {
            auto [a, b] = split(rest, cut_hi - done);
            if (cut_hi - done > 1e-9) add_part(e, a, middle, total > 0 ? done / total : 0.0, total > 0 ? cut_hi / total : 1.0);
            add_part(e, b, hi_name, total > 0 ? cut_hi / total : 1.0, 1.0);
        } else if (total - done > 1e-9 || pts.size() == 1) {
            add_part(e, rest, middle, total > 0 ? done / total : 0.0, 1.0);
        }
    }
    emit_platforms(w, lines, layout);
    for (const auto& pp : w.platform_places) source.platform_sides.push_back(pp.side);
    // The stretches past the cuts: two arrows the way their trains run.
    for (std::uint32_t v = 0; v < w.nodes.size(); ++v) {
        const auto& n = w.nodes[v];
        if (n.stub == 0) continue;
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
        g.plus = way(n.ports[1]);
        g.minus = way(n.ports[2]);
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
        if (w.nodes[v].kind == Node::Kind::end) layout.buffers.push_back({w.nodes[v].col, static_cast<double>(w.nodes[v].row)});
    // The neighbours' names over their topmost stub.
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
    layout.finish();
}

} // namespace

BuildResult build(const Slice& slice, const std::span<const Edit> edits, const BuildOptions& options) {
    const auto started = std::chrono::steady_clock::now();
    BuildResult out;
    Report& rep = out.report;
    Work w;
    w.slice = &slice;
    w.options = options;
    w.report = &rep;
    detail::prepare(w);
    // The plan's crossings, the same for every drawing tried below (crossings.cpp): worked out once.
    w.real_edge_pairs = std::make_shared<std::set<std::pair<std::uint32_t, std::uint32_t>>>(detail::real_crossing_edges(w));
    detail::find_runs(w);
    detail::find_slips(w);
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
    // A drawing's extra crossings, bad switches and overlaps.
    const auto faults = [](const Work& x) {
        Report c;
        detail::count_crossings(x, c);
        return std::make_tuple(c.extra_crossings, c.bad_switches, c.overlaps);
    };
    const auto no_worse = [](const auto& a, const auto& b) {
        return std::get<0>(a) <= std::get<0>(b) && std::get<1>(a) <= std::get<1>(b) && std::get<2>(a) <= std::get<2>(b);
    };
    // A console's labels over one another in its window (Report::whole's count) on a drawing as
    // build() finishes it: emitted, its labels kept from overlaps (keep_label_sides). An overview's
    // labels hide by its zoom (its parks have views of their own): 0.
    const auto label_pairs = [&](Work& x) -> std::size_t {
        if (!options.spaced()) return 0;
        Report* const keep = x.report;
        x.report = nullptr; // the edits' remarks: the finished layout's only
        BuildResult trial;
        emit(x, trial.layout, trial.source);
        x.report = keep;
        keep_label_sides(trial, slice, options);
        const auto view = whole_view(trial.layout, options);
        ease_label_pairs(trial.layout, view);
        return count_labels(trial.layout, view).overlaps;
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
    // the last solution (most of its time) where it has more faults than those: false.
    using Faults = std::tuple<std::size_t, std::size_t, std::size_t>;
    const auto lay_out = [&](Work& x, Report& r, const Faults* most = nullptr) {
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
            Report trial;
            detail::count_crossings(x, trial);
            return trial.extra_crossings * 4 + trial.bad_switches * 3 + trial.overlaps;
        };
        const std::size_t plain = score(false, false);
        const std::size_t levelled = score(true, false);
        const bool level_branches = levelled <= plain;
        // The drawing with the labels' room, the order the quick try found kept.
        const auto finish = [&](const bool keep_blocks) {
            score(level_branches, keep_blocks);
            x.column_order.assign(x.x.begin(), x.x.begin() + static_cast<std::ptrdiff_t>(x.nodes.size() + x.bend_count));
            detail::label_items(x);
            detail::assign_columns(x, &x.column_order);
            Report fr;
            detail::count_crossings(x, fr);
            return fr.extra_crossings * 4 + fr.bad_switches * 3 + fr.overlaps;
        };
        // Then the rows' order with each node's block kept whole: kept where the
        // finished drawing is better so (the quick try alone missed it: testers
        // 2026-12-22, Краснодар-2's tracks 18 and 24 crossing with the labels'
        // room only).
        if (const std::size_t as_is = finish(false); as_is > 0) {
            Work kept = x;
            const std::size_t dropped = r.dropped_constraints;
            if (finish(true) >= as_is) {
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
        const std::size_t dropped_before = r.dropped_constraints;
        const std::size_t labels_before = label_pairs(x);
        const std::vector<double> order = x.column_order;
        r.last_pass = 0;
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
    lay_out(w, rep);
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
    // The empty rows between near neighbours closed (testers 2026-12-25, Краснодар-1's right
    // throat: 2 and 1 two rows apart, «зачем увеличил междупутье?»; near_rows.cpp): the rows kept
    // so moved, a line stepping a row at a switch where that is worth it, laid out and kept where
    // that drawing is no worse by the same tests, no more of its islands are over one row and
    // fewer metres of near neighbours have an empty row between them (spacing_gaps). Where it has
    // faults the drawing kept has not, the lines at those keep the rows between them and the rows
    // are found again, six drawings at most.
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
        const auto places = [](const Work& x) {
            Report c;
            detail::DrawnFaults f;
            detail::count_crossings(x, c, &f);
            return f;
        };
        const auto before = empty_rows(w);
        ng.wide = ng.left = before.first;
        ng.metres = ng.metres_left = before.second;
        detail::HeldFaults held;
        const auto near = before.first > 0 ? detail::near_runs(rows_kept) : std::vector<detail::NearRuns>{};
        for (int attempt = 0; attempt < 6 && before.first > 0; ++attempt) {
            detail::NearGapMoves moves;
            auto moved = detail::close_near_gaps(rows_kept, near, moves, held);
            if (!moved) break;
            Report g_rep = rows_kept_rep;
            Work& g = *moved;
            g.report = &g_rep;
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
                const auto now = places(g), was = places(w);
                // The new ones held; with none new, every line past the ones met again.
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
                if (!more_held) break;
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
            break;
        }
        rep.near_gaps = ng;
        if (options.explain && before.first > 0) {
            Work x = w;
            x.report = nullptr;
            Layout layout;
            LayoutSource source;
            emit(x, layout, source);
            rep.near_gaps.gaps = spacing_gaps(slice, layout, source);
            detail::near_gap_reasons(rows_kept, near, held, ng.result == GapResult::kept, rep.near_gaps.gaps);
        }
    }
    detail::count_crossings(w, rep);
    emit(w, out.layout, out.source);
    clear_platforms(out.layout, whole_view(out.layout, options));
    keep_label_sides(out, slice, options);
    if (options.spaced()) ease_label_pairs(out.layout, whole_view(out.layout, options));
    rep.milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();

    for (const auto& n : slice.nodes)
        if (n.kind == Slice::Node::Kind::switch_) ++rep.switches;
    rep.switches_placed = out.layout.switches.size();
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
    return out;
}

Layout park_view(const BuildResult& built, const Slice& slice, const std::string_view park) {
    const Layout& L = built.layout;
    const auto& src = built.source.pieces;
    Layout out;
    out.station = L.station;
    out.xscale = L.xscale;
    out.yscale = L.yscale;
    out.unit = L.unit;
    const auto in_park = [&](const int track) { return track >= 0 && slice.tracks[static_cast<std::size_t>(track)].park == park; };
    const auto key = [](const Point p) { return std::pair{std::llround(p.x * 1000), std::llround(p.y * 1000)}; };
    std::map<std::pair<long long, long long>, std::vector<std::size_t>> at;
    for (std::size_t i = 0; i < L.tracks.size(); ++i) {
        at[key(L.tracks[i].a)].push_back(i);
        at[key(L.tracks[i].b)].push_back(i);
    }
    std::vector<int> state(L.tracks.size(), 0); // 1 in, 2 a stub
    double px0 = 1e300, px1 = -1e300;
    std::vector<std::size_t> queue;
    for (std::size_t i = 0; i < L.tracks.size(); ++i)
        if (i < src.size() && in_park(src[i].track)) {
            state[i] = 1;
            queue.push_back(i);
            px0 = std::min({px0, L.tracks[i].a.x, L.tracks[i].b.x});
            px1 = std::max({px1, L.tracks[i].a.x, L.tracks[i].b.x});
        }
    if (queue.empty()) return out;
    // Through the throats (pieces of no track) as far as 12 columns past the park's tracks.
    std::vector<std::pair<std::size_t, Point>> stubs; // piece, the point it leaves from
    for (std::size_t qi = 0; qi < queue.size(); ++qi) {
        const auto i = queue[qi];
        for (const Point p : {L.tracks[i].a, L.tracks[i].b}) {
            for (const auto j : at[key(p)]) {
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
    std::set<std::pair<long long, long long>> points;
    for (std::size_t i = 0; i < L.tracks.size(); ++i)
        if (state[i] == 1) {
            out.tracks.push_back(L.tracks[i]);
            points.insert(key(L.tracks[i].a));
            points.insert(key(L.tracks[i].b));
        }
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
            const Point other = std::abs(t.a.x - p.x) < 1e-9 && std::abs(t.a.y - p.y) < 1e-9 ? t.b : t.a;
            const double len = std::hypot(other.x - p.x, other.y - p.y);
            const double f = len > remaining ? remaining / len : 1.0;
            end = {p.x + (other.x - p.x) * f, p.y + (other.y - p.y) * f};
            out.tracks.push_back({t.section, p.x <= end.x ? p : end, p.x <= end.x ? end : p, t.stretch_dir});
            state[j] = 2;
            remaining -= len * f;
            if (remaining <= 1e-6) break;
            // On through a plain joint only.
            std::size_t next = L.tracks.size();
            int ways = 0;
            for (const auto k : at[key(other)])
                if (k != j) {
                    ++ways;
                    next = k;
                }
            if (ways != 1 || state[next] != 0) break;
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
        if (points.contains(key(s.at))) out.switches.push_back(s);
    for (const auto& s : L.signals)
        if (points.contains(key(s.at))) out.signals.push_back(s);
    // Track numbers over the pieces kept whole (a stub shows where it goes instead).
    for (const auto& l : L.track_labels)
        for (std::size_t i = 0; i < L.tracks.size(); ++i) {
            const auto& t = L.tracks[i];
            if (state[i] == 1 && t.section == l.section && std::abs(t.a.y - t.b.y) < 1e-6 && std::abs(t.a.y - l.at.y) < 1.0 &&
                std::min(t.a.x, t.b.x) <= l.at.x + 1e-6 && std::max(t.a.x, t.b.x) >= l.at.x - 1e-6) {
                out.track_labels.push_back(l);
                break;
            }
        }
    for (const auto& b : L.buffers)
        if (points.contains(key(b))) out.buffers.push_back(b);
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
    out.finish();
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
        const auto before = count_labels(out, LabelView{});
        bool done = false;
        for (const bool strict : {true, false}) {
            for (const auto& [end, side] : places) {
                if (done) break;
                for (const bool outward : {true, false}) {
                    StretchEnd se;
                    se.name = side < 0 ? "← " + name : name + " →";
                    se.at = {end.x, end.y + 0.05};
                    se.right = outward ? side < 0 : side > 0;
                    out.stretch_ends.push_back(se);
                    const auto now = count_labels(out, LabelView{});
                    if (now.overlaps <= before.overlaps && (!strict || now.over_tracks <= before.over_tracks)) {
                        done = true;
                        break;
                    }
                    out.stretch_ends.pop_back();
                }
            }
            if (done) break;
        }
        if (done) {
            // Room for a name past the view's edge (the unit shrinks with it: twice).
            for (int pass = 0; pass < 2; ++pass) {
                const double U = count_labels(out, LabelView{}).unit;
                const double size = std::clamp(U * 0.75, 15.0, 21.0); // draw.cpp's stretch names, em px
                for (const auto& e : out.stretch_ends) {
                    const double width = detail::text_width_em(e.name, true) * size / U + 0.4;
                    if (e.right) out.view[0] = std::min(out.view[0], e.at.x - width);
                    else out.view[2] = std::max(out.view[2], e.at.x + width);
                }
            }
        }
    }
    // A track's number in a clash: along its level piece to where it clashes least, nearest its place.
    for (auto& l : out.track_labels) {
        const auto count = count_labels(out, LabelView{});
        if (count.overlaps == 0) break;
        const bool in_clash = std::any_of(count.pairs.begin(), count.pairs.end(), [&](const std::string& p) {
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
        double best_x = start;
        std::size_t best = count.overlaps;
        for (double d = 0.5; d <= hi - lo; d += 0.5)
            for (const double sign : {-1.0, 1.0}) {
                const double x = start + sign * d;
                if (x < lo + 0.8 || x > hi - 0.8) continue;
                l.at.x = x;
                const auto now = count_labels(out, LabelView{}).overlaps;
                if (now < best) {
                    best = now;
                    best_x = x;
                }
            }
        l.at.x = best_x;
    }
    // A signal's name in a clash still: on the other side of its line (its
    // head with it, as draw.cpp draws other_side) where the view has fewer
    // pairs over one another so and no more texts over lamps. The rows lie
    // closer between neighbours now (build: the second way of the rows), and
    // a throat's labels that the station's columns give no room (columns.cpp:
    // a park's tracks and the throats next to them only) may meet in a park's
    // view (the builder's test 2026-12-24: М56 over М74 in Краснодар-1's Парк
    // прибытия, one over a line's row, one under the next).
    auto clashes = count_labels(out, LabelView{});
    for (auto& s : out.signals) {
        if (clashes.overlaps == 0) break;
        if (s.kind == SignalKind::block) continue;
        const bool in_clash = std::any_of(clashes.pairs.begin(), clashes.pairs.end(), [&](const std::string& p) {
            return p.starts_with(s.name + " / ") || p.ends_with(" / " + s.name);
        });
        if (!in_clash) continue;
        s.other_side = !s.other_side;
        auto now = count_labels(out, LabelView{});
        if (now.overlaps < clashes.overlaps && now.over_lamps <= clashes.over_lamps) clashes = std::move(now);
        else s.other_side = !s.other_side;
    }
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

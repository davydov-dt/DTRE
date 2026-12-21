// The builder's passes in their order (builder.hpp), the switches'
// numbers, the sections, the layout with what each of its things stands
// for, and a park's view.

#include "builder_work.hpp"

#include <openrts/ui/text.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>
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
        lo = std::min(lo, w.nodes[v].s);
        hi = std::max(hi, w.nodes[v].s);
    }
    const double axis = (lo + hi) / 2;
    std::vector<std::uint32_t> left, right;
    for (const auto v : sw) (w.nodes[v].s < axis ? left : right).push_back(v);
    std::sort(left.begin(), left.end(), [&](const auto a, const auto b) { return std::tie(w.nodes[a].s, a) < std::tie(w.nodes[b].s, b); });
    std::sort(right.begin(), right.end(), [&](const auto a, const auto b) { return std::tie(w.nodes[b].s, a) < std::tie(w.nodes[a].s, b); });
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
        layout.signals.push_back(g);
        source.signals.push_back({si, s.items});
    }
    for (const auto& tl : w.track_labels)
        layout.track_labels.push_back({tl.text, {w.x[tl.var], static_cast<double>(tl.row)}, track_section(sl, tl.track), false});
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
    detail::find_runs(w);
    detail::assign_rows(w);
    number_switches(w);
    detail::read_edits(w, edits, rep);
    detail::apply_row_edits(w);
    detail::place_free_nodes(w);
    // Two ways to draw the branches; a quick try of each without the labels'
    // room, the one with fewer extra crossings and bad switches kept.
    const auto score = [&](const bool level_branches) {
        detail::choose_drawing(w, level_branches);
        set_stubs(w);
        w.band_items.clear();
        w.track_labels.clear();
        detail::assign_columns(w);
        Report trial;
        detail::count_crossings(w, trial);
        return trial.extra_crossings * 4 + trial.bad_switches * 3 + trial.overlaps;
    };
    const std::size_t plain = score(false);
    if (score(true) > plain) score(false);
    const std::vector<double> order(w.x.begin(), w.x.begin() + static_cast<std::ptrdiff_t>(w.nodes.size() + w.bend_count));
    detail::label_items(w);
    detail::assign_columns(w, &order);
    detail::count_crossings(w, rep);
    emit(w, out.layout, out.source);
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
    rep.whole = count_labels(out.layout, LabelView{});
    if (options.spaced()) {
        // A console's own layout: as its console draws it at the unit its labels have
        // their room at (a station too large for the window scrolls at that unit; a
        // smaller one is drawn larger), the switches' numbers with the rest.
        LabelView view;
        view.xscale = options.xscale;
        view.yscale = options.yscale;
        view.width = (out.layout.view[2] - out.layout.view[0]) * options.xscale * options.unit;
        view.height = (out.layout.view[3] - out.layout.view[1]) * options.yscale * options.unit;
        view.switch_numbers = true;
        rep.whole = count_labels(out.layout, view);
    }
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
    out.finish();
    return out;
}

} // namespace openrts::diagram

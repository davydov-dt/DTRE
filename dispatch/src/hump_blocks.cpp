// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The hump on the cells of a block console (hump_blocks.hpp).

#include <openrts/dispatch/hump_blocks.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <map>
#include <optional>
#include <string>

namespace openrts::dispatch {

namespace sg = signalling;
using diagram::Branch;
using diagram::Point;

namespace {

constexpr int yard_cells = 11;     // of every track of the yard, at the least
constexpr int approach_cells = 5;  // of an approach track, its signals' among them
constexpr int least_unit = 30;     // px: a smaller cell cannot be read, the field scrolls then

struct Way { // a chain on the cells
    int least = 0;                                // cells between its ends' own
    std::vector<std::pair<int, int>> cells;       // from the last of its beginning to the first of its end
};

class Field {
public:
    Field(const sg::Infrastructure& in, const sg::Hump& hump, HumpBlocks& out) : in_(in), hump_(hump), out_(out), d_(out.diagram) {
        for (const auto id : hump.signals) signals_.insert(id);
        for (const auto id : hump.switches) switches_.insert(id);
        for (std::size_t c = 0; c < d_.chains.size(); ++c) {
            out_of_[d_.chains[c].from].push_back(c);
            into_[d_.chains[c].to].push_back(c);
        }
        ways_.resize(d_.chains.size());
        extra_.assign(d_.chains.size(), 0);
    }

    void run() {
        // Where two ways would lie in one cell, the later chain gets a cell more, and once more from the beginning.
        std::set<std::pair<int, int>> best;
        std::vector<int> best_extra = extra_;
        for (int go = 0; go < 60; ++go) {
            columns();
            lay();
            const auto [clashes, chain] = look();
            if (go == 0 || clashes.size() < best.size()) best = clashes, best_extra = extra_;
            if (clashes.empty() || chain < 0) break;
            ++extra_[static_cast<std::size_t>(chain)];
        }
        if (extra_ != best_extra) {
            extra_ = best_extra;
            columns();
            lay();
        }
        out_.clashes = std::move(best);
        write();
    }

private:
    using Cells = std::pair<int, int>;

    [[nodiscard]] sg::SwitchId switch_of(const std::uint32_t n) const {
        const auto sw = in_.nodes[n].sw;
        return sw != sg::SwitchId::none && switches_.contains(sw) ? sw : sg::SwitchId::none;
    }
    // The signals at a joint, the one of the cars' way first.
    [[nodiscard]] std::vector<sg::SignalId> signals_of(const std::uint32_t n) const {
        std::vector<sg::SignalId> list;
        for (const int dir : {static_cast<int>(hump_.dir), -static_cast<int>(hump_.dir)})
            if (const auto s = in_.signal_at(n, dir); s != sg::SignalId::none && signals_.contains(s)) list.push_back(s);
        return list;
    }
    [[nodiscard]] int width(const std::uint32_t n) const { return switch_of(n) != sg::SwitchId::none ? 1 : std::max<int>(1, static_cast<int>(signals_of(n).size())); }
    [[nodiscard]] int row(const std::uint32_t n) const { return static_cast<int>(std::lround(d_.rows.at(n))); }
    [[nodiscard]] std::size_t count(const std::map<std::uint32_t, std::vector<std::size_t>>& of, const std::uint32_t n) const {
        const auto it = of.find(n);
        return it == of.end() ? 0 : it->second.size();
    }

    [[nodiscard]] int least(const std::size_t c) const {
        const auto& chain = d_.chains[c];
        const int over = std::abs(row(chain.to) - row(chain.from)), brakes = static_cast<int>(chain.brakes.size());
        int cells = brakes > 0 ? over + brakes : std::max(0, over - 1);
        // Every section of it has half a cell at the least.
        int sections = 1;
        for (std::size_t i = 1; i < chain.edges.size(); ++i) sections += in_.edges[chain.edges[i]].section != in_.edges[chain.edges[i - 1]].section ? 1 : 0;
        cells = std::max(cells, (sections + 1) / 2 - 1);
        return cells + extra_[c];
    }

    void columns() {
        for (std::size_t c = 0; c < ways_.size(); ++c) ways_[c].least = least(c);
        std::map<sg::SectionId, int> pieces; // of an approach track, between its signals
        const auto approach_of = [&](const std::size_t c) {
            const auto s = in_.edges[d_.chains[c].edges.back()].section;
            return std::any_of(hump_.approaches.begin(), hump_.approaches.end(), [&](const auto& a) { return a.section == s; }) ? s : sg::SectionId::none;
        };
        for (std::size_t c = 0; c < ways_.size(); ++c)
            if (const auto s = approach_of(c); s != sg::SectionId::none) ++pieces[s];
        for (std::size_t c = 0; c < ways_.size(); ++c)
            if (const auto s = approach_of(c); s != sg::SectionId::none) ways_[c].least = std::max(ways_[c].least, approach_cells / pieces[s]);

        column_.clear();
        std::map<std::uint32_t, int> right; // cells from a place's last to the field's last
        const std::function<int(std::uint32_t, int)> from_left = [&](const std::uint32_t n, const int depth) -> int {
            if (const auto it = column_.find(n); it != column_.end()) return it->second;
            int at = 0;
            if (const auto it = into_.find(n); it != into_.end() && depth < 300)
                for (const auto c : it->second)
                    if (d_.chains[c].yard < 0) at = std::max(at, from_left(d_.chains[c].from, depth + 1) + width(d_.chains[c].from) + ways_[c].least);
            return column_[n] = at;
        };
        const std::function<int(std::uint32_t, int)> from_right = [&](const std::uint32_t n, const int depth) -> int {
            if (const auto it = right.find(n); it != right.end()) return it->second;
            int at = 0;
            if (const auto it = out_of_.find(n); it != out_of_.end() && depth < 300)
                for (const auto c : it->second) at = std::max(at, from_right(d_.chains[c].to, depth + 1) + width(d_.chains[c].to) + ways_[c].least);
            return right[n] = at;
        };
        int starts = 0, finishes = 0;
        std::set<std::uint32_t> heads; // the tracks' beginnings: under one another
        for (const auto& [n, r] : d_.rows)
            if (!d_.beyond.contains(n)) (void)from_left(n, 0);
        for (const auto& chain : d_.chains) {
            if (chain.yard < 0) continue;
            const auto it = into_.find(chain.from);
            if (it == into_.end() || std::none_of(it->second.begin(), it->second.end(), [&](const auto c) { return d_.chains[c].yard == chain.yard; })) heads.insert(chain.from);
            if (d_.beyond.contains(chain.to)) finishes = std::max(finishes, from_right(chain.to, 0) + width(chain.to));
        }
        for (const auto n : heads) starts = std::max(starts, column_[n] + width(n));
        for (const auto n : heads) column_[n] = starts - width(n);
        // The hump signals under one another too.
        int signals = 0;
        std::vector<std::uint32_t> at_signals;
        for (const auto& a : hump_.approaches)
            if (const auto n = in_.at(a.signal).node; d_.rows.contains(n)) at_signals.push_back(n), signals = std::max(signals, column_[n]);
        bool room = true;
        for (const auto n : at_signals)
            if (const auto it = out_of_.find(n); it != out_of_.end())
                for (const auto c : it->second) room = room && signals + width(n) + ways_[c].least <= column_[d_.chains[c].to];
        if (room)
            for (const auto n : at_signals) column_[n] = signals;
        // Inside a track (a signal in its middle), one after another; the longest of them says how long all are.
        int inner = yard_cells;
        for (const auto n : heads) {
            int cells = 0;
            for (auto at = n;;) {
                const auto c = along_yard(at);
                if (c < 0) break;
                at = d_.chains[static_cast<std::size_t>(c)].to;
                cells += ways_[static_cast<std::size_t>(c)].least + width(at);
            }
            inner = std::max(inner, cells);
        }
        last_ = starts + inner + finishes - 1;
        for (const auto n : d_.beyond)
            if (d_.rows.contains(n)) column_[n] = last_ - from_right(n, 0) - width(n) + 1;
        for (const auto n : heads) {
            std::vector<std::uint32_t> middle;
            auto at = n;
            for (auto c = along_yard(at); c >= 0; c = along_yard(at)) {
                at = d_.chains[static_cast<std::size_t>(c)].to;
                middle.push_back(at);
            }
            if (middle.size() < 2) continue;
            middle.pop_back(); // its far end
            const int from = column_[n] + width(n), to = column_[at];
            for (std::size_t i = 0; i < middle.size(); ++i) column_[middle[i]] = from + (to - from) * static_cast<int>(i + 1) / static_cast<int>(middle.size() + 1);
        }
    }
    // The chain of the same track that begins at a place; -1: it ends there.
    [[nodiscard]] int along_yard(const std::uint32_t n) const {
        const auto it = out_of_.find(n);
        if (it == out_of_.end()) return -1;
        for (const auto c : it->second)
            if (d_.chains[c].yard >= 0) return static_cast<int>(c);
        return -1;
    }

    void lay() {
        for (std::size_t c = 0; c < ways_.size(); ++c) {
            const auto& chain = d_.chains[c];
            auto& cells = ways_[c].cells;
            cells.clear();
            const int from = column_.at(chain.from) + width(chain.from) - 1, to = column_.at(chain.to);
            const int r = row(chain.from), over = std::abs(row(chain.to) - r), step = row(chain.to) > r ? 1 : -1;
            const int steps = std::max(to - from, over); // a place too near: seen as a clash
            const bool parts = count(out_of_, chain.from) > 1, joins = count(into_, chain.to) > 1;
            const int level = steps - over;
            // Aslant at once from a switch that parts, at last into one that joins; between two such one step, then
            // level between their rows, then the rest.
            for (int i = 0; i <= steps; ++i) {
                int up = 0;
                if (parts && joins) up = i == 0 ? 0 : std::min(1, over) + std::clamp(i - 1 - level, 0, std::max(0, over - 1));
                else if (joins && !parts) up = std::max(0, i - level);
                else up = std::min(i, over);
                cells.emplace_back(from + i, r + step * up);
            }
        }
    }

    // The cells with two things in them, and a chain to be given more room.
    [[nodiscard]] std::pair<std::set<Cells>, int> look() const {
        std::map<Cells, std::uint32_t> places;
        std::set<Cells> bad;
        int longer = -1;
        for (const auto& [n, c] : column_)
            for (int i = 0; i < width(n); ++i)
                if (!places.emplace(Cells{c + i, row(n)}, n).second) bad.insert({c + i, row(n)});
        std::map<Cells, std::vector<std::size_t>> over;
        for (std::size_t c = 0; c < ways_.size(); ++c) {
            const auto& cells = ways_[c].cells;
            for (std::size_t i = 1; i + 1 < cells.size(); ++i) {
                if (places.contains(cells[i])) {
                    bad.insert(cells[i]);
                    longer = static_cast<int>(c);
                }
                over[cells[i]].push_back(c);
            }
            if (cells.back().first != column_.at(d_.chains[c].to)) {
                bad.insert(cells.back());
                longer = static_cast<int>(c);
            }
        }
        const auto slope = [&](const std::size_t c, const Cells at) { // 0: not straight through it aslant
            const auto& cells = ways_[c].cells;
            const auto it = std::find(cells.begin(), cells.end(), at);
            const int a = it->second - std::prev(it)->second, b = std::next(it)->second - it->second;
            return a == b ? a : 0;
        };
        for (const auto& [at, chains] : over) {
            if (chains.size() < 2) continue;
            const bool cross = chains.size() == 2 && slope(chains[0], at) * slope(chains[1], at) == -1;
            if (cross) continue;
            bad.insert(at);
            longer = static_cast<int>(chains.back());
        }
        return {std::move(bad), longer};
    }

    [[nodiscard]] Point grid(const double u, const double r) const { return {d_.leftwards ? last_ - u : u, r}; }
    [[nodiscard]] int cell(const int u) const { return d_.leftwards ? last_ - u : u; }

    void write() {
        auto& layout = d_.layout;
        layout.tracks.clear();
        layout.switches.clear();
        layout.signals.clear();
        layout.track_labels.clear();
        d_.shapes.clear();
        d_.parts.clear();
        const auto piece = [&](const sg::SectionId section, const Point a, const Point b) {
            if (section == sg::SectionId::none) return;
            const auto& name = in_.at(section).name;
            // Straight on: one piece.
            if (!layout.tracks.empty()) {
                auto& last = layout.tracks.back();
                const double x = last.b.x - last.a.x, y = last.b.y - last.a.y, p = b.x - a.x, q = b.y - a.y;
                if (last.section == name && std::abs(last.b.x - a.x) + std::abs(last.b.y - a.y) < 1e-9 && std::abs(x * q - y * p) < 1e-9 && x * p + y * q > 0.0) {
                    last.b = b;
                    return;
                }
            }
            layout.tracks.push_back({name, a, b, 0});
        };

        struct Half {
            Cells cell;
            Point a, b; // the way the cars roll
            bool out;   // from the cell's middle
        };
        for (std::size_t c = 0; c < ways_.size(); ++c) {
            const auto& chain = d_.chains[c];
            std::vector<Half> halves;
            const auto step = [&](const Cells p, const Cells q, const int which) {
                const Point a = grid(p.first, p.second), b = grid(q.first, q.second), m{(a.x + b.x) / 2, (a.y + b.y) / 2};
                if (which != 2) halves.push_back({p, a, m, true});
                if (which != 1) halves.push_back({q, m, b, false});
            };
            const auto& cells = ways_[c].cells;
            // Between two signals of one joint their halves are the two sides'.
            if (width(chain.from) == 2) step({cells.front().first - 1, cells.front().second}, cells.front(), 2);
            for (std::size_t i = 0; i + 1 < cells.size(); ++i) step(cells[i], cells[i + 1], 0);
            if (width(chain.to) == 2) step(cells.back(), {cells.back().first + 1, cells.back().second}, 1);
            // Its sections share them, a joint at a cell's side where it can be; the edges of one share its.
            struct Run {
                std::size_t first = 0, last = 0; // edges
                std::size_t begin = 0, end = 0;  // halves
            };
            std::vector<Run> runs;
            for (std::size_t e = 0; e < chain.edges.size(); ++e) {
                if (e == 0 || in_.edges[chain.edges[e]].section != in_.edges[chain.edges[e - 1]].section) runs.push_back({e, e, 0, 0});
                runs.back().last = e;
            }
            std::size_t at = 0;
            for (std::size_t i = 0; i < runs.size(); ++i) {
                runs[i].begin = at;
                std::size_t end = halves.size() * (i + 1) / runs.size();
                if (i + 1 < runs.size()) {
                    if (end < halves.size() && !halves[end].out && end + 1 < halves.size()) {} // a cell's side already
                    else if (end + 1 < halves.size()) ++end;
                    end = std::clamp(end, std::min(at + 1, halves.size()), halves.size() - std::min(halves.size() - 1, runs.size() - i - 1));
                }
                runs[i].end = at = end;
            }
            for (const auto& run : runs) {
                const auto section = in_.edges[chain.edges[run.first]].section;
                const double count = static_cast<double>(run.last - run.first + 1), share = static_cast<double>(run.end - run.begin) / count;
                for (std::size_t e = run.first; e <= run.last; ++e) {
                    // The edge's own line over the halves (a part of one where there are more edges than halves).
                    const double from = static_cast<double>(run.begin) + share * static_cast<double>(e - run.first), to = from + share;
                    std::vector<Point> line;
                    const auto point = [&](const double h) {
                        const auto i = std::min(static_cast<std::size_t>(h), halves.size() - 1);
                        const double t = h - static_cast<double>(i);
                        return Point{halves[i].a.x + (halves[i].b.x - halves[i].a.x) * t, halves[i].a.y + (halves[i].b.y - halves[i].a.y) * t};
                    };
                    line.push_back(point(from));
                    for (auto i = static_cast<std::size_t>(std::floor(from)) + 1; static_cast<double>(i) < to - 1e-9; ++i) line.push_back(halves[i].a);
                    line.push_back(point(to));
                    if (hump_.dir < 0) std::reverse(line.begin(), line.end());
                    d_.shapes[chain.edges[e]] = std::move(line);
                }
                Point middle{};
                for (auto h = run.begin; h < run.end; ++h) {
                    const auto& half = halves[h];
                    piece(section, half.a, half.b);
                    HumpBlocks::Slot slot;
                    slot.column = cell(half.cell.first);
                    slot.row = half.cell.second;
                    slot.middle = half.out ? half.a : half.b;
                    slot.side = half.out ? half.b : half.a;
                    slot.section = section;
                    slot.chain = static_cast<int>(c);
                    // Of which edge, and where on it.
                    const auto e = std::min(static_cast<std::size_t>((static_cast<double>(h - run.begin) + 0.5) / share), run.last - run.first);
                    slot.edge = chain.edges[run.first + e];
                    const double begin = static_cast<double>(run.begin) + share * static_cast<double>(e);
                    double from = std::clamp((static_cast<double>(h) - begin) / share, 0.0, 1.0), to = std::clamp((static_cast<double>(h + 1) - begin) / share, 0.0, 1.0);
                    if (hump_.dir < 0) from = 1.0 - from, to = 1.0 - to, std::swap(from, to);
                    slot.from = from;
                    slot.to = to;
                    for (const auto n : {chain.from, chain.to}) {
                        const auto sw = switch_of(n);
                        if (sw == sg::SwitchId::none || half.cell != Cells{column_.at(n), row(n)}) continue;
                        const auto& s = in_.at(sw);
                        const auto edge = n == chain.from ? chain.edges.front() : chain.edges.back();
                        slot.sw = sw;
                        slot.branch = edge == s.plus ? Branch::plus : edge == s.minus ? Branch::minus : Branch::stem;
                    }
                    out_.slots.push_back(slot);
                }
                if (run.begin < run.end) {
                    const auto h = (run.begin + run.end) / 2;
                    middle = halves[std::min(h, run.end - 1)].out ? halves[std::min(h, run.end - 1)].a : halves[std::min(h, run.end - 1)].b;
                    d_.parts.push_back({section, chain.tracks, middle});
                }
            }
        }

        // Past the borders a cell of the next section, so that a train there is seen.
        const auto past = [&](const std::uint32_t n, const int way) {
            const auto* next = in_.out(n, way * hump_.dir);
            for (int i = 0; i < 2; ++i) {
                if (next[i] == sg::no_edge || d_.inside.contains(next[i])) continue;
                const auto section = in_.edges[next[i]].section;
                if (section == sg::SectionId::none || in_.at(section).station != hump_.station) continue;
                const int from = way > 0 ? column_.at(n) + width(n) - 1 : column_.at(n);
                const Point a = grid(from, row(n)), b = grid(from + way, row(n)), m{(a.x + b.x) / 2, a.y}, end{b.x + (b.x - m.x), a.y};
                struct Half {
                    Point middle, side;
                    int column;
                };
                for (const auto& [middle, side, column] : std::array{Half{a, m, from}, Half{b, m, from + way}, Half{b, end, from + way}}) {
                    HumpBlocks::Slot slot;
                    slot.column = cell(column);
                    slot.row = row(n);
                    slot.middle = middle;
                    slot.side = side;
                    slot.section = section;
                    slot.edge = next[i];
                    out_.slots.push_back(slot);
                }
                piece(section, way > 0 ? a : end, way > 0 ? end : a);
                auto line = std::vector<Point>{a, end};
                if (way * hump_.dir < 0) std::reverse(line.begin(), line.end());
                d_.shapes[next[i]] = std::move(line);
                break;
            }
        };
        for (const auto& [n, r] : d_.rows) {
            if (count(out_of_, n) == 0) past(n, +1);
            if (count(into_, n) == 0) past(n, -1);
        }

        // The switches and the signals, each in its cell.
        for (const auto& [n, c] : column_) {
            const auto signals = signals_of(n);
            for (std::size_t i = 0; i < signals.size(); ++i) {
                const auto& name = in_.at(signals[i]).name;
                const auto old = std::find_if(signal_glyphs_.begin(), signal_glyphs_.end(), [&](const auto& g) { return g.name == name; });
                if (old == signal_glyphs_.end()) continue;
                auto glyph = *old;
                const int u = c + static_cast<int>(i);
                glyph.at = grid(u, row(n));
                layout.signals.push_back(std::move(glyph));
                out_.cells.push_back({cell(u), row(n), HumpBlocks::Kind::signal, sg::SwitchId::none, signals[i], 0});
            }
            const auto sw = switch_of(n);
            if (sw == sg::SwitchId::none) continue;
            const auto old = std::find_if(switch_glyphs_.begin(), switch_glyphs_.end(), [&](const auto& g) { return g.number == in_.at(sw).number; });
            if (old == switch_glyphs_.end()) continue;
            auto glyph = *old;
            glyph.at = grid(c, row(n));
            glyph.stem = glyph.plus = glyph.minus = glyph.at;
            for (const auto& s : out_.slots) {
                if (s.sw != sw) continue;
                const Point far{s.side.x * 2 - s.middle.x, s.side.y * 2 - s.middle.y};
                (s.branch == Branch::plus ? glyph.plus : s.branch == Branch::minus ? glyph.minus : glyph.stem) = far;
            }
            layout.switches.push_back(std::move(glyph));
            out_.cells.push_back({cell(c), row(n), HumpBlocks::Kind::switch_, sw, sg::SignalId::none, 0});
        }

        // The retarders on the level cells of their chains, a track's own at its beginning, the far one at its end.
        std::vector<std::optional<Cells>> brakes(hump_.brakes.size());
        for (std::size_t c = 0; c < ways_.size(); ++c) {
            const auto& chain = d_.chains[c];
            const auto& cells = ways_[c].cells;
            std::vector<Cells> level;
            for (std::size_t i = 1; i + 1 < cells.size(); ++i)
                if (cells[i - 1].second == cells[i].second && cells[i + 1].second == cells[i].second) level.push_back(cells[i]);
            const auto many = chain.brakes.size();
            for (std::size_t b = 0; b < many && b < level.size(); ++b)
                brakes[chain.brakes[b]] = hump_.brakes[chain.brakes[b]].rest ? level.back() : chain.yard >= 0 ? level[b] : level[(level.size() * (2 * b + 1)) / (2 * many)];
        }
        d_.brakes.assign(hump_.brakes.size(), Point{});
        for (std::size_t b = 0; b < brakes.size(); ++b) {
            if (!brakes[b]) continue;
            d_.brakes[b] = grid(brakes[b]->first, brakes[b]->second);
            out_.cells.push_back({cell(brakes[b]->first), brakes[b]->second, HumpBlocks::Kind::brake, sg::SwitchId::none, sg::SignalId::none, b});
        }

        // The tracks' numbers in one column, after the retarders at their beginnings.
        int names = 0;
        for (const auto& chain : d_.chains)
            if (chain.yard >= 0) names = std::max(names, column_.at(chain.from) + width(chain.from) + static_cast<int>(std::count_if(chain.brakes.begin(), chain.brakes.end(), [&](const auto b) { return !hump_.brakes[b].rest; })));
        std::set<int> named;
        for (const auto& chain : d_.chains) {
            if (chain.yard < 0 || !named.insert(chain.yard).second) continue;
            const auto& s = in_.at(in_.edges[chain.edges.front()].section);
            layout.track_labels.push_back({s.track.empty() ? s.name : s.track, grid(names, row(chain.from)), s.name, false, false});
            if (chain.track >= 0) d_.tracks[static_cast<std::size_t>(chain.track)] = grid(names, row(chain.from));
        }
        for (const auto& a : hump_.approaches) {
            if (a.section == sg::SectionId::none) continue;
            std::optional<Cells> first;
            for (std::size_t c = 0; c < ways_.size(); ++c)
                if (in_.edges[d_.chains[c].edges.back()].section == a.section && ways_[c].cells.size() > 2 && (!first || ways_[c].cells[1].first < first->first)) first = ways_[c].cells[1];
            if (first) layout.track_labels.push_back({a.track, grid(first->first, first->second), in_.at(a.section).name, false, false});
        }

        out_.left = out_.bottom = 1 << 20;
        out_.right = out_.top = -(1 << 20);
        for (const auto& s : out_.slots) {
            out_.left = std::min(out_.left, s.column);
            out_.right = std::max(out_.right, s.column);
            out_.bottom = std::min(out_.bottom, s.row);
            out_.top = std::max(out_.top, s.row);
        }
        ++out_.top; // a row over the upper track: the cars over it
        d_.left = std::min(cell(0), cell(last_)) - 0.5;
        d_.right = std::max(cell(0), cell(last_)) + 0.5;
        d_.top = out_.top;
        d_.bottom = out_.bottom;
        layout.view[0] = out_.left - 0.6;
        layout.view[1] = out_.bottom - 0.6;
        layout.view[2] = out_.right + 0.6;
        layout.view[3] = out_.top + 0.6;
        layout.xscale = layout.yscale = 1.0;
        layout.unit = least_unit;
        layout.finish();
    }

public:
    std::vector<diagram::SignalGlyph> signal_glyphs_; // the diagram's
    std::vector<diagram::SwitchGlyph> switch_glyphs_;

private:
    const sg::Infrastructure& in_;
    const sg::Hump& hump_;
    HumpBlocks& out_;
    HumpDiagram& d_;
    std::set<sg::SignalId> signals_;
    std::set<sg::SwitchId> switches_;
    std::map<std::uint32_t, std::vector<std::size_t>> out_of_, into_; // by node: chains
    std::vector<Way> ways_;
    std::vector<int> extra_;
    std::map<std::uint32_t, int> column_; // by node: its first cell, the way the cars roll
    int last_ = 0;
};

} // namespace

HumpBlocks hump_blocks(const sg::Infrastructure& in, const sg::Hump& hump, const diagram::Layout& station) {
    HumpBlocks out;
    out.diagram = hump_diagram(in, hump, station);
    if (out.diagram.chains.empty()) return out;
    Field field(in, hump, out);
    field.signal_glyphs_ = out.diagram.layout.signals;
    field.switch_glyphs_ = out.diagram.layout.switches;
    field.run();
    return out;
}

std::vector<BlockLight> hump_lights(const HumpBlocks& field, const sg::Infrastructure& in, const sg::Hump& hump, const sg::State& state, const sg::HumpView& view) {
    const auto& chains = field.diagram.chains;
    // Which way a switch lies; none: it is on its way or its position is not known.
    const auto lies = [&](const sg::SwitchId id) -> std::optional<Branch> {
        const auto& s = state.switches[sg::ix(id)];
        if (s.run_through || s.position == sg::Position::moving || s.position == sg::Position::lost) return std::nullopt;
        return s.position == sg::Position::minus ? Branch::minus : Branch::plus;
    };
    // The switches at a chain's ends that turn a train off it or onto it, and the way of each that it is.
    std::vector<std::map<sg::SwitchId, Branch>> ends(chains.size());
    for (const auto& s : field.slots)
        if (s.sw != sg::SwitchId::none && s.chain >= 0 && s.branch != Branch::stem) ends[static_cast<std::size_t>(s.chain)][s.sw] = s.branch;
    // Do the switches of the slot's own section lead over it? `sure`: not where one is on its way.
    const auto open = [&](const HumpBlocks::Slot& s, const bool sure) {
        if (s.chain < 0) return true;
        for (const auto& [sw, branch] : ends[static_cast<std::size_t>(s.chain)]) {
            if (in.at(sw).section != s.section) continue;
            const auto now = lies(sw);
            if (now ? *now != branch : sure) return false;
        }
        return true;
    };
    const auto along = [&](const HumpBlocks::Slot& s) { return (s.middle.x + s.side.x) / 2 * (field.diagram.leftwards ? -1.0 : 1.0); };

    std::vector<BlockLight> out(field.slots.size(), BlockLight::dark);
    std::vector<bool> told(hump.tracks.size(), false); // the server says where its cars are
    for (const auto& l : view.lying)
        if (l.track < told.size()) told[l.track] = true;
    for (std::size_t i = 0; i < field.slots.size(); ++i) {
        const auto& s = field.slots[i];
        const auto& section = state.sections[sg::ix(s.section)];
        if (section.occupancy == sg::Occupancy::unknown) {
            out[i] = BlockLight::unknown;
            continue;
        }
        if (section.occupancy == sg::Occupancy::occupied) {
            const int track = s.chain >= 0 ? chains[static_cast<std::size_t>(s.chain)].track : -1;
            const bool by_cars = track >= 0 && hump.tracks[static_cast<std::size_t>(track)].section == s.section && told[static_cast<std::size_t>(track)];
            if (!by_cars) {
                if (open(s, false)) out[i] = BlockLight::occupied;
            } else {
                const auto& edges = in.at(s.section).edges;
                const double length = in.edges[s.edge].length_mm / 1000.0, from = s.from * length, to = s.to * length;
                for (const auto& l : view.lying) {
                    if (l.track != track || l.edge >= edges.size() || edges[l.edge] != s.edge) continue;
                    // A quarter of it at the least, or the cars' middle: a few cars light one slot, not two.
                    const double middle = (l.from + l.to) / 2.0;
                    if (std::min<double>(to, l.to) - std::max<double>(from, l.from) > (to - from) / 4 || (middle >= from && middle <= to)) out[i] = BlockLight::occupied;
                }
            }
        }
        if (out[i] == BlockLight::dark && section.locked_by != sg::RouteInstanceId::none && open(s, true)) out[i] = BlockLight::route;
    }
    for (const auto& cut : view.cuts) {
        const auto t = static_cast<std::size_t>(std::find_if(hump.tracks.begin(), hump.tracks.end(), [&](const auto& track) { return track.number == cut.track; }) - hump.tracks.begin());
        if (t == hump.tracks.size() || cut.at == sg::SectionId::none) continue;
        const auto on_way = [&](const HumpBlocks::Slot& s) {
            return s.chain >= 0 && t < chains[static_cast<std::size_t>(s.chain)].tracks.size() && chains[static_cast<std::size_t>(s.chain)].tracks[t] &&
                   !field.diagram.beyond.contains(chains[static_cast<std::size_t>(s.chain)].from);
        };
        std::optional<double> head;
        double stop = 1.0e9;
        for (const auto& s : field.slots)
            if (s.section == cut.at && on_way(s)) head = std::max(head.value_or(-1.0e9), along(s));
        if (!head || cut.at == hump.tracks[t].section) continue; // it has come
        for (std::size_t i = 0; i < field.slots.size(); ++i) {
            const auto& s = field.slots[i];
            if (!on_way(s) || along(s) <= *head) continue;
            if (s.sw != sg::SwitchId::none && s.branch != Branch::stem && lies(s.sw) != s.branch) stop = std::min(stop, along(s));
            if (s.section == hump.tracks[t].section && out[i] == BlockLight::occupied) stop = std::min(stop, along(s));
        }
        for (std::size_t i = 0; i < field.slots.size(); ++i) {
            const auto& s = field.slots[i];
            if (on_way(s) && along(s) > *head && along(s) < stop && out[i] == BlockLight::dark) out[i] = BlockLight::route;
        }
    }
    return out;
}

} // namespace openrts::dispatch

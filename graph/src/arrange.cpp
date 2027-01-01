// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/graph/canvas.hpp>

#include <algorithm>
#include <cmath>
#include <functional>
#include <numeric>
#include <set>
#include <utility>

namespace openrts::graph {

namespace {

using namespace canvas;

constexpr float beside = 60.0f, under = 40.0f; // between the nodes
constexpr std::size_t most_in_column = 10;

[[nodiscard]] float up_to_grid(const float x) noexcept { return std::ceil(x / grid) * grid; }

// Columns of boxes one after another from the left, each about the middle.
[[nodiscard]] std::vector<Point> in_columns(const Canvas& canvas, const std::vector<std::vector<int>>& columns, const std::vector<float>& gaps, const bool from_top) {
    std::vector<Point> out(canvas.boxes.size());
    float x = 0.0f;
    for (std::size_t c = 0; c < columns.size(); ++c) {
        float wide = 0.0f, high = -under;
        for (const int i : columns[c]) {
            const auto& rect = canvas.boxes[static_cast<std::size_t>(i)].rect;
            wide = (std::max)(wide, rect.width());
            high += up_to_grid(rect.height()) + under;
        }
        float y = from_top ? 0.0f : -high * 0.5f;
        for (const int i : columns[c]) {
            const auto& rect = canvas.boxes[static_cast<std::size_t>(i)].rect;
            out[static_cast<std::size_t>(i)] = {x, y};
            y += up_to_grid(rect.height()) + under;
        }
        x += up_to_grid(wide) + (c < gaps.size() ? gaps[c] : beside);
    }
    return out;
}

// The steps from the beginning: each as near to it as its links lead.
[[nodiscard]] std::vector<int> steps(const std::size_t count, const std::vector<std::pair<int, int>>& ways, std::vector<int> first) {
    std::vector<int> rank(count, -1);
    std::vector<int> leads_to(count, 0);
    for (const auto& [_, to] : ways) ++leads_to[static_cast<std::size_t>(to)];
    std::vector<std::vector<int>> next(count);
    for (const auto& [from, to] : ways) next[static_cast<std::size_t>(from)].push_back(to);
    const auto spread = [&](std::vector<int> wave) {
        for (const int i : wave) rank[static_cast<std::size_t>(i)] = 0;
        for (std::size_t k = 0; k < wave.size(); ++k)
            for (const int to : next[static_cast<std::size_t>(wave[k])])
                if (rank[static_cast<std::size_t>(to)] < 0) {
                    rank[static_cast<std::size_t>(to)] = rank[static_cast<std::size_t>(wave[k])] + 1;
                    wave.push_back(to);
                }
    };
    spread(std::move(first));
    // What the beginning does not lead to: from those nobody leads to, then any.
    for (const bool any : {false, true})
        for (std::size_t i = 0; i < count; ++i)
            if (rank[i] < 0 && (any || leads_to[i] == 0)) spread({static_cast<int>(i)});
    return rank;
}

// The same for pins: a node after everything it takes from; a way round is cut.
[[nodiscard]] std::vector<int> after_all(const std::size_t count, const std::vector<std::pair<int, int>>& ways) {
    std::vector<std::vector<int>> before(count);
    for (const auto& [from, to] : ways) before[static_cast<std::size_t>(to)].push_back(from);
    std::vector<int> rank(count, -1);
    std::vector<char> open(count, 0);
    // (By hand, not by calls: a chain may be thousands long.)
    for (std::size_t root = 0; root < count; ++root) {
        std::vector<std::pair<int, std::size_t>> stack{{static_cast<int>(root), 0}};
        while (!stack.empty()) {
            const auto node = static_cast<std::size_t>(stack.back().first);
            if (rank[node] >= 0) {
                stack.pop_back();
                continue;
            }
            open[node] = 1;
            if (stack.back().second < before[node].size()) {
                const int from = before[node][stack.back().second++];
                if (rank[static_cast<std::size_t>(from)] < 0 && !open[static_cast<std::size_t>(from)]) stack.emplace_back(from, 0);
                continue;
            }
            int last = -1;
            for (const int from : before[node]) last = (std::max)(last, rank[static_cast<std::size_t>(from)]);
            rank[node] = last + 1;
            open[node] = 0;
            stack.pop_back();
        }
    }
    return rank;
}

// By the values of a blend: in a row from the least, or over a plane, as
// wide as keeps them off each other.
[[nodiscard]] std::vector<Point> by_place(const Canvas& canvas, const std::vector<Point>& places, const bool plane) {
    const auto count = places.size();
    std::vector<int> order(count);
    std::iota(order.begin(), order.end(), 0);
    std::vector<Point> out(canvas.boxes.size());
    if (!plane) {
        std::stable_sort(order.begin(), order.end(), [&](const int a, const int b) { return places[static_cast<std::size_t>(a)].x < places[static_cast<std::size_t>(b)].x; });
        float x = 0.0f;
        for (const int i : order) {
            out[static_cast<std::size_t>(i)] = {x, 0.0f};
            x += canvas.boxes[static_cast<std::size_t>(i)].rect.width() + under;
        }
        return out;
    }
    Rect all{places.front(), places.front()};
    for (const auto& p : places) all = joined(all, {p, p});
    const Point size{(std::max)(all.width(), 1e-6f), (std::max)(all.height(), 1e-6f)};
    float wide = 260.0f * std::sqrt(static_cast<float>(count)), high = 130.0f * std::sqrt(static_cast<float>(count));
    for (int round = 0; round < 16; ++round) {
        bool clear = true;
        for (std::size_t i = 0; i < count; ++i) // (the plane's y is up)
            out[i] = snapped({(places[i].x - all.min.x) / size.x * wide, (all.max.y - places[i].y) / size.y * high});
        for (std::size_t i = 0; i < count && clear; ++i)
            for (std::size_t j = 0; j < i && clear; ++j) {
                const auto& a = canvas.boxes[i].rect;
                const auto& b = canvas.boxes[j].rect;
                if (places[i] == places[j]) continue;
                clear = !Rect{out[i], out[i] + Point{a.width(), a.height()}}.grown(grid * 0.5f).meets({out[j], out[j] + Point{b.width(), b.height()}});
            }
        if (clear) break;
        wide *= 1.3f;
        high *= 1.3f;
    }
    return out;
}

} // namespace

std::vector<Point> arrange(const Canvas& canvas, const CanvasGraph& graph, const int start) {
    const auto count = canvas.boxes.size();
    if (count == 0) return {};
    std::vector<Point> out;
    if (!graph.outer || !graph.outer->links) {
        std::vector<Point> places;
        bool plane = false;
        if (graph.outer && !graph.outer->place_by.empty())
            for (const auto& node : *graph.nodes) {
                const auto* v = node.properties.find(graph.outer->place_by);
                if (v && v->is_number()) places.push_back({static_cast<float>(v->number), 0.0f});
                else if (v && v->is_array() && v->items.size() == 2 && v->items[0].is_number() && v->items[1].is_number())
                    places.push_back({static_cast<float>(v->items[0].number), static_cast<float>(v->items[1].number)}), plane = true;
            }
        if (places.size() == count) {
            out = by_place(canvas, places, plane);
        } else {
            std::vector<std::vector<int>> columns;
            const std::size_t rows = graph.outer && graph.outer->ordered ? count : (std::min)(most_in_column, static_cast<std::size_t>(std::ceil(std::sqrt(static_cast<float>(count) * 1.6f))));
            for (std::size_t i = 0; i < count; ++i) {
                if (i % rows == 0) columns.emplace_back();
                columns.back().push_back(static_cast<int>(i));
            }
            out = in_columns(canvas, columns, {}, true);
        }
    } else {
        std::vector<std::pair<int, int>> ways;
        std::set<std::pair<int, int>> seen;
        for (const auto& wire : canvas.wires)
            if (wire.from != wire.to && seen.insert({wire.from, wire.to}).second) ways.emplace_back(wire.from, wire.to);
        std::vector<int> first;
        const int any = canvas.box_of(any_node);
        if (start >= 0) first.push_back(start);
        else if (any != 0) first.push_back(0);
        if (any >= 0) first.push_back(any);
        const auto rank = graph.outer->links->pins ? after_all(count, ways) : steps(count, ways, std::move(first));
        const auto last = static_cast<std::size_t>(*std::max_element(rank.begin(), rank.end()));
        std::vector<std::vector<int>> ranks(last + 1);
        for (std::size_t i = 0; i < count; ++i) ranks[static_cast<std::size_t>(rank[i])].push_back(static_cast<int>(i));
        // Each beside the middle of those it is linked with: the links cross less.
        std::vector<std::vector<int>> linked(count);
        for (const auto& [from, to] : ways) linked[static_cast<std::size_t>(from)].push_back(to), linked[static_cast<std::size_t>(to)].push_back(from);
        std::vector<float> row(count, 0.0f);
        const auto number = [&](const std::vector<int>& column) {
            for (std::size_t k = 0; k < column.size(); ++k)
                row[static_cast<std::size_t>(column[k])] = static_cast<float>(k) - static_cast<float>(column.size() - 1) * 0.5f;
        };
        for (const auto& column : ranks) number(column);
        const auto settle = [&](const std::size_t r, const int other) {
            auto& column = ranks[r];
            std::vector<std::pair<float, int>> by;
            for (const int i : column) {
                float sum = 0.0f;
                int n = 0;
                for (const int j : linked[static_cast<std::size_t>(i)])
                    if ((rank[static_cast<std::size_t>(j)] - static_cast<int>(r)) * other > 0) sum += row[static_cast<std::size_t>(j)], ++n;
                by.emplace_back(n > 0 ? sum / static_cast<float>(n) : row[static_cast<std::size_t>(i)], i);
            }
            std::stable_sort(by.begin(), by.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
            for (std::size_t k = 0; k < by.size(); ++k) column[k] = by[k].second;
            number(column);
        };
        for (int round = 0; round < 4; ++round) {
            for (std::size_t r = 1; r < ranks.size(); ++r) settle(r, -1);
            for (std::size_t r = ranks.size() - 1; r-- > 0;) settle(r, 1);
        }
        // A high column in several; the gap after a rank as wide as the words in it.
        std::vector<std::vector<int>> columns;
        std::vector<float> gaps;
        for (std::size_t r = 0; r < ranks.size(); ++r) {
            float words = 0.0f;
            for (const auto& wire : canvas.wires)
                if (const auto a = rank[static_cast<std::size_t>(wire.from)], b = rank[static_cast<std::size_t>(wire.to)];
                    (std::min)(a, b) == static_cast<int>(r) && (std::max)(a, b) == static_cast<int>(r) + 1)
                    words = (std::max)(words, wire.label.width());
            const auto parts = (ranks[r].size() + most_in_column - 1) / most_in_column;
            for (std::size_t part = 0; part < parts; ++part) {
                columns.emplace_back(ranks[r].begin() + static_cast<std::ptrdiff_t>(ranks[r].size() * part / parts), ranks[r].begin() + static_cast<std::ptrdiff_t>(ranks[r].size() * (part + 1) / parts));
                gaps.push_back(part + 1 < parts ? beside : up_to_grid((std::min)(words, 260.0f) + 100.0f));
            }
        }
        out = in_columns(canvas, columns, gaps, false);
    }
    // Where the graph was.
    Point corner = out.front();
    for (const auto& p : out) corner = {(std::min)(corner.x, p.x), (std::min)(corner.y, p.y)};
    const auto shift = snapped(canvas.bounds.min) - corner;
    for (auto& p : out) p = snapped(p + shift);
    return out;
}

std::vector<Point> align(const std::vector<Rect>& rects, const Align how) {
    std::vector<Point> out;
    for (const auto& r : rects) out.push_back(r.min);
    if (rects.size() < 2) return out;
    Rect all = rects.front();
    for (const auto& r : rects) all = joined(all, r);
    if (how == Align::across || how == Align::down) {
        const bool down = how == Align::down;
        const auto size = [&](const Rect& r) { return down ? r.height() : r.width(); };
        std::vector<std::size_t> order(rects.size());
        std::iota(order.begin(), order.end(), std::size_t{0});
        std::stable_sort(order.begin(), order.end(), [&](const std::size_t a, const std::size_t b) { return down ? rects[a].min.y < rects[b].min.y : rects[a].min.x < rects[b].min.x; });
        float filled = 0.0f;
        for (const auto& r : rects) filled += size(r);
        // (Those that lie over each other are drawn apart.)
        const float gap = (std::max)((size(all) - filled) / static_cast<float>(rects.size() - 1), grid);
        float at = down ? all.min.y : all.min.x;
        for (const auto i : order) {
            (down ? out[i].y : out[i].x) = at;
            at += size(rects[i]) + gap;
        }
        return out;
    }
    for (std::size_t i = 0; i < rects.size(); ++i) {
        const auto& r = rects[i];
        switch (how) {
        case Align::left: out[i].x = all.min.x; break;
        case Align::centre: out[i].x = all.centre().x - r.width() * 0.5f; break;
        case Align::right: out[i].x = all.max.x - r.width(); break;
        case Align::top: out[i].y = all.min.y; break;
        case Align::middle: out[i].y = all.centre().y - r.height() * 0.5f; break;
        case Align::bottom: out[i].y = all.max.y - r.height(); break;
        default: break;
        }
    }
    return out;
}

} // namespace openrts::graph

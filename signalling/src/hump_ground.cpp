// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The retarders of a hump and the cars coming down to them (include/openrts/signalling/hump_ground.hpp).

#include <openrts/signalling/hump_ground.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <optional>

namespace openrts::signalling {

namespace {

constexpr double approach_most = 600.0; // m of the approach track that belong to a way

} // namespace

HumpGround::HumpGround(const Infrastructure& in, const Hump& hump, const std::span<const RetarderPlace> retarders, const Shapes& shape, const Held& held) : in_(in), dir_(hump.dir) {
    // As far up as the hump has track of its own, the approach tracks with it.
    const auto mine = [&](const SectionId sec) {
        return std::find(hump.sections.begin(), hump.sections.end(), sec) != hump.sections.end() ||
               std::any_of(hump.approaches.begin(), hump.approaches.end(), [&](const Hump::Approach& a) { return a.section == sec; });
    };
    for (std::size_t b = 0; b < hump.brakes.size(); ++b)
        for (const auto& place : retarders) {
            const auto& ids = hump.brakes[b].retarders;
            if (place.edge >= in.edges.size() || std::find(ids.begin(), ids.end(), place.id) == ids.end()) continue;
            Point p;
            p.brake = static_cast<std::uint16_t>(b);
            p.edge = place.edge;
            p.at = dir_ > 0 ? place.at_mm : in.edges[place.edge].length_mm - place.at_mm;
            p.reach = place.reach_mm;
            p.full = std::min(place.full_mm, place.reach_mm);
            p.force = place.force;
            struct Next {
                std::uint32_t node, came;
                int dir;
                std::int64_t to;
            };
            std::vector<Next> open{{in.far_node(p.edge, -dir_), p.edge, -dir_, p.at}};
            while (!open.empty()) {
                auto n = open.back();
                open.pop_back();
                for (const auto edge : in.ways(n.node, n.dir, n.came)) {
                    if (edge == no_edge || !mine(in.edges[edge].section)) continue;
                    if (const auto it = p.above.find(edge); it != p.above.end() && it->second <= n.to) continue;
                    p.above[edge] = n.to;
                    open.push_back({in.far_node(edge, n.dir), edge, n.dir, n.to + in.edges[edge].length_mm});
                }
            }
            points_.push_back(std::move(p));
        }
    if (!shape) return;
    const auto length = [&](const std::uint32_t edge) { return in.edges[edge].length_mm / 1000.0; };
    std::map<std::uint32_t, std::vector<Shape>> shapes; // down the slope, each metre of an edge and its end
    const auto shapes_of = [&](const std::uint32_t edge) -> const std::vector<Shape>& {
        auto& list = shapes[edge];
        if (!list.empty()) return list;
        const auto mm = in.edges[edge].length_mm;
        for (std::int32_t at = 0;; at += 1000) {
            const auto place = std::min(at, mm);
            list.push_back(shape(edge, dir_ > 0 ? place : mm - place));
            if (at >= mm) return list;
        }
    };
    for (std::size_t a = 0; a < hump.approaches.size(); ++a)
        for (std::size_t t = 0; t < hump.tracks.size(); ++t) {
            const auto& approach = hump.approaches[a];
            const auto& track = hump.tracks[t];
            std::map<SwitchId, bool> set;
            for (const auto& list : {approach.way, track.way})
                for (const auto& w : list) set[w.sw] = w.minus;
            const auto signal = in.at(approach.signal).node;
            std::vector<std::uint32_t> run;
            // Back along the approach track, as far as nothing divides it.
            {
                auto node = signal;
                int dir = -dir_;
                std::uint32_t came = no_edge;
                double back = 0.0;
                while (back < approach_most && in.nodes[node].sw == SwitchId::none) {
                    const auto next = in.ways(node, dir, came);
                    if (next[0] == no_edge || next[1] != no_edge) break;
                    came = next[0];
                    back += length(came);
                    run.insert(run.begin(), came);
                    node = in.far_node(came, dir);
                }
            }
            double at = 0.0, head = 0.0; // from the first edge
            std::map<SwitchId, double> points; // of the switches passed
            for (const auto edge : run) at += length(edge);
            auto node = signal;
            int dir = dir_;
            std::uint32_t came = run.empty() ? no_edge : run.back();
            bool there = false;
            for (int guard = 0; guard < 400; ++guard) {
                const auto next = in.ways(node, dir, came);
                auto edge = next[0];
                if (const auto sw = in.nodes[node].sw; sw != SwitchId::none && next[1] != no_edge) {
                    const auto it = set.find(sw);
                    if (it == set.end() && !there) edge = no_edge;
                    else if (it != set.end()) edge = it->second ? in.at(sw).minus : in.at(sw).plus;
                    if (sw == hump.head) head = at;
                    points.emplace(sw, at);
                }
                if (edge == no_edge) break;
                const bool on = in.edges[edge].section == track.section;
                if (there && !on) break;
                there = there || on;
                run.push_back(edge);
                at += length(edge);
                node = in.far_node(edge, dir);
                came = edge;
            }
            if (!there) continue;
            Way way;
            way.approach = static_cast<std::uint16_t>(a);
            way.track = static_cast<std::uint16_t>(t);
            way.begin = -head;
            way.track_from = std::numeric_limits<double>::max();
            double from = -head;
            for (const auto edge : run) {
                way.edges.emplace_back(edge, from);
                if (in.edges[edge].section == track.section) way.track_from = std::min(way.track_from, from);
                from += length(edge);
            }
            way.end = from;
            std::size_t k = 0;
            for (double s = way.begin; s <= way.end + 1.0; s += 1.0) {
                while (k + 1 < way.edges.size() && way.edges[k + 1].second <= s) ++k;
                const auto& list = shapes_of(way.edges[k].first);
                const double whole = length(way.edges[k].first), in_edge = std::clamp(s - way.edges[k].second, 0.0, whole);
                const auto i = std::min(static_cast<std::size_t>(in_edge), list.size() - 1);
                const auto j = std::min(i + 1, list.size() - 1);
                // The last piece of an edge is shorter than a metre.
                const double step = j + 1 == list.size() ? std::max(0.001, whole - static_cast<double>(i)) : 1.0;
                const double part = std::clamp((in_edge - static_cast<double>(i)) / step, 0.0, 1.0);
                way.height.push_back(static_cast<float>(list[i].height + (list[j].height - list[i].height) * part));
                way.curve.push_back(list[part < 0.5 ? i : j].curve);
            }
            for (const auto& w : track.way) {
                Way::Span span{way.end, way.begin};
                for (const auto& [edge, start] : way.edges)
                    if (in.edges[edge].section == in.at(w.sw).section) span = {std::min(span.from, start), std::max(span.to, start + length(edge))};
                if (const auto it = points.find(w.sw); held && it != points.end()) span.to = std::max(span.to, it->second - head + held(w.sw));
                way.switches.push_back(span);
            }
            for (const auto& p : points_) {
                const auto on = std::find_if(way.edges.begin(), way.edges.end(), [&](const auto& e) { return e.first == p.edge; });
                if (on == way.edges.end()) continue;
                auto brake = std::find_if(way.brakes.begin(), way.brakes.end(), [&](const Way::Brake& b) { return b.brake == p.brake; });
                if (brake == way.brakes.end()) brake = way.brakes.insert(way.brakes.end(), Way::Brake{p.brake, {}});
                brake->points.push_back({on->second + p.at / 1000.0, p.full / 1000.0, p.reach / 1000.0, p.force});
            }
            std::sort(way.brakes.begin(), way.brakes.end(), [](const Way::Brake& x, const Way::Brake& y) { return x.points.front().at < y.points.front().at; });
            ways_.push_back(std::move(way));
        }
}

std::optional<double> HumpGround::place(const Way& way, const std::uint32_t edge, const std::int32_t at) const {
    for (const auto& [on, from] : way.edges)
        if (on == edge) return from + (dir_ > 0 ? at : in_.edges[edge].length_mm - at) / 1000.0;
    return std::nullopt;
}

std::vector<HumpCars::Reach> HumpGround::reaches(const std::span<const Lie> under, const std::int32_t first, const std::int32_t last) const {
    std::vector<HumpCars::Reach> out;
    if (under.empty()) return out;
    // A place on an edge as so far down it from its upper end; the lower end of what lies on it.
    const auto lowest = [&](const Lie& l) { return dir_ > 0 ? l.high : in_.edges[l.edge].length_mm - l.low; };
    std::int64_t whole = 0;
    for (const auto& l : under) whole += l.high - l.low;
    for (std::size_t i = 0; i < points_.size();) {
        std::int64_t to = std::numeric_limits<std::int64_t>::max(), left = std::numeric_limits<std::int64_t>::min();
        const auto brake = points_[i].brake;
        for (; i < points_.size() && points_[i].brake == brake; ++i) {
            const auto& p = points_[i];
            // From the cars' lower end to the point: below zero, it is past it.
            std::optional<std::int64_t> ahead;
            std::int64_t covered = 0; // of the cars, before this piece
            for (const auto& l : under) {
                if (l.edge == p.edge) ahead = p.at - lowest(l) - covered;
                covered += l.high - l.low;
            }
            if (!ahead)
                if (const auto it = p.above.find(under.front().edge); it != p.above.end()) ahead = it->second + in_.edges[under.front().edge].length_mm - lowest(under.front());
            if (!ahead) continue;
            to = std::min(to, *ahead + first - p.reach);
            left = std::max(left, *ahead + whole - last + p.reach);
        }
        if (left <= 0) continue;
        const auto mm = [](const std::int64_t v) { return static_cast<std::int32_t>(std::clamp<std::int64_t>(v, std::numeric_limits<std::int32_t>::min() / 2, std::numeric_limits<std::int32_t>::max() / 2)); };
        out.push_back({.brake = brake, .to = mm(to), .left = mm(left)});
    }
    return out;
}

} // namespace openrts::signalling

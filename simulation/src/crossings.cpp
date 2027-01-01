// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// Copyright (C) 2026 Davydov (the level crossings)
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/simulation/crossings.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

#include <glm/geometric.hpp>
#include <glm/vec2.hpp>

#include <openrts/simulation/speed_limits.hpp>
#include <openrts/simulation/track_geometry.hpp>
#include <openrts/simulation/track_traveller.hpp>
#include <openrts/simulation/train.hpp>

namespace openrts::simulation {
namespace {

[[nodiscard]] bool is_crossing_item(const formats::TrackItem& item) {
    return item.kind == formats::TrackItemKind::level_crossing;
}

[[nodiscard]] std::optional<CrossingTrain::End> end_of(const std::optional<TrackTraveller>& end) {
    if (!end) return std::nullopt;
    return CrossingTrain::End{.node = end->node(), .offset = end->offset(), .forward = end->forward()};
}

[[nodiscard]] glm::dvec2 world_xz(const TrackPoint& point) {
    return glm::dvec2{point.tile_x * tile_size + point.x, point.tile_z * tile_size + point.z};
}

} // namespace

CrossingSystem::CrossingSystem(const TrackNetwork& network, CrossingSettings settings)
    : network_(network), settings_(settings) {
    for (std::uint32_t n = 1; n < network_.node_count(); ++n) {
        const auto* node = network_.node(n);
        if (!node) continue;
        for (const auto& item : node->items) item_place_[item.item] = Place{.node = n, .offset = item.offset};
    }
}

void CrossingSystem::add(const formats::WorldObjectPlacement& object) {
    remove(object.uid);

    Crossing crossing;
    crossing.info.uid = object.uid;
    crossing.rail_items = object.rail_items;
    crossing.road_items = object.road_items;
    crossing.tracks = (std::max)(object.crossing_tracks, 1u);
    crossing.min_distance = (std::max)(static_cast<double>(object.crossing_parameters[1]), settings_.min_approach);
    crossing.close_time = object.crossing_parameters[0];
    crossing.close_distance = object.crossing_parameters[1];
    crossing.warn_time = object.crossing_timing[0];
    crossing.gate_time = object.crossing_timing[2];
    recompute(crossing);

    for (const auto road : crossing.road_items) by_road_item_[road] = crossing.info.uid;
    for (const auto rail : crossing.rail_items) by_rail_item_[rail].push_back(crossing.info.uid);
    crossings_.emplace(crossing.info.uid, std::move(crossing));
    rebuild_max_approach();
}

void CrossingSystem::remove(const std::uint32_t uid) {
    const auto found = crossings_.find(uid);
    if (found == crossings_.end()) return;
    for (const auto road : found->second.road_items) {
        const auto entry = by_road_item_.find(road);
        if (entry != by_road_item_.end() && entry->second == uid) by_road_item_.erase(entry);
    }
    for (const auto rail : found->second.rail_items) {
        const auto entry = by_rail_item_.find(rail);
        if (entry == by_rail_item_.end()) continue;
        std::erase(entry->second, uid);
        if (entry->second.empty()) by_rail_item_.erase(entry);
    }
    crossings_.erase(found);
    rebuild_max_approach();
}

void CrossingSystem::clear() {
    crossings_.clear();
    by_road_item_.clear();
    by_rail_item_.clear();
    headings_.clear();
    max_approach_ = 0.0;
}

void CrossingSystem::set_speed_limits(const SpeedLimits* limits) {
    if (limits == limits_) return;
    limits_ = limits;
    for (auto& [_, crossing] : crossings_) recompute(crossing);
    rebuild_max_approach();
}

void CrossingSystem::set_mode(const CrossingMode mode) {
    if (mode == settings_.mode) return;
    settings_.mode = mode;
    headings_.clear();
    for (auto& [_, crossing] : crossings_) {
        crossing.held = false;
        crossing.approach_now = false;
        crossing.occupied_now = false;
        crossing.warning = 0.0;
        crossing.eta = 1.0e9;
        crossing.release = 0.0;
        crossing.info.occupied = false;
        crossing.info.warned = false;
        crossing.info.closed = false;
        crossing.info.state = CrossingState::open;
        recompute(crossing);
    }
}

void CrossingSystem::recompute(Crossing& crossing) {
    // The crossing's length over the tracks: the greatest distance between
    // its rail items. Without placed items, one track's width plus margins.
    std::vector<glm::dvec2> points;
    for (const auto rail : crossing.rail_items) {
        const auto place = item_place_.find(rail);
        if (place == item_place_.end()) continue;
        if (const auto point = network_.point(place->second.node, place->second.offset)) {
            points.push_back(world_xz(*point));
        }
    }
    double length = 0.0;
    for (std::size_t i = 0; i < points.size(); ++i) {
        for (std::size_t j = i + 1; j < points.size(); ++j) length = (std::max)(length, glm::distance(points[i], points[j]));
    }
    if (length < 1.0) length = 2.5 * static_cast<double>(crossing.tracks);
    crossing.crossing_length = length;
    crossing.info.half_width = (std::max)(5.0, length * 0.5 + 2.5);
    crossing.info.barrier_time = settings_.mode == CrossingMode::rts ? (std::max)(crossing.gate_time, 0.1)
                                                                    : std::clamp(crossing.gate_time, 7.0, 9.0);

    // The real notice time: 0.72 * length + 35 s, plus 10 s when the
    // barriers fully cover the road (45 s here), with the 40 s minimum.
    const double notice = (std::max)(settings_.min_notice, 0.72 * length + settings_.notice_base);

    // The route's limit at the crossing, in either direction; the fallback
    // where the route gives none.
    double speed = 0.0;
    if (limits_) {
        for (const auto rail : crossing.rail_items) {
            const auto place = item_place_.find(rail);
            if (place == item_place_.end()) continue;
            for (const bool forward : {true, false}) {
                speed = (std::max)(speed, static_cast<double>(limits_->limit_at(
                                              place->second.node, place->second.offset, forward, TrainCategory::other)));
            }
        }
        if (speed <= 0.0) speed = limits_->route_limit();
    }
    if (speed <= 0.0) speed = settings_.fallback_speed;
    speed = std::clamp(speed, 10.0, 80.0);

    crossing.info.approach_length =
        std::clamp((std::max)({settings_.min_approach, crossing.min_distance, speed * notice}),
                   settings_.min_approach, settings_.max_approach);
    if (!crossing.held) crossing.info.state = CrossingState::open;
}

void CrossingSystem::rebuild_max_approach() {
    max_approach_ = 0.0;
    for (const auto& [_, crossing] : crossings_) max_approach_ = (std::max)(max_approach_, crossing.info.approach_length);
}

const CrossingSystem::Heading& CrossingSystem::follow(const CrossingTrain& train, const double elapsed) {
    auto& heading = headings_[train.id];
    heading.seen = true;
    const double speed = train.speed; // towards the train front
    // Some room between starting and standing, for a speed about the limit.
    heading.moving = std::abs(speed) > (heading.moving ? 0.02 : 0.05);
    if (heading.direction == 0.0f) {
        heading.back += speed * elapsed;
        if (std::abs(heading.back) < settings_.turn_distance) return heading;
        heading.direction = heading.back > 0.0 ? 1.0f : -1.0f;
        heading.back = 0.0;
        return heading;
    }
    heading.back = (std::max)(0.0, heading.back - speed * elapsed * heading.direction);
    if (heading.back >= settings_.turn_distance) {
        heading.direction = -heading.direction;
        heading.back = 0.0;
    }
    return heading;
}

void CrossingSystem::forget_gone() {
    std::erase_if(headings_, [](auto& entry) { return !std::exchange(entry.second.seen, false); });
}

void CrossingSystem::update(std::span<const Train* const> trains, const double elapsed) {
    std::vector<CrossingTrain> places;
    places.reserve(trains.size());
    for (const auto* train : trains) {
        if (!train || !train->placed() || train->cars().empty()) continue;
        places.push_back({.id = train->id(),
                          .speed = train->cars().front().velocity,
                          .length = train->length(),
                          .front = end_of(train->front_end()),
                          .rear = end_of(train->rear_end())});
    }
    step(places, elapsed);
}

void CrossingSystem::step(std::span<const CrossingTrain> trains, const double elapsed) {
    if (settings_.mode == CrossingMode::rts) {
        update_rts(trains, elapsed);
    } else {
        update_approach(trains, elapsed);
    }
    follow_commands(elapsed);
}

void CrossingSystem::follow_commands(const double elapsed) {
    if (!commands_ || commands_->empty()) return;
    for (auto& [_, crossing] : crossings_) {
        std::optional<CrossingState> told;
        for (const auto rail : crossing.rail_items)
            if (const auto it = commands_->find(rail); it != commands_->end()) told = (std::max)(told.value_or(CrossingState::open), it->second);
        if (!told) continue;
        // What the rule above held is the interlocking's to say.
        crossing.held = false;
        crossing.release = 0.0;
        if (crossing.occupied_now) told = CrossingState::closed;
        crossing.commanded = *told == CrossingState::open ? 0.0 : crossing.commanded + elapsed;
        if (*told == CrossingState::warned && crossing.commanded >= settings_.warning_delay) told = CrossingState::closed;
        crossing.info.state = *told;
        crossing.info.closed = *told == CrossingState::closed;
        crossing.info.warned = *told != CrossingState::open;
    }
}

void CrossingSystem::update_approach(std::span<const CrossingTrain> trains, const double elapsed) {
    for (auto& [_, crossing] : crossings_) {
        crossing.approach_now = false;
        crossing.occupied_now = false;
        crossing.eta = 1.0e9;
    }
    if (max_approach_ <= 0.0) return;

    const auto mark_approach = [&](const std::uint32_t item, const double distance, const float speed) {
        const auto found = by_rail_item_.find(item);
        if (found == by_rail_item_.end()) return;
        for (const auto uid : found->second) {
            const auto crossing = crossings_.find(uid);
            if (crossing == crossings_.end()) continue;
            if (distance > crossing->second.info.approach_length) continue;
            crossing->second.approach_now = true;
            const double eta = distance / (std::max)(std::abs(static_cast<double>(speed)), 0.1);
            crossing->second.eta = (std::min)(crossing->second.eta, eta);
        }
    };
    const auto mark_occupied = [&](const std::uint32_t item) {
        const auto found = by_rail_item_.find(item);
        if (found == by_rail_item_.end()) return;
        for (const auto uid : found->second) {
            const auto crossing = crossings_.find(uid);
            if (crossing != crossings_.end()) crossing->second.occupied_now = true;
        }
    };

    for (const auto& train : trains) {
        const float speed = train.speed; // towards the train front
        const auto& front = train.front;
        const auto& rear = train.rear;
        if (rear) {
            const auto under = look_ahead(network_, rear->node, rear->offset, rear->forward, train.length, is_crossing_item);
            for (const auto& item : under.items) mark_occupied(item.item);
        }

        // A train that has not moved since it appeared has no side to look
        // towards: it holds a crossing only by standing on it. Otherwise a
        // consist placed 500 m before a crossing would keep it closed for the
        // whole session, just because its front faces that way. One that
        // stopped after moving keeps the side it last moved towards: its
        // approach section stays occupied, as a real track circuit's.
        const float direction = follow(train, elapsed).direction;
        if (direction == 0.0f) continue;

        const auto& lead = direction >= 0.0f ? front : rear;
        if (lead) {
            const bool forward = direction >= 0.0f ? lead->forward : !lead->forward;
            const auto ahead = look_ahead(network_, lead->node, lead->offset, forward, max_approach_, is_crossing_item);
            for (const auto& item : ahead.items) mark_approach(item.item, item.distance, speed);
        }
    }

    forget_gone();

    for (auto& [_, crossing] : crossings_) {
        const bool active = crossing.approach_now || crossing.occupied_now;
        crossing.info.occupied = crossing.occupied_now;
        if (active) {
            // Entering the approach section lights the crossing at once; the
            // barriers start lowering after the warning delay. A train already
            // on the crossing, or too close to wait, closes it at once.
            crossing.held = true;
            crossing.release = 0.0;
            crossing.info.warned = true;
            if (!crossing.info.closed) {
                const bool close_now =
                    crossing.occupied_now || crossing.eta <= settings_.warning_delay + 9.0;
                if (!close_now) crossing.warning += elapsed;
                if (close_now || crossing.warning >= settings_.warning_delay) {
                    crossing.info.closed = true;
                    crossing.info.state = CrossingState::closed;
                } else {
                    crossing.info.closed = false;
                    crossing.info.state = CrossingState::warned;
                }
            } else {
                crossing.info.closed = true;
                crossing.info.state = CrossingState::closed;
            }
        } else if (crossing.held) {
            crossing.release += elapsed;
            if (crossing.release >= settings_.release_delay) {
                crossing.held = false;
                crossing.release = 0.0;
                crossing.warning = 0.0;
                crossing.info.warned = false;
                crossing.info.closed = false;
                crossing.info.state = CrossingState::open;
            } else {
                crossing.info.warned = true;
                crossing.info.state = crossing.info.closed ? CrossingState::closed : CrossingState::warned;
            }
        } else {
            crossing.warning = 0.0;
            crossing.info.warned = false;
            crossing.info.closed = false;
            crossing.info.state = CrossingState::open;
        }
    }
}

void CrossingSystem::update_rts(std::span<const CrossingTrain> trains, const double elapsed) {
    struct Mark {
        double time = 1.0e9;
        double distance = 1.0e9;
    };
    // RTS keeps one mark per crossing item, the nearest train's: its time and
    // distance are taken together. A map of separate minima could combine one
    // train's time with another's distance and close a crossing RTS leaves
    // open.
    std::unordered_map<std::uint64_t, Mark> marks;
    const auto mark_key = [](const std::uint32_t uid, const std::uint32_t item) {
        return (static_cast<std::uint64_t>(uid) << 32) | item;
    };
    for (auto& [_, crossing] : crossings_) crossing.occupied_now = false;

    const auto mark = [&](const std::uint32_t item, const double time, const double distance) {
        const auto found = by_rail_item_.find(item);
        if (found == by_rail_item_.end()) return;
        for (const auto uid : found->second) {
            auto [entry, inserted] = marks.try_emplace(mark_key(uid, item), Mark{time, distance});
            if (!inserted && distance < entry->second.distance) entry->second = Mark{time, distance};
        }
    };
    const auto mark_occupied = [&](const std::uint32_t item) {
        const auto found = by_rail_item_.find(item);
        if (found == by_rail_item_.end()) return;
        for (const auto uid : found->second) {
            const auto crossing = crossings_.find(uid);
            if (crossing != crossings_.end()) crossing->second.occupied_now = true;
        }
        mark(item, 0.0, -1.0); // every crossing of the item at once
    };

    for (const auto& train : trains) {
        const float speed = train.speed;
        const auto& front = train.front;
        const auto& rear = train.rear;
        // The front thrown back by the couplers is not a train backing.
        const auto& heading = follow(train, elapsed);
        const float way = heading.moving && speed * heading.direction > 0.0f ? heading.direction : 0.0f;
        if (way > 0.0f && front) {
            const auto ahead = look_ahead(network_, front->node, front->offset, front->forward, 2000.0, is_crossing_item);
            for (const auto& item : ahead.items) mark(item.item, item.distance / speed, item.distance);
        } else if (way < 0.0f && rear) {
            const auto ahead =
                look_ahead(network_, rear->node, rear->offset, !rear->forward, 2000.0, is_crossing_item);
            for (const auto& item : ahead.items) mark(item.item, item.distance / -speed, item.distance);
        }
        if (rear) {
            const auto under =
                look_ahead(network_, rear->node, rear->offset, rear->forward, train.length, is_crossing_item);
            for (const auto& item : under.items) mark_occupied(item.item);
        }
    }
    forget_gone();

    for (auto& [uid, crossing] : crossings_) {
        bool closed = false;
        bool warned = false;
        for (const auto rail : crossing.rail_items) {
            const auto entry = marks.find(mark_key(uid, rail));
            if (entry == marks.end()) continue;
            if (entry->second.time < crossing.close_time || entry->second.distance < crossing.close_distance) closed = true;
            if (entry->second.time < crossing.warn_time) warned = true;
        }
        crossing.info.occupied = crossing.occupied_now;
        crossing.info.closed = closed;
        // openRTS's CrossingState has no "closed without warning": every
        // closed crossing also reports warned. With the route's usual timings
        // (warning longer than the closing time) RTS has both anyway.
        crossing.info.warned = closed || warned;
        crossing.info.state = closed ? CrossingState::closed
                              : warned ? CrossingState::warned
                                       : CrossingState::open;
        crossing.held = false;
        crossing.warning = 0.0;
        crossing.release = 0.0;
    }
}

CrossingState CrossingSystem::state(const std::uint32_t road_item) const {
    const auto road = by_road_item_.find(road_item);
    if (road == by_road_item_.end()) return CrossingState::open;
    const auto crossing = crossings_.find(road->second);
    return crossing == crossings_.end() ? CrossingState::open : crossing->second.info.state;
}

bool CrossingSystem::warned(const std::uint32_t road_item) const {
    const auto road = by_road_item_.find(road_item);
    if (road == by_road_item_.end()) return false;
    const auto crossing = crossings_.find(road->second);
    return crossing != crossings_.end() && crossing->second.info.warned;
}

bool CrossingSystem::closed(const std::uint32_t road_item) const {
    const auto road = by_road_item_.find(road_item);
    if (road == by_road_item_.end()) return false;
    const auto crossing = crossings_.find(road->second);
    return crossing != crossings_.end() && crossing->second.info.closed;
}

double CrossingSystem::half_width(const std::uint32_t road_item) const {
    const auto road = by_road_item_.find(road_item);
    if (road == by_road_item_.end()) return 7.5;
    const auto crossing = crossings_.find(road->second);
    return crossing == crossings_.end() ? 7.5 : crossing->second.info.half_width;
}

const CrossingInfo* CrossingSystem::info(const std::uint32_t uid) const {
    const auto found = crossings_.find(uid);
    return found == crossings_.end() ? nullptr : &found->second.info;
}

std::size_t CrossingSystem::closed_count() const {
    return static_cast<std::size_t>(std::count_if(crossings_.begin(), crossings_.end(),
                                                  [](const auto& entry) { return entry.second.info.closed; }));
}

} // namespace openrts::simulation

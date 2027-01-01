// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/trainplugin/dll_world.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <optional>

#include <openrts/simulation/klub.hpp>
#include <openrts/simulation/track_traveller.hpp>

namespace openrts::trainplugin {

void DllWorldFeed::feed(LegacyWorld& world, const DllRoute& route, const DllTrainPlace& place) {
    world.route_speed_limit = route.limits ? route.limits->route_limit() : 0.0f;
    world.track_items.clear();
    world.tdb = nullptr;
    world.signals_ahead.clear();
    world.route = {};
    world.route_head_limit = -1.0f;
    world.signal = {};
    world.event = {};
    world.alsn_ahead.clear();
    world.alsn_behind.clear();
    world.alsn_passing.clear();
    world.other_train_ahead = world.other_train_behind = -1.0f;
    world.shunting_ahead.clear();
    world.shunting_behind.clear();
    world.electronic_map = {};
    world.electronic_map_other_way = {};
    world.route_database = nullptr;
    if (!place.train) return;
    const auto& train = *place.train;
    // RTSGetTrackItems (RTS 0x4808DC): the items from the train's rear
    // forward over its length and further, and back from the rear; the
    // distance from the front (negative under the train, item_under) or the
    // rear, and the signed distance from the rear. Signals are left out
    // (ALSN gives them). As far as the DLLs asked (5000 m at least).
    if (const auto* network = train.network(); network && train.placed()) {
        world.tdb = &network->database();
        const double range = (std::max)(5000.0, static_cast<double>(place.items_wanted));
        world.items_range = static_cast<float>(range);
        // The coordinate, from the rear: worked out once, then while moving.
        if (milepost_train_ != &train) {
            milepost_train_ = &train;
            milepost_ = {};
        }
        if (const auto rear = train.rear_end(); rear && (!milepost_.known || std::abs(train.speed()) > 0.0))
            simulation::update_milepost(milepost_, *network, rear->node(), rear->offset(), rear->forward(),
                                        train.speed() * simulation::train_step);
        world.milepost = milepost_;
        const double length = train.length();
        const auto not_signal = [](const formats::TrackItem& item) { return item.kind != formats::TrackItemKind::signal; };
        if (const auto rear = train.rear_end()) {
            const auto forward = simulation::look_ahead(*network, rear->node(), rear->offset(), rear->forward(), length + range, not_signal, 100000);
            items_searched_[0] = forward.searched - length;
            for (const auto& item : forward.items) {
                const double from_front = item.distance - length;
                world.track_items.push_back({.distance = static_cast<float>(from_front),
                                             .z = static_cast<float>(item.distance),
                                             .pos = from_front >= 0.0 ? dllhost::item_ahead : dllhost::item_under,
                                             .item = item.item});
            }
            const auto backward = simulation::look_ahead(*network, rear->node(), rear->offset(), !rear->forward(), range, not_signal, 100000);
            items_searched_[1] = backward.searched;
            for (const auto& item : backward.items) {
                world.track_items.push_back({.distance = static_cast<float>(item.distance),
                                             .z = static_cast<float>(-item.distance),
                                             .pos = dllhost::item_behind,
                                             .item = item.item});
            }
        }
    }
    const auto& limit = place.limit;
    world.route = {.limit = limit.current,
                   .next_limit = limit.ahead,
                   .distance = limit.ahead >= 0.0f ? static_cast<float>(limit.ahead_distance) : -1.0f};
    world.route_head_limit = limit.at_head;
    // The next speed post ahead (RTS train +120 / +116, ALSN's two integers).
    world.next_limit = limit.ahead >= 0.0f ? limit.ahead : -1.0f;
    world.next_limit_distance = limit.ahead >= 0.0f ? static_cast<float>(limit.ahead_distance) : -1.0f;
    world.strictest_limit = limit.strictest >= 0.0f ? limit.strictest : world.next_limit;
    world.strictest_distance = limit.strictest >= 0.0f ? static_cast<float>(limit.strictest_distance) : world.next_limit_distance;
    world.rails = place.rails;
    const auto* signals = route.signals;
    if (!signals) return;
    // The route database's entry of a signal object: its first head's TDB
    // item's (RTS 0x508520 hands the first head's +124 to ALSN).
    const auto* item_unit = route.route_database ? route.item_unit : nullptr;
    world.route_database = item_unit ? route.route_database : nullptr;
    const auto unit_of = [signals, item_unit](const std::uint32_t object) -> std::int32_t {
        if (!item_unit || object >= signals->objects().size()) return -1;
        const auto& heads = signals->objects()[object].heads;
        if (heads.empty() || heads.front() >= signals->heads().size()) return -1;
        const auto item = signals->heads()[heads.front()].track_item;
        return item < item_unit->size() ? (*item_unit)[item] : -1;
    };
    // ALSN's arrays (0x508520): ahead of the front, behind the rear, and
    // those the ends pass this step (within speed x step x 1.5).
    const double passing = std::abs(train.speed()) * simulation::train_step * 1.5;
    const auto to_input = [&](const simulation::SignalPosition& p) {
        dllhost::SignalInput s;
        s.distance = static_cast<float>(p.distance);
        for (int k = 0; k < 4; ++k) s.aspect[k] = p.aspect[k];
        s.flags = p.flags;
        s.speed_limit = p.speed;
        s.unit = unit_of(p.object);
        return s;
    };
    // Another train standing between the ends and the signals (its first
    // wheels shunt their codes; testers 2026-12-17): as far as the arrays'
    // signals reach.
    {
        const auto farthest = [](const std::vector<simulation::SignalPosition>& list) {
            double most = 0.0;
            for (const auto& p : list) most = (std::max)(most, p.distance);
            return most;
        };
        const auto ahead_list = signals->positions(train, true);
        const auto behind_list = signals->positions(train, false);
        for (const auto& p : ahead_list)
            if (p.shunting) world.shunting_ahead.push_back(static_cast<float>(p.distance));
        for (const auto& p : behind_list)
            if (p.shunting) world.shunting_behind.push_back(static_cast<float>(p.distance));
        if (const auto d = signals->other_train(train, true, farthest(ahead_list))) world.other_train_ahead = static_cast<float>(*d);
        if (const auto d = signals->other_train(train, false, farthest(behind_list))) world.other_train_behind = static_cast<float>(*d);
    }
    std::vector<dllhost::SignalInput> rear_passing;
    std::vector<std::uint32_t> passed; // the train signals the front passes this step (the map's)
    for (const auto& p : signals->positions(train, true)) {
        (p.distance > passing ? world.alsn_ahead : world.alsn_passing).push_back(to_input(p));
        if (p.distance <= passing && (p.flags & 1u)) passed.push_back(p.object);
    }
    // Driven from the rear cab (the train runs the other way, RTS train +4
    // bit 0x40): its map from the rear end, facing away from the train, and
    // the train signals that end passes (testers 2026-11-28).
    const bool from_rear = place.from_rear;
    if (from_rear) {
        passed.clear();
        for (const auto& p : signals->positions(train, false))
            if (p.distance <= passing && (p.flags & 1u)) passed.push_back(p.object);
    }
    // openRTS's КЛУБ's map: the entered track's target from the front.
    if (const auto* map = route.electronic_map; map && !map->empty()) {
        std::optional<simulation::TrackTraveller> front = train.front_end();
        if (from_rear) {
            const auto rear = train.rear_end();
            front = rear ? std::optional<simulation::TrackTraveller>(
                               simulation::TrackTraveller(*train.network(), rear->node(), rear->offset(), !rear->forward()))
                         : std::nullopt;
        }
        if (front) {
            world.electronic_map = [map, network = train.network(), node = front->node(), offset = front->offset(),
                                    forward = front->forward(), passed = std::move(passed), unit_of,
                                    limits = route.limits, category = place.category, from_rear, length = train.length(),
                                    moved = std::abs(train.speed()) * simulation::train_step,
                                    objects = world.klub_objects](const std::uint32_t number, simulation::EkState& state) {
                auto target = map->update(state, *network, node, offset, forward, number, passed);
                // Past a fork's exit on the ЭК's own line: its kilometres
                // there (testers 2026-12-31), as the train's from the rear.
                if (state.beside && target.matched) {
                    simulation::update_milepost(state.milepost, *network, state.beside->node, state.beside->offset, state.beside->forward, moved);
                    if (auto at = state.milepost; at.base >= 0.0f) {
                        if (from_rear) at.decreasing = !at.decreasing;
                        else at.base += static_cast<float>(at.decreasing ? length : -length) * 0.001f;
                        target.milepost = at;
                    }
                } else {
                    state.milepost = {};
                }
                // In the ЭК mode the limits ahead are the entered track's
                // way's (testers 2026-11-26): its speed posts, and 40 km/h
                // at each switch it takes off the straight. So the objects of
                // the КЛУБ's line (testers 2026-12-28), as far as Brakes.dll
                // looks for them.
                if (target.matched && (limits || objects)) {
                    const auto way = map->way(state, *network, node, offset, forward, number);
                    if (objects && !way.parts.empty()) {
                        target.objects_known = true;
                        target.objects = simulation::way_objects(way, *network, 4000.0);
                    }
                    if (limits && !way.parts.empty()) {
                        target.way_known = true;
                        for (const auto& part : way.parts)
                            limits->limits_on(part.node, part.entry, part.exit, part.forward, part.distance, category, target.limits);
                        // The switches' limits: a setting, off for now (simulation::ek_switch_limits).
                        if (simulation::ek_switch_limits()) {
                            for (const auto& turn : way.turns) {
                                target.turns.emplace_back(turn.distance, turn.speed);
                                target.limits.emplace_back(turn.speed, turn.distance);
                            }
                        }
                        std::sort(target.limits.begin(), target.limits.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
                    }
                }
                if (target.has_target) target.unit = unit_of(target.object);
                return target;
            };
            world.electronic_map_other_way = [map, network = train.network(), node = front->node(), offset = front->offset(),
                                              forward = front->forward(), unit_of](const std::uint32_t number, const simulation::EkState& state,
                                                                                   simulation::EkTarget target) {
                target = map->other_way(state, *network, node, offset, forward, number, std::move(target));
                if (target.back) target.unit = unit_of(target.object);
                return target;
            };
        }
    }
    for (const auto& p : signals->positions(train, false)) (p.distance > passing ? world.alsn_behind : rear_passing).push_back(to_input(p));
    world.alsn_passing.insert(world.alsn_passing.end(), rear_passing.begin(), rear_passing.end());
    // OPENRTS_ALSN_TRACE=1 (automated runs): what ALSN gets each step.
    if (static const bool trace = std::getenv("OPENRTS_ALSN_TRACE") != nullptr; trace) {
        std::cout << "alsn trace: v " << train.speed() << " ahead";
        for (std::size_t k = 0; k < world.alsn_ahead.size() && k < 2; ++k)
            std::cout << " [" << world.alsn_ahead[k].distance << " f" << world.alsn_ahead[k].flags << " a" << world.alsn_ahead[k].aspect[0] << "]";
        std::cout << " passing";
        for (const auto& s : world.alsn_passing) std::cout << " [" << s.distance << " f" << s.flags << " a" << s.aspect[0] << "]";
        if (const auto& rail = world.rails.from(from_rear); rail.given)
            std::cout << " rails " << static_cast<int>(rail.code) << " border " << rail.border;
        std::cout << std::endl;
    }
    // The DLLs' Cabin::Signal from the driver's cab end, not from the end the
    // train last moved towards: standing after a cab change, the rear cab got
    // the signal ahead of the front (2026-11-29; RTS: the leading cab by the
    // train's +4 bit 0x40, set by the cab).
    if (from_rear) {
        for (const auto& p : signals->positions(train, false)) {
            if (p.distance <= passing || !(p.flags & 1u)) continue;
            dllhost::SignalInput s;
            s.distance = static_cast<float>(p.distance);
            for (auto& a : s.aspect) a = p.aspect[0];
            s.speed_limit = p.speed;
            s.unit = unit_of(p.object);
            world.signals_ahead.push_back(s);
            world.signal = {.limit = -1.0f, .next_limit = p.speed, .distance = static_cast<float>(p.distance)};
            break;
        }
        return;
    }
    auto next = signals->ahead(train);
    if (!next.valid) return;
    // Not the train signal the front passes this step, as ALSN's arrays and
    // the rear cab's (0x508520 no longer runs it for the train): at the
    // signal it may already count the train in its block and show its stop.
    // At speed a step now and then fell within those last centimetres and
    // the cab got КЖ for it: the САВПЭ said "впереди красный" in the middle
    // of a stretch of greens (the user 2026-12-09; ЭД9М at 84 km/h, 0.1 m
    // before a block signal).
    if (next.distance <= passing) {
        const auto all = signals->positions(train, true);
        const auto own = std::find_if(all.begin(), all.end(), [&](const simulation::SignalPosition& p) { return p.object == next.object; });
        if (own != all.end() && (own->flags & 1u)) {
            const auto beyond = std::find_if(all.begin(), all.end(), [&](const simulation::SignalPosition& p) {
                return p.distance > passing && (p.flags & 1u);
            });
            if (beyond != all.end()) {
                next.object = beyond->object;
                next.distance = beyond->distance;
                next.aspect = static_cast<formats::SignalAspect>((std::min)(beyond->aspect[0], 9u));
                next.speed = beyond->speed;
            }
        }
    }
    dllhost::SignalInput s;
    s.distance = static_cast<float>(next.distance);
    for (auto& a : s.aspect) a = static_cast<std::uint32_t>(next.aspect);
    s.speed_limit = next.speed;
    s.unit = unit_of(next.object);
    world.signals_ahead.push_back(s);
    world.signal = {.limit = -1.0f, .next_limit = next.speed, .distance = static_cast<float>(next.distance)};
}

} // namespace openrts::trainplugin

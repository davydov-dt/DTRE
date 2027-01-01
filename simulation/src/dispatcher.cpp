// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/simulation/dispatcher.hpp>

#include <algorithm>
#include <cmath>
#include <set>

#include <openrts/simulation/track_traveller.hpp>
#include <openrts/simulation/traffic.hpp>
#include <openrts/simulation/train.hpp>

namespace openrts::simulation {
namespace {

// Comfortable stopping distance for a holder that may lose its junction, m.
[[nodiscard]] double stopping_distance(const double speed) {
    return speed * speed / (2.0 * 0.3) + 100.0;
}

// A train this far short of its path's start, on the start's track, is on
// the path (its head before the start), m.
constexpr double approach_tolerance = 50.0;

// Whether a train covers any of [lo, hi] m of a vector node: from its rear
// end along its length.
[[nodiscard]] bool train_covers(const TrackNetwork& network, const Train& train, const std::uint32_t node, const double lo, const double hi) {
    const auto rear = train.rear_end();
    if (!rear) return false;
    auto at = rear->node();
    double offset = rear->offset();
    bool forward = rear->forward();
    double remaining = train.length();
    for (int guard = 0; guard < 200 && remaining > 1e-6; ++guard) {
        const auto* info = network.node(at);
        if (!info) break;
        const double available = forward ? info->length - offset : offset;
        const double take = (std::min)(available, remaining);
        const double a = forward ? offset : offset - take, b = forward ? offset + take : offset;
        if (at == node && (std::min)(b, hi) - (std::max)(a, lo) > 1e-3) return true;
        remaining -= take;
        if (remaining <= 1e-6) break;
        MoveStop stop = MoveStop::completed;
        const auto step = next_vector_node(network, at, forward, stop);
        if (!step) break;
        at = step->node;
        forward = step->forward;
        const auto* next = network.node(at);
        offset = forward ? 0.0 : (next ? next->length : 0.0);
    }
    return false;
}

// Whether a leg's way between leg distances [from, to] covers any of [lo, hi] m of a vector node.
[[nodiscard]] bool leg_covers(const RouteLeg& leg, const double from, const double to, const std::uint32_t node, const double lo, const double hi) {
    for (const auto& span : leg.spans) {
        if (span.node != node) continue;
        const double a = (std::max)(from, span.start), b = (std::min)(to, span.start + span.length());
        if (b <= a) continue;
        const double o1 = span.forward ? span.from + (a - span.start) : span.from - (a - span.start);
        const double o2 = span.forward ? span.from + (b - span.start) : span.from - (b - span.start);
        if ((std::min)((std::max)(o1, o2), hi) - (std::max)((std::min)(o1, o2), lo) > 1e-3) return true;
    }
    return false;
}

} // namespace

struct Dispatcher::Follower {
    std::uint64_t id{};
    PathPlan plan;
    TrainRoute route;
    RouteProgress progress;
    std::size_t span_hint{};
    std::vector<std::size_t> held; // indices into the current leg's junctions reserved ahead
    // Vector nodes the train holds (under it and reserved ahead), with the
    // travel direction: another train's way the other way stops before them.
    std::vector<std::pair<std::uint32_t, bool>> sections;
    double stood{}; // s standing still
    double speed{}; // m/s
    std::vector<RouteBlock> blocks;
    std::vector<bool> block_passed; // per block: the head went past it, or it was let through
    // The path ends on a stub track: metres from its end point on to the
    // buffer stop (0: it ends elsewhere).
    double stub_beyond{};
    bool player_service = false; // a scenario's player service (set_player_service)
    // Its both ends have been on the track the leg's reverse point lies on.
    bool on_reverse_track = false;
};

Dispatcher::Dispatcher(TrackNetwork& network, DispatcherSettings settings) : network_(&network), settings_(settings) {}

Dispatcher::~Dispatcher() = default;

void Dispatcher::assign(const std::uint64_t id, PathPlan plan, TrainRoute route) {
    clear(id);
    auto follower = std::make_unique<Follower>();
    follower->id = id;
    follower->plan = std::move(plan);
    follower->route = std::move(route);
    // A path that ends on a stub track holds the stub to its buffer stop:
    // nothing else can come in behind the train's end point. MSTS paths end
    // a few metres short of the stop signal at the buffer; held, it runs
    // enabled and the signal before it lets the train in (Pavlovsk's
    // airport track: the path ends 2.6 m before it, the entry showed red).
    // Up to a station track's length: a line running on to the route's edge
    // is no stub.
    constexpr double stub_longest = 1500.0;
    if (!follower->route.legs.empty()) {
        const auto& last = follower->route.legs.back();
        if (!last.spans.empty() && !last.marks.empty() && last.marks.back().kind == RouteMarkKind::end) {
            const auto& span = last.spans.back();
            MoveStop stop = MoveStop::completed;
            if (const auto* info = network_->node(span.node);
                info && !next_vector_node(*network_, span.node, span.forward, stop) && stop == MoveStop::end_of_track)
                if (const double beyond = span.forward ? info->length - span.to : span.to; beyond > 0.0 && beyond <= stub_longest)
                    follower->stub_beyond = beyond;
        }
    }
    followers_[id] = std::move(follower);
}

void Dispatcher::clear(const std::uint64_t id) {
    const auto it = followers_.find(id);
    if (it == followers_.end()) return;
    for (const auto& leg : it->second->route.legs) {
        for (const auto& pass : leg.junctions) network_->cancel_reservation(pass.junction, id);
    }
    followers_.erase(it);
}

void Dispatcher::cancel(Follower& follower, const std::size_t from_junction) {
    if (follower.route.legs.empty()) return;
    const auto& leg = follower.route.legs[follower.progress.leg];
    std::vector<std::size_t> kept;
    for (const auto index : follower.held) {
        if (index >= from_junction && index < leg.junctions.size()) {
            network_->cancel_reservation(leg.junctions[index].junction, follower.id);
        } else {
            kept.push_back(index);
        }
    }
    follower.held = std::move(kept);
}

const PathPlan* Dispatcher::plan(const std::uint64_t id) const {
    const auto it = followers_.find(id);
    return it == followers_.end() ? nullptr : &it->second->plan;
}

const TrainRoute* Dispatcher::route(const std::uint64_t id) const {
    const auto it = followers_.find(id);
    return it == followers_.end() ? nullptr : &it->second->route;
}

const RouteProgress* Dispatcher::progress(const std::uint64_t id) const {
    const auto it = followers_.find(id);
    return it == followers_.end() ? nullptr : &it->second->progress;
}

std::optional<double> Dispatcher::authority_ahead(const std::uint64_t id) const {
    const auto it = followers_.find(id);
    if (it == followers_.end() || !it->second->progress.on_route) return std::nullopt;
    const auto& f = *it->second;
    const auto& p = f.progress;
    double ahead = p.authority - p.head;
    // Reserved to the end of a path that ends on a stub: the stub too.
    if (f.stub_beyond > 0.0 && p.leg + 1 == f.route.legs.size() && p.authority >= f.route.legs[p.leg].length() - 0.01) ahead += f.stub_beyond;
    return (std::max)(0.0, ahead);
}

std::optional<ReservedWay> Dispatcher::reserved_way(const std::uint64_t id) const {
    const auto ahead = authority_ahead(id);
    if (!ahead) return std::nullopt;
    return ReservedWay{.ahead = *ahead, .front_leads = followers_.at(id)->progress.front_leads};
}

void Dispatcher::restore_progress(const std::uint64_t id, const std::size_t leg, const std::size_t next_mark) {
    const auto it = followers_.find(id);
    if (it == followers_.end()) return;
    auto& f = *it->second;
    if (leg >= f.route.legs.size()) return;
    cancel(f, 0);
    f.progress.leg = leg;
    f.progress.next_mark = (std::min)(next_mark, f.route.legs[leg].marks.size());
    f.progress.finished = false;
    f.span_hint = 0;
    f.on_reverse_track = false;
}

bool Dispatcher::next_leg(const std::uint64_t id) {
    const auto it = followers_.find(id);
    if (it == followers_.end()) return false;
    auto& f = *it->second;
    if (f.progress.leg + 1 >= f.route.legs.size()) return false;
    cancel(f, 0);
    ++f.progress.leg;
    f.progress.next_mark = 0;
    f.span_hint = 0;
    f.held.clear();
    f.stood = 0.0;
    f.on_reverse_track = false;
    // The blocks of the legs left behind count as passed.
    for (std::size_t b = 0; b < f.blocks.size(); ++b) {
        if (f.blocks[b].leg < f.progress.leg) f.block_passed[b] = true;
    }
    return true;
}

void Dispatcher::pass_mark(const std::uint64_t id) {
    const auto it = followers_.find(id);
    if (it != followers_.end()) ++it->second->progress.next_mark;
}

void Dispatcher::set_blocks(const std::uint64_t id, std::vector<RouteBlock> blocks) {
    const auto it = followers_.find(id);
    if (it == followers_.end()) return;
    auto& f = *it->second;
    std::sort(blocks.begin(), blocks.end(),
              [](const RouteBlock& a, const RouteBlock& b) { return a.leg != b.leg ? a.leg < b.leg : a.distance < b.distance; });
    f.blocks = std::move(blocks);
    f.block_passed.assign(f.blocks.size(), false);
}

void Dispatcher::enable_block(const std::uint32_t key, const bool enabled, const double no_return) {
    const bool was = block_enabled(key);
    block_enabled_[key] = enabled;
    if (!enabled || was) return;
    // Trains whose way already runs past it and that are near it go on.
    for (auto& [id, follower] : followers_) {
        auto& f = *follower;
        const auto& p = f.progress;
        for (std::size_t b = 0; b < f.blocks.size(); ++b) {
            const auto& block = f.blocks[b];
            if (block.key != key || f.block_passed[b] || block.leg != p.leg || !p.on_route) continue;
            if (p.authority > block.distance + 0.5 && block.distance - p.head < no_return) f.block_passed[b] = true;
        }
    }
}

bool Dispatcher::block_enabled(const std::uint32_t key) const {
    const auto it = block_enabled_.find(key);
    return it == block_enabled_.end() || it->second;
}

const std::vector<RouteBlock>* Dispatcher::blocks(const std::uint64_t id) const {
    const auto it = followers_.find(id);
    return it == followers_.end() ? nullptr : &it->second->blocks;
}

bool Dispatcher::reached_block(const std::uint64_t id, const std::uint32_t key) const {
    const auto it = followers_.find(id);
    if (it == followers_.end() || !it->second->progress.on_route) return false;
    const auto& p = it->second->progress;
    return std::ranges::any_of(it->second->blocks, [&](const RouteBlock& block) {
        return block.key == key && block.leg == p.leg && p.head >= block.distance - traffic_stop_margin - 5.0
            && (block.holds || p.tail <= block.distance);
    });
}

bool Dispatcher::reserved_to_block(const std::uint64_t id, const std::uint32_t key) const {
    const auto it = followers_.find(id);
    if (it == followers_.end() || !it->second->progress.on_route) return false;
    const auto& p = it->second->progress;
    return std::ranges::any_of(it->second->blocks, [&](const RouteBlock& block) {
        if (block.key != key || block.leg != p.leg) return false;
        return block.holds ? p.blocked_point == key : p.tail <= block.distance && p.authority >= block.distance - 0.5;
    });
}

void Dispatcher::set_player_service(const std::uint64_t id, const bool player) {
    const auto it = followers_.find(id);
    if (it != followers_.end()) it->second->player_service = player;
}

std::vector<std::uint64_t> Dispatcher::routed() const {
    std::vector<std::uint64_t> ids;
    for (const auto& [id, _] : followers_) ids.push_back(id);
    return ids;
}

std::optional<double> Dispatcher::eta(const Follower& follower, const std::uint32_t junction, const double speed) const {
    if (!follower.progress.on_route || follower.route.legs.empty()) return std::nullopt;
    const auto& leg = follower.route.legs[follower.progress.leg];
    for (const auto& pass : leg.junctions) {
        if (pass.junction != junction || pass.distance <= follower.progress.head) continue;
        return (pass.distance - follower.progress.head) / (std::max)(speed, 2.0);
    }
    return std::nullopt;
}

void Dispatcher::update(const std::span<const Train* const> trains) {
    std::map<std::uint64_t, const Train*> by_id;
    for (const auto* train : trains) {
        if (train) by_id[train->id()] = train;
    }
    for (auto it = followers_.begin(); it != followers_.end();) {
        if (by_id.contains(it->first)) {
            ++it;
            continue;
        }
        const auto id = it->first;
        ++it;
        clear(id);
    }
    for (auto& [id, follower] : followers_) {
        auto& f = *follower;
        const auto* train = by_id[id];
        auto& p = f.progress;
        f.speed = std::abs(train->speed());
        f.stood = f.speed < 0.1 ? f.stood + train_step : 0.0;
        if (!train->placed() || f.route.legs.empty()) {
            p.on_route = false;
            continue;
        }
        const auto front = train->front_end();
        const auto rear = train->rear_end();
        // Where the train is on its leg.
        const auto locate = [&](const RouteLeg& leg, std::size_t& hint, double& head, double& tail, bool& front_leads) {
            std::optional<double> at_front, at_rear;
            if (front) at_front = leg.locate(front->node(), front->offset(), hint, &hint);
            if (rear) at_rear = leg.locate(rear->node(), rear->offset(), hint);
            if (!at_front && !at_rear) {
                // Standing just short of the leg's start on its track (a path
                // begun a metre or two ahead of the train, testers
                // 2026-12-18): on it, its head that far before the start, so
                // the junctions from the first on are reserved. A way back
                // from a reverse point the train ran past: however far.
                if (leg.spans.empty() || leg.spans.front().start > 1e-3) return false;
                const auto& first = leg.spans.front();
                const auto short_of = [&](const std::optional<TrackTraveller>& end) -> std::optional<double> {
                    if (!end || end->node() != first.node) return std::nullopt;
                    const double d = first.forward ? first.from - end->offset() : end->offset() - first.from;
                    if (d < 0.0 || (p.leg == 0 && d > approach_tolerance)) return std::nullopt;
                    return d;
                };
                const auto d_front = short_of(front), d_rear = short_of(rear);
                if (!d_front && !d_rear) return false;
                front_leads = d_front && (!d_rear || *d_front <= *d_rear);
                head = -(front_leads ? *d_front : *d_rear);
                tail = head - train->length();
                return true;
            }
            if (at_front && at_rear) {
                front_leads = *at_front >= *at_rear;
                head = (std::max)(*at_front, *at_rear);
                tail = (std::min)(*at_front, *at_rear);
            } else {
                // One end is off the leg: the train's front has run past the
                // leg's end (or its tail is still short of the start). Keep the
                // orientation the train has: turning it around here would make
                // the driver run back along the path it has just covered.
                head = at_front ? *at_front : *at_rear + train->length();
                tail = (std::max)(0.0, head - train->length());
                // The end on the leg may be the trailing one, the leg's end
                // (a reverse point, the path's end) lying under the train:
                // the head is past it. Taken for the head, the rear of an
                // engine coupled to cars standing over the reverse point
                // held it on the leg for good (2026-12-25).
                const auto& end = at_front ? *front : *rear;
                std::size_t on = 0;
                (void)leg.locate(end.node(), end.offset(), hint, &on);
                const bool along = end.forward() == leg.spans[on].forward; // the train's front points along the leg
                const auto& last = leg.spans.back();
                if (along != front_leads && head + train->length() >= leg.length()
                    && train_covers(*network_, *train, last.node, last.to - 0.5, last.to + 0.5)) {
                    tail = head;
                    head += train->length();
                    front_leads = along;
                }
            }
            return true;
        };
        // A player's service takes a reverse point once its whole train is on
        // the track the point lies on (set_player_service): the cars it is
        // to couple to may stand before the point, over it or past it. Here
        // it also stands, so that a train still running is not turned.
        const auto reverses = [&] {
            const auto& marks = f.route.legs[p.leg].marks;
            return p.leg + 1 < f.route.legs.size() && !marks.empty() && marks.back().kind == RouteMarkKind::reverse;
        };
        if (f.player_service && reverses() && !f.route.legs[p.leg].spans.empty()) {
            const auto node = f.route.legs[p.leg].spans.back().node;
            if (front && rear && front->node() == node && rear->node() == node) f.on_reverse_track = true;
            if (f.on_reverse_track && f.stood >= 1.0) next_leg(id);
        }
        p.on_route = locate(f.route.legs[p.leg], f.span_hint, p.head, p.tail, p.front_leads);
        if (!p.on_route) {
            cancel(f, 0);
            f.sections.clear();
            continue;
        }
        const auto& leg = f.route.legs[p.leg];
        // Marks reached: points to run through as the head passes them,
        // waiting points once passed (the driver passes them after the wait).
        while (p.next_mark < leg.marks.size()) {
            const auto& mark = leg.marks[p.next_mark];
            const bool passed = mark.kind == RouteMarkKind::via ? p.head >= mark.distance - 1.0 : p.head > mark.distance + 5.0;
            if (!passed || &mark == &leg.marks.back()) break;
            ++p.next_mark;
        }
        // The leg's end: standing near a reverse point continues on the next
        // leg; standing at the end point finishes the path.
        const bool at_end = p.head >= leg.length() - 30.0 && f.stood >= 1.0;
        if (at_end && !leg.marks.empty()) {
            if (reverses()) {
                next_leg(id);
                p.on_route = locate(f.route.legs[p.leg], f.span_hint, p.head, p.tail, p.front_leads);
                if (!p.on_route) continue;
            } else if (leg.marks.back().kind == RouteMarkKind::end && p.head >= leg.length() - 20.0) {
                p.finished = true;
                p.next_mark = leg.marks.size();
            }
        }
        reserve(f, *train, trains);
    }
}

void Dispatcher::reserve(Follower& f, const Train& train, const std::span<const Train* const> trains) {
    auto& p = f.progress;
    const auto& leg = f.route.legs[p.leg];
    const auto& junctions = leg.junctions;
    p.authority = leg.length();
    p.blocked_at.reset();
    p.blocked_by = 0;
    p.blocked_point.reset();
    // The first enabled block point ahead on this leg ends the way there.
    double block_limit = leg.length() + 1.0;
    std::optional<std::uint32_t> block_key;
    for (std::size_t b = 0; b < f.blocks.size(); ++b) {
        const auto& block = f.blocks[b];
        if (block.leg != p.leg || f.block_passed[b] || !block.holds) continue;
        if (p.head > block.distance + 1.0) {
            f.block_passed[b] = true;
            continue;
        }
        if (!block_enabled(block.key)) continue;
        if (block.distance < block_limit) {
            block_limit = block.distance;
            block_key = block.key;
        }
    }
    const double reach = p.head + settings_.horizon;
    const auto first = static_cast<std::size_t>(
        std::upper_bound(junctions.begin(), junctions.end(), p.head + 0.01,
                         [](const double d, const RouteJunction& pass) { return d < pass.distance; })
        - junctions.begin());

    // The nodes of the leg between two leg distances (spans that only touch
    // an end do not count).
    const auto section = [&](const double from, const double to) {
        std::vector<std::pair<std::uint32_t, bool>> nodes;
        for (const auto& span : leg.spans) {
            const double end = span.start + span.length();
            if (end <= from + 1e-3 || span.start >= to - 1e-3) continue;
            nodes.emplace_back(span.node, span.forward);
        }
        return nodes;
    };
    // Another routed train holds or is reserved over one of these nodes the
    // other way.
    const auto opposed = [&](const std::vector<std::pair<std::uint32_t, bool>>& nodes) -> std::optional<std::uint64_t> {
        for (const auto& [other_id, other] : followers_) {
            if (other_id == f.id) continue;
            for (const auto& [node, forward] : nodes) {
                for (const auto& [held_node, held_forward] : other->sections) {
                    if (held_node == node && held_forward != forward) return other_id;
                }
            }
        }
        return std::nullopt;
    };
    // The holder's way runs over these nodes the other way (it will want them).
    const auto wants_against = [&](const std::uint64_t holder, const std::vector<std::pair<std::uint32_t, bool>>& nodes) {
        const auto it = followers_.find(holder);
        if (it == followers_.end() || it->second->route.legs.empty()) return false;
        const auto& g = *it->second;
        const auto& other_leg = g.route.legs[g.progress.leg];
        for (const auto& span : other_leg.spans) {
            if (span.start + span.length() < g.progress.tail) continue;
            for (const auto& [node, forward] : nodes) {
                if (span.node == node && span.forward != forward) return true;
            }
        }
        return false;
    };
    const auto speed_of = [&](const std::uint64_t id) {
        for (const auto* t : trains) {
            if (t && t->id() == id) return std::abs(t->speed());
        }
        return 0.0;
    };

    std::vector<std::size_t> now_held;
    std::optional<std::size_t> blocked;
    bool section_in_use = false; // blocked by a train on the way beyond: give the junction up
    for (std::size_t j = first; j < junctions.size(); ++j) {
        const auto& pass = junctions[j];
        if (pass.distance > block_limit) break;
        if (pass.distance > reach) {
            p.authority = pass.distance;
            break;
        }
        auto* state = network_->junction(pass.junction);
        if (!state) continue;
        // The way beyond this junction, up to the next one.
        const double next = j + 1 < junctions.size() ? junctions[j + 1].distance : leg.length();
        const auto beyond = section(pass.distance, next);
        if (const auto against = opposed(beyond)) {
            p.authority = pass.distance;
            p.blocked_at = pass.junction;
            p.blocked_by = *against;
            blocked = j;
            section_in_use = true;
            break;
        }
        auto& queue = state->reservations;
        auto mine = std::find_if(queue.begin(), queue.end(), [&](const auto& r) { return r.first == f.id; });
        if (mine == queue.end()) {
            queue.emplace_back(f.id, pass.branch);
        } else {
            mine->second = pass.branch;
        }
        if (queue.front().first != f.id && !state->occupied) {
            // Take the junction over when this train gets there clearly
            // earlier and the holder is still far off (0x48C924).
            const auto holder = queue.front().first;
            const auto holder_it = followers_.find(holder);
            const double my_eta = (pass.distance - p.head) / (std::max)(f.speed, 2.0);
            const double holder_speed = speed_of(holder);
            const auto holder_eta = holder_it == followers_.end() ? std::nullopt : eta(*holder_it->second, pass.junction, holder_speed);
            bool take = !holder_eta; // a stale entry: the holder no longer comes here
            if (holder_eta && my_eta + settings_.takeover_margin < *holder_eta) {
                const auto& g = holder_it->second->progress;
                double holder_distance = 0.0;
                for (const auto& other_pass : holder_it->second->route.legs[g.leg].junctions) {
                    if (other_pass.junction == pass.junction && other_pass.distance > g.head) {
                        holder_distance = other_pass.distance - g.head;
                        break;
                    }
                }
                take = holder_distance > stopping_distance(holder_speed);
            }
            if (take) {
                const auto entry = std::find_if(queue.begin(), queue.end(), [&](const auto& r) { return r.first == f.id; });
                const auto moved = *entry;
                queue.erase(entry);
                queue.insert(queue.begin(), moved);
            }
        }
        if (queue.front().first != f.id) {
            p.authority = pass.distance;
            p.blocked_at = pass.junction;
            p.blocked_by = queue.front().first;
            blocked = j;
            break;
        }
        if (!state->occupied) {
            if (state->selected != pass.branch && !network_->throw_junction(pass.junction, pass.branch, f.id)) {
                p.authority = pass.distance;
                p.blocked_at = pass.junction;
                blocked = j;
                break;
            }
            if (!state->settled()) {
                // The blades are still moving: wait at the junction.
                p.authority = pass.distance;
                p.blocked_at = pass.junction;
                blocked = j;
                break;
            }
        } else if (state->selected != pass.branch || !state->settled()) {
            // Under another train and set the other way, or still moving.
            p.authority = pass.distance;
            p.blocked_at = pass.junction;
            blocked = j;
            break;
        }
        now_held.push_back(j);
    }
    // Blocked by a train whose way comes through the stretch before the
    // blocking junction the other way: do not enter that stretch (a single
    // line between two junctions), stop at the junction before it.
    if (blocked && p.blocked_by != 0 && *blocked > first) {
        const auto before = *blocked - 1;
        if (junctions[before].distance > p.head
            && wants_against(p.blocked_by, section(junctions[before].distance, junctions[*blocked].distance))) {
            network_->cancel_reservation(junctions[before].junction, f.id);
            std::erase(now_held, before);
            p.authority = junctions[before].distance;
            p.blocked_at = junctions[before].junction;
        }
    }
    // Reservations ahead that the way no longer reaches are given up; the
    // queue place at the blocking junction is kept.
    for (const auto index : f.held) {
        if (index < first || index >= junctions.size()) continue;
        if (std::find(now_held.begin(), now_held.end(), index) != now_held.end()) continue;
        if (blocked && index == *blocked && !section_in_use && p.blocked_at == junctions[index].junction) continue;
        network_->cancel_reservation(junctions[index].junction, f.id);
    }
    // A train waiting for the way beyond a junction lets others have it
    // meanwhile (they may need it to clear that way).
    if (blocked && section_in_use) network_->cancel_reservation(junctions[*blocked].junction, f.id);
    f.held = std::move(now_held);
    if (blocked && !section_in_use && p.blocked_at == junctions[*blocked].junction) f.held.push_back(*blocked);
    if (block_key && block_limit < p.authority) {
        p.authority = block_limit;
        p.blocked_point = block_key;
    }
    // A diamond crossing ahead (simulation/diamonds.hpp: two tracks crossing
    // with no junction, so no junction's queue tells it): its other track in
    // another routed train's way held, or under a train, stops the way short
    // of the crossing's span.
    if (const auto& diamonds = network_->diamonds(); !diamonds.empty()) {
        const double before = p.authority;
        for (const auto& span : leg.spans) {
            const double a = (std::max)(p.head, span.start), b = (std::min)(p.authority, span.start + span.length());
            if (b <= a) continue;
            const double o1 = span.forward ? span.from + (a - span.start) : span.from - (a - span.start);
            const double o2 = span.forward ? span.from + (b - span.start) : span.from - (b - span.start);
            for (const auto& hit : diamonds_on(diamonds, span.node, (std::min)(o1, o2), (std::max)(o1, o2))) {
                const auto& mine = diamonds[hit.diamond].side[hit.side];
                const auto& other = diamonds[hit.diamond].side[1 - hit.side];
                // Where the way comes onto the span; a train already on it goes on.
                const double near_end = span.forward ? mine.from : mine.to;
                const double entry = span.start + (span.forward ? near_end - span.from : span.from - near_end);
                if (entry <= p.head + 0.5 || entry >= p.authority) continue;
                std::uint64_t by = 0;
                for (const auto& [other_id, g] : followers_) {
                    if (other_id == f.id || g->route.legs.empty()) continue;
                    const auto& gp = g->progress;
                    if (gp.on_route && leg_covers(g->route.legs[gp.leg], gp.tail, gp.authority, other.node, other.from, other.to)) by = other_id;
                }
                bool under = false;
                for (const auto* t : trains)
                    if (t && t->id() != f.id && t->placed() && train_covers(*network_, *t, other.node, other.from, other.to)) {
                        under = true;
                        if (by == 0) by = t->id();
                    }
                if (by == 0 && !under) continue;
                p.authority = entry;
                p.blocked_at.reset();
                p.blocked_by = by;
            }
        }
        // The junctions past it are given up: the train holding the crossing may need them to clear it.
        if (p.authority < before)
            std::erase_if(f.held, [&](const std::size_t index) {
                if (index >= junctions.size() || junctions[index].distance <= p.authority) return false;
                network_->cancel_reservation(junctions[index].junction, f.id);
                return true;
            });
    }
    f.sections = section(p.tail, p.authority);
    (void)train;
}

} // namespace openrts::simulation

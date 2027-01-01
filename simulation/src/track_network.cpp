// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/simulation/track_network.hpp>

#include <algorithm>
#include <cmath>

namespace openrts::simulation {
namespace {

[[nodiscard]] TrackPoint uid_point(const formats::TrackNodeUid& uid) {
    return {.tile_x = uid.tile_x, .tile_z = uid.tile_z, .x = uid.x, .y = uid.y, .z = uid.z, .heading = uid.heading,
            .pitch = uid.pitch};
}

} // namespace

void TrackNetwork::set_rail_joint_layout(const RailJointLayout layout) {
    if (layout == rail_joints_.layout()) return;
    std::vector<double> lengths(nodes_.size());
    for (std::size_t n = 0; n < nodes_.size(); ++n) {
        if (nodes_[n].kind == formats::TrackNodeKind::vector) lengths[n] = nodes_[n].length;
    }
    rail_joints_.set_layout(layout, lengths);
}

TrackNetwork::TrackNetwork(formats::TrackDatabase database, formats::TrackSectionLibrary sections)
    : database_(std::move(database)), sections_(std::move(sections)) {
    nodes_.resize(database_.nodes.size());
    for (const auto& source : database_.nodes) {
        if (source.index == 0) continue;
        auto& node = nodes_[source.index];
        node.index = source.index;
        node.kind = source.kind;
        node.pins = source.pins;
        node.uid = source.uid;

        switch (source.kind) {
        case formats::TrackNodeKind::vector: {
            double offset = 0.0;
            for (const auto& placement : source.sections) {
                const auto* definition = sections_.section(placement.section);
                if (!definition) {
                    issues_.push_back({source.index, "unknown track section " + std::to_string(placement.section)});
                }
                const double length = definition ? definition->length : 0.0;
                node.sections.push_back({&placement, definition, offset, length});
                offset += length;
            }
            node.length = offset;
            for (const auto id : source.items) {
                if (id >= database_.items.size()) {
                    issues_.push_back({source.index, "unknown track item " + std::to_string(id)});
                    continue;
                }
                node.items.push_back({id, database_.items[id].distance});
            }
            std::stable_sort(node.items.begin(), node.items.end(),
                             [](const auto& a, const auto& b) { return a.offset < b.offset; });
            if (node.pins.size() != 2) issues_.push_back({source.index, "vector node without two pins"});
            break;
        }
        case formats::TrackNodeKind::junction: {
            node.shape = sections_.shape(source.junction_shape);
            if (!node.shape) {
                issues_.push_back({source.index, "unknown junction shape " + std::to_string(source.junction_shape)});
            }
            if (node.pins.size() < 3) issues_.push_back({source.index, "junction with fewer than two branches"});
            JunctionState state;
            if (node.shape && node.shape->main_route && *node.shape->main_route < node.branch_count()) {
                state.main_route = *node.shape->main_route;
            }
            state.selected = state.main_route;
            state.position = state.target_position();
            junctions_[source.index] = state;
            if (node.uid) {
                junction_objects_[{node.uid->world_tile_x, node.uid->world_tile_z, node.uid->world_uid}] = source.index;
            }
            break;
        }
        case formats::TrackNodeKind::end:
            break;
        }

        for (const auto& pin : node.pins) {
            if (!database_.node(pin.node)) {
                issues_.push_back({source.index, "pin to missing node " + std::to_string(pin.node)});
            }
        }
    }
    // Asked for by every train and signal in every step: by index.
    junction_at_.assign(nodes_.size(), nullptr);
    for (auto& [node, state] : junctions_) junction_at_[node] = &state;
}

std::unique_ptr<TrackNetwork> TrackNetwork::load(const core::Vfs& vfs, const core::VirtualPath& route,
                                                 std::string* error) {
    auto sections = formats::load_track_sections(vfs, route);
    if (!sections.ok()) {
        if (error) *error = "tsection.dat: " + sections.error;
        return nullptr;
    }
    auto database = formats::load_track_database(vfs, route);
    if (!database.ok()) {
        if (error) *error = "track database: " + database.error;
        return nullptr;
    }
    return std::make_unique<TrackNetwork>(std::move(database), std::move(sections));
}

const NetworkNode* TrackNetwork::node(const std::uint32_t index) const {
    if (index == 0 || index >= nodes_.size() || nodes_[index].index != index) return nullptr;
    return &nodes_[index];
}

JunctionState* TrackNetwork::junction(const std::uint32_t node) {
    return node < junction_at_.size() ? junction_at_[node] : nullptr;
}

const JunctionState* TrackNetwork::junction(const std::uint32_t node) const {
    return node < junction_at_.size() ? junction_at_[node] : nullptr;
}

bool TrackNetwork::throw_junction(const std::uint32_t node, const std::uint32_t branch, const std::uint64_t owner) {
    note_write();
    auto* state = junction(node);
    const auto* info = this->node(node);
    if (!state || !info || branch >= info->branch_count() || state->occupied || !state->occupants.empty()) return false;
    if (!state->reservations.empty() && state->reservations.front().first != owner) return false;
    state->selected = branch;
    if (throw_seconds_ <= 0.0f) state->position = state->target_position();
    return true;
}

void TrackNetwork::force_junction(const std::uint32_t node, const std::uint32_t branch) {
    auto* state = junction(node);
    const auto* info = this->node(node);
    if (!state || !info || branch >= info->branch_count()) return;
    state->selected = branch;
    state->position = state->target_position();
}

void TrackNetwork::set_throw_seconds(const float seconds) noexcept {
    throw_seconds_ = std::clamp(seconds, 0.0f, 30.0f);
    if (throw_seconds_ <= 0.0f) {
        for (auto& [_, state] : junctions_) state.position = state.target_position();
    }
}

void TrackNetwork::update(const float elapsed) {
    if (elapsed <= 0.0f) return;
    if (throw_seconds_ <= 0.0f) {
        for (auto& [_, state] : junctions_) state.position = state.target_position();
        return;
    }
    const float step = elapsed / throw_seconds_;
    for (auto& [_, state] : junctions_) {
        const float target = state.target_position();
        if (state.position < target) {
            state.position = (std::min)(target, state.position + step);
        } else if (state.position > target) {
            state.position = (std::max)(target, state.position - step);
        }
    }
}

void TrackNetwork::cancel_reservation(const std::uint32_t node, const std::uint64_t owner) {
    note_write();
    auto* state = junction(node);
    if (!state) return;
    const auto before = state->reservations.size();
    const bool was_first = !state->reservations.empty() && state->reservations.front().first == owner;
    std::erase_if(state->reservations, [&](const auto& r) { return r.first == owner; });
    if (state->reservations.size() == before || state->occupied || !state->occupants.empty() || !was_first || switches_stay_) return;
    state->selected = state->reservations.empty() ? state->main_route : state->reservations.front().second;
    if (throw_seconds_ <= 0.0f) state->position = state->target_position();
}

void TrackNetwork::release_junction(const std::uint32_t node, const std::uint64_t owner) {
    note_write();
    auto* state = junction(node);
    if (!state) return;
    std::erase(state->occupants, owner);
    state->clearance.erase(owner);
    std::erase_if(state->reservations, [&](const auto& r) { return r.first == owner; });
    // Another train is still on it: occupied, and its switch stays.
    if (!state->occupants.empty()) {
        state->occupied = true;
        return;
    }
    state->occupied = false;
    const auto target = state->reservations.empty() ? state->main_route : state->reservations.front().second;
    if (switches_stay_) {
        if (target != state->selected) want_switch(node, target, owner);
        return;
    }
    state->selected = target;
    if (throw_seconds_ <= 0.0f) state->position = state->target_position();
}

void TrackNetwork::want_switch(const std::uint32_t node, const std::uint32_t branch, const std::uint64_t owner, const bool run_through) {
    note_write();
    // Nobody takes them (a single player's track): a bound, not a leak.
    if (wanted_.size() >= 4096) wanted_.erase(wanted_.begin(), wanted_.begin() + 2048);
    wanted_.push_back({node, branch, owner, run_through});
}

void TrackNetwork::apply(const JunctionWrite& write) {
    note_write();
    auto* state = junction(write.junction);
    if (!state) return;
    using Kind = JunctionWrite::Kind;
    switch (write.kind) {
    case Kind::release:
        release_junction(write.junction, write.owner);
        break;
    case Kind::drop_clearance:
        state->clearance.erase(write.owner);
        break;
    case Kind::occupy:
        state->occupied = true;
        if (const auto at = std::lower_bound(state->occupants.begin(), state->occupants.end(), write.owner);
            at == state->occupants.end() || *at != write.owner)
            state->occupants.insert(at, write.owner);
        break;
    case Kind::run_through:
        // The switch pushed over; on a network game's track the train's
        // owner sets it (want_switch).
        if (state->selected == write.branch) break;
        if (switches_stay_) want_switch(write.junction, write.branch, write.owner, true);
        else state->selected = write.branch;
        break;
    case Kind::hold_clearance:
        state->clearance[write.owner] = write.metres;
        break;
    }
}

void TrackNetwork::keep_occupants(const std::vector<std::uint64_t>& on_track) {
    const auto gone = [&](const std::uint64_t id) { return !std::binary_search(on_track.begin(), on_track.end(), id); };
    for (auto& [node, state] : junctions_) {
        if (state.occupants.empty() && state.clearance.empty()) continue;
        std::erase_if(state.occupants, gone);
        std::erase_if(state.clearance, [&](const auto& c) { return gone(c.first); });
    }
}

void apply_junction_writes(TrackNetwork& network, std::vector<JunctionWrite> writes) {
    using Kind = JunctionWrite::Kind;
    const auto pass = [](const JunctionWrite& w) { return w.kind == Kind::release || w.kind == Kind::drop_clearance ? 0 : 1; };
    std::stable_sort(writes.begin(), writes.end(), [&](const JunctionWrite& a, const JunctionWrite& b) {
        if (pass(a) != pass(b)) return pass(a) < pass(b);
        return a.owner < b.owner;
    });
    for (const auto& write : writes) network.apply(write);
}

void apply_junction_writes_in_order(TrackNetwork& network, std::vector<JunctionWrite> writes) {
    using Kind = JunctionWrite::Kind;
    const auto pass = [](const JunctionWrite& w) { return w.kind == Kind::release || w.kind == Kind::drop_clearance ? 0 : 1; };
    std::stable_sort(writes.begin(), writes.end(), [&](const JunctionWrite& a, const JunctionWrite& b) { return pass(a) < pass(b); });
    for (const auto& write : writes) network.apply(write);
}

std::optional<std::uint32_t> TrackNetwork::junction_for_object(const std::int32_t tile_x, const std::int32_t tile_z,
                                                               const std::uint32_t uid) const {
    const auto it = junction_objects_.find({tile_x, tile_z, uid});
    if (it == junction_objects_.end()) return std::nullopt;
    return it->second;
}

std::optional<TrackPoint> TrackNetwork::point(const std::uint32_t index, const double offset) const {
    const auto* node = this->node(index);
    if (!node || node->sections.empty()) return std::nullopt;
    const auto clamped = std::clamp(offset, 0.0, node->length);
    auto section = std::upper_bound(node->sections.begin(), node->sections.end(), clamped,
                                    [](const double value, const NetworkSection& s) { return value < s.start; });
    if (section != node->sections.begin()) --section;
    if (!section->definition) return section_start(*section->placement);
    return evaluate_section(*section->placement, *section->definition, clamped - section->start);
}

const std::vector<Diamond>& TrackNetwork::diamonds() const {
    std::call_once(diamonds_once_, [this] { diamonds_ = find_diamonds(*this).diamonds; });
    return diamonds_;
}

std::optional<TrackPoint> TrackNetwork::node_position(const std::uint32_t index) const {
    const auto* node = this->node(index);
    if (!node) return std::nullopt;
    if (node->uid) return uid_point(*node->uid);
    if (node->kind == formats::TrackNodeKind::vector) return point(index, 0.0);
    return std::nullopt;
}

namespace {

// Each vector node's nearest place within `limit()` of `target`, given to
// `found` (locate, locate_all). Refined round its best sample before it is
// compared with the other nodes: just past a switch the branches are
// centimetres apart, the samples up to half a step off, and the other
// branch's sample may be the nearer one (2026-12-25: a path from such a place
// did not connect).
template <typename Limit, typename Found>
void each_nearest(const TrackNetwork& network, const std::vector<NetworkNode>& nodes, const TrackPoint& target,
                  const double max_distance, const double step, const Limit& limit, const Found& found) {
    std::optional<TrackNetwork::Location> nearest;
    const auto consider = [&](const std::uint32_t node, const double offset) {
        const auto p = network.point(node, offset);
        if (!p) return;
        const double d = distance(*p, target);
        if (!nearest || d < nearest->distance) nearest = TrackNetwork::Location{node, offset, d};
    };
    for (const auto& node : nodes) {
        if (node.kind != formats::TrackNodeKind::vector || node.sections.empty()) continue;
        // Skip nodes whose start is far beyond their length (cheap tile cull).
        const auto start = network.point(node.index, 0.0);
        if (!start || distance(*start, target) > node.length + max_distance) continue;
        nearest.reset();
        // Of its sections only those that can hold a place near enough are walked, a sample that is farther off by more
        // than the refining below can win back is not one (a long node of a big route has kilometres of them, and a
        // route thousands of points to find: 3 s of the Kiev line's stations).
        const double reach = max_distance + step;
        double offset = 0.0;
        for (std::size_t s = 0; s < node.sections.size() && offset < node.length; ++s) {
            const double end = s + 1 < node.sections.size() ? (std::min)(node.sections[s + 1].start, node.length) : node.length;
            const auto from = network.point(node.index, node.sections[s].start);
            const bool near = !from || distance(*from, target) <= (end - node.sections[s].start) + reach;
            for (; offset < end; offset += step)
                if (near) consider(node.index, offset);
        }
        consider(node.index, node.length);
        // A node whose track cannot be near enough (half a step nearer than
        // its sample) is left out.
        if (!nearest || nearest->distance - step * 0.5 > limit()) continue;
        for (double span = step; span > 0.001; span *= 0.5) {
            const auto centre = nearest->offset;
            for (const double candidate : {centre - span * 0.5, centre + span * 0.5})
                if (candidate >= 0.0 && candidate <= node.length) consider(node.index, candidate);
        }
        if (nearest->distance <= max_distance) found(*nearest);
    }
}

} // namespace

std::optional<TrackNetwork::Location> TrackNetwork::locate(const TrackPoint& target, const double max_distance,
                                                           const double step) const {
    std::optional<Location> best;
    each_nearest(*this, nodes_, target, max_distance, step, [&] { return best ? best->distance : max_distance; },
                 [&](const Location& place) {
                     if (!best || place.distance < best->distance) best = place;
                 });
    return best;
}

std::vector<TrackNetwork::Location> TrackNetwork::locate_all(const TrackPoint& target, const double max_distance, const double step) const {
    std::vector<Location> found;
    each_nearest(*this, nodes_, target, max_distance, step, [&] { return max_distance; }, [&](const Location& place) { found.push_back(place); });
    return found;
}

JointStatistics TrackNetwork::measure_joints(const std::size_t worst) const {
    std::vector<GeometryJoint> joints;
    for (const auto& node : nodes_) {
        if (node.kind != formats::TrackNodeKind::vector || node.sections.empty()) continue;
        // Between consecutive sections of the node.
        for (std::size_t i = 0; i + 1 < node.sections.size(); ++i) {
            const auto& a = node.sections[i];
            const auto& b = node.sections[i + 1];
            if (!a.definition) continue;
            const auto end = evaluate_section(*a.placement, *a.definition, a.length);
            const auto start = section_start(*b.placement);
            joints.push_back({node.index, node.index, i, false, distance(end, start),
                              heading_difference(end.heading, start.heading)});
        }
        // At the node ends, against the linked node.
        for (std::size_t end_index = 0; end_index < 2 && end_index < node.pins.size(); ++end_index) {
            const auto mine = point(node.index, end_index == 0 ? 0.0 : node.length);
            const auto& pin = node.pins[end_index];
            const auto* other = this->node(pin.node);
            if (!mine || !other) continue;
            std::optional<TrackPoint> theirs;
            if (other->kind == formats::TrackNodeKind::vector) {
                theirs = point(other->index, pin.direction == 1 ? 0.0 : other->length);
            } else {
                theirs = node_position(other->index);
            }
            if (!theirs) continue;
            joints.push_back({node.index, other->index, end_index, true, distance(*mine, *theirs), 0.0});
        }
    }

    JointStatistics statistics{.count = joints.size()};
    if (joints.empty()) return statistics;
    std::sort(joints.begin(), joints.end(), [](const auto& a, const auto& b) { return a.gap > b.gap; });
    statistics.max = joints.front().gap;
    statistics.median = joints[joints.size() / 2].gap;
    statistics.p95 = joints[joints.size() / 20].gap;
    joints.resize((std::min)(worst, joints.size()));
    statistics.worst = std::move(joints);
    return statistics;
}

} // namespace openrts::simulation

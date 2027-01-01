// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/track/network.hpp>

#include <openrts/track/bundle.hpp>
#include <openrts/track/formula.hpp>

#include <cmath>
#include <map>
#include <mutex>
#include <numbers>

namespace openrts::track {

PieceSource with_mirroring(PieceSource source) {
    struct Cache {
        std::mutex mutex;
        // By the definition mirrored (kept alive with it).
        std::map<const TrackPieceDefinition*,
                 std::pair<std::shared_ptr<const TrackPieceDefinition>, std::shared_ptr<const TrackPieceDefinition>>>
            mirrors;
    };
    auto cache = std::make_shared<Cache>();
    return [source = std::move(source), cache](const TrackPiece& piece) -> std::shared_ptr<const TrackPieceDefinition> {
        auto definition = source ? source(piece) : nullptr;
        if (!definition || !piece.mirrored) return definition;
        const std::lock_guard lock(cache->mutex);
        auto& entry = cache->mirrors[definition.get()];
        if (!entry.second) entry = {definition, std::make_shared<const TrackPieceDefinition>(mirror_piece(*definition))};
        return entry.second;
    };
}

std::vector<NetworkConnector> object_connectors(const scene::Object& object, const PieceSource& pieces) {
    std::vector<NetworkConnector> out;
    // A line of several tracks: each track's ends (its axis's are not track).
    if (const auto* bundle = object.get<TrackBundle>(); bundle && (object.get<TrackAlignment>() || object.get<TrackFormula>())) {
        const auto shape = bundle_shape(object, pieces);
        if (!shape || !shape->ok()) return out;
        const auto ends = shape->connectors();
        for (std::uint32_t i = 0; i < ends.size() && i / 2 < bundle->tracks.size(); ++i) {
            const auto& track = bundle->tracks[i / 2];
            out.push_back({.object = object.id(), .index = i, .connector = ends[i], .joint = i % 2 == 0 ? track.start : track.end});
        }
        return out;
    }
    if (const auto* piece = object.get<TrackPiece>()) {
        const auto definition = pieces ? pieces(*piece) : nullptr;
        if (!definition) return out;
        const auto connectors = piece_connectors(*definition, object.transform());
        for (std::uint32_t i = 0; i < connectors.size(); ++i) {
            NetworkConnector c{.object = object.id(), .index = i, .connector = connectors[i]};
            if (i < piece->joints.size()) c.joint = piece->joints[i];
            out.push_back(c);
        }
    } else if (const auto* alignment = object.get<TrackAlignment>()) {
        if (alignment->points.size() < 2) return out;
        const AlignmentShape shape(*alignment);
        const auto ends = alignment_connectors(shape, object.transform());
        out.push_back({.object = object.id(), .index = 0, .connector = ends[0], .joint = alignment->start});
        out.push_back({.object = object.id(), .index = 1, .connector = ends[1], .joint = alignment->end});
    } else if (const auto* formula = object.get<TrackFormula>()) {
        const auto shape = formula_shape(*formula);
        if (!shape->ok()) return out;
        const auto ends = formula_connectors(*shape, object.transform());
        out.push_back({.object = object.id(), .index = 0, .connector = ends[0], .joint = formula->start});
        out.push_back({.object = object.id(), .index = 1, .connector = ends[1], .joint = formula->end});
    }
    return out;
}

std::vector<NetworkConnector> track_connectors(const scene::Scene& scene, const PieceSource& pieces) {
    std::vector<NetworkConnector> out;
    for (const auto* object : scene.ordered()) {
        auto mine = object_connectors(*object, pieces);
        out.insert(out.end(), mine.begin(), mine.end());
    }
    return out;
}

TrackJoint* joint_of(scene::Object& object, const std::uint32_t index) {
    if (auto* bundle = object.get<TrackBundle>(); bundle && (object.get<TrackAlignment>() || object.get<TrackFormula>())) {
        if (index / 2 >= bundle->tracks.size()) return nullptr;
        auto& track = bundle->tracks[index / 2];
        return index % 2 == 0 ? &track.start : &track.end;
    }
    if (auto* piece = object.get<TrackPiece>()) {
        if (index >= 64) return nullptr;
        if (piece->joints.size() <= index) piece->joints.resize(index + 1);
        return &piece->joints[index];
    }
    if (auto* alignment = object.get<TrackAlignment>()) {
        if (index == 0) return &alignment->start;
        if (index == 1) return &alignment->end;
    }
    if (auto* formula = object.get<TrackFormula>()) {
        if (index == 0) return &formula->start;
        if (index == 1) return &formula->end;
    }
    return nullptr;
}

const TrackJoint* joint_of(const scene::Object& object, const std::uint32_t index) {
    if (const auto* bundle = object.get<TrackBundle>(); bundle && (object.get<TrackAlignment>() || object.get<TrackFormula>())) {
        if (index / 2 >= bundle->tracks.size()) return nullptr;
        const auto& track = bundle->tracks[index / 2];
        return index % 2 == 0 ? &track.start : &track.end;
    }
    if (const auto* piece = object.get<TrackPiece>()) return index < piece->joints.size() ? &piece->joints[index] : nullptr;
    if (const auto* alignment = object.get<TrackAlignment>()) {
        if (index == 0) return &alignment->start;
        if (index == 1) return &alignment->end;
    }
    if (const auto* formula = object.get<TrackFormula>()) {
        if (index == 0) return &formula->start;
        if (index == 1) return &formula->end;
    }
    return nullptr;
}

bool join(scene::Object& a, const std::uint32_t a_index, scene::Object& b, const std::uint32_t b_index) {
    auto* ja = joint_of(a, a_index);
    auto* jb = joint_of(b, b_index);
    if (!ja || !jb) return false;
    *ja = {.object = {b.id()}, .connector = b_index};
    *jb = {.object = {a.id()}, .connector = a_index};
    return true;
}

void unjoin(scene::Scene& scene, scene::Object& object, const std::uint32_t index) {
    auto* joint = joint_of(object, index);
    if (!joint || !joint->joined()) return;
    if (auto* other = scene.find(joint->object.id))
        if (auto* back = joint_of(*other, joint->connector); back && back->object.id == object.id() && back->connector == index) *back = {};
    *joint = {};
}

JointFit joint_fit(const Connector& a, const Connector& b) {
    JointFit fit;
    fit.gap = glm::length(a.position - b.position);
    // Facing: one's heading out the other's half a turn round.
    fit.kink = std::abs(wrap_angle(a.heading - b.heading - std::numbers::pi));
    // Going out of the one is coming into the other: its grade the other's
    // going out, negated.
    fit.grade = std::abs(a.grade + b.grade);
    // Going out of one is coming into the other: their curvatures out
    // opposite when it runs on smoothly.
    fit.curvature = std::abs(a.curvature + b.curvature);
    fit.cant = std::abs(a.cant - b.cant);
    return fit;
}

bool fits(const JointFit& fit) {
    constexpr double degrees = std::numbers::pi / 180.0;
    return fit.gap <= 0.001 && fit.kink <= 0.01 * degrees;
}

} // namespace openrts::track

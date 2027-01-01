// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// What a model with bones needs beside its triangles: its rig kept in a
// file, its vertices as the bones hold them.

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

#include <openrts/anim/pose.hpp>
#include <openrts/assets/model.hpp>

#include "rig_io.hpp"

namespace openrts::assets {

namespace {

[[nodiscard]] std::vector<anim::Matrix34> bones_at_rest(const anim::Rig& rig) {
    anim::Pose pose;
    anim::rest_pose(rig, pose);
    std::vector<anim::Matrix34> joints(rig.joints.size()), bones(rig.bones.size());
    anim::place_joints(rig, pose, joints);
    anim::skin_matrices(rig, joints, bones);
    return bones;
}

[[nodiscard]] anim::Matrix34 held(const Influence& by, const std::span<const anim::Matrix34> bones) noexcept {
    anim::Matrix34 out;
    for (auto& row : out.rows) row = glm::vec4(0.0f);
    for (std::size_t k = 0; k < 4; ++k) {
        if (by.shares[k] == 0 || by.bones[k] >= bones.size()) continue;
        const float share = static_cast<float>(by.shares[k]) / 255.0f;
        for (std::size_t r = 0; r < 3; ++r) out.rows[r] += bones[by.bones[k]].rows[r] * share;
    }
    return out;
}

// A normal turns by the cofactors: the cross products of the rows.
[[nodiscard]] glm::vec3 turned(const anim::Matrix34& m, const glm::vec3& n) noexcept {
    const glm::vec3 a(m.rows[0]), b(m.rows[1]), c(m.rows[2]);
    const glm::vec3 out(glm::dot(glm::cross(b, c), n), glm::dot(glm::cross(c, a), n), glm::dot(glm::cross(a, b), n));
    const float length = glm::length(out);
    return length > 0.0f ? out / length : n;
}

} // namespace

bool held_by_bones(const Model& model, const Draw& draw) noexcept {
    if (model.influences.empty() || draw.index_count == 0 || draw.first_index >= model.indices.size()) return false;
    const auto vertex = model.indices[draw.first_index];
    return vertex < model.influences.size() && model.influences[vertex].tied();
}

Model without_bones(Model model) {
    if (!model.rig) return model;
    const auto bones = bones_at_rest(*model.rig);
    for (std::size_t v = 0; v < model.vertices.size() && v < model.influences.size(); ++v) {
        if (!model.influences[v].tied()) continue;
        const auto by = held(model.influences[v], bones);
        auto& vertex = model.vertices[v];
        const auto at = by.point({vertex.position[0], vertex.position[1], vertex.position[2]});
        const auto n = turned(by, {vertex.normal[0], vertex.normal[1], vertex.normal[2]});
        for (int c = 0; c < 3; ++c) {
            vertex.position[c] = at[c];
            vertex.normal[c] = n[c];
        }
        if (v < model.tangents.size()) {
            auto& t = model.tangents[v];
            auto d = by.direction({t[0], t[1], t[2]});
            if (const float length = glm::length(d); length > 0.0f)
                for (int c = 0; c < 3; ++c) t[static_cast<std::size_t>(c)] = d[c] / length;
        }
    }
    model.rig = nullptr;
    model.influences.clear();
    return model;
}

Reach reach_of(const Model& model) {
    Reach out{model.bounds_low, model.bounds_high};
    if (!model.rig || model.influences.empty()) return out;
    const auto& rig = *model.rig;
    // Each bone's own vertices in a box where it took hold of them.
    struct Box {
        glm::vec3 low{1e30f}, high{-1e30f};
    };
    std::vector<Box> boxes(rig.bones.size());
    for (std::size_t v = 0; v < model.vertices.size() && v < model.influences.size(); ++v) {
        const auto& by = model.influences[v];
        const auto& p = model.vertices[v].position;
        const glm::vec3 at(p[0], p[1], p[2]);
        for (std::size_t k = 0; k < 4; ++k)
            if (by.shares[k] && by.bones[k] < boxes.size()) {
                boxes[by.bones[k]].low = glm::min(boxes[by.bones[k]].low, at);
                boxes[by.bones[k]].high = glm::max(boxes[by.bones[k]].high, at);
            }
    }
    anim::Pose pose;
    std::vector<anim::Matrix34> joints(rig.joints.size()), bones(rig.bones.size());
    for (const auto& clip : rig.clips) {
        const int steps = std::clamp(static_cast<int>(clip->duration * 8.0f), 1, 64);
        for (int step = 0; step <= steps; ++step) {
            anim::rest_pose(rig, pose);
            clip->sample(clip->duration * static_cast<float>(step) / static_cast<float>(steps), pose);
            anim::place_joints(rig, pose, joints);
            anim::skin_matrices(rig, joints, bones);
            for (std::size_t b = 0; b < boxes.size(); ++b) {
                if (boxes[b].low.x > boxes[b].high.x) continue;
                for (int corner = 0; corner < 8; ++corner) {
                    const auto at = bones[b].point({corner & 1 ? boxes[b].high.x : boxes[b].low.x, corner & 2 ? boxes[b].high.y : boxes[b].low.y, corner & 4 ? boxes[b].high.z : boxes[b].low.z});
                    for (int c = 0; c < 3; ++c) {
                        if (!std::isfinite(at[c])) continue;
                        out.low[static_cast<std::size_t>(c)] = (std::min)(out.low[static_cast<std::size_t>(c)], at[c]);
                        out.high[static_cast<std::size_t>(c)] = (std::max)(out.high[static_cast<std::size_t>(c)], at[c]);
                    }
                }
            }
        }
    }
    return out;
}

namespace detail {

namespace {

void put_track(Writer& w, const anim::Clip::Track& t) {
    w.put(t.first);
    w.put(t.times);
    w.put(static_cast<std::uint32_t>(t.count));
    w.put(static_cast<std::uint32_t>(t.step ? 1u : 0u));
}

[[nodiscard]] anim::Clip::Track get_track(Reader& r, const std::size_t values, const std::size_t times) {
    anim::Clip::Track t;
    t.first = r.get<std::uint32_t>();
    t.times = r.get<std::uint32_t>();
    const auto count = r.get<std::uint32_t>();
    t.step = r.get<std::uint32_t>() != 0;
    if (count > 65535 || t.first > values || count > values - t.first || t.times > times || count > times - t.times) r.bad = true;
    t.count = r.bad ? std::uint16_t{0} : static_cast<std::uint16_t>(count);
    return t;
}

} // namespace

void put_rig(Writer& w, const anim::Rig& rig) {
    w.put(std::uint32_t{1}); // its version
    w.put(static_cast<std::uint32_t>(rig.joints.size()));
    for (const auto& joint : rig.joints) {
        w.text(joint.name);
        w.put(joint.parent);
        w.put(joint.rest.move);
        w.put(std::array<float, 4>{joint.rest.turn.x, joint.rest.turn.y, joint.rest.turn.z, joint.rest.turn.w});
        w.put(joint.rest.scale);
    }
    w.put(static_cast<std::uint32_t>(rig.bones.size()));
    for (const auto& bone : rig.bones) {
        w.put(static_cast<std::uint32_t>(bone.joint));
        for (const auto& row : bone.inverse_bind.rows) w.put(row);
    }
    w.put(static_cast<std::uint32_t>(rig.clips.size()));
    for (const auto& clip : rig.clips) {
        w.text(clip->name);
        w.put(clip->duration);
        w.put(static_cast<std::uint32_t>(clip->loop ? 1u : 0u));
        w.put(clip->stride);
        w.put(static_cast<std::uint32_t>(clip->events.size()));
        for (const auto& event : clip->events) {
            w.text(event.name);
            w.put(event.time);
        }
        w.put(static_cast<std::uint32_t>(clip->curves.size()));
        for (const auto& curve : clip->curves) {
            w.text(curve.name);
            w.pods(curve.times);
            w.pods(curve.values);
        }
        w.pods(clip->times);
        w.pods(clip->turns);
        w.pods(clip->vectors);
        w.put(static_cast<std::uint32_t>(clip->tracks.size()));
        for (const auto& track : clip->tracks) {
            w.put(static_cast<std::uint32_t>(track.joint));
            put_track(w, track.turn);
            put_track(w, track.move);
            put_track(w, track.scale);
        }
    }
}

std::shared_ptr<const anim::Rig> get_rig(Reader& r) {
    auto rig = std::make_shared<anim::Rig>();
    if (r.get<std::uint32_t>() != 1) r.bad = true;
    const auto joints = r.get<std::uint32_t>();
    if (joints > anim::most_joints) r.bad = true;
    for (std::uint32_t i = 0; i < joints && !r.bad; ++i) {
        anim::Joint joint;
        joint.name = r.text();
        joint.parent = r.get<std::int32_t>();
        joint.rest.move = r.get<glm::vec3>();
        const auto q = r.get<std::array<float, 4>>();
        joint.rest.turn = glm::quat(q[3], q[0], q[1], q[2]);
        joint.rest.scale = r.get<glm::vec3>();
        if (joint.parent < -1 || joint.parent >= static_cast<std::int32_t>(i)) r.bad = true;
        rig->joints.push_back(std::move(joint));
    }
    const auto bones = r.get<std::uint32_t>();
    if (bones > anim::most_bones) r.bad = true;
    for (std::uint32_t i = 0; i < bones && !r.bad; ++i) {
        anim::Bone bone;
        const auto joint = r.get<std::uint32_t>();
        if (joint >= rig->joints.size()) r.bad = true;
        bone.joint = static_cast<std::uint16_t>(joint);
        for (auto& row : bone.inverse_bind.rows) row = r.get<glm::vec4>();
        rig->bones.push_back(bone);
    }
    const auto clips = r.get<std::uint32_t>();
    for (std::uint32_t i = 0; i < clips && !r.bad; ++i) {
        auto clip = std::make_shared<anim::Clip>();
        clip->name = r.text();
        clip->duration = r.get<float>();
        clip->loop = r.get<std::uint32_t>() != 0;
        clip->stride = r.get<float>();
        if (!(clip->duration >= 0.0f)) r.bad = true;
        const auto events = r.get<std::uint32_t>();
        for (std::uint32_t k = 0; k < events && !r.bad; ++k) {
            anim::ClipEvent event;
            event.name = r.text();
            event.time = r.get<float>();
            clip->events.push_back(std::move(event));
        }
        const auto curves = r.get<std::uint32_t>();
        for (std::uint32_t k = 0; k < curves && !r.bad; ++k) {
            anim::ClipCurve curve;
            curve.name = r.text();
            r.pods(curve.times);
            r.pods(curve.values);
            clip->curves.push_back(std::move(curve));
        }
        r.pods(clip->times);
        r.pods(clip->turns);
        r.pods(clip->vectors);
        const auto tracks = r.get<std::uint32_t>();
        for (std::uint32_t k = 0; k < tracks && !r.bad; ++k) {
            anim::Clip::JointTracks track;
            const auto joint = r.get<std::uint32_t>();
            if (joint >= rig->joints.size()) r.bad = true;
            track.joint = static_cast<std::uint16_t>(joint);
            track.turn = get_track(r, clip->turns.size(), clip->times.size());
            track.move = get_track(r, clip->vectors.size(), clip->times.size());
            track.scale = get_track(r, clip->vectors.size(), clip->times.size());
            clip->tracks.push_back(track);
        }
        rig->clips.push_back(std::move(clip));
    }
    return r.bad ? nullptr : rig;
}

} // namespace detail

} // namespace openrts::assets

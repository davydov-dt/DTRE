// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/anim/clip.hpp>

#include <algorithm>
#include <cmath>

#include "four.hpp"

namespace openrts::anim {

namespace {

[[nodiscard]] std::array<std::int16_t, 4> packed(const glm::quat& q) noexcept {
    const auto one = [](const float x) { return static_cast<std::int16_t>(std::lround(std::clamp(x, -1.0f, 1.0f) * 32767.0f)); };
    return {one(q.x), one(q.y), one(q.z), one(q.w)};
}

[[nodiscard]] glm::quat between(const glm::quat& a, const glm::quat& b, const float t) noexcept {
    const auto q = a * (1.0f - t) + b * (glm::dot(a, b) < 0.0f ? -t : t);
    const float d = glm::dot(q, q);
    return d > 1e-12f ? q * (1.0f / std::sqrt(d)) : a;
}

// The key at or before a time, and how far to the next (0..1).
struct Place {
    std::uint32_t key = 0;
    float part = 0.0f;
};
[[nodiscard]] Place place(const std::uint16_t* times, const std::uint32_t count, const float at) noexcept {
    if (count < 2 || at <= static_cast<float>(times[0])) return {};
    if (at >= static_cast<float>(times[count - 1])) return {count - 1, 0.0f};
    // The keys of a clip lie nearly evenly: from where it would be then, a
    // few steps (a search by halves missed its branches at each).
    auto low = (std::min)(static_cast<std::uint32_t>(at * (1.0f / 65535.0f) * static_cast<float>(count - 1)), count - 2);
    while (static_cast<float>(times[low]) > at) --low;
    while (static_cast<float>(times[low + 1]) <= at) ++low;
    const auto high = low + 1; // times[low] <= at < times[high]
    const auto a = static_cast<float>(times[low]), b = static_cast<float>(times[high]);
    return {low, b > a ? (at - a) / (b - a) : 0.0f};
}

} // namespace

float ClipCurve::at(const float time) const noexcept {
    if (values.empty()) return 0.0f;
    const auto n = (std::min)(times.size(), values.size());
    if (n == 0 || time <= times[0]) return values[0];
    if (time >= times[n - 1]) return values[n - 1];
    const auto next = static_cast<std::size_t>(std::upper_bound(times.begin(), times.begin() + static_cast<std::ptrdiff_t>(n), time) - times.begin());
    const float a = times[next - 1], b = times[next];
    const float part = b > a ? (time - a) / (b - a) : 0.0f;
    return values[next - 1] + (values[next] - values[next - 1]) * part;
}

const ClipCurve* Clip::curve(const std::string_view wanted) const noexcept {
    for (const auto& c : curves)
        if (c.name == wanted) return &c;
    return nullptr;
}

std::size_t Clip::bytes() const noexcept {
    return tracks.size() * sizeof(JointTracks) + times.size() * sizeof(std::uint16_t) + turns.size() * sizeof(turns[0]) + vectors.size() * sizeof(glm::vec3);
}

void Clip::sample(const float time, const std::span<Transform> pose) const noexcept {
    const float at = duration > 0.0f ? std::clamp(time / duration, 0.0f, 1.0f) * 65535.0f : 0.0f;
    const auto vector = [&](const Track& track, glm::vec3& out) {
        if (track.count == 0) return;
        if (track.count == 1) {
            out = vectors[track.first];
            return;
        }
        const auto p = place(&times[track.times], track.count, at);
        const auto& a = vectors[track.first + p.key];
        out = p.part <= 0.0f || track.step ? a : a + (vectors[track.first + p.key + 1] - a) * p.part;
    };
    for (const auto& joint : tracks) {
        if (joint.joint >= pose.size()) continue;
        auto& out = pose[joint.joint];
        if (joint.turn.count == 1) {
            detail::store(detail::turn_in(out), detail::turn_at(turns[joint.turn.first]));
        } else if (joint.turn.count > 1) {
            const auto p = place(&times[joint.turn.times], joint.turn.count, at);
            const auto a = detail::turn_at(turns[joint.turn.first + p.key]);
            detail::store(detail::turn_in(out), p.part <= 0.0f || joint.turn.step ? a : detail::between(a, detail::turn_at(turns[joint.turn.first + p.key + 1]), p.part));
        }
        vector(joint.move, out.move);
        vector(joint.scale, out.scale);
    }
}

namespace {

// The keys that are needed: a stretch between two is halved at its worst
// one until every key left out is nearer than `far(a, b, part, key)` allows
// (it says how many times too far; over 1 is too far).
template <class Far>
[[nodiscard]] std::vector<std::uint32_t> needed(const std::vector<float>& times, const bool step, const Far& far) {
    const auto n = static_cast<std::uint32_t>(times.size());
    std::vector<bool> kept(n, false);
    kept[0] = kept[n - 1] = true;
    if (step) {
        // Held: the keys that change something.
        std::uint32_t last = 0;
        for (std::uint32_t i = 1; i < n; ++i)
            if (far(last, last, 0.0f, i) > 1.0f) {
                kept[i] = true;
                last = i;
            }
    } else {
        std::vector<std::pair<std::uint32_t, std::uint32_t>> stretches{{0u, n - 1}};
        while (!stretches.empty()) {
            const auto [a, b] = stretches.back();
            stretches.pop_back();
            float worst = 1.0f;
            std::uint32_t at = 0;
            for (std::uint32_t i = a + 1; i < b; ++i) {
                const float part = times[b] > times[a] ? (times[i] - times[a]) / (times[b] - times[a]) : 0.0f;
                if (const float off = far(a, b, part, i); off > worst) {
                    worst = off;
                    at = i;
                }
            }
            if (at == 0) continue;
            kept[at] = true;
            stretches.emplace_back(a, at);
            stretches.emplace_back(at, b);
        }
    }
    std::vector<std::uint32_t> out;
    for (std::uint32_t i = 0; i < n; ++i)
        if (kept[i]) out.push_back(i);
    // Two keys that say the same: one.
    if (out.size() == 2 && far(out[0], out[0], 0.0f, out[1]) <= 1.0f) out.pop_back();
    return out;
}

} // namespace

Clip make_clip(RawClip raw, const std::vector<Joint>& joints, const ClipTolerance& tolerance) {
    Clip out;
    out.name = std::move(raw.name);
    out.loop = raw.loop;
    out.stride = raw.stride;
    out.events = std::move(raw.events);
    out.curves = std::move(raw.curves);
    out.duration = raw.duration;
    if (!(out.duration > 0.0f)) {
        for (const auto& track : raw.tracks)
            for (const auto* times : {&track.turn_times, &track.move_times, &track.scale_times})
                if (!times->empty()) out.duration = (std::max)(out.duration, times->back());
    }
    std::stable_sort(out.events.begin(), out.events.end(), [](const ClipEvent& a, const ClipEvent& b) { return a.time < b.time; });
    std::stable_sort(raw.tracks.begin(), raw.tracks.end(), [](const RawTrack& a, const RawTrack& b) { return a.joint < b.joint; });

    const auto keep_times = [&](const std::vector<float>& times, const std::vector<std::uint32_t>& keys, Clip::Track& track, const bool step) {
        track.times = static_cast<std::uint32_t>(out.times.size());
        track.count = static_cast<std::uint16_t>((std::min<std::size_t>)(keys.size(), 65535));
        track.step = step;
        for (std::size_t i = 0; i < track.count; ++i)
        {
            // A held one's from its time on, not a hair later.
            const float at = (out.duration > 0.0f ? std::clamp(times[keys[i]] / out.duration, 0.0f, 1.0f) : 0.0f) * 65535.0f;
            out.times.push_back(static_cast<std::uint16_t>(step ? std::floor(at) : std::round(at)));
        }
    };
    const auto vectors = [&](const std::vector<float>& times, const std::vector<glm::vec3>& values, const bool step, const float allowed, const glm::vec3& rest, Clip::Track& track) {
        if (values.empty() || times.size() != values.size()) return;
        const auto keys = needed(times, step, [&](const std::uint32_t a, const std::uint32_t b, const float part, const std::uint32_t i) {
            return glm::length(values[a] + (values[b] - values[a]) * part - values[i]) / allowed;
        });
        if (keys.size() == 1 && glm::length(values[keys[0]] - rest) < allowed * 0.01f) return; // as at rest
        track.first = static_cast<std::uint32_t>(out.vectors.size());
        keep_times(times, keys, track, step);
        for (std::size_t i = 0; i < track.count; ++i) out.vectors.push_back(values[keys[i]]);
    };
    for (auto& track : raw.tracks) {
        if (track.joint >= joints.size()) continue;
        const auto& rest = joints[track.joint].rest;
        Clip::JointTracks made{.joint = track.joint};
        if (!track.turns.empty() && track.turn_times.size() == track.turns.size()) {
            for (auto& q : track.turns) {
                const float d = glm::dot(q, q);
                q = d > 1e-12f ? q * (1.0f / std::sqrt(d)) : glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
            }
            const float allowed = tolerance.metres / (std::max)(tolerance.reach, 1e-3f); // rad
            const auto apart = [](const glm::quat& a, const glm::quat& b) {
                // 2 sin(half the angle) of what is between them.
                const auto d = glm::conjugate(a) * b;
                return 2.0f * std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
            };
            const auto keys = needed(track.turn_times, track.turn_step, [&](const std::uint32_t a, const std::uint32_t b, const float part, const std::uint32_t i) {
                return apart(between(track.turns[a], track.turns[b], part), track.turns[i]) / allowed;
            });
            if (!(keys.size() == 1 && apart(track.turns[keys[0]], rest.turn) < allowed * 0.1f)) {
                made.turn.first = static_cast<std::uint32_t>(out.turns.size());
                keep_times(track.turn_times, keys, made.turn, track.turn_step);
                for (std::size_t i = 0; i < made.turn.count; ++i) out.turns.push_back(packed(track.turns[keys[i]]));
            }
        }
        vectors(track.move_times, track.moves, track.move_step, tolerance.metres, rest.move, made.move);
        vectors(track.scale_times, track.scales, track.scale_step, tolerance.scale, rest.scale, made.scale);
        if (made.turn.count || made.move.count || made.scale.count) out.tracks.push_back(made);
    }
    return out;
}

Clip without_travel(const Clip& clip, const Rig& rig, const std::uint16_t joint) {
    Clip out = clip;
    const auto it = std::find_if(out.tracks.begin(), out.tracks.end(), [&](const Clip::JointTracks& t) { return t.joint == joint; });
    if (it == out.tracks.end() || it->move.count < 2) return out;
    // Over the ground in the model's space; the joint moves in its parent's.
    std::vector<Transform> pose(rig.joints.size());
    std::vector<Matrix34> places(rig.joints.size());
    const auto place_at = [&](const float time) {
        for (std::size_t i = 0; i < pose.size(); ++i) pose[i] = rig.joints[i].rest;
        clip.sample(time, pose);
        for (std::size_t i = 0; i < pose.size(); ++i) {
            const auto parent = rig.joints[i].parent;
            places[i] = parent < 0 ? matrix34(pose[i]) : places[static_cast<std::size_t>(parent)] * matrix34(pose[i]);
        }
        return glm::vec3(places[joint].rows[0].w, places[joint].rows[1].w, places[joint].rows[2].w);
    };
    const auto first = place_at(0.0f);
    auto gone = place_at(clip.duration) - first;
    gone.y = 0.0f;
    const auto parent = rig.joints[joint].parent;
    const auto in_parent = parent < 0 ? gone : inverse(places[static_cast<std::size_t>(parent)]).direction(gone);
    const auto& track = it->move;
    for (std::uint32_t i = 0; i < track.count; ++i) out.vectors[track.first + i] -= in_parent * (static_cast<float>(out.times[track.times + i]) / 65535.0f);
    out.stride = glm::length(gone);
    return out;
}

} // namespace openrts::anim

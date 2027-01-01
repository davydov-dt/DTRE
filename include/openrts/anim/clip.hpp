// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A clip: how a skeleton's joints move over a time, with curves of numbers
// and events on it. Made from keys (RawClip) with those that say nothing
// left out; the turns are kept in 16 bits a number.

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/anim/skeleton.hpp>

namespace openrts::anim {

struct ClipEvent {
    std::string name;
    float time = 0.0f; // s
};

struct ClipCurve {
    std::string name;
    std::vector<float> times; // s, growing
    std::vector<float> values;
    [[nodiscard]] float at(float time) const noexcept;
};

struct Clip {
    std::string name;
    float duration = 0.0f; // s
    bool loop = true;      // its end is its beginning
    // Metres the feet go over in one turn of a gait played on the spot; 0:
    // it is no gait. The graph plays it at the speed over the ground.
    float stride = 0.0f;
    std::vector<ClipEvent> events; // by time
    std::vector<ClipCurve> curves;

    // The keys of a joint: `count` of them from `first` in its array, their
    // times (0..65535 is the whole clip) from `times`; no keys: as at rest.
    struct Track {
        std::uint32_t first = 0, times = 0;
        std::uint16_t count = 0;
        bool step = false; // held until the next key, not led to it
    };
    struct JointTracks {
        std::uint16_t joint = 0;
        Track turn, move, scale;
    };
    std::vector<JointTracks> tracks; // by joint
    std::vector<std::uint16_t> times;
    std::vector<std::array<std::int16_t, 4>> turns; // x y z w, 32767 is 1
    std::vector<glm::vec3> vectors;                 // of the moves and the scales

    // The joints it moves set in `pose` (as many as the skeleton has), the
    // others left. Time past the end is held there.
    void sample(float time, std::span<Transform> pose) const noexcept;
    [[nodiscard]] const ClipCurve* curve(std::string_view name) const noexcept;
    [[nodiscard]] std::size_t bytes() const noexcept; // of its keys
};

// Keys as a file has them; the times grow. An empty track: as at rest.
struct RawTrack {
    std::uint16_t joint = 0;
    std::vector<float> turn_times;
    std::vector<glm::quat> turns;
    std::vector<float> move_times;
    std::vector<glm::vec3> moves;
    std::vector<float> scale_times;
    std::vector<glm::vec3> scales;
    bool turn_step = false, move_step = false, scale_step = false;
};

struct RawClip {
    std::string name;
    float duration = 0.0f; // 0: to the last key
    bool loop = true;
    float stride = 0.0f;
    std::vector<ClipEvent> events;
    std::vector<ClipCurve> curves;
    std::vector<RawTrack> tracks;
};

// How far a joint may be from its keys: a turn's error is counted at an arm
// of `reach` metres.
struct ClipTolerance {
    float metres = 0.0004f;
    float reach = 0.6f;
    float scale = 0.0005f;
};

[[nodiscard]] Clip make_clip(RawClip raw, const std::vector<Joint>& joints, const ClipTolerance& tolerance = {});

// The clip on the spot: what its `joint` goes over the ground between its
// two ends taken away evenly, and kept as the stride.
[[nodiscard]] Clip without_travel(const Clip& clip, const Rig& rig, std::uint16_t joint);

} // namespace openrts::anim

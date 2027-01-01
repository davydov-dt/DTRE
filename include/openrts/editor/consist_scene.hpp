// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The consist editor's train as its pictures place it (docs/consist-editor.md,
// "The 3D view"): every car on a straight track by its file's length, the
// head's front end at 0 and the rest behind it, a turned car turned; and
// the side picture's window on that train (what a pixel of it is, the zoom,
// where a dragged car lands). No ImGui and no GPU here: the window, the
// viewer's studio (viewer/src/consist_studio.hpp) and the tests share it.

#include <openrts/editor/consist.hpp>
#include <openrts/formats/consist_document.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace openrts::editor {

// A car whose file is not read is drawn this long, m.
inline constexpr float consist_unread_length = 14.0f;
// No car is placed longer than this, m (a wrong number in its file: real
// ones are several times shorter).
inline constexpr float consist_longest_car = 200.0f;

// An object the consist fastens to a car (its FreightAnim with a shape).
struct ConsistSceneFreight {
    std::string shape;               // relative to the car's folder
    std::array<float, 3> position{}; // in the car
};

struct ConsistSceneCar {
    std::size_t index{}; // in the consist, from 0
    bool engine = false;
    std::string folder, name; // TRAINS/TRAINSET/<folder>/<name>.eng or .wag
    bool flipped = false;
    bool read = false;  // its file read: the length is its own
    bool model = false; // its shape's file is there
    float length{};     // m
    // Metres behind the head's front end: where its end towards the head
    // and its end towards the tail are.
    float front{}, rear{};
    // What the consist fastens to it, and whether it takes the car file's
    // own FreightAnim off (FreightAnimRemove; `removes`: that shape's file
    // name, empty any).
    std::vector<ConsistSceneFreight> freight;
    bool remove_own = false;
    std::string removes;
    [[nodiscard]] float centre() const noexcept { return 0.5f * (front + rear); }
};

struct ConsistScene {
    std::vector<ConsistSceneCar> cars; // front to back
    float length{};                    // m, the whole train's
    std::uint64_t revision{};          // ConsistModel::revision() it was made at
    // What it was made of (consist_scene_key): another key, another train
    // to draw.
    std::uint64_t key{};
    // The car standing at `metres` behind the head's front end; none past
    // either end of the train.
    [[nodiscard]] std::optional<std::size_t> car_at(float metres) const;
    // Where a car let go at `metres` goes: before this car (cars.size():
    // behind the last), the joint nearest to it.
    [[nodiscard]] std::size_t joint_at(float metres) const;
    // The joint before car `joint` (cars.size(): the train's end), metres.
    [[nodiscard]] float joint_place(std::size_t joint) const;
};
// `infos`: what the cars' files say, by index (ConsistModel::infos()).
[[nodiscard]] ConsistScene consist_scene(const formats::ConsistDocument& document, const std::vector<ConsistCarInfo>& infos,
                                         std::uint64_t revision = 0);
// The key of the scene these make, with none made: the model's revision
// and, of every car, what its file says that a scene holds (whether it is
// read, whether its model is there, its length). A car's file changed, or
// put where there was none, gives another key at the same revision; files
// published anew with nothing of that changed give the same.
[[nodiscard]] std::uint64_t consist_scene_key(const std::vector<ConsistCarInfo>& infos, std::uint64_t revision);

// The side picture's window on the train: `scale` pixels a metre, `start`
// the metres behind the head's front end at its left edge (the head is on
// the left; negative: room before the head).
struct ConsistStrip {
    float width = 0.0f; // px
    float scale = 8.0f; // px a metre
    float start = 0.0f; // m
    // The closest zoom, px a metre (a car as tall as the picture has room for).
    float most = 64.0f;
    [[nodiscard]] float x_of(const float metres) const noexcept { return (metres - start) * scale; }
    [[nodiscard]] float metres_at(const float x) const noexcept { return start + x / (scale > 0.0f ? scale : 1.0f); }
};
// Room left before the head and behind the tail, m.
inline constexpr float consist_strip_margin = 6.0f;
// The furthest zoom, px a metre: a 1.5 km train in a narrow window.
inline constexpr float consist_strip_least = 0.4f;
// The side picture's eye looks this much down at the train, radians (the
// floor before the track and the shadow on it show), and the track's
// centre line lies this share of the picture's height above its bottom.
// A point `up` metres above the rails' foot there is up * cos(pitch)
// metres higher in the picture.
inline constexpr float consist_side_pitch = 0.16f;
inline constexpr float consist_side_ground = 0.17f;
// The scale at which the whole train (and the room at its ends) is `width`
// wide, within the zoom's range (`most`: the closest).
[[nodiscard]] float consist_strip_fit(const ConsistScene& scene, float width, float most = 64.0f);
// The window kept on the train: nothing but the room at its ends shown
// outside it; a train shorter than the window stands in its middle.
[[nodiscard]] ConsistStrip consist_strip_kept(const ConsistScene& scene, ConsistStrip strip);
// Zoomed `factor` times about pixel `x` (what is under it stays there),
// within the zoom's range and no further out than the whole train.
[[nodiscard]] ConsistStrip consist_strip_zoomed(const ConsistScene& scene, ConsistStrip strip, float factor, float x);
// Moved so that car `index` is in the window (with a little room).
[[nodiscard]] ConsistStrip consist_strip_showing(const ConsistScene& scene, ConsistStrip strip, std::size_t index);

} // namespace openrts::editor

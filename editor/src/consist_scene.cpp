// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/editor/consist_scene.hpp>

#include <openrts/formats/rolling_stock.hpp>

#include <algorithm>
#include <bit>
#include <cmath>

namespace openrts::editor {

namespace {

[[nodiscard]] std::string file_name(const std::string& path) {
    const auto slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

// What a car's file says that its place in the scene is made of.
struct Said {
    bool read = false, model = false;
    float length = consist_unread_length;
};
[[nodiscard]] Said said(const ConsistCarInfo* info) {
    Said out;
    out.read = info && info->read() && info->length > 0.0f;
    out.model = info && info->read() && info->shape_there;
    if (out.read) out.length = (std::min)(info->length, consist_longest_car);
    return out;
}

[[nodiscard]] std::uint64_t mixed(const std::uint64_t key, const std::uint64_t value) {
    return (key ^ value) * 0x100000001B3ull + 0x9E3779B97F4A7C15ull;
}

} // namespace

std::optional<std::size_t> ConsistScene::car_at(const float metres) const {
    if (cars.empty() || metres < 0.0f || metres >= length) return std::nullopt;
    // The first car whose tail end is past it.
    const auto it = std::upper_bound(cars.begin(), cars.end(), metres, [](const float at, const ConsistSceneCar& car) { return at < car.rear; });
    if (it == cars.end()) return cars.size() - 1;
    return static_cast<std::size_t>(it - cars.begin());
}

std::size_t ConsistScene::joint_at(const float metres) const {
    for (std::size_t i = 0; i < cars.size(); ++i)
        if (metres < cars[i].centre()) return i;
    return cars.size();
}

float ConsistScene::joint_place(const std::size_t joint) const {
    if (cars.empty()) return 0.0f;
    return joint < cars.size() ? cars[joint].front : cars.back().rear;
}

ConsistScene consist_scene(const formats::ConsistDocument& document, const std::vector<ConsistCarInfo>& infos, const std::uint64_t revision) {
    ConsistScene scene;
    scene.revision = revision;
    scene.key = consist_scene_key(infos, revision);
    if (!document.ok()) return scene;
    const auto& cars = document.cars();
    // What the consist fastens to its cars, as the game reads the file.
    const auto read = formats::parse_consist(document.bytes());
    const bool same = read.ok() && read.entries.size() == cars.size();
    scene.cars.reserve(cars.size());
    float at = 0.0f;
    for (std::size_t i = 0; i < cars.size(); ++i) {
        const auto& car = cars[i];
        const auto* info = i < infos.size() ? &infos[i] : nullptr;
        ConsistSceneCar placed;
        placed.index = i;
        placed.engine = car.engine;
        placed.folder = car.folder;
        placed.name = car.name;
        placed.flipped = car.flipped;
        const auto file = said(info);
        placed.read = file.read;
        placed.model = file.model;
        placed.length = file.length;
        placed.front = at;
        at += placed.length;
        placed.rear = at;
        if (same) {
            for (const auto& freight : read.entries[i].freight) {
                if (freight.remove) {
                    placed.remove_own = true;
                    placed.removes = file_name(freight.shape);
                } else if (!freight.shape.empty()) {
                    placed.freight.push_back({.shape = freight.shape, .position = freight.position});
                }
            }
        }
        scene.cars.push_back(std::move(placed));
    }
    scene.length = at;
    return scene;
}

std::uint64_t consist_scene_key(const std::vector<ConsistCarInfo>& infos, const std::uint64_t revision) {
    std::uint64_t key = mixed(0xCBF29CE484222325ull, revision);
    key = mixed(key, infos.size());
    for (const auto& info : infos) {
        const auto file = said(&info);
        key = mixed(key, (file.read ? 1u : 0u) | (file.model ? 2u : 0u));
        key = mixed(key, std::bit_cast<std::uint32_t>(file.length));
    }
    return key;
}

float consist_strip_fit(const ConsistScene& scene, const float width, const float most) {
    const float metres = scene.length + 2.0f * consist_strip_margin;
    return std::clamp(width / metres, consist_strip_least, (std::max)(most, consist_strip_least));
}

ConsistStrip consist_strip_kept(const ConsistScene& scene, ConsistStrip strip) {
    strip.scale = std::clamp(strip.scale, consist_strip_least, (std::max)(strip.most, consist_strip_least));
    const float shown = strip.width / strip.scale;
    const float first = -consist_strip_margin, last = scene.length + consist_strip_margin;
    if (shown >= last - first) {
        // The whole train fits: it stands in the middle.
        strip.start = 0.5f * (first + last) - 0.5f * shown;
    } else {
        strip.start = std::clamp(strip.start, first, last - shown);
    }
    return strip;
}

ConsistStrip consist_strip_zoomed(const ConsistScene& scene, ConsistStrip strip, const float factor, const float x) {
    const float under = strip.metres_at(x);
    const float least = consist_strip_fit(scene, strip.width, strip.most);
    strip.scale = std::clamp(strip.scale * factor, least, (std::max)(strip.most, least));
    strip.start = under - x / strip.scale;
    return consist_strip_kept(scene, strip);
}

ConsistStrip consist_strip_showing(const ConsistScene& scene, ConsistStrip strip, const std::size_t index) {
    if (index >= scene.cars.size() || strip.scale <= 0.0f) return consist_strip_kept(scene, strip);
    const auto& car = scene.cars[index];
    const float shown = strip.width / strip.scale;
    const float room = (std::min)(2.0f, (std::max)(0.0f, 0.5f * (shown - car.length)));
    if (car.front - room < strip.start) strip.start = car.front - room;
    else if (car.rear + room > strip.start + shown) strip.start = car.rear + room - shown;
    return consist_strip_kept(scene, strip);
}

} // namespace openrts::editor

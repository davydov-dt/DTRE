// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/simulation/car_components.hpp>

#include <algorithm>

namespace openrts::simulation {

void CarDoors::step(const std::size_t k, const bool target, const float elapsed) {
    if (k >= doors.size()) return;
    auto& door = doors[k];
    const float goal = target ? 1.0f : 0.0f;
    const float step = elapsed / door.time;
    door.open = goal > door.open ? (std::min)(goal, door.open + step) : (std::max)(goal, door.open - step);
}

std::uint8_t CarDoors::open_groups() const noexcept {
    std::uint8_t out = 0;
    for (const auto& door : doors)
        if (door.group >= 1 && door.group <= 8 && door.open >= 0.5f) out |= static_cast<std::uint8_t>(1u << (door.group - 1));
    return out;
}

bool CarDoors::group_sent_open(const std::uint32_t group) const noexcept {
    return group >= 1 && group <= 8 && ((groups_open >> (group - 1)) & 1u) != 0;
}

bool CarDoors::has_group(const std::uint32_t group) const noexcept {
    return std::find(groups.begin(), groups.end(), group) != groups.end();
}

const CarDoor* CarDoors::at_index(const std::size_t index) const noexcept {
    for (const auto& door : doors)
        if (door.index == index) return &door;
    return nullptr;
}

CarDoor* CarDoors::at_index(const std::size_t index) noexcept {
    for (auto& door : doors)
        if (door.index == index) return &door;
    return nullptr;
}

void CarLights::set_sent(const std::size_t k, const bool on) {
    if (k >= sent.size()) sent.resize(k + 1, 0);
    sent[k] = on ? 1 : 0;
}

std::size_t CarLights::shining() const noexcept {
    std::size_t n = 0;
    for (const auto& runner : runners) n += runner.level > 0.0f ? 1 : 0;
    return n;
}

void CarPantographs::step(const float elapsed, const float raise_time) {
    const float step = elapsed / (std::max)(raise_time, 0.1f);
    for (std::size_t n = 0; n < rise.size(); ++n) {
        const float target = (wanted >> n) & 1u ? 1.0f : 0.0f;
        float& r = rise[n];
        r = r < target ? (std::min)(r + step, target) : (std::max)(r - step, target);
    }
}

} // namespace openrts::simulation

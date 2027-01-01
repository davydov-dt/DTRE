// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/simulation/joint_items.hpp>

#include <cstdint>
#include <optional>

namespace openrts::simulation {

bool apply_joint_item(Train& train, const std::size_t car, const bool front, const int item) {
    const auto n = train.cars().size();
    if (car >= n) return false;
    // The joint: the car ahead of it (its rear end) and the one behind (its front end).
    std::optional<std::size_t> ahead, behind;
    if (front) {
        behind = car;
        if (car > 0) ahead = car - 1;
    } else {
        ahead = car;
        if (car + 1 < n) behind = car + 1;
    }
    const bool both = ahead && behind;
    using Flags = Train::CarFlags;
    const auto ends = [&](const Flags which, const std::uint8_t rear_bit, const std::uint8_t front_bit, const bool on) {
        if (ahead) train.set_car_flags(*ahead, which, rear_bit, on);
        if (behind) train.set_car_flags(*behind, which, front_bit, on);
    };
    using namespace joint_item;
    switch (item) {
    case pipe_off:
    case pipe_on:
        if (!both) return false;
        ends(Flags::pipe_ends, pipe_hose_rear, pipe_hose_front, item == pipe_off);
        return true;
    case charging_off:
    case charging_on:
        if (!both) return false;
        ends(Flags::pipe_ends, charging_hose_rear, charging_hose_front, item == charging_off);
        return true;
    case ep_off:
    case ep_on:
        if (!both) return false;
        ends(Flags::pipe_ends, ep_cable_rear, ep_cable_front, item == ep_off);
        return true;
    case cocks_shut:
    case cocks_open:
        ends(Flags::pipe_ends, pipe_cock_rear, pipe_cock_front, item == cocks_shut);
        return true;
    case sme_on:
    case sme_off:
        if (!both) return false;
        ends(Flags::cables, cable_sme_rear, cable_sme_front, item == sme_on);
        return true;
    case hv_on:
    case hv_off:
        if (!both) return false;
        ends(Flags::cables, cable_hv_rear, cable_hv_front, item == hv_on);
        return true;
    case lock_shut:
    case lock_open:
        ends(Flags::coupler_open, coupler_open_rear, coupler_open_front, item == lock_open);
        return true;
    default: return false;
    }
}

} // namespace openrts::simulation

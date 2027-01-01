// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>

// The code in the rails (АЛСН) under a train's ends, where openRTS's signalling codes the track by sections
// (signalling/coding.hpp, docs/native-signalling-implementation.md, "Codes in the rails"). It says what is in the rails
// and changes at a joint; how long a cab takes to show it, the white and the red after КЖ are the cab's own.
namespace openrts::simulation {

enum class TrackCode : std::uint8_t { none, red_yellow, yellow, green };

struct RailCode {
    bool given = false; // false: openRTS's signalling does not say; the cab reads the signals ahead
    TrackCode code = TrackCode::none;
    // Where the block ends at a border without a mast: how far it is, m; -1: a mast stands there (the signals ahead
    // have it), or the way there is not known.
    float border = -1.0f;
    friend bool operator==(const RailCode&, const RailCode&) = default;
};
// Of the train's front end and its rear one, each facing away from the train.
struct RailCodes {
    RailCode front, rear;
    [[nodiscard]] const RailCode& from(const bool from_rear) const noexcept { return from_rear ? rear : front; }
    friend bool operator==(const RailCodes&, const RailCodes&) = default;
};

} // namespace openrts::simulation

// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/net/v2/clock.hpp>

#include <algorithm>

namespace openrts::net::v2 {

const ServerClock::Sample* ServerClock::best() const noexcept {
    const Sample* best = nullptr;
    for (const auto& s : samples_)
        if (!best || s.round_trip <= best->round_trip) best = &s; // a tie: the newer
    return best;
}

std::int64_t ServerClock::best_offset_us() const noexcept {
    const auto* b = best();
    return b ? b->offset : 0;
}

std::uint64_t ServerClock::error_us() const noexcept {
    const auto* b = best();
    return b ? b->round_trip / 2 : 0;
}

bool ServerClock::sample(const std::uint64_t sent_us, const std::uint64_t answered_us, const std::uint64_t back_us) {
    if (back_us < sent_us || back_us - sent_us > worst_round_trip) return false;
    const auto round_trip = back_us - sent_us;
    const auto middle = static_cast<std::int64_t>(sent_us + round_trip / 2);
    samples_.push_back({.at = back_us, .offset = static_cast<std::int64_t>(answered_us) - middle, .round_trip = round_trip});
    while (samples_.size() > window) samples_.pop_front();
    const auto* b = best();
    if (!ready_) {
        ready_ = true;
        offset_ = b->offset;
        eased_at_ = back_us;
        return true;
    }
    // Into what the best sample allows at once (the truth lies there)...
    const auto half = static_cast<std::int64_t>(b->round_trip / 2);
    offset_ = std::clamp(offset_, b->offset - half, b->offset + half);
    // ...and within it towards its middle, slowly.
    const auto elapsed = back_us > eased_at_ ? back_us - eased_at_ : 0;
    const auto step = static_cast<std::int64_t>(std::min<std::uint64_t>(elapsed, 3'600'000'000ull) * ease_per_s / 1'000'000);
    offset_ += std::clamp(b->offset - offset_, -step, step);
    eased_at_ = back_us;
    return true;
}

std::uint64_t SenderClock::place(const std::uint32_t sent_ms, const std::uint64_t arrived_us) {
    const auto arrived = static_cast<std::int64_t>(arrived_us);
    const auto step = static_cast<std::int32_t>(sent_ms - last_ms_);
    const bool recent = set_ && arrived_us >= heard_us_ && arrived_us - heard_us_ <= 10'000'000;
    // One sent before the last (UDP may reorder them), or the same again:
    // put among the others as they lie, the estimate left as it is.
    if (recent && step <= 0 && step > -2000) return static_cast<std::uint64_t>(sent_us_ + std::int64_t{step} * 1000 + base_);
    if (!recent || step < -2000 || step > 60000) {
        // The first, or after a pause or a jump of its clock: from here.
        set_ = true;
        sent_us_ = std::int64_t{sent_ms} * 1000;
        least_ = base_ = arrived - sent_us_;
        late_ = 0;
    } else {
        const std::int64_t gap = std::int64_t{step} * 1000;
        sent_us_ += gap;
        least_ = std::min(least_ + gap / 10'000, arrived - sent_us_);
        base_ += std::clamp(least_ - base_, -gap / 500, gap / 500);
        late_ = arrived - sent_us_ - base_;
    }
    last_ms_ = sent_ms;
    heard_us_ = arrived_us;
    return static_cast<std::uint64_t>(sent_us_ + base_);
}

} // namespace openrts::net::v2

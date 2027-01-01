// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/net/player_figures.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace openrts::net {

namespace {

constexpr double tile_size = 2048.0;

[[nodiscard]] bool one_place(const v2::PlayerBody& a, const v2::PlayerBody& b) noexcept {
    return a.train == b.train && (a.train == 0 || a.car == b.car);
}

// b as seen from a's tile.
struct Delta {
    double x{}, y{}, z{};
};
[[nodiscard]] Delta delta(const v2::PlayerBody& a, const v2::PlayerBody& b) noexcept {
    const bool ground = a.train == 0;
    return {.x = (ground ? static_cast<double>(b.tile_x - a.tile_x) * tile_size : 0.0) + static_cast<double>(b.x) - static_cast<double>(a.x),
            .y = static_cast<double>(b.y) - static_cast<double>(a.y),
            .z = (ground ? static_cast<double>(b.tile_z - a.tile_z) * tile_size : 0.0) + static_cast<double>(b.z) - static_cast<double>(a.z)};
}

} // namespace

std::optional<double> way_between(const v2::PlayerBody& a, const v2::PlayerBody& b) noexcept {
    if (!one_place(a, b)) return std::nullopt;
    const auto d = delta(a, b);
    return std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
}

void FigureTrail::told(const v2::PlayerBody& body, const double now) {
    if (body.stance == v2::PlayerBody::Stance::none) {
        words_.clear();
        return;
    }
    if (!words_.empty()) {
        const auto& last = words_.back();
        const auto way = way_between(last.body, body);
        if (now - last.time > silence || !way || *way > jump || last.body.stance != body.stance) {
            words_.clear(); // elsewhere, or up from the chair: there at once
        } else if (now - last.time > every * 1.6) {
            // It stood still since (a figure at rest is told seldom) and sets off now.
            words_.push_back({.time = now - every, .body = last.body});
        }
    }
    words_.push_back({.time = now, .body = body});
    while (words_.size() > 2 && words_[1].time < now - delay - 1.0) words_.pop_front();
}

std::optional<FigureTrail::Shown> FigureTrail::at(const double now) const {
    if (words_.empty() || now - words_.back().time > silence) return std::nullopt;
    const double when = now - delay;
    if (when <= words_.front().time) return Shown{.body = words_.front().body};
    for (std::size_t k = 1; k < words_.size(); ++k) {
        const auto& a = words_[k - 1];
        const auto& b = words_[k];
        if (b.time < when) continue;
        const double span = b.time - a.time;
        const double share = span > 1e-6 ? std::clamp((when - a.time) / span, 0.0, 1.0) : 1.0;
        const auto d = delta(a.body, b.body);
        Shown shown{.body = a.body};
        shown.body.x += static_cast<float>(d.x * share);
        shown.body.y += static_cast<float>(d.y * share);
        shown.body.z += static_cast<float>(d.z * share);
        const double turn = std::remainder(static_cast<double>(b.body.heading) - static_cast<double>(a.body.heading), 2.0 * std::numbers::pi);
        shown.body.heading = static_cast<float>(static_cast<double>(a.body.heading) + turn * share);
        shown.speed = span > 1e-6 ? std::hypot(d.x, d.z) / span : 0.0;
        return shown;
    }
    return Shown{.body = words_.back().body};
}

} // namespace openrts::net

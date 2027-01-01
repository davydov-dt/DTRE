// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The history of the interlocking on the server's route (signalling_history.hpp).

#include "signalling_history.hpp"

#include <openrts/signalling/canonical.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <chrono>

namespace openrts::server {

namespace sg = signalling;
using ui::tr;
using ui::trf;

namespace {

constexpr sg::Tick look_every = 5; // ticks between two looks at the route's signals

[[nodiscard]] double ms_since(const std::chrono::steady_clock::time_point from) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
}

} // namespace

SignallingHistory::SignallingHistory(const sg::World& world, const sg::RouteBinding& binding, const simulation::SignalSystem* const signals, const std::int64_t start_s)
    : world_(world), history_(world, start_s, {}) {
    if (!signals) return;
    masts_ = std::make_unique<RouteMasts>(world, binding, *signals);
    last_.resize(masts_->masts().size());
    told_.assign(masts_->masts().size(), 0);
}

const RouteMasts::Mast* SignallingHistory::mast(const sg::SignalId signal) const {
    if (!masts_) return nullptr;
    const auto& list = masts_->masts();
    const auto it = std::find_if(list.begin(), list.end(), [&](const RouteMasts::Mast& m) { return m.id == signal; });
    return it == list.end() ? nullptr : &*it;
}

void SignallingHistory::look() {
    const auto now = world_.state().tick;
    if (!masts_ || now < next_look_) return;
    const auto began = std::chrono::steady_clock::now();
    next_look_ = now + look_every;
    auto& list = masts_->masts();
    for (std::size_t i = 0; i < list.size(); ++i) {
        masts_->follow(list[i]);
        const auto picture = masts_->picture(list[i]);
        const auto game = masts_->game(list[i], picture, false);
        if (told_[i] && last_[i] == game) continue;
        told_[i] = 1;
        last_[i] = game;
        history_.lights(list[i].id, masts_->game(list[i], picture, true));
    }
    ++looks_;
    const double ms = ms_since(began);
    look_ms_ += ms;
    look_ms_max_ = (std::max)(look_ms_max_, ms);
}

std::string SignallingHistory::status() const {
    const auto s = history_.size();
    const auto seconds = [](const sg::Tick ticks) { return static_cast<double>(ticks) * 0.1; };
    std::string text = trf("the line's history: the last %.0f s of game time in %.2f MB (%zu whole states %.2f MB, %zu events, the route's signals changed %zu times)",
                           seconds(s.to - s.from), static_cast<double>(s.bytes) / 1048576.0, s.bases, static_cast<double>(s.base_bytes) / 1048576.0, s.inputs, s.seen);
    if (s.cut_short) text += '\n' + std::string(tr("the memory's limit took the oldest of it: it is shorter than five minutes"));
    text += '\n' + trf("a whole state is kept once a minute in %.2f ms (the longest %.2f ms); a look at the route's signals takes %.3f ms (the longest %.2f ms)", s.base_ms,
                       s.base_ms_max, looks_ ? look_ms_ / static_cast<double>(looks_) : 0.0, look_ms_max_);
    return text;
}

std::string repeat_text(const sg::HistoryRecord& record) {
    const auto began = std::chrono::steady_clock::now();
    const auto differs = sg::repeat_difference(record);
    const double ms = ms_since(began);
    const double seconds = static_cast<double>(record.end - record.base.tick()) * 0.1;
    if (differs.empty()) return trf("the line's history played again: %.0f s in %.0f ms, the same state byte for byte", seconds, ms);
    std::string text = trf("the line's history played again: %.0f s in %.0f ms, ANOTHER STATE:", seconds, ms);
    for (const auto& line : differs) text += "\n  " + line;
    return text;
}

} // namespace openrts::server

// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// How a cut rolls down a hump (include/openrts/signalling/hump_run.hpp).

#include <openrts/signalling/hump_run.hpp>

#include <algorithm>
#include <cmath>

namespace openrts::signalling {

namespace {

constexpr double raise_at = 0.5;   // of what a retarder may yet take from a cut: needing so much, it is raised
constexpr double grades = 4.0;     // of its force
constexpr double in_hand = 1.1;    // the grade is taken for so much more than is needed
constexpr double past_end = 60.0;  // m past the track's end a run is still reckoned
constexpr double slowest = 0.05;   // m/s: under it a cut stands

[[nodiscard]] double share_at(const double off, const double full, const double reach) {
    const double d = std::abs(off);
    return d >= reach ? 0.0 : d <= full || reach <= full ? 1.0 : (reach - d) / (reach - full);
}

} // namespace

double hump_grade(const double now, const double need, const double takes) {
    if (need <= 0.0) return 0.0;
    if (takes <= 0.0) return now;
    const double share = need / takes;
    if (now <= 0.0 && share < raise_at) return 0.0;
    return std::clamp(std::ceil(share * in_hand * grades) / grades, 1.0 / grades, 1.0);
}

HumpRun::HumpRun(const HumpGround::Way& way, const std::span<const HumpCars::Car> cars, const double from) : base_(std::floor(from)), end_(way.end + past_end) {
    struct Placed {
        double back = 0.0, half = 0.0, mass = 0.0; // its centre from the cut's lower end, half its wheelbase
    };
    std::vector<Placed> placed;
    for (const auto& c : cars) {
        placed.push_back({length_ + c.length / 2.0, std::max(0.5, static_cast<double>(c.wheelbase) / 2.0), c.mass});
        length_ += c.length;
        mass_ += c.mass;
        empty_ = empty_ && c.empty;
        for (std::size_t i = 0; i < drag_.size(); ++i) drag_[i] += c.drag[i];
    }
    if (placed.empty() || mass_ <= 0.0) return;
    for (auto& d : drag_) d /= mass_;
    const auto count = static_cast<std::size_t>(std::max(1.0, std::ceil(end_ - base_))) + 2;
    const auto height = [&](const double at) {
        const double x = std::clamp(at - way.begin, 0.0, static_cast<double>(way.height.size() - 1));
        const auto i = std::min(static_cast<std::size_t>(x), way.height.size() - 1), j = std::min(i + 1, way.height.size() - 1);
        return way.height[i] + (static_cast<double>(way.height[j]) - way.height[i]) * (x - static_cast<double>(i));
    };
    std::vector<double> pull(count, 0.0);
    for (std::size_t i = 0; i < count; ++i) {
        const double at = base_ + static_cast<double>(i);
        for (const auto& p : placed) {
            const double centre = at - p.back;
            const auto k = static_cast<std::size_t>(std::clamp(std::lround(centre - way.begin), 0l, static_cast<long>(way.curve.size()) - 1));
            pull[i] += p.mass / mass_ * ((height(centre - p.half) - height(centre + p.half)) / (2.0 * p.half) - way.curve[k]);
        }
    }
    const auto sums = [&](const auto& list) {
        std::vector<double> out(list.size(), 0.0);
        for (std::size_t i = 1; i < list.size(); ++i) out[i] = out[i - 1] + (static_cast<double>(list[i - 1]) + list[i]) / 2.0;
        return out;
    };
    pulled_ = sums(pull);
    for (const auto& b : way.brakes) {
        Over over{.enter = std::numeric_limits<double>::max(), .upon = 0.0, .leave = std::numeric_limits<double>::lowest()};
        for (const auto& p : b.points) {
            over.enter = std::min(over.enter, p.at - p.reach + placed.front().back);
            over.upon = std::max(over.upon, p.at + placed.front().back);
            over.leave = std::max(over.leave, p.at + p.reach + placed.back().back);
        }
        std::vector<float> list(count, 0.0f);
        for (std::size_t i = 0; i < count; ++i) {
            const double at = base_ + static_cast<double>(i);
            if (at < over.enter - 1.0 || at > over.leave + 1.0) continue;
            double force = 0.0;
            for (const auto& c : placed)
                for (const auto& p : b.points) force += p.force * share_at(at - c.back - p.at, p.full, p.reach);
            list[i] = static_cast<float>(force / mass_);
        }
        over_.push_back(over);
        taken_.push_back(sums(list));
        brakes_.push_back(std::move(list));
    }
}

double HumpRun::along(const std::vector<double>& list, const double at) const {
    if (list.empty()) return 0.0;
    const double x = std::clamp(at - base_, 0.0, static_cast<double>(list.size() - 1));
    const auto i = static_cast<std::size_t>(x), j = std::min(i + 1, list.size() - 1);
    return list[i] + (list[j] - list[i]) * (x - static_cast<double>(i));
}

double HumpRun::gives(const double from, const double to) const { return along(pulled_, to) - along(pulled_, from); }
double HumpRun::takes(const std::size_t brake, const double from, const double to) const { return along(taken_[brake], to) - along(taken_[brake], from); }
double HumpRun::braked(const std::size_t brake, const double at) const {
    const double x = at - base_;
    if (x < 0.0 || x >= static_cast<double>(brakes_[brake].size() - 1)) return 0.0;
    const auto i = static_cast<std::size_t>(x);
    return brakes_[brake][i] + (static_cast<double>(brakes_[brake][i + 1]) - brakes_[brake][i]) * (x - static_cast<double>(i));
}

double HumpRun::drag(const double speed) const {
    const double x = std::clamp(speed, 0.0, static_cast<double>(drag_.size() - 1));
    const auto i = static_cast<std::size_t>(x), j = std::min(i + 1, drag_.size() - 1);
    return drag_[i] + (drag_[j] - drag_[i]) * (x - static_cast<double>(i));
}

double HumpRun::speed_for(const double from, const double to, const double speed, bool* runs_away) const {
    if (runs_away) *runs_away = false;
    double e = speed * speed / 2.0;
    for (double at = to; at > from;) {
        const double before = std::max(from, std::ceil(at) - 1.0);
        e += drag(std::sqrt(2.0 * e)) * (at - before) - gives(before, at);
        if (e < 0.0) {
            e = 0.0;
            if (runs_away) *runs_away = true;
        }
        at = before;
    }
    return std::sqrt(2.0 * e);
}

double HumpRun::need(const Goal& goal, const double at, const double speed) const {
    const double to = std::max(at, goal.place);
    return speed * speed / 2.0 + gives(at, to) - drag((speed + goal.speed) / 2.0) * (to - at) - goal.speed * goal.speed / 2.0;
}

HumpRun::Trace HumpRun::roll(const double from, const double speed, const std::span<const Goal> goals, const std::span<const double> shares, const double wall) const {
    Trace t;
    t.from = from;
    double at = from, e = speed * speed / 2.0, time = 0.0;
    std::vector<double> grade(over_.size(), 0.0);
    const double end = std::min(end_, wall);
    while (at < end) {
        const double next = std::min(std::floor(at) + 1.0, end), step = next - at, v = std::sqrt(2.0 * e);
        double lost = drag(v);
        for (std::size_t k = 0; k < std::min(over_.size(), goals.size()); ++k) {
            const auto& g = goals[k];
            if (g.speed < 0.0 || at < over_[k].enter || at >= over_[k].leave) continue;
            const double share = k < shares.size() ? shares[k] : 1.0;
            if (at < g.place) grade[k] = hump_grade(grade[k], need(g, at, v), takes(k, at, g.place) * share);
            else grade[k] = g.rest ? 1.0 : 0.0;
            lost += grade[k] * share * braked(k, (at + next) / 2.0);
        }
        const double gained = gives(at, next) - lost * step;
        if (e + gained <= slowest * slowest / 2.0) {
            t.stop = gained < 0.0 ? at + step * std::min(1.0, e / -gained) : at;
            t.stands = true;
            return t;
        }
        e += gained;
        time += 2.0 * step / (v + std::sqrt(2.0 * e));
        if (next == std::floor(next)) t.time.push_back(static_cast<float>(time));
        at = next;
    }
    t.stop = at;
    t.speed = std::sqrt(2.0 * e);
    return t;
}

double HumpRun::Trace::at(const double place) const {
    if (place <= from) return 0.0;
    if (place > stop) return std::numeric_limits<double>::infinity();
    // The whole metre before it and the one after.
    const double first = std::floor(from) + 1.0;
    const double x = place - first;
    if (time.empty()) return 0.0;
    if (x <= 0.0) return time.front() * (place - from) / (first - from);
    const auto i = std::min(static_cast<std::size_t>(x), time.size() - 1), j = std::min(i + 1, time.size() - 1);
    return time[i] + (static_cast<double>(time[j]) - time[i]) * (x - static_cast<double>(i));
}

} // namespace openrts::signalling

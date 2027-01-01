// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// How a train runs, as a timetable counts it (include/openrts/timetables/running.hpp).
// Whole numbers throughout: the trainer's engine steps its trains with these functions.

#include <openrts/timetables/running.hpp>

#include <algorithm>
#include <cmath>

namespace openrts::timetables {

namespace {

constexpr std::int64_t v100 = 27778;          // 100 km/h, mm/s
constexpr std::int64_t gravity_mm_s2 = 9807;  // per unit of grade
constexpr std::int32_t least_brake = 50;
constexpr std::int64_t stop_margin_mm = 300;  // a train stands within that of its place

// The whole root of a number, downwards.
std::int64_t isqrt(const std::int64_t n) noexcept {
    if (n <= 0) return 0;
    auto r = static_cast<std::int64_t>(std::sqrt(static_cast<double>(n)));
    while (r * r > n) --r;
    while ((r + 1) * (r + 1) <= n) ++r;
    return r;
}

struct Usual {
    std::int32_t vmax_kmh;
    std::int32_t accel, brake;
    std::int32_t power_w_t;
    std::int32_t resist, resist100;
    std::int32_t length_m;
    std::int32_t loco_t, car_t;   // a locomotive's mass (0: a multiple unit) and a car's
    std::int32_t loco_kw, car_kw; // a locomotive's power, a motor car's share
    std::int32_t mass_t;          // where neither a mass nor cars are said
};

// The categories' usual trains. Passenger: an electric locomotive of about 4400 kW before 16 cars;
// freight: a two-section locomotive of 6400 kW before a train of 4000 t; suburban: a ten-car
// electric train; a shunting unit and anything else: a locomotive with a short cut of cars.
constexpr Usual usual[category_count] = {
    {120, 450, 600, 4400, 12, 25, 420, 135, 58, 4400, 0, 1060},
    {80, 250, 400, 1560, 10, 22, 850, 190, 72, 6400, 0, 4100},
    {120, 600, 700, 7000, 12, 28, 220, 0, 55, 0, 400, 550},
    {40, 300, 500, 2000, 15, 30, 100, 120, 70, 880, 0, 440},
    {80, 300, 500, 2000, 12, 25, 300, 135, 70, 2000, 0, 1000},
};

const Usual& usual_of(const Category category) noexcept {
    const auto i = static_cast<std::size_t>(category);
    return usual[i < category_count ? i : category_count - 1];
}

} // namespace

std::int32_t usual_length_m(const Category category, const Composition& c) noexcept {
    if (c.length_m > 0) return c.length_m;
    const auto& u = usual_of(category);
    // By its cars: 14 m a freight car, 25 m a passenger one, 22 m a car of a multiple unit, behind a locomotive of 20 m.
    if (c.cars > 0) {
        const std::int32_t car_m = category == Category::passenger ? 25 : category == Category::suburban ? 22 : 14;
        return c.cars * car_m + (u.loco_t > 0 ? 20 : 0);
    }
    return u.length_m;
}

std::int32_t usual_mass_t(const Category category, const Composition& c) noexcept {
    if (c.mass_t > 0) return c.mass_t;
    const auto& u = usual_of(category);
    if (c.cars > 0) return u.loco_t + c.cars * u.car_t;
    return u.mass_t;
}

Dynamics dynamics_of(const Category category, const Composition& c) {
    const auto& u = usual_of(category);
    Dynamics d;
    d.vmax_mm_s = mm_s_of_kmh(c.vmax_kmh > 0 ? c.vmax_kmh : u.vmax_kmh);
    d.accel_mm_s2 = u.accel;
    d.brake_mm_s2 = u.brake;
    d.resist_mm_s2 = u.resist;
    d.resist100_mm_s2 = u.resist100;
    d.power_w_t = u.power_w_t;
    if (c.mass_t > 0 || c.cars > 0 || c.power_kw > 0) {
        const std::int64_t mass = std::max(1, usual_mass_t(category, c));
        const std::int64_t power = c.power_kw > 0 ? c.power_kw : u.loco_kw > 0 ? u.loco_kw : std::max<std::int64_t>(1, c.cars > 0 ? c.cars : 10) * u.car_kw;
        d.power_w_t = static_cast<std::int32_t>(std::clamp<std::int64_t>(power * 1000 / mass, 300, 30000));
    }
    return d;
}

std::int32_t acceleration(const Dynamics& d, const std::int32_t v, const std::int32_t grade_ppm) noexcept {
    std::int64_t traction = d.accel_mm_s2;
    if (d.power_w_t > 0 && v > 0) traction = std::min<std::int64_t>(traction, static_cast<std::int64_t>(d.power_w_t) * 1000 / v);
    const std::int64_t resistance = d.resist_mm_s2 + static_cast<std::int64_t>(d.resist100_mm_s2) * v / v100 * v / v100;
    const std::int64_t grade = gravity_mm_s2 * grade_ppm / 1'000'000;
    return static_cast<std::int32_t>(std::clamp<std::int64_t>(traction - resistance - grade, -5000, 5000));
}

std::int32_t braking(const Dynamics& d, const std::int32_t grade_ppm) noexcept {
    const std::int64_t grade = gravity_mm_s2 * grade_ppm / 1'000'000;
    return static_cast<std::int32_t>(std::clamp<std::int64_t>(d.brake_mm_s2 + grade, least_brake, 5000));
}

std::int32_t planned_braking(const Dynamics& d, const std::int32_t grade_ppm) noexcept {
    const std::int32_t whole = braking(d, grade_ppm) * 4 / 5 / ticks_per_second * ticks_per_second;
    return std::max(whole, ticks_per_second);
}

std::int32_t speed_for(const std::int64_t distance_mm, const std::int32_t to, const std::int32_t brake) noexcept {
    const std::int64_t d = std::max<std::int64_t>(0, distance_mm);
    const std::int64_t v = isqrt(static_cast<std::int64_t>(to) * to + 2 * static_cast<std::int64_t>(brake) * d);
    return static_cast<std::int32_t>(std::min<std::int64_t>(v, no_cap));
}

std::int64_t braking_distance(const std::int32_t from, const std::int32_t to, const std::int32_t brake) noexcept {
    if (from <= to || brake <= 0) return 0;
    return (static_cast<std::int64_t>(from) * from - static_cast<std::int64_t>(to) * to) / (2 * static_cast<std::int64_t>(brake));
}

std::int32_t next_speed(const Dynamics& d, const std::int32_t v, const Drive& drive) noexcept {
    std::int32_t may = d.vmax_mm_s;
    if (drive.limit_mm_s > 0) may = std::min(may, drive.limit_mm_s);
    may = std::min(may, drive.cap_mm_s);
    may = std::max(may, 0);
    if (v > may) return std::max(may, v - std::max(1, braking(d, drive.grade_ppm) / ticks_per_second));
    const std::int32_t a = acceleration(d, v, drive.grade_ppm);
    if (a > 0) return std::min(may, v + std::max(1, a / ticks_per_second));
    // The grade is more than it can take at this speed: it loses speed.
    return std::max(0, v + a / ticks_per_second);
}

std::int32_t PathProfile::limit_at(const std::int64_t mm) const noexcept {
    std::int32_t now = 0;
    for (const auto& l : limits) {
        if (l.at_mm > mm) break;
        now = l.mm_s;
    }
    return now;
}

std::int32_t PathProfile::limit_over(const std::int64_t tail_mm, const std::int64_t head_mm) const noexcept {
    std::int32_t least = 0;
    std::int32_t at_tail = 0;
    const auto take = [&](const std::int32_t v) {
        if (v > 0 && (least == 0 || v < least)) least = v;
    };
    for (const auto& l : limits) {
        if (l.at_mm <= tail_mm) {
            at_tail = l.mm_s;
            continue;
        }
        if (l.at_mm > head_mm) break;
        take(l.mm_s);
    }
    take(at_tail);
    return least;
}

std::int32_t PathProfile::grade_over(const std::int64_t tail_mm, const std::int64_t head_mm) const noexcept {
    if (grades.empty()) return 0;
    if (head_mm <= tail_mm) {
        std::int32_t now = 0;
        for (const auto& g : grades) {
            if (g.at_mm > head_mm) break;
            now = g.ppm;
        }
        return now;
    }
    // The rise over the length by the length.
    std::int64_t rise = 0; // ppm × mm
    for (std::size_t i = 0; i < grades.size(); ++i) {
        const std::int64_t from = std::max(tail_mm, i == 0 ? std::min(tail_mm, grades[i].at_mm) : grades[i].at_mm);
        const std::int64_t to = std::min(head_mm, i + 1 < grades.size() ? grades[i + 1].at_mm : head_mm);
        if (to > from) rise += (to - from) * grades[i].ppm;
    }
    return static_cast<std::int32_t>(rise / (head_mm - tail_mm));
}

std::int32_t PathProfile::cap_ahead(const std::int64_t head_mm, const std::int32_t v, const std::int32_t brake) const noexcept {
    std::int32_t cap = no_cap;
    const std::int64_t reach = head_mm + braking_distance(v, 0, brake) + v / ticks_per_second + stop_margin_mm;
    for (const auto& l : limits) {
        if (l.at_mm <= head_mm) continue;
        if (l.at_mm > reach) break;
        if (l.mm_s <= 0 || l.mm_s >= v) continue;
        cap = std::min(cap, speed_for(l.at_mm - head_mm - v / ticks_per_second - stop_margin_mm, l.mm_s, brake));
    }
    return cap;
}

PathProfile::Summary PathProfile::summary(const std::int64_t from_mm, const std::int64_t to_mm) const noexcept {
    Summary s;
    for (std::size_t i = 0; i < grades.size(); ++i) {
        const std::int64_t end = i + 1 < grades.size() ? grades[i + 1].at_mm : length_mm;
        if (end <= from_mm || grades[i].at_mm >= to_mm) continue;
        s.rise_ppm = std::max(s.rise_ppm, grades[i].ppm);
        s.fall_ppm = std::min(s.fall_ppm, grades[i].ppm);
    }
    const auto take = [&](const std::int32_t v) {
        if (v <= 0) return;
        s.least_mm_s = s.least_mm_s == 0 ? v : std::min(s.least_mm_s, v);
        s.most_mm_s = std::max(s.most_mm_s, v);
    };
    take(limit_at(from_mm));
    for (const auto& l : limits)
        if (l.at_mm > from_mm && l.at_mm < to_mm) take(l.mm_s);
    return s;
}

void PathProfile::append(const PathProfile& next) {
    for (auto l : next.limits) {
        l.at_mm += length_mm;
        if (!limits.empty() && limits.back().mm_s == l.mm_s) continue;
        limits.push_back(l);
    }
    for (auto g : next.grades) {
        g.at_mm += length_mm;
        if (!grades.empty() && grades.back().ppm == g.ppm) continue;
        grades.push_back(g);
    }
    length_mm += next.length_mm;
}

RunResult run(const PathProfile& path, const Dynamics& d, const Run& r) {
    RunResult out;
    if (r.to_mm <= r.from_mm) return out;
    std::int64_t head = r.from_mm;
    std::int32_t v = 0;
    if (!r.from_stop) {
        const std::int32_t limit = path.limit_over(head - r.length_mm, head);
        v = r.entry_mm_s >= 0 ? r.entry_mm_s : limit > 0 ? std::min(limit, d.vmax_mm_s) : d.vmax_mm_s;
    }
    out.top_mm_s = v;
    out.least_mm_s = v;
    bool gathered = v >= mm_s_of_kmh(10);
    int stuck = 0;
    // A day at most: a run that takes longer is no run.
    for (std::int32_t tick = 1; tick <= 24 * 3600 * ticks_per_second; ++tick) {
        const std::int64_t tail = head - r.length_mm;
        Drive drive;
        drive.limit_mm_s = path.limit_over(tail, head);
        drive.grade_ppm = path.grade_over(tail, head);
        const std::int32_t brake = planned_braking(d, drive.grade_ppm);
        drive.cap_mm_s = path.cap_ahead(head, v, brake);
        if (r.to_stop) drive.cap_mm_s = std::min(drive.cap_mm_s, speed_for(r.to_mm - head - v / ticks_per_second - stop_margin_mm, 0, brake));
        v = next_speed(d, v, drive);
        std::int64_t step = v / ticks_per_second;
        // The last metres to its place: it creeps there.
        if (r.to_stop && v == 0 && r.to_mm - head > stop_margin_mm && drive.cap_mm_s == 0) step = std::min<std::int64_t>(r.to_mm - head, 100);
        head += step;
        out.ticks = tick;
        out.top_mm_s = std::max(out.top_mm_s, v);
        if (v >= mm_s_of_kmh(10)) {
            if (!gathered) out.least_mm_s = v;
            gathered = true;
        }
        if (gathered) out.least_mm_s = std::min(out.least_mm_s, v);
        if (head >= r.to_mm || (r.to_stop && r.to_mm - head <= stop_margin_mm)) {
            out.exit_mm_s = r.to_stop ? 0 : v;
            return out;
        }
        // It stands and can gather nothing: the grade has it.
        stuck = step == 0 ? stuck + 1 : 0;
        if (stuck > 30 * ticks_per_second) {
            out.stalled = true;
            return out;
        }
    }
    out.stalled = true;
    return out;
}

RunNorm run_norm(const PathProfile& path, const Dynamics& d, const std::int64_t from_mm, const std::int64_t to_mm, const std::int32_t length_mm) {
    RunNorm norm;
    Run r;
    r.from_mm = from_mm;
    r.to_mm = to_mm;
    r.length_mm = length_mm;
    const auto through = run(path, d, r);
    if (through.stalled || through.ticks == 0) return norm;
    norm.run_s = through.seconds();
    r.from_stop = true;
    const auto started = run(path, d, r);
    r.from_stop = false;
    r.to_stop = true;
    const auto stopped = run(path, d, r);
    if (started.stalled) return {};
    norm.start_s = std::max(0, started.seconds() - norm.run_s);
    norm.stop_s = stopped.stalled ? 0 : std::max(0, stopped.seconds() - norm.run_s);
    return norm;
}

} // namespace openrts::timetables

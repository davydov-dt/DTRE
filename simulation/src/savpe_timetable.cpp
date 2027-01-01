// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/simulation/savpe_timetable.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <map>
#include <optional>
#include <utility>

#include <openrts/formats/rolling_stock.hpp>
#include <openrts/simulation/electronic_map.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/simulation/train.hpp>

namespace openrts::simulation {

namespace {

constexpr double gravity = 9.81; // m/s²

// The track's height at `at` along the route, between the joints (the
// nearest end past them); 0 without a profile.
[[nodiscard]] double height_at(const std::vector<SavpeHeight>& heights, const double at) {
    if (heights.empty()) return 0.0;
    if (at <= heights.front().at) return heights.front().height;
    if (at >= heights.back().at) return heights.back().height;
    const auto after = std::upper_bound(heights.begin(), heights.end(), at, [](const double x, const SavpeHeight& h) { return x < h.at; });
    const auto before = std::prev(after);
    const double span = after->at - before->at;
    if (span <= 1.0e-9) return after->height;
    return before->height + (after->height - before->height) * (at - before->at) / span;
}

// The speed through a switch along its shape's path `path`: none (-1) on a
// straight path, else by the path's sharpest curve, as the ЭК takes it
// (electronic_map.hpp, switch_speed).
[[nodiscard]] float turn_speed(const formats::TrackShapeDefinition* shape, const std::size_t path, const formats::TrackSectionLibrary& sections) {
    if (!shape || path >= shape->paths.size()) return switch_turn_speed;
    float radius = 0.0f;
    for (const auto index : shape->paths[path].sections) {
        const auto* section = sections.section(index);
        if (section && section->radius > 0.0f && (radius == 0.0f || section->radius < radius)) radius = section->radius;
    }
    if (radius == 0.0f) return -1.0f;
    if (radius >= 1100.0f) return 123.0f / 3.6f;
    if (radius >= 600.0f) return 83.0f / 3.6f;
    return switch_turn_speed;
}

// The limit (m/s) from the steps at `at`; 0: none.
[[nodiscard]] float limit_at(const std::vector<SavpeLimit>& steps, const double at) {
    const auto after = std::upper_bound(steps.begin(), steps.end(), at, [](const double x, const SavpeLimit& l) { return x < l.at; });
    if (after == steps.begin()) return steps.empty() ? 0.0f : steps.front().speed;
    return std::prev(after)->speed;
}

[[nodiscard]] std::vector<std::string_view> split(const std::string_view line, const char by) {
    std::vector<std::string_view> out;
    std::size_t from = 0;
    for (;;) {
        const auto at = line.find(by, from);
        out.push_back(line.substr(from, at == std::string_view::npos ? std::string_view::npos : at - from));
        if (at == std::string_view::npos) break;
        from = at + 1;
    }
    return out;
}

} // namespace

SavpeLimits savpe_route_limits(const TrackNetwork& network, const SpeedLimits& limits, const TrainRoute& route, const TrainCategory category,
                               const std::span<const MapSignal> signals) {
    SavpeLimits out;
    std::multimap<std::uint32_t, const MapSignal*> on_node;
    for (const auto& s : signals)
        if (!shunting_signal_name(s.name)) on_node.emplace(s.node, &s);
    double base = 0.0;
    for (const auto& leg : route.legs) {
        if (!leg.spans.empty()) {
            const auto& first = leg.spans.front();
            out.posts.push_back({base, limits.limit_at(first.node, first.from, first.forward, category)});
            for (const auto& span : leg.spans) {
                std::vector<std::pair<float, double>> found;
                limits.limits_on(span.node, span.from, span.to, span.forward, base + span.start, category, found);
                for (const auto& [speed, at] : found) out.posts.push_back({at, speed});
            }
            // The train signals facing the leg, by place.
            std::vector<double> guards;
            for (const auto& span : leg.spans) {
                const auto [first_on, last_on] = on_node.equal_range(span.node);
                for (auto it = first_on; it != last_on; ++it) {
                    const auto& s = *it->second;
                    const double in = span.forward ? s.offset - span.from : span.from - s.offset;
                    if (s.forward == span.forward && in >= 0.0 && in <= span.length()) guards.push_back(span.start + in);
                }
            }
            std::sort(guards.begin(), guards.end());
            for (const auto& junction : leg.junctions) {
                const auto* node = network.node(junction.junction);
                const float speed = turn_speed(node ? node->shape : nullptr, junction.branch, network.sections());
                if (speed <= 0.0f) continue;
                SavpeTurn turn{.at = base + junction.distance, .speed = speed};
                const auto after = std::upper_bound(guards.begin(), guards.end(), junction.distance);
                if (after != guards.begin() && junction.distance - *std::prev(after) <= savpe_guard_reach) turn.from = base + *std::prev(after);
                out.turns.push_back(turn);
            }
            // The profile: the height at each span's ends and at every joint
            // of its sections between (a section is of one grade, so the
            // height runs straight from joint to joint).
            for (const auto& span : leg.spans) {
                const auto* node = network.node(span.node);
                if (!node) continue;
                const double low = (std::min)(span.from, span.to), high = (std::max)(span.from, span.to);
                std::vector<double> offsets{span.from};
                std::vector<double> joints;
                for (const auto& section : node->sections)
                    if (section.start > low + 0.01 && section.start < high - 0.01) joints.push_back(section.start);
                if (span.forward) offsets.insert(offsets.end(), joints.begin(), joints.end());
                else offsets.insert(offsets.end(), joints.rbegin(), joints.rend());
                offsets.push_back(span.to);
                for (const double offset : offsets) {
                    const auto point = network.point(span.node, offset);
                    if (point) out.heights.push_back({base + span.start + std::abs(offset - span.from), point->y});
                }
            }
        }
        base += leg.length();
    }
    for (auto& p : out.posts) p.speed = p.speed > 0.0f ? without_tolerance(p.speed) : 0.0f;
    for (auto& p : out.turns) p.speed = without_tolerance(p.speed);
    const auto by_place = [](const SavpeLimit& a, const SavpeLimit& b) { return a.at < b.at; };
    std::stable_sort(out.posts.begin(), out.posts.end(), by_place);
    std::stable_sort(out.turns.begin(), out.turns.end(), [](const SavpeTurn& a, const SavpeTurn& b) { return a.at < b.at; });
    std::stable_sort(out.heights.begin(), out.heights.end(), [](const SavpeHeight& a, const SavpeHeight& b) { return a.at < b.at; });
    return out;
}

float SavpeHauled::resistance_at(const float speed) const noexcept {
    if (resistance.empty()) return 0.0f;
    if (resistance.size() == 1 || speed <= 0.0f) return resistance.front();
    const float x = speed / savpe_resistance_step;
    const auto last = resistance.size() - 1;
    const auto k = (std::min)(static_cast<std::size_t>(x), last - 1);
    return resistance[k] + (resistance[k + 1] - resistance[k]) * (x - static_cast<float>(k));
}

float SavpeHauled::traction_at(const float speed, const float share) const noexcept {
    return (std::min)(force, power / (std::max)(speed, 0.5f)) * share;
}

std::optional<SavpeHauled> savpe_hauled(const std::vector<const formats::WagonDefinition*>& cars) {
    SavpeHauled out;
    out.resistance.assign(savpe_resistance_steps, 0.0f);
    bool pulls = false;
    for (const auto* car : cars) {
        if (!car) continue;
        out.mass += (std::max)(car->mass, 1.0f); // as the train's step counts it
        for (std::size_t k = 0; k < savpe_resistance_steps; ++k)
            out.resistance[k] += running_resistance(*car, static_cast<float>(k) * savpe_resistance_step);
        if (car->engine && car->engine->max_power >= savpe_traction_power) {
            if (!pulls) out.locomotive = car->display_name.empty() ? car->name : car->display_name;
            pulls = true;
            // The keyboard controller's 300 kN for an engine without MaxForce.
            out.force += car->engine->max_force > 0.0f ? car->engine->max_force : 300000.0f;
            out.power += car->engine->max_power;
        } else {
            ++out.cars;
        }
    }
    if (!pulls) return std::nullopt;
    return out;
}

double savpe_running_time(const SavpeLimits& limits, const double from, const double to, const double train_length, const float max_speed,
                          const SavpeDriving driving, const SavpeHauled* hauled) {
    return savpe_running_times(limits, from, to, train_length, max_speed, driving, hauled, {}).back();
}

std::vector<double> savpe_running_times(const SavpeLimits& limits, const double from, const double to, const double train_length,
                                        const float max_speed, const SavpeDriving driving, const SavpeHauled* hauled,
                                        const std::span<const double> through) {
    std::vector<double> times(through.size() + 1, 0.0);
    // A loco-hauled train by its traction; else (a multiple unit) one rate.
    const bool by_traction = hauled && hauled->usable();
    if (!(to > from) || (!by_traction && driving.acceleration <= 0.0f)) return times;
    constexpr double cell = 5.0; // m
    const auto n = static_cast<std::size_t>(std::ceil((to - from) / cell));
    const double ds = (to - from) / static_cast<double>(n);
    const auto behind = static_cast<std::size_t>(std::ceil((std::max)(train_length, 0.0) / ds));
    // The limit for the front at each place from a train's length behind
    // `from` on: the posts', the switches' where one lies, the train's own
    // top speed; the lowest of them less the margin, at least half of it.
    const auto speed_for = [&](const float limit) {
        float allowed = max_speed > 0.0f ? max_speed : savpe_suburban_speed; // no limit anywhere: a suburban train's
        if (limit > 0.0f) allowed = max_speed > 0.0f ? (std::min)(limit, max_speed) : limit;
        return (std::max)(allowed - driving.under, allowed * 0.5f);
    };
    std::vector<float> front(n + 1 + behind);
    for (std::size_t i = 0; i < front.size(); ++i) {
        const double at = from + (static_cast<double>(i) - static_cast<double>(behind)) * ds;
        front[i] = speed_for(limit_at(limits.posts, at));
    }
    for (const auto& turn : limits.turns) {
        // Its cell, and those from its signal on.
        const double cell_at = (turn.at - from) / ds + static_cast<double>(behind);
        const double cell_from = turn.from >= 0.0 ? (std::min)((turn.from - from) / ds + static_cast<double>(behind), cell_at) : cell_at;
        const auto last_cell = static_cast<double>(front.size() - 1);
        if (cell_at < 0.0 || cell_from > last_cell) continue;
        const auto first = static_cast<std::size_t>(std::lround((std::max)(cell_from, 0.0)));
        const auto end = static_cast<std::size_t>(std::lround((std::min)(cell_at, last_cell)));
        for (std::size_t k = first; k <= end; ++k) front[k] = (std::min)(front[k], speed_for(turn.speed));
    }
    // A higher limit once all of the train has passed: the lowest over its length.
    std::vector<double> v(n + 1);
    for (std::size_t i = 0; i <= n; ++i) {
        float lowest = front[i + behind];
        for (std::size_t k = i; k < i + behind; ++k) lowest = (std::min)(lowest, front[k]);
        v[i] = lowest;
    }
    const double a2 = 2.0 * driving.acceleration * ds;
    v[0] = 0.0;
    if (by_traction) {
        // Cell by cell, v² = u² + 2 a Δs with a = (F(v) − W(v) − grade) /
        // (m (1 + γ)), a at the cell's middle (v² halfway); the grade's
        // force on the whole train, its front in the cell's middle: m g ×
        // the rise over its length / its length.
        const double inertia = static_cast<double>(hauled->mass) * (1.0 + savpe_rotating_mass);
        const double length = (std::max)(train_length, ds);
        const double crawl2 = static_cast<double>(savpe_crawl) * savpe_crawl;
        // No quicker than the timetable's rate (testers 2026-12-24: 0.15 m/s² strict, 0.1 easy).
        const auto acceleration = [&](const double speed, const double grade) {
            const auto s = static_cast<float>(speed);
            const double by_force = (hauled->traction_at(s, driving.traction) - hauled->resistance_at(s) - grade) / inertia;
            return driving.acceleration > 0.0f ? (std::min)(by_force, static_cast<double>(driving.acceleration)) : by_force;
        };
        for (std::size_t i = 1; i <= n; ++i) {
            const double front_at = from + (static_cast<double>(i) - 0.5) * ds;
            const double rise = height_at(limits.heights, front_at) - height_at(limits.heights, front_at - length);
            const double grade = static_cast<double>(hauled->mass) * gravity * rise / length;
            const double u2 = v[i - 1] * v[i - 1];
            const double half2 = (std::max)(u2 + acceleration(v[i - 1], grade) * ds, 0.0);
            double next2 = u2 + 2.0 * acceleration(std::sqrt(half2), grade) * ds;
            // Losing speed below a crawl, or not starting: the crawl.
            if (next2 <= u2 && next2 < crawl2) next2 = crawl2;
            v[i] = (std::min)(v[i], std::sqrt(next2));
        }
    } else {
        for (std::size_t i = 1; i <= n; ++i) v[i] = (std::min)(v[i], std::sqrt(v[i - 1] * v[i - 1] + a2));
    }
    v[n] = 0.0;
    // Slowing down: a passenger train's own rate, a multiple unit's the same as up.
    const double b2 = driving.braking > 0.0f ? 2.0 * driving.braking * ds : by_traction ? 2.0 * savpe_passenger_braking_strict * ds : a2;
    for (std::size_t i = n; i-- > 0;) v[i] = (std::min)(v[i], std::sqrt(v[i + 1] * v[i + 1] + b2));
    double seconds = 0.0;
    std::size_t next = 0; // of `through`
    for (std::size_t i = 0; i < n; ++i) {
        const double mean = 0.5 * (v[i] + v[i + 1]);
        const double took = mean > 1.0e-6 ? ds / mean : 0.0;
        for (; next < through.size() && through[next] <= from + static_cast<double>(i + 1) * ds; ++next)
            times[next] = seconds + took * std::clamp((through[next] - from) / ds - static_cast<double>(i), 0.0, 1.0);
        seconds += took;
    }
    for (; next < times.size(); ++next) times[next] = seconds;
    return times;
}

SavpeTimetable savpe_new_timetable(const std::vector<SavpeStop>& stops) {
    SavpeTimetable t;
    for (const auto& s : stops)
        t.stops.push_back({.name = s.name, .km = s.km, .station = s.station, .stops = true,
                           .standing = s.station ? savpe_station_standing : savpe_halt_standing});
    return t;
}

void savpe_make_times(SavpeTimetable& timetable, const std::vector<double>& along, const SavpeLimits& limits, const double train_length,
                      const float max_speed) {
    // A passenger train at its own rates, capped by its traction when it has it.
    const SavpeHauled* hauled =
        timetable.kind == SavpeTrainKind::passenger && timetable.hauled && timetable.hauled->usable() ? &*timetable.hauled : nullptr;
    const auto driving = savpe_driving(timetable.strict, timetable.kind);
    const float most = timetable.kind == SavpeTrainKind::passenger ? max_speed
                       : max_speed > 0.0f                          ? (std::min)(max_speed, savpe_suburban_speed)
                                                                   : savpe_suburban_speed;
    std::optional<std::size_t> last;
    std::size_t final_stop = 0; // the last one it stops at
    for (std::size_t i = 0; i < timetable.stops.size() && i < along.size(); ++i)
        if (timetable.stops[i].stops) final_stop = i;
    bool tried = false; // the brakes, on the first way
    double t = timetable.start;
    for (std::size_t i = 0; i < timetable.stops.size(); ++i) {
        auto& stop = timetable.stops[i];
        stop.arrival = stop.departure = stop.earliest = stop.passing = -1.0;
        if (!stop.stops || i >= along.size()) continue;
        if (last) {
            const double left = t;
            const std::span<const double> through(along.data() + *last + 1, i - *last - 1);
            const auto run = savpe_running_times(limits, along[*last], along[i], train_length, most, driving, hauled, through);
            t += run.back();
            stop.earliest = savpe_round_arrival(t);
            const double before = std::exchange(tried, true) ? 0.0 : savpe_brake_test;
            const double after = i == final_stop ? savpe_red_ahead : 0.0;
            t += before + after;
            t = savpe_round_arrival(t);
            if (stop.set_arrival >= 0.0) {
                // Its day: within half a day of the earliest.
                double hand = stop.set_arrival + std::floor(t / 86400.0) * 86400.0;
                if (hand < t - 43200.0) hand += 86400.0;
                else if (hand > t + 43200.0) hand -= 86400.0;
                t = hand;
            }
            // Those it goes through on the way; an arrival by hand earlier
            // than the train can be there: all of the way in proportion.
            if (run.back() > 0.0) {
                const double took = (std::max)(t - left, 0.0);
                const double share = (std::min)(took / (before + run.back() + after), 1.0);
                const double pace = (took - (before + after) * share) / run.back();
                for (std::size_t k = 0; k < through.size(); ++k)
                    timetable.stops[*last + 1 + k].passing = std::round(left + before * share + run[k] * pace);
            }
            stop.arrival = t;
            t += stop.standing;
        }
        stop.departure = t;
        last = i;
    }
    // The last stop: no departure.
    if (last && timetable.stops[*last].arrival >= 0.0) timetable.stops[*last].departure = -1.0;
}

double savpe_round_arrival(const double seconds) noexcept {
    const double below = std::floor(seconds / 30.0) * 30.0;
    if (seconds - below < 5.0) return below;
    return below + 30.0;
}

SavpeNumberCheck savpe_check_number(const std::uint32_t number, const int direction, const SavpeTrainKind kind) noexcept {
    const bool suburban = number / 1000 == 6 || number / 1000 == 7;
    if (kind == SavpeTrainKind::passenger) {
        if (!suburban && (number < 1 || number > 998)) return SavpeNumberCheck::not_passenger;
    } else {
        if (number < 1000 || number > 9999) return SavpeNumberCheck::not_four_digits;
        if (!suburban) return SavpeNumberCheck::not_suburban;
    }
    const bool odd = number % 2 == 1;
    if (direction > 0 && !odd) return SavpeNumberCheck::odd_wanted;
    if (direction < 0 && odd) return SavpeNumberCheck::even_wanted;
    return SavpeNumberCheck::fits;
}

int savpe_direction(const std::vector<SavpeStop>& stops) noexcept {
    const SavpeStop* first = nullptr;
    const SavpeStop* last = nullptr;
    for (const auto& s : stops) {
        if (s.km < 0.0f) continue;
        if (!first) first = &s;
        last = &s;
    }
    if (!first || first == last || std::abs(last->km - first->km) < 0.5f) return 0;
    return last->km > first->km ? 1 : -1;
}

std::string savpe_clock_text(const double seconds) {
    if (seconds < 0.0) return "-";
    auto s = static_cast<long long>(std::llround(seconds));
    s %= 86400;
    char text[16];
    std::snprintf(text, sizeof text, "%02lld:%02lld:%02lld", s / 3600, s / 60 % 60, s % 60);
    return text;
}

double savpe_parse_clock(const std::string_view text) {
    const auto parts = split(text, ':');
    if (parts.size() < 2 || parts.size() > 3) return -1.0;
    double out = 0.0;
    const int most[3] = {23, 59, 59};
    for (std::size_t k = 0; k < parts.size(); ++k) {
        const auto p = parts[k];
        if (p.empty() || p.size() > 2) return -1.0;
        int value = 0;
        for (const char c : p) {
            if (c < '0' || c > '9') return -1.0;
            value = value * 10 + (c - '0');
        }
        if (value > most[k]) return -1.0;
        out += value * (k == 0 ? 3600.0 : k == 1 ? 60.0 : 1.0);
    }
    return out;
}

// The file: a block a train.
//   train 7161
//   path <the .pat file>
//   driving strict | easy
//   voice <folder>   (another voice of the route; none: the main one)
//   doors first      (before the next stop's name; none: after it)
//   arrival alone    (the stop's name, no next one's; none: with it)
//   terminus arrival (the last stop not told of ahead; none: it is)
//   start hh:mm:ss
//   stop <1 ticked | 0> <standing s> <km> <s station | h halt> <arrival> <departure> <name>   (tabs between)
//   arrive hh:mm:ss   (after a stop: its arrival set by hand)
//   pass hh:mm:ss     (after a stop not made: when the train goes through it)
//   kind passenger   (a loco-hauled passenger train; none: a multiple unit)
//   hauled <cars> <mass t> <force kN> <power kW> <locomotive>
//   resistance <N at 0 km/h> <at 10> <at 20> ...
//   end
std::string savpe_write_timetables(const std::vector<SavpeTimetable>& timetables) {
    std::string out = "# openRTS: САВПЭ timetables of this route (docs/savpe.md)\n";
    for (const auto& t : timetables) {
        out += "train\t" + std::to_string(t.number) + "\n";
        out += "path\t" + t.path + "\n";
        out += std::string("driving\t") + (t.strict ? "strict" : "easy") + "\n";
        if (t.express) out += "express\t1\n";
        if (!t.voice.empty()) out += "voice\t" + t.voice + "\n";
        if (t.doors_first) out += "doors\tfirst\n";
        if (t.arrival_alone) out += "arrival\talone\n";
        if (!t.terminus_ahead) out += "terminus\tarrival\n";
        if (t.kind == SavpeTrainKind::passenger) {
            out += "kind\tpassenger\n";
            if (t.hauled) {
                const auto& h = *t.hauled;
                char line[128];
                std::snprintf(line, sizeof line, "hauled\t%d\t%.3f\t%.3f\t%.3f\t", h.cars, h.mass / 1000.0, h.force / 1000.0, h.power / 1000.0);
                out += line + h.locomotive + "\n";
                out += "resistance";
                for (const float r : h.resistance) {
                    std::snprintf(line, sizeof line, "\t%.1f", r);
                    out += line;
                }
                out += "\n";
            }
        }
        out += "start\t" + savpe_clock_text(t.start) + "\n";
        for (const auto& s : t.stops) {
            char km[32];
            std::snprintf(km, sizeof km, "%.3f", s.km);
            out += "stop\t" + std::string(s.stops ? "1" : "0") + "\t" + std::to_string(s.standing) + "\t" + km + "\t" + (s.station ? "s" : "h") +
                   "\t" + savpe_clock_text(s.arrival) + "\t" + savpe_clock_text(s.departure) + "\t" + s.name + "\n";
            if (s.set_arrival >= 0.0) out += "arrive\t" + savpe_clock_text(s.set_arrival) + "\n";
            if (!s.stops && s.passing >= 0.0) out += "pass\t" + savpe_clock_text(s.passing) + "\n";
        }
        out += "end\n";
    }
    return out;
}

SavpeStopCounts savpe_stop_counts(const SavpeTimetable& timetable) noexcept {
    SavpeStopCounts out;
    std::size_t first = timetable.stops.size(), last = 0;
    for (std::size_t i = 0; i < timetable.stops.size(); ++i) {
        if (!timetable.stops[i].stops) continue;
        first = (std::min)(first, i);
        last = i;
    }
    for (std::size_t i = first + 1; i < last; ++i) ++(timetable.stops[i].stops ? out.made : out.passed);
    return out;
}

std::vector<SavpeTimetable> savpe_read_timetables(const std::string_view text) {
    std::vector<SavpeTimetable> out;
    std::optional<SavpeTimetable> open;
    std::size_t from = 0;
    while (from <= text.size()) {
        auto at = text.find('\n', from);
        auto line = text.substr(from, at == std::string_view::npos ? std::string_view::npos : at - from);
        from = at == std::string_view::npos ? text.size() + 1 : at + 1;
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (line.empty() || line.front() == '#') continue;
        const auto f = split(line, '\t');
        const auto key = f[0];
        const auto value = f.size() > 1 ? f[1] : std::string_view{};
        if (key == "train") {
            if (open) out.push_back(std::move(*open));
            open.emplace();
            open->number = static_cast<std::uint32_t>(std::strtoul(std::string(value).c_str(), nullptr, 10));
        } else if (!open) {
            continue;
        } else if (key == "path") {
            open->path = std::string(value);
        } else if (key == "driving") {
            open->strict = value != "easy";
        } else if (key == "express") {
            open->express = value == "1";
        } else if (key == "voice") {
            open->voice = std::string(value);
        } else if (key == "doors") {
            open->doors_first = value == "first";
        } else if (key == "arrival") {
            open->arrival_alone = value == "alone";
        } else if (key == "terminus") {
            open->terminus_ahead = value != "arrival";
        } else if (key == "kind") {
            open->kind = value == "passenger" ? SavpeTrainKind::passenger : SavpeTrainKind::multiple_unit;
        } else if (key == "hauled" && f.size() >= 6) {
            if (!open->hauled) open->hauled.emplace();
            auto& h = *open->hauled;
            h.cars = (std::max)(std::atoi(std::string(f[1]).c_str()), 0);
            h.mass = static_cast<float>(std::atof(std::string(f[2]).c_str()) * 1000.0);
            h.force = static_cast<float>(std::atof(std::string(f[3]).c_str()) * 1000.0);
            h.power = static_cast<float>(std::atof(std::string(f[4]).c_str()) * 1000.0);
            std::string name(f[5]);
            for (std::size_t k = 6; k < f.size(); ++k) name += "\t" + std::string(f[k]);
            h.locomotive = std::move(name);
        } else if (key == "resistance") {
            if (!open->hauled) open->hauled.emplace();
            auto& r = open->hauled->resistance;
            r.clear();
            for (std::size_t k = 1; k < f.size(); ++k) r.push_back(static_cast<float>(std::atof(std::string(f[k]).c_str())));
        } else if (key == "start") {
            open->start = (std::max)(0.0, savpe_parse_clock(value));
        } else if (key == "stop" && f.size() >= 8) {
            SavpeTimetableStop s;
            s.stops = f[1] == "1";
            s.standing = std::clamp(std::atoi(std::string(f[2]).c_str()), 0, savpe_standing_most);
            s.km = static_cast<float>(std::atof(std::string(f[3]).c_str()));
            s.station = f[4] == "s";
            s.arrival = savpe_parse_clock(f[5]);
            s.departure = savpe_parse_clock(f[6]);
            std::string name(f[7]);
            for (std::size_t k = 8; k < f.size(); ++k) name += "\t" + std::string(f[k]);
            s.name = std::move(name);
            open->stops.push_back(std::move(s));
        } else if (key == "arrive" && !open->stops.empty()) {
            open->stops.back().set_arrival = savpe_parse_clock(value);
        } else if (key == "pass" && !open->stops.empty()) {
            open->stops.back().passing = savpe_parse_clock(value);
        } else if (key == "end") {
            out.push_back(std::move(*open));
            open.reset();
        }
    }
    if (open) out.push_back(std::move(*open));
    return out;
}

bool savpe_take_names(SavpeTimetable& timetable, const std::vector<SavpeStop>& stops) {
    const auto matched = savpe_match_stops(timetable, stops);
    bool changed = false;
    for (std::size_t i = 0; i < stops.size() && i < matched.size(); ++i) {
        if (matched[i] < 0) continue;
        auto& name = timetable.stops[static_cast<std::size_t>(matched[i])].name;
        if (name != stops[i].name) {
            name = stops[i].name;
            changed = true;
        }
    }
    return changed;
}

std::vector<int> savpe_match_stops(const SavpeTimetable& timetable, const std::vector<SavpeStop>& stops, std::vector<std::string>* missing) {
    std::vector<int> out(stops.size(), -1);
    std::vector<std::uint8_t> used(timetable.stops.size(), 0);
    // Its name, or its station's (a timetable made before the path's two
    // stops of one station were told by their platforms).
    const auto same_name = [](const SavpeTimetableStop& t, const SavpeStop& stop) {
        return t.name == stop.name || (!stop.station_name.empty() && t.name == stop.station_name);
    };
    std::size_t cursor = 0;
    for (std::size_t i = 0; i < stops.size(); ++i) {
        for (std::size_t k = cursor; k < timetable.stops.size(); ++k) {
            const auto& t = timetable.stops[k];
            if (!same_name(t, stops[i])) continue;
            if (t.km >= 0.0f && stops[i].km >= 0.0f && std::abs(t.km - stops[i].km) > 1.0f) continue;
            out[i] = static_cast<int>(k);
            used[k] = 1;
            cursor = k + 1;
            break;
        }
    }
    // Those of the same name whose km has moved: the kilometres were counted
    // by the switches as they lay (a tester, 2026-12-31: the timetable lost
    // the station the train stood at). In order, between the matched ones
    // around them; of several the nearest by km.
    std::size_t after = 0; // the timetable's stops from here on
    for (std::size_t i = 0; i < stops.size(); ++i) {
        if (out[i] >= 0) {
            after = static_cast<std::size_t>(out[i]) + 1;
            continue;
        }
        std::size_t before = timetable.stops.size();
        for (std::size_t j = i + 1; j < stops.size(); ++j)
            if (out[j] >= 0) {
                before = static_cast<std::size_t>(out[j]);
                break;
            }
        std::optional<std::size_t> nearest;
        for (std::size_t k = after; k < before; ++k) {
            const auto& t = timetable.stops[k];
            if (used[k] || !same_name(t, stops[i])) continue;
            if (!nearest || std::abs(t.km - stops[i].km) < std::abs(timetable.stops[*nearest].km - stops[i].km)) nearest = k;
        }
        if (!nearest) continue;
        out[i] = static_cast<int>(*nearest);
        used[*nearest] = 1;
        after = *nearest + 1;
    }
    if (missing)
        for (std::size_t k = 0; k < timetable.stops.size(); ++k)
            if (!used[k]) missing->push_back(timetable.stops[k].name);
    return out;
}

std::vector<SavpeStop> savpe_left_out(const SavpeTimetable& timetable, const std::vector<SavpeStop>& stops, const std::vector<int>& matched) {
    const auto ticked = [&](const std::size_t i) {
        return i < matched.size() && matched[i] >= 0 && static_cast<std::size_t>(matched[i]) < timetable.stops.size() &&
               timetable.stops[static_cast<std::size_t>(matched[i])].stops;
    };
    std::optional<std::size_t> first, last;
    for (std::size_t i = 0; i < stops.size(); ++i)
        if (ticked(i)) {
            if (!first) first = i;
            last = i;
        }
    std::vector<SavpeStop> out;
    if (!first) return out;
    for (std::size_t i = *first + 1; i < *last; ++i)
        if (i < matched.size() && matched[i] >= 0 && !ticked(i)) out.push_back(stops[i]);
    return out;
}

std::string savpe_standing_text(const int seconds) {
    const int s = (std::max)(seconds, 0);
    char text[24];
    if (s < 3600) std::snprintf(text, sizeof text, "%d:%02d", s / 60, s % 60);
    else std::snprintf(text, sizeof text, "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
    return text;
}

} // namespace openrts::simulation

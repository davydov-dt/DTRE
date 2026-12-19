#include <openrts/simulation/savpe_timetable.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <optional>

#include <openrts/simulation/electronic_map.hpp>
#include <openrts/simulation/track_network.hpp>

namespace openrts::simulation {

namespace {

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

SavpeLimits savpe_route_limits(const TrackNetwork& network, const SpeedLimits& limits, const TrainRoute& route, const TrainCategory category) {
    SavpeLimits out;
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
            for (const auto& junction : leg.junctions) {
                const auto* node = network.node(junction.junction);
                const float speed = turn_speed(node ? node->shape : nullptr, junction.branch, network.sections());
                if (speed > 0.0f) out.turns.push_back({base + junction.distance, speed});
            }
        }
        base += leg.length();
    }
    for (auto& p : out.posts) p.speed = p.speed > 0.0f ? without_tolerance(p.speed) : 0.0f;
    for (auto& p : out.turns) p.speed = without_tolerance(p.speed);
    const auto by_place = [](const SavpeLimit& a, const SavpeLimit& b) { return a.at < b.at; };
    std::stable_sort(out.posts.begin(), out.posts.end(), by_place);
    std::stable_sort(out.turns.begin(), out.turns.end(), by_place);
    return out;
}

double savpe_running_time(const SavpeLimits& limits, const double from, const double to, const double train_length, const float max_speed,
                          const SavpeDriving driving) {
    if (!(to > from) || driving.acceleration <= 0.0f) return 0.0;
    constexpr double cell = 5.0; // m
    const auto n = static_cast<std::size_t>(std::ceil((to - from) / cell));
    const double ds = (to - from) / static_cast<double>(n);
    const auto behind = static_cast<std::size_t>(std::ceil((std::max)(train_length, 0.0) / ds));
    // The limit for the front at each place from a train's length behind
    // `from` on: the posts', less the margin (at least half of it), the
    // switches' where one lies, the train's own.
    const auto speed_for = [&](const float limit) {
        float v = limit > 0.0f ? (std::max)(limit - driving.under, limit * 0.5f) : 0.0f;
        if (max_speed > 0.0f) v = v > 0.0f ? (std::min)(v, max_speed) : max_speed;
        return v > 0.0f ? v : 120.0f / 3.6f; // no limit anywhere: a suburban train's
    };
    std::vector<float> front(n + 1 + behind);
    for (std::size_t i = 0; i < front.size(); ++i) {
        const double at = from + (static_cast<double>(i) - static_cast<double>(behind)) * ds;
        front[i] = speed_for(limit_at(limits.posts, at));
    }
    for (const auto& turn : limits.turns) {
        const double cell_at = (turn.at - from) / ds + static_cast<double>(behind);
        if (cell_at < 0.0 || cell_at > static_cast<double>(front.size() - 1)) continue;
        auto& v = front[static_cast<std::size_t>(std::lround(cell_at))];
        v = (std::min)(v, speed_for(turn.speed));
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
    for (std::size_t i = 1; i <= n; ++i) v[i] = (std::min)(v[i], std::sqrt(v[i - 1] * v[i - 1] + a2));
    v[n] = 0.0;
    for (std::size_t i = n; i-- > 0;) v[i] = (std::min)(v[i], std::sqrt(v[i + 1] * v[i + 1] + a2));
    double seconds = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        const double mean = 0.5 * (v[i] + v[i + 1]);
        if (mean > 1.0e-6) seconds += ds / mean;
    }
    return seconds;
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
    const auto driving = savpe_driving(timetable.strict);
    std::optional<std::size_t> last;
    double t = timetable.start;
    for (std::size_t i = 0; i < timetable.stops.size(); ++i) {
        auto& stop = timetable.stops[i];
        stop.arrival = stop.departure = -1.0;
        if (!stop.stops || i >= along.size()) continue;
        if (last) {
            t += savpe_running_time(limits, along[*last], along[i], train_length, max_speed, driving);
            t = std::round(t);
            stop.arrival = t;
            t += stop.standing;
        }
        stop.departure = t;
        last = i;
    }
    // The last stop: no departure.
    if (last && timetable.stops[*last].arrival >= 0.0) timetable.stops[*last].departure = -1.0;
}

SavpeNumberCheck savpe_check_number(const std::uint32_t number, const int direction) noexcept {
    if (number < 1000 || number > 9999) return SavpeNumberCheck::not_four_digits;
    if (number / 1000 != 6 && number / 1000 != 7) return SavpeNumberCheck::not_suburban;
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
//   start hh:mm:ss
//   stop <1 ticked | 0> <standing s> <km> <s station | h halt> <arrival> <departure> <name>   (tabs between)
//   end
std::string savpe_write_timetables(const std::vector<SavpeTimetable>& timetables) {
    std::string out = "# openRTS: САВПЭ timetables of this route (docs/savpe.md)\n";
    for (const auto& t : timetables) {
        out += "train\t" + std::to_string(t.number) + "\n";
        out += "path\t" + t.path + "\n";
        out += std::string("driving\t") + (t.strict ? "strict" : "easy") + "\n";
        out += "start\t" + savpe_clock_text(t.start) + "\n";
        for (const auto& s : t.stops) {
            char km[32];
            std::snprintf(km, sizeof km, "%.3f", s.km);
            out += "stop\t" + std::string(s.stops ? "1" : "0") + "\t" + std::to_string(s.standing) + "\t" + km + "\t" + (s.station ? "s" : "h") +
                   "\t" + savpe_clock_text(s.arrival) + "\t" + savpe_clock_text(s.departure) + "\t" + s.name + "\n";
        }
        out += "end\n";
    }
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
        } else if (key == "end") {
            out.push_back(std::move(*open));
            open.reset();
        }
    }
    if (open) out.push_back(std::move(*open));
    return out;
}

std::vector<int> savpe_match_stops(const SavpeTimetable& timetable, const std::vector<SavpeStop>& stops, std::vector<std::string>* missing) {
    std::vector<int> out(stops.size(), -1);
    std::vector<std::uint8_t> used(timetable.stops.size(), 0);
    std::size_t cursor = 0;
    for (std::size_t i = 0; i < stops.size(); ++i) {
        for (std::size_t k = cursor; k < timetable.stops.size(); ++k) {
            const auto& t = timetable.stops[k];
            if (t.name != stops[i].name) continue;
            if (t.km >= 0.0f && stops[i].km >= 0.0f && std::abs(t.km - stops[i].km) > 1.0f) continue;
            out[i] = static_cast<int>(k);
            used[k] = 1;
            cursor = k + 1;
            break;
        }
    }
    if (missing)
        for (std::size_t k = 0; k < timetable.stops.size(); ++k)
            if (!used[k]) missing->push_back(timetable.stops[k].name);
    return out;
}

} // namespace openrts::simulation

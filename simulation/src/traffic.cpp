// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/simulation/traffic.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <utility>

namespace openrts::simulation {

const std::vector<TrafficCurveLimit>& rts_traffic_limits() {
    static const std::vector<TrafficCurveLimit> table{
        {6000.0f, 75.0f}, {5000.0f, 55.0f}, {3500.0f, 45.0f}, {2500.0f, 38.0f}, {2000.0f, 32.0f},
        {1500.0f, 28.0f}, {1000.0f, 25.0f}, {600.0f, 17.0f},  {300.0f, 11.0f},  {200.0f, 7.0f},
    };
    return table;
}

float traffic_curve_speed(const std::span<const TrafficCurveLimit> table, const double radius) {
    float speed = -1.0f;
    if (radius <= 0.0) return speed;
    for (const auto& entry : table) {
        if (entry.speed > 0.0f && radius < entry.radius) speed = entry.speed;
    }
    return speed;
}

std::string TrafficSettings::problem() const {
    if (!(max_speed > 0.0f)) return "TrainMaxSpeed must be positive";
    if (!(acceleration > 0.0f)) return "TrainAcceleration must be positive";
    return {};
}

TrafficDriver::TrafficDriver(TrafficSettings settings) : settings_(std::move(settings)) {}

namespace {
// m/s^2, of a train pushed up a hump: it stands behind each cut it lets go, and as quick as on the line it would be
// close behind that again before it has cleared the first switch.
constexpr float pushed_acceleration = 0.2f, pushed_deceleration = 0.3f;
} // namespace

// RTS 0x424488, the TRAFFIC branch. `v` is the speed along the way it runs;
// the speed it may run at is the least of the route's limit, its maximum
// and the limits here; of the targets below that, the one needing the
// strongest braking, (v - v_t) / d, is planned for: with the plain braking
// distance d0 = (v^2 - v_t^2) / 2 dec it runs on beyond 4 d0, brakes from
// 0.25 to 1.0 of its deceleration between 4 d0 and d0, and twice it nearer.
void TrafficDriver::step(const double dt_, Train& train, const TrafficOrders& orders) {
    const auto dt = static_cast<float>(dt_);
    const auto& s = settings_;
    const float acc = orders.gently ? (std::min)(s.acceleration, pushed_acceleration) : s.acceleration;
    const float dec = orders.gently ? (std::min)(s.braking(), pushed_deceleration) : s.braking();
    const float direction = orders.direction >= 0 ? 1.0f : -1.0f;
    const float v = static_cast<float>(train.speed()) * direction;

    float allowed = s.max_speed;
    if (s.route_limit > 0.0f) allowed = (std::min)(allowed, s.route_limit);
    if (orders.limit >= 0.0f) allowed = (std::min)(allowed, orders.limit);
    if (orders.hold) allowed = 0.0f;
    float target = -1.0f;
    double target_distance = 0.0;
    bool behind_train = false;
    float strongest = 0.0f;
    for (const auto& t : orders.targets) {
        if (t.speed < 0.0f || t.speed >= allowed) continue;
        if (t.distance <= 0.0) {
            allowed = t.speed;
            continue;
        }
        const auto rate = static_cast<float>((v - t.speed) / t.distance);
        if (rate > strongest) {
            strongest = rate;
            target = t.speed;
            target_distance = t.distance;
            behind_train = t.train;
        }
    }
    // A target reached meanwhile (passed by a later one at d <= 0) is the limit now.
    if (target >= 0.0f && target >= allowed) target = -1.0f;

    float a = 0.0f;
    if (v >= 0.0f && dec > 0.0f) {
        if (v < allowed) {
            a = acc;
            if (v + a * dt > allowed) a = (allowed - v) / dt;
        }
        if (v > allowed) {
            a = -dec;
            if (v + a * dt < allowed) a = (allowed - v) / dt;
        }
        if (target >= 0.0f) {
            const float dv = v - target;
            float near = (dv * 0.5f + target) * dv / dec;
            if (near > target_distance && behind_train) near = (dv * 0.5f + target) * (dv * 0.5f) / dec;
            const float far = (dv * 0.5f + target) * (dv * 4.0f) / dec;
            const auto d = static_cast<float>(target_distance);
            if (d > far) {
                // Not yet: run on, but not past the 4 d0 mark this step.
                if (a > 0.0f) {
                    const float travel = (a * dt + v) * dt;
                    if (travel > 0.0f && d - far <= travel) a = (1.0f - (travel - d + far) / travel) * acc;
                }
            } else if (d <= near) {
                a = -dec * (behind_train ? 4.0f : 2.0f);
            } else {
                const float scale = behind_train ? dec * 2.0f : dec;
                a = -(((1.0f - (d - near) / (far - near)) * 0.75f) + 0.25f) * scale;
            }
        }
    } else if (v < 0.0f) {
        a = dec * 2.0f; // running the wrong way: back to a stand
    }
    acceleration_ = a;
    allowed_ = allowed;

    throttle_ = traffic_throttle(a, v, s);
    train.set_drive_acceleration(a * direction);
}

// The seeming throttle for the engines (RTS: from the acceleration, less at
// speed).
float traffic_throttle(const float acceleration, const float speed, const TrafficSettings& settings) {
    const float acc = settings.acceleration;
    float throttle = acc > 0.0f ? acceleration / acc : 0.0f;
    if (speed < 0.0f || throttle <= 0.1f) return 0.1f;
    const float top = (std::max)(settings.max_speed, 0.1f);
    if (speed >= top * 0.2f)
        throttle *= 0.5f - speed / (top * 2.25f) + 0.044f;
    else
        throttle *= 1.0f - 2.5f * speed / top;
    return std::clamp(throttle, 0.1f, 1.0f);
}

namespace {

// Calls `curve(distance, radius)` for every curved section of the leg
// between two leg distances (from where it starts, or `from` when the
// stretch is already in it).
template <typename Curve>
void curves_between(const TrackNetwork& network, const RouteLeg& leg, const double from, const double to, Curve&& curve) {
    for (const auto& span : leg.spans) {
        const double span_end = span.start + span.length();
        if (span_end < from || span.start > to) continue;
        const auto* node = network.node(span.node);
        if (!node) continue;
        for (const auto& section : node->sections) {
            if (!section.definition || !section.definition->curved || section.definition->radius <= 0.0f) continue;
            const double a = span.forward ? span.start + (section.start - span.from)
                                          : span.start + (span.from - section.start - section.length);
            const double b = a + section.length;
            const double low = (std::max)(a, span.start), high = (std::min)(b, span_end);
            if (high < from || low > to || high <= low) continue;
            curve((std::max)(low, from), static_cast<double>(section.definition->radius));
        }
    }
}

// The way on from `from` along the junctions as they lie, `distance` m at
// most, as a leg (its distances from `from`); `ended`: the track ends on it
// (an end of the track, or a trailing junction set against the way). Round
// a loop it stops where it came back.
RouteLeg way_ahead(const TrackNetwork& network, const TrackTraveller& from, const double distance, bool& ended) {
    RouteLeg leg;
    ended = false;
    std::uint32_t node = from.node();
    double offset = from.offset();
    bool forward = from.forward();
    double start = 0.0;
    std::set<std::pair<std::uint32_t, bool>> visited;
    while (start < distance) {
        const auto* info = network.node(node);
        if (!info) {
            ended = true;
            break;
        }
        if (!visited.insert({node, forward}).second) break;
        const double room = (std::max)(forward ? info->length - offset : offset, 0.0);
        const double length = (std::min)(room, distance - start);
        leg.spans.push_back({.node = node, .forward = forward, .from = offset, .to = forward ? offset + length : offset - length, .start = start});
        start += length;
        if (start >= distance) break;
        MoveStop stop = MoveStop::completed;
        const auto next = next_vector_node(network, node, forward, stop);
        if (!next) {
            ended = true;
            break;
        }
        node = next->node;
        forward = next->forward;
        const auto* arrived = network.node(node);
        offset = forward ? 0.0 : (arrived ? arrived->length : 0.0);
    }
    return leg;
}

} // namespace

TrafficOrders traffic_orders(const Train& train, const Dispatcher& dispatcher, const SignalSystem* signals, const SpeedLimits& limits,
                             const TrainCategory category, const TrafficSettings& settings, float& wait_left,
                             const std::span<Train* const> trains) {
    TrafficOrders orders;
    const auto id = train.id();
    const auto* progress = dispatcher.progress(id);
    const auto* route = dispatcher.route(id);
    if (!progress || !route || !progress->on_route || progress->finished || train.derailed() || !train.network()) {
        orders.hold = true;
        return orders;
    }
    const auto& leg = route->legs[progress->leg];
    orders.direction = progress->front_leads ? 1 : -1;
    const double head = progress->head;
    const float efficiency = settings.efficiency;
    const double speed = std::abs(train.speed());
    const double dec = (std::max)(static_cast<double>(settings.braking()), 0.05);
    // How far ahead the limits matter: four braking distances from its top
    // speed and some (RTS looks 3 km ahead for curves).
    const double top = (std::max)(speed, static_cast<double>(settings.max_speed));
    const double look = (std::min)(3000.0, 4.0 * top * top / (2.0 * dec) + 300.0);

    // Where its way ends: the leg's end (a reverse point, or the path's end
    // at FinishSpeed) when it is reserved that far, else 10 m short of the
    // reservation's end.
    const bool last_leg = progress->leg + 1 >= route->legs.size();
    const bool path_end = last_leg && !leg.marks.empty() && leg.marks.back().kind == RouteMarkKind::end;
    if (progress->authority >= leg.length() - 0.5) {
        const float finish = path_end ? (std::max)(settings.finish_speed, 0.0f) : 0.0f;
        orders.targets.push_back({finish, leg.length() - head - (finish > 0.0f ? 0.0 : traffic_point_margin)});
    } else {
        orders.targets.push_back({0.0f, progress->authority - head - traffic_stop_margin});
    }
    // A waiting point: stand at it for its time, then the dispatcher passes it.
    if (progress->next_mark < leg.marks.size()) {
        const auto& mark = leg.marks[progress->next_mark];
        if (mark.kind == RouteMarkKind::wait) {
            const double to_mark = mark.distance - head;
            orders.targets.push_back({0.0f, to_mark - traffic_point_margin});
            if (to_mark < traffic_point_margin + 15.0 && speed < 0.05) {
                if (wait_left < 0.0f) wait_left = mark.wait;
                wait_left -= static_cast<float>(train_step);
                orders.hold = true;
                if (wait_left <= 0.0f) {
                    wait_left = -1.0f;
                    orders.pass_mark = true;
                }
                return orders;
            }
        }
    }
    // Signals: one at danger is the end of the way; its speed a limit ahead.
    if (signals && !settings.ignore_signals) {
        const auto next = signals->ahead(train);
        if (next.valid && next.aspect <= formats::SignalAspect::stop_and_proceed)
            orders.targets.push_back({0.0f, next.distance - traffic_stop_margin});
        if (next.valid && next.speed > 0.0f) orders.targets.push_back({next.speed * efficiency, next.distance});
    }
    // Speed posts: the limit here and the next ones.
    if (!settings.ignore_speed_limits) {
        const auto track = limits.evaluate(train, category, look);
        if (track.current >= 0.0f) orders.limit = track.current * efficiency;
        for (const auto& [limit, distance] : limits.limits_ahead(train, category, look, 4))
            orders.targets.push_back({limit * efficiency, distance});
    }
    // Curves under the train and ahead (TrafficLimitsTable).
    if (!settings.curve_limits.empty()) {
        for (const auto& car : train.cars()) {
            const float v = traffic_curve_speed(settings.curve_limits, car.radius);
            if (v > 0.0f && (orders.limit < 0.0f || v * efficiency < orders.limit)) orders.limit = v * efficiency;
        }
        float last_speed = -1.0f;
        curves_between(*train.network(), leg, head, head + look, [&](const double distance, const double radius) {
            const float v = traffic_curve_speed(settings.curve_limits, radius);
            if (v <= 0.0f || v == last_speed) return;
            last_speed = v;
            orders.targets.push_back({v * efficiency, (std::max)(0.0, distance - head)});
        });
    }
    // Another train's end ahead on the way it runs.
    if (!trains.empty()) {
        const double reach = 4.0 * speed * speed / (2.0 * dec) + 100.0;
        if (const auto contact = end_contact(train, progress->front_leads, trains, reach))
            orders.targets.push_back({0.0f, contact->gap - traffic_stop_margin, true});
    }
    return orders;
}

TrafficOrders traffic_line_orders(const Train& train, const TrafficLine& line, const SignalSystem* signals, const SpeedLimits& limits,
                                  const TrainCategory category, const TrafficSettings& settings, const std::span<Train* const> trains) {
    TrafficOrders orders;
    orders.direction = line.rear_first ? -1 : 1;
    const auto* network = train.network();
    if (!line.go || !network || !train.placed() || train.derailed()) {
        orders.hold = true;
        return orders;
    }
    for (const auto& car : train.cars()) {
        if (car.chocks != 0 || car.handbrake > 0.0f) {
            orders.hold = true;
            return orders;
        }
    }
    // Its leading end, facing the way it goes.
    std::optional<TrackTraveller> lead;
    if (line.rear_first) {
        if (auto rear = train.rear_end()) {
            rear->reverse();
            lead = *rear;
        }
    } else {
        lead = train.front_end();
    }
    if (!lead) {
        orders.hold = true;
        return orders;
    }
    const float efficiency = settings.efficiency;
    const double speed = std::abs(train.speed());
    const double dec = (std::max)(static_cast<double>(settings.braking()), 0.05);
    const double top = (std::max)(speed, static_cast<double>(settings.max_speed));
    const double look = (std::min)(3000.0, 4.0 * top * top / (2.0 * dec) + 300.0);

    bool ended = false;
    auto way = way_ahead(*network, *lead, look, ended);
    // An exit on its way: it runs off the map there, nothing past it holds it.
    double off = std::numeric_limits<double>::infinity();
    for (const auto& exit : line.exits)
        for (const auto& span : way.spans) {
            if (span.node != exit.node || span.forward != exit.forward) continue;
            const double at = span.forward ? exit.offset - span.from : span.from - exit.offset;
            if (at >= -0.01 && at <= std::abs(span.to - span.from) + 0.01) off = (std::min)(off, span.start + at);
        }
    if (ended && off == std::numeric_limits<double>::infinity()) orders.targets.push_back({0.0f, way.length() - traffic_stop_margin});
    if (line.end && *line.end < off) orders.targets.push_back({0.0f, *line.end - traffic_point_margin});
    // The signals and posts are its leading end's (Train::leading_end): the
    // end it goes with but while it is still running the other way (turned
    // on the move: it brakes to a stand first).
    if (train.rear_leads() == line.rear_first) {
        if (signals && !settings.ignore_signals) {
            const auto next = signals->ahead(train);
            const bool matters = next.valid && next.distance < off;
            if (matters && next.aspect <= formats::SignalAspect::stop_and_proceed)
                orders.targets.push_back({0.0f, next.distance - traffic_stop_margin});
            if (matters && next.speed > 0.0f) orders.targets.push_back({next.speed * efficiency, next.distance});
        }
        if (!settings.ignore_speed_limits) {
            const auto track = limits.evaluate(train, category, look);
            if (track.current >= 0.0f) orders.limit = track.current * efficiency;
            for (const auto& [limit, distance] : limits.limits_ahead(train, category, look, 4))
                orders.targets.push_back({limit * efficiency, distance});
        }
    }
    if (!settings.curve_limits.empty()) {
        for (const auto& car : train.cars()) {
            const float v = traffic_curve_speed(settings.curve_limits, car.radius);
            if (v > 0.0f && (orders.limit < 0.0f || v * efficiency < orders.limit)) orders.limit = v * efficiency;
        }
        float last_speed = -1.0f;
        curves_between(*network, way, 0.0, look, [&](const double distance, const double radius) {
            const float v = traffic_curve_speed(settings.curve_limits, radius);
            if (v <= 0.0f || v == last_speed) return;
            last_speed = v;
            orders.targets.push_back({v * efficiency, (std::max)(0.0, distance)});
        });
    }
    if (!trains.empty()) {
        const double reach = 4.0 * speed * speed / (2.0 * dec) + 100.0;
        if (const auto contact = end_contact(train, !line.rear_first, trains, reach); contact && contact->gap < off && !(line.pushes && (contact->other_front ? -1.0 : 1.0) * contact->other->speed() > 0.05))
            orders.targets.push_back({0.0f, contact->gap - traffic_stop_margin, true});
    }
    if (line.most && (orders.limit < 0.0f || *line.most < orders.limit)) orders.limit = *line.most;
    orders.gently = line.gently;
    return orders;
}

void platform_stop_orders(const Train& train, const Dispatcher& dispatcher, const float wait, TrafficPlatformStops& state,
                          TrafficOrders& orders) {
    if (orders.hold || !train.network()) return;
    const auto id = train.id();
    const auto* progress = dispatcher.progress(id);
    const auto* route = dispatcher.route(id);
    if (!progress || !route || !progress->on_route || progress->finished) return;
    if (state.route != route || state.route_made != route->made) {
        state.route = route;
        state.route_made = route->made;
        state.passes = platform_passes(*train.network(), *route);
        state.next = 0;
        state.wait_left = -1.0f;
    }
    constexpr double margin = 5.0, shortest = 30.0;
    const double head = progress->head;
    // Behind it (or too short to be a platform): passed.
    while (state.next < state.passes.size()) {
        const auto& p = state.passes[state.next];
        if (p.length < shortest || p.leg < progress->leg || (p.leg == progress->leg && p.far - margin < head - 2.0)) {
            ++state.next;
            state.wait_left = -1.0f;
            continue;
        }
        break;
    }
    if (state.next >= state.passes.size() || state.passes[state.next].leg != progress->leg) return;
    const double to_stop = state.passes[state.next].far - margin - head;
    orders.targets.push_back({0.0f, to_stop});
    if (to_stop < 15.0 && std::abs(train.speed()) < 0.05) {
        if (state.wait_left < 0.0f) state.wait_left = wait;
        state.wait_left -= static_cast<float>(train_step);
        orders.hold = true;
        if (state.wait_left <= 0.0f) {
            ++state.next;
            state.wait_left = -1.0f;
            orders.hold = false;
        }
    }
}

TrafficSettings default_traffic_settings(const Train& train, const float route_limit) {
    TrafficSettings settings;
    float top = 0.0f;
    for (const auto& car : train.cars()) {
        if (!car.definition || !car.definition->engine) continue;
        const float v = car.definition->engine->max_velocity;
        if (v > 0.0f && (top <= 0.0f || v < top)) top = v;
    }
    if (top <= 0.0f) top = route_limit > 0.0f ? route_limit : 33.0f;
    settings.max_speed = top;
    settings.acceleration = 0.4f;
    settings.deceleration = 0.5f;
    settings.route_limit = route_limit;
    return settings;
}

} // namespace openrts::simulation

// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/server/freight_maker.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <queue>
#include <set>
#include <utility>

#include <openrts/core/virtual_path.hpp>
#include <openrts/industry/destinations.hpp>
#include <openrts/simulation/cargo.hpp>

namespace openrts::server {

namespace {

using Summary = ServerRoute::ConsistSummary;
using Vehicle = ServerRoute::Vehicle;

constexpr double coupling_room = 10.0;      // m of the track left free past the train
constexpr double shunted_part = 3000.0;     // m: the last of the way, where a shunter takes the cars over
constexpr double unwired_most = 300.0;      // m without a wire on the way an electric engine still runs
constexpr float smallest_engine = 50.0f;    // t: less is a draisine
constexpr float freight_speed = 121.0f / 3.6f; // m/s: a freight engine's top speed is no higher
constexpr double hold_back = 11.0;          // N/kN: the train's resistance on a hill of 8 per mille
constexpr double adhesion = 0.25;
constexpr double power_per_t = 500.0;       // W: 60 km/h on the level
constexpr double far_stronger = 2.5;        // times the least engine that pulls it
constexpr double load_per_tare = 2.5;       // the load of a car whose file gives no limit, by its own mass: a freight car's 60-70 t on 23-27
constexpr std::size_t cars_wanted = 5;

// The way along the track from a place to the nearest of some spots,
// whatever way the switches lie.
struct WayPiece {
    std::uint32_t node{};
    double from{}, to{};
};
std::vector<WayPiece> way_to(const simulation::TrackNetwork& network, const industry::TrackPlace& from, const std::vector<industry::TrackPlace>& spots) {
    const auto count = static_cast<std::uint32_t>(network.node_count());
    const auto vector = [&](const std::uint32_t n) {
        const auto* node = network.node(n);
        return node && node->kind == formats::TrackNodeKind::vector && node->pins.size() >= 2 ? node : nullptr;
    };
    const auto* first = vector(from.node);
    if (!first) return {};
    // An end of a vector node: its joint with others.
    const auto joint = [&](const std::uint32_t n, const std::size_t pin) {
        const auto other = network.node(n)->pins[pin].node;
        return vector(other) ? count + (std::min)(n, other) : other;
    };
    std::multimap<std::uint32_t, std::uint32_t> at;
    for (std::uint32_t n = 1; n < count; ++n) {
        if (!vector(n)) continue;
        at.emplace(joint(n, 0), n);
        if (joint(n, 1) != joint(n, 0)) at.emplace(joint(n, 1), n);
    }
    struct Reached {
        double cost{};
        std::uint32_t before{}; // the joint before
        WayPiece piece;
    };
    std::map<std::uint32_t, Reached> reached;
    using State = std::pair<double, std::uint32_t>;
    std::priority_queue<State, std::vector<State>, std::greater<>> queue;
    const auto reach = [&](const std::uint32_t to, const Reached& r) {
        const auto it = reached.find(to);
        if (it != reached.end() && it->second.cost <= r.cost) return;
        reached[to] = r;
        queue.push({r.cost, to});
    };
    constexpr std::uint32_t start = 0xFFFFFFFFu;
    reach(joint(from.node, 0), {from.offset, start, {from.node, from.offset, 0.0}});
    reach(joint(from.node, 1), {first->length - from.offset, start, {from.node, from.offset, first->length}});
    // The nearest spot: on the first node itself, or from one of the joints
    // of its node.
    double best = -1.0;
    std::uint32_t best_joint = start;
    WayPiece last;
    const auto offer = [&](const double cost, const std::uint32_t before, const WayPiece& piece) {
        if (best >= 0.0 && cost >= best) return;
        best = cost;
        best_joint = before;
        last = piece;
    };
    for (const auto& s : spots)
        if (s.node == from.node) offer(std::abs(s.offset - from.offset), start, {s.node, from.offset, s.offset});
    std::set<std::uint32_t> done;
    while (!queue.empty()) {
        const auto [cost, here] = queue.top();
        queue.pop();
        if (best >= 0.0 && cost >= best) break;
        if (!done.insert(here).second) continue;
        const auto [a, b] = at.equal_range(here);
        for (auto it = a; it != b; ++it) {
            const auto n = it->second;
            const double length = network.node(n)->length;
            for (const std::size_t pin : {std::size_t{0}, std::size_t{1}}) {
                if (joint(n, pin) != here) continue;
                const double enter = pin == 0 ? 0.0 : length;
                for (const auto& s : spots)
                    if (s.node == n) offer(cost + std::abs(s.offset - enter), here, {n, enter, s.offset});
                reach(joint(n, 1 - pin), {cost + length, here, {n, enter, length - enter}});
            }
        }
    }
    if (best < 0.0) return {};
    std::vector<WayPiece> out{last};
    for (auto j = best_joint; j != start;) {
        const auto& r = reached.at(j);
        out.push_back(r.piece);
        j = r.before;
    }
    std::reverse(out.begin(), out.end());
    return out;
}

// What the line gives along a way: the kinds of current on it, whether it
// is there at the start, and the longest stretch without a wire short of
// where the cars are shunted.
struct WayLine {
    bool wired_start = false;
    std::vector<simulation::LineSupply> supplies;
    double unwired{};
};
WayLine line_along(const FreightLine& line, const std::vector<WayPiece>& way) {
    WayLine out;
    double length = 0.0;
    for (const auto& piece : way) length += std::abs(piece.to - piece.from);
    double done = 0.0, bare = 0.0;
    bool started = false;
    const auto add = [&](const simulation::LineSupply& s) {
        const bool known = std::any_of(out.supplies.begin(), out.supplies.end(), [&](const simulation::LineSupply& k) {
            return k.frequency == s.frequency && k.voltage == s.voltage;
        });
        if (!known) out.supplies.push_back(s);
    };
    const auto pass = [&](const double metres, const FreightLine::Piece* piece) {
        const bool wire = piece && piece->wire;
        if (!started && metres > 0.01) {
            started = true;
            out.wired_start = piece && piece->live;
        }
        if (piece && piece->live) add(*piece->live);
        const double counted = (std::min)(metres, (std::max)(0.0, length - shunted_part - done));
        bare = wire ? 0.0 : bare + counted;
        out.unwired = (std::max)(out.unwired, bare);
        done += metres;
    };
    for (const auto& piece : way) {
        static const std::vector<FreightLine::Piece> none;
        const auto& along = piece.node < line.nodes.size() ? line.nodes[piece.node] : none;
        const double low = (std::min)(piece.from, piece.to), high = (std::max)(piece.from, piece.to);
        std::vector<std::pair<double, const FreightLine::Piece*>> parts;
        for (const auto& p : along) {
            const double metres = (std::min)(high, p.to) - (std::max)(low, p.from);
            if (metres > 0.0) parts.emplace_back(metres, &p);
        }
        if (piece.to < piece.from) std::reverse(parts.begin(), parts.end());
        if (parts.empty()) pass(high - low, nullptr);
        for (const auto& [metres, p] : parts) pass(metres, p);
    }
    return out;
}

struct Engine {
    const Summary* consist = nullptr;
    bool electric = false;
    double power{};  // W; 0: its files give none
    double pulls{};  // t, itself included, by its adhesion and force
    bool freight = false; // by its top speed
};

// The engines of the stock that may head a freight train: one, or several
// of one kind.
std::vector<Engine> engines_of(const FreightStock& stock) {
    std::vector<Engine> out;
    for (const auto& c : *stock.consists) {
        if (!c.locomotive || c.passenger || c.mass < smallest_engine || c.cars.empty()) continue;
        const auto& first = (*stock.vehicles)[c.cars.front()];
        Engine e{.consist = &c, .electric = first.kind == formats::EngineKind::electric, .freight = first.top_speed <= freight_speed};
        double force = 0.0;
        bool alike = true;
        for (const auto index : c.cars) {
            const auto& v = (*stock.vehicles)[index];
            alike = alike && v.kind == first.kind && std::abs(v.power - first.power) <= first.power * 0.05f &&
                    std::abs(v.top_speed - first.top_speed) <= 1.0f && std::abs(v.mass - first.mass) <= first.mass * 0.05f;
            const double holds = v.mass * 9810.0 * adhesion;
            force += v.force > 0.0f ? (std::min)(static_cast<double>(v.force), holds) : holds;
            e.power += v.power;
        }
        if (!alike || (first.kind != formats::EngineKind::electric && first.kind != formats::EngineKind::diesel)) continue;
        e.pulls = force / (9.81 * hold_back);
        if (e.power > 0.0) e.pulls = (std::min)(e.pulls, e.power / power_per_t);
        out.push_back(e);
    }
    return out;
}

} // namespace

FreightLine FreightLine::of(const simulation::Electrification& line, const simulation::TrackNetwork& network) {
    using Mode = simulation::Electrification::Mode;
    FreightLine out{.mode = line.mode()};
    if (out.mode == Mode::single_type) {
        const auto& type = line.data().types.supply_types.front();
        out.supply = {type.voltage, type.frequency};
    }
    if (out.mode != Mode::sections) return out;
    out.nodes.resize(network.node_count());
    for (std::uint32_t n = 1; n < network.node_count(); ++n) {
        const auto* node = network.node(n);
        if (!node || node->kind != formats::TrackNodeKind::vector) continue;
        for (const auto& s : line.stretches(n)) {
            Piece piece{.from = s.from, .to = s.to, .wire = s.state != simulation::LineState::no_wire};
            if (s.state == simulation::LineState::live && s.type) piece.live = simulation::LineSupply{s.type->voltage, s.type->frequency};
            out.nodes[n].push_back(piece);
        }
    }
    return out;
}

FreightAnswer make_freight(const FreightStock& stock, const industry::RouteIndustries& industries, const simulation::TrackNetwork& network,
                           const FreightOrder& order) {
    using Mode = simulation::Electrification::Mode;
    const auto& places = industries.industries;
    FreightAnswer answer;
    const auto none = [&](const NoFreight why) {
        answer.why = why;
        return answer;
    };
    if (places.empty()) return none(NoFreight::no_industries);
    std::optional<std::size_t> only;
    if (!order.industry.empty()) {
        only = places.find(order.industry);
        if (!only) return none(NoFreight::no_cars);
    }

    // Where a car goes: of the places that suit it best the one with the
    // fewest cars going there, then the nearer: the trains of a point spread
    // over the route. (The cars met later choose the nearest, choose().)
    const auto target = [&](const simulation::CarCargo& cargo) -> std::optional<industry::Suitable> {
        const auto action = industry::next_action(cargo, industries.kinds, industry::Action::none);
        if (action == industry::Action::none) return std::nullopt;
        const auto list = places.suitable(industry::car_spec(cargo, industries.kinds, industries.objects), action, order.from);
        const auto count = [&](const industry::Suitable& s) { return s.industry < order.going.size() ? order.going[s.industry] : 0u; };
        std::optional<industry::Suitable> best;
        for (const auto& s : list) { // by fit, then distance
            if (only ? s.industry != *only : s.fit == industry::Fit::other) continue;
            if (!best || (s.onward && !best->onward) || (s.onward == best->onward && s.fit == best->fit && count(s) < count(*best))) best = s;
        }
        return best;
    };
    const auto empty_car = [&](const Vehicle& v) {
        return simulation::CarCargo(simulation::CarCargo::wagon_type(industries.descriptions, v.name + ".wag", v.own_load), {v.width, v.height, v.length},
                                    v.pair_load, v.own_load);
    };
    std::map<std::uint32_t, std::optional<industry::Suitable>> empties; // by vehicle
    const auto empty_target = [&](const std::uint32_t index) -> const std::optional<industry::Suitable>& {
        const auto it = empties.find(index);
        if (it != empties.end()) return it->second;
        const auto& v = (*stock.vehicles)[index];
        return empties.emplace(index, v.engine ? std::nullopt : target(empty_car(v))).first->second;
    };

    // The freight consists with cars that suit; a few cars are taken only
    // where nothing gives more.
    const auto text = core::fold_case(order.consists);
    std::vector<const Summary*> many, few;
    bool any = false;
    for (const auto& c : *stock.consists) {
        if (!c.freight || c.passenger) continue;
        if (!text.empty() && core::fold_case(c.path).find(text) == std::string::npos && core::fold_case(c.name).find(text) == std::string::npos) continue;
        any = true;
        const auto suit = static_cast<std::size_t>(std::count_if(c.cars.begin(), c.cars.end(), [&](const std::uint32_t i) { return empty_target(i).has_value(); }));
        if (suit >= cars_wanted) many.push_back(&c);
        else if (suit > 0 || c.loaded) few.push_back(&c);
    }
    if (!any) return none(NoFreight::no_consists);
    if (many.empty() && few.empty()) return none(NoFreight::no_cars);
    std::mt19937 random(order.seed);
    std::shuffle(many.begin(), many.end(), random);
    std::shuffle(few.begin(), few.end(), random);
    many.insert(many.end(), few.begin(), few.end());

    const auto engines = engines_of(stock);
    std::map<std::size_t, WayLine> lines; // by industry
    answer.why = NoFreight::no_cars;
    const auto further = [&](const NoFreight why) { answer.why = (std::max)(answer.why, why); };
    for (const auto* rake : many) {
        const auto file = stock.load(rake->path);
        if (!file.ok() || file.entries.size() != rake->cars.size()) continue;
        // Its cars that have somewhere to go.
        struct Car {
            const formats::ConsistEntry* entry = nullptr;
            industry::Suitable to;
            double length{}, mass{}, loaded{};
        };
        std::vector<Car> cars;
        std::map<std::size_t, std::size_t> votes;
        for (std::size_t i = 0; i < file.entries.size(); ++i) {
            const auto& v = (*stock.vehicles)[rake->cars[i]];
            if (v.engine) continue;
            auto cargo = empty_car(v);
            for (const auto& f : file.entries[i].freight) (void)cargo.take_consist_load(f, industries.kinds, industries.objects);
            const auto to = cargo.empty() ? empty_target(rake->cars[i]) : target(cargo);
            if (!to) continue;
            const double load = cargo.mass_over_file() / 1000.0;
            const double limit = cargo.mass_limit() > 0.0f ? cargo.mass_limit() / 1000.0 : v.mass * load_per_tare;
            cars.push_back({.entry = &file.entries[i],
                            .to = *to,
                            .length = v.length,
                            .mass = v.mass + load,
                            .loaded = v.mass + (cargo.empty() ? limit : load)});
            ++votes[to->industry];
        }
        if (cars.empty()) continue;
        // The engine runs where most of them go.
        const auto most = std::max_element(votes.begin(), votes.end(), [](const auto& a, const auto& b) { return a.second < b.second; })->first;
        if (order.line.mode == Mode::sections && !lines.contains(most)) lines[most] = line_along(order.line, way_to(network, order.from, places.all()[most].spots));
        const auto runs = [&](const Engine& e) {
            if (!e.electric) return true;
            const auto on = [&](const simulation::LineSupply& s) {
                return std::all_of(e.consist->electric.begin(), e.consist->electric.end(),
                                   [&](const std::vector<formats::LineVoltageRange>& ranges) { return simulation::Electrification::works_on(ranges, s); });
            };
            switch (order.line.mode) {
            case Mode::none: return false;
            case Mode::by_engine: return true;
            case Mode::single_type: return on(order.line.supply);
            case Mode::sections: {
                const auto& w = lines.at(most);
                return w.wired_start && w.unwired <= unwired_most && std::all_of(w.supplies.begin(), w.supplies.end(), on);
            }
            }
            return false;
        };
        // How many of the cars an engine takes, from the first.
        const auto takes = [&](const Engine& e) {
            double length = e.consist->length + coupling_room, mass = e.consist->mass;
            std::size_t n = 0;
            for (const auto& c : cars) {
                length += c.length;
                mass += c.loaded;
                if (length > order.room || mass > e.pulls) break;
                ++n;
            }
            return n;
        };
        // A freight engine before a faster one, an electric one where there
        // is a line for it; of those that take the most cars any but one far
        // too strong for them.
        std::vector<std::pair<const Engine*, std::size_t>> fit;
        bool some_run = false, short_track = false;
        for (const bool freight : {true, false}) {
            for (const bool electric : {true, false}) {
                if (!fit.empty()) break;
                for (const auto& e : engines) {
                    if (e.electric != electric || e.freight != freight || !runs(e)) continue;
                    some_run = true;
                    if (const auto n = takes(e); n > 0) fit.emplace_back(&e, n);
                    else short_track = short_track || e.consist->length + coupling_room + cars.front().length > order.room;
                }
            }
        }
        if (fit.empty()) {
            further(some_run && short_track ? NoFreight::no_room : NoFreight::no_engine);
            continue;
        }
        const auto best = std::max_element(fit.begin(), fit.end(), [](const auto& a, const auto& b) { return a.second < b.second; })->second;
        std::erase_if(fit, [&](const auto& f) { return f.second < best; });
        double least = 0.0;
        for (const auto& [e, _] : fit)
            if (e->power > 0.0 && (least == 0.0 || e->power < least)) least = e->power;
        if (least > 0.0) std::erase_if(fit, [&](const auto& f) { return f.first->power > least * far_stronger; });
        const auto& engine = *fit[std::uniform_int_distribution<std::size_t>(0, fit.size() - 1)(random)].first;
        const auto head = stock.load(engine.consist->path);
        if (!head.ok() || head.entries.empty()) continue;

        FreightTrain train{.entries = head.entries, .max_velocity = head.max_velocity, .cars = rake->name, .engine = engine.consist->name,
                           .length = engine.consist->length, .mass = engine.consist->mass};
        if (file.max_velocity > 0.0f && (train.max_velocity <= 0.0f || file.max_velocity < train.max_velocity)) train.max_velocity = file.max_velocity;
        train.destinations.resize(train.entries.size());
        for (std::size_t i = 0; i < best; ++i) {
            const auto& c = cars[i];
            train.entries.push_back(*c.entry);
            train.destinations.push_back(industry::destination_line({.action = c.to.action, .industry = places.all()[c.to.industry].key}));
            train.length += c.length;
            train.mass += c.mass;
        }
        answer.train = std::move(train);
        answer.why = NoFreight::none;
        return answer;
    }
    return answer;
}

} // namespace openrts::server

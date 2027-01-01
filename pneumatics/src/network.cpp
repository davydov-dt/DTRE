// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/pneumatics/network.hpp>

#include <algorithm>
#include <cmath>
#include <numeric>
#include <stdexcept>
#include <utility>

namespace openrts::pneumatics {
namespace {

// A node's mass never goes below this share of what it holds at 1 Pa (a
// guard; a test wants it never reached).
constexpr double mass_floor_pressure = 1.0;

// Solves `matrix` (n × n, row-major) · x = `rhs` in place by Gaussian
// elimination with partial pivoting; x in `rhs`. False if singular.
bool solve_dense(std::vector<double>& matrix, std::vector<double>& rhs, const std::size_t n) {
    for (std::size_t col = 0; col < n; ++col) {
        std::size_t pivot = col;
        double best = std::abs(matrix[col * n + col]);
        for (std::size_t row = col + 1; row < n; ++row) {
            const double v = std::abs(matrix[row * n + col]);
            if (v > best) best = v, pivot = row;
        }
        if (best < 1e-300) return false;
        if (pivot != col) {
            for (std::size_t k = 0; k < n; ++k) std::swap(matrix[col * n + k], matrix[pivot * n + k]);
            std::swap(rhs[col], rhs[pivot]);
        }
        const double inv = 1.0 / matrix[col * n + col];
        for (std::size_t row = col + 1; row < n; ++row) {
            const double factor = matrix[row * n + col] * inv;
            if (factor == 0.0) continue;
            for (std::size_t k = col; k < n; ++k) matrix[row * n + k] -= factor * matrix[col * n + k];
            rhs[row] -= factor * rhs[col];
        }
    }
    for (std::size_t i = n; i-- > 0;) {
        double sum = rhs[i];
        for (std::size_t k = i + 1; k < n; ++k) sum -= matrix[i * n + k] * rhs[k];
        rhs[i] = sum / matrix[i * n + i];
    }
    return true;
}

} // namespace

Network::Network(const Gas gas, const NetworkSettings settings) : gas_(gas), settings_(settings) {}

NodeId Network::add_volume(const double volume, const double pressure, const Thermal thermal) {
    if (!(volume > 0.0)) throw std::invalid_argument("pneumatics: a volume must be above 0");
    Node node;
    node.volume = volume;
    node.thermal = thermal;
    node.temperature = thermal.wall;
    node.rt_v = gas_.r * node.temperature / volume;
    node.mass = pressure / node.rt_v;
    nodes_.push_back(node);
    any_thermal_ = any_thermal_ || !thermal.isothermal;
    dirty_ = true;
    wake();
    return static_cast<NodeId>(nodes_.size() - 1);
}

NodeId Network::add_atmosphere(const double pressure, const double temperature) {
    Node node;
    node.boundary = true;
    node.boundary_pressure = pressure;
    node.temperature = temperature;
    node.thermal.wall = temperature;
    nodes_.push_back(node);
    dirty_ = true;
    wake();
    return static_cast<NodeId>(nodes_.size() - 1);
}

void Network::add_dead_volume(const NodeId id, const double volume) {
    auto& node = nodes_.at(id);
    if (node.boundary || volume <= 0.0) return;
    const double pressure = node_pressure(node);
    const double before = node.mass;
    node.volume += volume;
    node.rt_v = gas_.r * node.temperature / node.volume;
    node.mass = pressure / node.rt_v;
    boundary_mass_ -= node.mass - before;
    wake();
}

LinkId Network::add_orifice(const NodeId a, const NodeId b, const OrificeDef& def, const double opening) {
    if (a >= nodes_.size() || b >= nodes_.size() || a == b) throw std::invalid_argument("pneumatics: an orifice's nodes");
    Link link;
    link.kind = LinkKind::orifice;
    link.a = a;
    link.b = b;
    link.orifice = def;
    link.opening = std::clamp(opening, 0.0, 1.0);
    links_.push_back(std::move(link));
    dirty_ = true;
    wake();
    return static_cast<LinkId>(links_.size() - 1);
}

LinkId Network::add_line(const NodeId a, const NodeId b, LineDef def) {
    if (a >= nodes_.size() || b >= nodes_.size() || a == b) throw std::invalid_argument("pneumatics: a line's nodes");
    if (def.segments.empty()) throw std::invalid_argument("pneumatics: a line without segments");
    Link link;
    link.kind = LinkKind::line;
    link.a = a;
    link.b = b;
    for (const auto& segment : def.segments) {
        if (!(segment.length > 0.0) || !(segment.diameter > 0.0)) throw std::invalid_argument("pneumatics: a segment's length and bore");
        link.inertance += segment.length / circle_area(segment.diameter);
        link.roughness.push_back(roughness_term(segment.roughness / segment.diameter));
    }
    if (def.loss_area <= 0.0) def.loss_area = circle_area(def.segments.front().diameter);
    link.line = std::move(def);
    links_.push_back(std::move(link));
    dirty_ = true;
    wake();
    return static_cast<LinkId>(links_.size() - 1);
}

Pipe Network::add_pipe(const PipeDef& def, const double pressure, const double temperature) {
    if (!(def.length > 0.0) || !(def.diameter > 0.0) || !(def.cell > 0.0)) throw std::invalid_argument("pneumatics: a pipe's size");
    Pipe pipe;
    const auto cells = static_cast<std::size_t>((std::max)(1.0, std::round(def.length / def.cell)));
    pipe.cell_length = def.length / static_cast<double>(cells);
    pipe.diameter = def.diameter;
    pipe.roughness = def.roughness;
    const double area = circle_area(def.diameter);
    for (std::size_t i = 0; i < cells; ++i) {
        pipe.cells.push_back(add_volume(area * pipe.cell_length, pressure, Thermal{.isothermal = true, .wall = temperature}));
        nodes_.back().area = area;
    }
    for (std::size_t i = 0; i + 1 < cells; ++i)
        pipe.faces.push_back(add_line(pipe.cells[i], pipe.cells[i + 1], LineDef{.segments = {{pipe.cell_length, def.diameter, def.roughness}}}));
    return pipe;
}

LinkId Network::join_pipes(const Pipe& a, const bool a_end, const Pipe& b, const bool b_end, const std::vector<Segment>& between,
                           const double loss) {
    const NodeId from = a_end ? a.cells.back() : a.cells.front();
    const NodeId to = b_end ? b.cells.back() : b.cells.front();
    LineDef def;
    def.segments.push_back({0.5 * a.cell_length, a.diameter, a.roughness});
    double extra = 0.0;
    for (const auto& segment : between) {
        def.segments.push_back(segment);
        extra += circle_area(segment.diameter) * segment.length;
    }
    def.segments.push_back({0.5 * b.cell_length, b.diameter, b.roughness});
    def.loss = loss;
    if (extra > 0.0) {
        add_dead_volume(from, 0.5 * extra);
        add_dead_volume(to, 0.5 * extra);
    }
    return add_line(from, to, std::move(def));
}

PistonId Network::add_piston(const PistonDef& def, const double position) {
    for (const auto& face : def.faces)
        if (face.node >= nodes_.size()) throw std::invalid_argument("pneumatics: a piston's face on no node");
    if (!(def.max > def.min)) throw std::invalid_argument("pneumatics: a piston's stops");
    if (def.mass <= 0.0 && !(def.damping > 0.0)) throw std::invalid_argument("pneumatics: a massless piston needs damping");
    Piston piston;
    piston.def = def;
    piston.x = std::clamp(position, def.min, def.max);
    take_springs(piston);
    pistons_.push_back(std::move(piston));
    wake();
    return static_cast<PistonId>(pistons_.size() - 1);
}

void Network::bind_volume(const NodeId node, const PistonId piston, const double area) {
    auto& n = nodes_.at(node);
    if (n.boundary) throw std::invalid_argument("pneumatics: a boundary cannot follow a piston");
    const double x = pistons_.at(piston).x;
    pistons_[piston].bound.push_back(static_cast<std::uint32_t>(bindings_.size()));
    bindings_.push_back({.node = node, .piston = piston, .area = area, .base = n.volume - area * x});
    wake();
}

LinkId Network::add_valve(const NodeId a, const NodeId b, const OrificeDef& port, const PistonId piston, const double offset,
                          const double gain, const double sign, const PistonId relative) {
    if (piston >= pistons_.size()) throw std::invalid_argument("pneumatics: a valve's piston");
    if (relative != no_piston && (relative >= pistons_.size() || relative == piston))
        throw std::invalid_argument("pneumatics: a valve's second piston");
    const auto id = add_orifice(a, b, port, 0.0);
    pistons_[piston].valves.push_back(id);
    if (relative != no_piston) pistons_[relative].valves.push_back(id);
    auto& link = links_[id];
    link.driver = Driver::piston;
    link.by = piston;
    link.rel = relative;
    link.offset = offset;
    link.gain = gain;
    link.sign = sign;
    return id;
}

LinkId Network::add_poppet(const NodeId a, const NodeId b, const double port, const double seat, const PistonId piston, const double offset,
                           const double sign, const double cd, const PistonId relative) {
    return add_valve(a, b, OrificeDef::bore(port, cd), piston, offset, pi * seat / circle_area(port), sign, relative);
}

void Network::add_contact(const PistonId pusher, const PistonId pushed, const double gap) {
    if (pusher >= pistons_.size() || pushed >= pistons_.size() || pusher == pushed)
        throw std::invalid_argument("pneumatics: a contact's pistons");
    contacts_.push_back({.pusher = pusher, .pushed = pushed, .gap = gap});
    wake();
}

void Network::set_springs(const PistonId piston, std::vector<Spring> springs) {
    auto& p = pistons_.at(piston);
    p.def.springs = std::move(springs);
    take_springs(p);
    wake();
}

void Network::set_preload(const PistonId piston, const double preload) {
    pistons_.at(piston).def.preload = preload;
    wake();
}

SelectorId Network::add_selector(const std::uint32_t positions, const std::uint32_t position) {
    if (positions == 0) throw std::invalid_argument("pneumatics: a selector without positions");
    selectors_.push_back({.positions = positions, .position = (std::min)(position, positions - 1)});
    wake();
    return static_cast<SelectorId>(selectors_.size() - 1);
}

LinkId Network::add_channel(const NodeId a, const NodeId b, const OrificeDef& def, const SelectorId selector, std::vector<double> openings) {
    if (selector >= selectors_.size() || openings.size() != selectors_[selector].positions)
        throw std::invalid_argument("pneumatics: a channel's openings, one a position");
    const auto id = add_orifice(a, b, def, 0.0);
    auto& link = links_[id];
    link.driver = Driver::selector;
    link.by = selector;
    link.openings = std::move(openings);
    link.opening = std::clamp(link.openings[selectors_[selector].position], 0.0, 1.0);
    return id;
}

void Network::set_position(const SelectorId selector, const std::uint32_t position) {
    auto& s = selectors_.at(selector);
    const auto value = (std::min)(position, s.positions - 1);
    if (value == s.position) return;
    s.position = value;
    wake();
}

LinkId Network::add_check_valve(const NodeId a, const NodeId b, const OrificeDef& def, const double cracking, const double band) {
    const auto id = add_orifice(a, b, def, 0.0);
    auto& link = links_[id];
    link.driver = Driver::check;
    link.cracking = cracking;
    link.band = (std::max)(band, 1.0);
    return id;
}

double Network::piston_position(const PistonId piston) const { return pistons_.at(piston).x; }
double Network::piston_velocity(const PistonId piston) const { return pistons_.at(piston).v; }
double Network::piston_force(const PistonId piston) const { return pistons_.at(piston).force; }
std::uint32_t Network::position(const SelectorId selector) const { return selectors_.at(selector).position; }

void Network::set_opening(const LinkId id, const double opening) {
    auto& link = links_.at(id);
    const double value = link.kind == LinkKind::orifice ? std::clamp(opening, 0.0, 1.0) : (opening > 0.0 ? 1.0 : 0.0);
    if (value == link.opening) return;
    link.opening = value;
    if (link.kind == LinkKind::line && value == 0.0) link.flow = 0.0;
    wake();
}

void Network::set_obstruction(const LinkId id, const double resistance, const double flow) {
    auto& link = links_.at(id);
    if (link.kind != LinkKind::line) throw std::invalid_argument("pneumatics: an obstruction on a line only");
    const double r = (std::max)(resistance, 0.0), q0 = (std::max)(flow, 0.0);
    if (r == link.line.obstruction && q0 == link.line.obstruction_flow) return;
    link.line.obstruction = r;
    link.line.obstruction_flow = q0;
    wake();
}

void Network::set_pressure(const NodeId id, const double pressure) {
    auto& node = nodes_.at(id);
    if (node.boundary) {
        node.boundary_pressure = pressure;
    } else {
        const double before = node.mass;
        node.mass = pressure / node.rt_v;
        boundary_mass_ -= node.mass - before;
    }
    wake();
}

void Network::wake() noexcept {
    asleep_ = false;
    quiet_ = 0.0;
}

double Network::node_pressure(const Node& node) const noexcept { return node.boundary ? node.boundary_pressure : node.mass * node.rt_v; }

double Network::pressure(const NodeId node) const { return node_pressure(nodes_.at(node)); }
double Network::temperature(const NodeId node) const { return nodes_.at(node).temperature; }
double Network::mass(const NodeId node) const { return nodes_.at(node).boundary ? 0.0 : nodes_.at(node).mass; }
double Network::volume(const NodeId node) const { return nodes_.at(node).volume; }
bool Network::boundary(const NodeId node) const { return nodes_.at(node).boundary; }
double Network::density(const NodeId id) const {
    const auto& node = nodes_.at(id);
    return node.boundary ? node.boundary_pressure / (gas_.r * node.temperature) : node.mass / node.volume;
}
double Network::flow(const LinkId link) const { return links_.at(link).flow; }
double Network::opening(const LinkId link) const { return links_.at(link).opening; }

double Network::air_mass() const {
    double sum = 0.0;
    for (const auto& node : nodes_)
        if (!node.boundary) sum += node.mass;
    return sum;
}

void Network::rebuild() {
    // Groups: the nodes joined by orifices (a boundary joins none); a node
    // with only boundaries' orifices is a group of its own.
    const std::size_t n = nodes_.size();
    std::vector<std::size_t> parent(n);
    std::iota(parent.begin(), parent.end(), std::size_t{0});
    const auto find = [&parent](std::size_t x) {
        while (parent[x] != x) x = parent[x] = parent[parent[x]];
        return x;
    };
    std::vector<bool> in_group(n, false);
    for (const auto& link : links_) {
        if (link.kind != LinkKind::orifice) continue;
        const bool a = !nodes_[link.a].boundary, b = !nodes_[link.b].boundary;
        if (a) in_group[link.a] = true;
        if (b) in_group[link.b] = true;
        if (a && b) {
            const auto ra = find(link.a), rb = find(link.b);
            if (ra != rb) parent[(std::max)(ra, rb)] = (std::min)(ra, rb);
        }
    }
    lines_.clear();
    driven_.clear();
    for (std::size_t l = 0; l < links_.size(); ++l) {
        if (links_[l].kind == LinkKind::line) lines_.push_back(static_cast<LinkId>(l));
        if (links_[l].driver != Driver::none) driven_.push_back(static_cast<LinkId>(l));
    }
    groups_.clear();
    slot_.assign(n, -1);
    std::vector<std::int32_t> group_of(n, -1);
    for (std::size_t i = 0; i < n; ++i) {
        if (!in_group[i]) continue;
        const auto root = find(i);
        if (group_of[root] < 0) {
            group_of[root] = static_cast<std::int32_t>(groups_.size());
            groups_.emplace_back();
        }
        auto& group = groups_[static_cast<std::size_t>(group_of[root])];
        slot_[i] = static_cast<std::int32_t>(group.nodes.size());
        group.nodes.push_back(static_cast<NodeId>(i));
    }
    for (std::size_t l = 0; l < links_.size(); ++l) {
        const auto& link = links_[l];
        if (link.kind != LinkKind::orifice) continue;
        const NodeId inside = nodes_[link.a].boundary ? link.b : link.a;
        if (nodes_[inside].boundary) continue; // boundary to boundary: no air of ours
        groups_[static_cast<std::size_t>(group_of[find(inside)])].orifices.push_back(static_cast<LinkId>(l));
    }
    for (auto& group : groups_) {
        const auto k = group.nodes.size();
        group.matrix.assign(k * k, 0.0);
        group.rhs.assign(k, 0.0);
        group.slopes.assign(group.orifices.size(), {});
    }
    source_.assign(n, 0.0);
    divergence_.assign(n, 0.0);
    in_enthalpy_.assign(n, 0.0);
    out_flow_.assign(n, 0.0);
    mass_before_.assign(n, 0.0);
    tick_start_.assign(n, 0.0);
    dirty_ = false;
}

void Network::line_friction() {
    // Once a tick (the factor changes slowly): Δp = (laminar + turbulent·|q|)·q/ρ.
    for (const auto id : lines_) {
        auto& link = links_[id];
        link.laminar = 0.0;
        link.turbulent = 0.0;
        const double q = std::abs(link.flow);
        for (std::size_t s = 0; s < link.line.segments.size(); ++s) {
            const auto& segment = link.line.segments[s];
            const double area = circle_area(segment.diameter);
            if (gas_.viscosity <= 0.0) {
                // No viscosity (the tests): the fully rough limit, if any.
                if (segment.roughness > 0.0) {
                    const double x = -1.8 * std::log10(link.roughness[s]);
                    link.turbulent += segment.length / (2.0 * segment.diameter * area * area) / (x * x);
                }
                continue;
            }
            const double re = q * segment.diameter / (area * gas_.viscosity);
            if (re < 2300.0) {
                link.laminar += 32.0 * gas_.viscosity * segment.length / (area * segment.diameter * segment.diameter);
            } else {
                link.turbulent += darcy_factor_with(re, link.roughness[s]) * segment.length / (2.0 * segment.diameter * area * area);
            }
        }
        link.turbulent += link.line.loss / (2.0 * link.line.loss_area * link.line.loss_area);
        // The obstruction, R·q/(1 + |q|/q0) as a laminar share (the line's
        // drop is laminar·q/ρ).
        if (link.line.obstruction > 0.0) {
            const auto& a = nodes_[link.a];
            const auto& b = nodes_[link.b];
            const auto density = [&](const Node& node) {
                return node.boundary ? node.boundary_pressure / (gas_.r * node.temperature) : node.mass / node.volume;
            };
            const double rho = 0.5 * (density(a) + density(b));
            const double give = link.line.obstruction_flow > 0.0 ? 1.0 + q / link.line.obstruction_flow : 1.0;
            link.laminar += link.line.obstruction * rho / give;
        }
    }
}

double Network::courant_step() const {
    // A line's own oscillation: ω² = R·T·(2/V_a + 2/V_b)/I (a uniform
    // pipe's highest mode, 2c/Δx); explicit sub-steps keep ω·dt/2 ≤ the
    // Courant number. The explicit artificial viscosity narrows it by
    // α + sqrt(α² + 1) (waves and diffusion together, von Neumann).
    const double alpha = (std::max)(0.0, settings_.artificial_viscosity);
    const double narrowing = alpha + std::sqrt(alpha * alpha + 1.0);
    double step = 1e30;
    for (const auto id : lines_) {
        const auto& link = links_[id];
        if (link.opening <= 0.0) continue;
        const auto& a = nodes_[link.a];
        const auto& b = nodes_[link.b];
        const double stiffness = (a.boundary ? 0.0 : 2.0 / a.volume) + (b.boundary ? 0.0 : 2.0 / b.volume);
        if (stiffness <= 0.0) continue;
        const double temperature = 0.5 * (a.temperature + b.temperature);
        const double omega = std::sqrt(gas_.r * temperature * stiffness / link.inertance);
        const bool viscous = (!a.boundary && a.area > 0.0) || (!b.boundary && b.area > 0.0);
        step = (std::min)(step, settings_.courant * 2.0 / (omega * (viscous ? narrowing : 1.0)));
    }
    return step;
}

void Network::advance(const double tick) {
    if (tick <= 0.0) return;
    if (dirty_) rebuild();
    if (asleep_) {
        substeps_ = 0;
        return;
    }
    line_friction();
    const double cfl = courant_step();
    auto steps = static_cast<std::uint32_t>(std::ceil(tick / cfl - 1e-9));
    const auto accuracy =
        static_cast<std::uint32_t>(std::ceil(tick * last_rate_ / (std::max)(settings_.accuracy_pressure, 1.0) - 1e-9));
    const auto travel =
        static_cast<std::uint32_t>(std::ceil(tick * last_travel_ / (std::max)(settings_.piston_travel, 1e-6) - 1e-9));
    steps = (std::max)({steps, (std::min)((std::max)(accuracy, travel), settings_.most_accuracy_substeps), 1u});
    steps = (std::min)(steps, settings_.most_substeps);
    substeps_ = steps;
    for (std::size_t i = 0; i < nodes_.size(); ++i) tick_start_[i] = node_pressure(nodes_[i]);
    const double dt = tick / steps;
    for (std::uint32_t s = 0; s < steps; ++s) substep(dt);
    // The fastest pressure change and the quiet.
    double fastest = 0.0;
    for (std::size_t i = 0; i < nodes_.size(); ++i)
        if (!nodes_[i].boundary) fastest = (std::max)(fastest, std::abs(node_pressure(nodes_[i]) - tick_start_[i]));
    last_rate_ = fastest / tick;
    double strongest = 0.0;
    for (const auto& link : links_) strongest = (std::max)(strongest, std::abs(link.flow));
    // The pistons' travel (all of it: one going stop to stop each sub-step
    // ends the tick still), remembered a few ticks: a valve's loop, quiet at
    // the fine sub-steps, would start ringing again at one.
    double quickest = 0.0, travelled = 0.0;
    for (auto& piston : pistons_) {
        quickest = (std::max)(quickest, std::abs(piston.v));
        travelled = (std::max)(travelled, piston.travel / tick);
        piston.travel = 0.0;
    }
    last_travel_ = (std::max)(travelled, 0.5 * last_travel_);
    if (strongest < settings_.sleep_flow && fastest < settings_.sleep_pressure && quickest < settings_.sleep_speed) {
        quiet_ += tick;
        if (quiet_ >= settings_.sleep_after) {
            asleep_ = true;
            for (auto& link : links_) link.flow = 0.0;
            for (auto& piston : pistons_) piston.v = 0.0;
        }
    } else {
        quiet_ = 0.0;
    }
}

namespace {

// The springs' push towards −x at x, N, and their rate there, N/m: the
// springs engaged past their seats. A spring on its seat (x == from)
// pushes nothing until the piston presses into it: seat_holds.
double spring_force(const PistonDef& def, const double x) {
    double force = def.spring_rate * x + def.preload;
    for (const auto& spring : def.springs) {
        if (spring.below) {
            if (x < spring.from) force -= spring.preload + spring.rate * (spring.from - x);
        } else if (x > spring.from) {
            force += spring.preload + spring.rate * (x - spring.from);
        }
    }
    return force;
}
double spring_rate(const PistonDef& def, const double x) {
    double rate = def.spring_rate;
    for (const auto& spring : def.springs)
        if (spring.below ? x < spring.from : x > spring.from) rate += spring.rate;
    return rate;
}

} // namespace

// The springs' own preloads kept where the air loads one of them.
void Network::take_springs(Piston& piston) const {
    const auto& springs = piston.def.springs;
    bool loaded = false;
    for (const auto& spring : springs) {
        for (const auto& face : spring.load)
            if (face.node >= nodes_.size()) throw std::invalid_argument("pneumatics: a spring's load on no node");
        loaded = loaded || !spring.load.empty();
    }
    piston.own.clear();
    if (loaded)
        for (const auto& spring : springs) piston.own.push_back(spring.preload);
}

// Their preloads with the air's part at the pressures now.
void Network::press_springs(Piston& piston) const {
    for (std::size_t k = 0; k < piston.own.size(); ++k) {
        auto& spring = piston.def.springs[k];
        double preload = piston.own[k];
        for (const auto& face : spring.load) preload += face.area * node_pressure(nodes_[face.node]);
        spring.preload = (std::max)(preload, 0.0);
    }
}

PistonForces Network::piston_forces(const PistonId id) const {
    auto piston = pistons_.at(id);
    press_springs(piston);
    const auto& def = piston.def;
    PistonForces out;
    for (const auto& face : def.faces) out.air += face.area * node_pressure(nodes_[face.node]);
    out.springs = -spring_force(def, piston.x);
    const double raw = out.air + out.springs;
    // The seats it stands on hold what presses into them, up to their preloads.
    double hold_up = 0.0, hold_down = 0.0;
    for (const auto& spring : def.springs) {
        if (piston.x != spring.from) continue;
        (spring.below ? hold_down : hold_up) += spring.preload;
    }
    out.seats = raw > 0.0 ? -(std::min)(raw, hold_up) : (std::min)(-raw, hold_down);
    out.unbalanced = raw + out.seats;
    // Its stops hold whatever presses it into them.
    if ((piston.x <= def.min && out.unbalanced < 0.0) || (piston.x >= def.max && out.unbalanced > 0.0)) {
        out.seats -= out.unbalanced;
        out.unbalanced = 0.0;
    }
    out.static_friction = def.static_friction;
    out.sliding_friction = def.sliding_friction;
    out.min = def.min;
    out.max = def.max;
    out.moving = piston.moving;
    return out;
}

std::pair<NodeId, NodeId> Network::link_ends(const LinkId link) const {
    const auto& l = links_.at(link);
    return {l.a, l.b};
}

void Network::move_pistons(const double dt) {
    // A preloaded spring's seat is a stop until the force pressing into it
    // passes its preload: moving onto a seat the piston stops there (else a
    // sub-step's travel would jump past it on the force without the spring,
    // a diaphragm between two seats chattering from side to side).
    const auto seat = [](Piston& piston) {
        double nearest = piston.x;
        bool hit = false;
        for (const auto& spring : piston.def.springs) {
            if (spring.preload <= 0.0) continue;
            if (!spring.below && piston.from < spring.from && piston.x > spring.from && (!hit || spring.from < nearest))
                nearest = spring.from, hit = true;
            if (spring.below && piston.from > spring.from && piston.x < spring.from && (!hit || spring.from > nearest))
                nearest = spring.from, hit = true;
        }
        if (!hit) return false;
        piston.x = nearest;
        return true;
    };
    for (std::size_t index = 0; index < pistons_.size(); ++index) {
        auto& piston = pistons_[index];
        const auto& def = piston.def;
        if (!piston.own.empty()) press_springs(piston);
        piston.from = piston.x;
        double raw = -spring_force(def, piston.x);
        for (const auto& face : def.faces) raw += face.area * node_pressure(nodes_[face.node]);
        // The seats it stands on and what they hold.
        piston.hold_up = piston.hold_down = 0.0;
        double seat_rate_up = 0.0, seat_rate_down = 0.0;
        for (const auto& spring : def.springs) {
            if (piston.x != spring.from) continue;
            if (spring.below) {
                piston.hold_down += spring.preload;
                seat_rate_down += spring.rate;
            } else {
                piston.hold_up += spring.preload;
                seat_rate_up += spring.rate;
            }
        }
        piston.raw = raw;
        const double force = raw > 0.0 ? (std::max)(0.0, raw - piston.hold_up) : (std::min)(0.0, raw + piston.hold_down);
        piston.force = force;
        // The stiffness taken implicitly: the spring's and the gas's in the
        // volumes it moves, A_face·A_volume·γ·p/V (else a brake cylinder's
        // piston would ring at a tick of 0.05 s).
        double stiffness = spring_rate(def, piston.x) + (force > 0.0 ? seat_rate_up : force < 0.0 ? seat_rate_down : 0.0);
        for (const auto bound : piston.bound) {
            const auto& binding = bindings_[bound];
            const auto& node = nodes_[binding.node];
            const double gamma = node.thermal.isothermal ? 1.0 : gas_.kappa;
            for (const auto& face : def.faces)
                if (face.node == binding.node) stiffness += face.area * binding.area * gamma * node_pressure(node) / node.volume;
        }
        stiffness = (std::max)(stiffness, 0.0);
        // Its own valves, linearly implicit too: moving dx changes a valve's
        // flow by q(open)·gain·dx, and the pressures on its faces by that
        // flow over the sub-step. A relay on a small chamber (the brake
        // pipe's head cell) would otherwise slam its valve open and shut.
        if (!piston.valves.empty()) {
            const double rough = piston.moving || std::abs(force) > def.static_friction
                                     ? (force - std::copysign(def.sliding_friction, force)) / (def.damping + stiffness * dt)
                                     : 0.0;
            const double ahead = std::clamp(piston.x + rough * dt, def.min, def.max);
            double valves = 0.0;
            for (const auto id : piston.valves) {
                const auto& link = links_[id];
                // Its travel against the valve's other piston (held where it
                // stands): a relative valve's second piston closes it.
                const bool driver = link.by == index;
                const double other =
                    driver ? (link.rel == no_piston ? 0.0 : pistons_[link.rel].x) : pistons_[link.by].x;
                const double side = driver ? 1.0 : -1.0;
                const double now = (link.sign * side * (piston.x - other) - link.offset) * link.gain;
                const double then = (link.sign * side * (ahead - other) - link.offset) * link.gain;
                if ((std::max)(now, then) <= 0.0 || (std::min)(now, then) >= 1.0) continue;
                const auto& a = nodes_[link.a];
                const auto& b = nodes_[link.b];
                const double open =
                    orifice_flow(link.orifice, 1.0, node_pressure(a), a.temperature, node_pressure(b), b.temperature, gas_).flow;
                const double by_x = open * link.gain * link.sign * side; // kg/s a metre
                for (const auto& face : def.faces) {
                    if (face.node == link.a && !a.boundary) valves += face.area * a.rt_v * dt * by_x;
                    if (face.node == link.b && !b.boundary) valves -= face.area * b.rt_v * dt * by_x;
                }
            }
            stiffness += (std::max)(valves, 0.0);
        }
        piston.drag = def.damping + stiffness * dt;
        if (def.mass <= 0.0) {
            // Over-damped: stuck below its friction, else at (force −
            // sliding friction)/damping, the spring taken implicitly.
            const double threshold = piston.moving ? def.sliding_friction : def.static_friction;
            if (std::abs(force) <= threshold) {
                piston.v = 0.0;
                piston.moving = false;
            } else {
                const double drive = force - std::copysign(def.sliding_friction, force);
                piston.v = drive / piston.drag;
                piston.moving = true;
            }
        } else {
            // With a mass: semi-implicit Euler, Coulomb friction against the motion.
            if (piston.v == 0.0 && std::abs(force) <= def.static_friction) {
                piston.moving = false;
            } else {
                const double friction = piston.v != 0.0 ? std::copysign(def.sliding_friction, piston.v)
                                                        : std::copysign((std::min)(def.sliding_friction, std::abs(force)), force);
                const double before = piston.v;
                piston.v = (piston.v + dt * (force - friction) / def.mass) / (1.0 + dt * piston.drag / def.mass);
                if (before != 0.0 && piston.v * before < 0.0 && std::abs(force) <= def.static_friction) piston.v = 0.0;
                piston.moving = piston.v != 0.0;
            }
        }
        piston.x += piston.v * dt;
        if (seat(piston)) piston.v = 0.0, piston.moving = false;
        if (piston.x <= def.min) {
            piston.x = def.min;
            if (piston.v < 0.0) piston.v = 0.0, piston.moving = false;
        } else if (piston.x >= def.max) {
            piston.x = def.max;
            if (piston.v > 0.0) piston.v = 0.0, piston.moving = false;
        }
    }
    // The contacts: moved apart they would overlap, so they move as one
    // over-damped body this sub-step: the sum of their forces past their
    // seats, less their friction, over the sum of their drags, from where
    // the pushed one stood, the pusher at its gap behind it. Either way: the
    // pusher pushing, or the pushed one's spring pushing the pusher back.
    for (const auto& contact : contacts_) {
        auto& a = pistons_[contact.pusher];
        auto& b = pistons_[contact.pushed];
        if (a.x - b.x - contact.gap <= 0.0) continue;
        if (a.def.mass > 0.0 || b.def.mass > 0.0) {
            a.x = (std::max)(b.x + contact.gap, a.def.min);
            continue;
        }
        const double raw = a.raw + b.raw;
        const double force = raw > 0.0 ? (std::max)(0.0, raw - a.hold_up - b.hold_up) : (std::min)(0.0, raw + a.hold_down + b.hold_down);
        const bool moving = a.moving || b.moving;
        const double threshold =
            moving ? a.def.sliding_friction + b.def.sliding_friction : a.def.static_friction + b.def.static_friction;
        double v = 0.0;
        if (std::abs(force) > threshold)
            v = (force - std::copysign(a.def.sliding_friction + b.def.sliding_friction, force)) / (a.drag + b.drag);
        b.x = std::clamp(b.from + v * dt, b.def.min, b.def.max);
        seat(b);
        a.x = std::clamp(b.x + contact.gap, a.def.min, a.def.max);
        b.x = (std::max)(b.x, a.x - contact.gap);
        for (auto* piston : {&a, &b}) {
            piston->v = (piston->x - piston->from) / dt;
            piston->moving = piston->v != 0.0;
        }
    }
    for (auto& piston : pistons_) piston.travel += std::abs(piston.x - piston.from) / (piston.def.max - piston.def.min);
    // The volumes that follow them: the air kept; an adiabatic one does the
    // work p·dV.
    const double cv = gas_.cv();
    for (const auto& binding : bindings_) {
        auto& node = nodes_[binding.node];
        const double volume = (std::max)(1e-9, binding.base + binding.area * pistons_[binding.piston].x);
        if (volume == node.volume) continue;
        if (!node.thermal.isothermal && node.mass > 0.0) {
            const double p = node_pressure(node);
            node.temperature = (std::max)(1.0, node.temperature - p * (volume - node.volume) / (node.mass * cv));
        }
        node.volume = volume;
        node.rt_v = gas_.r * node.temperature / node.volume;
    }
}

void Network::drive_openings() {
    for (const auto id : driven_) {
        auto& link = links_[id];
        switch (link.driver) {
        case Driver::none:
            break;
        case Driver::piston: {
            double x = pistons_[link.by].x;
            if (link.rel != no_piston) x -= pistons_[link.rel].x;
            link.opening = std::clamp((link.sign * x - link.offset) * link.gain, 0.0, 1.0);
            break;
        }
        case Driver::selector:
            link.opening = std::clamp(link.openings[selectors_[link.by].position], 0.0, 1.0);
            break;
        case Driver::check:
            link.opening = std::clamp((node_pressure(nodes_[link.a]) - node_pressure(nodes_[link.b]) - link.cracking) / link.band, 0.0, 1.0);
            break;
        }
    }
}

void Network::substep(const double dt) {
    // 0. The pistons and what they drive.
    if (!pistons_.empty()) move_pistons(dt);
    drive_openings();
    std::fill(source_.begin(), source_.end(), 0.0);
    // The cells' line outflow − inflow before the lines move (the artificial
    // viscosity's).
    const double alpha = settings_.artificial_viscosity;
    if (alpha > 0.0) {
        std::fill(divergence_.begin(), divergence_.end(), 0.0);
        for (const auto id : lines_) {
            const auto& link = links_[id];
            divergence_[link.a] += link.flow;
            divergence_[link.b] -= link.flow;
        }
    }
    // 1. The lines: the pressure gradient and the artificial viscosity
    // explicitly, friction implicitly. (The viscosity's own share taken
    // implicitly with the neighbours' explicitly divided the pressure's push
    // too: the wave went at c/sqrt(1 + 2·α·Courant).)
    for (const auto id : lines_) {
        auto& link = links_[id];
        if (link.opening <= 0.0) {
            link.flow = 0.0;
            continue;
        }
        const auto& a = nodes_[link.a];
        const auto& b = nodes_[link.b];
        const double pa = node_pressure(a), pb = node_pressure(b);
        const double rho = 0.5 * ((a.boundary ? pa / (gas_.r * a.temperature) : a.mass / a.volume) +
                                  (b.boundary ? pb / (gas_.r * b.temperature) : b.mass / b.volume));
        const double resistance = rho > 0.0 ? (link.laminar + link.turbulent * std::abs(link.flow)) / rho : 0.0;
        double push = pa - pb;
        if (alpha > 0.0) {
            // Π = −α·c·divergence/A at either cell, as the flows stood.
            if (a.area > 0.0) push -= alpha * std::sqrt(gas_.r * a.temperature) / a.area * divergence_[link.a];
            if (b.area > 0.0) push += alpha * std::sqrt(gas_.r * b.temperature) / b.area * divergence_[link.b];
        }
        link.flow = (link.flow + dt / link.inertance * push) / (1.0 + dt * resistance / link.inertance);
        source_[link.a] -= link.flow;
        source_[link.b] += link.flow;
    }
    if (any_thermal_)
        for (std::size_t i = 0; i < nodes_.size(); ++i) mass_before_[i] = nodes_[i].mass;
    // 2. The groups joined by orifices, linearly implicit.
    for (auto& group : groups_) solve_group(group, dt);
    // 3. The lines' air.
    for (std::size_t i = 0; i < nodes_.size(); ++i) {
        auto& node = nodes_[i];
        if (node.boundary) {
            boundary_mass_ += dt * source_[i];
            continue;
        }
        node.mass += dt * source_[i];
        const double floor = mass_floor_pressure / node.rt_v;
        if (node.mass < floor) {
            boundary_mass_ -= floor - node.mass;
            node.mass = floor;
            ++floor_hits_;
        }
    }
    if (any_thermal_) update_temperatures(dt, mass_before_);
}

void Network::solve_group(Group& group, const double dt) {
    const std::size_t k = group.nodes.size();
    auto& m = group.matrix;
    auto& rhs = group.rhs;
    std::fill(m.begin(), m.end(), 0.0);
    for (std::size_t i = 0; i < k; ++i) {
        m[i * k + i] = 1.0;
        rhs[i] = dt * source_[group.nodes[i]];
    }
    // Node i: δm_i − dt·Σ s·(g_a·c_a·δm_a + g_b·c_b·δm_b) = dt·(S_i + Σ s·q),
    // s = −1 at an orifice's a, +1 at its b; c = dp/dm.
    for (std::size_t e = 0; e < group.orifices.size(); ++e) {
        const auto& link = links_[group.orifices[e]];
        const auto& a = nodes_[link.a];
        const auto& b = nodes_[link.b];
        auto slope = orifice_flow(link.orifice, link.opening, node_pressure(a), a.temperature, node_pressure(b), b.temperature, gas_);
        // The slopes at least the secant's (q / (p_a − p_b)): a choked
        // flow's tangent does not see the downstream side rise, and one
        // Newton step would carry a small chamber past the equal pressure.
        // With them backward Euler cannot cross it; at the fixed point the
        // flow is the law's.
        if (const double gap = node_pressure(a) - node_pressure(b); gap != 0.0) {
            const double secant = slope.flow / gap;
            slope.by_a = (std::max)(slope.by_a, secant);
            slope.by_b = (std::min)(slope.by_b, -secant);
        }
        group.slopes[e] = slope;
        const std::int32_t ia = a.boundary ? -1 : slot_[link.a];
        const std::int32_t ib = b.boundary ? -1 : slot_[link.b];
        const double ga = a.boundary ? 0.0 : slope.by_a * a.rt_v;
        const double gb = b.boundary ? 0.0 : slope.by_b * b.rt_v;
        if (ia >= 0) {
            const auto r = static_cast<std::size_t>(ia);
            rhs[r] -= dt * slope.flow;
            m[r * k + r] += dt * ga;
            if (ib >= 0) m[r * k + static_cast<std::size_t>(ib)] += dt * gb;
        }
        if (ib >= 0) {
            const auto r = static_cast<std::size_t>(ib);
            rhs[r] += dt * slope.flow;
            m[r * k + r] -= dt * gb;
            if (ia >= 0) m[r * k + static_cast<std::size_t>(ia)] -= dt * ga;
        }
    }
    if (!solve_dense(m, rhs, k)) std::fill(rhs.begin(), rhs.end(), 0.0);
    // Each orifice's flow at the new pressures (linearised), taken from one
    // side and given to the other.
    for (std::size_t e = 0; e < group.orifices.size(); ++e) {
        auto& link = links_[group.orifices[e]];
        auto& a = nodes_[link.a];
        auto& b = nodes_[link.b];
        const auto& slope = group.slopes[e];
        double q = slope.flow;
        if (!a.boundary) q += slope.by_a * a.rt_v * rhs[static_cast<std::size_t>(slot_[link.a])];
        if (!b.boundary) q += slope.by_b * b.rt_v * rhs[static_cast<std::size_t>(slot_[link.b])];
        link.flow = q;
        if (a.boundary) boundary_mass_ -= dt * q;
        else a.mass -= dt * q;
        if (b.boundary) boundary_mass_ += dt * q;
        else b.mass += dt * q;
    }
}

void Network::update_temperatures(const double dt, const std::vector<double>& mass_before) {
    // Energy for the volumes that are not isothermal: air in at its
    // source's temperature, out at the volume's own (implicit in it), heat
    // from the wall; then dp/dm follows the temperature.
    std::fill(in_enthalpy_.begin(), in_enthalpy_.end(), 0.0);
    std::fill(out_flow_.begin(), out_flow_.end(), 0.0);
    const double cp = gas_.cp(), cv = gas_.cv();
    for (const auto& link : links_) {
        const double q = link.flow;
        if (q == 0.0) continue;
        const NodeId from = q > 0.0 ? link.a : link.b;
        const NodeId to = q > 0.0 ? link.b : link.a;
        const double amount = std::abs(q);
        out_flow_[from] += amount;
        in_enthalpy_[to] += amount * cp * nodes_[from].temperature;
    }
    for (std::size_t i = 0; i < nodes_.size(); ++i) {
        auto& node = nodes_[i];
        if (node.boundary || node.thermal.isothermal) continue;
        const double g = node.thermal.conductance;
        const double numerator = mass_before[i] * cv * node.temperature + dt * in_enthalpy_[i] + dt * g * node.thermal.wall;
        const double denominator = node.mass * cv + dt * out_flow_[i] * cp + dt * g;
        if (denominator > 0.0) node.temperature = (std::max)(1.0, numerator / denominator);
        node.rt_v = gas_.r * node.temperature / node.volume;
    }
}

std::vector<double> Network::state() const {
    std::vector<double> out;
    out.reserve(nodes_.size() * 3 + links_.size() * 2 + pistons_.size() * 3 + selectors_.size() + 5);
    for (const auto& node : nodes_) {
        out.push_back(node.boundary ? node.boundary_pressure : node.mass);
        out.push_back(node.temperature);
        out.push_back(node.volume);
    }
    for (const auto& link : links_) {
        out.push_back(link.flow);
        out.push_back(link.opening);
    }
    for (const auto& piston : pistons_) {
        out.push_back(piston.x);
        out.push_back(piston.v);
        out.push_back(piston.moving ? 1.0 : 0.0);
    }
    for (const auto& selector : selectors_) out.push_back(static_cast<double>(selector.position));
    out.push_back(asleep_ ? 1.0 : 0.0);
    out.push_back(quiet_);
    out.push_back(boundary_mass_);
    out.push_back(last_rate_);
    out.push_back(last_travel_);
    return out;
}

bool Network::set_state(const std::span<const double> state) {
    if (state.size() != nodes_.size() * 3 + links_.size() * 2 + pistons_.size() * 3 + selectors_.size() + 5) return false;
    std::size_t at = 0;
    for (auto& node : nodes_) {
        const double value = state[at++];
        if (node.boundary) node.boundary_pressure = value;
        else node.mass = value;
        node.temperature = state[at++];
        const double volume = state[at++];
        if (!node.boundary) {
            node.volume = volume;
            node.rt_v = gas_.r * node.temperature / node.volume;
        }
    }
    for (auto& link : links_) {
        link.flow = state[at++];
        link.opening = state[at++];
    }
    for (auto& piston : pistons_) {
        piston.x = state[at++];
        piston.v = state[at++];
        piston.moving = state[at++] != 0.0;
    }
    for (auto& selector : selectors_)
        selector.position = (std::min)(static_cast<std::uint32_t>(state[at++]), selector.positions - 1);
    asleep_ = state[at++] != 0.0;
    quiet_ = state[at++];
    boundary_mass_ = state[at++];
    last_rate_ = state[at++];
    last_travel_ = state[at++];
    return true;
}

Network::Mark Network::mark() const noexcept {
    return {static_cast<std::uint32_t>(nodes_.size()), static_cast<std::uint32_t>(links_.size()), static_cast<std::uint32_t>(pistons_.size()),
            static_cast<std::uint32_t>(selectors_.size())};
}

std::vector<double> Network::part_state(const Mark& from, const Mark& to) const {
    std::vector<double> out;
    if (to.nodes > nodes_.size() || to.links > links_.size() || to.pistons > pistons_.size() || to.selectors > selectors_.size() ||
        from.nodes > to.nodes || from.links > to.links || from.pistons > to.pistons || from.selectors > to.selectors)
        return out;
    out.reserve((to.nodes - from.nodes) * 3 + (to.links - from.links) * 2 + (to.pistons - from.pistons) * 3 + (to.selectors - from.selectors));
    for (auto i = from.nodes; i < to.nodes; ++i) {
        const auto& node = nodes_[i];
        out.push_back(node.boundary ? node.boundary_pressure : node.mass);
        out.push_back(node.temperature);
        out.push_back(node.volume);
    }
    for (auto i = from.links; i < to.links; ++i) {
        out.push_back(links_[i].flow);
        out.push_back(links_[i].opening);
    }
    for (auto i = from.pistons; i < to.pistons; ++i) {
        out.push_back(pistons_[i].x);
        out.push_back(pistons_[i].v);
        out.push_back(pistons_[i].moving ? 1.0 : 0.0);
    }
    for (auto i = from.selectors; i < to.selectors; ++i) out.push_back(static_cast<double>(selectors_[i].position));
    return out;
}

bool Network::set_part_state(const Mark& from, const Mark& to, const std::span<const double> state, const std::size_t cells, const bool turned) {
    if (to.nodes > nodes_.size() || to.links > links_.size() || to.pistons > pistons_.size() || to.selectors > selectors_.size() ||
        from.nodes > to.nodes || from.links > to.links || from.pistons > to.pistons || from.selectors > to.selectors)
        return false;
    const std::size_t nodes = to.nodes - from.nodes, links = to.links - from.links, pistons = to.pistons - from.pistons,
                      selectors = to.selectors - from.selectors;
    if (state.size() != nodes * 3 + links * 2 + pistons * 3 + selectors || cells > nodes || (cells > 0 && cells - 1 > links)) return false;
    for (std::size_t i = 0; i < nodes; ++i) {
        auto& node = nodes_[from.nodes + i];
        // A turned pipe's cell takes the one from the other end.
        const std::size_t source = turned && i < cells ? cells - 1 - i : i;
        const double value = state[source * 3], temperature = state[source * 3 + 1], volume = state[source * 3 + 2];
        if (node.boundary) {
            node.boundary_pressure = value;
            node.temperature = temperature;
            continue;
        }
        node.temperature = temperature;
        if (i < cells) {
            // Its own volume, the air at the pressure it had.
            node.mass = volume > 0.0 ? value * node.volume / volume : value;
        } else {
            node.mass = value;
            node.volume = volume;
        }
        node.rt_v = gas_.r * node.temperature / node.volume;
    }
    const std::size_t link_base = nodes * 3;
    const std::size_t faces = cells > 0 ? cells - 1 : 0;
    for (std::size_t i = 0; i < links; ++i) {
        auto& link = links_[from.links + i];
        const std::size_t source = turned && i < faces ? faces - 1 - i : i;
        const double flow = state[link_base + source * 2];
        link.flow = turned && i < faces ? -flow : flow;
        link.opening = state[link_base + source * 2 + 1];
    }
    std::size_t at = link_base + links * 2;
    for (std::size_t i = 0; i < pistons; ++i) {
        auto& piston = pistons_[from.pistons + i];
        piston.x = state[at++];
        piston.v = state[at++];
        piston.moving = state[at++] != 0.0;
    }
    for (std::size_t i = 0; i < selectors; ++i) {
        auto& selector = selectors_[from.selectors + i];
        selector.position = (std::min)(static_cast<std::uint32_t>(state[at++]), selector.positions - 1);
    }
    // Awake: what was given back moves on from here.
    asleep_ = false;
    return true;
}

} // namespace openrts::pneumatics

// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// openRTS's pneumatic network (docs/pneumatics.md): volumes and the
// atmosphere as nodes; orifices (quasi-steady compressible flow) and lines
// (the air between two pipe cells' centres, with its inertia and friction)
// as links. A pipe is a chain of cells joined by lines. SI throughout:
// absolute Pa, kg, kg/s, m³, m, s, K.
//
// The solver's own step: advance(tick) splits a simulation tick into equal
// sub-steps by the lines' Courant number and the last pressure rates. Each
// sub-step updates the lines' flows (the pressure gradient explicitly, the
// friction implicitly per line), then each group of nodes joined by
// orifices linearly implicitly (one Newton step of backward Euler on a
// small dense matrix), then the masses from the links' flows: each flow
// takes from one side what it gives the other, so the air's mass changes
// only through the atmospheres (boundary_mass).
//
// Independent of the renderer, the network transport, the interface and
// the trains: the C++ standard library only. One network belongs to one
// owner (a train's island); no global mutable state.

#include <cstdint>
#include <span>
#include <utility>
#include <vector>

#include <openrts/pneumatics/flow.hpp>
#include <openrts/pneumatics/units.hpp>

namespace openrts::pneumatics {

using NodeId = std::uint32_t;
using LinkId = std::uint32_t;
using PistonId = std::uint32_t;
using SelectorId = std::uint32_t;

// No piston: a valve opened by one piston's travel alone.
inline constexpr PistonId no_piston = 0xFFFFFFFFu;

// A piston's or a diaphragm's face: the node whose pressure acts on it and
// its area (m²), positive pushing towards +x.
struct PistonFace {
    NodeId node = 0;
    double area = 0.0;
};

// A moving element (docs/pneumatics.md, "Piston / diaphragm"). Massless
// (mass 0): once the unbalanced force exceeds static friction it moves at
// (force − sliding friction)/damping, an over-damped first-order model
// (assumption A5); with a mass, semi-implicit Euler. The spring pulls it
// towards x = 0 with `spring_rate` and `preload` (N towards −x at 0).

// A spring that engages at a travel: from x = `from` on it pushes towards −x
// with `preload` + `rate`·(x − from); below it, nothing (a spring in a cage
// the piston reaches, a second stage, a mode's spring a hand switches in).
// `below`: it engages at x ≤ from instead and pushes towards +x with
// `preload` + `rate`·(from − x) (a diaphragm held between two springs).
// With a preload its seat (x = from) is a stop the piston rests on until
// the force pressing into the spring passes the preload.
// `load`: the air's part of the preload (a valve the air holds on the seat
// the piston lifts it from): each area × its node's pressure, added to
// `preload`, never under 0 together. The pressures are absolute: with an
// atmosphere's node among them and the areas' sum 0 they count as gauge.
struct Spring {
    double rate = 0.0;    // N/m
    double preload = 0.0; // N once engaged
    double from = 0.0;    // m
    bool below = false;
    std::vector<PistonFace> load = {};
};
struct PistonDef {
    std::vector<PistonFace> faces;
    double spring_rate = 0.0;      // N/m
    double preload = 0.0;          // N towards −x at x = 0
    std::vector<Spring> springs;   // more springs, each from its travel on
    double static_friction = 0.0;  // N
    double sliding_friction = 0.0; // N
    double damping = 500.0;        // N·s/m
    double mass = 0.0;             // kg (0: massless)
    double min = 0.0;              // m, the stops
    double max = 0.005;
};

// A stretch of a line: a pipe's or a hose's length, bore and roughness (m).
struct Segment {
    double length = 0.0;
    double diameter = 0.0;
    double roughness = 0.0;
};

// A line: the air between two nodes, with its inertia and friction.
struct LineDef {
    std::vector<Segment> segments;
    double loss = 0.0;      // the local losses' ζ summed
    double loss_area = 0.0; // m², their reference area (0: the first segment's)
    // An obstruction a flow pushes aside (a hose's parted inner layer, a
    // dust catcher's dirt): Δp = R·q / (1 + |q|/q0) of the mass flow q, R
    // at the small flows of leaks, giving way at a charge's or a brake's
    // (R·q0 at most). 0: none.
    double obstruction = 0.0;      // R, Pa per kg/s
    double obstruction_flow = 0.0; // q0, kg/s
};

// A pipe of cells (docs/pneumatics.md, "Convergence": the cell's length).
struct PipeDef {
    double diameter = 0.032;
    double length = 0.0;
    double roughness = 0.045e-3; // drawn steel
    double cell = 3.5;
};
struct Pipe {
    std::vector<NodeId> cells;
    std::vector<LinkId> faces;
    double cell_length = 0.0;
    double diameter = 0.0;
    double roughness = 0.0;
};

// How a volume trades heat with its walls. Isothermal (assumption A1): at
// the wall's temperature always. Otherwise its energy is kept (air in at
// its source's temperature, out at its own) and `conductance` (W/K) draws
// it towards the wall's.
struct Thermal {
    bool isothermal = true;
    double wall = standard_temperature; // K
    double conductance = 0.0;           // W/K
};

// What acts on a piston now (N; + towards +x), for an inspector: the air on
// its faces, its springs, what the seats it stands on and its stops hold,
// and the unbalanced rest that moves it once past its static friction.
struct PistonForces {
    double air = 0.0;
    double springs = 0.0;
    double seats = 0.0;
    double unbalanced = 0.0;
    double static_friction = 0.0;
    double sliding_friction = 0.0;
    double min = 0.0, max = 0.0; // m, its stops
    bool moving = false;
};

struct NetworkSettings {
    double courant = 0.8;                      // the lines' Courant number at most
    // Linear artificial viscosity in the pipes' cells (von Neumann and
    // Richtmyer's): an extra pressure −α·c·(the cell's line outflow −
    // inflow)/A. A diffusion of α·c·Δx: it damps the staggered scheme's
    // ringing behind a steep front and vanishes as the cells shrink; none
    // in a steady flow.
    double artificial_viscosity = 0.3;
    std::uint32_t most_substeps = 400;         // a tick's at most
    double accuracy_pressure = 2000.0;         // Pa a sub-step at most, by the last tick's rates
    std::uint32_t most_accuracy_substeps = 20; // what the rates may ask at most
    double sleep_after = 2.0;                  // s quiet before it sleeps
    double sleep_flow = 1e-7;                  // kg/s: quiet below it
    double sleep_pressure = 0.5;               // Pa a tick: quiet below it
    double piston_travel = 0.1;                // a piston's stroke share a sub-step at most, by the last ticks' travel
    double sleep_speed = 1e-6;                 // m/s: a piston quiet below it
};

class Network {
public:
    explicit Network(Gas gas = {}, NetworkSettings settings = {});

    // Building (each wakes the network).
    NodeId add_volume(double volume, double pressure, Thermal thermal = {});
    NodeId add_atmosphere(double pressure = standard_atmosphere, double temperature = standard_temperature);
    // A volume grown by `volume`, its pressure and temperature kept (the air
    // added comes from outside: boundary_mass counts it).
    void add_dead_volume(NodeId node, double volume);
    LinkId add_orifice(NodeId a, NodeId b, const OrificeDef& def, double opening = 1.0);
    LinkId add_line(NodeId a, NodeId b, LineDef def);
    Pipe add_pipe(const PipeDef& def, double pressure, double temperature = standard_temperature);
    // The line between two pipes' ends (`a_end`: a's last cell, else its
    // first), through `between` (hoses, couplings: their air added to the
    // two cells half each), with the local losses `loss`.
    LinkId join_pipes(const Pipe& a, bool a_end, const Pipe& b, bool b_end, const std::vector<Segment>& between = {}, double loss = 0.0);

    // Mechanics (each wakes the network).
    PistonId add_piston(const PistonDef& def, double position = 0.0);
    // A volume that follows a piston: its volume at x = 0 plus area·x (m²;
    // negative: it shrinks as x grows), its air kept.
    void bind_volume(NodeId node, PistonId piston, double area);
    // An orifice opened by a piston (a seat valve, a spool's port): its
    // opening clamp((sign·x − offset)·gain, 0, 1), gain in 1/m. With a
    // `relative` piston x is the travel between the two, x − x_relative: a
    // valve one piston pushes off a seat the other carries.
    LinkId add_valve(NodeId a, NodeId b, const OrificeDef& port, PistonId piston, double offset, double gain, double sign = 1.0,
                     PistonId relative = no_piston);
    // A poppet on a seat of `seat` m over a port of `port` m: its curtain
    // π·seat·lift up to the port's area, lift = sign·x − offset.
    LinkId add_poppet(NodeId a, NodeId b, double port, double seat, PistonId piston, double offset, double sign = 1.0, double cd = 0.7,
                      PistonId relative = no_piston);
    // `pusher` pushes `pushed` towards +x once it has closed `gap` (m)
    // between them: x_pushed ≥ x_pusher − gap. While they touch they move
    // as one body (forces, damping and friction summed); `pushed` held by
    // its static friction stops the pusher. It never pulls. Massless
    // pistons (a piston with a mass is not pushed back).
    void add_contact(PistonId pusher, PistonId pushed, double gap);
    // A piston's extra springs set anew (a mode switch a hand turns at the
    // car; the owner sets them again after set_state).
    void set_springs(PistonId piston, std::vector<Spring> springs);
    // Its preload at x = 0 set anew (a regulating screw turned; the owner
    // sets it again after set_state).
    void set_preload(PistonId piston, double preload);
    // A handle or a cock with `positions` positions.
    SelectorId add_selector(std::uint32_t positions, std::uint32_t position = 0);
    // An orifice whose opening comes from the selector's position.
    LinkId add_channel(NodeId a, NodeId b, const OrificeDef& def, SelectorId selector, std::vector<double> openings);
    void set_position(SelectorId selector, std::uint32_t position);
    // A one-way valve from a to b: open over `band` Pa above `cracking`.
    LinkId add_check_valve(NodeId a, NodeId b, const OrificeDef& def, double cracking, double band = 2000.0);

    // Changes (each wakes the network).
    // An orifice's share of its area (0..1); a line: 0 closed, above open.
    // A driven link's (a valve's, a channel's, a check valve's) opening is
    // its driver's; set_opening has no lasting effect on it.
    void set_opening(LinkId link, double opening);
    // A line's obstruction (LineDef::obstruction, obstruction_flow).
    void set_obstruction(LinkId link, double resistance, double flow);
    // A boundary's pressure; a volume's (its air set at its temperature).
    void set_pressure(NodeId node, double pressure);
    void wake() noexcept;

    // One simulation tick of `tick` s in the network's own sub-steps.
    void advance(double tick);

    [[nodiscard]] double pressure(NodeId node) const;
    [[nodiscard]] double temperature(NodeId node) const;
    [[nodiscard]] double mass(NodeId node) const;
    [[nodiscard]] double volume(NodeId node) const;
    [[nodiscard]] double density(NodeId node) const;
    [[nodiscard]] bool boundary(NodeId node) const;
    // kg/s from the link's a to its b at the last sub-step.
    [[nodiscard]] double flow(LinkId link) const;
    [[nodiscard]] double opening(LinkId link) const;
    [[nodiscard]] double piston_position(PistonId piston) const;
    [[nodiscard]] double piston_velocity(PistonId piston) const;
    [[nodiscard]] double piston_force(PistonId piston) const; // the unbalanced force at the last sub-step, N
    // Its forces at its position and the pressures now (an inspector's).
    [[nodiscard]] PistonForces piston_forces(PistonId piston) const;
    // A link's two nodes: its flow goes from the first to the second.
    [[nodiscard]] std::pair<NodeId, NodeId> link_ends(LinkId link) const;
    [[nodiscard]] std::uint32_t position(SelectorId selector) const;
    [[nodiscard]] std::size_t piston_count() const noexcept { return pistons_.size(); }
    // The air in every volume, kg.
    [[nodiscard]] double air_mass() const;
    // The air that went into the atmospheres (and came from outside through
    // add_dead_volume, negative), kg, since the network was made.
    [[nodiscard]] double boundary_mass() const noexcept { return boundary_mass_; }
    [[nodiscard]] std::uint32_t substeps() const noexcept { return substeps_; }
    [[nodiscard]] bool asleep() const noexcept { return asleep_; }
    // Masses clamped at the floor (should stay 0: a test checks it).
    [[nodiscard]] std::uint32_t floor_hits() const noexcept { return floor_hits_; }
    [[nodiscard]] std::size_t node_count() const noexcept { return nodes_.size(); }
    [[nodiscard]] std::size_t link_count() const noexcept { return links_.size(); }
    [[nodiscard]] const Gas& gas() const noexcept { return gas_; }
    [[nodiscard]] NetworkSettings& settings() noexcept { return settings_; }
    // The sub-step the lines allow now (s; no line: the tick).
    [[nodiscard]] double courant_step() const;

    // The state as plain numbers (a save, a snapshot, a transfer): each
    // node's mass (a boundary's pressure), temperature and volume, each
    // link's flow and opening, each piston's position and speed, each
    // selector's position, the sleep and the boundary's account. A network
    // of the same topology takes it back.
    [[nodiscard]] std::vector<double> state() const;
    bool set_state(std::span<const double> state);

    // A part of the network: what was added between two marks (a car's own
    // pipe, volumes, devices). Its state as plain numbers, and given back
    // to the same part of another network: a train's scheme built again
    // around a car (a coupling, a cut) finds the car's air and pistons as
    // they stood. False: the part is not made of as many nodes, links,
    // pistons and selectors.
    //
    // `cells`: the part's first that many nodes are a pipe's cells (and its
    // first `cells - 1` links the lines between them). They keep the
    // volumes this network gave them, their air at the saved pressure (an
    // end cell gains and loses the hoses' share with its joint). `turned`:
    // the pipe is taken end for end (the car turned in its train).
    struct Mark {
        std::uint32_t nodes{}, links{}, pistons{}, selectors{};
    };
    [[nodiscard]] Mark mark() const noexcept;
    [[nodiscard]] std::vector<double> part_state(const Mark& from, const Mark& to) const;
    bool set_part_state(const Mark& from, const Mark& to, std::span<const double> state, std::size_t cells = 0, bool turned = false);

private:
    enum class LinkKind : std::uint8_t { orifice, line };
    enum class Driver : std::uint8_t { none, piston, selector, check };
    struct Node {
        double volume = 0.0;
        double mass = 0.0;
        double temperature = standard_temperature;
        double rt_v = 0.0; // R·T/V: dp/dm
        double area = 0.0; // a pipe cell's cross-section (artificial viscosity; 0: none)
        bool boundary = false;
        double boundary_pressure = 0.0;
        Thermal thermal;
    };
    struct Link {
        LinkKind kind = LinkKind::orifice;
        NodeId a = 0, b = 0;
        double opening = 1.0;
        double flow = 0.0;
        OrificeDef orifice;
        LineDef line;
        double inertance = 0.0;        // Σ L/A, 1/m
        std::vector<double> roughness; // its segments' (roughness_term)
        // What sets an orifice's opening each sub-step.
        Driver driver = Driver::none;
        std::uint32_t by = 0; // the piston or the selector
        double offset = 0.0, gain = 0.0, sign = 1.0; // a piston's: clamp((sign·x − offset)·gain, 0, 1)
        std::uint32_t rel = no_piston;              // x taken against this piston's
        std::vector<double> openings;               // a selector's, by position
        double cracking = 0.0, band = 1.0;          // a check valve's
        // This tick's friction: Δp = (laminar + turbulent·|q|)·q/ρ.
        double laminar = 0.0;
        double turbulent = 0.0;
    };
    struct Piston {
        PistonDef def;
        double x = 0.0, v = 0.0, force = 0.0;
        double from = 0.0; // x at the sub-step's start
        double drag = 0.0; // N·s/m: its damping and implicit stiffness·dt this sub-step
        double raw = 0.0;  // N: its force without the springs on their seats
        double hold_up = 0.0, hold_down = 0.0; // N: what the seats it stands on hold against +x and −x
        bool moving = false;
        double travel = 0.0;              // its stroke shares moved this tick
        std::vector<std::uint32_t> bound; // its bindings
        std::vector<LinkId> valves;       // the orifices it opens
        // The springs' own preloads where the air loads one (Spring::load;
        // empty: none is loaded). def.springs then have the air's part in.
        std::vector<double> own;
    };
    struct Binding {
        NodeId node = 0;
        PistonId piston = 0;
        double area = 0.0;
        double base = 0.0; // the volume at x = 0
    };
    struct Selector {
        std::uint32_t positions = 1, position = 0;
    };
    struct Contact {
        PistonId pusher = 0, pushed = 0;
        double gap = 0.0;
    };
    struct Group {
        std::vector<NodeId> nodes;
        std::vector<LinkId> orifices;
        std::vector<double> matrix, rhs;
        std::vector<FlowSlope> slopes;
    };

    void rebuild();
    void take_springs(Piston& piston) const;
    void press_springs(Piston& piston) const;
    void move_pistons(double dt);
    void drive_openings();
    void line_friction();
    void substep(double dt);
    void solve_group(Group& group, double dt);
    void update_temperatures(double dt, const std::vector<double>& mass_before);
    [[nodiscard]] double node_pressure(const Node& node) const noexcept;

    Gas gas_;
    NetworkSettings settings_;
    std::vector<Node> nodes_;
    std::vector<Link> links_;
    std::vector<Group> groups_;
    std::vector<Piston> pistons_;
    std::vector<Binding> bindings_;
    std::vector<Selector> selectors_;
    std::vector<Contact> contacts_;
    double last_travel_ = 0.0; // the largest stroke share a piston moved a second, halving each quiet tick
    std::vector<std::int32_t> slot_; // a node's index in its group (-1: none)
    std::vector<LinkId> lines_, driven_; // the links that are lines; those whose opening something sets
    std::vector<double> source_;     // a sub-step's line flows into each node
    std::vector<double> divergence_; // a sub-step's line outflow − inflow of each node, before it
    std::vector<double> in_enthalpy_, out_flow_, mass_before_, tick_start_;
    double boundary_mass_ = 0.0;
    double quiet_ = 0.0;
    double last_rate_ = 0.0; // Pa/s, the fastest pressure change of the last tick
    std::uint32_t substeps_ = 0;
    std::uint32_t floor_hits_ = 0;
    bool dirty_ = true;
    bool asleep_ = false;
    bool any_thermal_ = false;
};

} // namespace openrts::pneumatics

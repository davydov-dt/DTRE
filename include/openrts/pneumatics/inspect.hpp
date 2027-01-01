// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The names of the devices' parts for an inspector (docs/pneumatics.md,
// "The inspector"): English keys the interface translates. A chamber's is
// "SHORT: description"; the short part labels it on a schema. Every key
// is in part_names(), so a test checks each has its translation.

#include <openrts/pneumatics/distributor_292.hpp>
#include <openrts/pneumatics/distributor_483.hpp>
#include <openrts/pneumatics/driver_valve_395.hpp>
#include <openrts/pneumatics/epk_150.hpp>
#include <openrts/pneumatics/evr_305.hpp>
#include <openrts/pneumatics/network.hpp>

#include <span>
#include <vector>

namespace openrts::pneumatics {

struct NamedNode {
    const char* name;
    NodeId node;
};
struct NamedPiston {
    const char* name;
    PistonId piston;
};
struct NamedLink {
    const char* name;
    LinkId link;
};
struct NamedParts {
    std::vector<NamedNode> chambers;
    std::vector<NamedPiston> pistons;
    std::vector<NamedLink> links;
};

// A device's own parts appended to `out`.
void name_parts(const Distributor483& d, NamedParts& out);
void name_parts(const DriverValve395& v, NamedParts& out);
void name_parts(const ValveWay& w, NamedParts& out);
void name_parts(const Distributor292& d, NamedParts& out);
void name_parts(const Evr305& e, NamedParts& out);
void name_parts(const Epk150& e, NamedParts& out);

// The names of what a car's assembly and its owner add (the pipe, the
// hoses, the reservoirs, the cocks and the valves at the car).
namespace part {
inline constexpr const char* brake_pipe = "BP: brake pipe";
inline constexpr const char* pipe_ahead = "BP ahead: the brake pipe of the car ahead";
inline constexpr const char* pipe_behind = "BP behind: the brake pipe of the car behind";
inline constexpr const char* auxiliary = "AR: auxiliary reservoir";
inline constexpr const char* cylinder = "BC: brake cylinder";
inline constexpr const char* main_reservoir = "MR: main reservoir";
inline constexpr const char* atmosphere = "ATM: atmosphere";
inline constexpr const char* other_volume = "V: another volume";
inline constexpr const char* cylinder_piston = "brake cylinder's piston";
inline constexpr const char* pipe_line = "brake pipe between cells";
inline constexpr const char* hose_ahead = "hoses to the car ahead";
inline constexpr const char* hose_behind = "hoses to the car behind";
inline constexpr const char* front_end = "front end cock open to the air";
inline constexpr const char* back_end = "back end cock open to the air";
inline constexpr const char* stop_valve = "stop valve";
inline constexpr const char* release_valve = "release valve (WC to the air)";
inline constexpr const char* release_valve_292 = "release valve (AR to the air)";
inline constexpr const char* accelerator = "accelerator (292, 305)"; // the old model's 292 on the pipe of parts
inline constexpr const char* independent = "254: the independent brake's cylinder pressure"; // an engine's, the old model's
} // namespace part

// Every name above and the devices' (the translation test's list).
[[nodiscard]] std::span<const char* const> part_names();

} // namespace openrts::pneumatics

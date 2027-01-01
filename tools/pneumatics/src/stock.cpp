// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "stock.hpp"

#include <cstdio>
#include <string>

namespace openrts::tool {

namespace {

const std::string common = R"(
    WheelRadius ( 0.475m )
    NumWheels ( 4 )
    Coupling ( Type ( Automatic ) Spring ( Stiffness ( 1e6 1e6 ) Damping ( 1e6 1e6 ) Break ( 1e7 1e7 ) r0 ( 0.1m 0.1m ) ) )
    Friction ( 1000 1 0 0 1 )
    Adheasion ( 0.2 0.3 2 0 )
    BrakeEquipmentType ( "Triple_valve, Auxilary_reservoir" )
    BrakeSystemType ( "Air_single_pipe" )
    MaxBrakeForce ( 100kN )
    TripleValveRatio ( 2.5 )
    MaxReleaseRate ( 20 )
    MaxApplicationRate ( 30 )
    MaxAuxilaryChargingRate ( 2 )
    BrakeCylinderPressureForMaxBrakeBrakeForce ( 55 )
    DerailBufferForce ( 732kN )
)";

// With the ЭПТ: its line powered from the engine, a 305 on a car
// (BrakeSystemType with EP).
std::string brakes(const bool ep) {
    std::string text = common;
    if (ep) text.replace(text.find("\"Air_single_pipe\""), 17, "\"Air_single_pipe, EP\"");
    return text;
}

std::string number(const double v) {
    char buffer[32];
    std::snprintf(buffer, sizeof buffer, "%.6g", v);
    return buffer;
}

std::string size(const double mass, const double length) {
    return " Mass ( " + number(mass) + "t )\n Size ( 3m 4m " + number(length) + "m )\n";
}

} // namespace

formats::WagonDefinition engine_definition(const EngineStock& stock) {
    auto definition = formats::parse_wagon("Wagon ( loco\n Type ( Engine )\n" + size(stock.mass, stock.length) + brakes(stock.ep) + R"()
Engine ( loco
    Type ( Electric )
    MaxPower ( 6000kW )
    MaxForce ( 600kN )
    MaxVelocity ( 110km/h )
    AirBrakesMainResVolume ( )" + number(stock.main_reservoir) + R"( )
    EngineControllers ( Throttle ( 0 1 0.1 0 NumNotches ( 10 ) ) )
))");
    if (stock.distributor != formats::BrakeDistributor::inferred) definition.brakes.distributor = stock.distributor;
    return definition;
}

formats::WagonDefinition wagon_definition(const WagonStock& stock) {
    auto definition = formats::parse_wagon(std::string("Wagon ( car\n Type ( ") + (stock.freight ? "Freight" : "Carriage") + " )\n" +
                                           size(stock.mass, stock.length) + brakes(stock.ep) + ")");
    if (stock.distributor != formats::BrakeDistributor::inferred) definition.brakes.distributor = stock.distributor;
    return definition;
}

} // namespace openrts::tool

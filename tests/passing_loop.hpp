// A passing loop for the world's tests (world_order_test, junction_occupancy_test):
// end 10 - [1: 400 m] - J20 < [2: 300 m] (branch 0), [3: 300 m] (branch 1) > J40 - [6: 400 m] - end 16,
// everything along +z; its switches' ClearanceDist 25 m. And a plain stock:
// an electric engine and 80 t wagons, 20 m each.
#pragma once

#include <memory>
#include <string>
#include <vector>

#include <openrts/formats/rolling_stock.hpp>
#include <openrts/formats/track_database.hpp>
#include <openrts/formats/track_sections.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/simulation/train.hpp>

namespace openrts::test_loop {

using namespace openrts;

inline const std::string common = R"(
    Size ( 3m 4m 20m )
    WheelRadius ( 0.6m )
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

inline const std::string engine_text = "Wagon ( loco\n Type ( Engine )\n Mass ( 100t )\n" + common + R"()
Engine ( loco
    Type ( Electric )
    MaxPower ( 3000kW )
    MaxForce ( 300kN )
    MaxVelocity ( 100km/h )
    AirBrakesMainResVolume ( 30 )
    EngineControllers ( Throttle ( 0 1 0.1 0 NumNotches ( 10 ) ) )
))";

inline const std::string wagon_text = "Wagon ( car\n Type ( Freight )\n Mass ( 80t )\n" + common + ")";

inline const char* sections_text = R"(SIMISA@@@@@@@@@@JINX0T0t______
_INFO ( header )
TrackSections ( 1
    TrackSection ( 1 SectionSize ( 1.5 100 ) )
)
TrackShapes ( 1
    TrackShape ( 7
        FileName ( Switch.s )
        NumPaths ( 2 )
        MainRoute ( 0 )
        ClearanceDist ( 25 )
        SectionIdx ( 1 0 0 0 0 1 )
        SectionIdx ( 1 1.5 0 0.1 0 1 )
    )
)
)";

inline std::string pin(const int node, const int direction) {
    return "TrPin ( " + std::to_string(node) + " " + std::to_string(direction) + " ) ";
}

// A vector node of `count` 100 m sections along +z from (x, z).
inline std::string vector_node(const int index, const double x, const double z, const int count, const std::string& pins) {
    std::string sections;
    for (int k = 0; k < count; ++k)
        sections += "1 0 0 0 0 1 1 00 0 0 " + std::to_string(x) + " 0 " + std::to_string(z + 100.0 * k) + " 0 0 0 ";
    return "TrackNode ( " + std::to_string(index) + " TrVectorNode ( TrVectorSections ( " + std::to_string(count) + " " + sections +
           ") ) TrPins ( 1 1 " + pins + ") )\n";
}

inline std::string end_node(const int index, const std::string& pin_text) {
    return "TrackNode ( " + std::to_string(index) + " TrEndNode ( 0 ) UiD ( 0 0 0 0 0 0 0 0 0 0 0 0 ) TrPins ( 1 0 " + pin_text + ") )\n";
}

inline std::string junction_node(const int index, const int uid, const std::string& pins) {
    return "TrackNode ( " + std::to_string(index) + " TrJunctionNode ( 0 7 0 ) UiD ( 0 0 " + std::to_string(uid) +
           " 0 0 0 0 0 0 0 0 0 ) TrPins ( 1 2 " + pins + ") )\n";
}

// A passing loop, everything along +z (pins: to a vector node its start 1 or
// end 0; to a junction its trunk 1 or a branch 0):
// end 10 - [1: 400 m] - J20 < [2: 300 m] (branch 0), [3: 300 m] (branch 1) > J40 - [6: 400 m] - end 16.
inline std::unique_ptr<simulation::TrackNetwork> passing_loop() {
    const std::string nodes = vector_node(1, 0, 0, 4, pin(10, 1) + pin(20, 1)) +
                              junction_node(20, 55, pin(1, 0) + pin(2, 1) + pin(3, 1)) +
                              vector_node(2, 0, 400, 3, pin(20, 0) + pin(40, 0)) +
                              vector_node(3, 1.5, 400, 3, pin(20, 0) + pin(40, 0)) +
                              junction_node(40, 56, pin(6, 1) + pin(2, 0) + pin(3, 0)) +
                              vector_node(6, 0, 700, 4, pin(40, 1) + pin(16, 1)) + end_node(10, pin(1, 1)) + end_node(16, pin(6, 0));
    const std::string tdb = "SIMISA@@@@@@@@@@JINX0T0t______\nTrackDB ( Serial ( 1 ) TrackNodes ( 40\n" + nodes + ") TrItemTable ( 0\n) )\n";
    auto sections = formats::parse_track_sections(sections_text);
    auto db = formats::parse_track_database(tdb);
    if (!sections.ok() || !db.ok()) return nullptr;
    return std::make_unique<simulation::TrackNetwork>(std::move(db), std::move(sections));
}

struct Stock {
    formats::WagonDefinition engine = formats::parse_wagon(engine_text);
    formats::WagonDefinition wagon = formats::parse_wagon(wagon_text);
    [[nodiscard]] std::vector<simulation::CarSetup> cars(const std::size_t wagons) const {
        std::vector<simulation::CarSetup> result{{.definition = &engine}};
        for (std::size_t i = 0; i < wagons; ++i) result.push_back({.definition = &wagon});
        return result;
    }
};

} // namespace openrts::test_loop

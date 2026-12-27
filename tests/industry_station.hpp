#pragma once

// A made-up station with its industries for the tests (docs/cargo.md,
// "Destinations"): a quarry, two trestles, a container terminal.

#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <openrts/formats/track_database.hpp>
#include <openrts/formats/track_sections.hpp>
#include <openrts/industry/load.hpp>
#include <openrts/simulation/track_network.hpp>

namespace openrts::industry_station {

inline const std::string sections_text = "SIMISA@@@@@@@@@@JINX0T0t______\nTrackSections ( 1\n    TrackSection ( 1 SectionSize ( 1.5 100 ) )\n)\n"
                                  "TrackShapes ( 1\n    TrackShape ( 7 FileName ( pnt.s ) NumPaths ( 2 ) MainRoute ( 0 )\n"
                                  "        SectionIdx ( 1 0 0 0 0 1 ) SectionIdx ( 1 0 0 0 0 1 ) )\n)\n";

inline std::string vector_node(const int index, const int count, const double x, const double z, const std::string& pins) {
    std::string at;
    for (int i = 0; i < count; ++i) at += "1 0 0 0 0 1 1 00 0 0 " + std::to_string(x) + " 0 " + std::to_string(z + 100.0 * i) + " 0 0 0 ";
    return "TrackNode ( " + std::to_string(index) + " TrVectorNode ( TrVectorSections ( " + std::to_string(count) + " " + at + ") ) TrPins ( 1 1 " + pins + ") )\n";
}
inline std::string junction_node(const int index, const std::string& pins, const double z) {
    return "TrackNode ( " + std::to_string(index) + " TrJunctionNode ( 0 7 0 ) UiD ( 0 0 " + std::to_string(50 + index) + " 0 0 0 0 0 " + std::to_string(z)
           + " 0 0 0 ) TrPins ( 1 2 " + pins + ") )\n";
}
inline std::string end_node(const int index, const std::string& pin) {
    return "TrackNode ( " + std::to_string(index) + " TrEndNode ( 0 ) UiD ( 0 0 0 0 0 0 0 0 0 0 0 0 ) TrPins ( 1 0 " + pin + ") )\n";
}
inline std::string pin(const int node, const int direction) { return "TrPin ( " + std::to_string(node) + " " + std::to_string(direction) + " ) "; }

// end 6 - [1: 1000 m] - junction 7 - main [2] / loop [3] (400 m) - junction 8
// - [4: 1000 m] - end 9; and [5: 500 m] on its own between ends 10 and 11.
inline std::unique_ptr<simulation::TrackNetwork> station() {
    const std::string nodes = vector_node(1, 10, 0, 0, pin(6, 1) + pin(7, 1)) + vector_node(2, 4, 0, 1000, pin(7, 0) + pin(8, 0))
                              + vector_node(3, 4, 5, 1000, pin(7, 0) + pin(8, 0)) + vector_node(4, 10, 0, 1400, pin(8, 1) + pin(9, 1))
                              + vector_node(5, 5, 1000, 0, pin(10, 1) + pin(11, 1)) + end_node(6, pin(1, 1)) + junction_node(7, pin(1, 0) + pin(2, 1) + pin(3, 1), 1000)
                              + junction_node(8, pin(4, 1) + pin(2, 0) + pin(3, 0), 1400) + end_node(9, pin(4, 0)) + end_node(10, pin(5, 1)) + end_node(11, pin(5, 0));
    auto sections = formats::parse_track_sections(sections_text);
    auto db = formats::parse_track_database("SIMISA@@@@@@@@@@JINX0T0t______\nTrackDB ( Serial ( 1 ) TrackNodes ( 11\n" + nodes + ") TrItemTable ( 0 ) )\n");
    if (!sections.ok() || !db.ok()) throw std::runtime_error("the made-up station: " + db.error);
    return std::make_unique<simulation::TrackNetwork>(std::move(db), std::move(sections));
}

struct Yard {
    std::vector<industry::PlacedPickup> pickups;
    std::vector<industry::LabelledTrack> tracks;
    std::uint32_t uid = 0;

    void track(const std::string& text, const std::uint32_t node, const double from, const double to, const bool platform = false) {
        tracks.push_back({.text = text, .platform = platform, .station = platform ? "Платформа" : "", .spans = {{node, from, to}}});
    }
    // At the nodes given, `offset` along each (z as the node lies).
    void pickup(const std::uint16_t type, const std::vector<std::uint32_t>& nodes, const double offset, const std::string& cargo = {}) {
        industry::PlacedPickup p{.uid = ++uid};
        p.description.type = type;
        p.description.cargo = cargo;
        for (const auto node : nodes) {
            const double start = node == 1 ? 0.0 : node == 4 ? 1400.0 : node == 5 ? 0.0 : 1000.0;
            p.feet.push_back({.at = {node, offset}, .distance = 1.0 + node, .x = node == 5 ? 1000.0 : 0.0, .z = start + offset});
        }
        pickups.push_back(std::move(p));
    }
    [[nodiscard]] industry::Industries build(const simulation::TrackNetwork& net, const std::vector<formats::CargoObject>& objects = {}) const {
        return {net, pickups, tracks, formats::CargoKinds{}, objects};
    }
};

inline Yard quarry_yard() {
    Yard y;
    y.track("Карьер п.3 (погр. щебня)", 1, 100, 300);
    y.track("Карьер п.4 (погр. щебня)", 1, 301, 400);
    y.pickup(3, {1}, 200);
    y.pickup(3, {1}, 350);
    y.track("Станция п.I", 2, 0, 400);
    y.track("Станция п.2 (выгр. щебня)", 3, 0, 400);
    y.pickup(13, {2, 3}, 200);
    y.track("Завод п.1 (выгр. угля)", 4, 100, 300);
    y.pickup(13, {4}, 200);
    y.track("Порт п.5 (конт. терминал)", 4, 700, 900);
    y.pickup(12, {4}, 800);
    y.track("ТЧ-1 п.9 (экип. песком)", 4, 900, 1000);
    y.pickup(4, {4}, 950);
    y.pickup(10, {4}, 600);
    y.pickup(8, {4}, 610);
    y.track("Вокзал", 1, 500, 700, true);
    y.pickup(12, {1}, 600);
    return y;
}

inline formats::WagonCargoDescription gondola_type() {
    formats::WagonCargoDescription d{.name = "Gondola", .loading = formats::cargo_pile | formats::cargo_container | formats::cargo_dump};
    d.areas.push_back({.box = {.low = {-1.5f, 1.3f, -6.0f}, .high = {1.5f, 2.7f, 6.0f}}});
    return d;
}

} // namespace openrts::industry_station

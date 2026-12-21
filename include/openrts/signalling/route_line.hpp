#pragma once

// A real route as a line for the interlocking and its consoles
// (docs/native-signalling-implementation.md, stage 1): the route's track and
// its stations derived (derive_stations.hpp), each station's diagram laid
// out (diagram/builder.hpp), and the interlocking's infrastructure built on
// the track (route_infrastructure.hpp) under the names the diagrams carry:
// the switches' numbers are the diagrams' (no file of the route holds
// them), the sections' names the author's where his edits file renames them
// («section:37СП»).
//
// openrts_signalling_route: it links the simulation (the track database)
// and the diagrams' builder, which openrts_signalling itself does not.

#include <openrts/diagram/builder.hpp>
#include <openrts/signalling/derive_stations.hpp>
#include <openrts/signalling/route_infrastructure.hpp>

#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace openrts::simulation {
class TrackNetwork;
}
namespace openrts::formats {
struct RouteDatabase;
}

namespace openrts::signalling {

struct RouteLine {
    RouteTrack track;
    RouteStations stations;
    // By the derivation's station: its diagram (empty where it has no track).
    struct Diagram {
        diagram::Slice slice;
        diagram::BuildResult built;
        bool made = false;
    };
    std::vector<Diagram> diagrams;
    RouteNames names;
    std::shared_ptr<const Infrastructure> infra;
    RouteBinding binding;
    RouteReport report;
    double derive_ms = 0.0, diagrams_ms = 0.0, build_ms = 0.0;
};

struct RouteLineResult {
    std::shared_ptr<const RouteLine> line;
    std::string error;
    [[nodiscard]] bool ok() const noexcept { return line != nullptr; }
};

// The names the diagrams and the author's edits give: each station's
// switches by their junctions, its sections renamed («section:NAME» with a
// label).
[[nodiscard]] RouteNames route_names(const RouteStations& stations, const std::vector<RouteLine::Diagram>& diagrams,
                                     std::span<const diagram::Edit> edits);

// The line as the dispatchers' consoles take it (sim/line.hpp, LineFiles): a
// file of the line («route», the stations in the infrastructure's order,
// each with its diagram), the infrastructure as a text (canonical.hpp,
// infrastructure_value) and each station's diagram as a layout file whose
// pieces, switches and signals carry the infrastructure's names: a piece of
// the builder's is cut where the interlocking's sections part (the TDB
// places tie the two), a signal the interlocking does not know is left out.
struct ConsoleFiles {
    std::string main;
    std::vector<std::pair<std::string, std::string>> texts; // a file's name and its text
    std::size_t pieces = 0;          // drawn pieces of track with a section of the interlocking
    std::size_t pieces_cut = 0;      // of the builder's pieces, cut at a joint of the interlocking
    std::size_t pieces_unbound = 0;  // with no place on the graph: drawn, never lit
    std::size_t signals = 0, signals_dropped = 0;
    std::size_t switches = 0, switches_unbound = 0;
    std::size_t stations_without = 0; // stations with no diagram: an empty one
};
// A station's diagram under the interlocking's names (`station`: the
// derivation's index).
[[nodiscard]] diagram::Layout console_layout(const RouteLine& line, std::size_t station, ConsoleFiles* counts = nullptr);
// Where each edge of the graph lies on that diagram, from its a to its b (a route's band on a console).
[[nodiscard]] std::map<std::uint32_t, std::vector<diagram::Point>> console_shapes(const RouteLine& line, std::size_t station);
[[nodiscard]] ConsoleFiles console_files(const RouteLine& line, std::string_view name, std::string_view route, const RouteSearch& search);
[[nodiscard]] RouteLineResult build_route_line(const simulation::TrackNetwork& network, const formats::RouteDatabase& database,
                                               std::span<const diagram::Edit> edits = {}, const RouteBuildOptions& options = {});

} // namespace openrts::signalling

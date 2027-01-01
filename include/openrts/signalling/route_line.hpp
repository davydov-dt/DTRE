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
#include <openrts/signalling/route_corrections.hpp>
#include <openrts/signalling/route_crossings.hpp>
#include <openrts/signalling/route_infrastructure.hpp>
#include <openrts/signalling/route_wire.hpp>

#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace openrts::simulation {
class Electrification;
class TrackNetwork;
}
namespace openrts::formats {
struct RouteDatabase;
struct SignalConfig;
struct TrackDatabase;
struct WorldObjectPlacement;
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
    RouteWire wire; // where its tracks have no overhead wire (build_route_line's `line`)
    std::vector<RouteCrossing> crossings; // its level crossings (build_route_line's `world`); Infrastructure::road_crossings in the same order
    RouteReport report;
    std::vector<std::string> correction_notes; // what of the corrections is not so on this map (route_corrections.hpp)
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
// Where a drawn station's tracks have no wire (diagram::Layout::bare), by the places its pieces have
// on the track; a stretch's arrow past the border as the track is at the border.
[[nodiscard]] std::vector<diagram::BareLine> bare_lines(const diagram::BuildResult& built, const RouteWire& wire);
// Where each edge of the graph lies on that diagram, from its a to its b (a route's band on a console).
[[nodiscard]] std::map<std::uint32_t, std::vector<diagram::Point>> console_shapes(const RouteLine& line, std::size_t station);
[[nodiscard]] ConsoleFiles console_files(const RouteLine& line, std::string_view name, std::string_view route, const RouteSearch& search);
// The white lenses the heads' type names do not say. A train signal's lenses are read from its heads'
// type names (derive_stations.hpp), and a name does not always say the white one (T_Head_YR_Gx_N has a
// white lens under its green): where the mast (the types of the signal's TDB items) has a white lens by
// its lamps (simulation::invitation_lamps) and its letters have none, «Б» is added to them, so the
// diagram draws the lens and the invitation is asked there (rules 16). The lens may also stand apart, a
// signal of white lamps alone on the same piece, facing the same way, within
// simulation::invitation_head_reach of the mast (T_Head_I beside the masts of some routes;
// simulation::white_lens_apart): it is the mast's too. A signal with no letters read, and one that is
// no train signal by them, is left as it is.
void add_white_lenses(RouteTrack& track, const formats::TrackDatabase& tdb, const formats::SignalConfig& config);
// Which signals of the track the game's own blocks end at (RouteTrack::Signal::block_end): those with a head
// whose type is SIGFN_NORMAL in sigcfg. A barrier signal at a crossing is not (T_Barrier, T_Route: INFO); a
// dark head for the cab signal against the traffic is, with a name or without (T_Head_YGR_Back). A type that
// sigcfg does not have stays unknown and counts as one.
void mark_block_ends(RouteTrack& track, const formats::TrackDatabase& tdb, const formats::SignalConfig& config);
// `lamps`: the route's sigcfg, where the caller has it: the track's signals get their white lenses by it
// (add_white_lenses) and the stretches' blocks end where the game's do (mark_block_ends). Without it the
// letters are the names' alone and a block ends at every joint. `wire`: the route's electrification
// (its files' part of it is read: where there is no wire); without it the diagrams say nothing of the wire.
// `world`: the world's LevelCr objects (route_crossings.hpp); without them the diagrams have no level crossings and the
// interlocking knows of none. `route_limit`: the route's own speed limit (its .trk), m/s: how far before a crossing a
// train is told of. `corrections`: what the route's own files do not say (route_corrections.hpp).
[[nodiscard]] RouteLineResult build_route_line(const simulation::TrackNetwork& network, const formats::RouteDatabase& database,
                                               std::span<const diagram::Edit> edits = {}, const RouteBuildOptions& options = {},
                                               const formats::SignalConfig* lamps = nullptr, const simulation::Electrification* wire = nullptr,
                                               const std::vector<formats::WorldObjectPlacement>* world = nullptr, float route_limit = 0.0f,
                                               const RouteCorrections& corrections = {});

} // namespace openrts::signalling

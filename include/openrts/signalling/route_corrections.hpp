#pragma once

// openRTS's corrections of a route's stations for the interlocking
// (docs/native-signalling-implementation.md, "Trap switches"): what the route's
// own files do not say. GLOBAL/OPENRTS/SIGNALLING/<route folder>.json5, from
// openRTS's own pack (packs/signalling), the route's pack or a mod:
//
//   { trap_switches: { "<station>": ["<tile x>,<tile z>,<uid>"] } }
//
// A trap switch («сбрасывающая стрелка», «улавливающий тупик»): its normal
// position leads into a short dead end, away from the main tracks. The map has
// it as an ordinary switch with a dead end on one side (a tester, 2026-12-29).
// Each is named by its junction's object in the world, as the diagrams' layout
// files have it (`place`): a switch's number is the diagram's own.

#include <openrts/signalling/derive_stations.hpp>

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace openrts::core {
class Vfs;
}

namespace openrts::signalling {

struct RouteCorrections {
    struct Place {
        std::int32_t tile_x = 0, tile_z = 0;
        std::uint32_t uid = 0;
        friend bool operator==(const Place&, const Place&) = default;
    };
    std::map<std::string, std::vector<Place>> trap_switches; // by station: the name is for the reader and the notes
    [[nodiscard]] bool empty() const noexcept { return trap_switches.empty(); }
};

// A dead end longer than this, metres, is a track of its own, no trap's.
inline constexpr double longest_trap = 150.0;

// The file's text read; none, `error` set, when it is not such a file.
[[nodiscard]] std::optional<RouteCorrections> parse_route_corrections(std::string_view text, std::string* error = nullptr);
// The file's path for route folder `route` ("ROUTES/Pavlovsk_RTS" or its name alone).
[[nodiscard]] std::string route_corrections_path(std::string_view route);
// Route `route`'s file in `vfs`; empty without one. `notes`: why it is not read.
[[nodiscard]] RouteCorrections load_route_corrections(const core::Vfs& vfs, std::string_view route, std::vector<std::string>* notes = nullptr);
// Marks the switches it names on the track (RouteTrack::Node::trap): one whose one way is a dead end with no named
// signal, no longer than longest_trap. What is not so on this map is said, one line each, and left as it is.
[[nodiscard]] std::vector<std::string> mark_trap_switches(RouteTrack& track, const RouteCorrections& corrections);

} // namespace openrts::signalling

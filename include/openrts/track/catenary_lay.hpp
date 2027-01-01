// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Laying a contact line (docs/editor.md, "Contact line"): where a mast may
// stand beside the scene's tracks, and a stretch's masts put along a way
// between two places. The map editor's tool and its Problems list.
//
// A mast does not stand on a turnout, on or by a level crossing, within
// another track's clearance, on another stretch's mast or on an object on
// the track; by a platform it stands behind it (farther from the track).
// With two tracks abreast each stretch keeps to its own outer side; where
// there are tracks on both sides there is no room (a gantry's place, a
// model for now).

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include <glm/vec3.hpp>

#include <openrts/scene/scene.hpp>
#include <openrts/track/catenary.hpp>
#include <openrts/track/way.hpp>

namespace openrts::track {

// From the track's axis to a mast behind a platform, m.
inline constexpr double catenary_behind_platform = 5.7;

class CatenaryGround {
public:
    // `but`: a stretch whose own masts are not in the way.
    CatenaryGround(const scene::Scene& scene, const PieceSource& pieces, std::shared_ptr<const TrackWays> ways, scene::ObjectId but = 0);

    enum class Why : std::uint8_t { free, turnout, crossing, track, taken };
    struct Room {
        std::optional<CatenaryStand> stand;
        Why why = Why::free;
    };
    // A mast at `s` m of a way, on its `side`, at least `away` m from the
    // axis. `by_turnout`: on a turnout too, past its blades.
    [[nodiscard]] Room room(const TrackWay& way, double s, int side, double away, bool by_turnout = false) const;
    [[nodiscard]] const TrackWays& ways() const noexcept { return *ways_; }

private:
    struct Platform {
        double from = 0.0, to = 0.0; // along the path
        int side = 0;                // of the path's way (0: not known)
    };
    [[nodiscard]] static std::uint64_t key(const scene::ObjectId track, const std::uint32_t path) noexcept { return track * 1000003ull + path; }

    std::shared_ptr<const TrackWays> ways_;
    std::unordered_map<std::uint64_t, std::vector<Platform>> platforms_;
    std::unordered_map<scene::ObjectId, bool> turnouts_;
    std::unordered_map<std::uint64_t, std::vector<TrackPathLine>> branches_; // a turnout's path: its other ones
    std::vector<glm::dvec3> crossings_, things_, masts_;
};

struct CatenaryLayAsk {
    TrackSpot from, to;
    CatenarySide side = CatenarySide::automatic;
    double span = 0.0, height = catenary_height, away = catenary_away;
    std::vector<CatenarySupport> held; // masts put by hand: left where they are
};
struct CatenaryLaid {
    enum class Problem : std::uint8_t {
        none,
        no_way,    // no rails between the two ends
        too_short, // under catenary_least_length
        no_room,   // nowhere to stand on most of the way
    } problem = Problem::none;
    std::vector<CatenarySupport> supports;
    double length = 0.0;               // m, from the first mast to the last
    std::vector<std::size_t> blocked;  // the masts with nowhere to stand
    std::vector<std::size_t> too_long; // the spans (by their first mast) longer than the curves let them be
    double no_room = 0.0;              // m of the way with tracks on both sides
    [[nodiscard]] bool ok() const noexcept { return problem == Problem::none; }
};
// The ends go up to 40 m inwards from where a mast may not stand.
[[nodiscard]] CatenaryLaid lay_catenary(const CatenaryGround& ground, const CatenaryLayAsk& ask);

// ---- What is wrong with a stretch (the Problems list) ----

struct CatenaryFault {
    enum class Kind : std::uint8_t {
        rails_gone, // no rails under a mast (`mast`)
        no_way,     // no rails between a mast and the next
        too_near,   // a mast in a track's clearance (`value`: m from its axis, `limit`)
        too_long,   // the span from a mast to the next (`value` m, `limit`)
        too_few,    // no masts
        wire_off,   // the wire its model's points give is off the pantograph (`value` m from the axis, `limit`)
    } kind = Kind::rails_gone;
    std::size_t mast = 0; // its index in TrackCatenary::supports
    double value = 0.0, limit = 0.0;
    glm::dvec3 position{0.0};
    scene::ObjectId track = 0; // too_near: that track
};
[[nodiscard]] std::vector<CatenaryFault> catenary_faults(const scene::Object& object, const PieceSource& pieces, const TrackWays& ways);
// `message` English with "%s" for `arguments`.
struct CatenaryFaultText {
    std::string message;
    std::vector<std::string> arguments;
};
[[nodiscard]] CatenaryFaultText catenary_fault_text(const CatenaryFault& fault);

} // namespace openrts::track

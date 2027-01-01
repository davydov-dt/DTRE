// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The track scene's objects as the game places them (docs/editor.md,
// stage 4, parts 2 and 6): a piece by its model, an alignment, a formula
// and each track of a line as a dynamic track along its sampled curve
// (formats::TrackCurve), a line's crossover pieces by their models. Each
// part has its tile and its UiD there: a converted object keeps its world
// file's (MstsLink) while it stays in that tile, the others get their own
// from 0x40000000 up (the object's id, the next free one on a clash). The
// editor's live tiles, the built route's track.orc and the TDB's junctions
// and sections all take them from here, so they agree.
//
// The parts of every active root track object are placed, in the scene's
// order (a line: its runs, the straights between two turnouts, then its
// crossovers' pieces); whether the editor shows one is its own business.
// The objects on the track (items.hpp: a signal) are placed as their world
// objects by their Transform, a signal's heads naming their items. A stretch
// of contact line (catenary.hpp) is pieces of a few spans, a model made for
// each (a Gantry with a formats::CatenaryShape), and, with a model of its
// own, its masts, a static each. A road (road.hpp) is pieces of some 100 m,
// a mesh each (a Static with a formats::StructureShape); so is a platform
// with a body (platform_body.hpp), its lamps and benches statics of theirs,
// and a fence (fence.hpp).

#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <tuple>
#include <utility>
#include <vector>

#include <glm/gtc/quaternion.hpp>
#include <glm/vec3.hpp>

#include <openrts/formats/route_world.hpp>
#include <openrts/scene/scene.hpp>
#include <openrts/track/alignment.hpp>
#include <openrts/track/catenary.hpp>
#include <openrts/track/network.hpp>
#include <openrts/track/fence.hpp>
#include <openrts/track/platform_body.hpp>
#include <openrts/track/road.hpp>

namespace openrts::track {

inline constexpr std::uint32_t track_uid_base = 0x40000000u;
inline constexpr std::uint32_t track_uid_mask = 0x3FFFFFFFu;

// A track object of the scene: a piece, an alignment, a formula (a line
// beside either).
[[nodiscard]] bool is_track_object(const scene::Object& object);

// One placed part of a track object.
struct TrackPart {
    scene::ObjectId object = 0;
    std::uint32_t part = 0;     // 0: the object; a line's: its runs, links, crossover pieces from 0 on
    // piece_path: a piece with no model (an own piece, track/library.hpp)
    // drawn as its paths of bent track, one part each. signal: an object
    // on the track (items.hpp), its world Signal.
    // signal, speed_post, level_crossing: an object on the track with its
    // items; attached: a model on the track the game only shows (a picket).
    // catenary: a few spans of a contact line; mast: one mast of its model.
    // platform, fence: some 100 m of it; platform_thing: a model on it.
    enum class Kind : std::uint8_t {
        piece, curve, run, link, crossover_piece, piece_path, signal, speed_post, attached, level_crossing, catenary, mast, road,
        platform, platform_thing, fence
    } kind = Kind::piece;
    std::size_t index = 0;       // a run's, a link's, a path's, a piece's of a contact line, its mast's, or (crossover << 2 | piece)
    std::int32_t tile_x = 0, tile_z = 0;
    std::uint32_t uid = 0;
    glm::dvec3 position{0.0};    // its anchor in the route
};

// The places of every track part (no curves made: cheap).
struct TrackParts {
    std::vector<TrackPart> parts;
    // The world files' objects the converted ones stand for (MstsLink:
    // tile, UiD), placed or not: the tiles' own copies are left out.
    std::set<std::tuple<std::int32_t, std::int32_t, std::uint32_t>> replaced;
    // An object's first part (its place for the TDB's sections).
    [[nodiscard]] const TrackPart* first(scene::ObjectId object) const;
    // A line's part (kind and index).
    [[nodiscard]] const TrackPart* line_part(scene::ObjectId object, TrackPart::Kind kind, std::size_t index) const;
    std::map<scene::ObjectId, std::size_t> by_object; // its first part's index
    std::map<scene::ObjectId, std::shared_ptr<const PlatformLine>> platforms; // those with a body on a track
    std::map<scene::ObjectId, std::shared_ptr<const FenceLine>> fences;
};
[[nodiscard]] TrackParts track_parts(const scene::Scene& scene, const PieceSource& pieces);

// The placements themselves, by tile, each with the part it is; the
// curves made again only when their object's geometry changed (kept
// between calls).
class TrackPlacer {
public:
    using Tile = std::pair<std::int32_t, std::int32_t>;
    struct Placed {
        TrackPart part;
        formats::WorldObjectPlacement placement;
    };
    struct Result {
        TrackParts parts;
        std::map<Tile, std::vector<Placed>> tiles;
    };
    [[nodiscard]] Result place(const scene::Scene& scene, const PieceSource& pieces);
    void clear();

private:
    struct Curve {
        std::vector<AlignmentPoint> points;
        std::vector<ProfilePoint> profile;
        std::shared_ptr<const void> formula; // a formula's shape (shared by equal ones)
        glm::dvec3 position{0.0};
        glm::quat rotation{};
        std::shared_ptr<const formats::TrackCurve> curve;
    };
    std::map<scene::ObjectId, Curve> curves_;
    struct LineCurves {
        std::shared_ptr<const void> shape;
        std::vector<std::shared_ptr<const formats::TrackCurve>> runs; // the runs', then the links'
    };
    std::map<scene::ObjectId, LineCurves> lines_;
    struct CatenaryPiece {
        std::vector<CatenaryPost> posts; // its spans' masts
        CatenaryForm form;
        glm::dvec3 origin{0.0};
        bool from_start = false, to_end = false;
        std::shared_ptr<const formats::CatenaryShape> shape;
    };
    std::map<scene::ObjectId, std::vector<CatenaryPiece>> catenaries_;
    struct RoadPieces {
        std::uint64_t key = 0; // all it is made of (RoadScene::key)
        std::vector<glm::dvec3> origins; // from its Transform
        std::vector<std::shared_ptr<const formats::StructureShape>> shapes;
    };
    std::map<scene::ObjectId, RoadPieces> roads_;
    struct PlatformPieces {
        std::uint64_t line = 0; // PlatformLine::key
        PlatformFields fields;
        std::vector<std::shared_ptr<const formats::StructureShape>> shapes;
        std::vector<PlatformThingPlace> things;
    };
    std::map<scene::ObjectId, PlatformPieces> platforms_;
    struct FencePieces {
        std::uint64_t line = 0; // FenceLine::key
        double base = 0.0;      // its Transform's height, its levels are from
        FenceFields fields;
        std::vector<std::shared_ptr<const formats::StructureShape>> shapes;
    };
    std::map<scene::ObjectId, FencePieces> fences_;
};

} // namespace openrts::track

// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The overhead contact line in the track scene (docs/editor.md, "Contact
// line"): a stretch of it is one object, its masts kept as places on the
// rails (as a train path's points, train_paths.hpp), so it follows the
// track's edits. The wires, the brackets and the masts are worked out from
// them here, the same for the editor's live tiles and the built route: the
// placer (placements.hpp) hands them on as formats::CatenaryShape.
//
// - CatenarySupport: one mast by its place on a track object's path, the
//   side of the way it stands on and how far. The first and the last are
//   anchor masts (but `on_bracket`): the wires end there.
// - TrackCatenary: the stretch's settings and its masts in order. With one
//   mast alone: it stands by the track with its bracket and carries no
//   wires; masts put so are hung with wires afterwards, each as it stands.
//
// A mast's model may say where its wires are fixed on it (its import
// settings', project/build.hpp: the line keeps a copy for the game); on
// openRTS's own mast it is known.
//
// Each contact wire runs straight from mast to mast (its sag is a few
// centimetres), pulled aside at each (the stagger): in turn left and right
// on the straight, to the outside in a curve. The messenger wire hangs
// between the masts in a parabola and carries it by the droppers. Heights
// are over the rail heads, square to them (tilted with the cant).

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <openrts/formats/route_world.hpp>
#include <openrts/scene/scene.hpp>
#include <openrts/track/attach.hpp>
#include <openrts/track/model.hpp>
#include <openrts/track/network.hpp>

namespace openrts::track {

struct CatenarySupport;
struct TrackCatenary;
void describe(reflect::Type<CatenarySupport>& type);
void describe(reflect::Type<TrackCatenary>& type);

// The rail heads over the track database's height, m.
inline constexpr double catenary_rail_top = 0.325;
// The wire's height over the rail heads and the masts' distance from the
// track's axis to their near face, m: usual, and the ends allowed.
inline constexpr double catenary_height = 6.25, catenary_height_least = 5.75, catenary_height_most = 6.8;
inline constexpr double catenary_away = 3.3, catenary_away_least = 3.1, catenary_away_most = 5.7;
inline constexpr double catenary_anchor_away = 3.5;
// From the contact wire up to the messenger at a mast, m.
inline constexpr double catenary_drop = 1.8;
// The longest span between two masts on the straight, m, and the longest
// that may be asked for.
inline constexpr double catenary_span_straight = 65.0, catenary_span_most = 75.0, catenary_span_least = 20.0;
// The stagger, m: on the straight (in turn right and left), in a curve (to
// its outside); a curve is one sharper than this radius.
inline constexpr double catenary_stagger_straight = 0.3, catenary_stagger_curve = 0.4, catenary_curve_radius = 1500.0;
// How far the wire may be from the pantograph's middle, m.
inline constexpr double catenary_aside_straight = 0.5, catenary_aside_curve = 0.45;

struct CatenarySupport {
    reflect::ObjectRef track;
    std::uint32_t path = 0;
    double distance = 0.0;
    glm::dvec3 place{0.0}; // the route's metres it was at last (train_path_spot's rule)
    TrackSide side = TrackSide::right; // of the way from the first mast to the last
    double away = catenary_away;       // m from the track's axis to the mast's near face
    bool held = false;                 // put there by hand: planned around, not moved
    // Its own look, not the line's (`own`): as TrackCatenary's.
    bool own = false;
    reflect::AssetPath mast;
    double mast_turn = 0.0;
    bool brackets = false;
    glm::dvec2 messenger_at{0.0}, contact_at{0.0};
    // At the line's end too its wires stay on its bracket (one put by hand
    // alone, and the wires hung from it); else they come down to the mast.
    bool on_bracket = false;
    bool operator==(const CatenarySupport&) const = default;
};

enum class CatenarySide : std::uint8_t { automatic, right, left };
// What the wires carry: alternating 25 kV (one contact wire, the messenger
// over the track's axis on the straight), direct 3 kV (two contact wires,
// the messenger over them), nothing.
enum class CatenaryCurrent : std::uint8_t { none, alternating, direct };

struct TrackCatenary final : scene::ComponentOf<TrackCatenary> {
    reflect::AssetPath mast;  // the masts' model; none: openRTS's own
    double mast_turn = 0.0;   // degrees, the model's +Z from the way (a right-hand mast's; a left-hand one's turned round)
    bool brackets = false;    // openRTS's own brackets on the model's masts
    // Where the wires are fixed on the model, m: from its axis towards the
    // track, over the rail heads (0: not told, where openRTS's bracket has them).
    glm::dvec2 messenger_at{0.0}, contact_at{0.0};
    CatenarySide side = CatenarySide::automatic;
    double span = 0.0;        // m, the longest; 0: by the curves' radius
    double height = catenary_height;
    double away = catenary_away;
    double drop = catenary_drop;
    CatenaryCurrent current = CatenaryCurrent::alternating;
    std::uint32_t wires = 0;  // contact wires; 0: by the current
    std::vector<CatenarySupport> supports;
};

[[nodiscard]] bool is_catenary_object(const scene::Object& object) noexcept;

// What a mast looks like: its own, else its line's.
struct CatenaryMast {
    std::string model; // none: openRTS's own
    double turn = 0.0;
    bool brackets = false;
    glm::dvec2 messenger_at{0.0}, contact_at{0.0};
    [[nodiscard]] bool points() const noexcept { return messenger_at.y > 0.0 && contact_at.y > 0.0; }
    bool operator==(const CatenaryMast&) const = default;
};
[[nodiscard]] CatenaryMast catenary_mast(const TrackCatenary& line);
[[nodiscard]] CatenaryMast catenary_mast(const TrackCatenary& line, const CatenarySupport& support);
// Its own where it is not the line's.
void set_catenary_mast(const TrackCatenary& line, CatenarySupport& support, const CatenaryMast& mast);

// ---- The geometry, from the masts' places alone ----

// How the wires hang.
struct CatenaryForm {
    double height = catenary_height;
    double drop = catenary_drop;
    std::uint32_t wires = 1;
    bool messenger_over_wire = false; // on the straight too (direct current)
    bool masts = true;                // openRTS's own masts
    bool brackets = true;
    bool operator==(const CatenaryForm&) const = default;
};
[[nodiscard]] CatenaryForm catenary_form(const TrackCatenary& line) noexcept;

// A mast's place: the track there (its heading the way from the first mast
// to the last, its curvature and cant for that way), the side it stands on
// (+1 right), its near face from the axis, the wires' pull aside there
// (+ right, in the track's tilted plane).
struct CatenaryPost {
    TrackPose pose;
    int side = 1;
    double away = catenary_away;
    double stagger = 0.0;
    bool anchor = false; // the wires end on it
    enum class Look : std::uint8_t {
        line,      // as CatenaryForm has it
        openrts,   // openRTS's mast and bracket
        model,     // a model with all of its own
        bracketed, // a model, openRTS's bracket on it
    } look = Look::line;
    // Where the wires are fixed on it (TrackCatenary::messenger_at), none: 0.
    glm::dvec2 messenger_at{0.0}, contact_at{0.0};
};
[[nodiscard]] bool draws_mast(const CatenaryPost& post, const CatenaryForm& form) noexcept;
[[nodiscard]] bool draws_bracket(const CatenaryPost& post, const CatenaryForm& form) noexcept;

// A point over the track: `aside` m from its axis (+ right), `height` over
// the rail heads, both in the plane tilted with its cant.
[[nodiscard]] glm::dvec3 over_track(const TrackPose& pose, double aside, double height);
// Where a mast's middle is at the rail heads' height.
[[nodiscard]] glm::dvec3 mast_place(const CatenaryPost& post, const CatenaryForm& form);
// Where the wires are at a mast, in the route's metres.
[[nodiscard]] glm::dvec3 contact_place(const CatenaryPost& post, const CatenaryForm& form);
[[nodiscard]] glm::dvec3 messenger_place(const CatenaryPost& post, const CatenaryForm& form);
// A place in the mast's plane across the track as it is kept on the model
// (from the mast's axis towards the track, over the rail heads), and back.
[[nodiscard]] glm::dvec2 on_mast(const CatenaryPost& post, const CatenaryForm& form, const glm::dvec3& place);
[[nodiscard]] glm::dvec3 from_mast(const CatenaryPost& post, const CatenaryForm& form, const glm::dvec2& point);

// The pull aside at each mast, by the curvature there (+ right).
[[nodiscard]] std::vector<double> catenary_staggers(std::span<const double> curvatures);
// The longest span by the curvature: the wire stays over the pantograph in
// the curve with the wind on it.
[[nodiscard]] double catenary_span_for(double curvature) noexcept;
// The farthest a straight wire between two places of the track (its axis
// by `pose`, `from` and `to` along it) is from the pantograph's middle, m.
[[nodiscard]] double wire_aside(const std::function<TrackPose(double)>& pose, double from, double from_stagger, double to, double to_stagger,
                                double height = catenary_height);

// A span's wires in the route's metres, from mast `i` to the next: each
// contact wire's points, the messenger's, the droppers' two ends.
struct CatenarySpan {
    std::vector<std::vector<glm::dvec3>> contact;
    std::vector<glm::dvec3> messenger;
    std::vector<std::array<glm::dvec3, 2>> droppers;
};
[[nodiscard]] CatenarySpan catenary_span(const CatenaryPost& a, const CatenaryPost& b, const CatenaryForm& form);

// The spans [first, last) and the masts they start at (the last mast with
// the last span), as the game draws them, in metres from `origin`.
[[nodiscard]] formats::CatenaryShape catenary_shape(std::span<const CatenaryPost> posts, std::size_t first, std::size_t last,
                                                    const CatenaryForm& form, const glm::dvec3& origin);
// Spans a piece of it: one model each.
inline constexpr std::size_t catenary_piece_spans = 5;

// ---- The masts' places along the way ----

// Where a mast may stand at a place of the way: the side and how far.
struct CatenaryStand {
    int side = 1;
    double away = catenary_away;
};
struct CatenaryPlanAsk {
    double length = 0.0;
    std::function<TrackPose(double)> pose;
    // None there: a turnout, a crossing, another track. No function: anywhere on the right.
    std::function<std::optional<CatenaryStand>(double)> stand;
    double span = 0.0;            // m, the longest; 0: by the radius
    std::vector<double> held;     // masts put by hand, along the way
    double height = catenary_height;
};
struct CatenaryPlanned {
    double at = 0.0;
    CatenaryStand stand;
    bool held = false;
    bool blocked = false; // nowhere to stand there (an end, a held one)
};
struct CatenaryPlan {
    std::vector<CatenaryPlanned> masts; // none: too short a way
    // The spans (by their first mast) longer than the radius lets them be.
    std::vector<std::size_t> too_long;
};
// The shortest way that takes a stretch, m.
inline constexpr double catenary_least_length = 60.0;
// Masts from the way's one end to its other: as few as the longest spans
// allow, even, none where it may not stand; neighbouring spans change by
// some 15 % at most as the curves come and go.
[[nodiscard]] CatenaryPlan plan_catenary(const CatenaryPlanAsk& ask);

// ---- On the scene's track ----

// The masts on the rails as they are now, in order; one whose rails are
// gone is left out (its index not in `of`). One mast alone: its way the
// path's own.
struct CatenaryPosts {
    std::vector<CatenaryPost> posts;
    std::vector<std::size_t> of; // each one's index in TrackCatenary::supports
};
[[nodiscard]] CatenaryPosts catenary_posts(const scene::Object& object, const PieceSource& pieces);
// The same of masts no object has yet (`line`: whose they would be, its look).
[[nodiscard]] CatenaryPosts catenary_posts(const scene::Scene& scene, std::span<const CatenarySupport> supports, const PieceSource& pieces,
                                           const TrackCatenary* line = nullptr);
// Each mast on the side it stands on now by `from` (its right-hand vector
// times its side), whatever way the line now goes. False: rails gone.
bool keep_sides(const scene::Scene& scene, std::span<CatenarySupport> supports, std::span<const glm::dvec3> from, const PieceSource& pieces);

// A mast at a place of the track found, its `place` kept to the millimetre.
[[nodiscard]] CatenarySupport catenary_support(const TrackPlaceFound& at, const CatenaryStand& stand);

// After the track changed: every mast put on the rails there now, the
// object's Transform at the first. True: something changed.
bool follow_catenary(scene::Object& object, const PieceSource& pieces);

// TrackCatenary (register_track_components registers it too).
void register_catenary_components(scene::Registry& registry);

} // namespace openrts::track

// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Kilometre posts and pickets made along the track (docs/editor.md stage
// 5, part 3). A TrackChainage object stands on the track (its
// TrackAttachment: where its kilometres are `start`, growing the way it
// faces); from there along the track (through switches the straighter
// way) every `picket_every` metres of the chainage a picket's model and
// every `post_every` a kilometre post: a speed post with no limit (its
// number the chainage in kilometres) with an item on its track and on each
// track within `abreast` metres of it. They are the track scene's root
// objects on the track, each with a TrackGenerated naming the generator:
// made again, the old ones go.

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include <openrts/reflect/reflect.hpp>
#include <openrts/scene/scene.hpp>
#include <openrts/track/attach.hpp>
#include <openrts/track/items.hpp>

namespace openrts::track {

struct TrackChainage;
struct TrackGenerated;
void describe(reflect::Type<TrackChainage>& type);
void describe(reflect::Type<TrackGenerated>& type);

// A kilometre post's number (its items', RTS's reading): the chainage at it
// (1371 at 1371.000 km), or the kilometre that begins there (1372). Its two
// sides show the kilometre that ends on each (1371 to the trains running up
// the chainage, 1372 to the others) either way.
enum class ChainageNumber : std::uint8_t { at_post, next_km };

struct TrackChainage final : scene::ComponentOf<TrackChainage> {
    double start = 0.0;          // km at the generator's place
    double length = 10000.0;     // m of the track covered
    double post_every = 1000.0;  // m of the chainage between kilometre posts
    double picket_every = 100.0; // m between pickets (0: none)
    std::string post_model;      // the kilometre posts' (a speed post's model)
    std::string picket_model;    // the pickets' (none: no pickets)
    // The posts' plates and digits (an existing post's: their template).
    std::string digit_texture;
    std::vector<SpeedPostPlate> plates;
    std::array<float, 3> text_size{};
    // The pickets' plates and digits (a speed post's of the pickets' model):
    // given, a picket is a speed post with no items showing on each side the
    // picket that ends there (1-10 within the kilometre); none, the model
    // alone.
    std::string picket_digit_texture;
    std::vector<SpeedPostPlate> picket_plates;
    std::array<float, 3> picket_text_size{};
    std::uint32_t flags = 0x80u; // the posts' SpeedpostTrItemData flags (no limit)
    TrackSide side = TrackSide::right; // of the way the kilometres grow
    double sideways = 3.0;             // m from the track's centre line
    double abreast = 6.0;              // m: tracks this near get the posts' items too
    ChainageNumber number = ChainageNumber::at_post;
};

// An object made by a generator (`by`).
struct TrackGenerated final : scene::ComponentOf<TrackGenerated> {
    reflect::ObjectRef by;
};

// A place on the track and the way the kilometres grow there.
struct TrackWalked {
    TrackSpot spot;
    bool reversed = false; // they grow against the path
    double walked = 0.0;   // m from the start (less than asked: the track ended)
};
// `metres` along the track from `from` (`reversed`: against its path),
// across the joints, through switches the straighter way.
[[nodiscard]] TrackWalked walk_track(const scene::Scene& scene, const PieceSource& pieces, const TrackSpot& from, bool reversed, double metres);

// The other tracks within `reach` metres of a place on a track's path
// (nearest first): each path's nearest place, one for each track there (a
// switch's paths where they run together: the nearest of them).
struct TrackAbreastFrom {
    scene::ObjectId track = 0;
    std::uint32_t path = 0;
    glm::dvec3 position{0.0};
};
[[nodiscard]] std::vector<TrackPlaceFound> tracks_abreast(const TrackPathIndex& index, const TrackAbreastFrom& from, double reach);

// A generator's marks: each one's place, its chainage (m) and whether it
// is a kilometre post (else a picket); the tracks abreast of a post.
struct ChainageMark {
    TrackWalked at;
    double chainage = 0.0;
    bool post = false;
    double number = 0.0; // a post's (km)
    // The numbers its sides show (the trains running up the chainage, the
    // others): a post's kilometre that ends there, a picket's picket (1-10).
    double front = 0.0, back = 0.0;
    std::vector<TrackPlaceFound> abreast; // other tracks' places (a post's)
};
[[nodiscard]] std::vector<ChainageMark> chainage_marks(const scene::Object& generator, const PieceSource& pieces);

// What a making of a generator's objects did: posts and pickets made, the
// old ones deleted, the metres of track the marks reached.
struct ChainageMade {
    std::size_t posts = 0, pickets = 0, removed = 0;
    double covered = 0.0;
    std::string error;
};

// A mark's object made (a new root of the generator's scene): its
// attachment there (on the generator's side of the way the kilometres
// grow), its model, a post's TrackSpeedPost (its items on its track and
// those abreast), a TrackGenerated naming the generator. Its name
// (mark_name): "km 1371" or "PK 1371+3".
void make_mark(scene::Object& object, const scene::Object& generator, const ChainageMark& mark, const PieceSource& pieces);
[[nodiscard]] std::string mark_name(const ChainageMark& mark);
// The generator's objects (TrackGenerated by it), in the scene's order.
[[nodiscard]] std::vector<scene::Object*> generated_by(scene::Scene& scene, scene::ObjectId generator);

void register_chainage_components(scene::Registry& registry);

} // namespace openrts::track

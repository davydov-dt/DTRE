// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The objects on the track (docs/editor.md, stage 5): objects of the track
// scene that stand on a track object (TrackAttachment) and are built into
// the route's track items (the .tdb's TrItemTable) and world placements,
// as an RTS route has them.
//
// - TrackAttachment: where on the track the object stands, and its place
//   from there (attach.hpp works the place out).
// - TrackSignal: an RTS signal, its Model the sigcfg SignalShape's file:
//   the sub-objects shown and the heads, each a TDB SignalItem of a sigcfg
//   type. The native signals (native-signalling-implementation.md, stage
//   7) take over this object: a signal is known by its world key (its
//   MstsLink, tile and UiD, while it stays in that tile; placements.hpp)
//   and by its place on the track (the attachment: node, offset, facing
//   once built).
// - TrackSpeedPost: an RTS speed post (a limit, its end, a warning board,
//   a kilometre post ...), its Model the sign's shape: what it says (the
//   SpeedpostTrItemData values) and its items, one on each track it is for
//   (a TDB SpeedPostItem each), the game writing the number on its plates.
// - TrackPlatform, TrackSiding: a platform or siding of the TDB (two
//   PlatformItems or SidingItems, one at each end, each naming the other):
//   from its attachment so many metres along the track the way it faces.
//   No world object: the game knows it by its items.
// - TrackLevelCrossing: an RTS level crossing (the world's LevelCr and its
//   TDB LevelCrItems), its Model the crossing's shape: its timing and its
//   items, one on each track it crosses; its road items (the road
//   database's) kept as they are.
// - TrackItemsOwned: the kinds of the converted route's TDB items the
//   scene holds (the converter's mark). The build writes an item of such a
//   kind from the scene only: one no head names any more (its object
//   deleted) is left off the track; the items of other kinds are carried
//   from the original TDB as before.
//
// An item's number (its TrItemId) is kept in its head (a speed post's
// item): a converted one has the TDB's. One with none, or with a number
// an earlier one took (a copy), gets one from the build, kept in
// Scenes/track_ids.json5 by its key and written into the built scene
// (number_track_items), so the game's placement names it.

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <glm/gtc/quaternion.hpp>

#include <openrts/scene/scene.hpp>

namespace openrts::track {

struct TrackAttachment;
struct SignalLink;
struct SignalHead;
struct SignalUnit;
struct TrackSignal;
struct TrackItemsOwned;
struct SpeedPostItem;
struct SpeedPostPlate;
struct TrackSpeedPost;
struct TrackPlatform;
struct TrackSiding;
struct LevelCrossingItem;
struct TrackLevelCrossing;
void describe(reflect::Type<TrackAttachment>& type);
void describe(reflect::Type<SignalLink>& type);
void describe(reflect::Type<SignalHead>& type);
void describe(reflect::Type<SignalUnit>& type);
void describe(reflect::Type<TrackSignal>& type);
void describe(reflect::Type<TrackItemsOwned>& type);
void describe(reflect::Type<SpeedPostItem>& type);
void describe(reflect::Type<SpeedPostPlate>& type);
void describe(reflect::Type<TrackSpeedPost>& type);
void describe(reflect::Type<TrackPlatform>& type);
void describe(reflect::Type<TrackSiding>& type);
void describe(reflect::Type<LevelCrossingItem>& type);
void describe(reflect::Type<TrackLevelCrossing>& type);

enum class TrackSide : std::uint8_t { right, left };

// Where an object stands on the track: `track`, a track object of the same
// scene; `path`, its path (a piece's path; a line's track, from the left;
// an alignment's or a formula's 0); `distance`, metres along that path
// from its start (a line's: the axis's chainage). It faces the way the
// path runs, or against it when `reversed` (a signal: the way the trains
// it governs run). The object stands `sideways` metres to the `side` of
// that facing, `height` up and `ahead` along it, turned `turn` degrees
// (to the right) from it.
struct TrackAttachment final : scene::ComponentOf<TrackAttachment> {
    reflect::ObjectRef track;
    std::uint32_t path = 0;
    double distance = 0.0;
    bool reversed = false;
    TrackSide side = TrackSide::right;
    double sideways = 0.0;
    double height = 0.0;
    double ahead = 0.0;
    double turn = 0.0;
};

// A head's link to a junction as the TDB has it (TrSignalDirs: the
// junction node and its three values; the signals read the second, the
// branch).
struct SignalLink {
    std::uint32_t junction = 0;
    std::array<std::uint32_t, 3> values{};
    bool operator==(const SignalLink&) const = default;
};

// A signal head: the shape's sub-object it lights, its TDB item (none: a
// new one), its sigcfg type, TrSignalType's flags and angle as RTS wrote them.
// `backward`: it governs the trains running against the attachment's
// facing; `offset`: its item that many metres along the path past the
// attachment's distance. `kept`: its item stays as the converted route's
// TDB has it (where the converter could not put it on the scene's track).
// `route`, `route_path`: the way it is for, a switch's track (the object
// and its path) the trains it governs go through, facing the switch or
// trailing it (none: no way): the build works its link out from them (that
// switch, that branch) where the head is new or moved; a head left where
// the TDB has it keeps `links` as RTS wrote them.
struct SignalHead {
    std::uint32_t sub_object = 0;
    std::optional<std::uint32_t> item;
    std::string type;
    std::uint32_t flags = 0;
    float angle = 0.0f;
    bool backward = false;
    double offset = 0.0;
    bool kept = false;
    std::vector<SignalLink> links;
    reflect::ObjectRef route;
    std::uint32_t route_path = 0;
    bool operator==(const SignalHead&) const = default;
};

// What the route database (.rtsdb) says of a signal one way (its
// SignalUnit; docs/reverse/dispatcher.md): its name (the letter, "М14";
// "": none), UnitFlags (SignalUnitFlags) and DefaultAspect ("STOP"). Each
// told alone: one not told is as the project's own .rtsdb has it, with no
// unit there RTS's own (no name, 0, STOP).
struct SignalUnit {
    std::optional<std::string> name;
    std::optional<std::uint32_t> flags;
    std::optional<std::string> default_aspect;
    bool operator==(const SignalUnit&) const = default;
    [[nodiscard]] bool told() const noexcept { return name || flags || default_aspect; }
};
// UnitFlags' bits. `entry`: an entry signal, by the data only (on the
// installed routes nearly all with it are named Н, Ч, НД, 1Ч and the like,
// a few such names are without it); the console's map draws it red;
// `open`, `block`: how the console starts it, opened by itself with the
// line before it, or as an automatic block signal (both set: open). The
// other bits are not known.
namespace signal_unit_flags {
inline constexpr std::uint32_t entry = 0x1, open = 0x2, block = 0x4, known = entry | open | block;
}

// An RTS signal: `sub_objects` the SignalSubObj mask (bit n: sub-object n
// shown), the heads, the world object's StaticFlags and CollideFlags.
// `unit`: what the route database says of its heads, `unit_back`: of the
// ones for the trains the other way (`backward`: a mast with both is two
// signals to RTS, each with its unit).
struct TrackSignal final : scene::ComponentOf<TrackSignal> {
    std::uint32_t sub_objects = 0;
    std::vector<SignalHead> heads;
    std::uint32_t static_flags = 0;
    std::uint32_t collide_flags = 0;
    SignalUnit unit;
    SignalUnit unit_back;
};

// The kinds of TDB items the scene holds (formats::to_string's: "signal",
// "speed_post").
struct TrackItemsOwned final : scene::ComponentOf<TrackItemsOwned> {
    std::vector<std::string> kinds;
};

// One item of a speed post: on `track`, its `path`, `distance` along it (a
// line's: the axis's chainage), abreast of the post; its TDB item (none: a
// new one); `trains`, the flags of the trains it is for (0x20 passenger,
// 0x40 freight, 0x80 both; none: both, as RTS reads them), each item its
// own; `kept`, its item stays as the converted route's TDB has it (where the
// converter could not put it on the scene's track); `data`, its
// SpeedpostTrItemData as RTS wrote it where the post's fields do not make
// it (then written as it is).
struct SpeedPostItem {
    std::optional<std::uint32_t> item;
    reflect::ObjectRef track;
    std::uint32_t path = 0;
    double distance = 0.0;
    std::uint32_t trains = 0;
    bool kept = false;
    std::vector<float> data;
    bool operator==(const SpeedPostItem&) const = default;
};

// A plate of the sign the game writes the number on (Speed_Sign_Shape):
// its place in the shape and its turn about y (radians).
struct SpeedPostPlate {
    float x = 0.0f, y = 0.0f, z = 0.0f, turn = 0.0f;
    bool operator==(const SpeedPostPlate&) const = default;
};

// What a speed post says. Its kind by the flags (speed_post_kind): a limit
// (2), its end (2 + 1), a warning board (1), a post (neither: a kilometre
// or mile post ...); 0x10 a limit's number shown, 8 a speed on a post or
// board, 0x100 miles per hour; the trains' flags are each item's.
enum class SpeedPostKind : std::uint8_t { limit, end, warning, post };

// An RTS speed post (the world's Speedpost and its TDB SpeedPostItems):
// `flags` its SpeedpostTrItemData flags but the trains' bits; `speed`
// (km/h, or mph with 0x100) and `number` as RTS writes them; `angle` the
// sign's as RTS wrote it (radians: it faces 3/2 pi - angle, for the
// trains running the other way): kept while the post faces the way it
// says; none, or turned round, the build works it out from the
// attachment's facing (a new post has none); the items; the
// world object's Speed_Digit_Tex, plates, Speed_Text_Size (height,
// advance, raise), StaticFlags and CollideFlags. `front_number`,
// `back_number`: openRTS's two-sided post, the numbers its plates show to
// the trains running its facing and to those running the other way (each
// plate by the way it faces; a kilometre post: the kilometre that ends on
// that side, 1371 to the trains running up the chainage at 1371.000 km,
// 1372 to the others); none: `number` on every plate, as RTS writes it.
struct TrackSpeedPost final : scene::ComponentOf<TrackSpeedPost> {
    std::uint32_t flags = 0x80u;
    float speed = 0.0f;
    float number = 0.0f;
    std::optional<float> angle;
    std::vector<SpeedPostItem> items;
    std::string digit_texture;
    std::vector<SpeedPostPlate> plates;
    std::array<float, 3> text_size{};
    std::uint32_t static_flags = 0;
    std::uint32_t collide_flags = 0;
    std::optional<float> front_number;
    std::optional<float> back_number;
};

// A platform: its first end (PlatformTrItemData flags 0) where its
// attachment is, its last (flags 0xFFFF0000) `length` metres from there
// the way the attachment faces, on the same track node (the build puts it
// at the node's end where the node ends sooner). `name` (PlatformName),
// `station`, `min_wait` (s) and `passengers` as the activities read them;
// `first_item`, `last_item` its ends' TDB items (none: given by the
// build); `kept`: both stay as the converted route's TDB has them (the
// converter could not put them on the scene's track, or they are not one
// pair: their names differ, one names no other, they lie on two nodes).
struct TrackPlatform final : scene::ComponentOf<TrackPlatform> {
    std::string name;
    std::string station;
    std::uint32_t min_wait = 180;
    std::uint32_t passengers = 20;
    double length = 200.0;
    std::optional<std::uint32_t> first_item;
    std::optional<std::uint32_t> last_item;
    bool kept = false;
};

// A siding (a track the dispatcher's AI and the activities name): the same
// with its name (SidingName) only.
struct TrackSiding final : scene::ComponentOf<TrackSiding> {
    std::string name;
    double length = 200.0;
    std::optional<std::uint32_t> first_item;
    std::optional<std::uint32_t> last_item;
    bool kept = false;
};

// The PlatformTrItemData / SidingTrItemData flags of a pair's last end.
inline constexpr std::uint32_t span_last_flags = 0xFFFF0000u;

// One item of a level crossing: on `track`, its `path`, `distance` along
// it (a line's: the axis's chainage); its TDB item (none: a new one);
// `kept` as a speed post's.
struct LevelCrossingItem {
    std::optional<std::uint32_t> item;
    reflect::ObjectRef track;
    std::uint32_t path = 0;
    double distance = 0.0;
    bool kept = false;
    bool operator==(const LevelCrossingItem&) const = default;
};

// An RTS level crossing (the world's LevelCr): LevelCrParameters (the time
// and distance a train's approach closes it), CrashProbability,
// LevelCrData (flags, its tracks: one item each), LevelCrTiming (initial,
// serious, the gates' animation, s); its items; its road items (the road
// database's TrItemIds, kept as they are: none for a new one); the world
// object's StaticFlags and CollideFlags.
struct TrackLevelCrossing final : scene::ComponentOf<TrackLevelCrossing> {
    std::array<float, 2> parameters{25.0f, 50.0f};
    float crash_probability = 0.0f;
    std::uint32_t flags = 0;
    std::uint32_t tracks = 0;
    std::array<float, 3> timing{60.0f, 60.0f, 5.0f};
    std::vector<LevelCrossingItem> items;
    std::vector<std::uint32_t> road_items;
    std::uint32_t static_flags = 0;
    std::uint32_t collide_flags = 0;
};

// A two-sided post's text on each plate (Speed_Sign_Shape's order), the
// post's world rotation and the way its trains run (radians from north
// towards east) given; none when it is not two-sided.
[[nodiscard]] std::vector<std::string> speed_post_plate_texts(const TrackSpeedPost& post, const glm::quat& rotation, double travel);

// The trains' flags of SpeedpostTrItemData (each item's).
inline constexpr std::uint32_t speed_post_trains_mask = 0xE0u;

[[nodiscard]] SpeedPostKind speed_post_kind(std::uint32_t flags) noexcept;
// `flags` made of that kind (its other bits kept).
[[nodiscard]] std::uint32_t speed_post_flags(std::uint32_t flags, SpeedPostKind kind) noexcept;
// An item's SpeedpostTrItemData: its own `data`, else the post's fields
// with its trains' flags and `angle`, in RTS's order.
[[nodiscard]] std::vector<float> speed_post_data(const TrackSpeedPost& post, const SpeedPostItem& item, float angle);
// The post's fields and an item's trains read from RTS's values (the
// first item's make the post's); false when the values are not RTS's form.
bool read_speed_post_data(std::span<const float> data, TrackSpeedPost& post, SpeedPostItem& item);
// The way the trains a post's angle is for run (radians from north towards
// east): the sign faces 3/2 pi - angle, the trains come towards it.
[[nodiscard]] double speed_post_travel(float angle) noexcept;
// The angle of a post for the trains running `travel` (in [0, 2 pi)).
[[nodiscard]] float speed_post_angle(double travel) noexcept;

// An object on the track the game places (a signal, a speed post, a level
// crossing; a model with a TrackAttachment alone: shown, no item).
[[nodiscard]] bool is_track_item_object(const scene::Object& object) noexcept;
// A platform or a siding (its items only: no world object).
[[nodiscard]] bool is_track_span_object(const scene::Object& object) noexcept;

// A head's key in TrackIds ("s <object id>/<sub-object>").
[[nodiscard]] std::string signal_head_key(scene::ObjectId object, std::uint32_t sub_object);
// A speed post's item's key in TrackIds ("p <object id>/<index>").
[[nodiscard]] std::string speed_post_item_key(scene::ObjectId object, std::uint32_t index);
// A platform's or siding's end's key ("pl <object id>/<0 first, 1 last>",
// "sd ...").
[[nodiscard]] std::string span_item_key(scene::ObjectId object, bool siding, std::uint32_t end);
// A level crossing's item's key ("lc <object id>/<index>").
[[nodiscard]] std::string crossing_item_key(scene::ObjectId object, std::uint32_t index);

// TrackAttachment, TrackSignal, TrackSpeedPost, TrackPlatform, TrackSiding,
// TrackLevelCrossing, TrackItemsOwned (register_track_components registers
// them too).
void register_track_item_components(scene::Registry& registry);

} // namespace openrts::track

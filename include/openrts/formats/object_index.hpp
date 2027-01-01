// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/core/vfs.hpp>
#include <openrts/formats/route_world.hpp>

// RTS's global objects (docs/reverse/track.md, "Track retarders"):
// `<route>/<route>.objectindex` (SIMRTS…JINX0D0o, UTF-16 text), written by
// RTS's route utility. GlobalObjectTypes ( ObjectType ( ID Type Name
// Filename [ObjDescr] ) … ) and GlobalObjectRefs ( Ref ( ID ObjType ObjUiD
// Position QDirection [Name] [Filename] [ObjDescr] ) … ). Type 2 is a track
// retarder, 1 a loading object (not read yet).
namespace openrts::formats {

inline constexpr std::uint32_t object_type_loading = 1;
inline constexpr std::uint32_t object_type_retarder = 2;

// Point ( X Y Z MaxY MaxEffRadius EffDecline [Animation ( … )] ).
struct RetarderPoint {
    float x{}, y{}, z{};  // in the object's frame, as written (RTS mirrors X)
    float max_y{};        // read, used by nothing found (UNKNOWN)
    float radius{};       // MaxEffRadius, m: the whole force within it
    float decline{};      // EffDecline, N per m beyond the radius; 0: none beyond
    bool animated = false; // an Animation block (its frame shows the setting)
};

// A retarder's description (ObjDescr, or ESD_Retarder in a shape's .sd):
// only the blocks given, as each one replaces its own over the ones before
// (RTS 0x4ED400).
struct RetarderDescription {
    std::optional<std::array<float, 2>> force_range; // BrakeForceRange ( min max ), N
    std::optional<float> initial_state;              // InitialState, %
    std::optional<std::vector<RetarderPoint>> points; // Points
    std::optional<std::string> sound;                // Sound ( file.sms )
};

struct GlobalObjectType {
    std::uint32_t id{};
    std::uint32_t type{}; // object_type_*
    std::string name;
    std::string filename; // the shape
    std::optional<RetarderDescription> retarder; // its ObjDescr, a retarder's
};

struct GlobalObjectRef {
    std::uint32_t id{};
    std::uint32_t object_type{}; // GlobalObjectType::id
    std::uint32_t uid{};         // ObjUiD: the world object it stands for
    RoutePosition position;
    std::array<float, 4> rotation{0.0f, 0.0f, 0.0f, 1.0f}; // QDirection as written (x y z w)
    std::string name;
    std::string filename; // its own shape, empty: the type's
    std::optional<RetarderDescription> retarder; // its ObjDescr, a retarder's
};

struct ObjectIndex {
    std::vector<GlobalObjectType> types;
    std::vector<GlobalObjectRef> refs;
    std::string error;
    [[nodiscard]] bool ok() const noexcept { return error.empty(); }
};

[[nodiscard]] ObjectIndex parse_object_index(std::string_view bytes);
// A shape's .sd: its ESD_Retarder block, none when it has none.
[[nodiscard]] std::optional<RetarderDescription> parse_shape_retarder(std::string_view bytes);

// A retarder as RTS makes it of a ref: its description put together from,
// in turn, the ref's shape's .sd (when it names one), its type's shape's
// .sd, its type's ObjDescr and its own ObjDescr (RTS 0x4DBDF8).
struct RouteRetarder {
    std::uint32_t id{}; // the ref's
    std::string name;   // the ref's, else its type's
    std::string shape;
    RoutePosition position;
    std::array<float, 4> rotation{0.0f, 0.0f, 0.0f, 1.0f};
    float min_force{}, max_force{}; // N
    std::vector<RetarderPoint> points;
    std::vector<float> initial; // % by point
    std::string sound;
};

struct RouteRetarders {
    bool has_file = false; // an .objectindex was read
    std::vector<RouteRetarder> retarders;
    std::string error; // a file that exists but did not read
};

// The route's .objectindex: `<route>/<RouteID>.objectindex`, else
// `<route>/<folder>.objectindex`, else the only one of the folder.
[[nodiscard]] RouteRetarders load_route_retarders(const core::Vfs& vfs, const core::VirtualPath& route);

} // namespace openrts::formats

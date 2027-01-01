// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// ZDSimulator's scenery as its route keeps it: the models (.dmd, a text
// TriMesh), the object types (objects.ref: a name, its model and textures,
// under section flags) and the map (route1.map: every object placed). Read
// as they are; the converter (tools/zds-convert) makes RTS's shapes of them.

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <openrts/formats/zds_route.hpp>

namespace openrts::formats {

// One TriMesh of a .dmd ("New object"): vertices in ZDS's axes (x right, y
// along, z up), triangles (0-based, counter-clockwise seen from their front),
// texture vertices (u, v; v down from the image's top, as MSTS's) and their
// triangles.
struct ZdsMesh {
    std::vector<ZdsPoint> vertices;
    std::vector<std::array<std::uint32_t, 3>> faces;
    std::vector<std::array<double, 2>> uvs;
    std::vector<std::array<std::uint32_t, 3>> uv_faces; // one a face, or none
};

struct ZdsModel {
    std::vector<ZdsMesh> meshes;
    std::string error;
    [[nodiscard]] bool ok() const noexcept { return error.empty(); }
};

[[nodiscard]] ZdsModel parse_zds_model(std::string_view text);
[[nodiscard]] ZdsModel load_zds_model(const std::filesystem::path& file);

// An object type of objects.ref: `name<TAB>\models\x.dmd<TAB>\textures\t.bmp
// [<TAB>more textures: its _night, _snow variants]`, the section flags above
// it ([shadow] / [not_shadow], [smooth] / [not_smooth], [mipmap] /
// [not_mipmap], [optional]) in force. Paths relative to the route's folder.
struct ZdsObjectType {
    std::string name;
    std::string model;
    std::vector<std::string> textures;
    bool shadow = true;
    bool smooth = false;
    bool mipmap = true;
    bool optional = false;
};

struct ZdsObjectTypes {
    std::vector<ZdsObjectType> types; // a name given twice: the last
    std::unordered_map<std::string, std::size_t> index; // its name in lower case -> types
    // route1.map keeps a name's first 20 characters (Kyiv-Poltava's
    // `big_st_Boryspil_elev` is objects.ref's `big_st_Boryspil_elevator`):
    // a longer name's first 20 in lower case -> types (the last given).
    static constexpr std::size_t map_name_length = 20;
    std::unordered_map<std::string, std::size_t> cut_index;
    std::vector<std::string> warnings;
    std::string error;
    [[nodiscard]] bool ok() const noexcept { return error.empty(); }
    [[nodiscard]] const ZdsObjectType* find(std::string_view name) const;
};

[[nodiscard]] ZdsObjectTypes parse_zds_object_types(std::string_view text);
[[nodiscard]] ZdsObjectTypes load_zds_object_types(const std::filesystem::path& route_folder);

// A placed object of route1.map: `Name,X,Y,Z,AngleX,AngleY,AngleZ;` in the
// track's frame (ZDS's axes, the same as route1.trk's), the angles in
// degrees: AngleZ the heading clockwise from +y (MSTS's heading), AngleX
// the pitch, + down the way it faces (the track database's), AngleY a roll
// (0 in every route seen).
struct ZdsMapObject {
    std::string name;
    ZdsPoint position;
    double angle_x{}, angle_y{}, angle_z{};
    // The lone line after it, when there is one: its caption (a picket's
    // number, a signal's liter: `signal_exit,...;` then `Н21`).
    std::string caption;
};

struct ZdsMap {
    std::vector<ZdsMapObject> objects;
    std::vector<std::string> warnings;
    std::string error;
    [[nodiscard]] bool ok() const noexcept { return error.empty(); }
};

[[nodiscard]] ZdsMap parse_zds_map(std::string_view text);
[[nodiscard]] ZdsMap load_zds_map(const std::filesystem::path& route_folder);

} // namespace openrts::formats

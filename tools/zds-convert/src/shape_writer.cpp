// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "shape_writer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/vec2.hpp>

#include "msts_text.hpp"

namespace openrts::zds {
namespace {

namespace fs = std::filesystem;

// ZDS's axes (x right, y along, z up) as MSTS's (x, y up, z along).
[[nodiscard]] glm::dvec3 msts(const formats::ZdsPoint& p) { return {p.x, p.z, p.y}; }

template <typename Key>
struct Table {
    std::map<Key, std::uint32_t> index;
    std::vector<Key> values;
    std::uint32_t add(const Key& key) {
        const auto [it, inserted] = index.try_emplace(key, static_cast<std::uint32_t>(values.size()));
        if (inserted) values.push_back(key);
        return it->second;
    }
};

using Triple = std::array<std::int64_t, 3>;
using Pair = std::array<std::int64_t, 2>;

[[nodiscard]] Triple quantised(const glm::dvec3& v, const double step) {
    return {std::llround(v.x / step), std::llround(v.y / step), std::llround(v.z / step)};
}

// A long list of numbers in lines of `per_line`.
void append_list(std::string& text, const std::vector<std::uint32_t>& values, const std::string& indent, const std::size_t per_line = 48) {
    for (std::size_t i = 0; i < values.size(); ++i) {
        if (i % per_line == 0) text += "\r\n" + indent;
        else text += ' ';
        text += std::to_string(values[i]);
    }
}

// The .sd's ESD_LightSources, empty for none; its lines CR LF as the rest.
[[nodiscard]] std::string lamps(const std::vector<formats::ShapeLight>& lights) {
    if (lights.empty()) return {};
    const auto block = formats::write_shape_lights(lights, "\t");
    std::string out = "\tESD_";
    for (std::size_t i = 1; i < block.size(); ++i) {
        if (block[i] == '\n') out += '\r';
        out += block[i];
    }
    return out;
}

} // namespace

WrittenShape write_shape(const formats::ZdsModel& model, const ShapeOptions& options, const fs::path& folder, const std::string& name) {
    WrittenShape result;
    constexpr double position_step = 1e-4; // 0.1 mm
    constexpr double normal_step = 1e-4;
    constexpr double uv_step = 1e-5;
    const double crease = std::cos(60.0 * 3.14159265358979323846 / 180.0);

    // The triangles in MSTS's axes, the corners the other way round.
    struct Corner {
        glm::dvec3 p;
        glm::dvec2 uv;
    };
    struct Triangle {
        std::array<Corner, 3> c;
        glm::dvec3 normal; // unit, the front's
        glm::dvec3 area;   // the cross product (area-weighted)
    };
    std::vector<Triangle> triangles;
    for (const auto& mesh : model.meshes) {
        for (std::size_t f = 0; f < mesh.faces.size(); ++f) {
            const auto& face = mesh.faces[f];
            Triangle t{};
            const std::array<std::uint32_t, 3> order{0, 2, 1};
            for (std::size_t k = 0; k < 3; ++k) {
                const auto corner = order[k];
                t.c[k].p = msts(mesh.vertices[face[corner]]);
                if (!mesh.uv_faces.empty()) {
                    const auto& uv = mesh.uvs[mesh.uv_faces[f][corner]];
                    t.c[k].uv = {uv[0], options.v_from_bottom ? 1.0 - uv[1] : uv[1]};
                }
            }
            t.area = glm::cross(t.c[1].p - t.c[0].p, t.c[2].p - t.c[0].p);
            const double length = glm::length(t.area);
            if (!(length > 1e-12)) continue; // no area: nothing to draw
            t.normal = t.area / length;
            triangles.push_back(t);
        }
    }
    if (triangles.empty()) {
        result.error = "no triangles with an area";
        return result;
    }

    // Smooth normals: a corner takes the faces round its point that meet
    // its own under 60 degrees.
    std::map<Triple, std::vector<std::uint32_t>> faces_at;
    if (options.smooth) {
        for (std::uint32_t i = 0; i < triangles.size(); ++i)
            for (const auto& corner : triangles[i].c) faces_at[quantised(corner.p, position_step)].push_back(i);
    }

    Table<Triple> points;
    Table<Triple> normals;
    Table<Pair> uvs;
    Table<std::array<std::uint32_t, 3>> vertices;
    std::vector<std::uint32_t> indices, face_normals;
    result.low = glm::dvec3(1e300);
    result.high = glm::dvec3(-1e300);
    for (std::uint32_t i = 0; i < triangles.size(); ++i) {
        const auto& t = triangles[i];
        face_normals.push_back(normals.add(quantised(t.normal, normal_step)));
        for (const auto& corner : t.c) {
            glm::dvec3 n = t.normal;
            if (options.smooth) {
                glm::dvec3 sum{0.0};
                for (const auto other : faces_at[quantised(corner.p, position_step)])
                    if (glm::dot(triangles[other].normal, t.normal) >= crease) sum += triangles[other].area;
                if (glm::length(sum) > 1e-12) n = glm::normalize(sum);
            }
            const auto point = points.add(quantised(corner.p, position_step));
            const auto normal = normals.add(quantised(n, normal_step));
            const auto uv = uvs.add({std::llround(corner.uv.x / uv_step), std::llround(corner.uv.y / uv_step)});
            indices.push_back(vertices.add({point, normal, uv}));
            result.low = glm::min(result.low, corner.p);
            result.high = glm::max(result.high, corner.p);
        }
    }
    result.vertices = vertices.values.size();
    result.triangles = triangles.size();

    const auto centre = (result.low + result.high) * 0.5;
    const double radius = glm::length(result.high - result.low) * 0.5;
    // A big one (a station, a field) seen from further than the rest.
    const double distance = radius > 500.0 ? (std::max)(options.distance, radius + 1500.0) : options.distance;
    const bool textured = !options.image.empty();
    // An image with clear parts takes BlendATexDiff, as RTS's leaves and
    // fences do: RTS (and openRTS, rts_material.cpp) alpha-tests only the
    // BlendATex shaders, TexDiff draws its clear texels black. Its alpha test
    // on (a cut-out; MSAA's alpha to coverage keeps a soft edge soft), off
    // for glass (blended).
    const bool clear = textured && options.alpha != TextureAlpha::opaque;
    const bool blended = clear;
    const bool cut_out = clear && !options.translucent;
    std::string s = "SIMISA@@@@@@@@@@JINX0s1t______\r\n\r\nshape (\r\n\tshape_header ( 00000000 00000000 )\r\n";
    s += "\tvolumes ( 1\r\n\t\tvol_sphere (\r\n" + format("\t\t\tvector ( %.6g %.6g %.6g ) %.6g\r\n", centre.x, centre.y, centre.z, radius) + "\t\t)\r\n\t)\r\n";
    s += std::string("\tshader_names ( 1\r\n\t\tnamed_shader ( ") + (blended ? "BlendATexDiff" : "TexDiff") + " )\r\n\t)\r\n";
    s += "\ttexture_filter_names ( 1\r\n\t\tnamed_filter_mode ( MipLinear )\r\n\t)\r\n";
    s += format("\tpoints ( %zu\r\n", points.values.size());
    for (const auto& p : points.values) s += format("\t\tpoint ( %.6g %.6g %.6g )\r\n", p[0] * position_step, p[1] * position_step, p[2] * position_step);
    s += format("\t)\r\n\tuv_points ( %zu\r\n", uvs.values.size());
    for (const auto& uv : uvs.values) s += format("\t\tuv_point ( %.6g %.6g )\r\n", uv[0] * uv_step, uv[1] * uv_step);
    s += format("\t)\r\n\tnormals ( %zu\r\n", normals.values.size());
    for (const auto& n : normals.values) s += format("\t\tvector ( %.6g %.6g %.6g )\r\n", n[0] * normal_step, n[1] * normal_step, n[2] * normal_step);
    s += "\t)\r\n\tsort_vectors ( 0\r\n\t)\r\n\tcolours ( 0 )\r\n\tmatrices ( 1\r\n\t\tmatrix MAIN ( 1 0 0 0 1 0 0 0 1 0 0 0 )\r\n\t)\r\n";
    if (textured) {
        s += "\timages ( 1\r\n\t\timage ( " + options.image + " )\r\n\t)\r\n\ttextures ( 1\r\n\t\ttexture ( 0 0 -5 ff000000 )\r\n\t)\r\n";
    } else {
        s += "\timages ( 0\r\n\t)\r\n\ttextures ( 0\r\n\t)\r\n";
    }
    s += "\tlight_materials ( 0 )\r\n\tlight_model_cfgs ( 1\r\n\t\tlight_model_cfg ( 00000000\r\n\t\t\tuv_ops ( 1\r\n\t\t\t\tuv_op_copy ( 1 0 )\r\n"
         "\t\t\t)\r\n\t\t)\r\n\t)\r\n\tvtx_states ( 1\r\n\t\tvtx_state ( 00000000 0 -5 0 00000002 )\r\n\t)\r\n";
    s += std::string("\tprim_states ( 1\r\n\t\tprim_state ( 00000000 0\r\n\t\t\ttex_idxs ( ") + (textured ? "1 0" : "0") + " ) 0 0 " +
         (cut_out ? "1" : "0") + " 0 1\r\n\t\t)\r\n\t)\r\n";
    const auto faces = triangles.size(), index_count = indices.size();
    s += "\tlod_controls ( 1\r\n\t\tlod_control (\r\n\t\t\tdistance_levels_header ( 0 )\r\n\t\t\tdistance_levels ( 1\r\n\t\t\t\tdistance_level (\r\n"
         "\t\t\t\t\tdistance_level_header (\r\n" +
         format("\t\t\t\t\t\tdlevel_selection ( %.0f )\r\n", distance) + "\t\t\t\t\t\thierarchy ( 1 -1 )\r\n\t\t\t\t\t)\r\n" +
         "\t\t\t\t\tsub_objects ( 1\r\n\t\t\t\t\t\tsub_object (\r\n\t\t\t\t\t\t\tsub_object_header ( 00000400 -1 -1 000001d2 000001c4\r\n" +
         format("\t\t\t\t\t\t\t\tgeometry_info ( %zu 1 0 %zu 0 0 1 0 0 0\r\n", faces, index_count) +
         "\t\t\t\t\t\t\t\t\tgeometry_nodes ( 1\r\n\t\t\t\t\t\t\t\t\t\tgeometry_node ( 1 0 0 0 0\r\n" +
         format("\t\t\t\t\t\t\t\t\t\t\tcullable_prims ( 1 %zu %zu )\r\n", faces, index_count) +
         "\t\t\t\t\t\t\t\t\t\t)\r\n\t\t\t\t\t\t\t\t\t)\r\n\t\t\t\t\t\t\t\t\tgeometry_node_map ( 1 0 )\r\n\t\t\t\t\t\t\t\t)\r\n"
         "\t\t\t\t\t\t\t\tsubobject_shaders ( 1 0 )\r\n\t\t\t\t\t\t\t\tsubobject_light_cfgs ( 1 0 ) 1\r\n\t\t\t\t\t\t\t)\r\n";
    s += format("\t\t\t\t\t\t\tvertices ( %zu\r\n", vertices.values.size());
    for (const auto& v : vertices.values)
        s += format("\t\t\t\t\t\t\t\tvertex ( 00000000 %u %u ffffffff ff000000\r\n\t\t\t\t\t\t\t\t\tvertex_uvs ( 1 %u )\r\n\t\t\t\t\t\t\t\t)\r\n", v[0], v[1], v[2]);
    s += "\t\t\t\t\t\t\t)\r\n\t\t\t\t\t\t\tvertex_sets ( 1\r\n" + format("\t\t\t\t\t\t\t\tvertex_set ( 0 0 %zu )\r\n", vertices.values.size()) +
         "\t\t\t\t\t\t\t)\r\n\t\t\t\t\t\t\tprimitives ( 2\r\n\t\t\t\t\t\t\t\tprim_state_idx ( 0 )\r\n\t\t\t\t\t\t\t\tindexed_trilist (\r\n" +
         format("\t\t\t\t\t\t\t\t\tvertex_idxs ( %zu", index_count);
    append_list(s, indices, "\t\t\t\t\t\t\t\t\t\t");
    s += " )\r\n" + format("\t\t\t\t\t\t\t\t\tnormal_idxs ( %zu", faces);
    std::vector<std::uint32_t> normal_pairs;
    for (const auto n : face_normals) {
        normal_pairs.push_back(n);
        normal_pairs.push_back(3);
    }
    append_list(s, normal_pairs, "\t\t\t\t\t\t\t\t\t\t");
    s += " )\r\n" + format("\t\t\t\t\t\t\t\t\tflags ( %zu", faces);
    std::string flags;
    for (std::size_t i = 0; i < faces; ++i) flags += (i % 16 == 0 ? "\r\n\t\t\t\t\t\t\t\t\t\t" : " ") + std::string("00000000");
    s += flags + " )\r\n\t\t\t\t\t\t\t\t)\r\n\t\t\t\t\t\t\t)\r\n\t\t\t\t\t\t)\r\n\t\t\t\t\t)\r\n\t\t\t\t)\r\n\t\t\t)\r\n\t\t)\r\n\t)\r\n)\r\n";

    std::error_code ec;
    fs::create_directories(folder, ec);
    const auto stem = fs::path(std::u8string(name.begin(), name.end()));
    bool ok = options.packed ? write_packed(folder / (stem.u8string() + u8".s"), s) : write_unicode(folder / (stem.u8string() + u8".s"), s);
    // No ESD_Bounding_Box: RTS and openRTS walk the engineer among an
    // object's boxes (a box is solid; his head in one pushes him out across
    // its nearer side), and a ZDS model's box is the whole of a station with
    // its platforms or a field 700 m wide: stepping off a cab there threw
    // him hundreds of metres (testers, 2026-11-30). Without boxes he walks
    // on the model's own surfaces.
    const std::string sd = "SIMISA@@@@@@@@@@JINX0t1t______\r\n\r\nshape ( " + name + ".s\r\n\tESD_Detail_Level ( 0 )\r\n" +
                           format("\tESD_Alternative_Texture ( %d )\r\n", (options.night ? 256 : 0) | (options.snow ? 1 : 0)) + lamps(options.lights) + ")\r\n";
    ok = write_unicode(folder / (stem.u8string() + u8".sd"), sd) && ok;
    if (!ok) result.error = "cannot write " + (folder / stem).string() + ".s";
    if (result.vertices > 65535) result.error = "more than 65535 vertices (" + std::to_string(result.vertices) + ")";
    return result;
}

} // namespace openrts::zds

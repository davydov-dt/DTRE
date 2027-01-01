// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/formats/zds_scenery.hpp>
#include <openrts/core/core.hpp>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <sstream>
#include <unordered_map>

namespace openrts::formats {
namespace {

[[nodiscard]] std::string_view trim(std::string_view text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) text.remove_prefix(1);
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.remove_suffix(1);
    return text;
}

[[nodiscard]] std::string lower(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

[[nodiscard]] std::vector<std::string_view> words(std::string_view text) {
    std::vector<std::string_view> out;
    std::size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && std::isspace(static_cast<unsigned char>(text[i]))) ++i;
        const auto start = i;
        while (i < text.size() && !std::isspace(static_cast<unsigned char>(text[i]))) ++i;
        if (i > start) out.push_back(text.substr(start, i - start));
    }
    return out;
}

[[nodiscard]] bool number(std::string_view text, double& out) {
    text = trim(text);
    if (text.empty()) return false;
    const std::string copy(text);
    char* end = nullptr;
    out = std::strtod(copy.c_str(), &end);
    return end && *end == '\0';
}

[[nodiscard]] std::string read_file(const std::filesystem::path& file, bool& ok) {
    std::ifstream in(file, std::ios::binary);
    ok = static_cast<bool>(in);
    return ok ? std::string(std::istreambuf_iterator<char>(in), {}) : std::string();
}

} // namespace

ZdsModel parse_zds_model(const std::string_view text) {
    ZdsModel model;
    enum class Part { none, vertices, faces, uvs, uv_faces } part = Part::none;
    std::size_t line_number = 0;
    std::size_t at = 0;
    while (at <= text.size()) {
        const auto end = text.find('\n', at);
        const auto line = trim(text.substr(at, end == std::string_view::npos ? std::string_view::npos : end - at));
        at = end == std::string_view::npos ? text.size() + 1 : end + 1;
        ++line_number;
        if (line.empty()) continue;
        if (line.starts_with("New object")) {
            model.meshes.emplace_back();
            part = Part::none;
            continue;
        }
        if (line == "Mesh vertices:") part = Part::vertices;
        else if (line == "Mesh faces:") part = Part::faces;
        else if (line == "Texture vertices:") part = Part::uvs;
        else if (line == "Texture faces:") part = Part::uv_faces;
        else if (line.starts_with("end") || line.ends_with(":") || line.ends_with("()") || line.starts_with("num")) part = Part::none;
        if (part == Part::none || line.ends_with(":")) continue;
        if (model.meshes.empty()) model.meshes.emplace_back();
        auto& mesh = model.meshes.back();
        const auto values = words(line);
        if (values.size() < (part == Part::uvs ? 2u : 3u)) continue;
        if (part == Part::vertices || part == Part::uvs) {
            double v[3]{};
            bool good = true;
            for (std::size_t k = 0; k < (part == Part::uvs ? 2u : 3u); ++k) good = good && number(values[k], v[k]);
            if (!good) continue;
            if (part == Part::vertices) mesh.vertices.push_back({v[0], v[1], v[2]});
            else mesh.uvs.push_back({v[0], v[1]});
        } else {
            std::array<std::uint32_t, 3> face{};
            bool good = true;
            for (std::size_t k = 0; k < 3; ++k) {
                double v{};
                good = good && number(values[k], v) && v >= 1.0;
                if (good) face[k] = static_cast<std::uint32_t>(v) - 1; // the file counts from 1
            }
            if (!good) continue;
            (part == Part::faces ? mesh.faces : mesh.uv_faces).push_back(face);
        }
    }
    // Objects of one geometry, the same vertices and faces (an animation's
    // frames: Kyiv-Poltava's gazon_2_1.dmd has 100, road_cross_55.dmd 3;
    // the texture vertices given once, with the last): one kept, with the
    // texture of the one that has it.
    {
        const auto same = [](const ZdsMesh& a, const ZdsMesh& b) {
            if (a.vertices.size() != b.vertices.size() || a.faces != b.faces) return false;
            for (std::size_t i = 0; i < a.vertices.size(); ++i) {
                const auto& p = a.vertices[i];
                const auto& q = b.vertices[i];
                if (std::abs(p.x - q.x) > 1e-6 || std::abs(p.y - q.y) > 1e-6 || std::abs(p.z - q.z) > 1e-6) return false;
            }
            return true;
        };
        std::vector<ZdsMesh> kept;
        for (auto& mesh : model.meshes) {
            const auto it = std::find_if(kept.begin(), kept.end(), [&](const ZdsMesh& k) { return same(k, mesh); });
            if (it == kept.end()) {
                kept.push_back(std::move(mesh));
            } else if (it->uv_faces.empty() && !mesh.uv_faces.empty()) {
                it->uvs = std::move(mesh.uvs);
                it->uv_faces = std::move(mesh.uv_faces);
            }
        }
        model.meshes = std::move(kept);
    }
    // Faces past their vertices dropped; texture faces kept only one a face.
    for (auto& mesh : model.meshes) {
        const auto vertices = static_cast<std::uint32_t>(mesh.vertices.size());
        const auto uvs = static_cast<std::uint32_t>(mesh.uvs.size());
        bool uv_ok = mesh.uv_faces.size() == mesh.faces.size();
        for (const auto& f : mesh.uv_faces) uv_ok = uv_ok && f[0] < uvs && f[1] < uvs && f[2] < uvs;
        if (!uv_ok) mesh.uv_faces.clear();
        std::vector<std::array<std::uint32_t, 3>> faces, uv_faces;
        for (std::size_t i = 0; i < mesh.faces.size(); ++i) {
            const auto& f = mesh.faces[i];
            if (f[0] >= vertices || f[1] >= vertices || f[2] >= vertices) continue;
            faces.push_back(f);
            if (!mesh.uv_faces.empty()) uv_faces.push_back(mesh.uv_faces[i]);
        }
        mesh.faces = std::move(faces);
        mesh.uv_faces = std::move(uv_faces);
    }
    std::erase_if(model.meshes, [](const ZdsMesh& mesh) { return mesh.faces.empty(); });
    if (model.meshes.empty()) model.error = "no triangles";
    return model;
}

ZdsModel load_zds_model(const std::filesystem::path& file) {
    bool ok = false;
    const auto bytes = read_file(file, ok);
    if (!ok) return {.error = "cannot read " + core::path_text(file)};
    return parse_zds_model(bytes);
}

const ZdsObjectType* ZdsObjectTypes::find(const std::string_view name) const {
    // Names as ZDS compares them, its case ignored (PROBABLE).
    const auto key = lower(name);
    if (const auto it = index.find(key); it != index.end()) return &types[it->second];
    // A name route1.map cut to its first 20 characters (CONFIRMED on the
    // Steam routes: no map name is longer, the cut ones match objects.ref's).
    if (key.size() == map_name_length)
        if (const auto it = cut_index.find(key); it != cut_index.end()) return &types[it->second];
    return nullptr;
}

ZdsObjectTypes parse_zds_object_types(const std::string_view bytes) {
    ZdsObjectTypes out;
    const auto text = zds_text(bytes);
    ZdsObjectType flags;
    std::istringstream lines(text);
    std::string raw;
    std::size_t number_of_line = 0;
    while (std::getline(lines, raw)) {
        ++number_of_line;
        auto line = trim(raw);
        if (number_of_line == 1 && line.starts_with("\xEF\xBB\xBF")) line.remove_prefix(3);
        if (line.empty() || line.front() == ';') continue;
        if (line.front() == '[') {
            const auto flag = lower(trim(line.substr(1, line.find(']') == std::string_view::npos ? std::string_view::npos : line.find(']') - 1)));
            if (flag == "shadow") flags.shadow = true;
            else if (flag == "not_shadow") flags.shadow = false;
            else if (flag == "smooth") flags.smooth = true;
            else if (flag == "not_smooth") flags.smooth = false;
            else if (flag == "mipmap") flags.mipmap = true;
            else if (flag == "not_mipmap") flags.mipmap = false;
            else if (flag == "optional") flags.optional = true;
            else out.warnings.push_back("objects.ref:" + std::to_string(number_of_line) + ": section [" + flag + "] not known");
            continue;
        }
        const auto columns = words(line);
        if (columns.size() < 2) {
            out.warnings.push_back("objects.ref:" + std::to_string(number_of_line) + ": skipped (" + std::string(line) + ")");
            continue;
        }
        ZdsObjectType type = flags;
        type.name = std::string(columns[0]);
        type.model = std::string(columns[1]);
        for (std::size_t k = 2; k < columns.size(); ++k) type.textures.emplace_back(columns[k]);
        const auto key = lower(type.name);
        if (out.index.contains(key)) out.warnings.push_back("objects.ref:" + std::to_string(number_of_line) + ": " + type.name + " given again (this one taken)");
        out.index[key] = out.types.size();
        if (key.size() > ZdsObjectTypes::map_name_length) out.cut_index[key.substr(0, ZdsObjectTypes::map_name_length)] = out.types.size();
        out.types.push_back(std::move(type));
    }
    if (out.types.empty()) out.error = "objects.ref names no objects";
    return out;
}

ZdsObjectTypes load_zds_object_types(const std::filesystem::path& route_folder) {
    bool ok = false;
    const auto bytes = read_file(route_folder / "objects.ref", ok);
    if (!ok) return {.error = "no objects.ref"};
    return parse_zds_object_types(bytes);
}

ZdsMap parse_zds_map(const std::string_view bytes) {
    ZdsMap out;
    const auto text = zds_text(bytes);
    std::istringstream lines(text);
    std::string raw;
    std::size_t number_of_line = 0;
    while (std::getline(lines, raw)) {
        ++number_of_line;
        auto line = trim(raw);
        if (number_of_line == 1 && line.starts_with("\xEF\xBB\xBF")) line.remove_prefix(3);
        if (line.empty() || line.front() == ';') continue;
        if (line.back() == ';') line.remove_suffix(1);
        std::vector<std::string_view> fields;
        std::size_t from = 0;
        while (from <= line.size()) {
            const auto comma = line.find(',', from);
            fields.push_back(trim(line.substr(from, comma == std::string_view::npos ? std::string_view::npos : comma - from)));
            if (comma == std::string_view::npos) break;
            from = comma + 1;
        }
        // A lone word after an object: its caption.
        if (fields.size() == 1 && !fields[0].empty() && !out.objects.empty() && out.objects.back().caption.empty()) {
            out.objects.back().caption = std::string(fields[0]);
            continue;
        }
        ZdsMapObject object;
        double v[6]{};
        bool good = fields.size() >= 7 && !fields[0].empty();
        for (std::size_t k = 0; good && k < 6; ++k) good = number(fields[k + 1], v[k]);
        if (!good) {
            out.warnings.push_back("route1.map:" + std::to_string(number_of_line) + ": skipped (" + std::string(line.substr(0, 80)) + ")");
            continue;
        }
        object.name = std::string(fields[0]);
        object.position = {v[0], v[1], v[2]};
        object.angle_x = v[3];
        object.angle_y = v[4];
        object.angle_z = v[5];
        out.objects.push_back(std::move(object));
    }
    if (out.objects.empty()) out.error = "route1.map places no objects";
    return out;
}

ZdsMap load_zds_map(const std::filesystem::path& route_folder) {
    bool ok = false;
    const auto bytes = read_file(route_folder / "route1.map", ok);
    if (!ok) return {.error = "no route1.map"};
    return parse_zds_map(bytes);
}

} // namespace openrts::formats

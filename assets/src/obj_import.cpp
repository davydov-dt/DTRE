// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// OBJ with its MTL (assets/model_import.hpp): openRTS's own reader of the
// format as programs write it, not of everything its papers describe (its
// curved surfaces are left out).

#include <openrts/assets/model_import.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstring>
#include <functional>
#include <map>

#include <openrts/core/hash.hpp>

#include "model_builder.hpp"

namespace openrts::assets {

namespace {

using detail::as_utf8;
using detail::lower_ascii;
using Vec3 = std::array<double, 3>;
using Vec2 = std::array<double, 2>;

Vec3 operator-(const Vec3& a, const Vec3& b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
Vec3 cross(const Vec3& a, const Vec3& b) { return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]}; }
double dot(const Vec3& a, const Vec3& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
Vec3 unit_of(const Vec3& a) {
    const double length = std::sqrt(dot(a, a));
    return length > 0.0 && std::isfinite(length) ? Vec3{a[0] / length, a[1] / length, a[2] / length} : Vec3{0.0, 1.0, 0.0};
}

bool blank(const char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\v' || c == '\f'; }

std::string_view trimmed(std::string_view text) {
    while (!text.empty() && blank(text.front())) text.remove_prefix(1);
    while (!text.empty() && blank(text.back())) text.remove_suffix(1);
    return text;
}

// The next word of a line, taken off it.
std::string_view word(std::string_view& line) {
    line = trimmed(line);
    std::size_t end = 0;
    while (end < line.size() && !blank(line[end])) ++end;
    const auto out = line.substr(0, end);
    line.remove_prefix(end);
    return out;
}

// A number as the programs write it: 1.5, +2, 1e-3, and 0,5 where the
// language has a decimal comma. None for "nan" and "inf".
std::optional<double> number(std::string_view text) {
    if (text.starts_with('+')) text.remove_prefix(1);
    double value = 0.0;
    auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error == std::errc::result_out_of_range) return text.find("e-") != std::string_view::npos || text.find("E-") != std::string_view::npos ? std::optional(0.0) : std::nullopt;
    if (error != std::errc{}) return std::nullopt;
    if (end != text.data() + text.size()) {
        if (*end != ',' || text.size() > 60) return std::nullopt;
        std::array<char, 64> copy{};
        std::memcpy(copy.data(), text.data(), text.size());
        copy[static_cast<std::size_t>(end - text.data())] = '.';
        const auto again = std::from_chars(copy.data(), copy.data() + text.size(), value);
        if (again.ec != std::errc{} || again.ptr != copy.data() + text.size()) return std::nullopt;
    }
    return std::isfinite(value) ? std::optional(value) : std::nullopt;
}

constexpr std::string_view utf8_mark = "\xEF\xBB\xBF";

// The next line taken off a text: "\" at an end joins the one after to it
// (in `joined`, else a piece of the text); a line that begins with "#" is a
// comment ("Material #25" is a name).
std::string_view next_line(std::string_view& text, std::string& joined) {
    joined.clear();
    for (;;) {
        const auto* found = text.empty() ? nullptr : static_cast<const char*>(std::memchr(text.data(), '\n', text.size()));
        const auto length = found ? static_cast<std::size_t>(found - text.data()) : text.size();
        const auto one = trimmed(text.substr(0, length));
        text.remove_prefix((std::min)(length + 1, text.size()));
        if (joined.empty() && (one.starts_with('#') || !one.ends_with('\\'))) return one;
        if (!one.ends_with('\\')) {
            joined += one;
            return joined;
        }
        joined += one.substr(0, one.size() - 1);
        joined += ' ';
        if (text.empty()) return joined;
    }
}

// Goes over a text's lines, its comments apart.
template <typename Line, typename Comment>
void each_line(std::string_view text, const Line& line, const Comment& comment) {
    if (text.starts_with(utf8_mark)) text.remove_prefix(utf8_mark.size());
    std::string joined;
    while (!text.empty()) {
        const auto one = next_line(text, joined);
        if (one.starts_with('#')) comment(one.substr(1));
        else if (!one.empty()) line(one);
    }
}

// The names of a "mtllib" line: one with its spaces, or several, each ending
// in ".mtl".
std::vector<std::string_view> library_names(std::string_view rest) {
    std::vector<std::string_view> names;
    rest = trimmed(rest);
    for (auto left = rest; !rest.empty() && names.size() < 64;) {
        const auto one = word(left);
        if (!one.empty() && !lower_ascii(one).ends_with(".mtl")) continue;
        // To the end of this word; the last one may end with anything.
        const auto length = one.empty() ? rest.size() : static_cast<std::size_t>(one.data() + one.size() - rest.data());
        names.push_back(rest.substr(0, length));
        rest = left = trimmed(rest.substr(length));
    }
    return names;
}

// Metres to a unit a comment names ("# File units = millimeters", "# This
// file uses centimeters as units ..."); 0: none.
float unit_in_comment(const std::string_view comment) {
    if (comment.size() > 400) return 0.0f;
    const auto low = lower_ascii(comment);
    if (low.find("unit") == std::string::npos) return 0.0f;
    const auto has = [&](const std::string_view name) { return low.find(name) != std::string::npos; };
    if (has("millimet")) return 0.001f;
    if (has("centimet")) return 0.01f;
    if (has("decimet")) return 0.1f;
    if (has("kilomet")) return 1000.0f;
    if (has("micromet") || has("micron")) return 0.000001f;
    if (has("meter") || has("metre")) return 1.0f;
    if (has("yard")) return 0.9144f;
    if (has("inch")) return 0.0254f;
    if (has("feet") || has("foot")) return 0.3048f;
    std::string letters;
    for (const char c : low + " ") {
        if (c >= 'a' && c <= 'z') {
            letters += c;
            continue;
        }
        if (letters == "mm") return 0.001f;
        if (letters == "cm") return 0.01f;
        if (letters == "dm") return 0.1f;
        if (letters == "m") return 1.0f;
        if (letters == "km") return 1000.0f;
        if (letters == "ft") return 0.3048f;
        letters.clear();
    }
    return 0.0f;
}

// --- the MTL -----------------------------------------------------------------

struct MtlMap {
    std::string path;
    Vec2 tiled{1.0, 1.0}, moved{0.0, 0.0};
    double strength = 1.0; // -bm
    [[nodiscard]] bool placed() const { return tiled != Vec2{1.0, 1.0} || moved != Vec2{0.0, 0.0}; }
};

struct MtlMaterial {
    std::string name;
    std::string folder; // its .mtl's, from the model's: "" or "materials/"
    std::optional<std::array<float, 3>> colour, emission;
    std::optional<double> opacity, transparency, shine, roughness, metallic;
    MtlMap colour_map, opacity_map, emission_map, roughness_map, metallic_map, shine_map, reflection_map, normal_map, bump_map;
};

// A map's options taken off its line: what is left is its file's name (with
// its spaces).
std::string_view map_name(std::string_view rest, MtlMap& map) {
    for (;;) {
        rest = trimmed(rest);
        if (rest.empty() || rest.front() != '-') break;
        auto after = rest;
        const auto option = lower_ascii(word(after));
        std::size_t most = 0;
        if (option == "-o" || option == "-s" || option == "-t") most = 3;
        else if (option == "-mm") most = 2;
        else if (option == "-bm" || option == "-boost" || option == "-texres") most = 1;
        else if (option == "-blendu" || option == "-blendv" || option == "-clamp" || option == "-cc" || option == "-imfchan" || option == "-type") {
            static_cast<void>(word(after));
            rest = after;
            continue;
        } else {
            break; // a name that begins with "-"
        }
        Vec3 values{option == "-s" ? 1.0 : 0.0, option == "-s" ? 1.0 : 0.0, 0.0};
        std::size_t count = 0;
        while (count < most) {
            auto next = after;
            const auto value = number(word(next));
            // The last word is the file's name, a number or not.
            if (!value || trimmed(next).empty()) break;
            values[count++] = *value;
            after = next;
        }
        if (option == "-s" && count > 0) map.tiled = {values[0], count > 1 ? values[1] : 1.0};
        if (option == "-o" && count > 0) map.moved = {values[0], values[1]};
        if (option == "-bm" && count > 0) map.strength = values[0];
        rest = after;
    }
    return rest;
}

MtlMap read_map(const std::string_view rest) {
    MtlMap map;
    map.path = as_utf8(map_name(rest, map));
    return map;
}

std::vector<MtlMaterial> read_mtl(const std::string_view text) {
    std::vector<MtlMaterial> materials;
    each_line(
        text,
        [&](std::string_view line) {
            const auto key = word(line);
            const auto rest = trimmed(line);
            if (key == "newmtl") {
                if (materials.size() < 65536) materials.push_back({.name = as_utf8(rest)});
                return;
            }
            if (materials.empty()) return;
            auto& m = materials.back();
            // "Kd r g b", or "Kd r" for a grey; not "spectral" and "xyz".
            const auto colour = [&](std::optional<std::array<float, 3>>& into) {
                auto left = rest;
                const auto r = number(word(left));
                if (!r) return;
                const auto g = number(word(left)), b = number(word(left));
                into = std::array{detail::real(*r), detail::real(g.value_or(*r)), detail::real(b.value_or(*r))};
            };
            const auto value = [&](std::optional<double>& into) {
                auto left = rest;
                auto first = word(left);
                if (first == "-halo") first = word(left);
                if (const auto v = number(first)) into = v;
            };
            const auto low = lower_ascii(key);
            if (low == "kd") colour(m.colour);
            else if (low == "ke") colour(m.emission);
            else if (low == "d") value(m.opacity);
            else if (low == "tr") value(m.transparency);
            else if (low == "ns") value(m.shine);
            else if (low == "pr") value(m.roughness);
            else if (low == "pm") value(m.metallic);
            else if (low == "map_kd") m.colour_map = read_map(rest);
            else if (low == "map_d" || low == "map_opacity") m.opacity_map = read_map(rest);
            else if (low == "map_ke") m.emission_map = read_map(rest);
            else if (low == "map_pr") m.roughness_map = read_map(rest);
            else if (low == "map_pm") m.metallic_map = read_map(rest);
            else if (low == "map_ns") m.shine_map = read_map(rest);
            else if (low == "map_refl" || low == "refl") m.reflection_map = read_map(rest);
            else if (low == "norm" || low == "map_kn") m.normal_map = read_map(rest);
            else if (low == "bump" || low == "map_bump") m.bump_map = read_map(rest);
        },
        [](std::string_view) {});
    return materials;
}

// --- the OBJ -------------------------------------------------------------------

struct Corner {
    std::int32_t v = -1, t = -1, n = -1; // from 0; -1 none
};
struct Face {
    std::uint32_t first = 0, count = 0; // its corners
    std::uint32_t material = 0;
    std::uint32_t smoothing = 0; // its group; 0 none
    std::uint8_t level = 0;
};

struct ObjFile {
    std::vector<Vec3> positions;
    std::vector<char> broken; // by position, when some is
    std::vector<std::array<float, 3>> colours; // by position, when some has one
    std::vector<Vec2> uvs;
    std::vector<Vec3> normals;
    std::vector<Corner> corners;
    std::vector<Face> faces;
    std::vector<std::string> materials; // by Face::material: usemtl's names
    std::vector<std::string> libraries;
    bool smoothing = false; // it has "s" lines
    bool lines = false, curves = false;
    bool blender = false;
    float unit = 0.0f;
    std::size_t known = 0; // lines understood
    std::size_t broken_positions = 0, broken_faces = 0;
};

ObjFile read_obj(const std::string_view bytes) {
    ObjFile f;
    f.positions.reserve(bytes.size() / 100);
    f.corners.reserve(bytes.size() / 40);
    std::map<std::string, std::uint32_t, std::less<>> material_of;
    std::uint32_t material = 0, smoothing = 0;
    int object_level = -1, group_level = -1;
    const auto use_material = [&](std::string name) {
        if (f.materials.size() >= 10000) return; // more than any model has: the last one's
        const auto [it, fresh] = material_of.emplace(name, static_cast<std::uint32_t>(f.materials.size()));
        if (fresh) f.materials.push_back(std::move(name));
        material = it->second;
    };
    bool named = false;
    each_line(
        bytes,
        [&](std::string_view line) {
            const auto key = word(line);
            if (key == "v") {
                ++f.known;
                Vec3 at{};
                bool good = true;
                for (auto& x : at) {
                    const auto value = number(word(line));
                    good = good && value && std::abs(*value) < 1e12;
                    x = value.value_or(0.0);
                }
                if (!good) {
                    f.broken.resize(f.positions.size() + 1, 0);
                    f.broken.back() = 1;
                    ++f.broken_positions;
                }
                f.positions.push_back(at);
                // A colour after it (three numbers; one alone is w).
                std::array<std::optional<double>, 3> rgb;
                for (auto& c : rgb) c = number(word(line));
                if (rgb[0] && rgb[1] && rgb[2]) {
                    f.colours.resize(f.positions.size(), {1.0f, 1.0f, 1.0f});
                    f.colours.back() = {detail::real(*rgb[0]), detail::real(*rgb[1]), detail::real(*rgb[2])};
                }
            } else if (key == "vt") {
                ++f.known;
                const auto u = number(word(line)), v = number(word(line));
                f.uvs.push_back({u.value_or(0.0), v.value_or(0.0)});
            } else if (key == "vn") {
                ++f.known;
                const auto x = number(word(line)), y = number(word(line)), z = number(word(line));
                f.normals.push_back({x.value_or(0.0), y.value_or(0.0), z.value_or(0.0)});
            } else if (key == "f" || key == "fo") {
                ++f.known;
                if (!named) {
                    use_material({});
                    named = true;
                }
                Face face{.first = static_cast<std::uint32_t>(f.corners.size()), .count = 0, .material = material, .smoothing = smoothing,
                          .level = static_cast<std::uint8_t>(group_level >= 0 ? group_level : (std::max)(object_level, 0))};
                bool good = true;
                for (auto corner = word(line); !corner.empty() && corner.front() != '#'; corner = word(line)) {
                    Corner c;
                    std::int32_t* const parts[3]{&c.v, &c.t, &c.n};
                    const std::size_t counts[3]{f.positions.size(), f.uvs.size(), f.normals.size()};
                    for (std::size_t k = 0; k < 3 && !corner.empty(); ++k) {
                        const auto slash = (std::min)(corner.find('/'), corner.size());
                        const auto one = corner.substr(0, slash);
                        corner.remove_prefix((std::min)(slash + 1, corner.size()));
                        if (one.empty()) continue;
                        std::int64_t index = 0;
                        const auto [end, error] = std::from_chars(one.data(), one.data() + one.size(), index);
                        const auto count = static_cast<std::int64_t>(counts[k]);
                        index = index > 0 ? index - 1 : count + index;
                        if (error == std::errc{} && end == one.data() + one.size() && index >= 0 && index < count) *parts[k] = static_cast<std::int32_t>(index);
                    }
                    if (c.v < 0) good = false;
                    else f.corners.push_back(c);
                    ++face.count;
                }
                if (!good || face.count < 3) {
                    if (!good) ++f.broken_faces;
                    f.corners.resize(face.first);
                    return;
                }
                f.faces.push_back(face);
            } else if (key == "usemtl") {
                ++f.known;
                use_material(as_utf8(trimmed(line)));
                named = true;
            } else if (key == "mtllib") {
                ++f.known;
                if (f.libraries.size() < 64) f.libraries.push_back(as_utf8(trimmed(line)));
            } else if (key == "o" || key == "g") {
                ++f.known;
                int level = -1;
                for (auto name = word(line); !name.empty(); name = word(line))
                    if (const auto l = detail::level_of_name(name)) level = *l;
                if (key == "g") {
                    group_level = level;
                } else {
                    object_level = level;
                    group_level = -1;
                }
            } else if (key == "s") {
                ++f.known;
                f.smoothing = true;
                const auto group = number(word(line)); // "off" and 0: none
                smoothing = group && *group > 0.0 && *group < 4e9 ? static_cast<std::uint32_t>(*group) : 0;
            } else if (key == "l" || key == "p") {
                ++f.known;
                f.lines = true;
            } else if (key == "curv" || key == "curv2" || key == "surf") {
                ++f.known;
                f.curves = true;
            }
        },
        [&](const std::string_view comment) {
            if (f.unit <= 0.0f) f.unit = unit_in_comment(comment);
            if (!f.blender && comment.size() < 200) f.blender = lower_ascii(comment).find("blender") != std::string::npos;
        });
    if (!f.broken.empty()) f.broken.resize(f.positions.size(), 0);
    if (!f.colours.empty()) f.colours.resize(f.positions.size(), {1.0f, 1.0f, 1.0f});
    return f;
}

// Z is up when the model stands on Z's zero and lies about Y's, and does not
// stand on Y's: a program with Z up writes it so.
bool stands_on_z(const Vec3& low, const Vec3& high) {
    const Vec3 size = high - low;
    const bool on_z = size[2] > 0.0 && std::abs(low[2]) <= 0.02 * size[2];
    const bool on_y = std::abs(low[1]) <= 0.02 * (std::max)(size[1], 1e-9);
    const bool about_y = size[1] > 0.0 && std::abs(low[1] + high[1]) * 0.5 <= 0.15 * size[1];
    return on_z && about_y && !on_y;
}

// The equal positions as one: each one's first equal.
std::vector<std::uint32_t> first_equal(const std::vector<Vec3>& points) {
    std::size_t size = 64;
    while (size * 7 < points.size() * 10) size *= 2;
    std::vector<std::uint32_t> table(size, 0), out(points.size());
    for (std::uint32_t i = 0; i < points.size(); ++i) {
        const Vec3 p{points[i][0] + 0.0, points[i][1] + 0.0, points[i][2] + 0.0};
        auto at = core::hash64({reinterpret_cast<const char*>(p.data()), sizeof(p)}) & (size - 1);
        while (table[at] && points[table[at] - 1] != points[i]) at = (at + 1) & (size - 1);
        if (!table[at]) table[at] = i + 1;
        out[i] = table[at] - 1;
    }
    return out;
}

// A face of more than three corners cut in triangles: a quad by the
// diagonal that keeps both halves facing one way (the shorter of two such),
// more corners by cutting off its ears; one that is too crossed or too long
// for that as a fan. `points`: its corners, `normal` its own. `budget`: what
// is left of the work a whole file may take.
void cut(const std::vector<Vec3>& points, const Vec3& normal, std::vector<std::array<std::uint32_t, 3>>& out, std::int64_t& budget) {
    out.clear();
    const auto n = static_cast<std::uint32_t>(points.size());
    const auto side = [&](const std::uint32_t a, const std::uint32_t b, const std::uint32_t c) {
        return dot(cross(points[b] - points[a], points[c] - points[a]), normal);
    };
    if (n == 4) {
        const bool first = side(0, 1, 2) > 0.0 && side(0, 2, 3) > 0.0;
        const bool second = side(0, 1, 3) > 0.0 && side(1, 2, 3) > 0.0;
        const auto length = [&](const std::uint32_t a, const std::uint32_t b) { return dot(points[b] - points[a], points[b] - points[a]); };
        if (second && (!first || length(1, 3) < length(0, 2))) out = {{0, 1, 3}, {1, 2, 3}};
        else out = {{0, 1, 2}, {0, 2, 3}};
        return;
    }
    if (n > 4 && n <= 1024 && budget > 0 && dot(normal, normal) > 0.0) {
        std::vector<std::uint32_t> left(n);
        for (std::uint32_t i = 0; i < n; ++i) left[i] = i;
        std::size_t at = 0, tried = 0;
        while (left.size() > 3 && tried < left.size() && budget > 0) {
            const auto count = left.size();
            const auto a = left[(at + count - 1) % count], b = left[at % count], c = left[(at + 1) % count];
            bool ear = side(a, b, c) > 0.0;
            for (std::size_t k = 0; ear && k < count; ++k) {
                const auto p = left[k];
                if (p == a || p == b || p == c || points[p] == points[a] || points[p] == points[b] || points[p] == points[c]) continue;
                ear = !(side(a, b, p) >= 0.0 && side(b, c, p) >= 0.0 && side(c, a, p) >= 0.0);
            }
            budget -= static_cast<std::int64_t>(count);
            if (ear) {
                out.push_back({a, b, c});
                left.erase(left.begin() + static_cast<std::ptrdiff_t>(at % count));
                tried = 0;
                if (at >= left.size()) at = 0;
            } else {
                at = (at + 1) % count;
                ++tried;
            }
        }
        if (left.size() == 3) {
            out.push_back({left[0], left[1], left[2]});
            return;
        }
        out.clear();
    }
    for (std::uint32_t i = 1; i + 1 < n; ++i) out.push_back({0, i, i + 1});
}

} // namespace

ModelImport import_obj(const std::string_view bytes, const std::string_view name, const ModelFileReader& read, const ModelImportOptions& options) {
    ModelImport out;
    Model& m = out.model;
    m.origin.importer = importer_name(ModelFile::obj);
    m.origin.importer_version = obj_importer_version;
    const auto decoded = detail::from_utf16(bytes);
    const std::string_view text = decoded.empty() ? bytes : std::string_view(decoded);
    // Not a text (a compiler's .obj, an archive).
    if (text.substr(0, 4096).find('\0') != std::string_view::npos) {
        detail::fail(out, ImportText::not_obj);
        return out;
    }
    auto f = read_obj(text);
    if (f.known == 0) {
        detail::fail(out, ImportText::not_obj);
        return out;
    }
    if (f.curves) say(out.warnings, ImportText::curves_left_out);
    if (f.lines) say(out.warnings, ImportText::lines_left_out);
    if (f.broken_faces) say(out.warnings, ImportText::broken_faces, {std::to_string(f.broken_faces)});
    if (f.broken_positions) {
        say(out.warnings, ImportText::broken_vertices, {std::to_string(f.broken_positions)});
        std::erase_if(f.faces, [&](const Face& face) {
            return std::any_of(f.corners.begin() + face.first, f.corners.begin() + face.first + face.count,
                               [&](const Corner& c) { return f.broken[static_cast<std::size_t>(c.v)] != 0; });
        });
    }
    if (f.faces.empty()) {
        detail::fail(out, f.broken_faces || f.broken_positions ? ImportText::damaged : ImportText::no_faces);
        return out;
    }
    std::size_t triangles = 0;
    for (const auto& face : f.faces) triangles += face.count - 2;
    if (triangles > detail::most_triangles) {
        detail::fail(out, ImportText::too_detailed, {std::to_string(triangles), std::to_string(detail::most_triangles)});
        return out;
    }

    // How big it is and how it stands, by what is drawn.
    Vec3 low{1e300, 1e300, 1e300}, high{-1e300, -1e300, -1e300};
    for (const auto& face : f.faces)
        for (std::uint32_t k = 0; k < face.count; ++k) {
            const auto& p = f.positions[static_cast<std::size_t>(f.corners[face.first + k].v)];
            for (std::size_t c = 0; c < 3; ++c) {
                low[c] = (std::min)(low[c], p[c]);
                high[c] = (std::max)(high[c], p[c]);
            }
        }
    const Vec3 size = high - low;
    const double largest = (std::max)({size[0], size[1], size[2]});
    if (!(largest < 1e12)) {
        detail::fail(out, ImportText::damaged);
        return out;
    }
    if (options.unit > 0.0f) {
        out.unit = options.unit;
    } else if (f.unit > 0.0f) {
        out.unit = f.unit;
    } else if (f.blender && largest <= 5000.0) {
        out.unit = 1.0f; // Blender's own
    } else {
        const auto guessed = detail::guess_unit(largest);
        out.unit = guessed.metres;
        out.unit_guessed = true;
        say(out.warnings, guessed.said);
    }
    out.up = options.up;
    if (options.up == UpAxis::automatic) {
        out.up = stands_on_z(low, high) ? UpAxis::z : UpAxis::y;
        out.up_guessed = out.up == UpAxis::z;
        if (out.up_guessed) say(out.warnings, ImportText::up_is_z);
    }

    // The file's axes to MSTS's: x across, y up, z forward, which is the
    // program's back (glTF's -z, Blender's +y).
    const double scale = static_cast<double>(out.unit) * options.scale;
    if (!(largest * scale < 1e12)) {
        detail::fail(out, ImportText::damaged);
        return out;
    }
    const double front = options.mirror_z ? 1.0 : -1.0;
    const bool z_up = out.up == UpAxis::z;
    const auto turned = [&](const Vec3& p) -> Vec3 { return z_up ? Vec3{p[0], p[2], front * p[1]} : Vec3{p[0], p[1], -front * p[2]}; };
    const bool flip = options.mirror_z; // the turn mirrors: the corners go the other way round
    for (auto& p : f.positions) {
        p = turned(p);
        for (auto& x : p) x *= scale;
    }
    for (auto& n : f.normals) n = turned(n);

    // The faces' own normals (as long as twice their area), facing out.
    std::vector<Vec3> face_normals(f.faces.size());
    for (std::size_t i = 0; i < f.faces.size(); ++i) {
        const auto& face = f.faces[i];
        const auto& origin = f.positions[static_cast<std::size_t>(f.corners[face.first].v)];
        Vec3 sum{};
        for (std::uint32_t k = 1; k + 1 < face.count; ++k) {
            const auto part = cross(f.positions[static_cast<std::size_t>(f.corners[face.first + k].v)] - origin,
                                    f.positions[static_cast<std::size_t>(f.corners[face.first + k + 1].v)] - origin);
            for (std::size_t c = 0; c < 3; ++c) sum[c] += flip ? -part[c] : part[c];
        }
        face_normals[i] = sum;
    }

    // The normals it does not have: over the faces about each point that are
    // smooth with this one.
    const bool some_missing = std::any_of(f.corners.begin(), f.corners.end(), [](const Corner& c) { return c.n < 0; });
    std::vector<std::array<float, 3>> made; // by corner
    if (some_missing) {
        const auto point = first_equal(f.positions);
        std::vector<std::uint32_t> start(f.positions.size() + 1, 0);
        for (const auto& face : f.faces)
            for (std::uint32_t k = 0; k < face.count; ++k) ++start[point[static_cast<std::size_t>(f.corners[face.first + k].v)] + 1];
        for (std::size_t i = 1; i < start.size(); ++i) start[i] += start[i - 1];
        std::vector<std::uint32_t> about(start.back()), next(start.begin(), start.end() - 1);
        for (std::uint32_t i = 0; i < f.faces.size(); ++i)
            for (std::uint32_t k = 0; k < f.faces[i].count; ++k) about[next[point[static_cast<std::size_t>(f.corners[f.faces[i].first + k].v)]]++] = i;
        made.resize(f.corners.size());
        constexpr double crease = 0.766; // 40 degrees
        for (std::uint32_t i = 0; i < f.faces.size(); ++i) {
            const auto& face = f.faces[i];
            const auto own = unit_of(face_normals[i]);
            for (std::uint32_t k = 0; k < face.count; ++k) {
                const auto& corner = f.corners[face.first + k];
                if (corner.n >= 0) continue;
                Vec3 sum = face_normals[i];
                if (!f.smoothing || face.smoothing != 0) {
                    const auto p = point[static_cast<std::size_t>(corner.v)];
                    // A point where thousands of faces meet: the first 512.
                    const auto end = (std::min)(start[p + 1], start[p] + 512u);
                    for (auto j = start[p]; j < end; ++j) {
                        const auto other = about[j];
                        if (other == i) continue;
                        const bool smooth = f.smoothing ? f.faces[other].smoothing == face.smoothing : dot(unit_of(face_normals[other]), own) >= crease;
                        if (!smooth) continue;
                        for (std::size_t c = 0; c < 3; ++c) sum[c] += face_normals[other][c];
                    }
                }
                const auto n = unit_of(dot(sum, sum) > 0.0 ? sum : face_normals[i]);
                made[face.first + k] = {static_cast<float>(n[0]), static_cast<float>(n[1]), static_cast<float>(n[2])};
            }
        }
    }

    // The materials: the MTL files beside it. Each looked for is kept, there
    // or not: one that comes later is a reason to read the model again.
    detail::ImageFinder images(out, name, read, options);
    std::vector<MtlMaterial> described;
    const auto file = detail::file_part(name);
    const auto open_library = [&](const std::string& path) {
        if (!read || path.empty()) return false;
        for (const auto& known : out.files)
            if (known.name == path) return known.found;
        const auto bytes_of = read(path);
        out.files.push_back({.name = path, .found = bytes_of.has_value(), .read = true});
        if (!bytes_of) return false;
        const auto plain = detail::from_utf16(*bytes_of);
        auto materials = read_mtl(plain.empty() ? *bytes_of : plain);
        if (materials.empty()) say(out.warnings, ImportText::no_materials, {std::string(detail::file_part(path))});
        for (auto& material : materials) {
            material.folder = path.substr(0, path.size() - detail::file_part(path).size());
            described.push_back(std::move(material));
        }
        return true;
    };
    // As it is written, else its name beside the model.
    const auto open_named = [&](const std::string_view one) {
        const auto path = model_file_name(one), beside = model_file_name(detail::file_part(one));
        return (path && open_library(*path)) || (beside && open_library(*beside));
    };
    const std::string own_library = std::string(file.substr(0, file.rfind('.'))) + ".mtl";
    if (f.libraries.empty() && (f.materials.size() > 1 || !f.materials.front().empty()) && !open_library(own_library))
        say(out.warnings, ImportText::file_missing, {own_library});
    for (const auto& written : f.libraries) {
        bool any = false;
        std::vector<std::string> missing;
        for (const auto one : library_names(written)) {
            if (open_named(one)) any = true;
            else missing.emplace_back(detail::file_part(one));
        }
        if (!any) {
            // Names with no ".mtl" of their own among them.
            std::string_view rest = written;
            std::size_t names = 0;
            for (auto one = word(rest); !one.empty() && names < 64; one = word(rest), ++names) any = open_named(one) || any;
            if (any || (described.empty() && open_library(own_library))) continue;
            missing = {std::string(detail::file_part(written))};
        }
        for (auto& one : missing) say(out.warnings, ImportText::file_missing, {std::move(one)});
    }
    std::map<std::string_view, const MtlMaterial*> by_name;
    for (const auto& material : described) by_name.emplace(material.name, &material);
    detail::ModelBuilder builder(out, images, options);
    struct Used {
        std::size_t material = 0;
        Vec2 tiled{1.0, 1.0}, moved{0.0, 0.0};
    };
    std::vector<std::optional<Used>> used(f.materials.size());
    const auto material_of = [&](const std::uint32_t index) -> const Used& {
        if (used[index]) return *used[index];
        const auto& wanted = f.materials[index];
        const auto it = by_name.find(wanted);
        detail::SourceMaterial made_of;
        made_of.name = wanted.empty() ? "default" : wanted;
        Used result;
        if (it == by_name.end()) {
            if (!wanted.empty() && !described.empty()) say(out.warnings, ImportText::material_missing, {wanted});
        } else {
            const auto& d = *it->second;
            // From the .mtl's folder, then from the model's.
            const auto find = [&](const MtlMap& map) {
                if (map.path.empty()) return std::string{};
                if (d.folder.empty() || !model_file_name(map.path)) return images.find(map.path);
                return images.find(std::array{d.folder + map.path, map.path});
            };
            if (d.colour) made_of.colour = *d.colour;
            made_of.image = find(d.colour_map);
            // Black under a texture that is not here: the program's zero, not its colour.
            if (!d.colour_map.path.empty() && made_of.image.empty() && made_of.colour[0] + made_of.colour[1] + made_of.colour[2] < 0.01f)
                made_of.colour = {0.8f, 0.8f, 0.8f};
            made_of.opacity = detail::real(d.opacity ? *d.opacity : 1.0 - d.transparency.value_or(0.0));
            made_of.opacity_image = find(d.opacity_map);
            if (d.roughness) made_of.roughness = detail::real(*d.roughness);
            else if (d.shine) made_of.roughness = static_cast<float>(1.0 - std::sqrt(std::clamp(*d.shine, 0.0, 1000.0) / 1000.0)); // as Blender writes it
            if (d.metallic) made_of.metallic = detail::real(*d.metallic);
            made_of.roughness_image = find(d.roughness_map);
            made_of.metallic_image = find(d.metallic_map);
            // Blender without its PBR option puts its roughness and metallic
            // images where others have a shine and a reflection.
            if (f.blender && made_of.roughness_image.empty()) made_of.roughness_image = find(d.shine_map);
            if (f.blender && made_of.metallic_image.empty()) made_of.metallic_image = find(d.reflection_map);
            if (!made_of.roughness_image.empty()) made_of.roughness = 1.0f;
            if (!made_of.metallic_image.empty()) made_of.metallic = 1.0f;
            if (d.emission) made_of.emission = *d.emission;
            made_of.emission_image = find(d.emission_map);
            if (!made_of.emission_image.empty() && made_of.emission[0] + made_of.emission[1] + made_of.emission[2] <= 0.0f) made_of.emission = {1.0f, 1.0f, 1.0f};
            made_of.normal_image = find(d.normal_map);
            made_of.normal_strength = detail::real(d.normal_map.strength);
            if (made_of.normal_image.empty() && !d.bump_map.path.empty()) {
                // Blender writes its normal maps here, others a grey relief.
                const auto image = find(d.bump_map);
                if (!image.empty() && images.look(image).normal_map) {
                    made_of.normal_image = image;
                    made_of.normal_strength = detail::real(d.bump_map.strength);
                } else if (!image.empty()) {
                    say(out.warnings, ImportText::bump_left_out, {std::string(detail::file_part(d.bump_map.path))});
                }
            }
            // The first map's place on the surface, for all of them.
            const MtlMap* placed = nullptr;
            for (const auto* map : {&d.colour_map, &d.normal_map, &d.bump_map, &d.roughness_map, &d.metallic_map, &d.emission_map}) {
                if (map->path.empty()) continue;
                if (!placed) {
                    placed = map;
                    result.tiled = map->tiled;
                    result.moved = map->moved;
                } else if (map->tiled != placed->tiled || map->moved != placed->moved) {
                    say(out.warnings, ImportText::texture_uv_transform, {made_of.name});
                }
            }
        }
        result.material = builder.add_material(std::move(made_of));
        used[index] = result;
        return *used[index];
    };

    // The triangles.
    const auto main = builder.add_node("MAIN", -1, {0.0f, 0.0f, 0.0f});
    std::vector<Vec3> points;
    std::vector<std::array<std::uint32_t, 3>> cuts;
    std::int64_t budget = 200'000'000;
    for (std::size_t i = 0; i < f.faces.size(); ++i) {
        const auto& face = f.faces[i];
        const auto& material = material_of(face.material);
        const auto part = builder.part(main, material.material, face.level);
        const auto vertex = [&](const std::uint32_t k) {
            const auto& corner = f.corners[face.first + k];
            const auto v = static_cast<std::size_t>(corner.v);
            Vertex made_vertex;
            for (std::size_t c = 0; c < 3; ++c) made_vertex.position[c] = static_cast<float>(f.positions[v][c]);
            if (corner.n >= 0) {
                const auto n = unit_of(f.normals[static_cast<std::size_t>(corner.n)]);
                for (std::size_t c = 0; c < 3; ++c) made_vertex.normal[c] = static_cast<float>(n[c]);
            } else {
                const auto& n = made[face.first + k];
                std::copy(n.begin(), n.end(), made_vertex.normal);
            }
            if (corner.t >= 0) {
                const auto& uv = f.uvs[static_cast<std::size_t>(corner.t)];
                made_vertex.uv[0] = detail::on_image(uv[0] * material.tiled[0] + material.moved[0]);
                made_vertex.uv[1] = detail::on_image(1.0 - (uv[1] * material.tiled[1] + material.moved[1]));
            }
            std::copy(std::begin(made_vertex.uv), std::end(made_vertex.uv), made_vertex.uv2);
            const auto colour = f.colours.empty() ? std::array{1.0f, 1.0f, 1.0f} : f.colours[v];
            made_vertex.colour1 = detail::pack_colour({colour[0], colour[1], colour[2], 1.0f});
            return made_vertex;
        };
        const auto add = [&](const std::uint32_t a, const std::uint32_t b, const std::uint32_t c) {
            builder.triangle(part, vertex(a), vertex(flip ? c : b), vertex(flip ? b : c));
        };
        if (face.count == 3) {
            add(0, 1, 2);
            continue;
        }
        points.resize(face.count);
        for (std::uint32_t k = 0; k < face.count; ++k) points[k] = f.positions[static_cast<std::size_t>(f.corners[face.first + k].v)];
        // The corners as the file has them go round `normal` turned over when mirrored.
        const Vec3 round = flip ? Vec3{-face_normals[i][0], -face_normals[i][1], -face_normals[i][2]} : face_normals[i];
        cut(points, round, cuts, budget);
        for (const auto& t : cuts) add(t[0], t[1], t[2]);
    }
    if (!builder.finish()) {
        detail::fail(out, ImportText::no_faces);
        return out;
    }
    detail::complete_model(out, options);
    return out;
}

// --- the names in them -----------------------------------------------------------

namespace {

// `name` is a piece of `text`, or of a line joined of several: then its
// place is not said. One in quotes (some programs write them) without them.
NamedFile named_file(std::string_view name, const std::string_view what, const int line, const std::string_view text) {
    NamedFile out{.what = std::string(what), .line = line};
    const std::less_equal<> before;
    if (before(text.data(), name.data()) && before(name.data() + name.size(), text.data() + text.size())) {
        out.begin = static_cast<std::size_t>(name.data() - text.data());
        out.end = out.begin + name.size();
    }
    if (name.size() > 2 && name.front() == '"' && name.back() == '"') name = name.substr(1, name.size() - 2);
    out.name = as_utf8(name);
    return out;
}

// A statement of an MTL that names an image, one the importer draws or not.
bool names_image(const std::string_view low) {
    return (low.starts_with("map_") && low != "map_aat") || low == "bump" || low == "disp" || low == "decal" || low == "refl" || low == "norm";
}

} // namespace

std::vector<NamedFile> files_named_in_obj(const std::string_view text) {
    std::vector<NamedFile> out;
    std::string joined;
    int line = 1;
    std::size_t counted = 0; // to where the lines are
    for (std::size_t at = 0; (at = text.find("mtllib", at)) != std::string_view::npos && out.size() < 4096; at += 6) {
        // At a line's start, but for blanks.
        auto start = at;
        while (start > 0 && blank(text[start - 1])) --start;
        if (start != 0 && text[start - 1] != '\n' && !(start == utf8_mark.size() && text.starts_with(utf8_mark))) continue;
        auto left = text.substr(at);
        auto one = next_line(left, joined);
        if (word(one) != "mtllib") continue;
        line += static_cast<int>(std::count(text.begin() + static_cast<std::ptrdiff_t>(counted), text.begin() + static_cast<std::ptrdiff_t>(at), '\n'));
        counted = at;
        for (const auto name : library_names(one)) out.push_back(named_file(name, "mtllib", line, text));
    }
    return out;
}

std::vector<NamedFile> files_named_in_mtl(const std::string_view text) {
    std::vector<NamedFile> out;
    auto left = text;
    if (left.starts_with(utf8_mark)) left.remove_prefix(utf8_mark.size());
    std::string joined;
    int line = 1;
    while (!left.empty() && out.size() < 65536) {
        const auto before = left;
        auto one = next_line(left, joined);
        if (!one.starts_with('#')) {
            const auto key = word(one);
            if (names_image(lower_ascii(key))) {
                MtlMap options;
                if (const auto name = map_name(one, options); !name.empty()) out.push_back(named_file(name, key, line, text));
            }
        }
        line += static_cast<int>(std::count(before.begin(), before.begin() + static_cast<std::ptrdiff_t>(before.size() - left.size()), '\n'));
    }
    return out;
}

} // namespace openrts::assets

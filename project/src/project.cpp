// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/project/project.hpp>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <map>
#include <sstream>

#include <openrts/assets/world_scene.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/project/build.hpp>
#include <openrts/project/walk.hpp>
#include <openrts/scene/scene_file.hpp>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>
#endif

namespace openrts::project {

namespace fs = std::filesystem;
namespace json5 = core::json5;

namespace {

std::string utf8(const fs::path& path) {
    const auto text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

fs::path from_utf8(const std::string& text) { return fs::path(std::u8string(text.begin(), text.end())); }

// The track limits' fields by their names in project.json5.
std::array<std::pair<const char*, double*>, 7> track_limit_fields(TrackLimits& l) {
    return {{{"min_radius_main", &l.min_radius_main},
             {"min_radius_station", &l.min_radius_station},
             {"max_grade_main", &l.max_grade_main},
             {"max_grade_station", &l.max_grade_station},
             {"max_cant", &l.max_cant},
             {"max_cant_ramp", &l.max_cant_ramp},
             {"transition_radius", &l.transition_radius}}};
}

} // namespace

fs::path Project::output_for(const fs::path& installation) const {
    if (!output.empty()) return output.is_absolute() ? output : root / output;
    return installation / "ROUTES_OPENRTS" / from_utf8(id);
}

fs::path source_file(const Project& project, const Source& source) {
    const auto folder = source.root == Root::content   ? project.content()
                        : source.root == Root::scenes  ? project.scenes()
                        : source.root == Root::terrain ? project.terrain()
                        : source.root == Root::scatter ? project.scatter()
                        : source.root == Root::trains  ? project.trains()
                                                       : project.root;
    return source.path.empty() ? folder : folder / from_utf8(source.path);
}

std::string shown_name(const Source& source) {
    const auto in = [&](const char* folder) { return source.path.empty() ? std::string(folder) : std::string(folder) + "/" + source.path; };
    switch (source.root) {
    case Root::content: break;
    case Root::scenes: return in("Scenes");
    case Root::terrain: return in("Terrain");
    case Root::scatter: return in("Scatter");
    case Root::trains: return in("Trains");
    case Root::project: return source.path;
    }
    return !source.path.empty() && source_named(source.path) == source ? source.path : in("Content");
}

Source source_named(const std::string_view shown) {
    std::string key(shown);
    for (auto& c : key)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    for (const auto& [root, folder] : {std::pair{Root::content, std::string_view("content")}, std::pair{Root::scenes, std::string_view("scenes")},
                                       std::pair{Root::terrain, std::string_view("terrain")}, std::pair{Root::scatter, std::string_view("scatter")},
                                       std::pair{Root::trains, std::string_view("trains")}}) {
        if (key == folder) return {root, {}};
        if (key.starts_with(folder) && key[folder.size()] == '/') return {root, std::string(shown.substr(folder.size() + 1))};
    }
    if (key == project_file_name) return {Root::project, std::string(shown)};
    return {Root::content, std::string(shown)};
}

bool valid_route_id(const std::string_view id) {
    if (id.empty() || id.size() > 64 || id.front() == '.') return false;
    for (const char c : id) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.';
        if (!ok) return false;
    }
    return true;
}

std::string route_id_of(const std::string_view name) {
    // U+0430..U+044F, then the letters outside that run (their capitals are
    // 0x20, or for those 0x50, below).
    constexpr std::array<const char*, 32> letters{"a", "b", "v", "g",  "d",  "e",  "zh", "z",    "i", "y", "k", "l", "m",  "n",  "o", "p",
                                                  "r", "s", "t", "u",  "f",  "kh", "ts", "ch",   "sh", "shch", "", "y", "", "e", "yu", "ya"};
    const auto in_latin = [&](const std::uint32_t c) -> const char* {
        if (c >= 0x430 && c <= 0x44F) return letters[c - 0x430];
        switch (c) {
        case 0x451: return "e";  // yo
        case 0x454: return "ye"; // Ukrainian
        case 0x456: return "i";
        case 0x457: return "yi";
        case 0x45E: return "u"; // Belarusian
        case 0x491: return "g";
        default: return nullptr;
        }
    };
    std::string id;
    for (std::size_t i = 0; i < name.size();) {
        const auto lead = static_cast<unsigned char>(name[i]);
        const std::size_t bytes = lead < 0x80 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
        if (bytes == 1) {
            const char c = name[i];
            if (c == ' ') {
                if (!id.empty() && id.back() != '_') id += '_';
            } else if (valid_route_id(std::string("x") + c) && (c != '.' || !id.empty())) {
                id += c;
            }
        } else if (bytes == 2 && i + 1 < name.size()) {
            const std::uint32_t c = (lead & 0x1Fu) << 6u | (static_cast<unsigned char>(name[i + 1]) & 0x3Fu);
            const bool capital = (c >= 0x400 && c <= 0x42F) || c == 0x490;
            if (const char* latin = in_latin(!capital ? c : c == 0x490 ? 0x491 : c < 0x410 ? c + 0x50 : c + 0x20)) {
                const auto at = id.size();
                id += latin;
                if (capital && id.size() > at) id[at] = static_cast<char>(id[at] - 'a' + 'A');
            }
        }
        i += bytes;
    }
    if (id.size() > 64) id.resize(64);
    while (!id.empty() && id.back() == '_') id.pop_back();
    return id;
}

std::optional<Project> load_project(const fs::path& folder, std::string& error) {
    const auto file = folder / project_file_name;
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        error = utf8(file) + ": not found";
        return std::nullopt;
    }
    std::ostringstream text;
    text << in.rdbuf();
    const auto parsed = json5::parse(text.str());
    if (!parsed.ok()) {
        error = utf8(file) + ": " + parsed.error;
        return std::nullopt;
    }
    const auto& v = *parsed.value;
    if (!v.is_object()) {
        error = utf8(file) + ": not an object";
        return std::nullopt;
    }
    const auto bad = [&](const json5::Value& at, const std::string& what) {
        error = utf8(file) + ", " + at.where() + ": " + what;
        return std::nullopt;
    };
    Project p;
    p.root = folder;
    for (const auto& [key, value] : v.members) {
        if (key == "format") {
            if (!value.is_string() || value.string != "openrts-project/1") return bad(value, "format: \"openrts-project/1\" expected");
        } else if (key == "name") {
            if (!value.is_string()) return bad(value, "name: a string expected");
            p.name = value.string;
        } else if (key == "id") {
            if (!value.is_string() || !valid_route_id(value.string)) return bad(value, "id: a route folder name expected (letters, digits, _ - .)");
            p.id = value.string;
        } else if (key == "start_tile") {
            if (!value.is_array() || value.items.size() != 2 || !value.items[0].is_number() || !value.items[1].is_number())
                return bad(value, "start_tile: [x, z] expected");
            p.start_tile_x = static_cast<std::int32_t>(value.items[0].number);
            p.start_tile_z = static_cast<std::int32_t>(value.items[1].number);
        } else if (key == "mounts") {
            if (!value.is_array()) return bad(value, "mounts: a list of routes expected");
            for (const auto& item : value.items) {
                if (!item.is_string()) return bad(item, "mounts: a string expected");
                p.mounts.push_back(item.string);
            }
        } else if (key == "output") {
            if (!value.is_string()) return bad(value, "output: a folder expected");
            p.output = from_utf8(value.string);
        } else if (key == "converted_from") {
            if (!value.is_string()) return bad(value, "converted_from: a string expected");
            p.converted_from = value.string;
        } else if (key == "drop_folders") {
            if (!value.is_object()) return bad(value, "drop_folders: an object expected");
            for (const auto& [kind, folder_value] : value.members) {
                if (!folder_value.is_string()) return bad(folder_value, "drop_folders: a folder expected");
                p.drop_folders[kind] = folder_value.string;
            }
        } else if (key == "new_ground") {
            if (!value.is_object()) return bad(value, "new_ground: an object expected");
            for (const auto& [name, field] : value.members) {
                if (name == "height") {
                    if (!field.is_number()) return bad(field, "new_ground: height: a number expected");
                    p.new_ground.height = field.number;
                } else if (name == "tiling") {
                    if (!field.is_number() || !(field.number > 0.0)) return bad(field, "new_ground: tiling: a number over 0 expected");
                    p.new_ground.tiling = field.number;
                } else if (name == "material" || name == "texture" || name == "microtexture") {
                    if (!field.is_string()) return bad(field, "new_ground: " + name + ": a file name expected");
                    (name == "material" ? p.new_ground.material : name == "texture" ? p.new_ground.texture : p.new_ground.microtexture) = field.string;
                } else {
                    return bad(field, "new_ground: unknown field \"" + name + "\"");
                }
            }
        } else if (key == "track_limits") {
            if (!value.is_object()) return bad(value, "track_limits: an object expected");
            for (const auto& [name, number] : value.members) {
                if (name == "listed") {
                    if (!number.is_boolean()) return bad(number, "track_limits: listed: true or false expected");
                    p.track_limits.listed = number.boolean;
                    continue;
                }
                double* field = nullptr;
                for (const auto& [n, f] : track_limit_fields(p.track_limits))
                    if (name == n) field = f;
                if (!field) return bad(number, "track_limits: unknown field \"" + name + "\"");
                if (!number.is_number() || !(number.number > 0.0)) return bad(number, "track_limits: " + name + ": a number over 0 expected");
                *field = number.number;
            }
        } else {
            return bad(value, "unknown field \"" + key + "\"");
        }
    }
    if (p.id.empty()) return bad(v, "id is missing");
    if (p.name.empty()) p.name = p.id;
    return p;
}

std::string project_text(const Project& p) {
    std::ostringstream out;
    out << "// openRTS project (docs/editor.md, 2.3)\n{\n";
    out << "  format: \"openrts-project/1\",\n";
    out << "  name: " << json5::quote(p.name) << ",\n";
    out << "  id: " << json5::quote(p.id) << ",\n";
    out << "  start_tile: [" << p.start_tile_x << ", " << p.start_tile_z << "],\n";
    out << "  mounts: [";
    for (std::size_t i = 0; i < p.mounts.size(); ++i) out << (i ? ", " : "") << json5::quote(p.mounts[i]);
    out << "],\n";
    if (!p.output.empty()) out << "  output: " << json5::quote(utf8(p.output)) << ",\n";
    if (!p.converted_from.empty()) out << "  converted_from: " << json5::quote(p.converted_from) << ",\n";
    out << "  drop_folders: {";
    bool first = true;
    for (const auto& [kind, folder] : p.drop_folders) {
        out << (first ? " " : ", ") << json5::key(kind) << ": " << json5::quote(folder);
        first = false;
    }
    out << (first ? "}" : " }") << ",\n";
    if (!p.new_ground.empty()) {
        const auto& g = p.new_ground;
        out << "  new_ground: {";
        const char* comma = " ";
        if (g.height) {
            out << comma << "height: " << json5::number(*g.height);
            comma = ", ";
        }
        if (!g.material.empty()) {
            out << comma << "material: " << json5::quote(g.material) << ", tiling: " << json5::number(g.tiling);
            comma = ", ";
        }
        if (!g.texture.empty()) {
            out << comma << "texture: " << json5::quote(g.texture);
            comma = ", ";
            if (!g.microtexture.empty()) out << ", microtexture: " << json5::quote(g.microtexture);
        }
        out << " },\n";
    }
    if (p.track_limits != TrackLimits{}) {
        auto limits = p.track_limits;
        out << "  track_limits: {";
        first = true;
        if (limits.listed) {
            out << " listed: true";
            first = false;
        }
        for (const auto& [name, field] : track_limit_fields(limits)) {
            out << (first ? " " : ", ") << name << ": " << json5::number(*field);
            first = false;
        }
        out << " },\n";
    }
    out << "}\n";
    return out.str();
}

bool save_project(const Project& project, std::string& error) {
    if (!write_file_atomically(project.root / project_file_name, project_text(project))) {
        error = utf8(project.root / project_file_name) + ": cannot be written";
        return false;
    }
    return true;
}

bool rename_drop_folders(const fs::path& root, const std::map<std::string, std::string>& folders, std::string& error) {
    const auto file = root / project_file_name;
    auto text = read_whole(file);
    if (!text) {
        error = utf8(file) + ": cannot be read";
        return false;
    }
    const auto before = *text;
    const auto parsed = json5::parse(before);
    const auto* all = parsed.ok() ? parsed.value->find("drop_folders") : nullptr;
    if (!all || !all->is_object()) {
        error = utf8(file) + ": drop_folders: an object expected";
        return false;
    }
    // Where each is written, the last one first: those before it stay in place.
    std::map<std::size_t, std::pair<std::size_t, std::string>, std::greater<>> places; // begin: end, the new text
    for (const auto& [kind, folder] : folders) {
        const auto* value = all->find(kind);
        std::size_t at = 0;
        for (int line = 1; value && line < value->line && at != std::string::npos; ++line) at = before.find('\n', at) + 1;
        for (int column = 1; value && column < value->column && at < before.size(); ++column)
            do ++at;
            while (at < before.size() && (static_cast<unsigned char>(before[at]) & 0xC0) == 0x80); // a column per character
        if (!value || !value->is_string() || at >= before.size() || (before[at] != '"' && before[at] != '\'')) {
            error = utf8(file) + ": drop_folders: " + kind + ": a folder expected";
            return false;
        }
        std::size_t end = at + 1;
        while (end < before.size() && before[end] != before[at]) end += before[end] == '\\' ? 2 : 1;
        places[at] = {(std::min)(end + 1, before.size()), json5::quote(folder)};
    }
    for (const auto& [begin, change] : places) text->replace(begin, change.first - begin, change.second);
    // As the file is still: another program's change is never written over.
    if (!write_file_atomically(file, *text, [&] { return read_whole(file) == before; })) {
        error = utf8(file) + ": cannot be written";
        return false;
    }
    return true;
}

std::optional<Project> create_project(const fs::path& folder, const std::string& name, const std::string& id, std::string& error) {
    if (!valid_route_id(id)) {
        error = "the route id may hold letters, digits, _ - . only";
        return std::nullopt;
    }
    std::error_code ec;
    if (fs::exists(folder / project_file_name, ec)) {
        error = utf8(folder) + ": a project is there already";
        return std::nullopt;
    }
    for (const char* sub : {"Scenes/tiles", "Content/SHAPES", "Content/TEXTURES", "Content/Models", "Content/Textures", "Content/Ground", "Terrain", "Overlays",
                            "Library"}) {
        fs::create_directories(folder / sub, ec);
        if (ec) {
            error = utf8(folder / sub) + ": " + ec.message();
            return std::nullopt;
        }
    }
    Project p;
    p.root = folder;
    p.name = name.empty() ? id : name;
    p.id = id;
    p.drop_folders = {{"models", "Content/Models"},   {"textures", "Content/Textures"}, {"sounds", "Content/Sounds"},
                      {"scripts", "Content/Scripts"}, {"other", "Content/Other"},     {"ground", "Content/Ground"}};
    write_file_atomically(folder / "Library" / ".gitignore", "*\n");
    write_file_atomically(folder / ".gitignore", "Library/\n");
    if (!save_project(p, error)) return std::nullopt;
    return p;
}

formats::RouteDefinition project_route_definition(const Project& project) {
    formats::RouteDefinition route;
    route.route_id = project.id;
    route.name = project.name.empty() ? project.id : project.name;
    route.start = formats::RoutePosition{.tile_x = project.start_tile_x, .tile_z = project.start_tile_z};
    // A main line's: 120 km/h where no post says otherwise, 25 km/h at a
    // restriction (0 was "not given": no limit at all). The route scene's
    // Route holds them: the author's to change.
    route.speed_limit = 120.0f / 3.6f;
    route.temp_restricted_speed = 25.0f / 3.6f;
    return route;
}

bool write_route_scene(const Project& project, std::string& error) {
    const auto file = project.scenes() / "route.scene.json5";
    std::error_code ec;
    if (fs::exists(file, ec)) return true;
    fs::create_directories(project.scenes(), ec);
    const auto scene = assets::route_to_scene(project_route_definition(project), project.id + ".trk", {});
    if (!write_file_atomically(file, scene::save_scene(*scene))) {
        error = utf8(file) + ": cannot be written";
        return false;
    }
    return true;
}

fs::path default_projects_folder() {
#ifdef _WIN32
    PWSTR documents = nullptr;
    fs::path folder;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &documents)) && documents) folder = fs::path(documents);
    CoTaskMemFree(documents);
    if (!folder.empty()) return folder / "openRTS" / "Projects";
#else
    if (const char* home = std::getenv("HOME")) return fs::path(home) / "Documents" / "openRTS" / "Projects";
#endif
    return fs::current_path() / "Projects";
}

} // namespace openrts::project

// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "convert.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <utility>

#include <openrts/core/core.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/formats/zds_route.hpp>

#include "layout.hpp"
#include "msts_text.hpp"
#include "route_writer.hpp"
#include "signal_set.hpp"

namespace openrts::zds {
namespace {

namespace fs = std::filesystem;

[[nodiscard]] std::string lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

[[nodiscard]] std::string utf8(const fs::path& path) {
    const auto text = path.u8string();
    return {text.begin(), text.end()};
}

[[nodiscard]] fs::path from_utf8(const std::string& text) { return fs::path(std::u8string(text.begin(), text.end())); }

// A child folder whatever its letters' case (ROUTES, Routes).
[[nodiscard]] std::optional<fs::path> child(const fs::path& folder, const std::string& name) {
    std::error_code error;
    if (fs::is_directory(folder / name, error)) return folder / name;
    for (const auto& entry : fs::directory_iterator(folder, error)) {
        if (entry.is_directory(error) && lower(utf8(entry.path().filename())) == lower(name)) return entry.path();
    }
    return std::nullopt;
}

// --- the route's own files (files_list) ---------------------------------------

struct ListedFile {
    std::string path; // relative to the route's folder, '/' between folders
    bool stamped = false;
    std::uintmax_t size{};
    long long time{}; // last write time's ticks
};

[[nodiscard]] std::string relative_text(const fs::path& path) {
    const auto text = path.generic_u8string();
    return {text.begin(), text.end()};
}

[[nodiscard]] std::optional<std::pair<std::uintmax_t, long long>> stamp(const fs::path& file) {
    std::error_code error;
    const auto size = fs::file_size(file, error);
    if (error) return std::nullopt;
    const auto time = fs::last_write_time(file, error);
    if (error) return std::nullopt;
    return std::pair{size, static_cast<long long>(time.time_since_epoch().count())};
}

// Changed since the converter wrote it (by the player).
[[nodiscard]] bool changed(const fs::path& folder, const ListedFile& file) {
    if (!file.stamped) return false;
    const auto now = stamp(folder / from_utf8(file.path));
    return now && (now->first != file.size || now->second != file.time);
}

[[nodiscard]] bool electrification_file(const std::string& key) { return key.ends_with(".electrotype") || key.ends_with(".electrodb"); }

// The converter's files of the route made before, by their lower-case paths.
[[nodiscard]] std::map<std::string, ListedFile> previous_files(const fs::path& folder, const std::string& route_id) {
    std::map<std::string, ListedFile> out;
    if (std::ifstream in(folder / files_list, std::ios::binary); in) {
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty() || line.front() == '#') continue;
            ListedFile file;
            const auto a = line.find('\t');
            const auto b = a == std::string::npos ? std::string::npos : line.find('\t', a + 1);
            file.path = line.substr(0, a);
            if (b != std::string::npos) {
                file.stamped = true;
                file.size = std::strtoull(line.substr(a + 1, b - a - 1).c_str(), nullptr, 10);
                file.time = std::strtoll(line.substr(b + 1).c_str(), nullptr, 10);
            }
            if (!file.path.empty()) out[lower(file.path)] = std::move(file);
        }
        return out;
    }
    // Made before the list: what the converter always made (its scenery's
    // models and images are only written over).
    for (const auto& name : {route_id + ".tdb", route_id + ".trk", route_id + ".rtsdb", std::string("tsection.dat"), std::string("sigcfg.dat"),
                             std::string("sigscr.dat"), "PATHS/" + route_id + "_1.pat", "PATHS/" + route_id + "_2.pat"})
        out[lower(name)] = {.path = name};
    std::error_code error;
    for (const auto& entry : fs::directory_iterator(folder / "WORLD", error)) {
        const auto name = utf8(entry.path().filename());
        if (lower(name).ends_with(".w")) out[lower("WORLD/" + name)] = {.path = "WORLD/" + name};
    }
    return out;
}

// After a conversion: the converter's old files it did not make again and
// nobody changed removed (when it went through), the files it did not make
// listed as kept, the list of its files written.
void list_files(const fs::path& folder, const std::map<std::string, ListedFile>& previous, const bool own_electrification, ConvertResult& result) {
    std::map<std::string, ListedFile> made;
    for (const auto& file : take_written()) {
        const auto relative = file.lexically_relative(folder);
        if (relative.empty() || *relative.begin() == "..") continue; // ZDS_General's and the like
        ListedFile entry{.path = relative_text(relative)};
        made.emplace(lower(entry.path), std::move(entry));
    }
    for (auto& [key, entry] : made) {
        if (const auto now = stamp(folder / from_utf8(entry.path))) {
            entry.stamped = true;
            entry.size = now->first;
            entry.time = now->second;
        }
    }
    if (result.ok()) {
        std::set<fs::path> emptied;
        for (const auto& [key, entry] : previous) {
            if (made.contains(key)) continue;
            // The player's now: changed since, or beside his own electrification.
            if (changed(folder, entry) || (own_electrification && electrification_file(key))) continue;
            std::error_code error;
            const auto path = folder / from_utf8(entry.path);
            if (fs::remove(path, error)) {
                ++result.removed_files;
                emptied.insert(path.parent_path());
            }
        }
        // Folders those left empty (not the route's own).
        for (auto it = emptied.rbegin(); it != emptied.rend(); ++it) {
            for (auto f = *it; f != folder && f.native().size() > folder.native().size(); f = f.parent_path()) {
                std::error_code error;
                if (!fs::is_empty(f, error) || error || !fs::remove(f, error)) break;
            }
        }
        std::error_code error;
        for (auto it = fs::recursive_directory_iterator(folder, error); !error && it != fs::recursive_directory_iterator(); it.increment(error)) {
            if (!it->is_regular_file(error)) continue;
            const auto relative = relative_text(it->path().lexically_relative(folder));
            const auto key = lower(relative);
            if (!made.contains(key) && key != files_list) result.kept_files.push_back(relative);
        }
        std::sort(result.kept_files.begin(), result.kept_files.end());
    } else {
        // Not made through: its old files stay listed with the new ones.
        for (const auto& [key, entry] : previous) made.try_emplace(key, entry);
    }
    std::error_code error;
    if (!fs::is_directory(folder, error)) return;
    std::ofstream out(folder / files_list, std::ios::binary);
    out << "# openrts-zds-convert: the files it made in this folder (size, time). Converting the route again, it removes\n"
           "# those of them it no longer makes and nobody changed; every other file stays.\n";
    for (const auto& [key, entry] : made) {
        out << entry.path;
        if (entry.stamped) out << '\t' << entry.size << '\t' << entry.time;
        out << '\n';
    }
}

} // namespace

std::vector<EnvironmentSource> environment_routes(const fs::path& rts_root) {
    std::vector<EnvironmentSource> out;
    const auto routes = child(rts_root, "ROUTES");
    if (!routes) return out;
    std::error_code error;
    for (const auto& entry : fs::directory_iterator(*routes, error)) {
        if (!entry.is_directory(error) || !child(entry.path(), "ENVFILES")) continue;
        const auto definition = formats::load_route_definition(entry.path());
        if (!definition.ok() || definition.environments.empty()) continue;
        out.push_back({utf8(entry.path().filename()), entry.path()});
    }
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return lower(a.name) < lower(b.name); });
    return out;
}

fs::path mod_routes_folder(const fs::path& rts_root) {
    const auto mods = child(rts_root, "MODS_OPENRTS").value_or(rts_root / "MODS_OPENRTS");
    return child(mods, mod_name).value_or(mods / mod_name) / "ROUTES";
}

bool register_mod(const fs::path& rts_root, std::string& error) {
    const auto file = rts_root / "openrts.ini";
    std::string text;
    {
        std::ifstream in(file, std::ios::binary);
        if (in) text.assign(std::istreambuf_iterator<char>(in), {});
    }
    // Already listed: a line of [Mods] naming it (bare or "n = name").
    std::istringstream lines(text);
    std::string line, section;
    bool listed = false, has_mods = false;
    const auto trim = [](std::string s) {
        const auto a = s.find_first_not_of(" \t\r\n\xEF\xBB\xBF");
        if (a == std::string::npos) return std::string();
        const auto b = s.find_last_not_of(" \t\r\n");
        return s.substr(a, b - a + 1);
    };
    while (std::getline(lines, line)) {
        auto t = trim(line.substr(0, line.find(';')));
        if (t.empty()) continue;
        if (t.front() == '[' && t.back() == ']') {
            section = lower(trim(t.substr(1, t.size() - 2)));
            has_mods = has_mods || section == "mods";
            continue;
        }
        if (section != "mods") continue;
        if (const auto equals = t.find('='); equals != std::string::npos) t = trim(t.substr(equals + 1));
        listed = listed || lower(t) == mod_name;
    }
    if (listed) return true;
    const std::string newline = text.find("\r\n") != std::string::npos || text.empty() ? "\r\n" : "\n";
    if (!text.empty() && text.back() != '\n') text += newline;
    if (!has_mods) {
        text += "[Mods]" + newline + mod_name + newline;
    } else {
        // Right after the [Mods] header: the converted routes first in the
        // load order, so a mod of the same route's name wins.
        std::string out;
        std::istringstream again(text);
        bool added = false;
        while (std::getline(again, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            out += line + newline;
            if (!added && lower(trim(line)) == "[mods]") {
                out += std::string(mod_name) + newline;
                added = true;
            }
        }
        text = out;
    }
    std::ofstream out(file, std::ios::binary);
    out << text;
    if (!out) {
        error = "cannot write " + utf8(file);
        return false;
    }
    return true;
}

Existing existing_route(const fs::path& folder) {
    std::error_code error;
    if (!fs::exists(folder, error)) return Existing::none;
    return fs::exists(folder / source_file, error) ? Existing::converted : Existing::other;
}

std::string default_route_id(const std::string& zds_name) {
    std::string id = "ZDS-" + zds_name;
    for (auto& c : id)
        if (c == ' ') c = '_';
    return id;
}

namespace {

// The conversion itself: the files written into `folder`.
void make_route(const ConvertRequest& request, const formats::ZdsRoute& route, const Layout& layout, const fs::path& folder, ConvertResult& result);

} // namespace

ConvertResult convert(const ConvertRequest& request) {
    ConvertResult result;
    (void)take_written(); // what was written before this conversion
    const auto route = formats::load_zds_route(request.source.folder, request.language);
    if (!route.ok()) {
        result.error = utf8(request.source.folder) + ": " + route.error;
        return result;
    }
    if (request.route_id.empty() || request.route_id.find_first_of("\\/:*?\"<>|") != std::string::npos) {
        result.error = "the route's folder name is empty or has a character a folder cannot have";
        return result;
    }
    if (lower(request.route_id) == lower(general_route_id)) {
        result.error = std::string(general_route_id) + " is the game's content's folder: give the route another name";
        return result;
    }
    const auto layout = lay_out(route);
    const auto folder = request.routes_folder / from_utf8(request.route_id);
    result.folder = folder;
    switch (existing_route(folder)) {
    case Existing::none:
        break;
    case Existing::converted:
        // The converter's own route: made again over it; its old files it
        // no longer makes are removed afterwards (an old place's world
        // files), the player's stay (testers 2026-12-05: the folder was
        // emptied first, the electrification made in RTS's editor lost).
        result.replaced = true;
        break;
    case Existing::other:
        result.error = utf8(folder) + " is there and is not a route the converter made: give another folder name";
        return result;
    }
    const auto previous = result.replaced ? previous_files(folder, request.route_id) : std::map<std::string, ListedFile>{};
    // The player's own electrification (an .electrotype or .electrodb the
    // converter did not make, or changed since): kept, none made.
    {
        std::error_code error;
        for (const auto& entry : fs::directory_iterator(folder, error)) {
            const auto name = lower(utf8(entry.path().filename()));
            if (!electrification_file(name) || !entry.is_regular_file(error)) continue;
            const auto it = previous.find(name);
            if (it == previous.end() || changed(folder, it->second)) result.own_electrification = true;
        }
    }
    // The track database it was made on: told when the new one is another
    // (its nodes, its places may be others now).
    const auto tdb = folder / from_utf8(request.route_id + ".tdb");
    const auto read_tdb = [&tdb] {
        std::string bytes;
        std::ifstream in(tdb, std::ios::binary);
        if (in) bytes.assign(std::istreambuf_iterator<char>(in), {});
        return bytes;
    };
    const auto tdb_before = result.own_electrification ? read_tdb() : std::string{};
    make_route(request, route, layout, folder, result);
    list_files(folder, previous, result.own_electrification, result);
    if (result.ok() && !tdb_before.empty() && read_tdb() != tdb_before) {
        result.own_electrification_moved = true;
        result.lines.push_back("the track database is not the one the route's own electrification was made on (the converter lays the track "
                               "otherwise now, or the route has another place): check it in RTS's route extensions editor");
    }
    if (result.replaced) {
        result.lines.push_back("the route made before was made again: " + std::to_string(result.removed_files) +
                               " of its old files it no longer makes removed");
    }
    if (!result.kept_files.empty()) {
        std::string names;
        for (std::size_t i = 0; i < result.kept_files.size() && i < 6; ++i) names += (i ? ", " : "") + result.kept_files[i];
        if (result.kept_files.size() > 6) names += ", ...";
        result.lines.push_back(std::to_string(result.kept_files.size()) + " files the converter did not make kept: " + names);
    }
    return result;
}

namespace {

void make_route(const ConvertRequest& request, const formats::ZdsRoute& route, const Layout& layout, const fs::path& folder, ConvertResult& result) {
    // The game's library once for every route (ZDS_General beside them):
    // made first when it is not there or is of another ZDS build.
    GeneralContent library;
    const bool shared = request.scenery && request.shared_library && request.textures == TextureTarget::openrts && !request.game_folder.empty();
    if (shared) {
        library = load_general_content(request.routes_folder);
        if (!library.ok() || library.steam_build != request.steam_build || library.target != request.textures
            || library.winter != request.winter_textures) {
            const auto made = convert_general_content({.game_folder = request.game_folder,
                                                       .routes_folder = request.routes_folder,
                                                       .steam_build = request.steam_build,
                                                       .target = request.textures,
                                                       .winter = request.winter_textures,
                                                       .progress =
                                                           [&](const std::string& stage, const double fraction) {
                                                               if (request.progress) request.progress("game content: " + stage, fraction);
                                                           }});
            if (!made.ok()) {
                result.error = "the game's content: " + made.error;
                return;
            }
            result.library_converted = true;
            result.library_shapes = made.shapes;
            result.library_textures = made.textures + made.night_textures + made.winter_textures;
            result.lines.push_back("the game's content into " + utf8(request.routes_folder / general_route_id) + ": " + std::to_string(made.objects) +
                                   " types, " + std::to_string(made.shapes) + " shapes, " + std::to_string(made.textures) + " textures, " +
                                   std::to_string(made.lamps) + " lamps");
            library = load_general_content(request.routes_folder);
        }
        if (!library.ok()) result.lines.push_back("the game's content: " + library.error + " (the route takes what it uses itself)");
    }

    // The scenery first (it is most of the work: the textures), then the
    // route with its objects in the world files.
    SceneryResult scenery;
    // ZDS's own signal models with the scenery (signal_set.hpp).
    const auto records = request.signals ? signal_records(route) : std::set<std::string>{};
    if (request.scenery) {
        scenery = convert_scenery({.zds_folder = request.source.folder,
                                   .game_folder = request.game_folder,
                                   .route_folder = folder,
                                   .target = request.textures,
                                   .winter = request.winter_textures,
                                   .general = shared && library.ok() ? &library : nullptr,
                                   .extra_types = {records.begin(), records.end()},
                                   .progress = request.progress});
        if (!scenery.ok()) {
            result.error = "the scenery: " + scenery.error;
            return;
        }
    }
    if (request.progress) request.progress("the track database and the world files", 0.995);
    RouteWriteOptions options{.routes_folder = request.routes_folder, .route_id = request.route_id, .name = request.name};
    options.origin_tile_x = request.origin.x;
    options.origin_tile_z = request.origin.z;
    options.environment_from = request.environment_from;
    // ZDS's own track models replace RTS's dynamic track (the track
    // database is the same either way).
    options.dynamic_track = request.dynamic_track || !request.scenery;
    if (request.scenery) options.scenery = &scenery.placements;
    if (scenery.general_objects > 0) options.mount_routes.push_back(general_route_id);
    // The signals: ZDS's own models lit by their configs; without the
    // scenery (no models), an installed RTS route's set.
    SignalSet signals;
    if (request.signals) {
        if (request.scenery && !scenery.type_shapes.empty()) {
            std::vector<std::string> notes;
            // The glow of the RTS route's signals (Kuban_RTS's), else of the
            // one the sky came from.
            auto light = request.signals_from.empty() ? fs::path{} : signal_light_texture(request.signals_from);
            if (light.empty() && !request.environment_from.empty()) light = signal_light_texture(request.environment_from);
            // The records' shapes: the extra types', and the map's signal
            // models' (their placements').
            auto shapes = scenery.type_shapes;
            for (const auto& placement : scenery.placements)
                if (scenery.type_configs.contains(placement.source)) shapes.emplace(placement.source, placement.shape);
            signals = zds_signal_set(route, shapes, scenery.type_configs, light, notes);
            for (const auto& note : notes) result.lines.push_back(note);
        }
        if (!signals.zds()) {
            // Why not ZDS's own (testers saw an RTS route's masts and could
            // not tell why).
            const std::string why = !request.scenery                 ? "the scenery not converted"
                                    : scenery.type_shapes.empty()     ? "none of the signal models (signal_line, signal_enter, ...) found"
                                    : signals.error.empty()           ? "none made"
                                                                      : signals.error;
            result.lines.push_back("ZDS's own signal models not used: " + why +
                                   (request.game_folder.empty() ? " (no ZDSimulator installation: its data/global/signals configs not looked for)" : ""));
            signals = request.signals_from.empty() ? SignalSet{.error = "no RTS route with a signal set given"} : signal_set(request.signals_from, &route);
        }
        if (signals.ok()) options.signals = &signals;
        else result.lines.push_back("no signals: " + signals.error);
        // The liters' plates: an installed RTS route's liters.ace (beside the
        // signal set's route, else the sky's).
        if (signals.ok()) {
            const auto rts_route = !request.signals_from.empty() ? request.signals_from : request.environment_from;
            if (!rts_route.empty()) find_liter_image(signals, rts_route.parent_path());
            if (signals.liter_image.empty()) result.lines.push_back("no liter plates on the signals: no RTS route with liters.ace");
        }
    }
    options.electrification = !result.own_electrification;
    const auto written = write_route(route, layout, options);
    if (!written.error.empty()) {
        result.error = written.error;
        return;
    }
    result.substations = written.substations;
    result.ac = written.ac;
    result.dc = written.dc;
    if (result.own_electrification) result.lines.push_back("the route's own electrification (made in RTS's editor) kept: none made from ZDS's current");
    for (const auto& station : route.stations) {
        result.stops += station.stop ? 1 : 0;
        result.timetable_stops += station.timetable ? 1 : 0;
    }
    if (result.stops > 0)
        result.lines.push_back(std::to_string(result.stops) + " stopping points among the stations (" + std::to_string(result.timetable_stops) +
                               " of them found in the scenarios' timetables only)");
    if (options.signals) {
        std::vector<std::string> notes;
        if (!copy_signal_set(signals, folder, notes)) notes.push_back("the signal set was not copied whole");
        for (const auto& note : notes) result.lines.push_back(note);
        result.lines.push_back(signals.zds() ? "ZDS's own signal models, lit by their configs (" + std::to_string(signals.zds_styles.size()) + " kinds)"
                                             : "signals of " + utf8(signals.from.filename()) + " (sigcfg.dat, sigscr.dat, their shapes and images; " +
                                                   std::to_string(signals.styles.size()) + " kinds of mast)");
        if (written.signs > 0) {
            std::vector<std::string> sign_notes;
            const auto shapes = write_signal_signs(written.sign_shapes, folder, sign_notes);
            for (const auto& note : sign_notes) result.lines.push_back(note);
            result.lines.push_back(std::to_string(written.signs) + " signs on masts (the pre-entry signals' stripes; " + std::to_string(shapes) + " shapes)");
        }
        if (written.liter_plates > 0) {
            std::vector<std::string> plate_notes;
            const auto shapes = write_liter_plates(signals, written.plates, folder, plate_notes);
            for (const auto& note : plate_notes) result.lines.push_back(note);
            result.lines.push_back(std::to_string(written.liter_plates) + " signals' liters on plates (" + std::to_string(shapes) + " shapes, " +
                                   utf8(signals.liter_image.parent_path().parent_path().filename()) + "'s liters.ace" +
                                   (signals.full_liters ? ")" : ", only the cells every copy shares)"));
        }
    }
    result.signals = written.signals;
    result.speed_posts = written.speed_posts;
    result.platforms = written.platforms;
    if (request.scenery) {
        result.statics = written.statics;
        result.shapes = scenery.shapes;
        result.textures = scenery.textures + scenery.night_textures + scenery.winter_textures;
        result.bc1_textures = scenery.texture_formats.contains("DXT1") ? scenery.texture_formats.at("DXT1") : 0;
        result.bc7_textures = scenery.texture_formats.contains("BC7") ? scenery.texture_formats.at("BC7") : 0;
        result.left_out = scenery.unknown_types;
        result.lamps = scenery.lamps;
        result.shared_objects = scenery.general_objects;
        result.source_bytes = scenery.source_bytes;
        result.ace_bytes = scenery.ace_bytes;
        result.texture_report = scenery.texture_report;
        std::string formats_text;
        for (const auto& [name, count] : scenery.texture_formats) formats_text += (formats_text.empty() ? "" : ", ") + std::to_string(count) + " " + name;
        result.lines.push_back(std::to_string(written.statics) + " objects of route1.map, " + std::to_string(scenery.shapes) + " shapes, " +
                               std::to_string(scenery.textures) + " textures (" + formats_text + "), " + std::to_string(scenery.night_textures) +
                               " night and " + std::to_string(scenery.winter_textures) + " winter ones: " + std::to_string(scenery.source_bytes / 1048576) + " MB of images in " +
                               std::to_string(scenery.ace_bytes / 1048576) + " MB");
        if (scenery.lamps > 0) result.lines.push_back(std::to_string(scenery.lamps) + " lamps lighting at night");
        if (scenery.general_objects > 0)
            result.lines.push_back(std::to_string(scenery.general_objects) + " objects from the game's content (" + general_route_id + ", mounted by the route)");
        for (const auto& note : scenery.notes) result.lines.push_back(note);
    }
    // What it was made from: a network game needs everyone's route made from
    // the same ZDS build for the same place.
    {
        std::ofstream file(folder / source_file, std::ios::binary);
        note_written(folder / source_file);
        file << "route " << route.name << "\nsteam-app " << zds_app_id << "\nsteam-build " << request.steam_build << "\n";
        if (!request.source.workshop_item.empty()) file << "workshop-item " << request.source.workshop_item << "\n";
        file << "place " << request.place << "\ntile " << request.origin.x << " " << request.origin.z << "\n";
        if (!request.environment_from.empty()) file << "environment " << utf8(request.environment_from.filename()) << "\n";
        file << "converter openRTS " << core::version() << "\n";
    }
    for (std::size_t t = 0; t < 2; ++t) {
        result.elements[t] = route.tracks[t].size();
        result.length[t] = layout.length[t];
        result.lines.push_back("track " + std::to_string(t + 1) + ": " + std::to_string(route.tracks[t].size()) + " elements, " +
                               std::to_string(std::lround(layout.length[t])) + " m");
    }
    result.lines.push_back(std::to_string(written.nodes) + " track nodes, " + std::to_string(written.sections) + " sections, " +
                           std::to_string(written.objects) + " objects in " + std::to_string(written.world_files) + " world files");
    for (const auto& note : written.notes) result.lines.push_back(note);
    result.nodes = written.nodes;
    result.sections = written.sections;
    result.objects = written.objects;
    result.world_files = written.world_files;
    result.junctions = written.junctions;
    result.skipped_lines = route.warnings.size();
    if (!route.warnings.empty()) result.lines.push_back(std::to_string(route.warnings.size()) + " lines of the ZDS files skipped");
}

} // namespace

} // namespace openrts::zds

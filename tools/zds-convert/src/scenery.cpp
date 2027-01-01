// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "scenery.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <numbers>
#include <set>
#include <sstream>
#include <tuple>

#include <openrts/formats/bmp_tga.hpp>
#include <openrts/formats/zds_scenery.hpp>

#include "lamps.hpp"
#include "shape_writer.hpp"

namespace openrts::zds {
namespace {

namespace fs = std::filesystem;
constexpr double degrees = std::numbers::pi / 180.0;

[[nodiscard]] std::string lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

[[nodiscard]] std::string utf8(const fs::path& path) {
    const auto text = path.u8string();
    return {text.begin(), text.end()};
}

[[nodiscard]] fs::path from_utf8(const std::string& text) { return fs::path(std::u8string(text.begin(), text.end())); }

// A path of objects.ref (`\models\x.dmd`) in the route's folder.
[[nodiscard]] fs::path in_route(const fs::path& folder, std::string relative) {
    std::replace(relative.begin(), relative.end(), '\\', '/');
    while (!relative.empty() && relative.front() == '/') relative.erase(relative.begin());
    return folder / from_utf8(relative);
}

// A file name RTS takes: letters, digits, _ - + . kept, the rest '_'.
[[nodiscard]] std::string file_name(const std::string& text) {
    std::string out;
    for (const unsigned char c : text) out += std::isalnum(c) || c == '_' || c == '-' || c == '+' || c == '.' ? static_cast<char>(c) : '_';
    return out.empty() ? std::string("object") : out;
}

// A name not taken yet (case ignored): `stem`, `stem_2`, ...
[[nodiscard]] std::string unique(std::set<std::string>& taken, const std::string& stem) {
    std::string name = stem;
    for (int n = 2; !taken.insert(lower(name)).second; ++n) name = stem + "_" + std::to_string(n);
    return name;
}

[[nodiscard]] const char* format_name(const formats::AceFormat format) {
    switch (format) {
    case formats::AceFormat::dxt1: return "DXT1";
    case formats::AceFormat::bc7: return "BC7";
    case formats::AceFormat::rgba: return "RGBA";
    case formats::AceFormat::dxt5: return "DXT5";
    default: return "other";
    }
}

// Where ZDS looks a name up after the route's objects.ref: the game's library
// (data/global/objects.ref: signals, relay cabinets, trees, the common
// track) and its standing stock (data/traffic/traffic.ref: the wagons a yard
// is full of), each one's paths from its own folder. Kyiv-Poltava's map
// names 1773 objects of these two.
struct TypeSource {
    formats::ZdsObjectTypes types;
    fs::path base;
};

[[nodiscard]] std::vector<TypeSource> game_libraries(const fs::path& game_folder) {
    std::vector<TypeSource> libraries;
    if (game_folder.empty()) return libraries;
    const auto global = game_folder / "data" / "global";
    const auto traffic = game_folder / "data" / "traffic";
    std::error_code ec;
    if (fs::is_regular_file(global / "objects.ref", ec)) {
        auto library = formats::load_zds_object_types(global);
        if (library.ok()) libraries.push_back({std::move(library), global});
    }
    if (fs::is_regular_file(traffic / "traffic.ref", ec)) {
        std::ifstream in(traffic / "traffic.ref", std::ios::binary);
        const std::string bytes(std::istreambuf_iterator<char>(in), {});
        auto library = formats::parse_zds_object_types(bytes);
        if (library.ok()) libraries.push_back({std::move(library), traffic});
    }
    return libraries;
}

// A type to convert: its name in lower case, the type, the folder its paths
// start from.
struct Wanted {
    std::string name;
    const formats::ZdsObjectType* type = nullptr;
    fs::path base;
};

struct Converted {
    std::map<std::string, GeneralContent::Shape> shape_of; // a type converted -> its shape
    std::set<std::string> missing_models;                  // types whose model is not there
};

using Report = std::function<void(const std::string&, double)>;

// The types' shapes and images into `out` (its SHAPES, TEXTURES,
// TEXTURES/NIGHT and, `winter`, TEXTURES/SNOW): one shape a model, image and
// smoothing, one image once.
// The names taken (lower case, no extension) are kept away from.
Converted convert_types(const std::vector<Wanted>& wanted, const fs::path& out, const TextureTarget target, const double bc1_psnr,
                        const bool winter, std::set<std::string>& taken_shapes, std::set<std::string>& taken_textures, const Report& report,
                        SceneryResult& result) {
    Converted converted;
    // An image beside another, its name with `suffix` (any case, the same
    // extension first): `track.bmp` -> `track_night.bmp`. Empty: none.
    std::map<fs::path, std::map<std::string, fs::path>> folders; // a folder -> its files by lower-case name
    const auto beside = [&](const fs::path& image, const std::string& suffix) -> fs::path {
        auto [it, inserted] = folders.try_emplace(image.parent_path());
        if (inserted) {
            std::error_code ec;
            for (fs::directory_iterator files(image.parent_path(), ec), end; !ec && files != end; files.increment(ec))
                if (files->is_regular_file(ec)) it->second[lower(utf8(files->path().filename()))] = files->path();
        }
        const auto stem = lower(utf8(image.stem())) + suffix;
        if (const auto same = it->second.find(stem + lower(utf8(image.extension()))); same != it->second.end()) return same->second;
        for (const char* extension : {".bmp", ".tga"})
            if (const auto other = it->second.find(stem + extension); other != it->second.end()) return other->second;
        return {};
    };

    // The shapes the types need: one a model, image and smoothing.
    struct ShapeKey {
        std::string model, texture;
        bool smooth;
        auto operator<=>(const ShapeKey&) const = default;
    };
    struct ShapeEntry {
        std::string name; // without .s
        fs::path model;
        fs::path texture;       // the day image, empty: none
        fs::path night_texture; // its _night variant, empty: none
        fs::path snow_texture;  // its _snow variant (winter), empty: none
        bool smooth = false;
        bool written = false;
        std::size_t lamps{}; // its lamps (lamps.hpp)
    };
    std::map<ShapeKey, ShapeEntry> shapes;
    std::map<std::string, const ShapeKey*> type_shape; // a type's name -> its shape
    for (const auto& [name, type, base] : wanted) {
        const auto model = in_route(base, type->model);
        std::error_code ec;
        if (!fs::is_regular_file(model, ec)) {
            converted.missing_models.insert(name);
            continue;
        }
        const auto texture = type->textures.empty() ? fs::path() : in_route(base, type->textures.front());
        ShapeKey key{lower(utf8(model)), lower(utf8(texture)), type->smooth};
        auto [it, inserted] = shapes.try_emplace(key);
        if (inserted) {
            it->second.name = unique(taken_shapes, file_name(type->name));
            it->second.model = model;
            it->second.smooth = type->smooth;
            it->second.texture = texture;
            for (std::size_t k = 1; k < type->textures.size(); ++k) {
                const auto stem = lower(fs::path(type->textures[k]).stem().string());
                if (stem.ends_with("_night")) it->second.night_texture = in_route(base, type->textures[k]);
                else if (winter && stem.ends_with("_snow") && !stem.ends_with("_night_snow"))
                    it->second.snow_texture = in_route(base, type->textures[k]);
            }
            // ZDS finds <name>_night beside the day image by itself (the
            // Steam routes name few in objects.ref: Kyiv-Poltava none of its
            // 113, its lamps' Fonar_night.bmp among them).
            if (it->second.night_texture.empty() && !texture.empty()) it->second.night_texture = beside(texture, "_night");
            // Its winter one the same way: <name>_snow (the game's library
            // has hundreds: houses, bridges, platforms). A winter night's
            // (_night_snow) has no place in MSTS's folders: NIGHT serves.
            if (winter && it->second.snow_texture.empty() && !texture.empty()) it->second.snow_texture = beside(texture, "_snow");
        }
        type_shape[name] = &it->first;
    }

    // The images: each once, a name of its own in TEXTURES.
    struct TextureEntry {
        std::string ace; // its file name
        TextureResult converted;
        bool done = false;
    };
    std::map<std::string, TextureEntry> textures; // the source's path in lower case
    const auto texture_name = [&](const fs::path& source) -> TextureEntry& {
        auto [it, inserted] = textures.try_emplace(lower(utf8(source)));
        if (inserted) it->second.ace = unique(taken_textures, file_name(utf8(source.stem()))) + ".ace";
        return it->second;
    };
    std::vector<fs::path> day_sources;
    for (auto& [_, shape] : shapes) {
        if (shape.texture.empty()) continue;
        std::error_code ec;
        if (!fs::is_regular_file(shape.texture, ec)) {
            ++result.missing_textures;
            shape.texture.clear();
            continue;
        }
        if (!texture_name(shape.texture).done) day_sources.push_back(shape.texture);
    }
    std::sort(day_sources.begin(), day_sources.end());
    day_sources.erase(std::unique(day_sources.begin(), day_sources.end()), day_sources.end());
    const auto textures_folder = out / "TEXTURES";
    std::size_t done = 0;
    for (const auto& source : day_sources) {
        auto& entry = texture_name(source);
        report("textures: " + utf8(source.filename()), 0.05 + 0.8 * static_cast<double>(done++) / static_cast<double>((std::max<std::size_t>)(day_sources.size(), 1)));
        entry.converted = convert_texture(source, textures_folder / entry.ace, target, bc1_psnr);
        entry.done = true;
        if (!entry.converted.ok()) {
            ++result.failed_textures;
            result.notes.push_back("texture " + utf8(source.filename()) + ": " + entry.converted.error);
            continue;
        }
        ++result.textures;
        ++result.texture_formats[format_name(entry.converted.format)];
        {
            const auto& c = entry.converted;
            const char* alpha = c.alpha == TextureAlpha::opaque ? "opaque" : c.alpha == TextureAlpha::cutout ? "cutout" : "blended";
            char line[512];
            std::snprintf(line, sizeof line, "%-40s %5ux%-5u %-7s BC1 %5.1f dB -> %-4s %8llu -> %8llu bytes%s", utf8(source.filename()).c_str(), c.width,
                          c.height, alpha, c.bc1_psnr, format_name(c.format), static_cast<unsigned long long>(c.source_bytes),
                          static_cast<unsigned long long>(c.ace_bytes), c.scaled ? " (scaled)" : "");
            result.texture_report.emplace_back(line);
        }
        result.source_bytes += entry.converted.source_bytes;
        result.ace_bytes += entry.converted.ace_bytes;
    }
    // Night images under the day image's name in TEXTURES/NIGHT.
    std::set<std::string> nights_done;
    for (auto& [_, shape] : shapes) {
        if (shape.texture.empty() || shape.night_texture.empty()) continue;
        std::error_code ec;
        const auto& day = texture_name(shape.texture);
        if (!day.converted.ok() || !fs::is_regular_file(shape.night_texture, ec)) {
            shape.night_texture.clear();
            continue;
        }
        if (!nights_done.insert(lower(day.ace)).second) continue;
        report("night textures: " + utf8(shape.night_texture.filename()), 0.86);
        const auto night = convert_texture(shape.night_texture, textures_folder / "NIGHT" / day.ace, target, bc1_psnr);
        if (night.ok()) {
            ++result.night_textures;
            result.source_bytes += night.source_bytes;
            result.ace_bytes += night.ace_bytes;
        } else {
            result.notes.push_back("night texture " + utf8(shape.night_texture.filename()) + ": " + night.error);
            shape.night_texture.clear();
        }
    }
    // Winter images under the day image's name in TEXTURES/SNOW: RTS and
    // openRTS take them in winter, and in spring or autumn while it snows
    // (ESD_Alternative_Texture's snow).
    std::set<std::string> winters_done;
    for (auto& [_, shape] : shapes) {
        if (shape.texture.empty() || shape.snow_texture.empty()) continue;
        std::error_code ec;
        const auto& day = texture_name(shape.texture);
        if (!day.converted.ok() || !fs::is_regular_file(shape.snow_texture, ec)) {
            shape.snow_texture.clear();
            continue;
        }
        if (!winters_done.insert(lower(day.ace)).second) continue;
        report("winter textures: " + utf8(shape.snow_texture.filename()), 0.87);
        const auto snow = convert_texture(shape.snow_texture, textures_folder / "SNOW" / day.ace, target, bc1_psnr);
        if (snow.ok()) {
            ++result.winter_textures;
            result.source_bytes += snow.source_bytes;
            result.ace_bytes += snow.ace_bytes;
        } else {
            result.notes.push_back("winter texture " + utf8(shape.snow_texture.filename()) + ": " + snow.error);
            shape.snow_texture.clear();
        }
    }

    // The shapes.
    const auto shapes_folder = out / "SHAPES";
    done = 0;
    for (auto& [_, shape] : shapes) {
        if (done % 25 == 0) report("models: " + shape.name, 0.88 + 0.1 * static_cast<double>(done) / static_cast<double>(shapes.size()));
        ++done;
        const auto model = formats::load_zds_model(shape.model);
        if (!model.ok()) {
            ++result.failed_models;
            result.notes.push_back("model " + utf8(shape.model.filename()) + ": " + model.error);
            continue;
        }
        ShapeOptions options;
        if (!shape.texture.empty()) {
            const auto& texture = texture_name(shape.texture);
            if (texture.converted.ok()) {
                options.image = texture.ace;
                options.alpha = texture.converted.alpha;
                options.translucent = texture.converted.translucent;
                options.v_from_bottom = zds_v_from_bottom(shape.texture);
            }
        }
        options.smooth = shape.smooth;
        options.night = !shape.night_texture.empty() && !options.image.empty();
        options.snow = !shape.snow_texture.empty() && !options.image.empty();
        // A lamp's lamps, where its night image glows (lamps.hpp).
        if (options.night && (lamp_like(shape.name) || lamp_like(utf8(shape.model.stem())))) {
            const auto night = formats::decode_image_path(shape.night_texture);
            if (night.ok()) options.lights = find_lamps(model, *night.image, options.v_from_bottom);
            shape.lamps = options.lights.size();
        }
        options.packed = target == TextureTarget::openrts;
        const auto written = write_shape(model, options, shapes_folder, shape.name);
        if (!written.ok()) {
            result.notes.push_back("model " + utf8(shape.model.filename()) + ": " + written.error);
            if (written.triangles == 0) {
                ++result.failed_models;
                continue;
            }
        }
        shape.written = true;
        ++result.shapes;
    }
    for (const auto& [name, key] : type_shape) {
        const auto& shape = shapes.at(*key);
        if (shape.written) converted.shape_of[name] = {shape.name, shape.lamps};
    }
    return converted;
}

[[nodiscard]] std::set<std::string> stems_in(const fs::path& folder, const std::string& extension) {
    std::set<std::string> out;
    std::error_code ec;
    for (fs::directory_iterator files(folder, ec), end; !ec && files != end; files.increment(ec))
        if (files->is_regular_file(ec) && lower(utf8(files->path().extension())) == extension) out.insert(lower(utf8(files->path().stem())));
    return out;
}

} // namespace

GeneralContent load_general_content(const fs::path& routes_folder) {
    GeneralContent out;
    out.folder = routes_folder / general_route_id;
    std::ifstream in(out.folder / general_list, std::ios::binary);
    if (!in) {
        out.error = "the game's content is not converted";
        return out;
    }
    std::string line;
    bool header = false;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::istringstream words(line);
        std::string key;
        words >> key;
        if (key == "zds-general") header = true;
        else if (key == "steam-build") words >> out.steam_build;
        else if (key == "textures") {
            std::string value;
            words >> value;
            out.target = value == "rts" ? TextureTarget::rts : TextureTarget::openrts;
        } else if (key == "winter") {
            int value = 0;
            words >> value;
            out.winter = value != 0;
        } else if (key == "type") {
            const auto first = line.find('\t'), second = line.find('\t', first + 1), third = line.find('\t', second + 1);
            if (first == std::string::npos || second == std::string::npos) continue;
            GeneralContent::Shape shape{.name = line.substr(second + 1, third == std::string::npos ? std::string::npos : third - second - 1)};
            if (third != std::string::npos) shape.lamps = static_cast<std::size_t>(std::strtoull(line.c_str() + third + 1, nullptr, 10));
            out.types[line.substr(first + 1, second - first - 1)] = std::move(shape);
        }
    }
    if (!header || out.types.empty()) {
        out.error = "the game's content list is not readable";
        return out;
    }
    out.shape_names = stems_in(out.folder / "SHAPES", ".s");
    out.texture_names = stems_in(out.folder / "TEXTURES", ".ace");
    return out;
}

SceneryResult convert_scenery(const SceneryRequest& request) {
    SceneryResult result;
    const Report report = [&](const std::string& stage, const double fraction) {
        if (request.progress) request.progress(stage, fraction);
    };
    report("reading the map", 0.0);
    const auto map = formats::load_zds_map(request.zds_folder);
    if (!map.ok()) {
        result.error = map.error;
        return result;
    }
    const auto types = formats::load_zds_object_types(request.zds_folder);
    if (!types.ok()) {
        result.error = types.error;
        return result;
    }
    const auto libraries = game_libraries(request.game_folder);
    const auto* general = request.general && request.general->ok() ? request.general : nullptr;

    // The types the map uses: the route's own converted into it; the
    // library's placed from ZDS_General when it has them, else converted
    // into the route too.
    std::vector<Wanted> wanted;
    std::map<std::string, GeneralContent::Shape> from_general;
    std::set<std::string> seen, missing_types;
    // A type: the route's own, else the library's (placed from ZDS_General
    // when it has it); its signal config where ZDS looks for one.
    const auto want = [&](const std::string& type_name) -> bool {
        const auto name = lower(type_name);
        const formats::ZdsObjectType* found = types.find(type_name);
        fs::path base = request.zds_folder;
        if (!found) {
            for (const auto& library : libraries) {
                if ((found = library.types.find(type_name))) {
                    base = library.base;
                    break;
                }
            }
        }
        if (!found) return false;
        if (!request.game_folder.empty() || base == request.zds_folder) {
            std::string model = found->model;
            while (!model.empty() && (model.front() == '\\' || model.front() == '/')) model.erase(0, 1);
            std::replace(model.begin(), model.end(), '\\', '/');
            std::error_code error;
            const auto beside = base / fs::path(std::u8string(model.begin(), model.end())).parent_path() / fs::path(std::u8string(name.begin(), name.end()) + u8".ini");
            const auto common = request.game_folder / "data" / "global" / "signals" / fs::path(std::u8string(name.begin(), name.end()) + u8".ini");
            if (fs::exists(beside, error)) result.type_configs[name] = beside;
            else if (!request.game_folder.empty() && fs::exists(common, error)) result.type_configs[name] = common;
        }
        if (found != types.find(type_name) && general) {
            // ZDS_General lists a type by its full name (a map's cut to 20
            // characters finds it so).
            if (const auto it = general->types.find(lower(found->name)); it != general->types.end()) {
                from_general[name] = it->second;
                return true;
            }
        }
        wanted.push_back({name, found, base});
        return true;
    };
    for (const auto& object : map.objects) {
        const auto name = lower(object.name);
        if (!seen.insert(name).second) continue;
        if (!want(object.name)) missing_types.insert(name);
    }
    for (const auto& extra : request.extra_types) {
        if (!seen.insert(lower(extra)).second) continue;
        want(extra);
    }
    result.unknown_types = 0;
    for (const auto& object : map.objects)
        if (missing_types.contains(lower(object.name))) ++result.unknown_types;
    if (!missing_types.empty())
        result.notes.push_back(std::to_string(missing_types.size()) + " object types of the map neither in objects.ref nor in ZDS's library (" +
                               std::to_string(result.unknown_types) + " objects left out)");

    std::set<std::string> taken_shapes, taken_textures;
    if (general) {
        taken_shapes = general->shape_names;
        taken_textures = general->texture_names;
    }
    const auto converted =
        convert_types(wanted, request.route_folder, request.target, request.bc1_psnr, request.winter, taken_shapes, taken_textures, report, result);
    result.missing_models = converted.missing_models.size();
    if (!converted.missing_models.empty())
        result.notes.push_back(std::to_string(converted.missing_models.size()) + " object types whose model is not there (left out)");
    // The shapes of the types wanted, the extra ones among them.
    for (const auto& extra : request.extra_types) {
        const auto name = lower(extra);
        if (const auto it = converted.shape_of.find(name); it != converted.shape_of.end()) result.type_shapes[name] = it->second.name + ".s";
        else if (const auto it2 = from_general.find(name); it2 != from_general.end()) result.type_shapes[name] = it2->second.name + ".s";
    }

    // The placements: ZDS's axes to MSTS's, its angles as the track
    // database's heading and pitch.
    report("placing the objects", 0.99);
    std::size_t rolled = 0;
    for (const auto& object : map.objects) {
        const auto name = lower(object.name);
        const GeneralContent::Shape* shape = nullptr;
        bool shared = false;
        if (const auto it = converted.shape_of.find(name); it != converted.shape_of.end()) {
            shape = &it->second;
        } else if (const auto it2 = from_general.find(name); it2 != from_general.end()) {
            shape = &it2->second;
            shared = true;
        }
        if (!shape) continue;
        result.lamps += shape->lamps;
        if (shared) ++result.general_objects;
        if (object.angle_y != 0.0) ++rolled;
        result.placements.push_back({.shape = shape->name + ".s",
                                     .position = {object.position.x, object.position.z, object.position.y},
                                     .heading = object.angle_z * degrees,
                                     .pitch = object.angle_x * degrees,
                                     .source = name,
                                     .caption = object.caption});
    }
    result.objects = result.placements.size();
    if (rolled > 0) result.notes.push_back(std::to_string(rolled) + " objects with a roll (AngleY), placed without it");
    if (result.missing_textures > 0) result.notes.push_back(std::to_string(result.missing_textures) + " images named in objects.ref are not there");
    report("done", 1.0);
    return result;
}

SceneryResult convert_general_content(const GeneralRequest& request) {
    SceneryResult result;
    const Report report = [&](const std::string& stage, const double fraction) {
        if (request.progress) request.progress(stage, fraction);
    };
    report("reading the game's library", 0.0);
    const auto libraries = game_libraries(request.game_folder);
    if (libraries.empty()) {
        result.error = "no data/global/objects.ref in " + utf8(request.game_folder);
        return result;
    }
    // Every type once, as ZDS finds a name: data/global's before data/traffic's.
    std::vector<Wanted> wanted;
    std::set<std::string> seen;
    for (const auto& library : libraries) {
        for (const auto& [name, at] : library.types.index) {
            if (!seen.insert(name).second) continue;
            wanted.push_back({name, &library.types.types[at], library.base});
        }
    }
    std::sort(wanted.begin(), wanted.end(), [](const Wanted& a, const Wanted& b) { return a.name < b.name; });

    // One made before is replaced; a folder of that name it did not make is
    // left alone.
    const auto folder = request.routes_folder / general_route_id;
    std::error_code ec;
    if (fs::exists(folder, ec)) {
        if (!fs::is_regular_file(folder / general_list, ec)) {
            result.error = utf8(folder) + " is there and was not made by the converter";
            return result;
        }
        fs::remove_all(folder, ec);
        if (ec) {
            result.error = "cannot replace " + utf8(folder) + ": " + ec.message();
            return result;
        }
    }
    fs::create_directories(folder / "SHAPES", ec);
    fs::create_directories(folder / "TEXTURES", ec);

    std::set<std::string> taken_shapes, taken_textures;
    const auto converted = convert_types(wanted, folder, request.target, request.bc1_psnr, request.winter, taken_shapes, taken_textures, report, result);
    result.missing_models = converted.missing_models.size();
    if (!converted.missing_models.empty())
        result.notes.push_back(std::to_string(converted.missing_models.size()) + " library types whose model is not there (left out)");
    result.objects = converted.shape_of.size();
    for (const auto& [_, shape] : converted.shape_of) result.lamps += shape.lamps;

    // Its list: what each type became (a route made later places these).
    std::ofstream list(folder / general_list, std::ios::binary);
    list << "zds-general 1\nsteam-build " << request.steam_build << "\ntextures " << (request.target == TextureTarget::rts ? "rts" : "openrts")
         << "\nwinter " << (request.winter ? 1 : 0) << "\n";
    for (const auto& [name, shape] : converted.shape_of) list << "type\t" << name << '\t' << shape.name << '\t' << shape.lamps << '\n';
    if (!list) result.error = "cannot write " + utf8(folder / general_list);
    report("done", 1.0);
    return result;
}

} // namespace openrts::zds

// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/formats/route_world.hpp>
#include <openrts/core/core.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iterator>

#include "cp1251.hpp"
#include "text_tokenizer.hpp"
#include "world_binary.hpp"

namespace openrts::formats {
namespace {

using detail::equals_ignore_case;
using detail::parse_double;
using detail::parse_integer;
using detail::read_text;
using detail::Tokenizer;

// Reads `RouteStart ( tile_x tile_z x z )` after its opening bracket.
[[nodiscard]] std::optional<RoutePosition> read_route_start(Tokenizer& tokens) {
    const auto tile_x = tokens.next();
    const auto tile_z = tokens.next();
    const auto x = tokens.next();
    const auto z = tokens.next();
    if (!tile_x || !tile_z || !x || !z) return std::nullopt;

    const auto parsed_tile_x = parse_integer<std::int32_t>(*tile_x);
    const auto parsed_tile_z = parse_integer<std::int32_t>(*tile_z);
    const auto parsed_x = parse_double(*x);
    const auto parsed_z = parse_double(*z);
    if (!parsed_tile_x || !parsed_tile_z || !parsed_x || !parsed_z) return std::nullopt;

    return RoutePosition{
        .tile_x = *parsed_tile_x,
        .tile_z = *parsed_tile_z,
        .x = *parsed_x,
        .y = 0.0,
        .z = *parsed_z,
    };
}

// `ORTSGeoAnchor ( tile_x tile_z x z latitude longitude )` after its opening
// bracket, to its closing one: nullopt when a number is missing, wrong or
// out of range.
[[nodiscard]] std::optional<GeoAnchor> read_geo_anchor(Tokenizer& tokens) {
    std::vector<std::string> words;
    while (const auto word = tokens.next()) {
        if (*word == ")") break;
        if (*word == "(") tokens.skip_block();
        else words.push_back(*word);
    }
    if (words.size() < 6) return std::nullopt;
    const auto tile_x = parse_integer<std::int32_t>(words[0]), tile_z = parse_integer<std::int32_t>(words[1]);
    const auto x = parse_double(words[2]), z = parse_double(words[3]), latitude = parse_double(words[4]), longitude = parse_double(words[5]);
    if (!tile_x || !tile_z || !x || !z || !latitude || !longitude) return std::nullopt;
    const GeoAnchor anchor{.tile_x = *tile_x, .tile_z = *tile_z, .x = *x, .z = *z, .latitude = *latitude, .longitude = *longitude};
    return anchor.valid() ? std::optional(anchor) : std::nullopt;
}

// Reads `Environment ( SpringClear ( file.env ) ... )` after its opening bracket.
void read_environments(Tokenizer& tokens, std::vector<RouteEnvironment>& environments) {
    while (const auto token = tokens.next()) {
        if (*token == ")") return;
        if (*token == "(") {
            tokens.skip_block();
            continue;
        }
        if (!tokens.open_block()) return;
        if (const auto file = tokens.next(); file && *file != ")") {
            environments.push_back({.condition = *token, .file = *file});
        }
        tokens.skip_block();
    }
}

// Reads one field of a `Static` block; the field's opening bracket is consumed.
void read_static_field(Tokenizer& tokens,
                       const std::string& field,
                       WorldObjectPlacement& object,
                       bool& has_shape,
                       bool& has_position) {
    if (equals_ignore_case(field, "UiD")) {
        if (const auto value = tokens.next()) {
            if (const auto uid = parse_integer<std::uint32_t>(*value)) object.uid = *uid;
        }
    } else if (equals_ignore_case(field, "FileName")) {
        if (const auto value = tokens.next()) {
            // (A world file of bytes, not UTF-16: the code page of RTS content.)
            object.shape_file = core::utf8_path(detail::valid_utf8(*value) ? *value : detail::cp1251_to_utf8(*value));
            has_shape = true;
        }
    } else if (equals_ignore_case(field, "Position")) {
        const auto x = tokens.next();
        const auto y = tokens.next();
        const auto z = tokens.next();
        if (!x || !y || !z) return;
        const auto px = parse_double(*x);
        const auto py = parse_double(*y);
        const auto pz = parse_double(*z);
        if (!px || !py || !pz) return;
        object.position.x = *px;
        object.position.y = *py;
        object.position.z = *pz;
        has_position = true;
    } else if (equals_ignore_case(field, "CollideFlags")) {
        if (const auto value = tokens.next()) {
            if (const auto flags = parse_integer<std::uint32_t>(*value)) object.collide_flags = *flags;
        }
    } else if (equals_ignore_case(field, "StaticFlags")) {
        if (const auto value = tokens.next()) object.static_flags = static_cast<std::uint32_t>(std::strtoul(value->c_str(), nullptr, 16));
    } else if (equals_ignore_case(field, "QDirection")) {
        // Every kind's, before the kinds' own fields below: their branches
        // take every field of their kind, and a level crossing, a forest or a
        // car spawner lost its turn (Pavlovsk's rm_vorota2.s gates, 20
        // degrees, stood square to the tile).
        for (auto& component : object.rotation) {
            if (const auto value = tokens.next()) {
                if (const auto parsed = parse_double(*value)) component = static_cast<float>(*parsed);
            }
        }
    } else if (object.kind == WorldObjectKind::transfer && (equals_ignore_case(field, "Width") || equals_ignore_case(field, "Height"))) {
        if (const auto value = tokens.next()) {
            if (const auto parsed = parse_double(*value)) {
                (equals_ignore_case(field, "Width") ? object.transfer_width : object.transfer_height) = static_cast<float>(*parsed);
            }
        }
    } else if (object.kind == WorldObjectKind::pickup
               && (equals_ignore_case(field, "PickupType") || equals_ignore_case(field, "SpeedRange") || equals_ignore_case(field, "PickupCapacity"))) {
        std::array<float, 2> pair{};
        for (auto& value : pair) {
            if (const auto token = tokens.next()) value = static_cast<float>(parse_double(*token).value_or(0.0));
        }
        if (equals_ignore_case(field, "PickupType")) {
            object.pickup_type = static_cast<std::uint16_t>((std::max)(0.0f, pair[0]));
            object.pickup_type_value = pair[1];
        } else {
            (equals_ignore_case(field, "SpeedRange") ? object.pickup_speed_range : object.pickup_capacity) = pair;
        }
    } else if (equals_ignore_case(field, "TrItemId")) {
        // ( database item ): 0 the track database, else the road one.
        const auto database = tokens.next();
        const auto item = tokens.next();
        if (database && item) {
            const auto db = parse_integer<std::uint32_t>(*database);
            const auto id = parse_integer<std::uint32_t>(*item);
            if (db && id) (*db == 0 && object.kind != WorldObjectKind::car_spawner ? object.rail_items : object.road_items).push_back(*id);
        }
    } else if (object.kind == WorldObjectKind::speed_post && equals_ignore_case(field, "Speed_Digit_Tex")) {
        if (const auto value = tokens.next()) object.speed_digit_texture = *value;
    } else if (object.kind == WorldObjectKind::speed_post && equals_ignore_case(field, "Speed_Sign_Shape")) {
        const auto count = tokens.next();
        const auto n = count ? parse_integer<std::uint32_t>(*count) : std::nullopt;
        for (std::uint32_t i = 0; n && i < *n && i < 16; ++i) {
            std::array<float, 4> sign{};
            bool whole = true;
            for (auto& v : sign) {
                const auto token = tokens.next();
                const auto parsed = token ? parse_double(*token) : std::nullopt;
                if (!parsed) {
                    whole = false;
                    break;
                }
                v = static_cast<float>(*parsed);
            }
            if (!whole) break;
            object.speed_signs.push_back(sign);
        }
    } else if (object.kind == WorldObjectKind::speed_post && equals_ignore_case(field, "Speed_Text_Size")) {
        for (auto& v : object.speed_text_size) {
            if (const auto token = tokens.next()) {
                if (const auto parsed = parse_double(*token)) v = static_cast<float>(*parsed);
            }
        }
    } else if (object.kind == WorldObjectKind::forest) {
        const auto pair = [&](std::array<float, 2>& out) {
            for (auto& value : out) {
                if (const auto token = tokens.next()) {
                    if (const auto parsed = parse_double(*token)) value = static_cast<float>(*parsed);
                }
            }
        };
        if (equals_ignore_case(field, "TreeTexture")) {
            if (const auto value = tokens.next()) object.tree_texture = *value;
        } else if (equals_ignore_case(field, "Area")) {
            pair(object.forest_area);
        } else if (equals_ignore_case(field, "ScaleRange")) {
            pair(object.scale_range);
        } else if (equals_ignore_case(field, "Population")) {
            if (const auto value = tokens.next()) object.population = static_cast<std::uint32_t>(std::strtoul(value->c_str(), nullptr, 10));
        } else if (equals_ignore_case(field, "TreeSize")) {
            pair(object.tree_size);
        }
    } else if (object.kind == WorldObjectKind::level_crossing) {
        const auto floats = [&](float* out, const std::size_t n) {
            for (std::size_t i = 0; i < n; ++i) {
                if (const auto token = tokens.next()) {
                    if (const auto parsed = parse_double(*token)) out[i] = static_cast<float>(*parsed);
                }
            }
        };
        if (equals_ignore_case(field, "LevelCrParameters")) {
            floats(object.crossing_parameters.data(), 2);
        } else if (equals_ignore_case(field, "CrashProbability")) {
            floats(&object.crash_probability, 1);
        } else if (equals_ignore_case(field, "LevelCrData")) {
            if (const auto value = tokens.next()) object.crossing_flags = static_cast<std::uint32_t>(std::strtoul(value->c_str(), nullptr, 16));
            if (const auto value = tokens.next()) object.crossing_tracks = static_cast<std::uint32_t>(std::strtoul(value->c_str(), nullptr, 10));
        } else if (equals_ignore_case(field, "LevelCrTiming")) {
            floats(object.crossing_timing.data(), 3);
        }
    } else if (object.kind == WorldObjectKind::car_spawner) {
        if (equals_ignore_case(field, "CarFrequency") || equals_ignore_case(field, "CarAvSpeed")) {
            if (const auto value = tokens.next()) {
                if (const auto parsed = parse_double(*value)) {
                    (equals_ignore_case(field, "CarFrequency") ? object.car_frequency : object.car_average_speed) = static_cast<float>(*parsed);
                }
            }
        }
    } else if (equals_ignore_case(field, "SignalSubObj")) {
        if (const auto value = tokens.next()) object.signal_sub_objects = static_cast<std::uint32_t>(std::strtoul(value->c_str(), nullptr, 16));
    }
}

struct ObjectKeyword {
    const char* name;
    WorldObjectKind kind;
};

constexpr ObjectKeyword object_keywords[] = {
    {"Static", WorldObjectKind::static_object},
    {"TrackObj", WorldObjectKind::track},
    {"Gantry", WorldObjectKind::gantry},
    {"CollideObject", WorldObjectKind::collide_object},
    {"Signal", WorldObjectKind::signal},
    {"Speedpost", WorldObjectKind::speed_post},
    {"Transfer", WorldObjectKind::transfer},
    {"Forest", WorldObjectKind::forest},
    {"LevelCr", WorldObjectKind::level_crossing},
    {"Pickup", WorldObjectKind::pickup},
    {"CarSpawner", WorldObjectKind::car_spawner},
    {"Dyntrack", WorldObjectKind::dynamic_track},
};

[[nodiscard]] std::optional<WorldObjectKind> object_kind(const std::string& keyword) {
    for (const auto& entry : object_keywords) {
        if (equals_ignore_case(keyword, entry.name)) return entry.kind;
    }
    return std::nullopt;
}

// Reads an object block after its opening bracket. Returns an object only when
// both its shape file and its position are present.
// The fields read_object takes in (the rest is kept as text).
bool known_field(const std::string_view field) {
    for (const auto* known : {"UiD", "FileName", "Position", "QDirection", "StaticFlags", "CollideFlags", "SignalSubObj", "SignalUnits",
                              "Width", "Height", "TreeTexture", "Area", "ScaleRange", "Population", "TreeSize", "LevelCrParameters",
                              "CrashProbability", "LevelCrData", "LevelCrTiming", "TrItemId", "CarFrequency", "CarAvSpeed",
                              "Speed_Digit_Tex", "Speed_Sign_Shape", "Speed_Text_Size", "PickupType", "SpeedRange", "PickupCapacity",
                              "TrackSections", "Elevation"})
        if (equals_ignore_case(field, known)) return true;
    return false;
}

// The text from `from` (spaces before it left out) to where the tokens are.
std::string raw_text(const Tokenizer& tokens, std::size_t from) {
    const auto text = tokens.text();
    const auto to = tokens.position();
    while (from < to && (text[from] == ' ' || text[from] == '\t' || text[from] == '\r' || text[from] == '\n')) ++from;
    return std::string(text.substr(from, to - from));
}

// From an opening bracket at `at`, past its closing one (strings skipped).
std::size_t past_block(const std::string_view text, std::size_t at) {
    int depth = 0;
    for (; at < text.size(); ++at) {
        const char c = text[at];
        if (c == '"') {
            for (++at; at < text.size() && text[at] != '"'; ++at) {}
        } else if (c == '(') {
            ++depth;
        } else if (c == ')' && --depth == 0) {
            return at + 1;
        }
    }
    return text.size();
}

[[nodiscard]] std::optional<WorldObjectPlacement> read_object(Tokenizer& tokens,
                                                              const WorldTile& tile,
                                                              const WorldObjectKind kind) {
    WorldObjectPlacement object{.kind = kind};
    object.position.tile_x = tile.tile_x;
    object.position.tile_z = tile.tile_z;
    bool has_shape = false;
    bool has_position = false;

    for (int depth = 1; depth > 0;) {
        const auto before = tokens.position();
        const auto field = tokens.next();
        if (!field) break;
        if (*field == "(") {
            ++depth;
            continue;
        }
        if (*field == ")") {
            --depth;
            continue;
        }
        if (depth != 1 || !tokens.open_block()) continue;

        if (kind == WorldObjectKind::dynamic_track && equals_ignore_case(*field, "TrackSections")) {
            // TrackSections ( TrackSection ( SectionCurve ( c ) uid a b ) ... )
            int inner = 1;
            std::string previous;
            DynamicTrackSection section;
            bool in_section = false;
            std::vector<std::string> values;
            while (inner > 0) {
                const auto token = tokens.next();
                if (!token) break;
                if (*token == "(") {
                    ++inner;
                    if (equals_ignore_case(previous, "TrackSection")) {
                        in_section = true;
                        section = {};
                        values.clear();
                    }
                    previous.clear();
                    continue;
                }
                if (*token == ")") {
                    --inner;
                    if (in_section && inner == 1) {
                        // values: the SectionCurve's flag, then uid a b
                        if (values.size() >= 4) {
                            section.curved = values[0] != "0";
                            section.section = parse_integer<std::uint32_t>(values[1]).value_or(0xFFFFFFFFu);
                            section.a = static_cast<float>(std::atof(values[2].c_str()));
                            section.b = static_cast<float>(std::atof(values[3].c_str()));
                            if (section.used() && section.length() > 0.0f) object.dynamic_track.push_back(section);
                        }
                        in_section = false;
                    }
                    continue;
                }
                if (in_section && !equals_ignore_case(*token, "SectionCurve")) values.push_back(*token);
                previous = *token;
            }
            continue;
        }
        if (kind == WorldObjectKind::dynamic_track && equals_ignore_case(*field, "Elevation")) {
            if (const auto v = tokens.next()) object.elevation = static_cast<float>(std::atof(v->c_str()));
            tokens.skip_block();
            continue;
        }
        if (kind == WorldObjectKind::signal && equals_ignore_case(*field, "SignalUnits")) {
            // SignalUnits ( n  SignalUnit ( sub  TrItemId ( db item ) ) ... )
            std::vector<std::string> path; // names of the blocks open inside SignalUnits
            std::string previous;
            WorldSignalUnit unit;
            bool expect_sub_object = false;
            std::vector<std::string> item_values;
            while (const auto token = tokens.next()) {
                if (*token == "(") {
                    path.push_back(previous);
                    expect_sub_object = equals_ignore_case(previous, "SignalUnit");
                    if (expect_sub_object) unit = {};
                    if (equals_ignore_case(previous, "TrItemId")) item_values.clear();
                    previous.clear();
                    continue;
                }
                if (*token == ")") {
                    if (path.empty()) break; // the end of SignalUnits
                    if (equals_ignore_case(path.back(), "TrItemId") && !item_values.empty()) {
                        if (const auto item = parse_integer<std::uint32_t>(item_values.back())) unit.track_item = *item;
                    } else if (equals_ignore_case(path.back(), "SignalUnit")) {
                        object.signal_units.push_back(unit);
                    }
                    path.pop_back();
                    continue;
                }
                if (expect_sub_object) {
                    if (const auto index = parse_integer<std::uint32_t>(*token)) unit.sub_object = *index;
                    expect_sub_object = false;
                } else if (!path.empty() && equals_ignore_case(path.back(), "TrItemId")) {
                    item_values.push_back(*token);
                }
                previous = *token;
            }
            continue;
        }
        read_static_field(tokens, *field, object, has_shape, has_position);
        tokens.skip_block();
        if (!known_field(*field)) object.other_fields.push_back(raw_text(tokens, before));
    }

    if (!has_position) return std::nullopt;
    if (kind == WorldObjectKind::forest || kind == WorldObjectKind::transfer) {
        // rts1.exe 0x41B6D0 keeps only a forest's and a transfer's turn
        // round the vertical: QDirection's x and z are set to 0. TSRE wrote
        // Lviv's forest 253 of w-005211+014832 as ( -0.999672 0 0 1 ), not
        // even a unit quaternion: drawn whole, its trees stood sheared up
        // into the sky (testers 2026-11-15); RTS draws it level. Made a unit
        // again so that the turn is not a scale too.
        auto& q = object.rotation;
        q[0] = q[2] = 0.0f;
        const float length = std::sqrt(q[1] * q[1] + q[3] * q[3]);
        if (length > 1e-6f) {
            q[1] /= length;
            q[3] /= length;
        } else {
            q[1] = 0.0f;
            q[3] = 1.0f;
        }
    }
    if (kind == WorldObjectKind::forest) {
        object.forest_complete = !object.tree_texture.empty() && object.population > 0 && object.tree_size[0] != 0.0f
            && object.tree_size[1] != 0.0f && (object.scale_range[0] != 0.0f || object.scale_range[1] != 0.0f);
        object.population = (std::min)(object.population, 10000u);
        return object;
    }
    if (kind == WorldObjectKind::car_spawner) return object;
    if (kind == WorldObjectKind::dynamic_track) return object.dynamic_track.empty() ? std::nullopt : std::optional(object);
    if (!has_shape) return std::nullopt;
    return object;
}

} // namespace

const char* to_string(const WorldObjectKind kind) noexcept {
    for (const auto& entry : object_keywords) {
        if (entry.kind == kind) return entry.name;
    }
    return "Unknown";
}

std::optional<std::pair<std::int32_t, std::int32_t>> parse_world_tile_name(const std::string_view name) {
    // w+XXXXXX+ZZZZZZ.w: the leading 'w' and two signed seven-character fields.
    const auto stem = core::path_text(std::filesystem::path(name).stem());
    if (stem.size() != 15 || (stem[0] != 'w' && stem[0] != 'W')) return std::nullopt;
    if (stem[8] != '+' && stem[8] != '-') return std::nullopt;

    const auto parse_field = [](std::string_view field) {
        if (!field.empty() && field.front() == '+') field.remove_prefix(1);
        return parse_integer<std::int32_t>(field);
    };
    const auto x = parse_field(std::string_view(stem).substr(1, 7));
    const auto z = parse_field(std::string_view(stem).substr(8, 7));
    if (!x || !z) return std::nullopt;
    return std::pair{*x, *z};
}

std::optional<std::pair<std::int32_t, std::int32_t>> parse_world_file_name(const std::string_view filename) {
    if (core::fold_case(core::path_text(std::filesystem::path(filename).extension())) != ".w") return std::nullopt;
    return parse_world_tile_name(filename);
}

RouteDefinition parse_route_definition(const std::string_view trk_bytes) {
    RouteDefinition result;
    std::string error;
    const auto text = detail::decode_text(trk_bytes, error);
    if (!text) {
        result.error = error;
        return result;
    }

    Tokenizer tokens(*text);
    while (const auto key = tokens.next()) {
        if (equals_ignore_case(*key, "RouteID") && tokens.open_block()) {
            if (const auto id = tokens.next()) result.route_id = *id;
            tokens.skip_block();
        } else if (equals_ignore_case(*key, "Name") && tokens.open_block()) {
            // A quoted string, or words; MSTS's `"a" + "b"` joined.
            std::string name;
            while (const auto word = tokens.next()) {
                if (*word == ")") break;
                if (*word == "(") {
                    tokens.skip_block();
                    continue;
                }
                if (*word == "+") continue;
                name += name.empty() || name.back() == ' ' ? *word : " " + *word;
            }
            result.name = name;
        } else if (equals_ignore_case(*key, "RouteStart") && tokens.open_block()) {
            if (const auto start = read_route_start(tokens)) result.start = start;
            tokens.skip_block();
        } else if (equals_ignore_case(*key, "Environment") && tokens.open_block()) {
            read_environments(tokens, result.environments);
        } else if ((equals_ignore_case(*key, "SpeedLimit") || equals_ignore_case(*key, "TempRestrictedSpeed"))
                   && tokens.open_block()) {
            const bool limit = equals_ignore_case(*key, "SpeedLimit");
            if (const auto value = tokens.next()) {
                if (const auto parsed = parse_double(*value)) {
                    (limit ? result.speed_limit : result.temp_restricted_speed) = static_cast<float>(*parsed);
                }
            }
            tokens.skip_block();
        } else if (equals_ignore_case(*key, "TimetableTollerance") && tokens.open_block()) {
            if (const auto value = tokens.next()) {
                if (const auto parsed = parse_double(*value)) result.timetable_tolerance = (std::max)(static_cast<float>(*parsed), 0.0f);
            }
            tokens.skip_block();
        } else if (equals_ignore_case(*key, "Electrified") && tokens.open_block()) {
            if (const auto value = tokens.next()) result.electrified = std::strtoul(value->c_str(), nullptr, 16) != 0;
            tokens.skip_block();
        } else if (equals_ignore_case(*key, "ORTSAddMountRoutePath") && tokens.open_block()) {
            if (const auto name = tokens.next(); name && *name != ")") {
                if (*name != "(" && !name->empty()) result.mounted_routes.push_back(*name);
                tokens.skip_block();
            }
        } else if (equals_ignore_case(*key, "ORTSGeoAnchor") && tokens.open_block()) {
            result.geo_anchor = read_geo_anchor(tokens);
        }
    }

    if (result.route_id.empty()) result.error = "Route file contains no RouteID.";
    return result;
}

WorldTile parse_world_tile(const std::string_view bytes, const std::string_view filename) {
    WorldTile result;
    const auto coordinate = parse_world_tile_name(filename);
    if (!coordinate) {
        result.error = "Invalid world tile filename.";
        return result;
    }
    result.tile_x = coordinate->first;
    result.tile_z = coordinate->second;

    std::string error;
    // MSTS routes' binary (often packed) world files: as text first.
    const auto from_binary = detail::world_text_from_binary(bytes, error);
    if (!from_binary && !error.empty()) {
        result.error = error;
        return result;
    }
    const auto text = detail::decode_text(from_binary ? std::string_view(*from_binary) : bytes, error);
    if (!text) {
        result.error = error;
        return result;
    }

    Tokenizer tokens(*text);
    int depth = 0; // inside Tr_Worldfile: 1
    for (;;) {
        const auto before = tokens.position();
        const auto key = tokens.next();
        if (!key) break;
        if (*key == "(") {
            ++depth;
            continue;
        }
        if (*key == ")") {
            --depth;
            continue;
        }
        const auto kind = object_kind(*key);
        if (!kind) {
            // Another block of the file's: its text kept (read on as before).
            const auto view = tokens.text();
            auto open = tokens.position();
            while (open < view.size() && (view[open] == ' ' || view[open] == '\t' || view[open] == '\r' || view[open] == '\n')) ++open;
            if (depth == 1 && open < view.size() && view[open] == '(') {
                auto from = before;
                while (from < open && (view[from] == ' ' || view[from] == '\t' || view[from] == '\r' || view[from] == '\n')) ++from;
                result.other_blocks.emplace_back(view.substr(from, past_block(view, open) - from));
            }
            continue;
        }
        if (!tokens.open_block()) continue;
        if (auto object = read_object(tokens, result, *kind)) result.objects.push_back(std::move(*object));
    }
    return result;
}

RouteDefinition load_route_definition(const std::filesystem::path& root) {
    auto trk = root / root.filename();
    trk += ".trk";
    std::ifstream input(trk, std::ios::binary);
    if (!input) return {.root = root, .error = "Cannot open file: " + core::path_text(trk)};
    auto result = parse_route_definition(std::string(std::istreambuf_iterator<char>(input), {}));
    result.root = root;
    return result;
}

WorldTile load_world_tile(const std::filesystem::path& file) {
    std::ifstream input(file, std::ios::binary);
    if (!input) return {.error = "Cannot open file: " + core::path_text(file)};
    return parse_world_tile(std::string(std::istreambuf_iterator<char>(input), {}), core::path_text(file.filename()));
}

RouteDefinition load_route_definition(const core::Vfs& vfs, const core::VirtualPath& route) {
    auto trk = route.resolve(std::string_view(std::string(route.filename()) + ".trk"));
    if (!trk || !vfs.exists(*trk)) {
        trk.reset();
        for (const auto& entry : vfs.list(route)) {
            if (!entry.directory && core::fold_case(entry.path.extension()) == ".trk") {
                trk = entry.path;
                break;
            }
        }
    }
    if (!trk) return {.root = route.to_filesystem(), .error = "No .trk file in " + route.str()};
    std::string error;
    const auto bytes = vfs.read(*trk, &error);
    if (!bytes) return {.root = route.to_filesystem(), .error = error};
    auto result = parse_route_definition(*bytes);
    result.root = route.to_filesystem();
    return result;
}

std::vector<RouteMount> mount_route_paths(core::Vfs& vfs, const core::VirtualPath& route) {
    std::vector<RouteMount> out;
    const auto definition = load_route_definition(vfs, route);
    if (!definition.ok()) return out;
    for (const auto& name : definition.mounted_routes) {
        RouteMount mount{.name = name};
        const auto source = core::VirtualPath::parse("ROUTES/" + name);
        if (!source || source->key() == route.key()) {
            mount.error = "not a folder of ROUTES";
        } else if (!vfs.is_directory(*source)) {
            mount.error = "ROUTES/" + name + " is not there";
        } else {
            mount.id = vfs.mount_path(*source, route);
        }
        out.push_back(std::move(mount));
    }
    if (std::any_of(out.begin(), out.end(), [](const RouteMount& m) { return m.id != 0; })) vfs.build_index();
    return out;
}

WorldTile load_world_tile(const core::Vfs& vfs, const core::VirtualPath& file) {
    std::string error;
    const auto bytes = vfs.read(file, &error);
    if (!bytes) return {.error = error};
    return parse_world_tile(*bytes, file.filename());
}

} // namespace openrts::formats

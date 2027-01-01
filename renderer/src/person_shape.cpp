// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "person_shape.hpp"

#include <openrts/renderer/person_shape.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>

#include <openrts/anim/pose.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/formats/png_file.hpp>

namespace openrts::renderer {

namespace {

constexpr std::uint32_t file_version = 2;
constexpr float place_unit = 1.0f / 8192.0f;
// A figure's own sizes are thousands of corners and one picture of 512; a
// broken file may say anything.
constexpr std::uint32_t most_corners = 60000, most_triangles = 100000, most_side = 2048, most_frames = 64, most_sets = 64, most_levels = 8,
                        most_clips = 256, most_keys = 20000, most_events = 1000;

class Bytes {
public:
    explicit Bytes(const std::string_view bytes) : bytes_(bytes) {}
    template <class T> [[nodiscard]] T take() {
        T value{};
        if (const auto part = take(sizeof(T)); part.size() == sizeof(T)) std::memcpy(&value, part.data(), sizeof(T));
        return value;
    }
    [[nodiscard]] std::string_view take(const std::size_t count) {
        if (!good_ || bytes_.size() - at_ < count) {
            good_ = false;
            return {};
        }
        const auto part = bytes_.substr(at_, count);
        at_ += count;
        return part;
    }
    // A name: its length in a byte, its letters.
    [[nodiscard]] std::string name() { return std::string(take(take<std::uint8_t>())); }
    [[nodiscard]] bool good() const noexcept { return good_; }

private:
    std::string_view bytes_;
    std::size_t at_ = 0;
    bool good_ = true;
};

template <class T> [[nodiscard]] T value_at(const std::string_view bytes, const std::size_t index) {
    T value{};
    std::memcpy(&value, bytes.data() + index * sizeof(T), sizeof(T));
    return value;
}

// The figures read lately: the sets of colours of one are loaded one after
// another, each a model of its own out of the one file.
struct Figures {
    struct Kept {
        std::string key;
        std::shared_ptr<const PersonFigure> figure;
        // By set and level.
        std::map<std::pair<std::uint32_t, std::size_t>, std::shared_ptr<const formats::AceRgbaImage>> pictures;
    };
    std::mutex mutex;
    std::vector<Kept> kept; // the latest last
};
constexpr std::size_t figures_kept = 2;

Figures& figures() {
    static Figures held;
    return held;
}

[[nodiscard]] std::string key_of(const core::Vfs& vfs, const core::VirtualPath& file) {
    return std::to_string(vfs.generation()) + "|" + file.key();
}

[[nodiscard]] std::optional<core::VirtualPath> figure_file(const std::string_view name) {
    return core::VirtualPath::parse(std::string(people_folder) + "/" + std::string(name) + ".figure");
}

// The bones as the figure was made on them: at rest it stands so.
[[nodiscard]] bool read_bones(Bytes& in, anim::Rig& rig) {
    const auto count = in.take<std::uint32_t>();
    if (!in.good() || count == 0 || count > anim::most_bones) return false;
    for (std::uint32_t k = 0; k < count; ++k) {
        anim::Joint joint{.name = in.name(), .parent = in.take<std::int32_t>()};
        for (int c = 0; c < 3; ++c) joint.rest.move[c] = in.take<float>();
        for (auto* q : {&joint.rest.turn.x, &joint.rest.turn.y, &joint.rest.turn.z, &joint.rest.turn.w}) *q = in.take<float>();
        const auto& t = joint.rest;
        const float turn = glm::dot(t.turn, t.turn);
        if (!in.good() || joint.parent < -1 || joint.parent >= static_cast<std::int32_t>(k) || !std::isfinite(t.move.x + t.move.y + t.move.z)
            || !(std::abs(turn - 1.0f) < 0.01f))
            return false;
        joint.rest.turn = glm::normalize(t.turn);
        rig.joints.push_back(std::move(joint));
    }
    anim::Pose rest;
    anim::rest_pose(rig, rest);
    std::vector<anim::Matrix34> places(count);
    anim::place_joints(rig, rest, places);
    for (std::uint32_t k = 0; k < count; ++k) rig.bones.push_back({.joint = static_cast<std::uint16_t>(k), .inverse_bind = anim::inverse(places[k])});
    return true;
}

// Its clips: keys evenly spaced, those that say nothing left out by make_clip.
[[nodiscard]] bool read_clips(Bytes& in, anim::Rig& rig) {
    const auto count = in.take<std::uint32_t>();
    if (!in.good() || count > most_clips) return false;
    const auto joints = rig.joints.size();
    for (std::uint32_t k = 0; k < count; ++k) {
        anim::RawClip raw{.name = in.name()};
        raw.duration = in.take<float>();
        raw.stride = in.take<float>();
        raw.loop = in.take<std::uint32_t>() != 0;
        const std::size_t keys = in.take<std::uint32_t>();
        const auto events = in.take<std::uint32_t>();
        if (!in.good() || !(raw.duration > 0.0f) || !(raw.duration < 3600.0f) || !std::isfinite(raw.stride) || keys < 2 || keys > most_keys || events > most_events)
            return false;
        for (std::uint32_t e = 0; e < events; ++e) {
            const auto time = in.take<float>();
            raw.events.push_back({.name = in.name(), .time = time});
        }
        const auto how = in.take(joints * 2);
        if (!in.good()) return false;
        raw.tracks.resize(joints);
        const auto times_of = [&](const char many) {
            std::vector<float> times;
            const auto n = many == 1 ? std::size_t{1} : keys;
            for (std::size_t i = 0; i < n; ++i) times.push_back(raw.duration * static_cast<float>(i) / static_cast<float>(keys - 1));
            return times;
        };
        for (std::size_t j = 0; j < joints; ++j) {
            auto& track = raw.tracks[j];
            track.joint = static_cast<std::uint16_t>(j);
            if (how[j * 2] == 0) continue;
            track.turn_times = times_of(how[j * 2]);
            const auto bytes = in.take(track.turn_times.size() * 8);
            if (!in.good()) return false;
            for (std::size_t i = 0; i < track.turn_times.size(); ++i) {
                const auto part = [&](const std::size_t c) { return static_cast<float>(value_at<std::int16_t>(bytes, i * 4 + c)) / 32767.0f; };
                const glm::quat turn(part(3), part(0), part(1), part(2));
                if (!(glm::dot(turn, turn) > 0.5f)) return false;
                track.turns.push_back(glm::normalize(turn));
            }
        }
        for (std::size_t j = 0; j < joints; ++j) {
            auto& track = raw.tracks[j];
            if (how[j * 2 + 1] == 0) continue;
            track.move_times = times_of(how[j * 2 + 1]);
            const auto bytes = in.take(track.move_times.size() * 6);
            if (!in.good()) return false;
            for (std::size_t i = 0; i < track.move_times.size(); ++i) {
                const auto part = [&](const std::size_t c) { return static_cast<float>(value_at<std::int16_t>(bytes, i * 3 + c)) * place_unit; };
                track.moves.emplace_back(part(0), part(1), part(2));
            }
        }
        rig.clips.push_back(std::make_shared<const anim::Clip>(anim::make_clip(std::move(raw), rig.joints)));
    }
    return in.good();
}

[[nodiscard]] float linear(const float srgb) { return srgb <= 0.04045f ? srgb / 12.92f : std::pow((srgb + 0.055f) / 1.055f, 2.4f); }
[[nodiscard]] float display(const float light) { return light <= 0.0031308f ? light * 12.92f : 1.055f * std::pow(light, 1.0f / 2.4f) - 0.055f; }

// A level's picture in a set's colours.
[[nodiscard]] std::shared_ptr<const formats::AceRgbaImage> coloured(const PersonFigure& figure, const PersonFigure::Level& level, const std::uint32_t set) {
    const auto read = formats::decode_png(level.picture);
    if (!read.ok() || read.image->width != level.side || read.image->height != level.side) return nullptr;
    std::array<std::array<float, 3>, PersonFigure::paints> paint{};
    for (std::size_t p = 0; p < PersonFigure::paints; ++p)
        for (std::size_t c = 0; c < 3; ++c) paint[p][c] = linear(static_cast<float>(figure.colours[(set * PersonFigure::paints + p) * 3 + c]) / 255.0f);
    static const auto encoded = [] {
        std::array<std::uint8_t, 4096> table{};
        for (std::size_t i = 0; i < table.size(); ++i)
            table[i] = static_cast<std::uint8_t>(std::lround(std::clamp(display((static_cast<float>(i) + 0.5f) / 4096.0f), 0.0f, 1.0f) * 255.0f));
        return table;
    }();
    auto image = std::make_shared<formats::AceRgbaImage>();
    image->width = image->height = level.side;
    const auto& from = read.image->pixels;
    image->pixels.resize(from.size());
    for (std::size_t i = 0; i + 3 < from.size(); i += 4) {
        const auto& first = paint[from[i] & 15u];
        const auto& second = paint[from[i] >> 4u];
        const float share = static_cast<float>(from[i + 1]) / 255.0f;
        const float tone = static_cast<float>(from[i + 2]) / 128.0f;
        for (std::size_t c = 0; c < 3; ++c) {
            const float light = (first[c] * (1.0f - share) + second[c] * share) * tone;
            image->pixels[i + c] = encoded[static_cast<std::size_t>(std::clamp(light * 4096.0f, 0.0f, 4095.0f))];
        }
        image->pixels[i + 3] = 255;
    }
    image->mips = formats::build_rgba_mipmaps(image->width, image->height, image->pixels);
    return image;
}

} // namespace

PersonFigure parse_person_figure(const std::string_view bytes) {
    PersonFigure figure;
    const auto broken = [](std::string why) {
        PersonFigure none;
        none.error = std::move(why);
        return none;
    };
    Bytes in(bytes);
    if (in.take(4) != "ORFG") return broken("not a figure");
    // Version 1 has no bones, its steps are meshes ready made: the first of
    // them is read, it stands still.
    const auto version = in.take<std::uint32_t>();
    if (version != file_version && version != 1) return broken("a figure of version " + std::to_string(version));
    figure.eye.x = in.take<float>();
    figure.eye.y = in.take<float>();
    figure.eye.z = in.take<float>();
    std::uint32_t frames = 1;
    if (version == 1) {
        (void)in.take<float>();
        frames = in.take<std::uint32_t>();
    } else {
        figure.graph = in.name();
    }
    figure.colour_sets = in.take<std::uint32_t>();
    if (!in.good() || frames == 0 || frames > most_frames || figure.colour_sets == 0 || figure.colour_sets > most_sets
        || !std::isfinite(figure.eye.x + figure.eye.y + figure.eye.z)) {
        return broken("a broken figure: its head");
    }
    const auto colours = in.take(figure.colour_sets * PersonFigure::paints * 3);
    for (const char c : colours) figure.colours.push_back(static_cast<std::uint8_t>(c));
    const auto rig = std::make_shared<anim::Rig>();
    if (version > 1 && !read_bones(in, *rig)) return broken("a broken figure: its bones");
    const auto levels = in.take<std::uint32_t>();
    if (!in.good() || levels == 0 || levels > most_levels) return broken("a broken figure: its levels");
    for (std::uint32_t k = 0; k < levels; ++k) {
        PersonFigure::Level level;
        level.side = in.take<std::uint32_t>();
        const std::size_t corners = in.take<std::uint32_t>();
        const std::size_t triangles = in.take<std::uint32_t>();
        if (!in.good() || level.side == 0 || level.side > most_side || corners == 0 || corners > most_corners || triangles == 0 || triangles > most_triangles)
            return broken("a broken figure: a level's sizes");
        const auto uv = in.take(corners * 4);
        const auto places = in.take(corners * frames * 6);
        const auto normals = in.take(corners * frames * 3);
        const auto bones = version > 1 ? in.take(corners * 4) : std::string_view{};
        const auto shares = version > 1 ? in.take(corners * 4) : std::string_view{};
        const auto indices = in.take(triangles * 6);
        const auto length = in.take<std::uint32_t>();
        level.picture = std::string(in.take(length));
        if (!in.good()) return broken("a figure cut short");
        level.uv.resize(corners * 2);
        for (std::size_t i = 0; i < level.uv.size(); ++i) level.uv[i] = static_cast<float>(value_at<std::uint16_t>(uv, i)) / 65535.0f;
        level.places.resize(corners * 3);
        for (std::size_t i = 0; i < level.places.size(); ++i) level.places[i] = static_cast<float>(value_at<std::int16_t>(places, i)) * place_unit;
        level.normals.resize(level.places.size());
        for (std::size_t i = 0; i < level.normals.size(); ++i) level.normals[i] = static_cast<float>(value_at<std::int8_t>(normals, i)) / 127.0f;
        if (version > 1) level.bones.resize(corners);
        for (std::size_t i = 0; i < level.bones.size(); ++i) {
            int sum = 0;
            for (std::size_t b = 0; b < 4; ++b) {
                level.bones[i].bones[b] = static_cast<std::uint8_t>(bones[i * 4 + b]);
                level.bones[i].shares[b] = static_cast<std::uint8_t>(shares[i * 4 + b]);
                sum += level.bones[i].shares[b];
                if (level.bones[i].bones[b] >= rig->bones.size()) return broken("a broken figure: a corner's bone");
            }
            if (sum != 255) return broken("a broken figure: a corner's bones");
        }
        level.indices.resize(triangles * 3);
        for (std::size_t i = 0; i < level.indices.size(); ++i) {
            level.indices[i] = value_at<std::uint16_t>(indices, i);
            if (level.indices[i] >= corners) return broken("a broken figure: a triangle's corner");
        }
        figure.levels.push_back(std::move(level));
    }
    if (version > 1) {
        if (!read_clips(in, *rig)) return broken("a broken figure: its clips");
        figure.rig = rig;
    }
    return figure;
}

std::shared_ptr<const PersonFigure> load_person_figure(const core::Vfs& vfs, const std::string_view name) {
    const auto file = figure_file(name);
    if (!file) return nullptr;
    const auto key = key_of(vfs, *file);
    auto& held = figures();
    {
        const std::lock_guard lock(held.mutex);
        for (const auto& kept : held.kept)
            if (kept.key == key) return kept.figure;
    }
    const auto bytes = vfs.read(*file);
    if (!bytes) return nullptr;
    auto figure = std::make_shared<PersonFigure>(parse_person_figure(*bytes));
    figure->name = std::string(name);
    const std::lock_guard lock(held.mutex);
    for (const auto& kept : held.kept)
        if (kept.key == key) return kept.figure;
    if (held.kept.size() >= figures_kept) held.kept.erase(held.kept.begin());
    held.kept.push_back({.key = key, .figure = figure, .pictures = {}});
    return figure;
}

core::VirtualPath person_path(const std::string_view name, const std::uint32_t colours) {
    const auto text = std::string(people_folder) + "/" + std::string(name) + "." + std::to_string(colours) + ".person";
    return core::VirtualPath::parse(text).value_or(core::VirtualPath{});
}

PersonModel build_person_model(const core::Vfs& vfs, const core::VirtualPath& path) {
    PersonModel built;
    // <name>.<colours>.person
    std::string name(path.with_extension("").filename());
    const auto dot = name.rfind('.');
    if (dot == std::string::npos) {
        built.error = "not a person's path";
        return built;
    }
    const auto wanted = static_cast<std::uint32_t>(std::strtoul(name.c_str() + dot + 1, nullptr, 10));
    name.resize(dot);
    const auto figure = load_person_figure(vfs, name);
    if (!figure || !figure->ok()) {
        built.error = figure ? figure->error : "no such figure";
        return built;
    }
    const auto set = wanted % figure->colour_sets;
    built.rig = figure->rig;

    const auto key = key_of(vfs, *figure_file(name));
    auto& held = figures();
    for (std::size_t k = 0; k < figure->levels.size(); ++k) {
        std::shared_ptr<const formats::AceRgbaImage> image;
        {
            const std::lock_guard lock(held.mutex);
            for (const auto& kept : held.kept)
                if (kept.key == key)
                    if (const auto it = kept.pictures.find({set, k}); it != kept.pictures.end()) image = it->second;
        }
        if (!image) {
            image = coloured(*figure, figure->levels[k], set);
            if (!image) {
                built.error = "a figure's picture does not read";
                return built;
            }
            const std::lock_guard lock(held.mutex);
            for (auto& kept : held.kept)
                if (kept.key == key) kept.pictures.emplace(std::pair{set, k}, image);
        }
        built.images.push_back(std::move(image));
    }

    auto& model = built.model;
    formats::ShapeMatrix identity;
    identity.values[0] = identity.values[4] = identity.values[8] = 1.0f;
    identity.name = "PERSON";
    model.matrices.push_back(identity);
    model.hierarchy.push_back(-1);
    model.filter_names.emplace_back("MipLinear");
    model.shader_names.emplace_back("TexDiff");
    model.vertex_states.push_back({.flags = 0, .matrix_index = 0, .light_material_index = -5});
    for (std::size_t k = 0; k < figure->levels.size(); ++k) {
        const auto& level = figure->levels[k];
        const auto first = static_cast<std::uint32_t>(model.vertices.size());
        const auto start = static_cast<std::uint32_t>(model.indices.size());
        const std::size_t corners = level.uv.size() / 2;
        for (std::size_t i = 0; i < corners; ++i) {
            const std::size_t at = i * 3;
            formats::ShapeMeshVertex vertex;
            for (std::size_t c = 0; c < 3; ++c) {
                vertex.position[c] = level.places[at + c];
                vertex.normal[c] = level.normals[at + c];
            }
            vertex.uv[0] = level.uv[i * 2];
            vertex.uv[1] = level.uv[i * 2 + 1];
            vertex.colour1 = 0xFFFFFFFFu;
            vertex.colour2 = 0xFF000000u;
            model.vertices.push_back(vertex);
            if (built.rig) built.influences.push_back(level.bones[i]);
        }
        for (const auto index : level.indices) model.indices.push_back(first + index);
        const auto state = static_cast<std::uint32_t>(k);
        model.images.emplace_back("person-" + name + "." + std::to_string(set) + "." + std::to_string(k));
        model.textures.push_back({.image_index = state, .filter_mode_index = 0, .mipmap_lod_bias = 0.0f});
        model.primitive_states.push_back({.flags = 0,
                                          .texture_index = state,
                                          .texture_count = 1,
                                          .shader_index = 0,
                                          .vertex_state_index = 0,
                                          .alpha_test_mode = 0,
                                          .z_buffer_mode = 1});
        model.draws.push_back({.first_index = start,
                               .index_count = static_cast<std::uint32_t>(model.indices.size()) - start,
                               .primitive_state_index = state,
                               .matrix_index = 0,
                               .level = static_cast<std::uint8_t>(k)});
        constexpr std::size_t known = std::size(person_level_distances);
        model.level_distances.push_back(person_level_distances[(std::min)(k, known - 1)]);
    }
    return built;
}

PlatformPeople load_platform_people(const core::Vfs& vfs) {
    PlatformPeople all;
    const auto file = core::VirtualPath::parse(std::string(people_folder) + "/people.json5");
    const auto text = file ? vfs.read(*file) : std::nullopt;
    if (!text) return all;
    const auto read = core::json5::parse(*text);
    if (!read.ok()) {
        all.error = read.error;
        return all;
    }
    const auto* rows = read.value->find("platform");
    if (!rows || !rows->is_array()) {
        all.error = "no list of the platforms' people";
        return all;
    }
    for (const auto& row : rows->items) {
        const auto* figure = row.find("figure");
        const auto* seasons = row.find("seasons");
        const auto* colours = row.find("colours");
        if (!figure || !figure->is_string() || !seasons || !seasons->is_array()) continue;
        PlatformPerson person{.figure = figure->string};
        if (colours && colours->is_number()) person.colours = static_cast<std::uint32_t>(std::clamp(colours->number, 1.0, static_cast<double>(most_sets)));
        for (const auto& season : seasons->items) {
            if (season.string == "winter") person.winter = true;
            if (season.string == "spring") person.spring = true;
            if (season.string == "summer") person.summer = true;
            if (season.string == "autumn") person.autumn = true;
        }
        all.people.push_back(std::move(person));
    }
    return all;
}

} // namespace openrts::renderer

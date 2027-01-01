// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/assets/scatter.hpp>

#include <openrts/core/core.hpp>
#include <openrts/core/json5.hpp>

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <set>

namespace openrts::assets {

namespace {

namespace json5 = core::json5;

constexpr std::string_view source_suffix = ".scatter.json5";
// An instance in the built file: id, model, turn, x, y, z, size, lean x, lean z.
constexpr std::size_t record_size = 32;

[[nodiscard]] float rounded(const float value, const double steps) noexcept {
    return static_cast<float>(std::round(static_cast<double>(value) * steps) / steps);
}

// A number with at most `digits` after the point, no zeros at its end.
void put_number(std::string& out, const double value, const int digits) {
    char text[40];
    int length = std::snprintf(text, sizeof text, "%.*f", digits, value);
    if (digits > 0) {
        while (length > 0 && text[length - 1] == '0') --length;
        if (length > 0 && text[length - 1] == '.') --length;
    }
    if (length == 2 && text[0] == '-' && text[1] == '0') {
        out += '0';
        return;
    }
    out.append(text, static_cast<std::size_t>(length));
}

template <typename T>
void put(std::string& out, const T value) {
    char bytes[sizeof(T)];
    std::memcpy(bytes, &value, sizeof(T));
    out.append(bytes, sizeof(T));
}

template <typename T>
[[nodiscard]] bool take(std::string_view& in, T& value) {
    if (in.size() < sizeof(T)) return false;
    std::memcpy(&value, in.data(), sizeof(T));
    in.remove_prefix(sizeof(T));
    return true;
}

[[nodiscard]] std::optional<std::int32_t> whole(std::string_view text) {
    std::int32_t value = 0;
    const auto* end = text.data() + text.size();
    const auto [stop, error] = std::from_chars(text.data(), end, value);
    if (error != std::errc{} || stop != end) return std::nullopt;
    return value;
}

} // namespace

void round_scatter(ScatterInstance& instance) noexcept {
    instance.x = rounded(instance.x, 100.0);
    instance.y = rounded(instance.y, 100.0);
    instance.z = rounded(instance.z, 100.0);
    instance.size = rounded(instance.size, 100.0);
    instance.lean_x = rounded(instance.lean_x, 1000.0);
    instance.lean_z = rounded(instance.lean_z, 1000.0);
    // At a cliff the rounding could make it as long as 1, which no file may hold.
    if (const float length = std::sqrt(instance.lean_x * instance.lean_x + instance.lean_z * instance.lean_z); length >= 0.999f) {
        instance.lean_x = rounded(instance.lean_x * (0.998f / length), 1000.0);
        instance.lean_z = rounded(instance.lean_z * (0.998f / length), 1000.0);
    }
    instance.turn = static_cast<std::uint16_t>(instance.turn % 360);
}

std::string scatter_tile_name(const std::int32_t tile_x, const std::int32_t tile_z) {
    return std::to_string(tile_x) + "_" + std::to_string(tile_z) + std::string(source_suffix);
}

std::optional<std::pair<std::int32_t, std::int32_t>> parse_scatter_tile_name(std::string_view name) {
    if (name.ends_with(".orc")) name.remove_suffix(4);
    if (!name.ends_with(source_suffix)) return std::nullopt;
    name.remove_suffix(source_suffix.size());
    // "<x>_<z>", either with its minus.
    const auto split = name.find('_');
    if (split == std::string_view::npos) return std::nullopt;
    const auto x = whole(name.substr(0, split)), z = whole(name.substr(split + 1));
    if (!x || !z) return std::nullopt;
    // As scatter_tile_name spells it: "05_3" is no tile's.
    if (std::to_string(*x) + "_" + std::to_string(*z) != name) return std::nullopt;
    return std::pair{*x, *z};
}

ScatterTile parse_scatter_tile(const std::string_view text, const std::string_view name) {
    ScatterTile tile;
    const auto fail = [&](const std::string& why) {
        tile.error = std::string(name) + ": " + why;
        tile.models.clear();
        tile.instances.clear();
        return tile;
    };
    const auto parsed = json5::parse(text);
    if (!parsed.ok()) return fail(parsed.error);
    const auto& root = *parsed.value;
    if (!root.is_object()) return fail("not an object");
    if (const auto* format = root.find("format"); !format || !format->is_string() || format->string != "openrts-scatter")
        return fail("its format is not \"openrts-scatter\"");
    if (const auto* version = root.find("version"); !version || !version->is_number() || version->number != scatter_version)
        return fail("its version is not " + std::to_string(scatter_version) + " (made by a newer openRTS?)");
    const auto named = parse_scatter_tile_name(name);
    if (named) {
        tile.tile_x = named->first;
        tile.tile_z = named->second;
    }
    if (const auto* at = root.find("tile")) {
        if (!at->is_array() || at->items.size() != 2 || !at->items[0].is_number() || !at->items[1].is_number())
            return fail(at->where() + ": tile is not [x, z]");
        tile.tile_x = static_cast<std::int32_t>(at->items[0].number);
        tile.tile_z = static_cast<std::int32_t>(at->items[1].number);
        // Copied by hand under another tile's name: the game would show it at
        // the one, the editor at the other.
        if (named && (tile.tile_x != named->first || tile.tile_z != named->second))
            return fail(at->where() + ": it is of the tile " + std::to_string(tile.tile_x) + ", " + std::to_string(tile.tile_z)
                        + ", its name says " + std::to_string(named->first) + ", " + std::to_string(named->second));
    }
    if (const auto* models = root.find("models")) {
        if (!models->is_array()) return fail(models->where() + ": models is not a list");
        if (models->items.size() > scatter_most_models) return fail(models->where() + ": more than 65535 models");
        for (const auto& model : models->items) {
            if (!model.is_string() || model.string.empty()) return fail(model.where() + ": a model is its file's name");
            tile.models.push_back(model.string);
        }
    }
    if (const auto* instances = root.find("instances")) {
        if (!instances->is_array()) return fail(instances->where() + ": instances is not a list");
        tile.instances.reserve(instances->items.size());
        std::set<std::uint32_t> ids;
        for (const auto& row : instances->items) {
            const auto n = row.is_array() ? row.items.size() : 0;
            if (n != 6 && n != 7 && n != 9) return fail(row.where() + ": an instance is [id, model, x, y, z, turn, size, lean x, lean z]");
            for (const auto& number : row.items)
                if (!number.is_number() || !std::isfinite(number.number)) return fail(number.where() + ": not a number");
            const auto& v = row.items;
            ScatterInstance instance;
            if (v[0].number < 1.0 || v[0].number > scatter_most_id || v[0].number != std::floor(v[0].number))
                return fail(v[0].where() + ": an instance's number is a whole one from 1");
            instance.id = static_cast<std::uint32_t>(v[0].number);
            if (!ids.insert(instance.id).second) return fail(v[0].where() + ": two instances have the number " + std::to_string(instance.id));
            if (v[1].number < 0.0 || v[1].number >= static_cast<double>(tile.models.size()) || v[1].number != std::floor(v[1].number))
                return fail(v[1].where() + ": no such model in models");
            instance.model = static_cast<std::uint16_t>(v[1].number);
            instance.x = static_cast<float>(v[2].number);
            instance.y = static_cast<float>(v[3].number);
            instance.z = static_cast<float>(v[4].number);
            const double turn = std::fmod(std::fmod(std::round(v[5].number), 360.0) + 360.0, 360.0);
            instance.turn = static_cast<std::uint16_t>(turn);
            if (n >= 7) {
                if (v[6].number <= 0.0) return fail(v[6].where() + ": a size is above 0");
                instance.size = static_cast<float>(v[6].number);
            }
            if (n == 9) {
                instance.lean_x = static_cast<float>(v[7].number);
                instance.lean_z = static_cast<float>(v[8].number);
                if (instance.lean_x * instance.lean_x + instance.lean_z * instance.lean_z >= 1.0f)
                    return fail(v[7].where() + ": a lean is the ground's normal's x and z, shorter than 1 together");
            }
            round_scatter(instance);
            tile.instances.push_back(instance);
        }
    }
    return tile;
}

std::string scatter_tile_text(const ScatterTile& tile) {
    // The models in use, in their order; the instances by their numbers.
    std::vector<std::int32_t> index(tile.models.size(), -1);
    for (const auto& instance : tile.instances)
        if (instance.model < index.size()) index[instance.model] = 0;
    std::int32_t next = 0;
    for (auto& i : index)
        if (i == 0) i = next++;
    std::vector<const ScatterInstance*> order;
    order.reserve(tile.instances.size());
    for (const auto& instance : tile.instances)
        if (instance.model < index.size()) order.push_back(&instance);
    std::sort(order.begin(), order.end(), [](const ScatterInstance* a, const ScatterInstance* b) { return a->id < b->id; });

    std::string out;
    out.reserve(160 + order.size() * 44);
    out += "{\n  format: \"openrts-scatter\",\n  version: " + std::to_string(scatter_version) + ",\n";
    out += "  tile: [" + std::to_string(tile.tile_x) + ", " + std::to_string(tile.tile_z) + "],\n  models: [\n";
    for (std::size_t m = 0; m < tile.models.size(); ++m)
        if (index[m] >= 0) out += "    " + json5::quote(tile.models[m]) + ",\n";
    out += "  ],\n  // id, model, x, y, z, turn, size, lean x, lean z\n  instances: [\n";
    for (const auto* instance : order) {
        out += "    [";
        out += std::to_string(instance->id);
        out += ',';
        out += std::to_string(index[instance->model]);
        out += ',';
        put_number(out, instance->x, 2);
        out += ',';
        put_number(out, instance->y, 2);
        out += ',';
        put_number(out, instance->z, 2);
        out += ',';
        out += std::to_string(instance->turn % 360);
        const bool leans = instance->lean_x != 0.0f || instance->lean_z != 0.0f;
        if (leans || instance->size != 1.0f) {
            out += ',';
            put_number(out, instance->size, 2);
        }
        if (leans) {
            out += ',';
            put_number(out, instance->lean_x, 3);
            out += ',';
            put_number(out, instance->lean_z, 3);
        }
        out += "],\n";
    }
    out += "  ],\n}\n";
    return out;
}

Container scatter_tile_container(const ScatterTile& tile) {
    std::string bytes;
    bytes.reserve(24 + tile.models.size() * 32 + tile.instances.size() * record_size);
    put(bytes, scatter_container_version);
    put(bytes, tile.tile_x);
    put(bytes, tile.tile_z);
    put(bytes, static_cast<std::uint32_t>(tile.models.size()));
    put(bytes, static_cast<std::uint32_t>(tile.instances.size()));
    for (const auto& model : tile.models) {
        put(bytes, static_cast<std::uint16_t>((std::min)(model.size(), std::size_t{65535})));
        bytes.append(model, 0, 65535);
    }
    for (const auto& i : tile.instances) {
        put(bytes, i.id);
        put(bytes, i.model);
        put(bytes, i.turn);
        put(bytes, i.x);
        put(bytes, i.y);
        put(bytes, i.z);
        put(bytes, i.size);
        put(bytes, i.lean_x);
        put(bytes, i.lean_z);
    }
    Container container;
    container.type = AssetType::blob;
    container.type_version = scatter_container_version;
    container.importer = "scatter";
    container.importer_version = scatter_version;
    container.sections.push_back({fourcc("SCAT"), std::move(bytes), true});
    return container;
}

ScatterTile scatter_tile_from(const Container& container) {
    ScatterTile tile;
    const auto fail = [&](const char* why) {
        tile.models.clear();
        tile.instances.clear();
        tile.error = why;
        return tile;
    };
    const auto* section = container.type == AssetType::blob && container.importer == "scatter" ? container.find(fourcc("SCAT")) : nullptr;
    if (!section) return fail("not a built scatter tile");
    std::string_view in = section->bytes;
    std::uint32_t version = 0, models = 0, instances = 0;
    if (!take(in, version) || version != scatter_container_version) return fail("a scatter tile of another version");
    if (!take(in, tile.tile_x) || !take(in, tile.tile_z) || !take(in, models) || !take(in, instances)) return fail("a scatter tile cut short");
    if (models > scatter_most_models) return fail("a scatter tile with too many models");
    for (std::uint32_t m = 0; m < models; ++m) {
        std::uint16_t length = 0;
        if (!take(in, length) || in.size() < length) return fail("a scatter tile cut short");
        tile.models.emplace_back(in.substr(0, length));
        in.remove_prefix(length);
    }
    if (in.size() / record_size < instances) return fail("a scatter tile cut short");
    tile.instances.resize(instances);
    for (auto& i : tile.instances) {
        if (!(take(in, i.id) && take(in, i.model) && take(in, i.turn) && take(in, i.x) && take(in, i.y) && take(in, i.z) && take(in, i.size)
              && take(in, i.lean_x) && take(in, i.lean_z)))
            return fail("a scatter tile cut short");
        if (i.model >= models || i.id == 0 || i.id > scatter_most_id) return fail("a scatter tile with a wrong instance");
    }
    return tile;
}

ScatterTile read_built_scatter_tile(const std::string_view bytes) {
    std::string error;
    const auto container = read_container(bytes, error);
    if (!container) {
        ScatterTile tile;
        tile.error = error;
        return tile;
    }
    return scatter_tile_from(*container);
}

formats::WorldObjectPlacement scatter_placement(const ScatterTile& tile, const ScatterInstance& instance) {
    formats::WorldObjectPlacement p;
    p.kind = formats::WorldObjectKind::static_object;
    p.uid = scatter_uid_base + instance.id;
    if (instance.model < tile.models.size()) p.shape_file = core::utf8_path(tile.models[instance.model]);
    p.position = {tile.tile_x, tile.tile_z, instance.x, instance.y, instance.z};
    // Turned about the vertical, then leaning with the ground (its normal).
    glm::quat q = glm::angleAxis(glm::radians(static_cast<float>(instance.turn)), glm::vec3{0.0f, 1.0f, 0.0f});
    if (instance.lean_x != 0.0f || instance.lean_z != 0.0f) {
        const float up = std::sqrt((std::max)(0.0f, 1.0f - instance.lean_x * instance.lean_x - instance.lean_z * instance.lean_z));
        const glm::vec3 axis{instance.lean_z, 0.0f, -instance.lean_x}; // up x normal
        const float length = glm::length(axis);
        if (length > 1e-6f) q = glm::angleAxis(std::atan2(length, up), axis / length) * q;
    }
    // A placement's rotation as a world file's QDirection: the conjugate
    // (world_scene.cpp).
    p.rotation = {-q.x, -q.y, -q.z, q.w};
    p.scale = {instance.size, instance.size, instance.size};
    return p;
}

void add_scatter_placements(const ScatterTile& tile, std::vector<formats::WorldObjectPlacement>& out) {
    out.reserve(out.size() + tile.instances.size());
    for (const auto& instance : tile.instances) out.push_back(scatter_placement(tile, instance));
}

} // namespace openrts::assets

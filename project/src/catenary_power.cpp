// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/project/catenary_power.hpp>

#include <openrts/assets/world_scene.hpp>
#include <openrts/core/core.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/project/build.hpp>
#include <openrts/project/project.hpp>
#include <openrts/project/train_paths.hpp>
#include <openrts/track/catenary.hpp>
#include <openrts/track/library.hpp>
#include <openrts/scene/scene_file.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>

namespace openrts::project {

namespace {

using formats::ElectricityPiece;

// The two kinds of current: their ids are those of the wires too.
constexpr std::uint32_t alternating = 1, direct = 2;

formats::ElectricTypes known_types() {
    formats::ElectricTypes types;
    types.supply_types = {
        {.id = alternating, .name = "Переменный ток 25 кВ", .colour = 0xFF1E90FFu, .voltage = 27500.0f, .frequency = 50.0f, .voltage_drop = 0.0f},
        {.id = direct, .name = "Постоянный ток 3 кВ", .colour = 0xFFFFAA00u, .voltage = 3300.0f, .frequency = 0.0f, .voltage_drop = 0.0f},
    };
    types.catenary_types = {
        {.id = alternating, .name = "Контактная сеть переменного тока", .colour = 0xFF1E90FFu, .position = {0.0f, 0.0f}, .type = 1, .num_wires = 1, .burn_q = 1.0f},
        {.id = direct, .name = "Контактная сеть постоянного тока", .colour = 0xFFFFAA00u, .position = {0.0f, 0.0f}, .type = 1, .num_wires = 2, .burn_q = 1.0f},
    };
    return types;
}

formats::RoutePosition route_position(const glm::dvec3& p) {
    constexpr double size = formats::route_tile_size;
    const auto tile = [](const double v) { return static_cast<std::int32_t>(std::floor((v + size * 0.5) / size)); };
    const auto x = tile(p.x), z = tile(p.z);
    return {.tile_x = x, .tile_z = z, .x = p.x - x * size, .y = p.y, .z = p.z - z * size};
}

std::optional<std::string> read_file(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return std::nullopt;
    return std::string(std::istreambuf_iterator<char>(in), {});
}

struct Stretch {
    double from = 0.0, to = 0.0;
    std::uint32_t section = 0, type = 0;
};

} // namespace

CatenaryPower catenary_power(const scene::Scene& scene, const TrackInputs& inputs, const track::BuiltTrack& built) {
    CatenaryPower out;
    std::shared_ptr<const simulation::TrackNetwork> network;
    std::optional<TrainPathFinder> finder;
    const auto pieces = track::library_piece_source(inputs.sections, inputs.pieces);
    std::map<std::uint32_t, std::vector<Stretch>> nodes;
    float highest = 0.0f;
    for (const auto* object : scene.ordered()) {
        const auto* line = object->get<track::TrackCatenary>();
        if (!line || !object->active_in_hierarchy() || line->current == track::CatenaryCurrent::none) continue;
        if (line->supports.size() < 2) continue;
        if (!finder) {
            network = built_track_network(inputs, built);
            if (!network) return out;
            finder.emplace(network, built);
        }
        // The way under it: through a mast in every few, so that it is the
        // rails they stand by and no others.
        std::vector<track::TrainPathPoint> points;
        const auto count = line->supports.size();
        for (std::size_t i = 0; i < count; i += (i + 4 < count ? 4 : (std::max)(count - 1 - i, std::size_t{1}))) {
            track::TrainPathPoint point;
            const auto& support = line->supports[i];
            point.track = support.track;
            point.path = support.path;
            point.distance = support.distance;
            point.place = support.place;
            points.push_back(point);
        }
        const auto way = finder->find(scene, pieces, points, object->name);
        if (!way.ok()) {
            out.notes.push_back(object->name + ": no current: " + train_path_problem_message(*way.problem));
            continue;
        }
        const auto id = static_cast<std::uint32_t>(out.database.sections.size() + 1);
        const auto type = line->current == track::CatenaryCurrent::direct ? direct : alternating;
        const float voltage = type == direct ? 3300.0f : 27500.0f;
        out.types.substations.push_back({.id = id,
                                         .name = object->name,
                                         .electro_type = type,
                                         .position = route_position(line->supports[count / 2].place),
                                         .phases = 3,
                                         .power = 40.0f,
                                         .voltage = voltage,
                                         .power_decline = {0.9f, 0.2f}});
        out.database.sections.push_back(
            {.id = id, .name = object->name, .basic_catenary_type = type, .sources = {{.substation = id, .phase = 1, .active = 3}}});
        highest = (std::max)(highest, static_cast<float>(line->height + track::catenary_rail_top));
        for (const auto& leg : way.route.legs)
            for (const auto& span : leg.spans)
                if (span.length() > 1e-6) nodes[span.node].push_back({(std::min)(span.from, span.to), (std::max)(span.from, span.to), id, type});
    }
    if (!out.any()) return out;
    auto types = known_types();
    out.types.supply_types = std::move(types.supply_types);
    out.types.catenary_types = std::move(types.catenary_types);
    for (auto& t : out.types.catenary_types) t.position[1] = highest;
    for (auto& [node, stretches] : nodes) {
        std::sort(stretches.begin(), stretches.end(), [](const Stretch& a, const Stretch& b) { return std::pair(a.from, a.section) < std::pair(b.from, b.section); });
        formats::NodeElectrification n;
        n.node = node;
        double until = 0.0; // the wire so far
        for (auto s : stretches) {
            s.from = (std::max)(s.from, until); // under two lines: the first one's
            if (s.to - s.from < 0.01) continue;
            if (s.from > until + 0.01 || (n.electricity.empty() && s.from > 0.01)) n.electricity.push_back({.section = 0, .start = static_cast<float>(until)});
            n.electricity.push_back({.section = s.section, .start = static_cast<float>(s.from)});
            n.catenary.push_back({.type = s.type, .start = static_cast<float>(s.from), .length = static_cast<float>(s.to - s.from), .unknown = -1.0f});
            until = s.to;
        }
        if (const auto* found = network->node(node); found && until < found->length - 0.01) n.electricity.push_back({.section = 0, .start = static_cast<float>(until)});
        out.database.nodes.push_back(std::move(n));
    }
    return out;
}

bool has_catenary_power(const scene::Scene& scene) {
    const auto objects = scene.ordered();
    return std::any_of(objects.begin(), objects.end(), [](const auto* object) {
        const auto* line = object->template get<track::TrackCatenary>();
        return line && object->active_in_hierarchy() && line->current != track::CatenaryCurrent::none;
    });
}

std::string catenary_power_barred(const Project& project) {
    namespace fs = std::filesystem;
    std::error_code ec;
    std::string route; // the .trk's bytes
    for (const auto& entry : fs::directory_iterator(project.content(), ec)) {
        if (!entry.is_regular_file(ec)) continue;
        const auto extension = core::fold_case(core::path_text(entry.path().extension()));
        if (extension == ".electrotype" || extension == ".electrodb") return "no current of the contact lines: the project has " + core::path_text(entry.path().filename());
        if (extension == ".trk") route = read_file(entry.path()).value_or(std::string());
    }
    if (const auto text = read_file(project.scenes() / "route.scene.json5"))
        if (const auto loaded = scene::load_scene(*text, assets::world_registry()); loaded.ok())
            if (const auto file = assets::scene_route_file(*loaded.scene)) route = file->bytes;
    if (const auto definition = formats::parse_route_definition(route); definition.ok() && definition.electrified)
        return "no current of the contact lines: the route is marked Electrified, its whole line is live";
    return {};
}

bool catenary_power_source(const std::string_view in_route) {
    const auto name = core::fold_case(in_route);
    if (name == "scenes/route.scene.json5") return true;
    return name.find('/') == std::string::npos && (name.ends_with(".trk") || name.ends_with(".electrotype") || name.ends_with(".electrodb"));
}

} // namespace openrts::project

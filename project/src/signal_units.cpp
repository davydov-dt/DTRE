// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/project/signal_units.hpp>

#include <openrts/assets/world_scene.hpp>
#include <openrts/core/core.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/project/build.hpp>
#include <openrts/project/project.hpp>
#include <openrts/project/train_paths.hpp>
#include <openrts/scene/scene_file.hpp>
#include <openrts/signalling/derive_stations.hpp>
#include <openrts/simulation/station_routes.hpp>
#include <openrts/simulation/track_network.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>
#include <set>
#include <span>
#include <tuple>
#include <utility>

namespace openrts::project {

namespace {

namespace fs = std::filesystem;
using simulation::TrackPoint;
using track::TrackBuildIssue;
using track::TrackBuildIssueKind;

std::optional<std::string> read_file(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return std::nullopt;
    return std::string(std::istreambuf_iterator<char>(in), {});
}

// The RouteID the game reads: the route scene's, else the .trk's; "" none.
std::string route_id(const Project& project) {
    std::string bytes;
    if (const auto text = read_file(project.scenes() / "route.scene.json5"))
        if (const auto loaded = scene::load_scene(*text, assets::world_registry()); loaded.ok())
            if (const auto file = assets::scene_route_file(*loaded.scene)) bytes = file->bytes;
    std::error_code ec;
    if (bytes.empty())
        for (const auto& entry : fs::directory_iterator(project.content(), ec))
            if (entry.is_regular_file(ec) && core::fold_case(core::path_text(entry.path().extension())) == ".trk") bytes = read_file(entry.path()).value_or(std::string());
    const auto definition = formats::parse_route_definition(bytes);
    return definition.ok() ? definition.route_id : std::string();
}

glm::dvec3 metres(const std::int32_t tile_x, const std::int32_t tile_z, const double x, const double y, const double z) {
    return {tile_x * formats::route_tile_size + x, y, tile_z * formats::route_tile_size + z};
}
glm::dvec3 metres(const TrackPoint& p) { return metres(p.tile_x, p.tile_z, p.x, p.y, p.z); }
glm::dvec3 metres(const formats::RoutePosition& p) { return metres(p.tile_x, p.tile_z, p.x, p.y, p.z); }

// RTS's one place (0x41F418): the tile and x, y, z within 0.2 m.
bool one_place(const TrackPoint& p, const formats::RoutePosition& at) {
    return p.tile_x == at.tile_x && p.tile_z == at.tile_z && std::abs(p.x - at.x) <= 0.2 && std::abs(p.y - at.y) <= 0.2 && std::abs(p.z - at.z) <= 0.2;
}
formats::RoutePosition position_of(const TrackPoint& p) { return {.tile_x = p.tile_x, .tile_z = p.tile_z, .x = p.x, .y = p.y, .z = p.z}; }

bool same_values(const formats::RouteSignalUnit& a, const formats::RouteSignalUnit& b) {
    return a.items == b.items && a.name == b.name && a.flags == b.flags && a.default_aspect == b.default_aspect && a.position.tile_x == b.position.tile_x
           && a.position.tile_z == b.position.tile_z && a.position.x == b.position.x && a.position.y == b.position.y && a.position.z == b.position.z;
}

// A route point this near a signal stands by it.
constexpr double point_by_signal = 20.0;

std::string metres_text(const double m) { return std::to_string(static_cast<long long>(std::lround(m))); }

} // namespace

bool signal_database_source(const std::string_view in_route) {
    const auto name = core::fold_case(in_route);
    return name.find('/') == std::string::npos && name.ends_with(".rtsdb");
}

SignalDatabaseFile project_signal_database(const Project& project, const std::string& track_database_name) {
    SignalDatabaseFile out;
    auto id = route_id(project);
    if (id.empty()) id = track_database_name.substr(0, track_database_name.rfind('.'));
    out.name = id + ".rtsdb";
    std::error_code ec;
    std::map<std::string, fs::path> files; // by their folded names
    for (const auto& entry : fs::directory_iterator(project.content(), ec))
        if (const auto name = core::path_text(entry.path().filename()); entry.is_regular_file(ec) && signal_database_source(name)) files.emplace(core::fold_case(name), entry.path());
    if (files.empty()) return out;
    const auto own = files.find(core::fold_case(out.name));
    const auto& file = own != files.end() ? own->second : files.begin()->second;
    out.there = true;
    out.name = core::path_text(file.filename());
    const auto bytes = read_file(file);
    if (bytes) out.bytes = *bytes;
    else out.error = out.name + ": cannot be read";
    return out;
}

RouteSignalUnits route_signal_units(simulation::TrackNetwork& network, formats::RouteDatabase database) {
    RouteSignalUnits out;
    out.database = std::move(database);
    out.on = simulation::rts_object_units(network, out.database, &network);
    for (const auto& unit : out.database.signal_units) out.named += unit.name.empty() ? 0u : 1u;
    for (std::size_t o = 0; o < out.on.objects.size(); ++o) {
        if (out.on.units[o] < 0) continue;
        const auto u = static_cast<std::size_t>(out.on.units[o]);
        ++out.matched;
        out.named_matched += out.database.signal_units[u].name.empty() ? 0u : 1u;
        for (const auto item : out.on.objects[o].items) out.unit.emplace(item, u);
    }
    return out;
}

std::map<std::uint32_t, track::SignalUnit> RouteSignalUnits::by_item() const {
    std::map<std::uint32_t, track::SignalUnit> out;
    for (const auto& [item, u] : unit) {
        const auto& from = database.signal_units[u];
        out.emplace(item, track::SignalUnit{.name = from.name, .flags = from.flags, .default_aspect = from.default_aspect.empty() ? default_unit_aspect : from.default_aspect});
    }
    return out;
}

std::shared_ptr<const RouteSignalUnits> original_signal_units(const TrackInputs& inputs) {
    if (!inputs.original || !inputs.sections || !inputs.signal_database.there) return nullptr;
    auto database = formats::parse_route_database(inputs.signal_database.bytes);
    if (!database.ok()) return nullptr;
    simulation::TrackNetwork network(*inputs.original, *inputs.sections);
    return std::make_shared<const RouteSignalUnits>(route_signal_units(network, std::move(database)));
}

track::SignalUnit signal_unit_values(const track::TrackSignal& signal, const bool back, const RouteSignalUnits* const original) {
    auto out = back ? signal.unit_back : signal.unit;
    const formats::RouteSignalUnit* from = nullptr;
    if (original)
        for (const auto& head : signal.heads)
            if (head.backward == back && head.item && !from)
                if (const auto it = original->unit.find(*head.item); it != original->unit.end()) from = &original->database.signal_units[it->second];
    if (!out.name) out.name = from ? from->name : std::string();
    if (!out.flags) out.flags = from ? from->flags : 0u;
    if (!out.default_aspect) out.default_aspect = from && !from->default_aspect.empty() ? from->default_aspect : std::string(default_unit_aspect);
    return out;
}

bool tells_signal_units(const scene::Scene& scene) {
    const auto other = [](const track::SignalUnit& unit) {
        return (unit.name && !unit.name->empty()) || unit.flags.value_or(0) != 0
               || (unit.default_aspect && !unit.default_aspect->empty() && *unit.default_aspect != default_unit_aspect);
    };
    const auto objects = scene.ordered();
    return std::any_of(objects.begin(), objects.end(), [&](const auto* object) {
        const auto* signal = object->template get<track::TrackSignal>();
        return signal && !object->parent() && object->active_in_hierarchy() && (other(signal->unit) || other(signal->unit_back));
    });
}

SceneSignalUnits scene_signal_units(const scene::Scene& scene, const track::BuiltTrack& built) {
    SceneSignalUnits out{.told = tells_signal_units(scene)};
    for (const auto* object : scene.ordered()) {
        const auto* signal = object->get<track::TrackSignal>();
        if (!signal || object->parent() || !object->active_in_hierarchy()) continue;
        for (const auto& head : signal->heads) {
            const auto number = built.item_numbers.find({object->id(), head.sub_object});
            if (const auto item = number != built.item_numbers.end() ? std::optional(number->second) : head.item)
                out.by_item.emplace(*item, SceneSignalUnits::One{head.backward ? signal->unit_back : signal->unit, object->id()});
        }
    }
    return out;
}

BuiltSignalUnits build_signal_units(const SceneSignalUnits& scene, const TrackInputs& inputs, simulation::TrackNetwork& network,
                                    const RouteSignalUnits* const original) {
    BuiltSignalUnits out;
    const auto issue = [&](std::string message, std::vector<std::string> arguments, const glm::dvec3& at, std::vector<scene::ObjectId> objects = {}) {
        out.issues.push_back({.kind = TrackBuildIssueKind::signal_unit, .message = std::move(message), .arguments = std::move(arguments), .position = at, .objects = std::move(objects)});
    };
    const auto& file = inputs.signal_database;
    const auto database = formats::parse_route_database(file.bytes);
    if (!file.error.empty() || !database.ok()) {
        issue("%s is built as it is: %s", {file.name, file.error.empty() ? database.error : file.error}, {});
        out.bytes = file.bytes;
        return out;
    }
    const auto& units = database.signal_units;
    if (!file.there && !scene.told) return out;

    // Each built signal object's unit in the file: its items' on the
    // project's own track, else one no signal there had that stands at its
    // place (a file made on the built route: the console's).
    const auto on = simulation::rts_object_units(network, database, &network);
    const auto objects = on.objects.size();
    std::vector<std::int32_t> object_of(units.size(), -1), old_object_of(units.size(), -1), from(objects, -1);
    std::vector<char> had(units.size(), 0);
    if (original)
        for (std::size_t o = 0; o < original->on.objects.size(); ++o)
            if (const auto u = original->on.units[o]; u >= 0 && static_cast<std::size_t>(u) < units.size()) {
                had[static_cast<std::size_t>(u)] = 1;
                old_object_of[static_cast<std::size_t>(u)] = static_cast<std::int32_t>(o);
            }
    if (original)
        for (std::size_t o = 0; o < objects; ++o)
            for (const auto item : on.objects[o].items)
                if (const auto it = original->unit.find(item); from[o] < 0 && it != original->unit.end() && object_of[it->second] < 0) {
                    from[o] = static_cast<std::int32_t>(it->second);
                    object_of[it->second] = static_cast<std::int32_t>(o);
                }
    for (std::size_t o = 0; o < objects; ++o)
        if (const auto u = on.units[o]; from[o] < 0 && u >= 0 && !had[static_cast<std::size_t>(u)] && object_of[static_cast<std::size_t>(u)] < 0) {
            from[o] = u;
            object_of[static_cast<std::size_t>(u)] = static_cast<std::int32_t>(o);
        }

    // Each object's unit as it is to be.
    struct Entry {
        formats::SignalUnitEdit edit;
        std::int64_t object = -1; // -1: on none
        bool changed = false;
        std::vector<scene::ObjectId> of; // the scene's signals that tell it
    };
    std::vector<std::optional<Entry>> wanted(objects);
    for (std::size_t o = 0; o < objects; ++o) {
        const auto& object = on.objects[o];
        const formats::RouteSignalUnit* was = from[o] >= 0 ? &units[static_cast<std::size_t>(from[o])] : nullptr;
        Entry entry{.object = static_cast<std::int64_t>(o)};
        entry.edit.from = from[o];
        auto& unit = entry.edit.unit;
        if (was) unit = *was;
        else unit.default_aspect = default_unit_aspect;
        bool any = false;
        // Two signals at one place are one to RTS: the one that tells other
        // than the file goes first.
        std::set<int> set;
        for (const auto item : object.items)
            for (auto [it, end] = scene.by_item.equal_range(item); it != end; ++it) {
                const auto& t = it->second.unit;
                any = any || t.told();
                if (std::find(entry.of.begin(), entry.of.end(), it->second.object) == entry.of.end()) entry.of.push_back(it->second.object);
                const auto take = [&](const int field, const auto& value, auto& to) {
                    if (value && *value != to && set.insert(field).second) to = *value;
                };
                take(0, t.name ? std::optional(formats::signal_unit_name(*t.name)) : std::nullopt, unit.name);
                take(1, t.flags, unit.flags);
                if (t.default_aspect && !t.default_aspect->empty()) take(2, t.default_aspect, unit.default_aspect);
            }
        if (!was && !any && file.there) continue;
        const auto& place = on.places[o];
        for (const auto item : object.items) {
            const auto [first, last] = scene.by_item.equal_range(item);
            const auto other = std::find_if(first, last, [&](const auto& it) {
                const auto name = formats::signal_unit_name(it.second.unit.name.value_or(std::string()));
                return !name.empty() && name != unit.name;
            });
            if (other == last) continue;
            issue("the signals \"%s\" and \"%s\" stand at one place: to the game they are one, the first", {unit.name, formats::signal_unit_name(*other->second.unit.name)},
                  place ? metres(*place) : glm::dvec3{}, entry.of);
            break;
        }
        if (was) {
            // Where it stands: the file's own Position while the signal stays.
            const auto old = old_object_of[static_cast<std::size_t>(from[o])];
            const auto old_place = old >= 0 ? original->on.places[static_cast<std::size_t>(old)] : std::optional<TrackPoint>();
            const bool stayed = !place || one_place(*place, was->position) || (old_place && one_place(*place, position_of(*old_place)))
                                || (old < 0 && on.units[o] == from[o]);
            if (!stayed) unit.position = position_of(*place);
            // As many heads as before: the file's own number stays.
            const auto count = static_cast<std::uint32_t>(object.items.size());
            const auto old_count = old >= 0 ? static_cast<std::uint32_t>(original->on.objects[static_cast<std::size_t>(old)].items.size()) : was->items;
            if (count != old_count || !stayed) unit.items = count;
            entry.changed = !same_values(unit, *was);
        } else {
            if (!place) {
                const auto& all = network.database().items;
                if (const auto item = object.items.empty() ? all.size() : object.items.front(); !unit.name.empty() && item < all.size())
                    issue("the signal \"%s\" cannot be named in %s: the track ends within 20 m of it", {unit.name, file.name},
                          metres(all[item].tile_x, all[item].tile_z, all[item].x, all[item].y, all[item].z), entry.of);
                continue;
            }
            unit.position = position_of(*place);
            unit.items = static_cast<std::uint32_t>(object.items.size());
            entry.changed = true;
        }
        wanted[o] = std::move(entry);
    }

    // Their order: the objects', as RTS writes the file; a unit on no signal
    // stays behind the one before it. A file in an order of its own keeps
    // it, the new ones put before the first of a later object.
    std::vector<Entry> list;
    std::vector<std::int64_t> keys;
    bool ordered = true;
    std::int64_t last_old = -1, last_new = -1;
    // A new or moved one's place: RTS would give it the unit left there.
    const auto taken_place = [&](const std::size_t u) {
        for (std::size_t o = 0; o < objects; ++o)
            if (wanted[o] && on.places[o] && one_place(*on.places[o], units[u].position)
                && (from[o] < 0 || !one_place(*on.places[o], units[static_cast<std::size_t>(from[o])].position)))
                return true;
        return false;
    };
    for (std::size_t u = 0; u < units.size(); ++u) {
        if (const auto o = object_of[u]; o >= 0 && wanted[static_cast<std::size_t>(o)]) {
            const std::int64_t old = old_object_of[u] >= 0 ? old_object_of[u] : original ? last_old : o;
            ordered = ordered && old >= last_old;
            last_old = old;
            last_new = o;
            keys.push_back(o);
            list.push_back(*wanted[static_cast<std::size_t>(o)]);
            continue;
        }
        if (had[u] || taken_place(u)) {
            ++out.removed;
            continue;
        }
        ++out.loose;
        keys.push_back(last_new);
        list.push_back({.edit = {static_cast<std::int32_t>(u), units[u]}});
        if (!units[u].name.empty())
            issue("%s has the signal \"%s\" where no signal stands", {file.name, units[u].name}, metres(units[u].position));
    }
    if (ordered) {
        std::vector<std::size_t> order(list.size());
        for (std::size_t i = 0; i < order.size(); ++i) order[i] = i;
        std::stable_sort(order.begin(), order.end(), [&](const auto a, const auto b) {
            return std::pair(keys[a], list[a].object < 0) < std::pair(keys[b], list[b].object < 0);
        });
        std::vector<Entry> sorted;
        for (const auto i : order) sorted.push_back(std::move(list[i]));
        list = std::move(sorted);
    }
    for (std::size_t o = 0; o < objects; ++o) {
        if (!wanted[o] || wanted[o]->edit.from >= 0) continue;
        const auto before = std::find_if(list.begin(), list.end(), [&](const Entry& e) { return e.object > static_cast<std::int64_t>(o); });
        list.insert(before, *wanted[o]);
        ++out.added;
    }
    // RTS reads as many units as there are signals: those on none go last
    // when they would leave one of the others past that (a file nothing is
    // changed in stays as it is).
    const bool any_change = out.added + out.removed > 0 || std::any_of(list.begin(), list.end(), [](const Entry& e) { return e.changed; });
    const auto late = std::find_if(list.rbegin(), list.rend(), [](const Entry& e) { return e.object >= 0; });
    if (any_change && static_cast<std::size_t>(list.rend() - late) > objects)
        std::stable_partition(list.begin(), list.end(), [](const Entry& e) { return e.object >= 0; });

    std::vector<formats::SignalUnitEdit> edits;
    formats::RouteDatabase after;
    for (const auto& entry : list) {
        edits.push_back(entry.edit);
        after.signal_units.push_back(entry.edit.unit);
        if (entry.object >= 0 && entry.edit.from >= 0) ++(entry.changed ? out.changed : out.same);
    }
    std::string error;
    out.bytes = formats::edit_signal_units(file.bytes, edits, error);
    if (!error.empty()) {
        issue("%s is built as it is: %s", {file.name, error}, {});
        out.bytes = file.bytes;
        return out;
    }
    // As the game will read it: each new or changed one on its own signal.
    const auto records = simulation::rts_signal_records(on.objects, on.places, after);
    for (std::size_t i = 0; i < list.size(); ++i) {
        const auto& entry = list[i];
        if (!entry.changed || entry.object < 0 || entry.edit.unit.name.empty()) continue;
        if (const auto o = static_cast<std::size_t>(entry.object); on.places[o] && records[o] != static_cast<std::int32_t>(i))
            issue("the signal \"%s\" has another at its place: the game gives its name to that one", {entry.edit.unit.name}, metres(*on.places[o]), entry.of);
    }
    return out;
}

std::vector<TrackBuildIssue> route_point_issues(const TrackInputs& inputs, const track::BuiltTrack& built, const simulation::TrackNetwork& network,
                                                const RouteSignalUnits& original) {
    std::vector<TrackBuildIssue> out;
    const auto& database = original.database;
    if (database.points.empty() || !inputs.original || !inputs.sections) return out;
    const auto issue = [&](std::string message, std::vector<std::string> arguments, const glm::dvec3& at, std::vector<scene::ObjectId> objects = {}) {
        out.push_back({.kind = TrackBuildIssueKind::route_point, .message = std::move(message), .arguments = std::move(arguments), .position = at, .objects = std::move(objects)});
    };
    const simulation::TrackNetwork own(*inputs.original, *inputs.sections);
    const auto was = simulation::StationRoutes::build(own, database);
    const auto now = simulation::StationRoutes::build(network, database);
    const auto name_of = [](const formats::RoutePoint& p) { return p.station.empty() ? p.name : p.station + ", " + p.name; };
    for (std::size_t i = 0; i < database.points.size(); ++i) {
        const auto& a = was.points()[i];
        const auto& b = now.points()[i];
        const auto& p = database.points[i];
        if ((a.place1 && !b.place1) || (a.place2 && !b.place2))
            issue("the route point \"%s\" is off the track now: its station routes are gone", {name_of(p)}, metres(a.place1 && !b.place1 ? p.point1.position : p.point2->position));
    }
    std::size_t lost = 0;
    std::string first_route;
    std::optional<glm::dvec3> first_at;
    for (std::size_t i = 0; i < was.paths().size() && i < now.paths().size(); ++i) {
        const auto& a = was.paths()[i];
        const auto& b = now.paths()[i];
        if ((!a.forward && !a.backward) || b.forward || b.backward) continue;
        if (lost++ > 0) continue;
        for (const auto& r : database.routes)
            if (r.id == a.data->route) {
                first_route = (r.station.empty() ? std::string() : r.station + ", ") + r.name;
                if (const auto* route = was.route(r.id); route && route->start) first_at = metres(database.points[*route->start].point1.position);
            }
    }
    if (lost > 0)
        issue("station routes that no longer run on the track: %s, the first \"%s\"", {std::to_string(lost), first_route}, first_at.value_or(glm::dvec3{}));

    // A signal moved away from the point that stood by it.
    std::map<std::uint32_t, std::size_t> now_at; // by item: the built object
    const auto objects = simulation::rts_signal_objects(network.database());
    for (std::size_t o = 0; o < objects.size(); ++o)
        for (const auto item : objects[o].items) now_at.emplace(item, o);
    std::map<std::uint32_t, scene::ObjectId> of_item;
    for (const auto& [key, item] : built.item_numbers) of_item.emplace(item, key.first);
    const auto& items = inputs.original->items;
    const auto& built_items = network.database().items;
    for (std::size_t u = 0; u < original.on.objects.size(); ++u) {
        const auto& object = original.on.objects[u];
        if (original.on.units[u] < 0 || object.items.empty()) continue;
        const auto& name = database.signal_units[static_cast<std::size_t>(original.on.units[u])].name;
        const auto item = object.items.front();
        if (name.empty() || !now_at.contains(item) || item >= items.size() || item >= built_items.size() || !items[item].has_position) continue;
        const auto& a = items[item];
        const auto& b = built_items[item];
        const auto old_at = metres(a.tile_x, a.tile_z, a.x, a.y, a.z);
        const double moved = glm::length(metres(b.tile_x, b.tile_z, b.x, b.y, b.z) - old_at);
        if (moved < point_by_signal) continue;
        const formats::RoutePoint* near = nullptr;
        double nearest = point_by_signal;
        for (const auto& p : database.points)
            for (const auto* place : {&p.point1, p.point2 ? &*p.point2 : nullptr})
                if (place)
                    if (const double d = glm::length(metres(place->position) - old_at); d < nearest) {
                        nearest = d;
                        near = &p;
                    }
        if (!near) continue;
        const auto owner = of_item.find(item);
        issue("the signal \"%s\" was moved %s m: the route point \"%s\" stays where it stood", {name, metres_text(moved), name_of(*near)}, old_at,
              owner != of_item.end() ? std::vector<scene::ObjectId>{owner->second} : std::vector<scene::ObjectId>{});
    }
    return out;
}

std::vector<TrackBuildIssue> check_signal_units(const SceneSignalUnits& scene, const TrackInputs& inputs, const track::BuiltTrack& built,
                                                const std::atomic<bool>* const cancel) {
    const auto stop = [&] { return cancel && cancel->load(); };
    if (stop() || (!inputs.signal_database.there && !scene.told)) return {};
    const auto network = built_track_network(inputs, built);
    if (!network) return {};
    const auto original = original_signal_units(inputs);
    auto file = build_signal_units(scene, inputs, *network, original.get());
    auto out = std::move(file.issues);
    if (stop()) return out;
    if (original) {
        auto points = route_point_issues(inputs, built, *network, *original);
        out.insert(out.end(), std::make_move_iterator(points.begin()), std::make_move_iterator(points.end()));
    }

    // Two of a station with one name.
    const auto database = formats::parse_route_database(file.bytes);
    if (stop() || !database.ok()) return out;
    const auto track = signalling::route_track(*network, database);
    const auto stations = signalling::derive_stations(track, *network, database);
    std::map<std::uint32_t, scene::ObjectId> of_item;
    for (const auto& [item, one] : scene.by_item) of_item.emplace(item, one.object);
    const auto& items = network->database().items;
    for (const auto& station : stations.stations) {
        std::map<std::string, std::vector<const signalling::RouteTrack::Signal*>> named;
        for (const auto& signal : track.signals)
            if (!signal.name.empty() && !signal.items.empty()
                && std::any_of(station.area.begin(), station.area.end(),
                               [&](const auto& a) { return a.piece == signal.piece && signal.offset >= a.from - 0.5 && signal.offset <= a.to + 0.5; }))
                named[signal.name].push_back(&signal);
        for (const auto& [name, signals] : named) {
            if (signals.size() < 2) continue;
            std::vector<scene::ObjectId> objects;
            for (const auto* signal : signals)
                if (const auto it = of_item.find(signal->items.front()); it != of_item.end() && std::find(objects.begin(), objects.end(), it->second) == objects.end())
                    objects.push_back(it->second);
            if (objects.size() == 1) continue; // a mast named both ways
            glm::dvec3 at{};
            if (const auto item = signals.back()->items.front(); item < items.size()) at = metres(items[item].tile_x, items[item].tile_z, items[item].x, items[item].y, items[item].z);
            out.push_back({.kind = TrackBuildIssueKind::signal_unit, .message = "%s signals called \"%s\" at the station %s",
                           .arguments = {std::to_string(signals.size()), name, station.name}, .position = at, .objects = std::move(objects)});
        }
    }
    return out;
}

} // namespace openrts::project

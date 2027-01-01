// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "consist_look.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <utility>

#include <openrts/assets/car_model.hpp>
#include <openrts/core/hash.hpp>

namespace openrts::viewer {

namespace {

[[nodiscard]] std::string lower(std::string text) {
    for (auto& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

} // namespace

std::string consist_file_stamp(const core::Vfs& vfs, const core::VirtualPath& path) {
    if (path.empty()) return {};
    const auto origin = vfs.origin(path);
    if (!origin) return {};
    std::error_code error;
    const auto written = std::filesystem::last_write_time(origin->location, error);
    return path.key() + ":" + std::to_string(origin->size) + ":" + (error ? std::string("0") : std::to_string(written.time_since_epoch().count()));
}

std::string consist_folder_stamp(const core::Vfs& vfs, const core::VirtualPath& folder) {
    std::string all;
    std::map<std::filesystem::path, std::string> archives; // an archive's time is asked for once
    const auto written = [](const std::filesystem::path& file) {
        std::error_code error;
        const auto time = std::filesystem::last_write_time(file, error);
        return error ? std::string("0") : std::to_string(time.time_since_epoch().count());
    };
    // The files' times of a folder on the disk, read in one pass over it:
    // asked for by its own name a file is opened, and a folder of rolling
    // stock holds up to ten thousand.
    using Name = std::filesystem::path::string_type;
    std::map<Name, std::unordered_map<Name, std::string>> read;
    const auto in_its_folder = [&](const std::filesystem::path& file) {
        const auto on_disk = file.parent_path();
        auto it = read.find(on_disk.native());
        if (it == read.end()) {
            it = read.emplace(on_disk.native(), std::unordered_map<Name, std::string>{}).first;
            std::error_code error;
            for (std::filesystem::directory_iterator at(on_disk, error), end; !error && at != end; at.increment(error)) {
                std::error_code none;
                if (const auto time = at->last_write_time(none); !none) it->second.emplace(at->path().filename().native(), std::to_string(time.time_since_epoch().count()));
            }
        }
        const auto found = it->second.find(file.filename().native());
        return found != it->second.end() ? found->second : written(file);
    };
    for (const auto& entry : vfs.list(folder)) {
        if (entry.directory) continue;
        const auto origin = vfs.origin(entry.path);
        if (!origin) continue;
        std::string time;
        if (origin->archive) {
            auto it = archives.find(origin->location);
            if (it == archives.end()) it = archives.emplace(origin->location, written(origin->location)).first;
            time = it->second;
        } else {
            time = in_its_folder(origin->location);
        }
        all += entry.path.key() + ":" + std::to_string(origin->size) + ":" + time + "|";
    }
    return all.empty() ? std::string() : std::to_string(core::hash64(all));
}

ConsistCarLook consist_read_look(const core::Vfs& vfs, const std::string& folder, const std::string& name, const bool engine,
                                 const std::string* companion, const core::VirtualPath& route) {
    ConsistCarLook look;
    const auto path = formats::wagon_path(folder, name, engine);
    if (path.empty() || !vfs.exists(path)) return look;
    look.definition = companion ? formats::load_wagon(vfs, folder, name, engine, {}, *companion) : formats::load_wagon(vfs, folder, name, engine);
    if (!look.definition.ok()) return look;
    look.read = true;
    if (!look.definition.shape.empty()) {
        if (auto shape = core::VirtualPath::parse("TRAINS/TRAINSET/" + folder + "/" + look.definition.shape)) {
            look.named = *shape;
            if (vfs.exists(*shape)) look.shape = *shape;
        }
    }
    look.own_freight = assets::freight_model_path(vfs, folder, look.definition.freight_shape);
    for (const auto& point : look.definition.attached) look.attached.push_back(assets::car_model_path(vfs, folder, point.model, route));
    if (!look.shape.str().empty()) look.details = formats::load_exterior_details(vfs, formats::shape_description(vfs, look.shape));
    const float width = look.definition.width >= 1.0f ? look.definition.width : consist_stand_in_width;
    const float height = look.definition.height >= 1.0f ? look.definition.height : consist_stand_in_height;
    look.box_low = {-0.5f * width, 0.0f, -0.5f * look.definition.length};
    look.box_high = {0.5f * width, height, 0.5f * look.definition.length};
    return look;
}

void consist_fit_look(ConsistCarLook& look, const assets::Model& rig, const std::function<std::optional<formats::ShapeWheel>(std::size_t node)>& wheel) {
    look.fitted = true;
    look.rest.clear(); // fitted again when its model was made again
    look.parts.clear();
    const auto count = rig.nodes.size();
    const auto parent_of = [&](const std::size_t m) { return m < rig.parents.size() ? rig.parents[m] : -1; };
    const auto summed = [&](std::size_t m, const int value) {
        float sum = 0.0f;
        for (std::size_t guard = 0; m < count && guard <= count; ++guard) {
            sum += rig.nodes[m].values[value];
            const auto parent = parent_of(m);
            if (parent < 0) break;
            m = static_cast<std::size_t>(parent);
        }
        return sum;
    };
    const auto under = [&](std::size_t m, const std::size_t top) {
        for (std::size_t guard = 0; m < count && guard <= count; ++guard) {
            if (m == top) return true;
            const auto parent = parent_of(m);
            if (parent < 0) return false;
            m = static_cast<std::size_t>(parent);
        }
        return false;
    };
    const auto keys_of = [&](const std::size_t m) -> std::optional<float> {
        std::optional<float> last;
        for (const auto& animation : rig.animations) {
            for (const auto& node : animation.nodes) {
                if (node.matrix_index != static_cast<std::int32_t>(m) || (node.positions.empty() && node.rotations.empty())) continue;
                float here = 0.0f;
                for (const auto& key : node.positions) here = (std::max)(here, static_cast<float>(key.frame));
                for (const auto& key : node.rotations) here = (std::max)(here, static_cast<float>(key.frame));
                last = (std::max)(last.value_or(0.0f), here);
            }
        }
        return last;
    };
    const auto node_named = [&](const std::string& name) -> std::optional<std::size_t> {
        const auto wanted = lower(name);
        for (std::size_t m = 0; m < count; ++m)
            if (lower(rig.nodes[m].name) == wanted) return m;
        return std::nullopt;
    };
    std::set<std::int32_t> posed; // nodes something here or the game's motion places

    // The lift from the first node of each WHEELS* name (the nearest
    // level's) that is a wheel (formats::rail_wheel), the wheel's radius the
    // file's or the drawn one's.
    std::vector<std::string> wheel_names;
    std::optional<float> lowest_axle, lowest_any;
    std::size_t axle_node = count;
    for (std::size_t m = 0; m < count; ++m) {
        const auto name = lower(rig.nodes[m].name);
        if (name.starts_with("wheels")) {
            posed.insert(static_cast<std::int32_t>(m));
            const float y = summed(m, 10);
            lowest_any = lowest_any ? (std::min)(*lowest_any, y) : y;
            if (std::find(wheel_names.begin(), wheel_names.end(), name) == wheel_names.end()) {
                wheel_names.push_back(name);
                const auto drawn = wheel ? wheel(m) : std::nullopt;
                if ((!drawn || formats::rail_wheel(*drawn)) && (!lowest_axle || y < *lowest_axle)) {
                    lowest_axle = y;
                    axle_node = m;
                }
            }
        } else if (name.starts_with("bogie")) {
            posed.insert(static_cast<std::int32_t>(m));
        } else if (name.starts_with("pantograph")) {
            // Down; one the engine never raises (ExcludePantograph) stays as modelled.
            std::size_t end = name.size();
            if (end > 0 && (name[end - 1] == 'a' || name[end - 1] == 'b')) --end;
            std::size_t start = end;
            while (start > 0 && name[start - 1] >= '0' && name[start - 1] <= '9') --start;
            const int number = start < end ? std::atoi(name.substr(start, end - start).c_str()) : 1;
            const bool named = start < end && number >= 1 && number <= 8;
            posed.insert(static_cast<std::int32_t>(m));
            if (named && look.definition.engine && (look.definition.engine->exclude_pantographs & (1u << (number - 1))) != 0) continue;
            if (keys_of(m)) look.rest.push_back({.matrix = static_cast<std::int32_t>(m), .frame = 0.0f});
        }
    }
    if (!lowest_axle) lowest_axle = lowest_any;
    float radius = look.definition.wheel_radius;
    if (const auto drawn = axle_node < count && wheel ? wheel(axle_node) : std::nullopt) {
        if (const auto on_rails = formats::rail_radius(*drawn, radius); on_rails.drawn) radius = on_rails.radius;
    }
    if (lowest_axle && radius > 0.05f) look.lift = std::clamp(consist_rail_top - (*lowest_axle - radius), 0.1f, 0.5f);

    // The .sd's objects: no chocks under a car in the picture; the hoses,
    // end cocks and cables by the end's state; the doors shut. An object
    // with a shape of its own (a chock, a tail disc) is not drawn.
    for (std::size_t k = 0; k < look.details.wagon_objects.size(); ++k) {
        const auto& object = look.details.wagon_objects[k];
        if (!object.shape.empty()) continue;
        const bool chock = object.kind == "draga" || object.kind == "dragb";
        ConsistEndPart part{.object = k};
        if (!chock) {
            using Kind = ConsistEndPart::Kind;
            static constexpr std::pair<std::string_view, Kind> names[] = {{"brakepipe", Kind::hose}, {"chargingpipe", Kind::hose}, {"epbrake", Kind::hose},
                                                                          {"endvalve", Kind::cock},  {"smecable", Kind::cable},    {"hvcable", Kind::cable},
                                                                          {"couplinglock", Kind::other}};
            bool known = object.kind == "handbrake";
            for (const auto& [name, kind] : names) {
                if (object.kind.size() == name.size() + 1 && object.kind.starts_with(name) && (object.kind.back() == 'a' || object.kind.back() == 'b')) {
                    part.kind = kind;
                    part.shape_front = object.kind.back() == 'a';
                    known = true;
                }
            }
            if (!known) continue;
        } else if (!object.first_state_invisible) {
            continue;
        }
        for (const auto& name : object.nodes) {
            const auto top = node_named(name);
            if (!top) continue;
            for (std::size_t c = 0; c < count; ++c) {
                if (!under(c, *top)) continue;
                posed.insert(static_cast<std::int32_t>(c));
                if (chock) {
                    look.rest.push_back({.matrix = static_cast<std::int32_t>(c), .hidden = true});
                } else {
                    part.nodes.push_back(static_cast<std::int32_t>(c));
                    part.last_frame = (std::max)(part.last_frame, keys_of(c).value_or(0.0f));
                }
            }
        }
        if (!chock && !part.nodes.empty()) look.parts.push_back(std::move(part));
    }
    for (const auto& door : look.details.door_details) {
        const auto node = node_named(door.name);
        if (!node || !posed.insert(static_cast<std::int32_t>(*node)).second) continue;
        if (keys_of(*node)) look.rest.push_back({.matrix = static_cast<std::int32_t>(*node), .frame = 0.0f});
    }
    // A keyed node nothing moves, off its first frame at rest: at that frame.
    if (!rig.animations.empty()) {
        for (const auto& node : rig.animations.front().nodes) {
            const auto m = node.matrix_index;
            if (m < 0 || static_cast<std::size_t>(m) >= count || (node.positions.empty() && node.rotations.empty()) || posed.contains(m)) continue;
            const auto at_zero = assets::animate_node(rig, 0, static_cast<std::size_t>(m), 0.0f);
            const auto& rest = rig.nodes[static_cast<std::size_t>(m)].values;
            bool off = false;
            for (int v = 0; v < 12; ++v) off = off || std::abs(at_zero.values[v] - rest[v]) > 1e-3f;
            if (off) look.rest.push_back({.matrix = m, .frame = 0.0f});
        }
    }
}

std::vector<renderer::NodeAdjustment> consist_adjustments(const ConsistCarLook& look, const bool free_a, const bool free_b) {
    auto adjustments = look.rest;
    for (const auto& part : look.parts) {
        const bool free_end = part.shape_front ? free_a : free_b;
        // A hose 1 hangs apart, an end cock 1 is shut: at a free end; a
        // cable 1 is joined: none in a cold train.
        const std::uint32_t state = (part.kind == ConsistEndPart::Kind::hose || part.kind == ConsistEndPart::Kind::cock) && free_end ? 1u : 0u;
        const auto shown = look.details.wagon_objects[part.object].state_frame(state, part.last_frame);
        for (const auto node : part.nodes) {
            if (shown) adjustments.push_back({.matrix = node, .frame = *shown});
            else adjustments.push_back({.matrix = node, .hidden = true});
        }
    }
    return adjustments;
}

} // namespace openrts::viewer

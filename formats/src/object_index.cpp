// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/formats/object_index.hpp>

#include <algorithm>
#include <cstdlib>
#include <utility>

#include "text_tree.hpp"

namespace openrts::formats {
namespace {

using detail::TextNode;

[[nodiscard]] std::uint32_t uint_value(const TextNode* node) {
    if (!node || node->values.empty()) return 0;
    return static_cast<std::uint32_t>(std::strtoul(node->values[0].c_str(), nullptr, 10));
}
[[nodiscard]] std::string text_value(const TextNode* node) {
    if (!node || node->values.empty()) return {};
    std::string out = node->values[0];
    for (std::size_t i = 1; i < node->values.size(); ++i) out += " " + node->values[i];
    return out;
}

// A retarder's blocks (RTS 0x4EC194): BrakeForceRange, InitialState,
// Points, Sound.
[[nodiscard]] RetarderDescription read_description(const TextNode& node) {
    RetarderDescription out;
    if (const auto* range = node.child("brakeforcerange"); range && range->values.size() >= 2) {
        out.force_range = std::array<float, 2>{static_cast<float>(range->number(0)), static_cast<float>(range->number(1))};
    }
    if (const auto* initial = node.child("initialstate"); initial && !initial->values.empty()) {
        out.initial_state = static_cast<float>(initial->number(0));
    }
    if (const auto* points = node.child("points")) {
        std::vector<RetarderPoint> list;
        for (const auto& p : points->children) {
            if (p.name != "point" || p.values.size() < 6) continue;
            list.push_back({.x = static_cast<float>(p.number(0)),
                            .y = static_cast<float>(p.number(1)),
                            .z = static_cast<float>(p.number(2)),
                            .max_y = static_cast<float>(p.number(3)),
                            .radius = static_cast<float>(p.number(4)),
                            .decline = static_cast<float>(p.number(5)),
                            .animated = p.child("animation") != nullptr});
        }
        out.points = std::move(list);
    }
    if (const auto* sound = node.child("sound"); sound && !sound->values.empty()) out.sound = sound->values[0];
    return out;
}

[[nodiscard]] const TextNode* find(const TextNode& root, const std::string_view name) {
    if (const auto* node = root.child(name)) return node;
    for (const auto& child : root.children) {
        if (const auto* node = child.child(name)) return node;
    }
    return nullptr;
}

[[nodiscard]] const TextNode* find_deep(const TextNode& node, const std::string_view name) {
    for (const auto& child : node.children) {
        if (child.name == name) return &child;
        if (const auto* found = find_deep(child, name)) return found;
    }
    return nullptr;
}

// One description over another, block by block (RTS 0x4ED400): a range
// replaces the range, points the points (each at this block's setting), a
// sound the sound; an InitialState sets every point.
struct Merged {
    float min_force{}, max_force{};
    std::vector<RetarderPoint> points;
    std::vector<float> initial;
    std::string sound;
    bool any = false;
};

void merge(Merged& into, const RetarderDescription& from) {
    into.any = true;
    if (from.force_range) {
        into.min_force = (*from.force_range)[0];
        into.max_force = (*from.force_range)[1];
    }
    if (from.points) {
        into.points = *from.points;
        into.initial.assign(into.points.size(), from.initial_state.value_or(0.0f));
    }
    if (from.sound) into.sound = *from.sound;
    if (from.initial_state) into.initial.assign(into.points.size(), *from.initial_state);
}

// `<route>/<name><extension>`, else the only file of the folder with it.
[[nodiscard]] std::optional<core::VirtualPath> route_file(const core::Vfs& vfs, const core::VirtualPath& route,
                                                         const std::vector<std::string>& names, const std::string_view extension) {
    for (const auto& name : names) {
        if (name.empty()) continue;
        if (const auto candidate = route.resolve(name + std::string(extension)); candidate && vfs.exists(*candidate)) return candidate;
    }
    std::optional<core::VirtualPath> found;
    for (const auto& entry : vfs.list(route)) {
        if (entry.directory) continue;
        const auto name = detail::lower_ascii(entry.path.filename());
        if (name.size() > extension.size() && name.ends_with(extension)) {
            if (found) return std::nullopt; // more than one: none is the route's
            found = entry.path;
        }
    }
    return found;
}

} // namespace

ObjectIndex parse_object_index(const std::string_view bytes) {
    ObjectIndex out;
    auto text = detail::decode_text(bytes, out.error);
    if (!text) return out;
    TextNode root;
    if (!detail::read_text_tree(*text, root)) return out; // an empty index (SIMRTS header alone)
    if (const auto* list = find(root, "globalobjecttypes")) {
        for (const auto& node : list->children) {
            if (node.name != "objecttype") continue;
            GlobalObjectType t;
            t.id = uint_value(node.child("id"));
            t.type = uint_value(node.child("type"));
            t.name = text_value(node.child("name"));
            t.filename = text_value(node.child("filename"));
            if (const auto* d = node.child("objdescr"); d && t.type == object_type_retarder) t.retarder = read_description(*d);
            // RTS keeps a type only with an id (0x4DBBFC).
            if (t.id != 0) out.types.push_back(std::move(t));
        }
    }
    if (const auto* list = find(root, "globalobjectrefs")) {
        for (const auto& node : list->children) {
            if (node.name != "ref") continue;
            GlobalObjectRef r;
            r.id = uint_value(node.child("id"));
            r.object_type = uint_value(node.child("objtype"));
            r.uid = uint_value(node.child("objuid"));
            if (const auto* p = node.child("position"); p && p->values.size() >= 5) {
                r.position = RoutePosition{.tile_x = std::atoi(p->values[0].c_str()),
                                           .tile_z = std::atoi(p->values[1].c_str()),
                                           .x = p->number(2),
                                           .y = p->number(3),
                                           .z = p->number(4)};
            }
            if (const auto* q = node.child("qdirection"); q && q->values.size() >= 4) {
                for (std::size_t i = 0; i < 4; ++i) r.rotation[i] = static_cast<float>(q->number(i));
            }
            r.name = text_value(node.child("name"));
            r.filename = text_value(node.child("filename"));
            if (const auto* d = node.child("objdescr")) r.retarder = read_description(*d);
            // RTS keeps a ref with an id, a type id and its type (0x4DBDF8).
            if (r.id != 0 && r.object_type != 0) out.refs.push_back(std::move(r));
        }
    }
    return out;
}

std::optional<RetarderDescription> parse_shape_retarder(const std::string_view bytes) {
    std::string error;
    auto text = detail::decode_text(bytes, error);
    if (!text) return std::nullopt;
    TextNode root;
    if (!detail::read_text_tree(*text, root)) return std::nullopt;
    const auto* node = find_deep(root, "esd_retarder");
    if (!node) return std::nullopt;
    return read_description(*node);
}

RouteRetarders load_route_retarders(const core::Vfs& vfs, const core::VirtualPath& route) {
    RouteRetarders out;
    const auto definition = load_route_definition(vfs, route);
    const auto file = route_file(vfs, route, {definition.ok() ? definition.route_id : std::string(), std::string(route.filename())},
                                 ".objectindex");
    if (!file) return out;
    std::string error;
    const auto bytes = vfs.read(*file, &error);
    if (!bytes) {
        out.error = error;
        return out;
    }
    const auto index = parse_object_index(*bytes);
    if (!index.ok()) {
        out.error = std::string(file->filename()) + ": " + index.error;
        return out;
    }
    out.has_file = true;

    // A shape's .sd, the route's SHAPES first, then GLOBAL's (RTS 0x4ED08C),
    // read once.
    std::vector<std::pair<std::string, std::optional<RetarderDescription>>> shapes;
    const auto shape_retarder = [&](const std::string& shape) -> const std::optional<RetarderDescription>& {
        const auto key = detail::lower_ascii(shape);
        for (const auto& [name, description] : shapes)
            if (name == key) return description;
        std::optional<RetarderDescription> found;
        for (const auto& where : {route.resolve("SHAPES/" + shape + "d"), core::VirtualPath::parse("GLOBAL/SHAPES/" + shape + "d")}) {
            if (!where || !vfs.exists(*where)) continue;
            if (const auto sd = vfs.read(*where)) found = parse_shape_retarder(*sd);
            break;
        }
        shapes.emplace_back(key, std::move(found));
        return shapes.back().second;
    };

    for (const auto& ref : index.refs) {
        const auto type = std::find_if(index.types.begin(), index.types.end(), [&](const auto& t) { return t.id == ref.object_type; });
        if (type == index.types.end() || type->type != object_type_retarder) continue;
        Merged merged;
        if (!ref.filename.empty()) {
            if (const auto& own = shape_retarder(ref.filename)) merge(merged, *own);
        }
        if (!type->filename.empty()) {
            if (const auto& shared = shape_retarder(type->filename)) merge(merged, *shared);
        }
        if (type->retarder) merge(merged, *type->retarder);
        if (ref.retarder) merge(merged, *ref.retarder);
        if (!merged.any || merged.points.empty()) continue;
        out.retarders.push_back(RouteRetarder{.id = ref.id,
                                              .name = ref.name.empty() ? type->name : ref.name,
                                              .shape = ref.filename.empty() ? type->filename : ref.filename,
                                              .position = ref.position,
                                              .rotation = ref.rotation,
                                              .min_force = merged.min_force,
                                              .max_force = merged.max_force,
                                              .points = std::move(merged.points),
                                              .initial = std::move(merged.initial),
                                              .sound = std::move(merged.sound)});
    }
    return out;
}

} // namespace openrts::formats

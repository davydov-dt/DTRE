// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "missing_models.hpp"

#include <algorithm>
#include <cctype>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

#include <openrts/assets/content_resolver.hpp>
#include <openrts/assets/route_content.hpp>
#include <openrts/core/core.hpp>
#include <openrts/core/load_budget.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/formats/shape_binary.hpp>
#include <openrts/formats/shape_file.hpp>

#include "ui_text.hpp"
#include "viewer_state.hpp"

namespace openrts::viewer {
namespace {

[[nodiscard]] std::string lower(std::string text) {
    for (auto& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

// An object that is drawn from a shape file of its own (the route streamer's
// instance_of): transfers, forests and dynamic track are made by openRTS,
// car spawners have none.
[[nodiscard]] bool own_shape(const formats::WorldObjectPlacement& object) {
    switch (object.kind) {
    case formats::WorldObjectKind::transfer:
    case formats::WorldObjectKind::forest:
    case formats::WorldObjectKind::dynamic_track:
    case formats::WorldObjectKind::car_spawner:
        return false;
    default:
        return !object.shape_file.empty();
    }
}

struct Missing {
    std::string name; // as the first world file names it
    std::vector<formats::RoutePosition> places;
    std::vector<std::uint32_t> uids;
};

// A path as Explorer shows it (ROUTES\Sosnovo\SHAPES\x.s).
[[nodiscard]] std::string shown(const core::VirtualPath& path) {
    auto text = path.str();
    std::replace(text.begin(), text.end(), '/', '\\');
    return text;
}

// At most this many objects of one model listed by place.
constexpr std::size_t places_listed = 40;

[[nodiscard]] std::filesystem::path list_file(const std::string& route_name) {
    return user_data_directory() / core::utf8_path("missing_models_" + route_name + ".txt");
}

void check(const std::shared_ptr<const core::Vfs>& vfs, const core::VirtualPath& route, const std::atomic<bool>& stop) {
    const std::string route_name(route.filename());
    const assets::ContentResolver resolver(vfs);
    const assets::AssetContext here{.route_name = route_name};
    const auto content = assets::RouteContent::open(*vfs, route);
    const auto tiles = content->world_tiles();
    std::map<std::string, bool> found; // a model's name (lower case): found for this route
    std::map<std::string, Missing> missing;
    std::size_t objects = 0;
    auto tile = tiles.begin();
    while (tile != tiles.end()) {
        if (stop) return;
        // A few tiles a slot: the world's own loading goes between.
        const core::LoadSlot slot;
        for (int n = 0; n < 16 && tile != tiles.end(); ++n, ++tile) {
            for (const auto& object : content->read_world_tile(tile->second).objects) {
                if (!own_shape(object)) continue;
                const auto name = core::path_text(object.shape_file);
                const auto [at, fresh] = found.try_emplace(lower(name), false);
                if (fresh) at->second = resolver.resolve(assets::AssetKind::shape, name, here).found();
                if (at->second) continue;
                auto& entry = missing[at->first];
                if (entry.name.empty()) entry.name = name;
                entry.places.push_back(object.position);
                entry.uids.push_back(object.uid);
                ++objects;
            }
        }
    }
    const auto file = list_file(route_name);
    std::error_code error;
    if (missing.empty()) {
        std::filesystem::remove(file, error);
        return;
    }
    // The other installed routes, where a model carried from one may lie.
    std::vector<std::string> routes;
    if (const auto all = core::VirtualPath::parse("ROUTES")) {
        for (const auto& entry : vfs->list(*all)) {
            const std::string name(entry.path.filename());
            if (entry.directory && lower(name) != lower(route_name)) routes.push_back(name);
        }
    }
    std::sort(routes.begin(), routes.end());
    std::ofstream out(file, std::ios::trunc);
    if (!out) {
        std::cout << trf("models check: the list was not written: %s", core::path_text(file).c_str()) << std::endl;
        return;
    }
    out << trf("Route %s: objects whose model is found nowhere: %zu (models: %zu).", route_name.c_str(), objects, missing.size()) << '\n';
    out << tr("Neither RTS nor openRTS draws such an object. Copy its model (.s and .sd) into the route's SHAPES folder and the "
              "model's textures into its TEXTURES folder.")
        << '\n';
    for (const auto& [_, entry] : missing) {
        if (stop) return;
        out << '\n' << trf("%s: objects: %zu", entry.name.c_str(), entry.places.size()) << '\n';
        // The installed routes that have it, and the textures it needs from the first.
        std::vector<std::pair<std::string, core::VirtualPath>> copies; // the route, its file
        for (const auto& other : routes) {
            const auto there = resolver.resolve(assets::AssetKind::shape, entry.name, {.route_name = other});
            const auto folder = core::VirtualPath::parse("ROUTES/" + other);
            if (there.found() && folder && there.resolved_path->is_within(*folder)) copies.emplace_back(other, *there.resolved_path);
        }
        if (copies.empty()) out << tr("  found in no installed route") << '\n';
        for (const auto& [_, copy] : copies) out << trf("  found in: %s", shown(copy).c_str()) << '\n';
        if (!copies.empty()) {
            const auto& [from, copy] = copies.front();
            const auto body = formats::load_binary_shape_body(*vfs, copy);
            if (body.ok()) {
                std::string lacking;
                for (const auto& image : formats::extract_image_filenames_from_binary_shape(*body.body).filenames) {
                    const auto texture = core::path_text(image.filename());
                    if (texture.empty() || resolver.resolve(assets::AssetKind::texture, texture, here).found()) continue;
                    const auto there = resolver.resolve(assets::AssetKind::texture, texture, {.route_name = from});
                    if (!lacking.empty()) lacking += ", ";
                    lacking += there.found() ? trf("%s (in %s)", texture.c_str(), shown(*there.resolved_path).c_str())
                                             : trf("%s (nowhere)", texture.c_str());
                }
                if (!lacking.empty()) out << trf("  textures the route lacks: %s", lacking.c_str()) << '\n';
            }
        }
        for (std::size_t i = 0; i < entry.places.size() && i < places_listed; ++i) {
            const auto& p = entry.places[i];
            out << trf("  tile %d %d, UiD %u, x %.1f y %.1f z %.1f", p.tile_x, p.tile_z, entry.uids[i], p.x, p.y, p.z) << '\n';
        }
        if (entry.places.size() > places_listed) out << trf("  ... and %zu more", entry.places.size() - places_listed) << '\n';
    }
    out.close();
    std::cout << trf("route %s: objects without a model: %zu (models: %zu); the list: %s", route_name.c_str(), objects, missing.size(),
                     core::path_text(file).c_str())
              << std::endl;
}

} // namespace

MissingModels::MissingModels(std::shared_ptr<const core::Vfs> vfs, core::VirtualPath route)
    : stop_(std::make_shared<std::atomic<bool>>(false)) {
    job_ = std::async(std::launch::async, [vfs = std::move(vfs), route = std::move(route), stop = stop_] {
        try {
            check(vfs, route, *stop);
        } catch (const std::exception& e) {
            std::cout << trf("models check: %s", e.what()) << std::endl;
        } catch (...) {
            std::cout << tr("models check: an exception of an unknown type") << std::endl;
        }
    });
}

MissingModels::~MissingModels() {
    *stop_ = true;
    if (job_.valid()) job_.wait();
}

} // namespace openrts::viewer

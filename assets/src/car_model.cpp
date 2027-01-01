// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/assets/car_model.hpp>

#include <openrts/assets/model_loader.hpp>

#include <string>

namespace openrts::assets {

core::VirtualPath freight_model_path(const core::Vfs& vfs, const std::string_view folder, const std::string_view name) {
    if (name.empty()) return {};
    for (const std::string& base : {"TRAINS/TRAINSET/" + std::string(folder) + "/", std::string("TRAINS/OBJECTS/"), std::string("GLOBAL/SHAPES/")})
        if (auto path = core::VirtualPath::parse(base + std::string(name)); path && exists(vfs, *path)) return *path;
    return {};
}

core::VirtualPath car_model_path(const core::Vfs& vfs, const std::string_view folder, const std::string_view name, const core::VirtualPath& route) {
    if (name.empty()) return {};
    if (auto path = freight_model_path(vfs, folder, name); !path.empty()) return path;
    if (!route.empty())
        for (const std::string& base : {std::string("SHAPES/"), std::string()})
            if (auto path = route.resolve(base + std::string(name)); path && exists(vfs, *path)) return *path;
    if (name.find_first_of("/\\") == std::string_view::npos) return {};
    const auto path = core::VirtualPath::parse(name);
    return path && exists(vfs, *path) ? *path : core::VirtualPath{};
}

} // namespace openrts::assets

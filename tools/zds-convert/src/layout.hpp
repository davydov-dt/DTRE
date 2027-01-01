// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A ZDSimulator route laid out: its two main tracks as lines, its side
// tracks off them by ZDS's rules (formats/zds_route.hpp), its
// signals and stations in place; and a scheme of it (SVG) to check by eye.

#include <array>
#include <filesystem>
#include <string>
#include <vector>

#include <glm/vec3.hpp>

#include <openrts/formats/zds_route.hpp>

namespace openrts::zds {

struct LaidBranch {
    int track{};          // 0: off track 1, 1: off track 2
    std::size_t index{};  // in the route's branch list of that track
    std::string comment;
    std::vector<glm::dvec3> points;
    bool over_other_main = false; // somewhere on the other main track (ZDS's -7.47: running on the wrong line)
};

struct PlacedSignal {
    glm::dvec3 at{};
    glm::dvec3 facing{}; // the way its trains run
    std::string liter, type;
    int track{};
    bool on_branch = false;
};

struct PlacedStation {
    glm::dvec3 at{};
    std::string name;
};

struct Layout {
    std::array<std::vector<glm::dvec3>, 2> mains;   // element starts and the last end
    std::array<std::vector<double>, 2> along;       // the distance along the route at each of them, m
    std::vector<LaidBranch> branches;
    std::vector<PlacedSignal> signals;
    std::vector<PlacedStation> stations;
    std::array<double, 2> length{};
};

[[nodiscard]] Layout lay_out(const formats::ZdsRoute& route);

// The scheme: main tracks, side tracks, signals with their liters, stations.
// ZDS's x across and y along drawn as the map's x and up.
bool write_scheme(const Layout& layout, const std::filesystem::path& file, const std::string& title);

// Every line and mark as text (for checks and tests).
bool write_dump(const Layout& layout, const std::filesystem::path& file);

} // namespace openrts::zds

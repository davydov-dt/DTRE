// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Where the motionless people of a platform stand (docs/passengers.md, the
// crowd at each client): a person is a function of the platform's seed and
// their number, so every client of a game has the same people at the same
// places and nobody sends them. What the platform is, is found by the
// surfaces beside the track, not taken on trust from the route's markers:
// nobody where no level surface over the rails is found.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string_view>
#include <vector>

#include <glm/vec3.hpp>

namespace openrts::viewer {

// How many people stand on the platforms (graphics settings, platform_people).
enum class PeopleAmount : std::uint8_t { none = 0, few = 1, many = 2 };

// The platform's stretch of track, in metres round it (y up): the rail
// heads' middle, a point a metre along.
struct PlatformLine {
    std::uint64_t seed = 0;
    std::vector<glm::vec3> axis;
};

// The world round it, asked at points of the same space.
struct PlatformGround {
    // The highest level surface at (x, z) from `low` to `high`; the terrain is none.
    std::function<std::optional<float>(float x, float z, float low, float high)> surface;
    // Whether anything stands between two points.
    std::function<bool(const glm::vec3& a, const glm::vec3& b)> between;
    // How far another track's axis is (in the plan; large: none near).
    std::function<float(float x, float z)> other_track;
};

struct StandingPerson {
    glm::vec3 at{0.0f};   // the soles
    float heading = 0.0f; // where they look, as a train's (0: +z, a quarter: +x)
    std::uint32_t number = 0;
    std::uint64_t looks = 0; // who they are: figure and colours by it
};

// A platform's edge along the line, found by its surface.
struct PlatformEdge {
    static constexpr float step = 2.0f; // m between the places
    struct Place {
        bool found = false;
        float from_axis = 0.0f; // the edge, m
        float top = 0.0f;       // the surface there
        float depth = 0.0f;     // how far it goes on level
    };
    std::vector<Place> left, right; // left: of who goes along the line
    [[nodiscard]] bool any() const noexcept;
};
[[nodiscard]] PlatformEdge find_platform_edge(const PlatformLine& line, const PlatformGround& ground);

// The number of people wanted on a platform of `length` metres.
[[nodiscard]] std::size_t people_wanted(PeopleAmount amount, float length) noexcept;

// The people, the first `people_wanted(few)` of them the same with either
// amount. Fewer than wanted when there is no room for them.
[[nodiscard]] std::vector<StandingPerson> stand_people(const PlatformLine& line, const PlatformGround& ground, PeopleAmount amount);

// The seed of a platform: the route's folder name (any case) and its marker.
[[nodiscard]] std::uint64_t platform_seed(std::string_view route, std::uint32_t marker) noexcept;

} // namespace openrts::viewer

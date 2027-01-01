// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// openRTS's own figures of people (packs/people, made by tools/people): the
// driver other players are seen as and the people of the platforms
// (docs/passengers.md). A figure is one file, GLOBAL/OPENRTS/PEOPLE/
// <name>.figure: a few distance levels of a mesh, each with a picture of
// paint numbers, the sets of colours those paints may have, the bones that
// hold it and its clips (docs/animation.md). It is drawn as a model like any
// other, asked of load_model_asset by a path that names the set of colours:
//
//     GLOBAL/OPENRTS/PEOPLE/<name>.<colours>.person
//
// What plays its clips is a graph beside it, <graph>.animgraph.json5.
// Its origin is on the ground between the feet, its front +z, metres.

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <glm/vec3.hpp>

#include <openrts/assets/model.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/core/virtual_path.hpp>

namespace openrts::renderer {

inline constexpr std::string_view people_folder = "GLOBAL/OPENRTS/PEOPLE";

// Until how far each of a figure's levels is drawn, m, the finest first.
// Farther than the last a person is some ten pixels high: nobody draws them.
inline constexpr float person_level_distances[] = {13.0f, 42.0f, 300.0f};

struct PersonFigure {
    static constexpr std::size_t paints = 16;

    struct Level {
        std::uint32_t side = 0;                // of its picture, texels
        std::vector<float> uv;                 // 2 a corner
        std::vector<float> places;             // 3 a corner, in the pose it was made in
        std::vector<float> normals;            // the same
        std::vector<assets::Influence> bones;  // which bones each goes with; empty: none hold it
        std::vector<std::uint16_t> indices;    // 3 a triangle, counter-clockwise from outside
        std::string picture;                   // a PNG: the paints, the second one's share, the tone
    };

    std::string name;
    glm::vec3 eye{0.0f};   // where the eyes are
    std::string graph;     // the graph that plays its clips, no folder nor extension
    std::shared_ptr<const anim::Rig> rig; // its bones and clips; none in a file of before them (version 1)
    std::uint32_t colour_sets = 0;
    std::vector<std::uint8_t> colours; // sRGB, 3 x paints a set
    std::vector<Level> levels;
    std::string error;

    [[nodiscard]] bool ok() const noexcept { return error.empty() && !levels.empty(); }
};

// The figure as its file has it (the bytes checked: a broken one says what
// is wrong). Kept a while: its sets of colours are asked for one after another.
[[nodiscard]] PersonFigure parse_person_figure(std::string_view bytes);
[[nodiscard]] std::shared_ptr<const PersonFigure> load_person_figure(const core::Vfs& vfs, std::string_view name);

// The model's path (no file is there).
[[nodiscard]] core::VirtualPath person_path(std::string_view name, std::uint32_t colours = 0);

// Who stands on the platforms: the pack's people.json5.
struct PlatformPerson {
    std::string figure;
    std::uint32_t colours = 1; // its sets
    bool winter = false, spring = false, summer = false, autumn = false;
};
struct PlatformPeople {
    std::vector<PlatformPerson> people;
    std::string error; // empty also without the pack: then no people either
};
[[nodiscard]] PlatformPeople load_platform_people(const core::Vfs& vfs);

} // namespace openrts::renderer

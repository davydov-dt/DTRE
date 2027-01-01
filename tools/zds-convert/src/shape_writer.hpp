// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A ZDS model (.dmd) as an MSTS text shape (.s, UTF-16) and its .sd, as RTS
// and openRTS read them (laid out as RTS's own text shapes, e.g. Kuban_RTS's
// rozklad.s): ZDS's axes (x right, y along, z up) to MSTS's (x, y up, z
// along), a mirror, so each triangle's corners go the other way round to
// keep its front; v as it is (ZDS counts it from the image's top as MSTS
// does: 1 - v put Kyiv-Pas's signs upside down); one image, one primitive;
// normals flat, or smooth across edges under 60 degrees.

#include <filesystem>
#include <string>

#include <glm/vec3.hpp>

#include <vector>

#include <openrts/formats/shape_description.hpp>
#include <openrts/formats/zds_scenery.hpp>

#include "textures.hpp"

namespace openrts::zds {

struct ShapeOptions {
    std::string image;   // the texture's ACE name (in the route's TEXTURES), empty: none
    TextureAlpha alpha = TextureAlpha::opaque;
    bool translucent = false; // blended (glass), else a clear part is cut out
    bool smooth = false;
    bool night = false;  // a NIGHT variant of the image (ESD_Alternative_Texture 256)
    bool snow = false;   // a SNOW (winter) one (1; with the night's 257)
    // The model's v counts from the image's bottom (zds_v_from_bottom: a
    // BMP's), else from its top as MSTS's (a TGA's).
    bool v_from_bottom = false;
    // Its lamps (ESD_LightSources in the .sd; lamps.hpp).
    std::vector<formats::ShapeLight> lights;
    double distance = 2000.0; // drawn up to, m
    // The .s packed (zlib, as RTS packs its files; openRTS only), else
    // UTF-16 text as RTS's own text shapes (some ten times larger).
    bool packed = true;
};

struct WrittenShape {
    glm::dvec3 low{}, high{}; // its box, MSTS axes
    std::size_t vertices{}, triangles{};
    std::string error;
    [[nodiscard]] bool ok() const noexcept { return error.empty(); }
};

// Writes <folder>/<name>.s and <name>.sd.
[[nodiscard]] WrittenShape write_shape(const formats::ZdsModel& model, const ShapeOptions& options, const std::filesystem::path& folder,
                                       const std::string& name);

} // namespace openrts::zds

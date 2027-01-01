// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/formats/shape_description.hpp>

namespace openrts::formats {

struct ShapeModel;

// openRTS's own changes to a shape, kept beside it in a mod as
// `<shape file>.openrts` (the inspector writes them; RTS never reads them,
// and the shape itself is left as it is). Text, MSTS-like:
//
//   OpenRTSShapeOverride ( 1
//       PrimState ( 12 Image ( "platform.ace" ) LightMaterial ( -5 ) )
//   )
//
// PrimState: the primitive state's index in the shape, the name of its
// texture's image (a check: a shape replaced since no longer matches) and
// what to change: LightMaterial, MSTS's light material (-5 normal, -6 / -7
// shiny, -8 FullBright, -9 circumference, -11 half bright, -12 dark shade).
// NightTextures ( 0 ): the whole shape keeps its day textures at night (its
// TEXTURES\NIGHT ones have the lamps' light painted in: it looked lit up at
// night, testers), whatever the setting "Night textures of the models".
// LightSources ( n LightSource ( ... ) ... ): the shape's lamps in place of
// its .sd's ESD_LightSources, in the same syntax (the inspector's lamps).
// Pickup ( TotalSpeed ( f ) PointSpeeds ( n f ... ) ): a pickup shape's rate
// as a whole and each of its PickupPoints' own, in PickupCapacity's rate
// units (docs/cargo.md, "Several points"; formats::PickupDescription's
// total_speed and point_speeds).
// Display ( "name" Image ( "file.ace" ) Document ( "file.rml" ) ... ): a
// display drawn by RmlUi over the primitives with that image (a train's
// destination board, a cab's screen; docs/train-displays.md): Size ( w h )
// its pixels (else 512 x 256), Rate ( n ) its redraws a second at most,
// Samples ( 1 | 4 ) its edges' smoothing, Glow ( 0 ) lit by the scene (else
// its own light), Font ( "file.ttf" ) fonts it uses, Value ( "key" "start" )
// its own variables, which a DLL sets (include/openrts/dllhost/openrts_ts.h).
// Placed without touching the shape: Rect ( x y w h ) a part of the image in
// its pixels (RectUV ( u v w h ) in 0..1 of it), the rest of the image as
// painted; or Plane ( x y z x y z x y z ) (or Plane ( TopLeft ( x y z )
// TopRight ( .. ) BottomRight ( .. ) ), as a cab's .sd gives a SCREEN) a
// plane of its own by its corners in the shape's metres, Matrix ( "name" )
// the shape's node it moves with, Offset ( m ) how far it is lifted towards
// the eye over the face under it. Script ( "file.luau" ) draws on it with
// commands (surface.DrawRect ...), over the document, which may be left out.
struct ShapeOverride {
    struct PrimState {
        std::uint32_t index{};
        std::string image; // the image's file name, lower case; empty: not checked
        std::optional<std::int32_t> light_material;
    };
    struct Pickup {
        std::optional<float> total_speed;
        std::vector<float> point_speeds;
    };
    struct Display {
        std::string name;     // DLLs address it by it (case not minded)
        std::string image;    // the image it is drawn over, the file name in lower case
        std::string document; // the RML file, from the shape's folder (none: drawn by its script or its DLL alone)
        std::string script;   // a Luau file drawing on it (function Draw(display)), from the shape's folder
        std::uint32_t width = 0, height = 0; // pixels; 0: 512 x 256
        float rate = 30.0f;                  // redraws a second at most
        std::uint32_t samples = 4;           // 1 or 4
        bool glow = true;                    // its own light (unlit), else lit as the texture
        std::vector<std::string> fonts;      // from the shape's folder
        std::vector<std::pair<std::string, std::string>> values; // its own variables and their start values
        // A part of the image: x, y, width, height in the image's pixels
        // (rect_uv: in 0..1 of the image); none: all of it.
        std::optional<std::array<float, 4>> rect;
        bool rect_uv = false;
        // A plane of its own instead of an image: the top left, top right and
        // bottom right corners (x y z each) in the shape's coordinates, m.
        std::optional<std::array<float, 9>> plane;
        std::string matrix;    // the shape's node the plane moves with; empty: the shape itself
        float offset = 0.001f; // m the plane is lifted towards the eye
        [[nodiscard]] bool placed_on_plane() const noexcept { return plane.has_value(); }
    };
    std::vector<PrimState> prim_states;
    std::optional<bool> night_textures; // false: the day's textures at night too
    std::optional<std::vector<ShapeLight>> lights; // its lamps in place of the .sd's
    std::optional<Pickup> pickup;                  // over its .sd's ESD_Pickup_Object
    std::vector<Display> displays;                 // drawn by RmlUi

    [[nodiscard]] bool empty() const noexcept {
        return prim_states.empty() && !night_textures && !lights && !pickup && displays.empty();
    }
    [[nodiscard]] const PrimState* find(std::uint32_t index) const noexcept;
    // Sets, or with no change left removes, primitive state `index`'s entry.
    void set_light_material(std::uint32_t index, std::string image, std::optional<std::int32_t> light_material);
};

[[nodiscard]] ShapeOverride parse_shape_override(std::string_view text);
[[nodiscard]] std::string write_shape_override(const ShapeOverride& data);

// The image file name primitive state `index` of `model` draws (lower case,
// no folder), empty without one.
[[nodiscard]] std::string primitive_image(const ShapeModel& model, std::uint32_t index);

// Applies `data` to `model`: a primitive state with a new light material
// gets a vertex state of its own (a copy of its own with that material), so
// the others sharing it keep theirs. An entry whose image no longer matches
// is skipped. Returns the light material each primitive state had before
// (-5 for one without a vertex state).
std::vector<std::int32_t> apply_shape_override(ShapeModel& model, const ShapeOverride& data);

} // namespace openrts::formats

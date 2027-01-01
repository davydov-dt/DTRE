// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// SCREEN displays of a 3-D cab (КЛУБ, САВПЭ, ИТП ...): RTS draws their
// sub-objects as textured quads on the screen's plane, from the .sd and the
// states, values and texts a DLL writes (RTS 0x46B668, frames 0x52AAD4;
// docs/reverse/cab-screens.md). This lays them out; the renderer draws them.

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <openrts/core/vfs.hpp>
#include <openrts/dllhost/protocol.hpp>
#include <openrts/formats/cab_description.hpp>

#include "screen_glow.hpp"
#include "screen_glyphs.hpp"

namespace openrts::viewer {

struct ScreenVertex {
    glm::vec3 position{};              // cab shape coordinates (or scene, once placed)
    glm::vec2 uv{};
    std::uint32_t colour = 0xFFFFFFFFu; // RGBA8, 0xAABBGGRR
    glm::vec2 local{};                  // on its screen: 0..1 across and down
};

// Triangles with one texture, on one screen.
struct ScreenBatch {
    core::VirtualPath texture;
    bool blend = true; // BlendATex / AddATex (RTS enables blending for shaders 3, 4, 6, 7)
    std::vector<ScreenVertex> vertices;
    std::uint32_t screen{}; // its screen in the build's ScreenPlane list (0 without one)
    std::shared_ptr<const ScreenImage> image{}; // made here, drawn in the texture's place (set_glow); null: the texture
};

// A screen drawn: its corners (cab shape coordinates, or scene once placed).
struct ScreenPlane {
    glm::vec3 top_left{}, top_right{}, bottom_right{};
};

// Where the eye goes to read a screen of the cab from up close, and the way
// it looks there (cab shape coordinates). TME's InsideThreeDimCamera: the
// screen fills about two thirds of the frame, its distance clamped so the
// near plane of the cab does not cut it and the eye does not leave the cab.
struct ScreenFocus {
    glm::vec3 eye{};
    glm::vec3 forward{};
    float distance = 0.0f; // the eye's, m, from the screen's plane
};

// The focus on `plane` for an eye at `eye` (cab shape coordinates), with the
// frame's vertical field of view (radians) and aspect: the plane's centre,
// `forward` into it, the eye `distance` off it on the side `eye` is. Nothing
// for a degenerate plane or frame.
[[nodiscard]] std::optional<ScreenFocus> cab_screen_focus(const ScreenPlane& plane, const glm::vec3& eye,
                                                         float vertical_fov, float aspect);
// A screen texture's colour at (u, v) as RTS samples it at the image's top
// level (0x44150C: every texture GL_REPEAT, linear): the four texels about
// the point mixed, wrapped across the image's edges. Straight RGBA, 0..1;
// `rgba` width x height texels, RGBA8. An object whose UV is one point
// (u0 = u1, v0 = v1) gets this colour over all its quad: at the corner (UV
// 0 0 0 0) the mix of the image's four corners, a quarter each. The
// renderer's screen sampler repeats so (renderer/src/screen_quads.cpp).
[[nodiscard]] inline std::array<float, 4> screen_texel(const std::uint8_t* rgba, const std::uint32_t width, const std::uint32_t height,
                                                       const float u, const float v) {
    std::array<float, 4> out{};
    if (!rgba || width == 0 || height == 0 || !std::isfinite(u) || !std::isfinite(v)) return out;
    const float x = u * static_cast<float>(width) - 0.5f, y = v * static_cast<float>(height) - 0.5f;
    const float fx = std::floor(x), fy = std::floor(y);
    const float tx = x - fx, ty = y - fy;
    const auto wrap = [](const float i, const std::uint32_t n) {
        auto k = static_cast<std::int64_t>(std::fmod(static_cast<double>(i), static_cast<double>(n)));
        if (k < 0) k += n;
        return static_cast<std::size_t>(k) % n;
    };
    const std::size_t x0 = wrap(fx, width), x1 = wrap(fx + 1.0f, width);
    const std::size_t y0 = wrap(fy, height), y1 = wrap(fy + 1.0f, height);
    const std::size_t texels[4] = {y0 * width + x0, y0 * width + x1, y1 * width + x0, y1 * width + x1};
    const float weights[4] = {(1.0f - tx) * (1.0f - ty), tx * (1.0f - ty), (1.0f - tx) * ty, tx * ty};
    for (int k = 0; k < 4; ++k)
        for (int c = 0; c < 4; ++c) out[static_cast<std::size_t>(c)] += static_cast<float>(rgba[texels[k] * 4 + static_cast<std::size_t>(c)]) / 255.0f * weights[k];
    return out;
}

class CabScreens {
public:
    // `cab_file`: the cab shape; texture names are relative to its folder.
    // `vfs`: where a label's font image is read when the label shows a
    // character the font lacks (screen_glyphs.hpp); null: none read.
    CabScreens(const formats::CabDescription& cab, const core::VirtualPath& cab_file, const core::Vfs* vfs = nullptr);

    [[nodiscard]] bool empty() const noexcept { return screens_.empty(); }
    // openRTS: the texts of display `id` in a vacuum fluorescent display's
    // blue-green with its glow (screen_glow.hpp) instead of their font's own
    // colour; what else it shows, and the other displays, as the cab has
    // them. None (and a font that cannot be read): all as the cab has it.
    void set_glow(const std::optional<std::uint32_t> id) noexcept { glow_ = id; }
    // `state`: the DLL's output for the cab's car; null: the .sd's initial
    // states. `elapsed` drives blinking and the smoothed arrows and bars.
    // `blinked_off`: by display index, the display is in the hidden half of
    // its DisplayFade blink (RTS 0x525DB0); null: none.
    // `planes`: each screen drawn appended, its batches' `screen` its index
    // there (the supersampled screens draw each into an image of its own).
    void build(const dllhost::CarOutput* state, float elapsed, std::vector<ScreenBatch>& out,
               const std::vector<bool>* blinked_off = nullptr, std::vector<ScreenPlane>* planes = nullptr);
    // The labels with a text at the last build(): what the DLL wrote, whether
    // the label was shown and how many of its characters the alphabet had
    // (for the log: a text the DLL never wrote, or one drawn only in part).
    struct LabelSeen {
        std::uint32_t display{};
        std::size_t object{};
        std::u16string text;
        bool shown = false;
        std::size_t chars{}, drawn{};
    };
    [[nodiscard]] const std::vector<LabelSeen>& labels_seen() const noexcept { return labels_seen_; }
    // The sub-object a click on a screen works (RTS 0x417114 -> 0x46DAEC,
    // docs/reverse/cab-screens.md, "Clicks"): the ray (cab shape
    // coordinates) meets a screen of a display with a Radius within
    // `reach`; of its FRAME, LINK, LABEL and BAR objects with a State >= 0
    // and a texture, the last in the file whose Activation (else its area as
    // drawn) has the point. The display's own State does not matter: a
    // screen the DLL keeps dark still takes clicks (the ЧМЭ3эко's «ВКЛ БИ»).
    struct Picked {
        std::uint32_t display{}; // the display whose objects these are (a ReferenceScreen's source)
        std::size_t object{};    // in its objects
        std::int32_t id{};       // the object's ID: 0 none (the DLL hears nothing)
        float distance{};
        // Whether the click changes it (the host's rule, Host::screen_click):
        // not DISABLED, not a LINK, not dragged, with frames. One that does
        // nothing (a lit overlay over a keypad: the ЭП20's БЛОК, testers
        // 2026-12-08) leaves the click to the cab's controls under it.
        bool works{};
    };
    [[nodiscard]] std::optional<Picked> pick(const dllhost::CarOutput* state, const glm::vec3& origin, const glm::vec3& direction,
                                             float reach) const;

private:
    struct Object {
        std::vector<core::VirtualPath> textures;
        std::array<float, 4> area{}, uv{}; // as the frames last left them (RTS keeps them in the object)
        std::array<float, 4> dll_area{};   // the DLL's Area last seen
        std::uint32_t texture{};           // CurrentTex
        float frame{};                     // ARROW / BAR: the value shown, moving to Value
        float blink_clock{};
        float level = 1.0f;                // its SubFade: 1 shown, 0 hidden
        bool primed = false;
    };
    struct Screen {
        std::size_t display{};             // in the description's displays
        glm::vec3 top_left{}, top_right{}, bottom_right{};
        const formats::CabScreen* source{}; // its own objects, or the ReferenceScreen's
        std::vector<Object> objects;
        float level = 1.0f;                // its DisplayFade: 1 shown, 0 hidden
        bool primed = false;
    };
    // How a label draws `c` (glyph_pieces): what the alphabet lists as it is,
    // characters with a stand-in looked up on the font image.
    const std::vector<GlyphPiece>& glyph(const formats::ScreenObject& def, const core::VirtualPath& texture, float u0, float v0,
                                         char32_t c);
    [[nodiscard]] const GlyphImage* font(const core::VirtualPath& texture);
    // The label's font as it glows; null: none made.
    [[nodiscard]] const GlowFont* glow_of(const formats::ScreenObject& def, const core::VirtualPath& texture, float u0, float v0);

    const formats::CabDescription* cab_;
    const core::Vfs* vfs_ = nullptr;
    std::vector<Screen> screens_;
    std::vector<LabelSeen> labels_seen_;
    // Font images by texture, read the first time a label needs one; null: unreadable.
    std::unordered_map<std::string, std::shared_ptr<const GlyphImage>> fonts_;
    // The stand-ins worked out: by label, texture, its UV corner and character.
    std::map<std::tuple<const void*, std::string, float, float, char32_t>, std::vector<GlyphPiece>> glyphs_;
    std::vector<GlyphPiece> one_glyph_;
    std::optional<std::uint32_t> glow_; // the display whose texts glow
    // The glowing fonts by what they were made of (glow_name), and by the
    // label, its texture and its UV corner. Null: none could be made.
    std::unordered_map<std::string, std::shared_ptr<const GlowFont>> glows_;
    std::map<std::tuple<const void*, std::string, float, float>, std::shared_ptr<const GlowFont>> label_glows_;
};

} // namespace openrts::viewer

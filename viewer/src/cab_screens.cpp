// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "cab_screens.hpp"

#include <algorithm>
#include <cmath>
#include <string_view>

#include <glm/geometric.hpp>

#include <openrts/assets/texture.hpp>
#include <openrts/formats/ace_file.hpp>

namespace openrts::viewer {
namespace {

using formats::ScreenObject;
using formats::ScreenObjectType;

constexpr float pi = 3.14159265358979f;

struct Rect {
    float x0{}, y0{}, x1{}, y1{};
};

// The object's state this frame: the DLL's, or the .sd's.
struct Live {
    std::int32_t state{};
    float value{};
    float blink = -1.0f;
    float fade = -1.0f;
    const std::array<float, 4>* area = nullptr; // the DLL's Area
    std::u16string_view text;
};

[[nodiscard]] std::uint32_t rgba(const std::uint32_t argb) {
    const std::uint32_t a = argb >> 24, r = (argb >> 16) & 0xFFu, g = (argb >> 8) & 0xFFu, b = argb & 0xFFu;
    return a << 24 | b << 16 | g << 8 | r;
}

[[nodiscard]] bool blended(const std::uint32_t shader) { return shader == 3 || shader == 4 || shader == 6 || shader == 7; }

[[nodiscard]] glm::vec3 vec(const std::array<float, 3>& v) { return {v[0], v[1], v[2]}; }

// RTS 0x51CD88: the level ramps to 1 while on and to 0 while not, over `time`
// seconds; without a time, or on the first frame, it snaps.
void step_fade(float& level, const bool on, const float time, const float elapsed, const bool snap) {
    if (snap || !(time > 0.0f) || !std::isfinite(time)) {
        level = on ? 1.0f : 0.0f;
        return;
    }
    const float step = elapsed / time;
    level = std::clamp(level + (on ? step : -step), 0.0f, 1.0f);
}

[[nodiscard]] std::uint32_t faded(const std::uint32_t colour, const float level) {
    const auto alpha =
        static_cast<std::uint32_t>(static_cast<float>(colour >> 24) * std::clamp(level, 0.0f, 1.0f) + 0.5f);
    return (colour & 0x00FFFFFFu) | (alpha << 24);
}

class Emitter {
public:
    Emitter(std::vector<ScreenBatch>& out, const glm::vec3& tl, const glm::vec3& tr, const glm::vec3& br, const std::uint32_t screen)
        : out_(out), first_(out.size()), origin_(tl), across_(tr - tl), down_(br - tr), screen_(screen) {}

    void use(const core::VirtualPath& texture, const bool blend, const std::uint32_t colour,
             const std::shared_ptr<const ScreenImage>& image = nullptr) {
        colour_ = colour;
        // A batch of this screen's only: each screen may become an image of its own.
        if (out_.size() > first_ && out_.back().texture == texture && out_.back().blend == blend && out_.back().image == image) return;
        out_.push_back({texture, blend, {}, screen_, image});
    }
    [[nodiscard]] glm::vec3 at(const float u, const float v) const { return origin_ + across_ * u + down_ * v; }
    void vertex(const float x, const float y, const float u, const float v) {
        out_.back().vertices.push_back({at(x, y), {u, v}, colour_, {x, y}});
    }
    // Screen rect r with texture rect t (x0 y0 x1 y1 each).
    void quad(const Rect& r, const Rect& t) {
        vertex(r.x0, r.y0, t.x0, t.y0);
        vertex(r.x0, r.y1, t.x0, t.y1);
        vertex(r.x1, r.y1, t.x1, t.y1);
        vertex(r.x0, r.y0, t.x0, t.y0);
        vertex(r.x1, r.y1, t.x1, t.y1);
        vertex(r.x1, r.y0, t.x1, t.y0);
    }
    // The part of it on the screen: light past its edge is not seen. A screen
    // turned about by its objects' parent (the САВПЭ of the ЭД4М's cab: 1 1 0 0)
    // has its rects from the far edge to the near one.
    void quad_within(Rect r, Rect t) {
        if (r.x1 < r.x0) std::swap(r.x0, r.x1), std::swap(t.x0, t.x1);
        if (r.y1 < r.y0) std::swap(r.y0, r.y1), std::swap(t.y0, t.y1);
        const auto cut = [](float& a, float& b, float& from, float& to) {
            const float per = (to - from) / (b - a);
            if (a < 0.0f) from -= a * per, a = 0.0f;
            if (b > 1.0f) to -= (b - 1.0f) * per, b = 1.0f;
        };
        if (!(r.x1 > r.x0 && r.y1 > r.y0) || r.x1 <= 0.0f || r.y1 <= 0.0f || r.x0 >= 1.0f || r.y0 >= 1.0f) return;
        cut(r.x0, r.x1, t.x0, t.x1);
        cut(r.y0, r.y1, t.y0, t.y1);
        quad(r, t);
    }
    // Four corners (screen, texture) in order.
    void quad(const glm::vec2 (&p)[4], const glm::vec2 (&t)[4]) {
        const int order[6] = {0, 1, 2, 0, 2, 3};
        for (const int i : order) vertex(p[i].x, p[i].y, t[i].x, t[i].y);
    }

private:
    std::vector<ScreenBatch>& out_;
    std::size_t first_; // this screen's batches start here
    glm::vec3 origin_, across_, down_;
    std::uint32_t screen_;
    std::uint32_t colour_ = 0xFFFFFFFFu;
};

// RTS 0x52AAD4: the frame the state (or, PRECISE, the value) picks sets the
// area, activation, UV and texture; between two frames a PRECISE value blends.
void apply_frames(const ScreenObject& def, const Live& live, std::array<float, 4>& area, std::array<float, 4>& uv,
                  std::uint32_t& texture) {
    const auto n = static_cast<std::int32_t>(def.frames.size());
    if (n == 0) return;
    std::int32_t state = live.state;
    const bool precise = (def.flags & formats::screen_precise) != 0;
    if (precise) state = static_cast<std::int32_t>(live.value);
    const float whole = std::trunc(live.value);
    const formats::ScreenFrame* frame = nullptr;
    if (!precise || whole == live.value || live.value < 0.0f || n - 1 <= state) {
        if (state >= 0 && state < n) {
            frame = &def.frames[static_cast<std::size_t>(state)];
            if (frame->has & 1) area = frame->area;
        }
    } else if (state >= 0) {
        frame = &def.frames[static_cast<std::size_t>(state)];
        const auto& next = def.frames[static_cast<std::size_t>(state + 1)];
        const float t = live.value - whole;
        if ((frame->has & 1) && (next.has & 1)) {
            for (int k = 0; k < 4; ++k) area[k] = frame->area[k] * (1.0f - t) + next.area[k] * t;
        }
    }
    if (frame) {
        if (frame->has & 4) uv = frame->uv;
        if (frame->has & 8) texture = frame->texture;
    }
}

// Where a label's glyphs are on its texture, their cells from (u0, v0) on.
[[nodiscard]] GlyphGrid grid_of(const ScreenObject& def, const float u0, const float v0) {
    return {.alphabet = def.alphabet,
            .per_row = def.chars_per_row,
            .origin_u = u0,
            .origin_v = v0,
            .width = def.char_width[1],
            .height = def.char_height[1],
            .step_u = def.char_width[1] + def.char_spacing[1],
            .step_v = def.char_height[1] + def.line_spacing[1]};
}

// sub_46B5D4: characters of the line starting at `at` (past the line break there).
[[nodiscard]] int line_length(std::u16string_view text, std::size_t at) {
    int n = 0;
    const std::size_t start = at;
    while (at < text.size()) {
        const char16_t c = text[at];
        if (c == u'\r' || c == u'\n') {
            if (at == 0) return 0;
            if ((text[start] != u'\r' || at > start + 1) && at != start) return n;
            ++at;
        } else {
            if (c == 0) return n;
            ++n;
            ++at;
        }
    }
    return n;
}

// SECTOR outline point for an angle (degrees, 0 up, clockwise), 0..1 in the area.
[[nodiscard]] glm::vec2 sector_point(const std::uint32_t shape, const float degrees) {
    if (shape == 0) {
        const float a = degrees * pi / 180.0f;
        return {std::sin(a) * 0.5f + 0.5f, 0.5f - std::cos(a) * 0.5f};
    }
    float x = std::fmod(degrees, 360.0f);
    if (x > 180.0f) x -= 360.0f;
    else if (x < -180.0f) x += 360.0f;
    const float k = 1.0f / 90.0f;
    if (x >= -135.0f && x <= -45.0f) return {0.0f, (-x - 45.0f) * k};
    if (x >= -45.0f && x <= 45.0f) return {(x + 45.0f) * k, 0.0f};
    if (x >= 45.0f && x <= 135.0f) return {1.0f, (x - 45.0f) * k};
    if (x >= 135.0f) return {(180.0f - x + 45.0f) * k, 1.0f};
    return {(-x - 135.0f) * k, 1.0f};
}

} // namespace

CabScreens::CabScreens(const formats::CabDescription& cab, const core::VirtualPath& cab_file, const core::Vfs* vfs)
    : cab_(&cab), vfs_(vfs) {
    const auto folder = cab_file.parent();
    for (std::size_t d = 0; d < cab.displays.size(); ++d) {
        const auto& display = cab.displays[d];
        if (display.type != formats::CabDisplayType::screen || !display.screen.present) continue;
        Screen s;
        s.display = d;
        s.top_left = vec(display.screen.top_left);
        s.top_right = vec(display.screen.top_right);
        s.bottom_right = vec(display.screen.bottom_right);
        s.source = &display.screen;
        if (display.screen.reference_screen >= 0) {
            s.source = nullptr;
            for (const auto& other : cab.displays) {
                if (other.id == static_cast<std::uint32_t>(display.screen.reference_screen) && other.screen.present &&
                    other.screen.reference_screen < 0)
                    s.source = &other.screen;
            }
            if (!s.source) continue;
        }
        for (const auto& def : s.source->objects) {
            Object o;
            for (const auto& name : def.textures) {
                if (auto path = folder.resolve(name)) o.textures.push_back(*path);
            }
            o.area = def.area;
            o.uv = def.uv;
            o.dll_area = def.area;
            if (def.type == ScreenObjectType::arrow || def.type == ScreenObjectType::bar)
                o.frame = (std::min)(0.0f, def.range[0]);
            s.objects.push_back(std::move(o));
        }
        screens_.push_back(std::move(s));
    }
}

const std::vector<GlyphPiece>& CabScreens::glyph(const formats::ScreenObject& def, const core::VirtualPath& texture, const float u0,
                                                 const float v0, const char32_t c) {
    const std::string file(texture.key());
    auto key = std::make_tuple(static_cast<const void*>(&def), file, u0, v0, c);
    if (const auto it = glyphs_.find(key); it != glyphs_.end()) return it->second;
    return glyphs_.emplace(std::move(key), glyph_pieces(c, grid_of(def, u0, v0), font(texture))).first->second;
}

const GlyphImage* CabScreens::font(const core::VirtualPath& texture) {
    std::string file(texture.key());
    if (const auto it = fonts_.find(file); it != fonts_.end()) return it->second.get();
    std::shared_ptr<const GlyphImage> image;
    if (vfs_) {
        const auto decoded = assets::load_texture_image(*vfs_, texture);
        if (decoded.ok())
            image = std::make_shared<const GlyphImage>(glyph_image(decoded.image->width, decoded.image->height, decoded.image->pixels));
    }
    return fonts_.emplace(std::move(file), std::move(image)).first->second.get();
}

const GlowFont* CabScreens::glow_of(const formats::ScreenObject& def, const core::VirtualPath& texture, const float u0, const float v0) {
    const std::string file(texture.key());
    auto key = std::make_tuple(static_cast<const void*>(&def), file, u0, v0);
    if (const auto it = label_glows_.find(key); it != label_glows_.end()) return it->second.get();
    // The labels of a screen share a font: made once.
    const auto grid = grid_of(def, u0, v0);
    auto name = glow_name(grid, file);
    auto made = glows_.find(name);
    if (made == glows_.end()) {
        std::shared_ptr<const GlowFont> glow;
        if (const auto* image = font(texture)) {
            if (auto one = glow_font(grid, *image, file)) glow = std::make_shared<const GlowFont>(std::move(*one));
        }
        made = glows_.emplace(std::move(name), std::move(glow)).first;
    }
    return label_glows_.emplace(std::move(key), made->second).first->second.get();
}

void CabScreens::build(const dllhost::CarOutput* state, const float elapsed, std::vector<ScreenBatch>& out,
                       const std::vector<bool>* blinked_off, std::vector<ScreenPlane>* planes) {
    labels_seen_.clear();
    for (auto& screen : screens_) {
        const auto& display = cab_->displays[screen.display];
        // The display itself: State 0 hides it (SetDisplayState), over its
        // DisplayFade's time.
        const std::uint32_t display_state = state && display.id < state->displays.size() ? state->displays[display.id].state
                                                                                         : display.initial_state;
        step_fade(screen.level, display_state != 0, display.fade, elapsed, !screen.primed);
        screen.primed = true;
        if (screen.level <= 0.0f) continue;
        if (blinked_off && screen.display < blinked_off->size() && (*blinked_off)[screen.display]) continue;
        // A ReferenceScreen shows the other display's objects, as they are.
        std::uint32_t source_id = display.id;
        if (display.screen.reference_screen >= 0) source_id = static_cast<std::uint32_t>(display.screen.reference_screen);
        const dllhost::ScreenOutput* live_screen = nullptr;
        if (state) {
            for (const auto& s : state->screens)
                if (s.display == source_id) live_screen = &s;
        }
        const auto& defs = screen.source->objects;
        const auto n = defs.size();
        std::vector<Live> live(n);
        for (std::size_t k = 0; k < n; ++k) {
            const auto& def = defs[k];
            auto& l = live[k];
            if (live_screen && k < live_screen->objects.size()) {
                const auto& o = live_screen->objects[k];
                l.state = o.state;
                l.value = o.value;
                l.blink = o.fade[2];
                l.fade = o.fade[1];
                l.area = reinterpret_cast<const std::array<float, 4>*>(o.area);
                if (k < live_screen->texts.size()) l.text = live_screen->texts[k];
            } else {
                l.state = def.initial_state;
                l.value = def.type == ScreenObjectType::arrow || def.type == ScreenObjectType::bar ||
                                  def.type == ScreenObjectType::sector
                    ? (std::min)(0.0f, def.range[0])
                    : 0.0f;
                l.blink = def.blink;
                l.fade = def.fade;
            }
        }
        // The DLL moved an object (SetScreenArea): that is its area now.
        for (std::size_t k = 0; k < n; ++k) {
            auto& o = screen.objects[k];
            if (live[k].area && *live[k].area != o.dll_area) {
                o.dll_area = *live[k].area;
                o.area = o.dll_area;
            }
        }
        // Areas: relative to the parent's (ParentSub), after the frames.
        std::vector<Rect> rects(n);
        std::vector<std::uint8_t> done(n, 0);
        auto rect_of = [&](auto&& self, std::size_t k, int depth) -> Rect {
            auto& o = screen.objects[k];
            const auto& def = defs[k];
            if (!done[k]) {
                apply_frames(def, live[k], o.area, o.uv, o.texture);
                done[k] = 1;
            }
            Rect r{o.area[0], o.area[1], o.area[2], o.area[3]};
            if (def.parent >= 0 && static_cast<std::size_t>(def.parent) < n && static_cast<std::size_t>(def.parent) != k &&
                depth < 16) {
                const Rect p = self(self, static_cast<std::size_t>(def.parent), depth + 1);
                const float w = p.x1 - p.x0, h = p.y1 - p.y0;
                r = {p.x0 + w * o.area[0], p.y0 + h * o.area[1], p.x0 + w * o.area[2], p.y0 + h * o.area[3]};
            }
            return r;
        };
        // RTS 0x52B054: hidden while any parent's State is negative.
        auto parent_hidden = [&](std::size_t k) {
            for (int depth = 0; depth < 16; ++depth) {
                const auto parent = defs[k].parent;
                if (parent < 0 || static_cast<std::size_t>(parent) >= n || static_cast<std::size_t>(parent) == k) return false;
                k = static_cast<std::size_t>(parent);
                if (live[k].state < 0) return true;
            }
            return false;
        };

        std::uint32_t plane = 0;
        if (planes) {
            plane = static_cast<std::uint32_t>(planes->size());
            planes->push_back({screen.top_left, screen.top_right, screen.bottom_right});
        }
        Emitter emit(out, screen.top_left, screen.top_right, screen.bottom_right, plane);
        // Texts that glow (set_glow): the light of all of them first, their
        // dots over it, before the next object that is not such a text.
        std::vector<ScreenBatch> lit;
        Emitter dots(lit, screen.top_left, screen.top_right, screen.bottom_right, plane);
        const auto draw_lit = [&] {
            for (auto& batch : lit) out.push_back(std::move(batch));
            lit.clear();
        };
        for (std::size_t k = 0; k < n; ++k) {
            const auto& def = defs[k];
            auto& o = screen.objects[k];
            const auto& l = live[k];
            const bool label_text = def.type == ScreenObjectType::label && !l.text.empty();
            const bool shown = !(l.state < 0 || parent_hidden(k));
            if (label_text) labels_seen_.push_back({.display = display.id, .object = k, .text = std::u16string(l.text), .shown = shown});
            // The sub-object's own SubFade: shown or hidden, over its time.
            step_fade(o.level, shown, l.fade, elapsed, !o.primed);
            o.primed = true;
            if (o.level <= 0.0f) continue;
            const Rect r = rect_of(rect_of, k, 0);
            if (o.texture >= o.textures.size()) continue;
            // SubFade blink: shown the first half of each 2 * blink seconds.
            if (l.blink > 0.0f) {
                o.blink_clock += elapsed;
                if (o.blink_clock >= l.blink * 2.0f) o.blink_clock = std::fmod(o.blink_clock, l.blink * 2.0f);
                if (o.blink_clock > l.blink) continue;
            }
            const float level = o.level * screen.level;
            const std::uint32_t colour =
                faded((def.flags & formats::screen_has_colour) ? rgba(def.colour) : 0xFFFFFFFFu, level);
            const Rect t{o.uv[0], o.uv[1], o.uv[2], o.uv[3]};
            const GlowFont* glow = nullptr;
            if (label_text && glow_ && *glow_ == source_id) glow = glow_of(def, o.textures[o.texture], t.x0, t.y0);
            if (glow) {
                // Their own colour; the label's may still make them fainter.
                const std::uint32_t faint = colour | 0x00FFFFFFu;
                emit.use(o.textures[o.texture], true, faint, glow->halo);
                dots.use(o.textures[o.texture], true, faint, glow->dots);
            } else {
                if (def.type != ScreenObjectType::label || label_text) draw_lit();
                emit.use(o.textures[o.texture], blended(def.shader) || level < 0.999f, colour);
            }
            switch (def.type) {
            case ScreenObjectType::frame:
                emit.quad(r, t);
                break;
            case ScreenObjectType::arrow: {
                // The needle turns about Center by (first - value) * second /
                // (first - min) degrees, the value moving at AnimTime.
                float shown = l.value;
                if (def.anim_time != 0.0f) {
                    const float step = def.range[3] * elapsed / def.anim_time;
                    if (l.value > o.frame) o.frame = (std::min)(o.frame + step, l.value);
                    else if (l.value < o.frame) o.frame = (std::max)(o.frame - step, l.value);
                    shown = o.frame;
                }
                shown = std::clamp(shown, def.range[0], def.range[1]);
                const float span = def.range[2] - def.range[0];
                const float degrees = span != 0.0f ? (def.range[2] - shown) * def.range[3] / span : 0.0f;
                const float a = -degrees * pi / 180.0f;
                const float c = std::cos(a), s = std::sin(a);
                const glm::vec2 centre{def.center[0], def.center[1]};
                // RTS (0x46B668) turns it in the screen's metres: the corners
                // times Width and Height, then glRotatef. Turned in the 0..1
                // units, a needle on a screen wider than high was sheared
                // and its round hub went oval (the EP2D's speedometer).
                const float width = glm::length(screen.top_right - screen.top_left);
                const float height = glm::length(screen.bottom_right - screen.top_right);
                const float sx = width > 0.0f ? width : 1.0f, sy = height > 0.0f ? height : 1.0f;
                auto turn = [&](float x, float y) {
                    const glm::vec2 d{(x - centre.x) * sx, (y - centre.y) * sy};
                    return centre + glm::vec2{(d.x * c - d.y * s) / sx, (d.x * s + d.y * c) / sy};
                };
                const glm::vec2 p[4] = {turn(r.x0, r.y0), turn(r.x0, r.y1), turn(r.x1, r.y1), turn(r.x1, r.y0)};
                const glm::vec2 uv[4] = {{t.x0, t.y0}, {t.x0, t.y1}, {t.x1, t.y1}, {t.x1, t.y0}};
                emit.quad(p, uv);
                break;
            }
            case ScreenObjectType::label: {
                if (def.char_width[1] == 0.0f || def.chars_per_row == 0 || l.text.empty()) break;
                glm::vec2 scale{1.0f, 1.0f};
                if (def.parent >= 0 && static_cast<std::size_t>(def.parent) < n) {
                    const Rect p = rect_of(rect_of, static_cast<std::size_t>(def.parent), 1);
                    scale = {p.x1 - p.x0, p.y1 - p.y0};
                }
                const std::u16string_view text = l.text.substr(0, (std::min<std::size_t>)(l.text.size(), def.max_length));
                std::size_t count = 0;
                int lines = 1;
                while (count < text.size() && text[count]) {
                    if (text[count] == u'\n') ++lines;
                    ++count;
                }
                if (count == 0) break;
                // The glyphs of a character: its own as RTS draws them, else
                // a stand-in (openRTS, screen_glyphs.hpp).
                const auto pieces_of = [&](const char16_t c) -> const std::vector<GlyphPiece>& {
                    const auto code = static_cast<char32_t>(c);
                    if (glyph_has_stand_in(code)) return glyph(def, o.textures[o.texture], t.x0, t.y0, code);
                    one_glyph_.clear();
                    if (const auto found = def.alphabet.find(code); found != std::u32string::npos)
                        one_glyph_.push_back({.glyph = static_cast<std::uint32_t>(found)});
                    return one_glyph_;
                };
                if (!labels_seen_.empty() && labels_seen_.back().object == k) {
                    labels_seen_.back().chars = count;
                    for (std::size_t i = 0; i < count; ++i)
                        if (text[i] != u'\n' && text[i] != u'\r' && !pieces_of(text[i]).empty()) ++labels_seen_.back().drawn;
                }
                const float cw = def.char_width[0], ch = def.char_height[0];
                const float sp = def.char_spacing[0], ls = def.line_spacing[0];
                float y = r.y0;
                if (def.v_align == 1) {
                    y = (r.y0 + r.y1) * 0.5f;
                    if (lines & 1) y -= ch * scale.y * 0.5f + static_cast<float>((lines - 1) / 2) * (ch + ls) * scale.y;
                    else y -= static_cast<float>(lines / 2) * (ch + ls) * scale.y;
                } else if (def.v_align == 4) {
                    y = r.y1 - (ch + ls) * scale.y - static_cast<float>(lines - 1) * (ch + ls) * scale.y;
                }
                float x = r.x0;
                for (std::size_t i = 0; i < count; ++i) {
                    const char16_t c = text[i];
                    const bool breaks = c == u'\n' || (c == u'\r' && i + 1 < count && text[i + 1] == u'\n');
                    if (i == 0 || breaks) {
                        const int chars = line_length(text.substr(0, count), i);
                        x = r.x0;
                        if (def.h_align == 1) {
                            x = (r.x0 + r.x1) * 0.5f;
                            if (chars & 1) x -= cw * scale.x * 0.5f + static_cast<float>((chars - 1) / 2) * (cw + sp) * scale.x;
                            else x -= static_cast<float>(chars / 2) * (cw + sp) * scale.x;
                        } else if (def.h_align == 2) {
                            x = r.x1 - (cw + sp) * scale.x - static_cast<float>(chars - 1) * (cw + sp) * scale.x;
                        }
                        if (c == u'\r' || c == u'\n') {
                            y += ch + ls; // RTS does not scale the line step
                            if (c == u'\r') ++i;
                            continue;
                        }
                    }
                    for (const auto& piece : pieces_of(c)) {
                        const float u = static_cast<float>(piece.glyph % def.chars_per_row) * (def.char_width[1] + def.char_spacing[1]) + t.x0;
                        const float v = static_cast<float>(piece.glyph / def.chars_per_row) * (def.char_height[1] + def.line_spacing[1]) + t.y0;
                        const float w = cw * scale.x, h = ch * scale.y;
                        const float gw = def.char_width[1], gh = def.char_height[1];
                        const Rect box{x + piece.to[0] * w, y + piece.to[1] * h, x + piece.to[2] * w, y + piece.to[3] * h};
                        const Rect cell{u + piece.from[0] * gw, v + piece.from[1] * gh, u + piece.from[2] * gw, v + piece.from[3] * gh};
                        if (!glow) {
                            emit.quad(box, cell);
                            continue;
                        }
                        dots.quad(box, cell);
                        // The light of the glyph's part drawn: past the
                        // character's box only where the glyph's own edge is
                        // (a stand-in cut out of a glyph has no light of the
                        // rest of it).
                        const auto uv = glow->halo_uv(piece.glyph);
                        const auto along = [](const float from, const float to, const float reach) {
                            return std::array<float, 2>{from <= 0.0f ? -reach : from, to >= 1.0f ? 1.0f + reach : to};
                        };
                        const auto fx = along(piece.from[0], piece.from[2], glow->reach_x), fy = along(piece.from[1], piece.from[3], glow->reach_y);
                        const float per_x = (box.x1 - box.x0) / (piece.from[2] - piece.from[0]);
                        const float per_y = (box.y1 - box.y0) / (piece.from[3] - piece.from[1]);
                        const auto to_u = [&](const float f) { return uv[0] + (f + glow->reach_x) / (1.0f + 2.0f * glow->reach_x) * (uv[2] - uv[0]); };
                        const auto to_v = [&](const float f) { return uv[1] + (f + glow->reach_y) / (1.0f + 2.0f * glow->reach_y) * (uv[3] - uv[1]); };
                        emit.quad_within(Rect{box.x0 + (fx[0] - piece.from[0]) * per_x, box.y0 + (fy[0] - piece.from[1]) * per_y,
                                              box.x0 + (fx[1] - piece.from[0]) * per_x, box.y0 + (fy[1] - piece.from[1]) * per_y},
                                         Rect{to_u(fx[0]), to_v(fy[0]), to_u(fx[1]), to_v(fy[1])});
                    }
                    x += (cw + sp) * scale.x;
                }
                break;
            }
            case ScreenObjectType::bar: {
                float shown = l.value;
                if (def.anim_time != 0.0f) {
                    const float step = elapsed / def.anim_time;
                    if (l.value > o.frame) o.frame = (std::min)(o.frame + step, l.value);
                    else if (l.value < o.frame) o.frame = (std::max)(o.frame - step, l.value);
                    shown = o.frame;
                }
                const float f = std::clamp((shown - def.range[0]) / (def.range[1] - def.range[0]), 0.0f, 1.0f);
                Rect b = r, u = t;
                const bool stretch = (def.flags & formats::cab_stretch_uv) != 0;
                switch (def.bar_style) {
                case 1: // H_LEFT: grows leftwards from the right edge
                    b.x0 = b.x1 - (b.x1 - b.x0) * f;
                    if (!stretch) u.x0 = u.x1 - (u.x1 - u.x0) * f;
                    break;
                case 2: // V_UP
                    b.y0 = b.y1 - (b.y1 - b.y0) * f;
                    if (!stretch) u.y0 = u.y1 - (u.y1 - u.y0) * f;
                    break;
                case 3: // V_DOWN
                    b.y1 = b.y0 + (b.y1 - b.y0) * f;
                    if (!stretch) u.y1 = u.y0 + (u.y1 - u.y0) * f;
                    break;
                case 4: // H_RIGHT
                    b.x1 = b.x0 + (b.x1 - b.x0) * f;
                    if (!stretch) u.x1 = u.x0 + (u.x1 - u.x0) * f;
                    break;
                default:
                    break;
                }
                emit.quad(b, u);
                break;
            }
            case ScreenObjectType::grid: {
                // As RTS lays it out: cells of the area by the texture's
                // counts, texture cells by the shown counts; State's bits.
                const int shown_cols = static_cast<int>(def.grid_columns[0]), tex_cols = static_cast<int>(def.grid_columns[1]);
                const int shown_rows = static_cast<int>(def.grid_rows[0]), tex_rows = static_cast<int>(def.grid_rows[1]);
                if (shown_cols <= 0 || tex_cols <= 0 || shown_rows <= 0 || tex_rows <= 0) break;
                const float cell_w = (r.x1 - r.x0) / static_cast<float>(tex_cols);
                const float cell_h = (r.y1 - r.y0) / static_cast<float>(tex_rows);
                const float uv_w = (t.x1 - t.x0) / static_cast<float>(shown_cols);
                const float uv_h = (t.y1 - t.y0) / static_cast<float>(shown_rows);
                int bit = 0;
                for (int row = 0; row < shown_rows; ++row) {
                    for (int col = 0; col < shown_cols; ++col, ++bit) {
                        if (bit >= 32 || !(static_cast<std::uint32_t>(l.state) & (1u << bit))) continue;
                        const float u0 = static_cast<float>(bit % tex_cols) * uv_w + t.x0;
                        const float v0 = static_cast<float>(bit / tex_cols) * uv_h + t.y0;
                        const float x0 = static_cast<float>(col) * cell_w + r.x0;
                        const float y0 = static_cast<float>(row) * cell_h + r.y0;
                        emit.quad(Rect{x0, y0, x0 + cell_w, y0 + cell_h}, Rect{u0, v0, u0 + uv_w, v0 + uv_h});
                    }
                }
                break;
            }
            case ScreenObjectType::sector: {
                // A fan from the centre over the angles the value reaches,
                // in steps of SectorGranularity (5 degrees without it).
                const float lo = def.range[2], hi = def.range[3];
                const float span = def.range[1] - def.range[0];
                if (!(l.value > def.range[0] || def.sector_fill != 1) || span == 0.0f) break;
                const float step = def.sector_granularity > 0.0f ? def.sector_granularity : 5.0f;
                float first = 0.0f, last = 0.0f; // from `last` down to `first`
                if (def.sector_fill == 1) {
                    first = lo;
                    float sweep = (hi - lo) * (l.value - def.range[0]) / span;
                    if (def.sector_granularity > 0.0f) sweep = std::ceil(sweep / def.sector_granularity) * def.sector_granularity;
                    last = (std::min)(lo + sweep, hi);
                } else if (def.sector_fill == 2) {
                    last = hi;
                    float sweep = (hi - lo) * (l.value - def.range[0]) / span;
                    if (def.sector_granularity > 0.0f) sweep = std::floor(sweep / def.sector_granularity) * def.sector_granularity;
                    first = (std::max)(hi - sweep, lo);
                } else {
                    break;
                }
                if (last < first) break;
                std::vector<glm::vec2> outline;
                for (float a = last;; a -= step) {
                    const float clamped = (std::max)(a, first);
                    outline.push_back(sector_point(def.sector_shape, clamped));
                    if (clamped <= first || outline.size() > 4096) break;
                }
                const float w = r.x1 - r.x0, h = r.y1 - r.y0, uw = t.x1 - t.x0, uh = t.y1 - t.y0;
                auto put = [&](glm::vec2 p) { emit.vertex(r.x0 + p.x * w, r.y0 + p.y * h, t.x0 + p.x * uw, t.y0 + p.y * uh); };
                for (std::size_t i = 0; i + 1 < outline.size(); ++i) {
                    put({0.5f, 0.5f});
                    put(outline[i]);
                    put(outline[i + 1]);
                }
                break;
            }
            case ScreenObjectType::link:
                break;
            }
            if (!out.empty() && out.back().vertices.empty()) out.pop_back();
            if (!lit.empty() && lit.back().vertices.empty()) lit.pop_back();
        }
        draw_lit();
    }
}

std::optional<ScreenFocus> cab_screen_focus(const ScreenPlane& plane, const glm::vec3& eye, const float vertical_fov,
                                            const float aspect) {
    // TME's InsideThreeDimCamera: the screen fills this much of the frame; the
    // eye stays between these distances of it, m. The near one is raised from
    // TME's 0.15 because the cab's near plane is 0.2 m.
    constexpr float screen_fill = 0.68f;
    constexpr float min_distance = 0.28f;
    constexpr float max_distance = 0.9f;
    const glm::vec3& top_left = plane.top_left;
    const glm::vec3& top_right = plane.top_right;
    const glm::vec3& bottom_right = plane.bottom_right;
    glm::vec3 normal = glm::cross(top_right - top_left, bottom_right - top_right);
    const float area = glm::length(normal);
    if (area < 1e-6f || aspect <= 0.0f || vertical_fov <= 0.0f) return std::nullopt;
    normal /= area;
    const glm::vec3 centre = (top_left + bottom_right) * 0.5f;
    // The eye may be on either side of a screen (a cab seen mirrored): the
    // normal turns to its side, so the focus is always in front of the glass.
    if (glm::dot(normal, eye - centre) < 0.0f) normal = -normal;
    const float width = glm::distance(top_left, top_right);
    const float height = glm::distance(top_right, bottom_right);
    if (width < 1e-4f || height < 1e-4f) return std::nullopt;
    // Fit the larger of the height and the width the frame's aspect allows.
    const float half_fov = std::clamp(vertical_fov, 0.05f, 3.0f) * 0.5f;
    const float fit = (std::max)(height, width / aspect) * 0.5f / (std::tan(half_fov) * screen_fill);
    ScreenFocus focus;
    focus.distance = std::clamp(fit, min_distance, max_distance);
    focus.eye = centre + normal * focus.distance;
    focus.forward = -normal;
    return focus;
}

std::optional<CabScreens::Picked> CabScreens::pick(const dllhost::CarOutput* state, const glm::vec3& origin,
                                                   const glm::vec3& direction, const float reach) const {
    std::optional<Picked> best;
    for (const auto& screen : screens_) {
        const auto& display = cab_->displays[screen.display];
        // RTS skips a display without a Radius (0x417114, display +28).
        if (display.radius <= 0.0f) continue;
        const glm::vec3 across = screen.top_right - screen.top_left;
        const glm::vec3 down = screen.bottom_right - screen.top_right;
        const glm::vec3 normal = glm::cross(across, down);
        const float facing = glm::dot(normal, direction);
        if (std::abs(facing) < 1e-9f) continue;
        const float t = glm::dot(normal, screen.top_left - origin) / facing;
        if (t < 0.0f || t > reach || (best && t >= best->distance)) continue;
        const glm::vec3 offset = origin + direction * t - screen.top_left;
        const float across2 = glm::dot(across, across), down2 = glm::dot(down, down);
        if (across2 <= 0.0f || down2 <= 0.0f) continue;
        const float u = glm::dot(offset, across) / across2, v = glm::dot(offset, down) / down2;
        std::uint32_t source_id = display.id;
        if (display.screen.reference_screen >= 0) source_id = static_cast<std::uint32_t>(display.screen.reference_screen);
        const dllhost::ScreenOutput* live_screen = nullptr;
        if (state) {
            for (const auto& s : state->screens)
                if (s.display == source_id) live_screen = &s;
        }
        const auto& defs = screen.source->objects;
        const auto n = defs.size();
        // States and areas as build() takes them, on copies (the frames).
        std::vector<Live> live(n);
        std::vector<std::array<float, 4>> areas(n), activations(n);
        std::vector<std::uint32_t> textures(n);
        for (std::size_t k = 0; k < n; ++k) {
            const auto& def = defs[k];
            auto& l = live[k];
            if (live_screen && k < live_screen->objects.size()) {
                const auto& o = live_screen->objects[k];
                l.state = o.state;
                l.value = o.value;
            } else {
                l.state = def.initial_state;
            }
            const auto& o = screen.objects[k];
            areas[k] = o.area;
            if (live_screen && k < live_screen->objects.size()) {
                const auto* dll = reinterpret_cast<const std::array<float, 4>*>(live_screen->objects[k].area);
                if (*dll != o.dll_area) areas[k] = *dll;
            }
            std::array<float, 4> uv = o.uv;
            textures[k] = o.texture;
            apply_frames(def, l, areas[k], uv, textures[k]);
            activations[k] = def.activation;
            const auto frames = static_cast<std::int32_t>(def.frames.size());
            if (l.state >= 0 && l.state < frames && (def.frames[static_cast<std::size_t>(l.state)].has & 2) != 0)
                activations[k] = def.frames[static_cast<std::size_t>(l.state)].activation;
        }
        // 0x52AF5C: an Activation is relative to the parent's; the area as drawn (relative to the parent's area).
        auto chained = [&](const std::vector<std::array<float, 4>>& rects, std::size_t k) {
            Rect r{rects[k][0], rects[k][1], rects[k][2], rects[k][3]};
            for (int depth = 0; depth < 16; ++depth) {
                const auto parent = defs[k].parent;
                if (parent < 0 || static_cast<std::size_t>(parent) >= n || static_cast<std::size_t>(parent) == k) break;
                k = static_cast<std::size_t>(parent);
                const auto& p = rects[k];
                const float w = p[2] - p[0], h = p[3] - p[1];
                r = {p[0] + w * r.x0, p[1] + h * r.y0, p[0] + w * r.x1, p[1] + h * r.y1};
            }
            return r;
        };
        std::optional<std::size_t> hit;
        for (std::size_t k = 0; k < n; ++k) {
            const auto& def = defs[k];
            if (def.type != ScreenObjectType::frame && def.type != ScreenObjectType::link && def.type != ScreenObjectType::label &&
                def.type != ScreenObjectType::bar)
                continue;
            if (live[k].state < 0 || textures[k] >= screen.objects[k].textures.size()) continue;
            const Rect r = (def.flags & formats::screen_has_activation) != 0 ? chained(activations, k) : chained(areas, k);
            if (u >= (std::min)(r.x0, r.x1) && u <= (std::max)(r.x0, r.x1) && v >= (std::min)(r.y0, r.y1) &&
                v <= (std::max)(r.y0, r.y1))
                hit = k; // the last drawn over the point wins (RTS: the stencil's count)
        }
        if (hit) {
            const auto& def = defs[*hit];
            const bool works = (def.flags & formats::cab_disabled) == 0 && def.type != ScreenObjectType::link && (def.flags & 3u) == 0 &&
                               !def.frames.empty();
            best = Picked{.display = source_id, .object = *hit, .id = def.id, .distance = t, .works = works};
        }
    }
    return best;
}

} // namespace openrts::viewer

// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The hump's console as a block one (hump_desk.hpp, by_blocks): the field of equal cells (hump_blocks.hpp) in the
// diagram's place and the shelf under it. What is done on it and what goes to the server are the other look's.

#include <openrts/dispatch/hump_desk.hpp>

#include "hump_look.hpp"

#include <openrts/ui/text.hpp>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <set>
#include <string>
#include <string_view>

#include <imgui.h>
#include <imgui_internal.h>

namespace openrts::dispatch {

namespace sg = signalling;
namespace look = hump_look;
using sg::ix;
using ui::tr;
using ui::trf;

namespace {

using Kind = HumpBlocks::Kind;

constexpr float widest = 1.7f; // a cell's width by its height, where the window has the room

ImVec2 between(const ImVec2 a, const ImVec2 b, const float t) { return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t}; }
float far_from(const ImVec2 a, const ImVec2 b) { return std::hypot(b.x - a.x, b.y - a.y); }
ImU32 faint(const ImU32 c, const int alpha) { return (c & ~IM_COL32_A_MASK) | IM_COL32(0, 0, 0, alpha); }

// A bar from point to point: on whole pixels where it lies level.
void bar(ImDrawList* list, ImVec2 a, ImVec2 b, const float thick, const ImU32 colour) {
    if (std::fabs(a.y - b.y) < 0.5f) {
        if (a.x > b.x) std::swap(a, b);
        list->AddRectFilled({std::round(a.x), std::round(a.y - thick / 2)}, {std::round(b.x), std::round(a.y - thick / 2) + thick}, colour);
    } else {
        list->AddLine(a, b, colour, thick);
    }
}

void dashes(ImDrawList* list, const std::vector<ImVec2>& line, const ImU32 colour, const float thick, const float dash, const float gap) {
    float into = 0.0f; // of a dash and the gap after it
    for (std::size_t i = 1; i < line.size(); ++i) {
        const float whole = far_from(line[i - 1], line[i]);
        for (float at = 0.0f; at < whole;) {
            const float step = std::min(whole - at, into < dash ? dash - into : dash + gap - into);
            if (into < dash) list->AddLine(between(line[i - 1], line[i], at / whole), between(line[i - 1], line[i], (at + step) / whole), colour, thick);
            at += step;
            into += step;
            if (into >= dash + gap - 0.01f) into = 0.0f;
        }
    }
}

ImU32 lamp_colour(const std::string_view lens) {
    if (lens == "К") return look::red;
    if (lens == "Ж") return IM_COL32(255, 196, 24, 255);
    if (lens == "З") return IM_COL32(24, 214, 88, 255);
    if (lens == "С") return IM_COL32(40, 104, 255, 255);
    return look::white;
}

// A signal's lamps now: the colours of the lit ones, whether each flashes. Closed: its red one, else its blue.
std::vector<std::pair<ImU32, bool>> lamps_of(const diagram::SignalGlyph& signal, const std::optional<diagram::Aspect> aspect) {
    std::vector<std::string_view> letters; // two bytes each
    for (std::size_t i = 0; i + 1 < signal.lenses.size(); i += 2) letters.push_back(std::string_view(signal.lenses).substr(i, 2));
    std::vector<std::pair<ImU32, bool>> out;
    if (aspect) {
        std::set<int> lit, flashing;
        diagram::aspect_lenses(*aspect, signal.lenses, lit, flashing);
        for (const int i : lit)
            if (i >= 0 && static_cast<std::size_t>(i) < letters.size()) out.emplace_back(lamp_colour(letters[static_cast<std::size_t>(i)]), false);
        for (const int i : flashing)
            if (i >= 0 && static_cast<std::size_t>(i) < letters.size()) out.emplace_back(lamp_colour(letters[static_cast<std::size_t>(i)]), true);
        return out;
    }
    for (const std::string_view closed : {"К", "С"})
        if (std::find(letters.begin(), letters.end(), closed) != letters.end()) return {{lamp_colour(closed), false}};
    return out;
}

} // namespace

void HumpDesk::set_blocks(const bool blocks) {
    if (blocks == by_blocks_ || (blocks && blocks_.slots.empty())) return;
    by_blocks_ = blocks;
    pressed_.reset();
    desk.show_layout(drawn().layout, &drawn().shapes);
    auto& console = desk.console;
    if (blocks) {
        console.paint = [this](ImDrawList* list, const ImRect& rect, const diagram::DrawOptions& options, diagram::Interaction* picks) { return paint_blocks(list, rect, options, picks); };
        console.legend = {
            {"slot", {"occupied"}, tr("occupied")},
            {"slot", {"lamp_white"}, tr("free, a cut's way (a block console)")},
            {"slot", {}, tr("free")},
            {"slotflash", {"occupied"}, tr("switch being thrown or lost: flashes")},
            {"beams", {"blocked"}, tr("retarder raised (the legend)")},
            {"lamp", {"lamp_green", "lamp_yellow"}, tr("switch: plus, minus")},
        };
    } else {
        console.paint = {};
        console.legend.clear();
    }
}

// The field's cells with what lies in each: the drawing goes by them.
void HumpDesk::lay_tiles() {
    std::map<std::pair<int, int>, std::size_t> at;
    const auto tile = [&](const int column, const int row) -> Tile& {
        const auto [it, fresh] = at.emplace(std::pair{column, row}, tiles_.size());
        if (fresh) tiles_.push_back({column, row, {}, {}});
        return tiles_[it->second];
    };
    tiles_.clear();
    for (std::size_t i = 0; i < blocks_.slots.size(); ++i) tile(blocks_.slots[i].column, blocks_.slots[i].row).slots.push_back(i);
    for (std::size_t i = 0; i < blocks_.cells.size(); ++i) tile(blocks_.cells[i].column, blocks_.cells[i].row).own = i;
}

diagram::Geometry HumpDesk::paint_blocks(ImDrawList* list, const ImRect& rect, const diagram::DrawOptions& options, diagram::Interaction* interaction) {
    const auto& layout = drawn().layout;
    const auto& live = desk.console.state;
    const auto& in = client_.infra();
    const auto& st = client_.state();
    ImFont* const sans = fonts_ && fonts_->diagram.sans ? fonts_->diagram.sans : ImGui::GetFont();
    ImFont* const bold = fonts_ && fonts_->diagram.sans_bold ? fonts_->diagram.sans_bold : sans;

    diagram::Geometry g;
    const float across = static_cast<float>(layout.view[2] - layout.view[0]), down = static_cast<float>(layout.view[3] - layout.view[1]);
    const float uh = std::max(6.0f, std::floor(std::min(rect.GetHeight() / down, rect.GetWidth() / across)));
    const float uw = std::max(uh, std::floor(std::min(rect.GetWidth() / across, uh * widest)));
    g.unit = uw;
    g.unit_y = uh;
    g.glyph = uh;
    g.line = std::max(4.0f, std::round(uh * 0.3f));
    // The field's middle in the window's, the cells' sides on whole pixels.
    const auto whole = [](const float middle, const float side) { return std::floor(middle) + (std::fmod(side, 2.0f) >= 1.0f ? 0.5f : 0.0f); };
    g.origin.x = whole(rect.GetCenter().x - static_cast<float>(layout.view[0] + layout.view[2]) / 2 * uw, uw);
    g.origin.y = whole(rect.GetCenter().y + static_cast<float>(layout.view[1] + layout.view[3]) / 2 * uh, uh);
    const auto G = [&](const diagram::Point p) { return g.to_screen(p); };
    const auto box_of = [&](const int column, const int row) {
        const ImVec2 c = G({static_cast<double>(column), static_cast<double>(row)});
        return ImRect{{c.x - uw / 2, c.y - uh / 2}, {c.x + uw / 2, c.y + uh / 2}};
    };
    const bool lit_now = options.still || std::fmod(options.time, 1.0) < 0.55; // the flashing's phase
    const float thick = g.line, light = std::max(2.0f, thick - 4.0f), thin = std::max(2.0f, std::round(uh * 0.13f)), zone = (uh - thick) / 2; // over the slot and under it

    list->PushClipRect(rect.Min, rect.Max, true);
    // The plate: cells all over the window, those past the console's borders darker.
    const float left = G({drawn().left, 0}).x, right = G({drawn().right, 0}).x;
    list->AddRectFilled(rect.Min, rect.Max, look::tile_beside);
    list->AddRectFilled({std::max(rect.Min.x, left), rect.Min.y}, {std::min(rect.Max.x, right), rect.Max.y}, look::tile);
    const ImVec2 corner{g.origin.x - uw / 2, g.origin.y - uh / 2};
    for (float x = corner.x + std::ceil((rect.Min.x - corner.x) / uw) * uw; x < rect.Max.x; x += uw) {
        list->AddRectFilled({x - 1, rect.Min.y}, {x, rect.Max.y}, look::tile_dark);
        list->AddRectFilled({x, rect.Min.y}, {x + 1, rect.Max.y}, look::tile_light);
    }
    for (float y = corner.y + std::ceil((rect.Min.y - corner.y) / uh) * uh; y < rect.Max.y; y += uh) {
        list->AddRectFilled({rect.Min.x, y - 1}, {rect.Max.x, y}, look::tile_dark);
        list->AddRectFilled({rect.Min.x, y}, {rect.Max.x, y + 1}, look::tile_light);
    }
    for (const float x : {left, right}) list->AddRectFilled({x - 2, rect.Min.y}, {x + 1, rect.Max.y}, look::rust);

    // The tracks: a free one is a thin line, a lit one a slot with its light 2 px in it. Each goes from its cell's
    // middle to 2 px before the side it leaves by.
    const auto lights = client_.mirror.valid && !live.nodata_all ? hump_lights(blocks_, in, hump_, st, seen()) : std::vector<BlockLight>(blocks_.slots.size(), BlockLight::unknown);
    const auto light_of = [&](const BlockLight l) {
        return l == BlockLight::occupied ? look::red : l == BlockLight::route ? look::white : IM_COL32(120, 64, 118, 255);
    };
    for (const auto& tile : tiles_) {
        const auto* own = tile.own ? &blocks_.cells[*tile.own] : nullptr;
        const bool sw = own && own->kind == Kind::switch_;
        const ImVec2 m = G({static_cast<double>(tile.column), static_cast<double>(tile.row)});
        std::optional<bool> minus; // the way it lies
        bool lost = false, moving = false;
        if (sw) {
            const auto& s = st.switches[ix(own->sw)];
            lost = s.position == sg::Position::lost || s.run_through;
            moving = s.position == sg::Position::moving;
            if (!lost && !moving) minus = s.position == sg::Position::minus;
        }
        struct Way {
            ImVec2 from, to;
            const HumpBlocks::Slot* slot;
            BlockLight light;
            bool set;
        };
        std::vector<Way> ways;
        for (const auto i : tile.slots) {
            const auto& slot = blocks_.slots[i];
            const ImVec2 side = G(slot.side);
            const float reach = far_from(m, side);
            Way w{m, between(m, side, (reach - 2.0f) / std::max(1.0f, reach)), &slot, lights[i], true};
            if (sw && slot.branch != diagram::Branch::stem) {
                w.set = minus && *minus == (slot.branch == diagram::Branch::minus);
                // The way it does not lie: apart from the others.
                if (!w.set) w.from = between(m, side, 0.44f);
            }
            ways.push_back(w);
        }
        const bool flash = (lost || moving) && lit_now;
        const auto colour_of = [&](const Way& w) -> ImU32 {
            if (sw && lost) return flash ? look::red : 0;
            if (sw && moving && w.light != BlockLight::occupied) return flash ? look::white : 0;
            return w.light == BlockLight::dark ? 0 : light_of(w.light);
        };
        // Two halves aslant meet in the middle.
        const bool aslant = std::any_of(ways.begin(), ways.end(), [&](const Way& w) { return std::fabs(w.to.y - m.y) > 0.5f; });
        const auto joint = [&](const float r, const ImU32 colour) {
            if (aslant) list->AddCircleFilled(m, r, colour, 12);
        };
        for (const auto& w : ways) bar(list, w.from, w.to, thin, look::way);
        joint(thin / 2, look::way);
        const auto lit = [&](const Way& w) { return w.set && colour_of(w) != 0; };
        for (const auto& w : ways)
            if (colour_of(w) != 0) bar(list, w.from, w.to, thick, look::slot);
        if (std::any_of(ways.begin(), ways.end(), lit)) joint(thick / 2, look::slot);
        for (const auto& w : ways) {
            const ImU32 colour = colour_of(w);
            if (colour == 0) continue;
            const float reach = far_from(w.from, w.to);
            const bool joined = !sw || w.set;
            const ImVec2 a = joined ? w.from : between(w.from, w.to, 2.0f / std::max(2.0f, reach)), b = between(w.from, w.to, (reach - 2.0f) / std::max(2.0f, reach));
            if (w.light != BlockLight::unknown || lost || moving) bar(list, a, b, thick + 4.0f, faint(colour, 46));
            bar(list, a, b, light, colour);
        }
        for (const auto l : {BlockLight::route, BlockLight::occupied})
            if (!lost && !moving && std::any_of(ways.begin(), ways.end(), [&](const Way& w) { return w.set && w.light == l; })) joint(light / 2, light_of(l));
    }

    // The cells' own things: a switch's number and position, a signal's lamp and name.
    const float letters = std::clamp(std::floor(zone * 1.42f), 11.0f, 23.0f);
    const float lamp = std::clamp(zone * 0.36f, 2.5f, 8.0f);
    const auto put_lamp = [&](const ImVec2 c, const ImU32 colour, const bool lit) {
        list->AddCircleFilled(c, lamp + 1.5f, IM_COL32(60, 64, 62, 255), 20);
        list->AddCircleFilled(c, lamp, lit ? colour : IM_COL32(24, 26, 28, 255), 20);
        if (lit) {
            list->AddCircle(c, lamp + 3.0f, faint(colour, 70), 20, 2.5f);
            list->AddCircleFilled({c.x - lamp * 0.3f, c.y - lamp * 0.35f}, lamp * 0.35f, IM_COL32(255, 255, 255, 120), 10);
        }
    };
    for (const auto& tile : tiles_) {
        if (!tile.own) continue;
        const auto& own = blocks_.cells[*tile.own];
        const ImVec2 m = G({static_cast<double>(tile.column), static_cast<double>(tile.row)});
        const ImRect box = box_of(tile.column, tile.row);
        const float over = m.y - thick / 2 - zone / 2, under = m.y + thick / 2 + zone / 2;
        if (own.kind == Kind::switch_) {
            const auto& number = in.at(own.sw).number;
            g.switch_boxes[number] = box;
            // The number's place: the half of the cell no way goes aslant over; else within the fork of two such ways; else
            // the quarter off the level one.
            std::array<bool, 4> free{true, true, true, true}; // over left, over right, under left, under right
            std::array<bool, 2> level{false, false};          // to the left, to the right
            for (const auto i : tile.slots) {
                const auto& s = blocks_.slots[i];
                const std::size_t aside = s.side.x > s.middle.x ? 1u : 0u;
                if (s.side.y != s.middle.y) free[(s.side.y > s.middle.y ? 0u : 2u) + aside] = false;
                else level[aside] = true;
            }
            const float turn = uw / uh, lean = thick / 2 * std::sqrt(1.0f + turn * turn) + 2.0f; // half an aslant way, along the row
            const float width = bold->CalcTextSizeA(letters, FLT_MAX, 0.0f, number.c_str()).x;
            std::array<std::size_t, 3> rest{}; // the quarters for the lamp, the best first
            if ((free[2] && free[3]) || (free[0] && free[1])) {
                const bool low = free[2] && free[3];
                look::caps(list, bold, letters, {m.x, low ? under : over}, look::ink, number.c_str());
                rest = low ? std::array<std::size_t, 3>{0, 1, 0} : std::array<std::size_t, 3>{2, 3, 2};
            } else if ((!free[0] && !free[2]) || (!free[1] && !free[3])) {
                const float off = letters * 0.33f * turn + lean;
                const bool right_of = !free[1] && !free[3];
                look::caps(list, bold, letters, {right_of ? m.x + off : m.x - off - width, m.y}, look::ink, number.c_str(), true);
                rest = right_of ? std::array<std::size_t, 3>{0, 2, 0} : std::array<std::size_t, 3>{1, 3, 1};
            } else {
                std::size_t q = 4;
                for (std::size_t i = 0; i < 4; ++i)
                    if (free[i] && (q == 4 || !level[i % 2])) q = i;
                // Off the way that goes aslant over the same half, at the number's nearer side.
                const float off = ((thick + zone) / 2 - letters * 0.33f) * turn - lean;
                look::caps(list, bold, letters, {q % 2 == 0 ? m.x + off - width : m.x - off, q < 2 ? over : under}, look::ink, number.c_str(), true);
                rest = {3 - q, q ^ 1u, q ^ 2u};
            }
            // Its handle on the point, the position's lamp beside it.
            const auto& s = st.switches[ix(own.sw)];
            const bool lost = s.position == sg::Position::lost || s.run_through, moving = s.position == sg::Position::moving;
            const float knob = std::clamp(uh * 0.17f, 3.5f, 11.0f), point = std::clamp(uh * 0.075f, 2.0f, 5.0f);
            list->AddCircleFilled({m.x + 1.0f, m.y + 1.5f}, knob + 0.5f, IM_COL32(0, 0, 0, 90), 24);
            list->AddCircleFilled(m, knob, IM_COL32(22, 22, 23, 255), 24);
            list->AddCircle(m, knob * 0.72f, IM_COL32(74, 74, 76, 255), 24, 1.0f);
            list->AddCircleFilled({m.x - knob * 0.28f, m.y - knob * 0.32f}, knob * 0.24f, IM_COL32(170, 170, 170, 200), 12);
            ImVec2 beside = m;
            if (const auto q = std::find_if(rest.begin(), rest.end(), [&](const std::size_t i) { return free[i]; }); q != rest.end())
                beside = {m.x + (*q % 2 == 1 ? 1.0f : -1.0f) * (knob * 0.6f + point + 2.0f), m.y + (*q < 2 ? -1.0f : 1.0f) * (std::max(thick / 2, knob * 0.8f) + point + 1.5f)};
            list->AddCircleFilled(beside, point + 1.5f, IM_COL32(60, 58, 54, 255), 16);
            if ((!lost && !moving) || lit_now) {
                const ImU32 colour = lost ? look::red : s.minus ? lamp_colour("Ж") : lamp_colour("З");
                list->AddCircle(beside, point + 2.5f, faint(colour, 90), 16, 2.0f);
                list->AddCircleFilled(beside, point, colour, 16);
            }
            const auto it = live.switches.find(number);
            if (it != live.switches.end() && it->second.blocked) list->AddRect({box.Min.x + 1, box.Min.y + 1}, {box.Max.x - 1, box.Max.y - 1}, look::red, 0.0f, 0, 2.0f);
        } else if (own.kind == Kind::signal) {
            const auto& name = in.at(own.signal).name;
            const auto* glyph = layout.find_signal(name);
            g.signal_boxes[name] = box;
            if (!glyph) continue;
            // On the right of the track as its trains see it, the name on the other side.
            const bool below = (glyph->dir > 0) != glyph->other_side;
            const auto it = live.signals.find(name);
            const auto lit = lamps_of(*glyph, it != live.signals.end() ? it->second.aspect : std::nullopt);
            const float y = below ? under : over, ahead = glyph->dir > 0 ? 1.0f : -1.0f;
            const float step = 2 * lamp + 4.0f;
            const auto count = std::max<std::size_t>(1, lit.size());
            float x = m.x + ahead * (static_cast<float>(count - 1) * step / 2 + 2.0f);
            const float foot = m.x - ahead * (static_cast<float>(count - 1) * step / 2 + lamp + 4.0f);
            list->AddLine({foot, y}, {x, y}, look::ink, 1.5f);
            list->AddLine({foot, y - lamp - 0.5f}, {foot, y + lamp + 0.5f}, look::ink, 1.5f);
            if (lit.empty()) put_lamp({x, y}, look::white, false);
            for (const auto& [colour, flashing] : lit) {
                put_lamp({x, y}, colour, !flashing || lit_now);
                x -= ahead * step;
            }
            float size = letters;
            const float room = uw - 2.0f, width = bold->CalcTextSizeA(size, FLT_MAX, 0.0f, name.c_str()).x;
            if (width > room) size = std::max(9.0f, std::floor(size * room / width));
            look::caps(list, bold, size, {m.x, below ? over : under}, look::ink, name.c_str());
            if (it != live.signals.end() && it->second.blocked) list->AddRect({box.Min.x + 1, box.Min.y + 1}, {box.Max.x - 1, box.Max.y - 1}, look::red, 0.0f, 0, 2.0f);
        }
    }

    // The routes: one asked about, one in the queue.
    for (const auto* runs : {&live.queued, &live.preview})
        for (const auto& r : *runs) {
            std::vector<ImVec2> line;
            for (const auto& p : r.path) line.push_back(G(p));
            if (runs == &live.preview) dashes(list, line, IM_COL32(40, 160, 255, 255), std::max(2.0f, light * 0.7f), 7.0f, 5.0f);
            else dashes(list, line, IM_COL32(60, 190, 255, 255), 2.0f, 3.0f, 5.0f);
        }

    // The tracks' numbers on their plates.
    for (const auto& label : layout.track_labels) {
        const ImVec2 c = G(label.at);
        const float size = std::clamp(uh * 0.6f, 12.0f, 22.0f), width = bold->CalcTextSizeA(size, FLT_MAX, 0.0f, label.text.c_str()).x;
        const float w = std::max(uw * 0.78f, width + 6.0f) / 2, h = std::min(uh / 2 - 2.0f, size * 0.55f);
        const bool may = live.candidate_tracks.contains(label.section);
        const bool chosen = std::any_of(live.selected.begin(), live.selected.end(), [&](const auto& p) { return p.kind == diagram::PickKind::section && p.key == label.section; });
        list->AddRectFilled({c.x - w + 1, c.y - h + 1.5f}, {c.x + w + 1, c.y + h + 1.5f}, IM_COL32(0, 0, 0, 70), 2.0f);
        list->AddRectFilled({c.x - w, c.y - h}, {c.x + w, c.y + h}, may ? look::chosen : IM_COL32(248, 249, 244, 255), 2.0f);
        list->AddRect({c.x - w, c.y - h}, {c.x + w, c.y + h}, chosen ? look::chosen : IM_COL32(70, 74, 70, 255), 2.0f, 0, chosen ? 2.5f : 1.0f);
        look::caps(list, bold, size, c, may ? IM_COL32_WHITE : look::ink, label.text.c_str());
    }

    // A track let go by hand counts down over itself.
    for (const auto& [name, release] : live.release) {
        const auto at = layout.section_middle(name);
        if (!at || !release.timer) continue;
        const ImVec2 c = G(*at);
        const float width = bold->CalcTextSizeA(letters, FLT_MAX, 0.0f, release.left.c_str()).x;
        list->AddRectFilled({c.x - width / 2 - 5, c.y - letters * 0.6f}, {c.x + width / 2 + 5, c.y + letters * 0.6f}, IM_COL32(20, 18, 14, 255), 3.0f);
        look::caps(list, bold, letters, c, look::amber, release.left.c_str());
    }

    // The trains with their locomotives.
    if (options.train_numbers) {
        std::map<std::string, float> beside;
        const float size = std::clamp(uh * 0.5f, 13.0f, 18.0f);
        for (const auto& t : live.trains) {
            const auto at = layout.section_middle(t.section);
            if (!at) continue;
            const ImVec2 need = diagram::train_badge_size(t, size);
            const auto [it, first] = beside.emplace(t.section, 0.0f);
            ImVec2 p = G(*at);
            p.x += it->second;
            it->second += need.x + 4.0f;
            g.train_boxes[t.number] = diagram::draw_train_badge(list, p, t, options.fonts, size, IM_COL32(12, 13, 16, 255), live.nodata_all);
        }
    }

    // The buttons of a route's other ways.
    for (const auto& v : live.variants) {
        if (v.at.size() < 2) continue;
        const auto& a = v.at[(v.at.size() - 1) / 2];
        const auto& b = v.at[(v.at.size() - 1) / 2 + 1];
        const ImVec2 c = between(G(a), G(b), 0.5f);
        list->AddCircleFilled(c, lamp + 2.5f, look::ink, 20);
        list->AddCircleFilled(c, lamp + 1.0f, v.lit ? IM_COL32(120, 200, 255, 255) : look::white, 20);
        const float width = look::caps(list, bold, letters, {c.x + lamp + 5.0f, c.y - thick / 2 - zone / 2}, look::ink, v.name.c_str(), true);
        g.variant_dots[v.name] = {{c.x - lamp - 3, c.y - lamp - 3}, {c.x + lamp + 3, c.y + lamp + 3}};
        g.variant_boxes[v.name] = {{c.x - lamp - 3, c.y - uh / 2}, {c.x + lamp + 6 + width, c.y + lamp + 3}};
    }

    // What is under the mouse.
    std::optional<diagram::Pick> hovered;
    if (interaction && rect.Contains(ImGui::GetIO().MousePos)) {
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        const auto of = [&](const auto& boxes, const diagram::PickKind kind) {
            for (const auto& [name, box] : boxes)
                if (!hovered && box.Contains(mouse)) hovered = diagram::Pick{kind, name};
        };
        for (const auto& v : live.variants)
            if (const auto it = g.variant_boxes.find(v.name); !hovered && v.open && it != g.variant_boxes.end() && it->second.Contains(mouse)) hovered = diagram::Pick{diagram::PickKind::variant, v.name};
        of(g.train_boxes, diagram::PickKind::train);
        of(g.signal_boxes, diagram::PickKind::signal);
        of(g.switch_boxes, diagram::PickKind::switch_);
        if (!hovered) {
            const auto cell_x = static_cast<int>(std::floor((mouse.x - corner.x) / uw)), cell_y = -static_cast<int>(std::floor((mouse.y - corner.y) / uh));
            float best = uh * 0.42f;
            for (const auto& tile : tiles_) {
                if (tile.column != cell_x || tile.row != cell_y) continue;
                for (const auto i : tile.slots) {
                    const ImVec2 a = G(blocks_.slots[i].middle), b = G(blocks_.slots[i].side);
                    if (const float off = far_from(ImLineClosestPoint(a, b, mouse), mouse); off < best) best = off, hovered = diagram::Pick{diagram::PickKind::section, in.at(blocks_.slots[i].section).name};
                }
            }
        }
        interaction->hovered = hovered;
        if (hovered && ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)) {
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) interaction->clicked = hovered;
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) interaction->right_clicked = hovered;
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) interaction->middle_clicked = hovered;
        }
    }
    const auto frame = [&](const diagram::Pick& pick, const float width) {
        const auto framed = [&](const ImRect& b) { list->AddRect({b.Min.x + 1, b.Min.y + 1}, {b.Max.x, b.Max.y}, look::chosen, 2.0f, 0, width); };
        if (pick.kind == diagram::PickKind::section) {
            for (const auto& tile : tiles_)
                if (std::any_of(tile.slots.begin(), tile.slots.end(), [&](const auto i) { return in.at(blocks_.slots[i].section).name == pick.key; })) {
                    const ImRect b = box_of(tile.column, tile.row);
                    list->AddRectFilled({b.Min.x + 2, b.Max.y - 3}, {b.Max.x - 2, b.Max.y - 1}, look::chosen);
                }
        } else if (const auto b = diagram::object_box(layout, g, pick)) framed(*b);
    };
    for (const auto& pick : live.selected) frame(pick, 2.5f);
    for (const auto& name : live.candidate_signals) frame({diagram::PickKind::signal, name}, options.still || std::fmod(options.time, 1.2) < 0.8 ? 2.5f : 1.0f);
    if (hovered && std::find(live.selected.begin(), live.selected.end(), *hovered) == live.selected.end()) frame(*hovered, 1.5f);
    list->PopClipRect();
    return g;
}

bool HumpDesk::over_blocks(const diagram::Geometry& g, const ImRect& rect, const bool hovered) {
    if (!fonts_) return false;
    auto* list = ImGui::GetWindowDrawList();
    list->PushClipRect(rect.Min, rect.Max, true);
    const auto& v = seen();
    const float uw = g.unit, uh = g.unit_y, thick = g.line, zone = (uh - thick) / 2;
    ImFont* const sans = fonts_->diagram.sans ? fonts_->diagram.sans : ImGui::GetFont();
    ImFont* const bold = fonts_->diagram.sans_bold ? fonts_->diagram.sans_bold : sans;
    const float letters = std::clamp(std::floor(zone * 1.42f), 11.0f, 23.0f);
    const float ahead = drawn().leftwards ? -1.0f : 1.0f;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    bool taken = pressed_.has_value();

    // Over each track of the yard: its cars and their metres, «17 (238)», past its number.
    std::vector<float> text_end(drawn().tracks.size(), 0.0f);
    for (std::size_t t = 0; t < drawn().tracks.size(); ++t) {
        const ImVec2 p = g.to_screen(drawn().tracks[t]);
        text_end[t] = p.x + ahead * uw * 0.6f;
        if (t >= v.on_track.size() || v.on_track[t] == 0) continue;
        const std::string text = std::to_string(v.on_track[t]) + (t < v.metres.size() ? " (" + std::to_string(v.metres[t]) + ")" : "");
        const float width = bold->CalcTextSizeA(letters, FLT_MAX, 0.0f, text.c_str()).x, x = text_end[t] + (ahead < 0 ? -width : 0.0f);
        look::caps(list, bold, letters, {x, p.y - thick / 2 - zone / 2}, look::ink, text.c_str(), true);
        text_end[t] += ahead * (width + 6.0f);
    }

    // The retarders: two beams beside the track, on it and lit while it is raised.
    const bool may = live();
    for (std::size_t b = 0; b < drawn().brakes.size(); ++b) {
        const ImVec2 c = g.to_screen(drawn().brakes[b]);
        const ImRect box{{c.x - uw / 2, c.y - uh / 2}, {c.x + uw / 2, c.y + uh / 2}};
        const bool here = hovered && may && !hump_.brakes[b].rest && box.Contains(mouse);
        if (here) {
            taken = true;
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) grab(b);
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) latch(b);
        }
        const bool up = raised(b);
        const float beam = std::max(3.0f, std::round(zone * 0.46f)), off = up ? 0.0f : std::max(2.0f, zone - beam - 2.0f), half = uw / 2 - 3.0f;
        for (const float s : {-1.0f, 1.0f}) {
            const float edge = c.y + s * (thick / 2 + off), far = edge + s * beam;
            const ImVec2 p{c.x - half, std::round(std::min(edge, far))}, q{c.x + half, std::round(std::max(edge, far))};
            if (up) list->AddRectFilled({p.x - 2.5f, p.y - 2.5f}, {q.x + 2.5f, q.y + 2.5f}, faint(look::amber, 80), 3.0f);
            list->AddRectFilled(p, q, up ? look::amber : look::steel, 1.0f);
            list->AddRect(p, q, up ? IM_COL32(140, 84, 0, 255) : lowered(b) ? look::red : IM_COL32(52, 56, 58, 255), 1.0f, 0, lowered(b) ? 2.0f : 1.0f);
        }
        if (latched(b)) diagram::draw_icon(list, "lock", {c.x, c.y}, std::clamp(uh * 0.5f, 11.0f, 18.0f), look::amber, look::slot);
        if (here || pressed_ == b) list->AddRect({box.Min.x + 1, box.Min.y + 1}, box.Max, look::chosen, 2.0f, 0, 2.0f);
    }

    // The cuts on their way: the track each goes to and its cars, in lit digits.
    std::map<std::pair<int, int>, int> stacked;
    for (const auto& cut : v.cuts) {
        std::optional<std::size_t> track, on;
        for (std::size_t t = 0; t < hump_.tracks.size(); ++t) {
            if (hump_.tracks[t].number == cut.track) track = t;
            if (hump_.tracks[t].section == cut.at) on = t;
        }
        auto at = drawn().place(cut.at, track);
        if (!at) continue;
        const float size = std::clamp(uh * 0.56f, 12.0f, 20.0f), height = std::round(size * 0.98f);
        const std::string text = (cut.track.empty() ? std::string("?") : cut.track) + " · " + std::to_string(cut.cars);
        const float width = bold->CalcTextSizeA(size, FLT_MAX, 0.0f, text.c_str()).x + 10.0f;
        ImVec2 p = g.to_screen(*at);
        if (on && *on < text_end.size()) {
            // On its track: over the cars that roll there, past what is written of the track.
            const auto& edges = client_.infra().at(cut.at).edges;
            for (const auto& l : v.lying) {
                if (l.track != *on || !l.rolling || l.edge >= edges.size()) continue;
                if (const auto shape = drawn().shapes.find(edges[l.edge]); shape != drawn().shapes.end() && shape->second.size() >= 2) {
                    const double whole = std::max(1, client_.infra().edges[edges[l.edge]].length_mm) / 1000.0, share = std::clamp((l.from + l.to) / 2.0 / whole, 0.0, 1.0);
                    p.x = between(g.to_screen(shape->second.front()), g.to_screen(shape->second.back()), static_cast<float>(share)).x;
                }
            }
            p.x = ahead > 0 ? std::max(p.x, text_end[*on] + width / 2) : std::min(p.x, text_end[*on] - width / 2);
        }
        p.y -= thick / 2 + 2.0f + height / 2;
        p.y -= static_cast<float>(stacked[{static_cast<int>(at->x * 10), static_cast<int>(at->y * 10)}]++) * (height + 4.0f);
        const bool alarm = cut.standing || !cut.meant.empty() || cut.track.empty();
        const ImU32 ink = alarm ? IM_COL32(255, 84, 70, 255) : IM_COL32(255, 206, 72, 255);
        const ImRect box{{std::round(p.x - width / 2), std::round(p.y - height / 2)}, {std::round(p.x + width / 2), std::round(p.y + height / 2)}};
        list->AddRectFilled({box.Min.x + 1.5f, box.Min.y + 2.0f}, {box.Max.x + 1.5f, box.Max.y + 2.0f}, IM_COL32(0, 0, 0, 90), 3.0f);
        list->AddRectFilled(box.Min, box.Max, IM_COL32(20, 14, 8, 255), 3.0f);
        list->AddRect(box.Min, box.Max, ink, 3.0f, 0, 1.5f);
        look::caps(list, bold, size, box.GetCenter(), ink, text.c_str());
    }
    list->PopClipRect();
    return taken;
}

// The shelf under the field: all that the «Роспуск» window has, side by side; narrower than that it scrolls.
void HumpDesk::shelf_window(const Fonts& fonts) {
    const look::Plates plates;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {6.0f, 6.0f});
    const bool open = ImGui::Begin((std::string(tr("Humping")) + "###hump").c_str(), nullptr, ImGuiWindowFlags_HorizontalScrollbar);
    ImGui::PopStyleVar();
    if (open) {
        const float gap = 6.0f;
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {gap, 5.0f});
        const auto& approaches = hump_.approaches;
        // What each needs, and its share of what is left over.
        const float one = 168.0f, route = 602.0f, cuts = 206.0f, brakes = 454.0f, air = 262.0f;
        const float least = one * static_cast<float>(approaches.size()) + route + cuts + brakes + air + gap * static_cast<float>(approaches.size() + 3);
        const ImVec2 room = ImGui::GetContentRegionAvail();
        const float spare = std::max(0.0f, room.x - least);
        const float height = std::max(200.0f, room.y);
        ImGui::BeginDisabled(!desk.commands() || !client_.link);
        for (std::size_t i = 0; i < approaches.size(); ++i) {
            look::begin_plate(("##approach" + std::to_string(i)).c_str(), {one, height}, fonts.bold);
            approach_part(approaches[i], i, ImGui::GetContentRegionAvail().x, fonts);
            look::end_plate();
            ImGui::SameLine();
        }
        ImGui::EndDisabled();
        look::begin_plate((std::string(tr("The route of the cuts")) + "##route").c_str(), {route, height}, fonts.bold);
        route_shelf(fonts);
        look::end_plate();
        ImGui::SameLine();
        look::begin_plate((std::string(tr("Cuts on the hump")) + "##cuts").c_str(), {cuts + std::floor(spare * 0.4f), height}, fonts.bold);
        cut_part();
        look::end_plate();
        ImGui::SameLine();
        look::begin_plate((std::string(seen().automatic ? tr("Retarders: LMB holds or lowers, RMB leaves raised") : tr("Retarders: LMB holds, RMB leaves raised")) + "###brakes").c_str(), {brakes + std::floor(spare * 0.4f), height}, fonts.bold);
        lever_part(fonts);
        look::end_plate();
        ImGui::SameLine();
        look::begin_plate((std::string(tr("Air and current")) + "##air").c_str(), {air + std::floor(spare * 0.2f), height}, fonts.bold);
        air_part(fonts);
        ImGui::Spacing();
        uncouple_part(true);
        look::end_plate();
        ImGui::PopStyleVar();
    }
    ImGui::End();
}

// The retarders as levers in a row, position after position down the slope, each position with the key that works it
// whole. What does not fit goes into the next row. Those of the tracks' far ends work by themselves: they have none.
void HumpDesk::lever_part(const Fonts& fonts) {
    ImGui::BeginDisabled(!live());
    constexpr float apart = 12.0f, line = 3.0f;
    const std::vector<sg::Hump::Brake> brakes(hump_.brakes.begin(), std::find_if(hump_.brakes.begin(), hump_.brakes.end(), [](const sg::Hump::Brake& b) { return b.rest; }));
    const float room = ImGui::GetContentRegionAvail().x, words = ImGui::GetTextLineHeight();
    const auto narrow = [&](const std::size_t b) { return brakes[b].tracks.size() > 1 ? 46.0f : 24.0f; };
    float whole = 0.0f;
    std::size_t groups = 0;
    for (std::size_t b = 0; b < brakes.size(); ++b) {
        whole += narrow(b);
        if (b == 0 || brakes[b].position != brakes[b - 1].position) ++groups;
    }
    const float scale = std::clamp((room - apart * static_cast<float>(groups > 0 ? groups - 1 : 0)) / std::max(1.0f, whole), 1.0f, 1.5f);
    const ImVec2 from = ImGui::GetCursorPos();
    const float tall = words + line + 5.4f * words;
    ImVec2 at = from;
    auto* list = ImGui::GetWindowDrawList();
    for (std::size_t b = 0; b < brakes.size();) {
        std::size_t end = b;
        float wide = 0.0f;
        while (end < brakes.size() && brakes[end].position == brakes[b].position) wide += std::floor(narrow(end++) * scale);
        if (at.x > from.x && at.x + wide > from.x + room + 1.0f) at = {from.x, at.y + tall + 4.0f};
        ImGui::SetCursorPos(at);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const std::string arrow = key_of("hump.position:" + std::to_string(brakes[b].position));
        const std::string title = trf("RP %d (a retarder position)", static_cast<int>(brakes[b].position)) + (arrow.empty() ? "" : " " + arrow);
        look::caps(list, fonts.bold ? fonts.bold : ImGui::GetFont(), ImGui::GetFontSize(), {p.x + wide / 2, p.y + words * 0.5f}, look::ink, title.c_str());
        const float side = (wide - (fonts.bold ? fonts.bold : ImGui::GetFont())->CalcTextSizeA(ImGui::GetFontSize(), FLT_MAX, 0.0f, title.c_str()).x) / 2 - 5.0f;
        for (const float x : {p.x + 1.0f, p.x + wide - side - 1.0f})
            if (side > 4.0f) list->AddRectFilled({x, p.y + words * 0.5f}, {x + side, p.y + words * 0.5f + 1.0f}, look::rust);
        float x = at.x;
        for (; b < end; ++b) {
            // On a row too narrow for the position they go on in the next one.
            const float w = std::floor(narrow(b) * scale);
            if (x > at.x && x + w > from.x + room + 1.0f) x = from.x, at.y += tall + 4.0f;
            const auto& tracks = brakes[b].tracks;
            const auto number = [&](const std::uint16_t t) { return t < hump_.tracks.size() ? hump_.tracks[t].number : std::string(); };
            const std::string name = tracks.empty() ? brake_name(b) : tracks.size() == 1 ? number(tracks.front()) : number(tracks.front()) + "–" + number(tracks.back());
            ImGui::SetCursorPos({x, at.y + words + line});
            ImGui::PushID(static_cast<int>(b));
            look::lever("##lever", name.c_str(), key_of("hump.brake:" + std::to_string(b + 1)).c_str(), aimed_[b].c_str(), seen().automatic && (lowered(b) || latched(b)) ? tr("by hand (on a retarder's lever)") : "", raised(b), latched(b),
                        {w, 5.4f * words}, fonts.bold);
            if (ImGui::IsItemActivated() && b < seen().brakes.size()) grab(b);
            if (ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) latch(b);
            ImGui::PopID();
            x += w;
        }
        at.x = x + apart;
    }
    ImGui::SetCursorPos({from.x, at.y + tall});
    ImGui::Dummy({1.0f, 1.0f});
    ImGui::EndDisabled();
    braking_part();
}

// «Маршрут» on the shelf: the displays and the lamps, the keys beside them.
void HumpDesk::route_shelf(const Fonts& fonts) {
    const auto& v = seen();
    const float gap = ImGui::GetStyle().ItemSpacing.x, width = ImGui::GetContentRegionAvail().x;
    const float left = std::floor(width * 0.51f), keys = std::floor(width * 0.19f), row = 30.0f;
    const float begins = ImGui::GetCursorPosX();
    ImGui::BeginGroup();
    displays(fonts, left);
    queue_lamps();
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + left);
    std::string rest;
    for (std::size_t i = 2; i < v.queue.size(); ++i) rest += (rest.empty() ? "" : "  ") + v.queue[i].track;
    if (!wrong_.empty() && time_ < wrong_until_) {
        ImGui::PushStyleColor(ImGuiCol_Text, look::tone_ink(Tone::error));
        ImGui::TextUnformatted(wrong_.c_str());
        ImGui::PopStyleColor();
    } else if (!rest.empty()) {
        ImGui::TextUnformatted(trf("Then: %s", rest.c_str()).c_str());
    }
    if (!v.note.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, look::tone_ink(Tone::warn));
        ImGui::TextUnformatted(v.note.c_str());
        ImGui::PopStyleColor();
    }
    ImGui::PopTextWrapPos();
    ImGui::EndGroup();
    ImGui::SameLine(begins + left + gap * 2);
    ImGui::BeginDisabled(!live());
    keypad(keys, row);
    ImGui::SameLine(0.0f, gap * 2);
    mode_keys(ImGui::GetContentRegionAvail().x, row);
    ImGui::EndDisabled();
}

} // namespace openrts::dispatch

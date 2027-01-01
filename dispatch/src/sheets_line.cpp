// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The ДНЦ's line (sheets 20-24; include/openrts/dispatch/line.hpp): the
// stations along the line and the stretches between them drawn from a
// LineView, its legend, and a stretch's track before and after a change of
// its direction. Registered as block kinds for the scenes: {kind: "line", …},
// {kind: "line_legend", columns, odd}, {kind: "direction_change", …}.

#include "blocks_internal.hpp"
#include "sheets.hpp"

#include <openrts/dispatch/line.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdlib>

#include <imgui.h>
#include <imgui_internal.h>

namespace openrts::dispatch {

using core::json5::Value;
using ui::tr;
using ui::trf;
using namespace detail;

namespace {

constexpr ImU32 box_fill = IM_COL32(18, 20, 26, 255);
constexpr ImU32 box_edge = IM_COL32(78, 84, 96, 255);
constexpr ImU32 name_colour = IM_COL32(232, 236, 244, 255);
constexpr ImU32 arrow_colour = IM_COL32(176, 184, 196, 255);
constexpr ImU32 badge_back = IM_COL32(12, 13, 16, 255);
constexpr float number_room = 10.0f; // under a box's lowest side track, for the number of a train on it

const std::string& id_of(const LineStation& s) {
    return s.id.empty() ? s.name : s.id;
}
std::string id_of(const LineView& view, const std::size_t stretch) {
    const auto& s = view.stretches[stretch];
    return s.id.empty() ? std::to_string(stretch) : s.id;
}

// ---------------------------------------------------------------- where things stand

// A station's tracks as rows: px down from the line's axis, and how far out
// a side track lies (below zero: above the through tracks).
struct Rows {
    std::vector<float> y;
    std::vector<int> out;
};

Rows rows_of(const LineStation& s, const float dy) {
    Rows rows;
    const int n = static_cast<int>(s.tracks.size());
    rows.y.resize(s.tracks.size());
    rows.out.resize(s.tracks.size());
    int first = -1;
    int last = -1;
    for (int i = 0; i < n; ++i)
        if (s.tracks[static_cast<std::size_t>(i)].main) {
            if (first < 0) first = i;
            last = i;
        }
    if (first < 0) {
        first = 0;
        last = n - 1;
    }
    const float through = static_cast<float>(last - first);
    for (int i = 0; i < n; ++i) {
        const auto k = static_cast<std::size_t>(i);
        if (i < first) {
            rows.out[k] = i - first;
            rows.y[k] = -through * dy - 1.6f * dy * static_cast<float>(first - i);
        } else if (i > last) {
            rows.out[k] = i - last;
            rows.y[k] = through * dy + 1.6f * dy * static_cast<float>(i - last);
        } else {
            rows.y[k] = (static_cast<float>(i - first) * 2.0f - through) * dy;
        }
    }
    return rows;
}

float stretch_row(const std::size_t track, const std::size_t count, const float dy) {
    return (static_cast<float>(track) * 2.0f - static_cast<float>(count > 0 ? count - 1 : 0)) * dy;
}

// Px from the content's top left corner.
struct Metrics {
    float width = 0.0f;
    float box_w = 0.0f;
    float dy = 0.0f;     // half the through tracks' spacing
    float top = 0.0f;    // the boxes' top, under the names
    float axis = 0.0f;   // the middle of the through tracks
    float bottom = 0.0f; // the boxes' bottom
    std::vector<float> xs; // the stations' middles
    float height = 0.0f;
};

Face name_face(const Context& context) {
    return face(context, "heading");
}

std::string km_text(const double km) {
    const long tenths = std::lround(km * 10.0);
    return trf("%d.%d km", static_cast<int>(tenths / 10), static_cast<int>(std::labs(tenths) % 10));
}

std::string stretch_label(const LineStretch& s) {
    const std::string blocks = trf("%d block sections", std::max(1, s.blocks));
    return s.km > 0.0 ? km_text(s.km) + " \xC2\xB7 " + blocks : blocks;
}

std::string stretch_notes(const LineStretch& s) {
    std::string notes;
    for (const auto& t : s.tracks) {
        if (t.change.empty()) continue;
        if (!notes.empty()) notes += "; ";
        notes += t.change;
    }
    return notes;
}

Chip control_chip(const LineStation& s) {
    switch (s.control) {
    case LineControl::dsp: return {s.who.empty() ? std::string(tr("DSP")) : trf("DSP: %s", s.who.c_str()), Tone::info, {}};
    case LineControl::dnc: return {s.who.empty() ? std::string(tr("DC")) : trf("DC: %s", s.who.c_str()), Tone::callout, {}};
    case LineControl::automation: return {tr("server automation"), Tone::ok, {}};
    case LineControl::nobody: break;
    }
    return {tr("empty: nobody"), Tone::warn, {}};
}

// Where a stretch's length is written: under its lowest track's trains and under the stations' boxes.
float stretch_label_y(const Metrics& m, const LineStretch& s) {
    return std::max(m.axis + stretch_row(s.tracks.empty() ? 0 : s.tracks.size() - 1, s.tracks.size(), m.dy) + 34.0f, m.bottom + 5.0f);
}

// The narrowest the line is drawn: below it the view scrolls sideways.
float least_width(const LineView& view) {
    const auto n = static_cast<float>(std::max<std::size_t>(1, view.stations.size()));
    return n * 150.0f + (n - 1.0f) * 190.0f + 12.0f;
}

Metrics metrics_of(const LineView& view, const Context& context, const float width) {
    Metrics m;
    m.width = width;
    const std::size_t n = view.stations.size();
    m.box_w = std::clamp(width * 0.12f, 150.0f, 230.0f);
    const float box_h = 90.0f;
    m.dy = box_h * 0.16f;
    const float edge = box_h / 2 - 2.6f * m.dy;
    const float margin = m.box_w / 2 + 6.0f;
    for (std::size_t i = 0; i < n; ++i)
        m.xs.push_back(n > 1 ? margin + static_cast<float>(i) * (width - 2 * margin) / static_cast<float>(n - 1) : width / 2);
    // Every box the same, high enough for the station with the most tracks.
    float up = box_h / 2;
    float down = box_h / 2;
    for (const auto& s : view.stations) {
        const Rows rows = rows_of(s, m.dy);
        for (std::size_t i = 0; i < rows.y.size(); ++i) {
            up = std::max(up, edge - rows.y[i]);
            down = std::max(down, rows.y[i] + edge + (rows.out[i] > 0 ? number_room : 0.0f));
        }
    }
    m.top = 2.0f + name_face(context).size + 5.0f;
    m.axis = m.top + up;
    m.bottom = m.axis + down;
    const float fh = ImGui::GetFrameHeight();
    const float th = ImGui::GetTextLineHeight();
    float lowest = m.bottom;
    for (const auto& s : view.stations) {
        float y = m.bottom + 6.0f + fh + 2.0f;
        if (!s.modes.empty()) y += fh + 2.0f;
        if (s.routes >= 0) y += th + 4.0f;
        if (!s.request.empty()) y += fh + 2.0f;
        lowest = std::max(lowest, y);
    }
    const Face plain = face(context, "");
    for (std::size_t i = 0; i < view.stretches.size() && i + 1 < n; ++i) {
        const auto& s = view.stretches[i];
        float y = stretch_label_y(m, s) + th;
        const std::string notes = stretch_notes(s);
        if (!notes.empty()) {
            const float room = std::max(60.0f, m.xs[i + 1] - m.xs[i] - m.box_w - 20.0f - 28.0f);
            y += text_size(plain, notes, room).y;
        }
        lowest = std::max(lowest, y);
    }
    m.height = std::ceil(lowest + 4.0f);
    return m;
}

// ---------------------------------------------------------------- pieces

// A chip with its top left corner at `p`, as dispatch::chip() draws one at
// the cursor; solid: filled with its colour, its text dark (a request).
void chip_at(ImDrawList* list, const ImVec2 p, const Chip& c, const bool solid) {
    const ImU32 col = tone_colour(c.tone);
    const ImU32 base = ImGui::GetColorU32(ImGuiCol_WindowBg);
    const float h = ImGui::GetFrameHeight() - 2.0f;
    const float w = chip_width(c);
    const ImU32 fill = solid ? col : diagram::mix(col, base, 0.78f);
    const ImU32 ink = solid ? IM_COL32(16, 16, 18, 255) : diagram::mix(col, IM_COL32_WHITE, 0.4f);
    list->AddRectFilled(p, {p.x + w, p.y + h}, fill, h / 2);
    if (!solid) list->AddRect(p, {p.x + w, p.y + h}, diagram::mix(col, base, 0.35f), h / 2);
    if (c.icon.empty()) list->AddCircleFilled({p.x + 7 + h * 0.2f, p.y + h / 2}, h * 0.17f, solid ? ink : col, 12);
    else any_icon(list, c.icon, {p.x + 7 + h * 0.25f, p.y + h / 2}, h * 0.62f, solid ? ink : col, fill);
    list->AddText({std::floor(p.x + 7 + h * 0.55f), std::floor(p.y + (h - ImGui::GetTextLineHeight()) / 2)}, ink, c.text.c_str());
}

// A direction's triangle, its point at (x + dir * length / 2, y).
void direction_mark(ImDrawList* list, const float x, const float y, const int dir, const float length, const float half, const ImU32 colour) {
    const float d = dir < 0 ? -1.0f : 1.0f;
    list->AddTriangleFilled({x - d * length / 2, y - half}, {x + d * length / 2, y}, {x - d * length / 2, y + half}, colour);
}

// Text wrapped in [x0, x1] from `y` down, each line centred. Returns its bottom.
float centred_text(ImDrawList* list, const Face& f, const float x0, const float x1, float y, const ImU32 colour, const std::string& s) {
    const char* at = s.c_str();
    const char* end = at + s.size();
    const float room = std::max(40.0f, x1 - x0);
    while (at < end) {
        const char* stop = f.font->CalcWordWrapPositionA(f.size / f.font->FontSize, at, end, room);
        if (stop == at) ++stop;
        const float w = f.font->CalcTextSizeA(f.size, FLT_MAX, 0.0f, at, stop).x;
        list->AddText(f.font, f.size, {std::floor((x0 + x1 - w) / 2), std::floor(y)}, colour, at, stop);
        y += f.size;
        at = stop;
        while (at < end && (*at == ' ' || *at == '\n')) ++at;
    }
    return y;
}

float held_in(const float centre, const float w, const float left, const float right) {
    return std::min(std::max(centre, left + w / 2 + 2.0f), right - w / 2 - 2.0f);
}

ImU32 lamp_of(const std::string& name) {
    if (name == "off" || name.empty()) return diagram::colour("lamp_off");
    if (name == "yellow_green") return diagram::colour("lamp_yellow"); // its other half: block_light
    return diagram::colour("lamp_" + name);
}

// A three-aspect automatic block: the light at the joint `joint` (1…blocks-1)
// for trains running `dir`.
ImU32 block_lamp(const int joint, const int blocks, const std::set<int>& occupied, const int dir) {
    const int ahead = dir > 0 ? joint : joint - 1;
    const int next = ahead + (dir > 0 ? 1 : -1);
    if (occupied.contains(ahead)) return diagram::colour("lamp_red");
    if (next >= 0 && next < blocks && occupied.contains(next)) return diagram::colour("lamp_yellow");
    return diagram::colour("lamp_green");
}

// A block signal's light; of a yellow and a green together a half each, the yellow above.
void block_light(ImDrawList* list, const ImVec2 at, const float r, const ImU32 col, const bool yellow_green) {
    list->AddCircleFilled(at, r, col, 12);
    if (!yellow_green) return;
    list->PathArcTo(at, r, 0.0f, 3.14159265f, 8);
    list->PathFillConvex(diagram::colour("lamp_green"));
}

// Something on the line the mouse can point at.
struct Target {
    ImRect box;
    LinePick pick;
    bool request = false; // a station's request for control
};

struct Targets {
    std::vector<Target> trains;
    std::vector<Target> requests;
    std::vector<Target> tracks;
    std::vector<Target> stations;
    std::vector<Target> stretches;
};

// ---------------------------------------------------------------- the line

void paint(const LineView& view, Context& context, const Metrics& m, const ImVec2 o, ImDrawList* list, Targets& targets) {
    const ImU32 track = diagram::colour("track");
    const ImU32 occupied = diagram::colour("occupied");
    const ImU32 nodata = diagram::colour("nodata");
    const ImU32 chosen = diagram::colour("selected");
    const ImU32 dim = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    const float fh = ImGui::GetFrameHeight();
    const float th = ImGui::GetTextLineHeight();
    const Face plain = face(context, "");
    const Face name = name_face(context);
    const Face mono = face(context, "mono");
    const float by0 = o.y + m.top;
    const float by1 = o.y + m.bottom;
    const float axis = o.y + m.axis;
    const float left = o.x;
    const float right = o.x + m.width;

    for (std::size_t i = 0; i < view.stations.size(); ++i) {
        const auto& s = view.stations[i];
        const std::string& sid = id_of(s);
        const LinePick pick{LinePickKind::station, sid, {}};
        const float x = o.x + m.xs[i];
        const float bx0 = std::floor(x - m.box_w / 2);
        const float bx1 = std::floor(x + m.box_w / 2);
        const ImRect box{{bx0, by0}, {bx1, by1}};
        const ImVec2 name_size = text_size(name, s.name);
        text_at(list, name, {x - name_size.x / 2, o.y + 2.0f}, name_colour, s.name);
        list->AddRectFilled(box.Min, box.Max, box_fill, 4.0f);
        if (view.selected == pick) list->AddRect(box.Min, box.Max, chosen, 4.0f, 0, 2.0f);
        else list->AddRect(box.Min, box.Max, view.hovered == pick ? diagram::mix(box_edge, IM_COL32_WHITE, 0.4f) : box_edge, 4.0f);
        targets.stations.push_back({box, pick});
        context.rects[view.id + ":station:" + sid] = box;

        const Rows rows = rows_of(s, m.dy);
        for (std::size_t k = 0; k < s.tracks.size(); ++k) {
            const auto& t = s.tracks[k];
            const float yy = std::floor(axis + rows.y[k]) + 0.5f;
            const float inset = rows.out[k] == 0 ? 0.0f : std::min(22.0f * static_cast<float>(std::abs(rows.out[k])), m.box_w / 2 - 36.0f);
            const float xa = bx0 + 12.0f + inset;
            const float xb = bx1 - 12.0f - inset;
            const bool busy = t.occupied || !t.trains.empty();
            list->AddLine({xa, yy}, {xb, yy}, s.nodata ? nodata : busy ? occupied : track, 3.0f);
            if (rows.out[k] != 0) {
                // Joined to the row next to it towards the through tracks.
                const float yn = std::floor(axis + rows.y[rows.out[k] < 0 ? k + 1 : k - 1]) + 0.5f;
                list->AddLine({xa - 10.0f, yn}, {xa, yy}, s.nodata ? nodata : track, 2.0f);
                list->AddLine({xb, yy}, {xb + 10.0f, yn}, s.nodata ? nodata : track, 2.0f);
            }
            if (!view.train_numbers || t.trains.empty()) continue;
            float total = 0.0f;
            for (const auto& train : t.trains) total += text_size(mono, train.number).x + 8.0f;
            float tx = std::floor((xa + xb - (total - 8.0f)) / 2);
            for (const auto& train : t.trains) {
                const ImVec2 size = text_size(mono, train.number);
                const ImRect number{{tx - 2.0f, yy + 2.0f}, {tx + size.x + 2.0f, yy + 3.0f + size.y}};
                text_at(list, mono, {tx, yy + 3.0f}, occupied, train.number);
                if (view.selected_train == train.number) list->AddRect(number.Min, number.Max, chosen, 2.0f, 0, 1.5f);
                targets.trains.push_back({number, {LinePickKind::train, train.number, {}}});
                context.rects[view.id + ":train:" + train.number] = number;
                tx += size.x + 8.0f;
            }
        }

        // Under the box: who controls it, its modes, its routes, its request.
        float yy = by1 + 6.0f;
        const Chip control = control_chip(s);
        const float cw = chip_width(control);
        chip_at(list, {std::floor(held_in(x, cw, left, right) - cw / 2), yy}, control, false);
        yy += fh + 2.0f;
        if (!s.modes.empty()) {
            float total = 0.0f;
            for (const auto& c : s.modes) total += chip_width(c) + 6.0f;
            total -= 6.0f;
            float xx = std::floor(held_in(x, total, left, right) - total / 2);
            for (const auto& c : s.modes) {
                chip_at(list, {xx, yy}, c, false);
                xx += chip_width(c) + 6.0f;
            }
            yy += fh + 2.0f;
        }
        if (s.routes >= 0) {
            const std::string routes = trf("routes: %d", s.routes) + " \xC2\xB7 " + km_text(s.km);
            const float w = text_size(plain, routes).x;
            text_at(list, plain, {held_in(x, w, left, right) - w / 2, yy + 2.0f}, dim, routes);
            yy += th + 4.0f;
        }
        if (!s.request.empty()) {
            const Chip request{s.request, Tone::warn, "bell"};
            const float w = chip_width(request);
            const ImVec2 p{std::floor(held_in(x, w, left, right) - w / 2), yy + 2.0f};
            chip_at(list, p, request, true);
            const ImRect at{p, {p.x + w, p.y + fh - 2.0f}};
            targets.requests.push_back({at, pick, true});
            context.rects[view.id + ":request:" + sid] = at;
        }
    }

    for (std::size_t i = 0; i < view.stretches.size() && i + 1 < view.stations.size(); ++i) {
        const auto& s = view.stretches[i];
        const std::string sid = id_of(view, i);
        const float xa = o.x + m.xs[i] + m.box_w / 2 + 10.0f;
        const float xb = o.x + m.xs[i + 1] - m.box_w / 2 - 10.0f;
        const int blocks = std::max(1, s.blocks);
        const float length = (xb - xa) / static_cast<float>(blocks);
        const ImRect whole{{xa - 6.0f, by0 - 2.0f}, {xb + 6.0f, by1 + 2.0f}};
        const LinePick pick{LinePickKind::stretch, sid, {}};
        targets.stretches.push_back({whole, pick});
        context.rects[view.id + ":stretch:" + sid] = whole;
        if (view.selected == pick) list->AddRect(whole.Min, whole.Max, chosen, 4.0f, 0, 2.0f);
        for (std::size_t k = 0; k < s.tracks.size(); ++k) {
            const auto& t = s.tracks[k];
            const float yy = std::floor(axis + stretch_row(k, s.tracks.size(), m.dy)) + 0.5f;
            const bool upper = k * 2 < s.tracks.size(); // its signals and trains above it, the lower tracks' under
            const float side = upper ? -1.0f : 1.0f;
            const float d = t.dir < 0 ? -1.0f : 1.0f;
            std::set<int> busy = t.occupied;
            for (const auto& train : t.trains) busy.insert(std::clamp(train.block, 0, blocks - 1));
            const LinePick track_pick{LinePickKind::track, sid, t.name};
            const ImRect band{{xa - 4.0f, yy - 11.0f}, {xb + 4.0f, yy + 11.0f}};
            targets.tracks.push_back({band, track_pick});
            if (view.selected == track_pick) list->AddRect(band.Min, band.Max, chosen, 3.0f, 0, 1.5f);
            for (int b = 0; b < blocks; ++b) {
                const ImU32 col = t.nodata ? nodata : busy.contains(b) ? occupied : track;
                list->AddLine({xa + static_cast<float>(b) * length + 2.5f, yy}, {xa + static_cast<float>(b + 1) * length - 2.5f, yy}, col, 4.0f);
            }
            for (int b = 1; b < blocks; ++b) {
                const float xx = std::floor(xa + static_cast<float>(b) * length) + 0.5f;
                list->AddLine({xx, yy - 6.0f}, {xx, yy + 6.0f}, diagram::colour("joint"), 1.5f);
                if (!view.block_signals) continue;
                const auto lamp = static_cast<std::size_t>(b - 1);
                const ImU32 col = lamp < t.lamps.size() ? lamp_of(t.lamps[lamp]) : t.nodata ? nodata : block_lamp(b, blocks, busy, t.dir);
                block_light(list, {xx - d * 5.0f, yy + side * 9.0f}, 3.6f, col, lamp < t.lamps.size() && t.lamps[lamp] == "yellow_green");
            }
            const ImU32 arrow = t.dir == t.normal_dir && t.change.empty() ? arrow_colour : diagram::colour("warn");
            direction_mark(list, (d > 0 ? xb + 5.0f : xa - 5.0f) - d * 1.5f, yy, t.dir, 9.0f, 6.0f, arrow);
            if (!view.train_numbers) continue;
            for (const auto& on : t.trains) {
                diagram::TrainTag tag;
                tag.number = on.train.number;
                tag.kind = on.train.kind;
                tag.dir = on.train.dir != 0 ? on.train.dir : t.dir;
                if (view.delays) tag.delay = on.train.delay;
                const float tx = xa + (static_cast<float>(std::clamp(on.block, 0, blocks - 1)) + 0.5f) * length;
                const ImRect badge = diagram::draw_train_badge(list, {tx, yy + side * 23.0f}, tag, nullptr, 13.0f, badge_back);
                // On the badge itself: a frame around it would touch the block signals beside it.
                if (view.selected_train == tag.number)
                    list->AddRect({badge.Min.x - 1.0f, badge.Min.y - 1.0f}, {badge.Max.x + 1.0f, badge.Max.y + 1.0f}, chosen, 2.0f, 0, 2.5f);
                targets.trains.push_back({badge, {LinePickKind::train, tag.number, {}}});
                context.rects[view.id + ":train:" + tag.number] = badge;
            }
        }
        const float label_y = o.y + stretch_label_y(m, s);
        const std::string label = stretch_label(s);
        const float lw = text_size(plain, label).x;
        text_at(list, plain, {(xa + xb - lw) / 2, label_y}, dim, label);
        const std::string notes = stretch_notes(s);
        if (!notes.empty()) centred_text(list, plain, xa + 14.0f, xb - 14.0f, label_y + th, diagram::colour("warn"), notes);
    }
}

// The view's own switches sent by a toolbar drawn before it: applied and taken out of the list.
void apply_switches(LineView& view, Context& context) {
    const std::string show = view.id + ".show:";
    const std::string zoom = view.id + ".zoom:";
    std::erase_if(context.actions, [&](const std::string& action) {
        if (action.starts_with(show)) {
            const std::string_view what = std::string_view(action).substr(show.size());
            if (what == "numbers") view.train_numbers = !view.train_numbers;
            else if (what == "delays") view.delays = !view.delays;
            else if (what == "signals") view.block_signals = !view.block_signals;
            else return false;
            return true;
        }
        if (action.starts_with(zoom)) {
            int percent = 0;
            bool digits = false;
            for (const char ch : std::string_view(action).substr(zoom.size())) {
                if (ch >= '0' && ch <= '9') {
                    percent = std::min(1000, percent * 10 + (ch - '0'));
                    digits = true;
                } else if (digits) {
                    break;
                }
            }
            view.zoom = digits ? std::clamp(static_cast<float>(percent) / 100.0f, 0.25f, 8.0f) : 1.0f;
            return true;
        }
        return false;
    });
}

const char* kind_word(const LinePickKind kind) {
    switch (kind) {
    case LinePickKind::station: return "station";
    case LinePickKind::stretch: return "stretch";
    case LinePickKind::track: return "track";
    case LinePickKind::train: return "train";
    case LinePickKind::none: break;
    }
    return "none";
}

std::string pick_text(const LinePick& pick) {
    std::string out = std::string(kind_word(pick.kind)) + ":" + pick.key;
    if (pick.kind == LinePickKind::track) out += ":" + pick.track;
    return out;
}

} // namespace

float line_height(const LineView& view, const Context& context, const float width) {
    const float content_w = std::max(std::floor(width * std::max(view.zoom, 0.25f)), least_width(view));
    const float bar = content_w > width + 0.5f ? ImGui::GetStyle().ScrollbarSize : 0.0f; // scrolled sideways
    return metrics_of(view, context, content_w).height + bar;
}

void draw_line(LineView& view, Context& context, const ImVec2 size) {
    apply_switches(view, context);
    const ImGuiStyle& style = ImGui::GetStyle();
    const float w = size.x > 0.0f ? size.x : std::max(40.0f, ImGui::GetContentRegionAvail().x);
    float content_w = std::max(std::floor(w * std::max(view.zoom, 0.25f)), least_width(view));
    Metrics m = metrics_of(view, context, content_w);
    const bool across = content_w > w + 0.5f; // wider than the window: scrolled sideways
    float h = size.y > 0.0f ? size.y : m.height + (across ? style.ScrollbarSize : 0.0f);
    if (!across && size.y > 0.0f && m.height > size.y + 0.5f) {
        // Higher than its place: scrolled down, the line beside the scrollbar.
        content_w = std::max(least_width(view), w - style.ScrollbarSize);
        m = metrics_of(view, context, content_w);
    }
    if (ImGui::BeginChild(("##" + view.id).c_str(), {w, h}, ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar)) {
        const ImVec2 o = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("##line", {content_w, m.height},
                               ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
        const bool hovered = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
        Targets targets;
        paint(view, context, m, o, ImGui::GetWindowDrawList(), targets);
        const Target* hit = nullptr;
        if (hovered) {
            const ImVec2 mouse = ImGui::GetIO().MousePos;
            for (const auto* group : {&targets.trains, &targets.requests, &targets.tracks, &targets.stations, &targets.stretches}) {
                for (const auto& t : *group)
                    if (!hit && t.box.Contains(mouse)) hit = &t;
            }
        }
        view.hovered = hit ? hit->pick : LinePick{};
        if (hit && hit->request) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) context.actions.push_back(view.id + ".request:" + hit->pick.key);
        } else if (hit) {
            const LinePick& pick = hit->pick;
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                if (pick.kind == LinePickKind::train) view.selected_train = pick.key;
                else view.selected = pick;
                context.actions.push_back(view.id + ".select:" + pick_text(pick));
            }
            // A track opens and shows the menu of its stretch.
            LinePick whole = pick;
            if (whole.kind == LinePickKind::track) whole = {LinePickKind::stretch, pick.key, {}};
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && whole.kind != LinePickKind::stretch)
                context.actions.push_back(view.id + ".open:" + pick_text(whole));
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) context.actions.push_back(view.id + ".menu:" + pick_text(whole));
        } else if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && view.selected.kind != LinePickKind::none) {
            view.selected = {};
            context.actions.push_back(view.id + ".select:none");
        }
    }
    ImGui::EndChild();
}

// ---------------------------------------------------------------- the legend

namespace {

// A piece of a legend's words: text, or a direction's triangle between them.
struct Piece {
    std::string text;
    int arrow = 0;
};

float pieces_width(const std::vector<Piece>& pieces) {
    float w = 0.0f;
    for (const auto& p : pieces) w += p.arrow != 0 ? 18.0f : ImGui::CalcTextSize(p.text.c_str()).x;
    return w;
}

void pieces_at(ImDrawList* list, ImVec2 at, const ImU32 colour, const std::vector<Piece>& pieces) {
    for (const auto& p : pieces) {
        if (p.arrow != 0) {
            direction_mark(list, at.x + 9.0f, at.y + ImGui::GetTextLineHeight() / 2, p.arrow, 9.0f, 5.0f, colour);
            at.x += 18.0f;
            continue;
        }
        list->AddText({std::floor(at.x), std::floor(at.y)}, colour, p.text.c_str());
        at.x += ImGui::CalcTextSize(p.text.c_str()).x;
    }
}

enum class Symbol : std::uint8_t { free, occupied, lamps, arrow, arrow_asked, chosen, chip_dc, chip_dsp, chip_empty, request, passenger, freight };

void symbol_at(ImDrawList* list, const Symbol symbol, const ImRect& box, const int odd_dir) {
    const ImU32 window = ImGui::GetColorU32(ImGuiCol_WindowBg);
    const float x0 = box.Min.x;
    const float x1 = box.Max.x;
    const float cy = std::floor((box.Min.y + box.Max.y) / 2) + 0.5f;
    const auto pill = [&](const ImU32 col, const bool solid) {
        const float r = box.GetHeight() / 2 - 2.0f;
        list->AddRectFilled({x0 + 2, box.Min.y + 2}, {x1 - 2, box.Max.y - 2}, solid ? col : diagram::mix(col, window, 0.78f), r);
        if (!solid) list->AddRect({x0 + 2, box.Min.y + 2}, {x1 - 2, box.Max.y - 2}, col, r);
        else diagram::draw_icon(list, "bell", {(x0 + x1) / 2, cy}, r * 1.5f, IM_COL32(16, 16, 18, 255), col);
    };
    const auto badge = [&](const diagram::TrainKind kind, const int dir) {
        diagram::TrainTag tag;
        tag.number = "24";
        tag.dir = dir;
        tag.kind = kind;
        diagram::draw_train_badge(list, {(x0 + x1) / 2, cy}, tag, nullptr, 13.0f, badge_back);
    };
    switch (symbol) {
    case Symbol::free: list->AddLine({x0, cy}, {x1, cy}, diagram::colour("track"), 4.0f); break;
    case Symbol::occupied: list->AddLine({x0, cy}, {x1, cy}, diagram::colour("occupied"), 4.0f); break;
    case Symbol::lamps: {
        const char* colours[] = {"lamp_green", "lamp_yellow", "lamp_red"};
        for (int i = 0; i < 3; ++i) list->AddCircleFilled({x0 + 6.0f + static_cast<float>(i) * 12.0f, cy}, 5.0f, diagram::colour(colours[i]), 16);
        break;
    }
    case Symbol::arrow:
    case Symbol::arrow_asked:
        list->AddLine({x0 + 2, cy}, {x1 - 10, cy}, diagram::colour("track"), 4.0f);
        direction_mark(list, x1 - 5.0f, cy, +1, 9.0f, 6.0f, symbol == Symbol::arrow ? arrow_colour : diagram::colour("warn"));
        break;
    case Symbol::chosen: list->AddRect({x0 + 4, box.Min.y}, {x1 - 4, box.Max.y}, diagram::colour("selected"), 3.0f, 0, 2.0f); break;
    case Symbol::chip_dc: pill(diagram::colour("callout"), false); break;
    case Symbol::chip_dsp: pill(diagram::colour("info"), false); break;
    case Symbol::chip_empty: pill(diagram::colour("warn"), false); break;
    case Symbol::request: pill(diagram::colour("warn"), true); break;
    case Symbol::passenger: badge(diagram::TrainKind::passenger, odd_dir); break;
    case Symbol::freight: badge(diagram::TrainKind::freight, -odd_dir); break;
    }
}

} // namespace

namespace {

std::vector<std::pair<Symbol, std::vector<Piece>>> line_legend_entries(const int odd) {
    return {
        {Symbol::free, {{tr("block section free")}}},
        {Symbol::occupied, {{tr("occupied (a block section)")}}},
        {Symbol::lamps, {{tr("block signals' lights")}}},
        {Symbol::arrow, {{tr("the stretch's direction")}}},
        {Symbol::arrow_asked, {{tr("a change asked for")}}},
        {Symbol::chosen, {{tr("chosen (on the line)")}}},
        {Symbol::chip_dc, {{tr("DC: the DNC controls")}}},
        {Symbol::chip_dsp, {{tr("DSP: autonomous")}}},
        {Symbol::chip_empty, {{tr("empty station: nobody")}}},
        {Symbol::request, {{tr("a request for control")}}},
        {Symbol::passenger, {{tr("pass."), 0}, {{}, odd}, {tr("odd (a train)"), 0}}},
        {Symbol::freight, {{tr("frt."), 0}, {{}, -odd}, {tr("even (a train)"), 0}}},
    };
}

constexpr float legend_symbol_w = 36.0f;
constexpr float legend_lead = legend_symbol_w + 8.0f;

// As many in a row as fit whole, `columns` at the most.
int line_legend_per_row(const std::vector<std::pair<Symbol, std::vector<Piece>>>& entries, const int columns, const float width) {
    float widest = 1.0f;
    for (const auto& [symbol, words] : entries) widest = std::max(widest, legend_lead + pieces_width(words) + 14.0f);
    return std::clamp(static_cast<int>(width / widest), 1, std::max(1, columns));
}

} // namespace

float line_legend_height(const int columns, const float width) {
    const auto entries = line_legend_entries(+1);
    const int per_row = line_legend_per_row(entries, columns, std::max(40.0f, width));
    const int rows = (static_cast<int>(entries.size()) + per_row - 1) / per_row;
    return static_cast<float>(rows) * (ImGui::GetTextLineHeight() + 6.0f);
}

void draw_line_legend(Context&, const int columns, const int odd_dir) {
    const int odd = odd_dir < 0 ? -1 : +1;
    const auto entries = line_legend_entries(odd);
    const float symbol_w = legend_symbol_w;
    const float lead = legend_lead;
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const float width = std::max(40.0f, ImGui::GetContentRegionAvail().x);
    const int per_row = line_legend_per_row(entries, columns, width);
    const float cell = width / static_cast<float>(per_row);
    const float row_h = ImGui::GetTextLineHeight() + 6.0f;
    auto* list = ImGui::GetWindowDrawList();
    int i = 0;
    for (const auto& [symbol, words] : entries) {
        const float x = std::floor(start.x + static_cast<float>(i % per_row) * cell);
        const float y = start.y + static_cast<float>(i / per_row) * row_h;
        symbol_at(list, symbol, {{x, y + 2.0f}, {x + symbol_w, y + row_h - 2.0f}}, odd);
        pieces_at(list, {x + lead, y + 3.0f}, ImGui::GetColorU32(ImGuiCol_Text), words);
        ++i;
    }
    const int rows = (i + per_row - 1) / per_row;
    ImGui::Dummy({width, static_cast<float>(rows) * row_h});
}

// ---------------------------------------------------------------- a change of direction

namespace {

// One picture of the track: its name above, the joints, the arrow at the end
// trains run to, the stations at its ends and the direction in words.
void direction_strip(ImDrawList* list, const Context& context, const ImVec2 p, const float w, const char* title, const DirectionChange& c,
                     const int dir, const ImU32 colour) {
    const Face bold = face(context, "bold");
    const Face plain = face(context, "");
    const ImU32 dim = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    text_at(list, bold, p, ImGui::GetColorU32(ImGuiCol_Text), title);
    const float yy = std::floor(p.y + 32.0f) + 0.5f;
    const float d = dir < 0 ? -1.0f : 1.0f;
    list->AddLine({p.x + 8.0f, yy}, {p.x + w - 8.0f, yy}, diagram::colour("track"), 4.0f);
    const int blocks = std::max(1, c.blocks);
    for (int k = 1; k < blocks; ++k) {
        const float xx = std::floor(p.x + 8.0f + static_cast<float>(k) * (w - 16.0f) / static_cast<float>(blocks)) + 0.5f;
        list->AddLine({xx, yy - 6.0f}, {xx, yy + 6.0f}, diagram::colour("joint"), 1.5f);
    }
    direction_mark(list, (d > 0 ? p.x + w - 4.0f : p.x + 4.0f) - d * 3.5f, yy, dir, 11.0f, 7.0f, colour);
    const float ty = p.y + 44.0f;
    text_at(list, plain, {p.x + 8.0f, ty}, dim, c.left);
    text_at(list, plain, {p.x + w - 8.0f - text_size(plain, c.right).x, ty}, dim, c.right);
    // «нечётное ▶» or «◀ чётное»: the triangle on the side trains run to.
    const std::string word = (dir < 0 ? -1 : +1) == (c.odd_dir < 0 ? -1 : +1) ? tr("odd (a direction)") : tr("even (a direction)");
    const float ww = text_size(bold, word).x;
    const float total = ww + 16.0f;
    const float x0 = std::floor(p.x + (w - total) / 2);
    text_at(list, bold, {d > 0 ? x0 : x0 + 16.0f, ty}, colour, word);
    direction_mark(list, d > 0 ? x0 + total - 5.0f : x0 + 5.0f, ty + bold.size / 2, dir, 9.0f, 5.0f, colour);
}

} // namespace

void draw_direction_change(const DirectionChange& change, Context& context) {
    auto* list = ImGui::GetWindowDrawList();
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const float width = std::max(40.0f, ImGui::GetContentRegionAvail().x);
    const float strip_h = 44.0f + ImGui::GetTextLineHeight() + 4.0f;
    const ImU32 text = ImGui::GetColorU32(ImGuiCol_Text);
    const Face big = face(context, "heading");
    // Side by side with an arrow between them; one under the other where the window is narrow.
    if (width >= 2 * 280.0f + 60.0f) {
        const float w = std::floor((width - 60.0f) / 2);
        direction_strip(list, context, start, w, tr("Now"), change, change.now, arrow_colour);
        const ImVec2 size = text_size(big, "\xE2\x86\x92");
        text_at(list, big, {start.x + w + 30.0f - size.x / 2, start.y + 32.0f - size.y / 2}, text, "\xE2\x86\x92");
        direction_strip(list, context, {start.x + w + 60.0f, start.y}, w, tr("After the change"), change, change.after, diagram::colour("warn"));
        ImGui::Dummy({width, strip_h});
        return;
    }
    direction_strip(list, context, start, width, tr("Now"), change, change.now, arrow_colour);
    direction_strip(list, context, {start.x, start.y + strip_h + 6.0f}, width, tr("After the change"), change, change.after,
                    diagram::colour("warn"));
    ImGui::Dummy({width, 2 * strip_h + 6.0f});
}

// ---------------------------------------------------------------- from a scene

namespace {

std::string text(const Value& o, const char* key) {
    const auto* v = o.is_object() ? o.find(key) : nullptr;
    return v && v->is_string() ? v->string : std::string();
}
double number(const Value& o, const char* key, const double fallback) {
    const auto* v = o.is_object() ? o.find(key) : nullptr;
    return v && v->is_number() ? v->number : fallback;
}
bool flag(const Value& o, const char* key, const bool fallback = false) {
    const auto* v = o.is_object() ? o.find(key) : nullptr;
    return v && v->is_boolean() ? v->boolean : fallback;
}
const std::vector<Value>& list_of(const Value& o, const char* key) {
    static const std::vector<Value> none;
    const auto* v = o.is_object() ? o.find(key) : nullptr;
    return v && v->is_array() ? v->items : none;
}
std::string string_of(const Value& v) {
    if (v.is_string()) return v.string;
    if (v.is_number()) {
        const auto whole = static_cast<long long>(v.number);
        return static_cast<double>(whole) == v.number ? std::to_string(whole) : std::to_string(v.number);
    }
    return {};
}

// Main tracks are numbered in Roman numerals, the others in Arabic ones.
bool roman(const std::string& name) {
    return !name.empty() && name.find_first_not_of("IVX") == std::string::npos;
}

LineTrain train_of(const Value& v) {
    LineTrain train;
    if (!v.is_object()) {
        train.number = string_of(v);
        return train;
    }
    if (const auto* n = v.find("number")) train.number = string_of(*n);
    train.kind = diagram::train_kind_from(text(v, "kind")).value_or(diagram::TrainKind::other);
    train.dir = static_cast<int>(number(v, "dir", 0.0));
    train.delay = text(v, "delay");
    return train;
}

LineControl control_of(const std::string& name) {
    if (name == "dc" || name == "dnc") return LineControl::dnc;
    if (name == "auto" || name == "automation") return LineControl::automation;
    if (name == "nobody" || name == "empty") return LineControl::nobody;
    return LineControl::dsp;
}

LineStation station_of(const Value& v) {
    LineStation s;
    s.name = text(v, "name");
    s.id = text(v, "id");
    s.km = number(v, "km", 0.0);
    s.control = control_of(text(v, "control"));
    s.who = text(v, "who");
    for (const auto& c : list_of(v, "modes")) {
        if (c.is_array() && !c.items.empty())
            s.modes.push_back({string_of(c.items[0]), c.items.size() > 1 ? tone_from(string_of(c.items[1])) : Tone::neutral, {}});
        else s.modes.push_back(chip_from(c));
    }
    s.routes = static_cast<int>(number(v, "routes", -1.0));
    s.request = text(v, "request");
    s.nodata = flag(v, "nodata");
    for (const auto& t : list_of(v, "tracks")) {
        LineStationTrack track;
        if (t.is_object()) {
            track.name = text(t, "name");
            track.main = flag(t, "main", roman(track.name));
            track.occupied = flag(t, "occupied");
            if (const auto* one = t.find("train")) track.trains.push_back(train_of(*one));
            for (const auto& more : list_of(t, "trains")) track.trains.push_back(train_of(more));
        } else {
            track.name = string_of(t);
            track.main = roman(track.name);
        }
        s.tracks.push_back(std::move(track));
    }
    return s;
}

LineStretch stretch_of(const Value& v) {
    LineStretch s;
    s.id = text(v, "id");
    s.blocks = static_cast<int>(number(v, "blocks", 4.0));
    s.km = number(v, "km", 0.0);
    for (const auto& t : list_of(v, "tracks")) {
        LineStretchTrack track;
        track.name = text(t, "name");
        track.dir = number(t, "dir", 1.0) < 0.0 ? -1 : +1;
        track.normal_dir = number(t, "normal", static_cast<double>(track.dir)) < 0.0 ? -1 : +1;
        for (const auto& b : list_of(t, "occupied"))
            if (b.is_number()) track.occupied.insert(static_cast<int>(b.number));
        for (const auto& l : list_of(t, "lamps")) track.lamps.push_back(string_of(l));
        track.change = text(t, "change");
        track.nodata = flag(t, "nodata");
        for (const auto& on : list_of(t, "trains")) track.trains.push_back({static_cast<int>(number(on, "block", 0.0)), train_of(on)});
        s.tracks.push_back(std::move(track));
    }
    return s;
}

} // namespace

LineView line_from(const Value& value) {
    LineView view;
    if (!value.is_object()) return view;
    if (const auto id = text(value, "id"); !id.empty()) view.id = id;
    view.zoom = static_cast<float>(number(value, "zoom", 1.0));
    view.train_numbers = flag(value, "train_numbers", true);
    view.delays = flag(value, "delays", true);
    view.block_signals = flag(value, "block_signals", true);
    for (const auto& s : list_of(value, "stations")) view.stations.push_back(station_of(s));
    for (const auto& s : list_of(value, "stretches")) view.stretches.push_back(stretch_of(s));
    if (const auto& chosen = list_of(value, "selected"); chosen.size() >= 2) {
        const std::string kind = string_of(chosen[0]);
        view.selected.key = string_of(chosen[1]);
        if (kind == "station") view.selected.kind = LinePickKind::station;
        else if (kind == "stretch") view.selected.kind = LinePickKind::stretch;
        else if (kind == "track" && chosen.size() > 2) {
            view.selected.kind = LinePickKind::track;
            view.selected.track = string_of(chosen[2]);
        } else view.selected.key.clear();
    }
    if (const auto* train = value.find("selected_train")) view.selected_train = string_of(*train);
    return view;
}

DirectionChange direction_change_from(const Value& value) {
    DirectionChange change;
    change.left = text(value, "left");
    change.right = text(value, "right");
    change.blocks = static_cast<int>(number(value, "blocks", 4.0));
    change.now = number(value, "now", 1.0) < 0.0 ? -1 : +1;
    change.after = number(value, "after", static_cast<double>(-change.now)) < 0.0 ? -1 : +1;
    change.odd_dir = number(value, "odd", 1.0) < 0.0 ? -1 : +1;
    return change;
}

namespace {

struct LegendOptions {
    int columns = 6;
    int odd_dir = +1;
};

} // namespace

void register_line_blocks() {
    register_block("line", [](Block& b, Context& context) {
        if (!b.model && b.data) b.model = std::make_shared<LineView>(line_from(*b.data));
        auto* view = static_cast<LineView*>(b.model.get());
        if (!view) return;
        float h = b.height;
        if (h < 0.0f) {
            // The window's rest less that much, but never lower than the line: a low window scrolls instead.
            const ImVec2 room = ImGui::GetContentRegionAvail();
            h = std::max(line_height(*view, context, b.width > 0.0f ? b.width : std::max(40.0f, room.x)), room.y + h);
        }
        draw_line(*view, context, {b.width, h});
    });
    register_block("line_legend", [](Block& b, Context& context) {
        if (!b.model && b.data) {
            auto options = std::make_shared<LegendOptions>();
            options->columns = static_cast<int>(number(*b.data, "columns", 6.0));
            options->odd_dir = number(*b.data, "odd", 1.0) < 0.0 ? -1 : +1;
            b.model = options;
        }
        const auto* options = static_cast<const LegendOptions*>(b.model.get());
        draw_line_legend(context, options ? options->columns : 6, options ? options->odd_dir : +1);
    });
    register_block("direction_change", [](Block& b, Context& context) {
        if (!b.model && b.data) b.model = std::make_shared<DirectionChange>(direction_change_from(*b.data));
        if (const auto* change = static_cast<const DirectionChange*>(b.model.get())) draw_direction_change(*change, context);
    });
}

} // namespace openrts::dispatch

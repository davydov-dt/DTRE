// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "air_inspector.hpp"

#include "ui_text.hpp"

#include <openrts/simulation/train.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <string_view>
#include <utility>

#ifdef OPENRTS_HAS_IMGUI
#include <imgui.h>
#include <openrts/ui/game_view.hpp>
#include <openrts/ui/layout.hpp>
#endif

namespace openrts::viewer {
namespace {

using simulation::AirChamber;
using simulation::AirInspection;
using simulation::AirLink;
using simulation::AirPiston;

constexpr std::size_t capacity = 1200; // samples: 120 s at 10 a second
constexpr double sample_every = 0.1;   // s of the air's time
constexpr float spans[] = {30.0f, 60.0f, 120.0f};
constexpr float fill_top = 9.0f;       // atm: a chamber's fill full
constexpr float atm_mpa = 0.0980665f;  // kgf/cm² in MPa
constexpr int most_series = 8;         // a graph's colours

// The names the code compares (openrts/pneumatics/inspect.hpp's keys).
constexpr std::string_view atmosphere = "ATM: atmosphere";
constexpr std::string_view brake_pipe = "BP: brake pipe";

[[nodiscard]] bool is(const char* name, std::string_view key) { return name && key == name; }

// "SC: spool chamber" in the interface's language: its short part, a
// pipe cell with its number ("ТМ 2").
[[nodiscard]] std::string short_name(const AirChamber& c) {
    const std::string text = tr(c.name);
    const auto colon = text.find(": ");
    std::string out = colon == std::string::npos ? text : text.substr(0, colon);
    if (c.number > 0) out += " " + std::to_string(c.number);
    if (c.old_model) out += "*";
    return out;
}

// The whole name, a numbered one's number after its short part.
[[nodiscard]] std::string full_name(const char* name, const int number) {
    std::string text = tr(name);
    if (number <= 0) return text;
    const auto colon = text.find(": ");
    if (colon == std::string::npos) return text + " " + std::to_string(number);
    return text.substr(0, colon) + " " + std::to_string(number) + text.substr(colon);
}

[[nodiscard]] std::string chamber_name(const AirChamber& c) {
    std::string text = full_name(c.name, c.number);
    if (c.old_model) text += tr(" (the old model)");
    return text;
}

[[nodiscard]] std::string link_name(const AirLink& l) { return full_name(l.name, l.number); }

[[nodiscard]] std::string shape_of(const AirInspection& a) {
    std::string out;
    for (const auto& c : a.chambers) out += std::string(c.name) + "#" + std::to_string(c.number) + (c.old_model ? "*" : "") + "|";
    out += "/";
    for (const auto& p : a.pistons) out += std::string(p.name) + "|";
    out += "/";
    for (const auto& l : a.links) out += std::string(l.name) + "#" + std::to_string(l.number) + "|";
    return out;
}

// The parts drawn on the graphs when the window opens.
[[nodiscard]] bool plotted_at_first(const AirChamber& c, const int tee) {
    if (c.outside) return false;
    if (is(c.name, brake_pipe)) return c.number == tee;
    for (const auto key : {"SC: spool chamber", "WC: working chamber", "AR: auxiliary reservoir", "BC: brake cylinder", "ER: equalising reservoir"})
        if (is(c.name, key)) return true;
    return false;
}
[[nodiscard]] bool plotted_at_first(const AirPiston& p) {
    for (const auto key : {"diaphragm 7", "softness valve 36", "main piston", "relay's equalising piston (395)"})
        if (is(p.name, key)) return true;
    return false;
}
[[nodiscard]] bool plotted_at_first(const AirLink& l) {
    for (const auto key : {"holes 27", "plunger (holes 15, 14)", "hole 40 (softness valve 36)", "hole 41 (check valve 45)", "brake valve",
                           "cylinder's exhaust (holes 24, 47)", "relay's supply valve", "relay's exhaust valve"})
        if (is(l.name, key)) return true;
    return false;
}

#ifdef OPENRTS_HAS_IMGUI

// The dark surface's colours (the charts' palette).
constexpr ImU32 rgb(const unsigned value, const unsigned alpha = 255) {
    return IM_COL32((value >> 16) & 0xff, (value >> 8) & 0xff, value & 0xff, alpha);
}
constexpr ImU32 surface = rgb(0x191919);
constexpr ImU32 box_fill = rgb(0x232a33);
constexpr ImU32 outside_fill = rgb(0x1d1d1d);
constexpr ImU32 ink = rgb(0xefefef);
constexpr ImU32 ink_soft = rgb(0x9c9c9c);
constexpr ImU32 grid = rgb(0x303030);
constexpr ImU32 axis = rgb(0x474747);
constexpr ImU32 pressure_bar = rgb(0x338ced);
constexpr ImU32 flowing = rgb(0xe76624);
constexpr ImU32 series_colours[most_series] = {rgb(0x338ced), rgb(0xe76624), rgb(0x00a888), rgb(0xd28e05),
                                               rgb(0xe24d8b), rgb(0x0aac23), rgb(0x9887ef), rgb(0xeb6263)};

ImVec2 operator+(const ImVec2 a, const ImVec2 b) { return {a.x + b.x, a.y + b.y}; }
ImVec2 operator-(const ImVec2 a, const ImVec2 b) { return {a.x - b.x, a.y - b.y}; }
ImVec2 operator*(const ImVec2 a, const float k) { return {a.x * k, a.y * k}; }

// Where a chamber stands on the schema (0..1 of its width and height):
// the 483's and the 395's by their names; the pipe's cells in the top row.
std::optional<ImVec2> fixed_place(const char* name) {
    static const std::map<std::string_view, ImVec2> places = {
        // The 483: its magistral part over its main part.
        {"C26: under cuff 26's lip", {0.26f, 0.38f}},
        {"MC: magistral chamber", {0.46f, 0.38f}},
        {"K: cavity K", {0.66f, 0.38f}},
        {"QSC: quick service chamber", {0.14f, 0.62f}},
        {"SC: spool chamber", {0.46f, 0.62f}},
        {"WC: working chamber", {0.76f, 0.62f}},
        {"BC: brake cylinder", {0.30f, 0.86f}},
        {"BV: past the brake valve", {0.52f, 0.86f}},
        {"AR: auxiliary reservoir", {0.76f, 0.86f}},
        // The 395.
        {"MR: main reservoir", {0.12f, 0.38f}},
        {"H9: between hole 9 and the check valve", {0.62f, 0.38f}},
        {"FV: feed valve's chamber", {0.12f, 0.62f}},
        {"EC: chamber over the equalising piston", {0.38f, 0.62f}},
        {"ST: stabiliser's inlet", {0.62f, 0.62f}},
        {"ER: equalising reservoir", {0.38f, 0.86f}},
        {"C1: stabiliser's chamber", {0.62f, 0.86f}},
        {"EPK: over the EPK's breakaway valve", {0.75f, 0.62f}},
        {"FP: feed pipe at the driver's valve", {0.38f, 0.38f}},
        {"VP: brake pipe at the driver's valve", {0.75f, 0.38f}},
    };
    if (!name) return std::nullopt;
    const auto it = places.find(name);
    if (it == places.end()) return std::nullopt;
    return it->second;
}

float distance_to_segment(const ImVec2 p, const ImVec2 a, const ImVec2 b) {
    const ImVec2 ab = b - a, ap = p - a;
    const float length = ab.x * ab.x + ab.y * ab.y;
    const float t = length > 0.0f ? std::clamp((ap.x * ab.x + ap.y * ab.y) / length, 0.0f, 1.0f) : 0.0f;
    const ImVec2 q = a + ab * t;
    return std::hypot(p.x - q.x, p.y - q.y);
}

// How far along `d` from a box's centre its edge is (half sizes `half`).
float to_edge(const ImVec2 d, const ImVec2 half) {
    const float tx = std::fabs(d.x) > 1e-6f ? half.x / std::fabs(d.x) : 1e9f;
    const float ty = std::fabs(d.y) > 1e-6f ? half.y / std::fabs(d.y) : 1e9f;
    return (std::min)(tx, ty);
}

// A round step for a graph's grid over `range`.
double nice_step(const double range, const int lines) {
    const double raw = range / (std::max)(lines, 1);
    const double power = std::pow(10.0, std::floor(std::log10((std::max)(raw, 1e-9))));
    for (const double k : {1.0, 2.0, 2.5, 5.0, 10.0})
        if (raw <= k * power) return k * power;
    return 10.0 * power;
}

#endif

} // namespace

void AirInspector::open(const std::uint32_t car_key) {
    if (key_ != car_key) {
        shape_.clear();
        last_.reset();
    }
    key_ = car_key;
    open_ = true;
}

void AirInspector::toggle(std::vector<Track>& tracks, const std::size_t i) {
    if (i >= tracks.size()) return;
    auto& t = tracks[i];
    if (t.slot >= 0) {
        t.slot = -1;
        refused_.clear();
        return;
    }
    bool taken[most_series] = {};
    for (const auto& other : tracks)
        if (other.slot >= 0) taken[other.slot] = true;
    for (int s = 0; s < most_series; ++s) {
        if (taken[s]) continue;
        t.slot = s;
        refused_.clear();
        return;
    }
    refused_ = trf("A graph takes at most %d lines: untick one first.", most_series);
}

void AirInspector::reset_tracks(const AirInspection& now) {
    shape_ = {shape_of(now)};
    times_.assign(capacity, 0.0);
    head_ = count_ = 0;
    sampled_at_ = -1.0;
    const auto make = [](std::vector<Track>& tracks, const std::size_t n) {
        tracks.assign(n, {});
        for (auto& t : tracks) t.values.assign(capacity, 0.0f);
    };
    make(chambers_, now.chambers.size());
    make(pistons_, now.pistons.size());
    make(links_, now.links.size());
    int cells = 0;
    for (const auto& c : now.chambers)
        if (is(c.name, brake_pipe) && !c.outside) ++cells;
    const int tee = cells / 2 + 1;
    for (std::size_t i = 0; i < now.chambers.size(); ++i)
        if (plotted_at_first(now.chambers[i], tee) || (now.old_distributor && now.chambers[i].old_model)) toggle(chambers_, i);
    for (std::size_t i = 0; i < now.pistons.size(); ++i)
        if (plotted_at_first(now.pistons[i])) toggle(pistons_, i);
    for (std::size_t i = 0; i < now.links.size(); ++i)
        if (plotted_at_first(now.links[i])) toggle(links_, i);
    refused_.clear();
}

void AirInspector::take(const AirInspection& now) {
    if (shape_.empty() || shape_.front() != shape_of(now)) reset_tracks(now);
    if (sampled_at_ >= 0.0 && now.time < sampled_at_ - 1e-6) {
        // A saved game or the network built again: the history starts over.
        head_ = count_ = 0;
        sampled_at_ = -1.0;
    }
    if (frozen_) return;
    if (sampled_at_ >= 0.0 && now.time - sampled_at_ < sample_every - 1e-9) return;
    sampled_at_ = now.time;
    times_[head_] = now.time;
    for (std::size_t i = 0; i < chambers_.size(); ++i) chambers_[i].values[head_] = now.chambers[i].pressure;
    for (std::size_t i = 0; i < pistons_.size(); ++i) pistons_[i].values[head_] = now.pistons[i].position;
    for (std::size_t i = 0; i < links_.size(); ++i) links_[i].values[head_] = now.links[i].flow;
    head_ = (head_ + 1) % capacity;
    count_ = (std::min)(count_ + 1, capacity);
}

namespace {

// "brakes.max_brake_force" as the mods write it: "Brakes.MaxBrakeForce".
std::string field_name(const std::string_view path) {
    std::string out;
    bool upper = true;
    for (const char c : path) {
        if (c == '_') {
            upper = true;
            continue;
        }
        out += upper && c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
        upper = c == '.';
    }
    return out;
}

} // namespace

std::string AirInspector::report() const {
    if (!open_) return "closed";
    std::string out = "car " + label_ + ": ";
    for (const auto& row : overrides_)
        out += field_name(row.path) + " " + core::json5::write(row.file) + " -> " + core::json5::write(row.now) + " (" + (row.by.empty() ? "placement" : row.by) + "); ";
    if (!last_) return out + "no air shown (" + why_ + ")";
    const auto& a = *last_;
    char text[256];
    std::snprintf(text, sizeof text, "%zu chambers, %zu pistons, %zu links, %zu samples over %.1f s%s%s%s; ", a.chambers.size(),
                  a.pistons.size(), a.links.size(), count_, count_ > 1 ? times_[(head_ + capacity - 1) % capacity] -
                                                                             times_[(head_ + capacity - count_) % capacity] : 0.0,
                  a.distributor_parts ? ", distributor of parts" : "", a.driver_valve ? ", 395 of parts" : "",
                  a.old_distributor ? ", the old model's distributor" : "");
    out += text;
    for (const auto& c : a.chambers) {
        if (c.outside && !is(c.name, brake_pipe)) continue;
        std::snprintf(text, sizeof text, "%s%s%s %.3f; ", std::string(c.name).substr(0, std::string_view(c.name).find(':')).c_str(),
                      c.number > 0 ? (" " + std::to_string(c.number)).c_str() : "", c.old_model ? "*" : "", c.pressure);
        out += text;
    }
    for (const auto& p : a.pistons) {
        std::snprintf(text, sizeof text, "%s %.2f mm (%.0f N); ", p.name, p.position, p.unbalanced);
        out += text;
    }
    std::size_t flowing_links = 0;
    for (const auto& l : a.links)
        if (std::fabs(l.flow) >= 0.5f) ++flowing_links;
    std::snprintf(text, sizeof text, "%zu links flowing", flowing_links);
    out += text;
    std::size_t drawn = 0;
    for (const auto* tracks : {&chambers_, &pistons_, &links_})
        for (const auto& t : *tracks)
            if (t.slot >= 0) ++drawn;
    std::snprintf(text, sizeof text, ", %zu lines on the graphs", drawn);
    return out + text;
}

// The car's data set over its file's values (car:SetData, trains.Spawning,
// a saved placement): what the file gives, what is in force, who set it.
void AirInspector::draw_overrides() {
#ifdef OPENRTS_HAS_IMGUI
    if (overrides_.empty()) return;
    // Open from the start: a car that is not as its file says tells so at
    // once. Many rows scroll in a table no taller than nine of them, so the
    // scheme below stays in sight.
    if (!ImGui::CollapsingHeader(trf("Car data set by mods: %zu##car_data_header", overrides_.size()).c_str(), ImGuiTreeNodeFlags_DefaultOpen)) return;
    const bool scrolls = overrides_.size() > 8;
    const ImVec2 size(0.0f, scrolls ? ImGui::GetTextLineHeightWithSpacing() * 9.5f : 0.0f);
    if (!ImGui::BeginTable("##car_data", 4,
                           ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp | (scrolls ? ImGuiTableFlags_ScrollY : 0),
                           size))
        return;
    if (scrolls) ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn(tr("Field##car_data"));
    ImGui::TableSetupColumn(tr("In the file##car_data"));
    ImGui::TableSetupColumn(tr("In force##car_data"));
    ImGui::TableSetupColumn(tr("Set by##car_data"));
    ImGui::TableHeadersRow();
    for (const auto& row : overrides_) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ui::wrapped_text(field_name(row.path).c_str());
        ImGui::TableNextColumn();
        ui::wrapped_text(core::json5::write(row.file).c_str());
        ImGui::TableNextColumn();
        ui::wrapped_text(core::json5::write(row.now).c_str());
        ImGui::TableNextColumn();
        ui::wrapped_text(row.by.empty() ? tr("a saved placement") : row.by.c_str());
    }
    ImGui::EndTable();
#endif
}

void AirInspector::draw(const simulation::Train* train, const std::size_t car, const std::string& label, const bool remote,
                        const std::vector<simulation::CarDataStore::Row>& overrides) {
    if (!open_) return;
    label_ = label;
    overrides_ = overrides;
    std::optional<AirInspection> now;
    if (train) now = train->inspect_air(car);
    if (now) {
        take(*now);
        last_ = std::move(now);
        why_.clear();
    } else {
        last_.reset();
        why_ = !train                  ? tr("The car is not in any train now.")
               : remote                ? tr("Another computer runs this train (the server or its driver): the inspector shows the air of the trains this game runs.")
               : !train->physical_air() ? tr("This train is on the old air model: tick \"Pneumatics (not ready)\" in the brake settings (All brake settings) to see its parts.")
                                       : tr("The air of parts starts at the train's next step.");
    }
#ifdef OPENRTS_HAS_IMGUI
    ImGui::SetNextWindowSize(ImVec2(980.0f, 820.0f), ImGuiCond_FirstUseEver);
    ui::keep_in_game_view("###air_inspector");
    const std::string title = trf("Pneumatics inspector: %s###air_inspector", label.empty() ? "-" : label.c_str());
    if (!ImGui::Begin(title.c_str(), &open_, ImGuiWindowFlags_HorizontalScrollbar)) {
        ImGui::End();
        return;
    }
    draw_overrides();
    if (!last_) {
        ui::wrapped_text(why_.c_str());
        ImGui::End();
        return;
    }
    const auto& a = *last_;
    std::string what;
    if (a.distributor_parts) what += tr("the ВР 483 with its ЗР and ТЦ of parts");
    if (a.driver_valve) what += std::string(what.empty() ? "" : "; ") + tr("the 395 of parts on its pipe");
    if (a.old_distributor) what += std::string(what.empty() ? "" : "; ") + tr("its distributor as in the old model (* in the schema), on the pipe of parts");
    if (what.empty()) what = tr("only its pipe of parts");
    ui::wrapped_text(trf("Air time %.1f s. This car: %s.", a.time, what.c_str()).c_str());

    ImGui::SetNextItemOpen(true, ImGuiCond_FirstUseEver);
    if (ImGui::CollapsingHeader(tr("Schema##air_schema_header"))) draw_schema(a);
    if (ImGui::BeginTabBar("##air_tabs")) {
        if (ImGui::BeginTabItem(tr("Graphs##air_tab"))) {
            draw_graphs(a);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem(tr("Chambers##air_tab"))) {
            draw_chambers(a);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem(tr("Pistons and diaphragms##air_tab"))) {
            draw_pistons(a);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem(tr("Holes, valves, hoses##air_tab"))) {
            draw_links(a);
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    if (!refused_.empty()) ui::wrapped_hint(refused_.c_str());
    ImGui::End();
#else
    (void)label;
#endif
}

void AirInspector::draw_schema(const AirInspection& a) {
#ifdef OPENRTS_HAS_IMGUI
    auto* list = ImGui::GetWindowDrawList();
    const float font = ImGui::GetFontSize();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 size((std::max)(ui::visible_width(), 46.0f * font), 21.0f * font);
    ImGui::InvisibleButton("##air_schema", size);
    const bool hovering = ImGui::IsItemHovered();
    const bool clicked = hovering && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    list->PushClipRect(origin, origin + size, true);
    list->AddRectFilled(origin, origin + size, surface, 4.0f);

    // The chambers' places and boxes.
    const std::size_t n = a.chambers.size();
    std::vector<ImVec2> at(n), half(n);
    std::vector<bool> placed(n, false);
    std::vector<std::string> shorts(n), values(n);
    int cells = 0;
    for (const auto& c : a.chambers)
        if (is(c.name, brake_pipe) && !c.outside) ++cells;
    int air = -1, unknown = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const auto& c = a.chambers[i];
        shorts[i] = short_name(c);
        char text[32];
        std::snprintf(text, sizeof text, "%.3f", c.pressure);
        values[i] = text;
        const float width = (std::max)(ImGui::CalcTextSize(shorts[i].c_str()).x, ImGui::CalcTextSize(text).x) + 0.9f * font;
        half[i] = ImVec2(width * 0.5f, 1.25f * font);
        std::optional<ImVec2> where;
        if (std::string_view(c.name) == atmosphere) {
            air = static_cast<int>(i);
            continue; // drawn as an outlet at each link to it
        }
        if (is(c.name, brake_pipe) && !c.outside) {
            where = ImVec2(0.16f + 0.68f * (cells > 1 ? static_cast<float>(c.number - 1) / static_cast<float>(cells - 1) : 0.5f), 0.12f);
        } else if (is(c.name, "BP ahead: the brake pipe of the car ahead")) {
            where = ImVec2(0.05f, 0.12f);
        } else if (is(c.name, "BP behind: the brake pipe of the car behind")) {
            where = ImVec2(0.95f, 0.12f);
        } else if (c.old_model) {
            where = is(c.name, "AR: auxiliary reservoir")                           ? ImVec2(0.88f, 0.62f)
                    : is(c.name, "254: the independent brake's cylinder pressure") ? ImVec2(0.88f, 0.40f)
                                                                                    : ImVec2(0.88f, 0.86f);
        } else {
            where = fixed_place(c.name);
        }
        if (!where) where = ImVec2(0.06f + 0.1f * static_cast<float>(unknown++), 0.97f);
        at[i] = origin + ImVec2(where->x * size.x, where->y * size.y);
        placed[i] = true;
    }

    // The links: lines between the boxes (several between the same two side
    // by side), an outlet for one to the air.
    struct Drawn {
        ImVec2 from, to;
        bool outlet = false;
    };
    std::vector<std::optional<Drawn>> drawn(a.links.size());
    std::map<std::pair<int, int>, std::vector<std::size_t>> pairs;
    std::map<int, int> outlets;
    for (std::size_t k = 0; k < a.links.size(); ++k) {
        const auto& l = a.links[k];
        if (l.from < 0 || l.to < 0) continue;
        if (l.from == air || l.to == air) {
            const int source = l.from == air ? l.to : l.from;
            if (source < 0 || !placed[static_cast<std::size_t>(source)]) continue;
            const auto s = static_cast<std::size_t>(source);
            const int index = outlets[source]++;
            // A pipe cell's outlets go up, the others' down; side by side.
            const bool up = at[s].y < origin.y + 0.3f * size.y;
            const ImVec2 end = at[s] + ImVec2(half[s].x + 0.9f * font + static_cast<float>(index) * 1.6f * font,
                                              up ? -(half[s].y + 0.35f * font) : half[s].y + 0.9f * font);
            drawn[k] = Drawn{at[s], end, true};
            continue;
        }
        if (!placed[static_cast<std::size_t>(l.from)] || !placed[static_cast<std::size_t>(l.to)]) continue;
        pairs[{(std::min)(l.from, l.to), (std::max)(l.from, l.to)}].push_back(k);
    }
    for (const auto& [ends, ks] : pairs) {
        for (std::size_t j = 0; j < ks.size(); ++j) {
            const auto& l = a.links[ks[j]];
            ImVec2 p = at[static_cast<std::size_t>(l.from)], q = at[static_cast<std::size_t>(l.to)];
            const ImVec2 d = q - p;
            const float length = (std::max)(std::hypot(d.x, d.y), 1.0f);
            const ImVec2 normal(-d.y / length, d.x / length);
            // The same side whichever way the link runs.
            const float sign = l.from == ends.first ? 1.0f : -1.0f;
            const float shift = (static_cast<float>(j) - 0.5f * static_cast<float>(ks.size() - 1)) * 0.5f * font * sign;
            drawn[ks[j]] = Drawn{p + normal * shift, q + normal * shift, false};
        }
    }

    // What the mouse is on: a box first, else the nearest line.
    int hovered_chamber = -1, hovered_link = -1;
    if (hovering) {
        for (std::size_t i = 0; i < n; ++i) {
            if (!placed[i]) continue;
            const ImVec2 d = mouse - at[i];
            if (std::fabs(d.x) <= half[i].x && std::fabs(d.y) <= half[i].y) hovered_chamber = static_cast<int>(i);
        }
        float best = 0.4f * font;
        if (hovered_chamber < 0) {
            for (std::size_t k = 0; k < drawn.size(); ++k) {
                if (!drawn[k]) continue;
                const float distance = distance_to_segment(mouse, drawn[k]->from, drawn[k]->to);
                if (distance < best) {
                    best = distance;
                    hovered_link = static_cast<int>(k);
                }
            }
        }
    }

    // The lines under the boxes; each's arrow and flow halfway along what shows.
    for (std::size_t k = 0; k < drawn.size(); ++k) {
        if (!drawn[k]) continue;
        const auto& l = a.links[k];
        const auto& d = *drawn[k];
        const float flow = std::fabs(l.flow);
        ImU32 colour = l.opening > 0.001f ? ink_soft : axis;
        float thickness = l.opening > 0.001f ? 1.5f : 1.0f;
        if (flow >= 0.5f) {
            colour = flowing;
            thickness = 1.5f + 3.5f * std::clamp(std::log10(1.0f + flow) / 3.0f, 0.0f, 1.0f);
        }
        if (static_cast<int>(k) == hovered_link) colour = ink;
        list->AddLine(d.from, d.to, colour, thickness);
        const ImVec2 span = d.to - d.from;
        const float length = std::hypot(span.x, span.y);
        if (length < 1.0f) continue;
        const ImVec2 unit = span * (1.0f / length);
        const auto s = static_cast<std::size_t>(l.from == air ? l.to : l.from);
        const float start = to_edge(unit, half[s]);
        float end = length;
        if (!d.outlet) end = length - to_edge(unit, half[static_cast<std::size_t>(l.to)]);
        if (d.outlet) {
            // The atmosphere's mark: three lines narrowing.
            for (int r = 0; r < 3; ++r) {
                const float w = (0.45f - 0.13f * static_cast<float>(r)) * font;
                const ImVec2 c = d.to + ImVec2(0.0f, (static_cast<float>(r) * 0.18f) * font * (d.to.y < d.from.y ? -1.0f : 1.0f));
                list->AddLine(c - ImVec2(w, 0.0f), c + ImVec2(w, 0.0f), colour, 1.0f);
            }
        }
        if (flow < 0.5f) continue;
        const ImVec2 middle = d.from + unit * (0.5f * (start + end));
        // The arrow the way the air goes: + from `from` to `to` (an outlet's
        // line is drawn from the chamber, whichever end it is).
        float way = l.flow >= 0.0f ? 1.0f : -1.0f;
        if (d.outlet && l.from == air) way = -way;
        const ImVec2 tip = middle + unit * (0.45f * font * way);
        const ImVec2 back = middle - unit * (0.3f * font * way);
        const ImVec2 side(-unit.y * 0.35f * font, unit.x * 0.35f * font);
        list->AddTriangleFilled(tip, back + side, back - side, colour);
        char text[32];
        std::snprintf(text, sizeof text, "%.0f", flow);
        // The number where the line shows long enough for it (a hose between
        // two boxes close together: its arrow only).
        if (end - start < ImGui::CalcTextSize(text).x + 1.5f * font) continue;
        list->AddText(middle + ImVec2(-unit.y, unit.x) * (0.55f * font) + ImVec2(2.0f, -0.5f * font), ink_soft, text);
    }

    // The boxes: filled by their pressure from below, the name over the value.
    for (std::size_t i = 0; i < n; ++i) {
        if (!placed[i]) continue;
        const auto& c = a.chambers[i];
        const ImVec2 low = at[i] - half[i], high = at[i] + half[i];
        list->AddRectFilled(low, high, c.outside ? outside_fill : box_fill, 3.0f);
        const float fill = std::clamp(c.pressure / fill_top, 0.0f, 1.0f);
        list->AddRectFilled(ImVec2(low.x + 2.0f, high.y - 0.28f * font), ImVec2(low.x + 2.0f + (high.x - low.x - 4.0f) * fill, high.y - 2.0f),
                            pressure_bar, 2.0f);
        list->AddRect(low, high, static_cast<int>(i) == hovered_chamber ? ink : axis, 3.0f, 0, static_cast<int>(i) == hovered_chamber ? 2.0f : 1.0f);
        const ImVec2 name_size = ImGui::CalcTextSize(shorts[i].c_str());
        const ImVec2 value_size = ImGui::CalcTextSize(values[i].c_str());
        list->AddText(ImVec2(at[i].x - 0.5f * name_size.x, low.y + 0.12f * font), ink_soft, shorts[i].c_str());
        list->AddText(ImVec2(at[i].x - 0.5f * value_size.x, low.y + 1.0f * font), c.outside ? ink_soft : ink, values[i].c_str());
    }
    list->PopClipRect();

    // What is under the mouse, in words; a click puts it on the graphs.
    if (hovered_chamber >= 0) {
        const auto& c = a.chambers[static_cast<std::size_t>(hovered_chamber)];
        hovered_ = c.volume > 0.0f ? trf("%s: %.3f kgf/cm² (%.4f MPa over the atmosphere), %.2f l", chamber_name(c).c_str(), c.pressure, c.pressure * atm_mpa, c.volume)
                                   : trf("%s: %.3f kgf/cm² (%.4f MPa over the atmosphere)", chamber_name(c).c_str(), c.pressure, c.pressure * atm_mpa);
        if (clicked) toggle(chambers_, static_cast<std::size_t>(hovered_chamber));
    } else if (hovered_link >= 0) {
        const auto& l = a.links[static_cast<std::size_t>(hovered_link)];
        hovered_ = trf("%s: %s → %s, open %.0f %%, %.1f l/min of free air, drop %.1f kPa", link_name(l).c_str(),
                       short_name(a.chambers[static_cast<std::size_t>(l.from)]).c_str(), short_name(a.chambers[static_cast<std::size_t>(l.to)]).c_str(),
                       l.opening * 100.0f, l.flow, l.drop);
        if (clicked) toggle(links_, static_cast<std::size_t>(hovered_link));
    } else {
        hovered_.clear();
    }
    ui::wrapped_text(hovered_.empty() ? tr("Point at a chamber or a link: its values show here; a click puts it on the graphs or takes it off.")
                                      : hovered_.c_str());
    ui::wrapped_hint(tr("Chambers: kgf/cm² over the atmosphere, the blue bar from 0 to 9. Links: orange where the air flows (thicker: more; the arrow: "
                        "its way; the number: l/min), grey open with no flow, dark shut. * the old model's."));
#else
    (void)a;
#endif
}

void AirInspector::draw_chambers(const AirInspection& a) {
#ifdef OPENRTS_HAS_IMGUI
    constexpr ImGuiTableFlags flags = ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollX |
                                      ImGuiTableFlags_ScrollY;
    const float height = (std::min)(static_cast<float>(a.chambers.size() + 1), 18.0f) * ImGui::GetFrameHeightWithSpacing();
    if (!ImGui::BeginTable("##air_chambers", 5, flags, ImVec2(0.0f, height))) return;
    ImGui::TableSetupScrollFreeze(1, 1);
    ImGui::TableSetupColumn(tr("Chamber"));
    ImGui::TableSetupColumn(tr("kgf/cm²"));
    ImGui::TableSetupColumn(tr("MPa"));
    ImGui::TableSetupColumn(tr("Volume, l"));
    ImGui::TableSetupColumn(tr("On the graph"));
    ImGui::TableHeadersRow();
    for (std::size_t i = 0; i < a.chambers.size(); ++i) {
        const auto& c = a.chambers[i];
        ImGui::PushID(static_cast<int>(i));
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        if (c.outside) ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
        ImGui::TextUnformatted(chamber_name(c).c_str());
        ImGui::TableNextColumn();
        ImGui::Text("%.3f", c.pressure);
        ImGui::TableNextColumn();
        ImGui::Text("%.4f", c.pressure * atm_mpa);
        ImGui::TableNextColumn();
        if (c.volume > 0.0f) {
            ImGui::Text("%.2f", c.volume);
        } else {
            ImGui::TextUnformatted(c.old_model ? tr("old model") : tr("boundary"));
        }
        if (c.outside) ImGui::PopStyleColor();
        ImGui::TableNextColumn();
        bool on = i < chambers_.size() && chambers_[i].slot >= 0;
        if (ImGui::Checkbox("##plot", &on)) toggle(chambers_, i);
        ImGui::PopID();
    }
    ImGui::EndTable();
#else
    (void)a;
#endif
}

void AirInspector::draw_pistons(const AirInspection& a) {
#ifdef OPENRTS_HAS_IMGUI
    ui::wrapped_hint(tr("Forces in N, + towards the travel's +: the air on its faces, its springs, what its seats and stops hold; the rest moves it once past its static friction."));
    constexpr ImGuiTableFlags flags = ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollX |
                                      ImGuiTableFlags_ScrollY;
    const float height = (std::min)(static_cast<float>(a.pistons.size() + 1), 14.0f) * ImGui::GetFrameHeightWithSpacing();
    if (!ImGui::BeginTable("##air_pistons", 11, flags, ImVec2(0.0f, height))) return;
    ImGui::TableSetupScrollFreeze(1, 1);
    ImGui::TableSetupColumn(tr("Piston"));
    ImGui::TableSetupColumn(tr("Travel, mm"));
    ImGui::TableSetupColumn(tr("Stops to stops"));
    ImGui::TableSetupColumn(tr("Speed, mm/s"));
    ImGui::TableSetupColumn(tr("Air"));
    ImGui::TableSetupColumn(tr("Springs"));
    ImGui::TableSetupColumn(tr("Seats and stops"));
    ImGui::TableSetupColumn(tr("Unbalanced"));
    ImGui::TableSetupColumn(tr("Static friction"));
    ImGui::TableSetupColumn(tr("Piston's state"));
    ImGui::TableSetupColumn(tr("On the graph"));
    ImGui::TableHeadersRow();
    const float font = ImGui::GetFontSize();
    for (std::size_t i = 0; i < a.pistons.size(); ++i) {
        const auto& p = a.pistons[i];
        ImGui::PushID(static_cast<int>(i));
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(tr(p.name));
        ImGui::TableNextColumn();
        ImGui::Text("%.3f (%.1f…%.1f)", p.position, p.min, p.max);
        ImGui::TableNextColumn();
        {
            // Its travel between its stops, the marker where it stands.
            auto* list = ImGui::GetWindowDrawList();
            const ImVec2 low = ImGui::GetCursorScreenPos() + ImVec2(0.0f, 0.3f * font);
            const ImVec2 high = low + ImVec2(7.0f * font, 0.45f * font);
            list->AddRectFilled(low, high, grid, 2.0f);
            const float span = p.max - p.min;
            const float t = span > 0.0f ? std::clamp((p.position - p.min) / span, 0.0f, 1.0f) : 0.0f;
            const float x = low.x + t * (high.x - low.x);
            if (p.min < 0.0f && p.max > 0.0f) {
                const float zero = low.x + (-p.min / span) * (high.x - low.x);
                list->AddLine(ImVec2(zero, low.y - 2.0f), ImVec2(zero, high.y + 2.0f), axis, 1.0f);
            }
            list->AddRectFilled(ImVec2(x - 2.0f, low.y - 3.0f), ImVec2(x + 2.0f, high.y + 3.0f), p.moving ? flowing : pressure_bar, 1.0f);
            ImGui::Dummy(ImVec2(7.0f * font, font));
        }
        ImGui::TableNextColumn();
        ImGui::Text("%.1f", p.speed);
        ImGui::TableNextColumn();
        ImGui::Text("%.1f", p.air);
        ImGui::TableNextColumn();
        ImGui::Text("%.1f", p.springs);
        ImGui::TableNextColumn();
        ImGui::Text("%.1f", p.seats);
        ImGui::TableNextColumn();
        ImGui::Text("%.1f", p.unbalanced);
        ImGui::TableNextColumn();
        ImGui::Text("%.1f", p.static_friction);
        ImGui::TableNextColumn();
        const bool stopped = p.position <= p.min + 1e-4f || p.position >= p.max - 1e-4f;
        ImGui::TextUnformatted(p.moving ? tr("moving") : stopped ? tr("on its stop") : tr("standing"));
        ImGui::TableNextColumn();
        bool on = i < pistons_.size() && pistons_[i].slot >= 0;
        if (ImGui::Checkbox("##plot", &on)) toggle(pistons_, i);
        ImGui::PopID();
    }
    ImGui::EndTable();
#else
    (void)a;
#endif
}

void AirInspector::draw_links(const AirInspection& a) {
#ifdef OPENRTS_HAS_IMGUI
    ui::wrapped_hint(tr("Flow in l/min of free air, + from the first chamber to the second; the drop is the first's pressure less the second's."));
    constexpr ImGuiTableFlags flags = ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_ScrollX |
                                      ImGuiTableFlags_ScrollY;
    const float height = (std::min)(static_cast<float>(a.links.size() + 1), 18.0f) * ImGui::GetFrameHeightWithSpacing();
    if (!ImGui::BeginTable("##air_links", 6, flags, ImVec2(0.0f, height))) return;
    ImGui::TableSetupScrollFreeze(1, 1);
    ImGui::TableSetupColumn(tr("Link"));
    ImGui::TableSetupColumn(tr("From → to"));
    ImGui::TableSetupColumn(tr("Open, %"));
    ImGui::TableSetupColumn(tr("Flow, l/min"));
    ImGui::TableSetupColumn(tr("Drop, kPa"));
    ImGui::TableSetupColumn(tr("On the graph"));
    ImGui::TableHeadersRow();
    for (std::size_t i = 0; i < a.links.size(); ++i) {
        const auto& l = a.links[i];
        ImGui::PushID(static_cast<int>(i));
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        const bool idle = l.opening <= 0.001f;
        if (idle) ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
        ImGui::TextUnformatted(link_name(l).c_str());
        ImGui::TableNextColumn();
        const auto end = [&](const int c) { return c >= 0 && static_cast<std::size_t>(c) < a.chambers.size() ? short_name(a.chambers[static_cast<std::size_t>(c)]) : std::string("-"); };
        ImGui::Text("%s → %s", end(l.from).c_str(), end(l.to).c_str());
        ImGui::TableNextColumn();
        ImGui::Text("%.0f", l.opening * 100.0f);
        ImGui::TableNextColumn();
        ImGui::Text("%.2f", l.flow);
        ImGui::TableNextColumn();
        ImGui::Text("%.2f", l.drop);
        if (idle) ImGui::PopStyleColor();
        ImGui::TableNextColumn();
        bool on = i < links_.size() && links_[i].slot >= 0;
        if (ImGui::Checkbox("##plot", &on)) toggle(links_, i);
        ImGui::PopID();
    }
    ImGui::EndTable();
#else
    (void)a;
#endif
}

void AirInspector::draw_graphs(const AirInspection& a) {
#ifdef OPENRTS_HAS_IMGUI
    ui::wrapped_checkbox(tr("Freeze the graphs"), &frozen_);
    ImGui::SameLine(0.0f, 2.0f * ImGui::GetFontSize());
    ImGui::TextUnformatted(tr("Last"));
    for (int s = 0; s < 3; ++s) {
        ImGui::SameLine();
        if (ImGui::RadioButton(trf("%.0f s##air_span", spans[s]).c_str(), span_ == s)) span_ = s;
    }
    ui::wrapped_hint(tr("Tick what to draw in the tables or click it on the schema. The mouse over a graph shows every line's value at that moment."));
    if (count_ == 0) return;
    const double newest = times_[(head_ + capacity - 1) % capacity];
    const double span = spans[span_];
    const double shown_hover = hover_ago_;
    hover_ago_ = -1.0;
    const float font = ImGui::GetFontSize();

    struct Line {
        std::string name;
        const Track* track;
    };
    const auto graph = [&](const char* id, const char* heading, const std::vector<Line>& lines, const double least_range) {
        ImGui::Spacing();
        // The heading and the legend: each line's name and value now (or at
        // the moment under the mouse).
        std::size_t at_sample = (head_ + capacity - 1) % capacity;
        if (shown_hover >= 0.0) {
            double best = 1e9;
            for (std::size_t j = 0; j < count_; ++j) {
                const std::size_t r = (head_ + capacity - count_ + j) % capacity;
                const double d = std::fabs(newest - times_[r] - shown_hover);
                if (d < best) {
                    best = d;
                    at_sample = r;
                }
            }
            ImGui::TextUnformatted(trf("%s, %.1f s ago", heading, newest - times_[at_sample]).c_str());
        } else {
            ImGui::TextUnformatted(trf("%s, now", heading).c_str());
        }
        if (lines.empty()) {
            ui::wrapped_hint(tr("Nothing ticked for this graph."));
            return;
        }
        for (const auto& line : lines) {
            char value[48];
            std::snprintf(value, sizeof value, "%.3f", line.track->values[at_sample]);
            const std::string text = line.name + ": " + value;
            const float width = 1.1f * font + ImGui::CalcTextSize(text.c_str()).x;
            ui::same_line_if_fits(width + font);
            const ImVec2 p = ImGui::GetCursorScreenPos();
            ImGui::GetWindowDrawList()->AddRectFilled(p + ImVec2(0.0f, 0.25f * font), p + ImVec2(0.7f * font, 0.95f * font),
                                                      series_colours[line.track->slot], 2.0f);
            ImGui::Dummy(ImVec2(0.9f * font, font));
            ImGui::SameLine(0.0f, 0.2f * font);
            ImGui::TextUnformatted(text.c_str());
        }
        // The values' range over what shows.
        double low = 1e30, high = -1e30;
        for (std::size_t j = 0; j < count_; ++j) {
            const std::size_t r = (head_ + capacity - count_ + j) % capacity;
            if (newest - times_[r] > span) continue;
            for (const auto& line : lines) {
                low = (std::min)(low, static_cast<double>(line.track->values[r]));
                high = (std::max)(high, static_cast<double>(line.track->values[r]));
            }
        }
        if (low > high) low = high = 0.0;
        if (high - low < least_range) {
            const double middle = 0.5 * (low + high);
            low = middle - 0.5 * least_range;
            high = middle + 0.5 * least_range;
        }
        const double pad = 0.06 * (high - low);
        low -= pad;
        high += pad;
        const double step = nice_step(high - low, 4);

        auto* list = ImGui::GetWindowDrawList();
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const float left = 4.5f * font;
        const ImVec2 size((std::max)(ui::visible_width(), 30.0f * font), 9.0f * font);
        ImGui::InvisibleButton(id, size);
        const ImVec2 low_corner = origin + ImVec2(left, 0.2f * font);
        const ImVec2 high_corner = origin + size - ImVec2(0.5f * font, 1.4f * font);
        const auto x_of = [&](const double ago) {
            return static_cast<float>(high_corner.x - (ago / span) * (high_corner.x - low_corner.x));
        };
        const auto y_of = [&](const double v) {
            return static_cast<float>(high_corner.y - (v - low) / (high - low) * (high_corner.y - low_corner.y));
        };
        list->AddRectFilled(low_corner, high_corner, surface, 3.0f);
        for (double v = std::ceil(low / step) * step; v <= high; v += step) {
            if (std::fabs(v) < 1e-6 * step) v = 0.0; // not "-0"
            const float y = y_of(v);
            list->AddLine(ImVec2(low_corner.x, y), ImVec2(high_corner.x, y), grid, 1.0f);
            char text[32];
            std::snprintf(text, sizeof text, step < 0.01 ? "%.3f" : step < 0.1 ? "%.2f" : step < 1.0 ? "%.1f" : "%.0f", v);
            const float w = ImGui::CalcTextSize(text).x;
            list->AddText(ImVec2(low_corner.x - w - 0.3f * font, y - 0.5f * font), ink_soft, text);
        }
        for (int t = 0; t <= 6; ++t) {
            const double ago = span * static_cast<double>(t) / 6.0;
            const float x = x_of(ago);
            list->AddLine(ImVec2(x, high_corner.y), ImVec2(x, high_corner.y + 0.25f * font), axis, 1.0f);
            char text[32];
            std::snprintf(text, sizeof text, t == 0 ? "0" : "-%.0f", ago);
            const float w = ImGui::CalcTextSize(text).x;
            list->AddText(ImVec2(x - 0.5f * w, high_corner.y + 0.25f * font), ink_soft, text);
        }
        list->AddLine(ImVec2(low_corner.x, high_corner.y), high_corner, axis, 1.0f);
        list->PushClipRect(low_corner, high_corner, true);
        for (const auto& line : lines) {
            ImVec2 previous{};
            bool started = false;
            for (std::size_t j = 0; j < count_; ++j) {
                const std::size_t r = (head_ + capacity - count_ + j) % capacity;
                const double ago = newest - times_[r];
                if (ago > span + sample_every) continue;
                const ImVec2 p(x_of(ago), y_of(line.track->values[r]));
                if (started) list->AddLine(previous, p, series_colours[line.track->slot], 2.0f);
                previous = p;
                started = true;
            }
        }
        if (shown_hover >= 0.0 && shown_hover <= span) {
            const float x = x_of(newest - times_[at_sample]);
            list->AddLine(ImVec2(x, low_corner.y), ImVec2(x, high_corner.y), ink_soft, 1.0f);
        }
        list->PopClipRect();
        if (ImGui::IsItemHovered()) {
            const float mx = ImGui::GetIO().MousePos.x;
            if (mx >= low_corner.x && mx <= high_corner.x)
                hover_ago_ = (high_corner.x - mx) / (high_corner.x - low_corner.x) * span;
        }
    };

    std::vector<Line> pressures, travels, flows;
    for (std::size_t i = 0; i < chambers_.size() && i < a.chambers.size(); ++i)
        if (chambers_[i].slot >= 0) pressures.push_back({short_name(a.chambers[i]), &chambers_[i]});
    for (std::size_t i = 0; i < pistons_.size() && i < a.pistons.size(); ++i)
        if (pistons_[i].slot >= 0) travels.push_back({tr(a.pistons[i].name), &pistons_[i]});
    for (std::size_t i = 0; i < links_.size() && i < a.links.size(); ++i)
        if (links_[i].slot >= 0) flows.push_back({link_name(a.links[i]), &links_[i]});
    graph("##air_graph_pressures", tr("Pressures, kgf/cm²"), pressures, 0.05);
    graph("##air_graph_travels", tr("Pistons' travel, mm"), travels, 0.2);
    graph("##air_graph_flows", tr("Flows, l/min of free air"), flows, 2.0);
#else
    (void)a;
#endif
}

} // namespace openrts::viewer

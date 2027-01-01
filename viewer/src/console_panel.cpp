// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "console_panel.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>

#include <openrts/core/core.hpp>
#include <openrts/formats/rolling_stock.hpp>
#include <openrts/formats/route_database.hpp>
#include <openrts/ui/game_view.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/station_route_text.hpp>
#include <openrts/ui/weather_controls.hpp>

#include "viewer_state.hpp"

namespace openrts::viewer {

std::optional<net::ConsolePlace> consist_place(const core::Vfs& vfs, const std::string& consist, std::string& error) {
    // A .con from anywhere on this computer (the map's "Browse...", a path
    // the server does not have): read here, its cars go (testers,
    // 2026-11-21: until then "consist not found" for those, the VFS only).
    formats::ConsistDefinition definition;
    const std::filesystem::path file(std::u8string(consist.begin(), consist.end()));
    std::error_code file_error;
    if (file.is_absolute() && std::filesystem::is_regular_file(file, file_error)) {
        std::ifstream input(file, std::ios::binary);
        const std::string bytes((std::istreambuf_iterator<char>(input)), {});
        definition = formats::parse_consist(bytes);
    } else {
        definition = formats::load_consist(vfs, consist);
    }
    if (!definition.ok()) {
        error = definition.error;
        return std::nullopt;
    }
    net::ConsolePlace place;
    auto name = consist;
    if (const auto slash = name.find_last_of("/\\"); slash != std::string::npos) name = name.substr(slash + 1);
    if (name.size() > 4 && core::fold_case(name.substr(name.size() - 4)) == ".con") name.resize(name.size() - 4);
    place.consist = net::from_utf8(name);
    place.max_velocity = definition.max_velocity;
    for (const auto& entry : definition.entries) {
        place.cars.push_back({.folder = net::from_utf8(entry.folder), .name = net::from_utf8(entry.name), .engine = entry.engine,
                              .flipped = entry.flipped, .cold = entry.cold, .handbrake = entry.handbrake ? *entry.handbrake : -1.0f,
                              .chocks = entry.place_drag});
        // Its FreightAnim blocks that name a cargo: the server loads the car
        // by them as by a consist of its own (docs/cargo.md, "Loaded from the
        // start"). The rest (objects fastened to the car) the server needs not.
        for (const auto& f : entry.freight) {
            if (f.remove || (f.cargo_type.empty() && f.cargo_object.empty())) continue;
            if (place.cars.back().freight.size() >= net::console_freight_most) break;
            place.cars.back().freight.push_back({.cargo_type = f.cargo_type, .cargo_object = f.cargo_object, .mass = f.mass, .volume = f.volume,
                                                 .area = f.area, .placed = f.placed, .position = f.position});
        }
    }
    if (place.cars.empty()) {
        error = "the consist has no cars";
        return std::nullopt;
    }
    return place;
}

} // namespace openrts::viewer

#ifdef OPENRTS_HAS_IMGUI
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <set>
#include <string>
#include <string_view>

#include <imgui.h>

#include <openrts/core/virtual_path.hpp>
#include <openrts/net/wire.hpp>
#include <openrts/simulation/signals.hpp>

#include "net_session.hpp"
#include "track_control.hpp"
#include "train_view.hpp"
#include "ui_text.hpp"

namespace openrts::viewer {

namespace {

const char* kind_name(const std::uint16_t kind) {
    switch (kind) {
    case 0: return tr("standing (STATIC)");
    case 1: return tr("a player's");
    case 2: return tr("the server's (TRAFFIC)");
    case 3: return tr("rolling (LOOSE)");
    default: return "?";
    }
}

std::string clock_text(const double seconds) {
    const auto s = static_cast<int>(seconds);
    char text[16];
    std::snprintf(text, sizeof text, "%02d:%02d:%02d", s / 3600 % 24, s / 60 % 60, s % 60);
    return text;
}

// A command word with spaces in quotes.
std::string in_quotes(const std::string& text) { return "\"" + text + "\""; }

} // namespace

// A new train's kind (in the lists' order: STATIC, PLAYER, LOOSE, TRAFFIC,
// as the organiser named them) as RTS's: 0 STATIC, 1 PLAYER, 3 LOOSE, 2 TRAFFIC.
int new_train_kind(const int choice) {
    static constexpr int kinds[] = {0, 1, 3, 2};
    return choice >= 0 && choice < 4 ? kinds[choice] : 0;
}

void put_chocks(net::ConsolePlace& place, const std::uint8_t chocks) {
    if (place.cars.empty()) return;
    if (chocks & 1u) place.cars.front().chocks |= 1u;
    if (chocks & 2u) place.cars.back().chocks |= 2u;
}

void new_train_chocks(int& chocks) {
    const char* labels[] = {tr("no chocks"), tr("chocks under the head"), tr("chocks under the tail"), tr("chocks under both ends")};
    ImGui::SetNextItemWidth(190.0f);
    ImGui::Combo("##new_chocks", &chocks, labels, 4);
}

void new_train_cargo(simulation::OwnCargoChoice& choice, const std::vector<std::pair<std::uint16_t, std::string>>& cargoes) {
    if (cargoes.empty()) return;
    const auto found = std::find_if(cargoes.begin(), cargoes.end(), [&](const auto& c) { return c.first == choice.kind; });
    const std::string chosen = choice.mixed ? std::string(tr("a mix")) : found != cargoes.end() ? found->second : std::string(tr("not named"));
    // The field beside the list, or under it in a narrow panel.
    const float room = ImGui::GetContentRegionAvail().x;
    const float width = (std::min)(330.0f, room);
    const float field = 60.0f + ImGui::CalcTextSize(tr("cars")).x + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::GetStyle().ItemSpacing.x;
    ImGui::SetNextItemWidth(width);
    if (ImGui::BeginCombo("##new_cargo", trf("cars' cargo: %s", chosen.c_str()).c_str())) {
        if (ImGui::Selectable(tr("not named"), !choice.named())) choice = {.cars = choice.cars};
        if (ImGui::Selectable(tr("a mix"), choice.mixed)) choice = {.mixed = true, .cars = choice.cars};
        for (const auto& [kind, name] : cargoes)
            if (ImGui::Selectable((name + "##cargo" + std::to_string(kind)).c_str(), !choice.mixed && choice.kind == kind)) choice = {.kind = kind, .cars = choice.cars};
        ImGui::EndCombo();
    }
    // On the first so many of them from the head; empty or 0: on all.
    char cars[8]{};
    if (choice.cars) std::snprintf(cars, sizeof cars, "%u", static_cast<unsigned>(choice.cars));
    if (width + field <= room) ImGui::SameLine();
    ImGui::BeginDisabled(!choice.named());
    ImGui::SetNextItemWidth(60.0f);
    if (ImGui::InputTextWithHint((std::string(tr("cars")) + "##new_cargo_cars").c_str(), tr("all"), cars, sizeof cars, ImGuiInputTextFlags_CharsDecimal))
        choice.cars = static_cast<std::uint32_t>(std::clamp(std::atoi(cars), 0, 9999));
    ImGui::EndDisabled();
}

void new_train_kind_and_state(int& kind, int& state) {
    static constexpr const char* kinds[] = {"STATIC", "PLAYER", "LOOSE", "TRAFFIC"};
    const char* states[] = {tr("Cold"), tr("Switched on"), tr("Running")};
    ImGui::SetNextItemWidth(110.0f);
    ImGui::Combo("##new_kind", &kind, kinds, 4);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(130.0f);
    ImGui::Combo("##new_state", &state, states, 3);
}

namespace {

// The consist's name from its virtual path (TRAINS/CONSISTS_RTS/<name>.con).
std::string consist_name(const std::string& path) {
    auto name = path;
    if (const auto slash = name.find_last_of("/\\"); slash != std::string::npos) name = name.substr(slash + 1);
    if (name.size() > 4 && core::fold_case(name.substr(name.size() - 4)) == ".con") name.resize(name.size() - 4);
    return name;
}

// Why a queued segment waits, under it as a line of its own (a label, not
// a tooltip; 2026-12-05: segments waited without a word, junctions held by
// routes given up, and the dispatchers took it for the signalling broken):
// something in its way in orange, its turn not come yet in grey.
void segment_wait_line(const NetSession& net, const net::ConsoleSegment& g) {
    if (g.state != 0 && g.state != 2) return;
    const auto* wait = net.segment_wait(g.id);
    if (!wait || wait->why.empty()) return;
    const auto why = net::to_utf8(wait->why);
    ImGui::PushStyleColor(ImGuiCol_Text, wait->kind == 3 ? ImVec4(1.0f, 0.55f, 0.0f, 1.0f) : ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
    ui::wrapped_text(trf("waits: %s", why.c_str()).c_str());
    ImGui::PopStyleColor();
}

// Something is in the way of one of the train's segments.
bool segment_blocked(const NetSession& net, const net::ConsoleState& state, const std::uint32_t train) {
    for (const auto& g : state.segments) {
        if (g.train != train || (g.state != 0 && g.state != 2)) continue;
        if (const auto* wait = net.segment_wait(g.id); wait && wait->kind == 3) return true;
    }
    return false;
}

} // namespace

// Placements (docs/server.md, "Placements"): every train on the server's
// track saved there or here (one file for both), and a placement's trains,
// the ones picked, put on the track by their cars (console_place), with
// their numbers, names, notes, kinds and states.
void ConsolePanel::placements(NetSession& net, TrainView& trains) {
    namespace fs = std::filesystem;
    const auto folder = trains.network_placement_folder();
    const auto file_of = [&](const std::string& name) { return folder / fs::path(std::u8string(name.begin(), name.end()) + u8".placement"); };
    const auto read_local = [&](const std::string& name) -> std::optional<std::string> {
        if (!net::placement_name_ok(name)) return std::nullopt;
        std::ifstream in(file_of(name), std::ios::binary);
        if (!in) return std::nullopt;
        return std::string((std::istreambuf_iterator<char>(in)), {});
    };
    const auto write_local = [&](const std::string& name, const net::Placement& placement) {
        std::error_code fs_error;
        fs::create_directories(folder, fs_error);
        std::ofstream out(file_of(name), std::ios::binary | std::ios::trunc);
        out << net::write_placement(placement);
        local_listed_ = false;
        return static_cast<bool>(out);
    };
    // Every train in it, those of its includes too, as one placement of its
    // own (what goes to another computer: its includes may not be there).
    const auto flat = [](net::Placement placement, std::vector<net::PlacementTrain> trains_in_it) {
        for (auto& t : trains_in_it) t.from.clear();
        placement.includes.clear();
        placement.trains = std::move(trains_in_it);
        return placement;
    };
    const auto show_local = [&](const std::string& name) {
        const auto text = read_local(name);
        std::string error;
        const auto placement = text ? net::parse_placement(*text, error) : net::Placement{};
        if (!text || !error.empty()) {
            net.note(name + ": " + (text ? error : std::string("not here")));
            return;
        }
        std::vector<std::string> problems;
        shown_ = net::resolve_placement(placement, name, read_local, problems);
        for (const auto& p : problems) net.note(name + ": " + p);
        shown_includes_ = placement.includes;
        placement_picked_.assign(shown_.size(), 1);
        shown_from_ = tr("here: ") + name;
        shown_local_ = name;
        shown_server_.clear();
    };
    const auto show_server = [&](const std::string& name) {
        awaited_ = Awaited::show;
        shown_from_ = tr("on the server: ") + name;
        shown_server_ = name;
        shown_local_.clear();
        net.send_command("placement get " + in_quotes(name));
    };
    // The server's answer awaited: shown, or kept here (as one of its own).
    if (auto text = net.take_placement_text()) {
        std::string error;
        auto read = net::parse_placement(*text, error);
        if (awaited_ == Awaited::keep) {
            const auto trains_in_it = read.trains;
            const bool ok = write_local(keep_as_, flat(std::move(read), trains_in_it));
            net.note(ok ? "placement " + keep_as_ + " kept here: " + std::to_string(trains_in_it.size()) + " trains" : "placement " + keep_as_ + ": not written");
        } else {
            shown_ = std::move(read.trains);
            shown_includes_ = std::move(read.includes);
            placement_picked_.assign(shown_.size(), 1);
        }
        awaited_ = Awaited::none;
    }
    ImGui::SetNextItemWidth(200.0f);
    ImGui::InputTextWithHint("##placement_name", tr("placement's name"), placement_name_, sizeof placement_name_);
    const bool named = net::placement_name_ok(placement_name_);
    ImGui::BeginDisabled(!named);
    ImGui::SameLine();
    if (ImGui::Button(tr("Save on the server"))) net.send_command("placement save " + in_quotes(placement_name_));
    ImGui::SameLine();
    if (ImGui::Button(tr("Save here"))) {
        keep_as_ = placement_name_;
        awaited_ = Awaited::keep;
        net.send_command("placement get");
    }
    ImGui::EndDisabled();
    ImGui::TextDisabled("%s", tr("every train on the track now, its number, name, notes, kind, state and chocks"));
    // The server's.
    if (ImGui::Button(tr("The server's placements"))) net.send_command("placement list");
    for (const auto& name : net.placement_names()) {
        ImGui::PushID(("s" + name).c_str());
        if (ImGui::SmallButton(tr("Show"))) show_server(name);
        ImGui::SameLine();
        if (ImGui::SmallButton(tr("Keep here"))) {
            keep_as_ = name;
            awaited_ = Awaited::keep;
            net.send_command("placement get " + in_quotes(name));
        }
        ImGui::SameLine();
        ImGui::TextUnformatted(name.c_str());
        ImGui::PopID();
    }
    // Kept here (the single player's placements of the route too).
    if (!local_listed_) {
        local_.clear();
        std::error_code error;
        for (const auto& entry : fs::directory_iterator(folder, error)) {
            if (!entry.is_regular_file(error) || entry.path().extension() != ".placement") continue;
            const auto stem = entry.path().stem().u8string();
            local_.emplace_back(stem.begin(), stem.end());
        }
        std::sort(local_.begin(), local_.end());
        local_listed_ = true;
    }
    ImGui::TextUnformatted(tr("Kept here:"));
    ImGui::SameLine();
    if (ImGui::SmallButton(tr("Refresh"))) local_listed_ = false;
    ImGui::SameLine();
    ImGui::TextDisabled("%s", core::path_text(folder).c_str());
    for (const auto& name : local_) {
        ImGui::PushID(("l" + name).c_str());
        if (ImGui::SmallButton(tr("Show"))) show_local(name);
        ImGui::SameLine();
        if (ImGui::SmallButton(tr("Save on the server"))) {
            // As a file of the server's (the trains on its track stay), its
            // includes' trains in it: theirs may not be there.
            const auto text = read_local(name);
            std::string error;
            const auto placement = text ? net::parse_placement(*text, error) : net::Placement{};
            if (text && error.empty()) {
                std::vector<std::string> problems;
                auto all = net::resolve_placement(placement, name, read_local, problems);
                for (const auto& line : net::placement_upload_commands(name, net::write_placement(flat(placement, std::move(all))))) net.send_command(line);
            } else {
                net.note(name + ": " + (text ? error : std::string("not here")));
            }
        }
        ImGui::SameLine();
        if (ImGui::SmallButton(tr("Delete"))) {
            std::error_code fs_error;
            fs::remove(file_of(name), fs_error);
            if (shown_local_ == name) shown_.clear();
            local_listed_ = false;
        }
        ImGui::SameLine();
        ImGui::TextUnformatted(name.c_str());
        ImGui::PopID();
    }
    if (shown_.empty() && shown_includes_.empty()) return;
    // The placement shown: its includes, its trains, the ones picked put on
    // the track or saved as another placement.
    ImGui::SeparatorText(shown_from_.c_str());
    {
        const bool server = !shown_server_.empty();
        const auto& self = server ? shown_server_ : shown_local_;
        const auto& others = server ? net.placement_names() : local_;
        ImGui::TextUnformatted(trf("Includes (%zu):", shown_includes_.size()).c_str());
        std::optional<std::pair<std::string, bool>> change; // another, added
        for (std::size_t i = 0; i < shown_includes_.size(); ++i) {
            ImGui::SameLine();
            if (ImGui::SmallButton(trf("%s ×##inc%zu", shown_includes_[i].c_str(), i).c_str())) change = std::pair{shown_includes_[i], false};
        }
        ImGui::SetNextItemWidth(240.0f);
        if (!self.empty() && ImGui::BeginCombo("##include_other", tr("include another placement"))) {
            for (const auto& other : others) {
                if (other == self || std::find(shown_includes_.begin(), shown_includes_.end(), other) != shown_includes_.end()) continue;
                if (ImGui::Selectable(other.c_str())) change = std::pair{other, true};
            }
            ImGui::EndCombo();
        }
        if (change && server) {
            net.send_command("placement " + std::string(change->second ? "include " : "exclude ") + in_quotes(self) + " " + in_quotes(change->first));
            show_server(self);
        } else if (change) {
            const auto text = read_local(self);
            std::string error;
            auto placement = text ? net::parse_placement(*text, error) : net::Placement{};
            if (text && error.empty()) {
                auto& includes = placement.includes;
                if (change->second) includes.push_back(change->first);
                else includes.erase(std::remove(includes.begin(), includes.end(), change->first), includes.end());
                if (!write_local(self, placement)) net.note(self + ": not written");
                show_local(self);
            }
        }
    }
    if (ImGui::SmallButton(tr("All"))) std::fill(placement_picked_.begin(), placement_picked_.end(), 1);
    ImGui::SameLine();
    if (ImGui::SmallButton(tr("None"))) std::fill(placement_picked_.begin(), placement_picked_.end(), 0);
    static constexpr const char* kinds[] = {"STATIC", "PLAYER", "TRAFFIC", "LOOSE"};
    const char* states[] = {tr("Cold"), tr("Switched on"), tr("Running")};
    if (ImGui::BeginTable("##placement_trains", 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_ScrollY,
                          ImVec2(ui::visible_width(), 160.0f))) {
        ImGui::TableSetupColumn("");
        ImGui::TableSetupColumn(tr("No."));
        ImGui::TableSetupColumn(tr("Name"));
        ImGui::TableSetupColumn(tr("Kind"));
        ImGui::TableSetupColumn(tr("Cars"));
        ImGui::TableSetupColumn(tr("From"));
        ImGui::TableHeadersRow();
        for (std::size_t i = 0; i < shown_.size(); ++i) {
            const auto& t = shown_[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            bool on = placement_picked_[i] != 0;
            if (ImGui::Checkbox("##pick", &on)) placement_picked_[i] = on ? 1 : 0;
            ImGui::TableNextColumn();
            ImGui::Text("%u", t.number);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(net::to_utf8(t.name).c_str());
            if (!t.notes.empty() && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", net::to_utf8(t.notes).c_str());
            ImGui::TableNextColumn();
            ImGui::Text("%s, %s", t.kind < 4 ? kinds[t.kind] : "?", t.state < 3 ? states[t.state] : "?");
            ImGui::TableNextColumn();
            const bool chocked = std::any_of(t.cars.begin(), t.cars.end(), [](const net::PlacementCar& car) { return car.chocks() != 0; });
            ImGui::Text("%zu%s", t.cars.size(), chocked ? tr(", chocks") : "");
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(t.from.empty() ? tr("its own") : t.from.c_str());
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ImGui::Checkbox(tr("Remove every train on the track first"), &clear_first_);
    const auto count = static_cast<std::size_t>(std::count(placement_picked_.begin(), placement_picked_.end(), 1));
    ImGui::BeginDisabled(count == 0);
    if (ImGui::Button(trf("Put the %zu picked", count).c_str())) {
        if (clear_first_) net.send_command("placement clear");
        for (std::size_t i = 0; i < shown_.size(); ++i)
            if (placement_picked_[i]) net.send_place(net::place_of(shown_[i]));
    }
    // The picked as a placement of their own (one train's, a station's).
    ImGui::SetNextItemWidth(200.0f);
    ImGui::InputTextWithHint("##subset_name", tr("another placement's name"), subset_name_, sizeof subset_name_);
    const bool subset_named = net::placement_name_ok(subset_name_);
    net::Placement subset;
    if (subset_named) {
        for (std::size_t i = 0; i < shown_.size(); ++i) {
            if (!placement_picked_[i]) continue;
            auto t = shown_[i];
            t.from.clear();
            subset.trains.push_back(std::move(t));
        }
    }
    ImGui::BeginDisabled(!subset_named);
    ImGui::SameLine();
    if (ImGui::Button(tr("Save the picked here"))) {
        net.note(write_local(subset_name_, subset) ? trf("placement %s kept here: %zu trains", subset_name_, subset.trains.size()) : std::string(subset_name_) + ": not written");
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("Save the picked on the server"))) {
        for (const auto& line : net::placement_upload_commands(subset_name_, net::write_placement(subset))) net.send_command(line);
    }
    ImGui::EndDisabled();
    ImGui::EndDisabled();
}

void ConsolePanel::draw(NetSession& net, TrainView& trains, TrackControl* map, const core::Vfs& vfs) {
    ImGui::SetNextWindowSize(ImVec2(520.0f, 640.0f), ImGuiCond_FirstUseEver);
    // Room for the dispatching tab's two columns at the first opening.
    ImGui::SetNextWindowSize(ImVec2(900.0f, 620.0f), ImGuiCond_FirstUseEver);
    ui::keep_in_game_view("###console_panel"); // in the map editor: inside the game's picture
    // Its text wraps at its shown edge; what cannot (a row of buttons, a
    // table) scrolls sideways (2026-12-06, the organizer: the console's text
    // ran past its edges).
    if (!ImGui::Begin(tr("Dispatcher's console###console_panel"), nullptr, ImGuiWindowFlags_HorizontalScrollbar)) {
        ImGui::End();
        return;
    }
    ImGui::PushTextWrapPos(ui::wrap_pos_here());
    const auto& state = net.console_state();
    // A train picked on the map is picked here too.
    if (map && map->selected() != map_selected_) {
        map_selected_ = map->selected();
        if (const auto id = net.server_train(map_selected_)) selected_train_ = id;
    }
    const auto user_name = [&](const std::uint32_t id) -> std::string {
        if (!state || id == 0) return {};
        for (const auto& u : state->users) {
            if (u.id == id) return net::to_utf8(u.nick);
        }
        return {};
    };

    // On foot or flying (Ctrl+F): the dispatcher walks, gets into no train.
    {
        bool walking = trains.walking();
        if (ImGui::Checkbox(tr("On foot (Ctrl+F): the free camera otherwise"), &walking)) trains.ask_walk_toggle();
    }
    // The time and the pause.
    if (state) {
        ImGui::Text(tr("Time %s"), clock_text(state->time).c_str());
        ImGui::SameLine();
        if (state->paused) {
            ImGui::TextColored(ImVec4(0.9f, 0.4f, 0.1f, 1.0f), "%s", tr("paused"));
            ImGui::SameLine();
            if (ImGui::Button(tr("Resume"))) net.send_command("resume");
        } else if (ImGui::Button(tr("Pause"))) {
            net.send_command("pause");
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(80.0f);
        ImGui::InputTextWithHint("##time", tr("HH:MM"), time_, sizeof time_);
        ImGui::SameLine();
        if (ImGui::Button(tr("Set the time")) && time_[0]) net.send_command("time " + std::string(time_));
    } else {
        ImGui::TextDisabled("%s", tr("waiting for the server's state..."));
    }

    // The train picked (the server's id), when the server still has it.
    const net::ConsoleTrain* chosen = nullptr;
    if (state)
        for (const auto& t : state->trains)
            if (t.id == selected_train_) chosen = &t;

    // Three tabs (testers 2026-11-29: "the trains placed, dispatching to the
    // fore"): dispatching alone (the trains by number and name, the route
    // of the one picked), the trains and their placing, the server.
    if (ImGui::BeginTabBar("##console_tabs")) {
        if (ImGui::BeginTabItem(tr("Dispatching"))) {
            dispatching(net, trains, map, chosen);
            ImGui::EndTabItem();
        }
        // OPENRTS_CONSOLE_TAB=placement|weather (automated captures): that tab,
        // the generator (the weather) open.
        static const std::string first_tab = [] {
            const char* tab = std::getenv("OPENRTS_CONSOLE_TAB");
            return std::string(tab ? tab : "");
        }();
        static bool placement_first = first_tab == "placement";
        static bool weather_first = first_tab == "weather";
        if (ImGui::BeginTabItem(tr("Trains and placement"), nullptr, placement_first ? ImGuiTabItemFlags_SetSelected : 0)) {
            if (state) {
                if (ImGui::BeginTable("##trains", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_ScrollY,
                                      ImVec2(ui::visible_width(), 160.0f))) {
                    ImGui::TableSetupColumn(tr("No."));
                    ImGui::TableSetupColumn(tr("Kind"));
                    ImGui::TableSetupColumn(tr("Driver"));
                    ImGui::TableSetupColumn(tr("Speed"));
                    ImGui::TableSetupColumn(tr("Route"));
                    ImGui::TableHeadersRow();
                    for (const auto& t : state->trains) {
                        ImGui::TableNextRow();
                        ImGui::TableNextColumn();
                        char label[320];
                        const auto* names = net.train_names(t.id);
                        const auto name = names ? net::to_utf8(names->name) : std::string();
                        std::snprintf(label, sizeof label, "%u%s%s (%u)##train%u", t.number, name.empty() ? "" : " ", name.c_str(), t.id, t.id);
                        if (ImGui::Selectable(label, selected_train_ == t.id, ImGuiSelectableFlags_SpanAllColumns)) {
                            selected_train_ = t.id;
                            if (map) {
                                if (const auto view = net.view_train(t.id)) map->show_train(trains, view);
                            }
                        }
                        ImGui::TableNextColumn();
                        ImGui::TextUnformatted(kind_name(t.kind));
                        ImGui::TableNextColumn();
                        const auto owner = user_name(t.owner);
                        ImGui::TextUnformatted(owner.empty() ? "-" : owner.c_str());
                        ImGui::TableNextColumn();
                        if (t.stands) {
                            ImGui::TextDisabled("%s", tr("stands"));
                        } else {
                            ImGui::Text(tr("%.0f km/h"), std::abs(t.speed) * 3.6);
                        }
                        ImGui::TableNextColumn();
                        if (t.route_junctions) {
                            ImGui::Text(tr("%u route switches ahead"), t.route_junctions); // held by its route, not yet behind its tail
                        } else {
                            ImGui::TextDisabled("-");
                        }
                    }
                    ImGui::EndTable();
                }
                if (chosen) {
                    const auto id = std::to_string(chosen->id);
                    ImGui::Text(tr("Train %u, %u cars"), chosen->number, chosen->cars);
                    // Its number, name and notes (RTS's train form; everyone at the
                    // server gets them, the map shows the name).
                    {
                        const auto* names = net.train_names(chosen->id);
                        const std::string server_name = names ? net::to_utf8(names->name) : std::string();
                        const std::string server_notes = names ? net::to_utf8(names->notes) : std::string();
                        const auto put = [](char* to, const std::size_t size, const std::string& from) { std::snprintf(to, size, "%s", from.c_str()); };
                        if (form_train_ != chosen->id) {
                            form_train_ = chosen->id;
                            std::snprintf(form_number_, sizeof form_number_, "%u", chosen->number);
                            put(form_name_, sizeof form_name_, server_name);
                            put(form_notes_, sizeof form_notes_, server_notes);
                            form_name_seen_ = server_name;
                            form_notes_seen_ = server_notes;
                        } else {
                            if (server_name != form_name_seen_) {
                                if (form_name_seen_ == form_name_) put(form_name_, sizeof form_name_, server_name);
                                form_name_seen_ = server_name;
                            }
                            if (server_notes != form_notes_seen_) {
                                if (form_notes_seen_ == form_notes_) put(form_notes_, sizeof form_notes_, server_notes);
                                form_notes_seen_ = server_notes;
                            }
                        }
                        ImGui::SetNextItemWidth(90.0f);
                        ImGui::InputTextWithHint("##train_number", tr("number"), form_number_, sizeof form_number_, ImGuiInputTextFlags_CharsDecimal);
                        ImGui::SameLine();
                        ImGui::BeginDisabled(!form_number_[0] || std::strtoul(form_number_, nullptr, 10) == chosen->number);
                        if (ImGui::Button(tr("Set the number"))) net.send_command("number " + id + " " + std::string(form_number_));
                        ImGui::EndDisabled();
                        ImGui::SetNextItemWidth(-FLT_MIN);
                        ImGui::InputTextWithHint("##train_name", tr("name (the map shows it)"), form_name_, sizeof form_name_);
                        ImGui::TextUnformatted(tr("Notes"));
                        ImGui::InputTextMultiline("##train_notes", form_notes_, sizeof form_notes_, ImVec2(-FLT_MIN, 90.0f));
                        ImGui::BeginDisabled(server_name == form_name_ && server_notes == form_notes_);
                        if (ImGui::Button(tr("Save the name and notes"))) {
                            net.send_train_names(chosen->id, net::from_utf8(form_name_), net::from_utf8(form_notes_));
                        }
                        ImGui::EndDisabled();
                        ImGui::SameLine();
                        ImGui::TextDisabled("%s", tr("everyone at the server sees them"));
                    }
                    // Who drives it.
                    ImGui::SetNextItemWidth(200.0f);
                    const auto current = user_name(selected_user_);
                    if (ImGui::BeginCombo("##assign_to", current.empty() ? tr("a player...") : current.c_str())) {
                        for (const auto& u : state->users) {
                            if (u.console || !u.connected) continue;
                            const auto nick = net::to_utf8(u.nick);
                            if (ImGui::Selectable(nick.c_str(), u.id == selected_user_)) selected_user_ = u.id;
                        }
                        ImGui::EndCombo();
                    }
                    ImGui::SameLine();
                    ImGui::BeginDisabled(current.empty());
                    if (ImGui::Button(tr("Give to the player"))) net.send_command("assign " + id + " " + in_quotes(current));
                    ImGui::SameLine();
                    // Another owner (train-owners.md, 2026-12-12 at the testers'
                    // event: "give" took the train from the one driving it).
                    if (ImGui::Button(tr("Make an owner too"))) net.send_command("owner " + id + " " + in_quotes(current));
                    ImGui::EndDisabled();
                    ImGui::SameLine();
                    ImGui::BeginDisabled(chosen->owner == 0);
                    if (ImGui::Button(tr("Take back"))) net.send_command("unassign " + id);
                    ImGui::EndDisabled();
                    ImGui::TextWrapped("%s", tr("\"Give\": the train is his alone (whoever had it loses it). \"Owner too\": he drives it as well, "
                                                "in a cab of his own, beside the one who has it (openRTS 0.53.8 and newer)."));
                    if (ImGui::Button(tr("Lift off the track (its state kept)"))) net.send_command("lift " + id);
                    ImGui::SameLine();
                    if (ImGui::Button(tr("Remove for good"))) net.send_command("remove " + id);
                    // Its head and its way, two things (2026-11-29). The head is the
                    // end it is driven from: as its driver's cab says, or as set
                    // here (RTS's ТЧД "Голова сзади"); first / last name the ends of
                    // its car list. The way: moving, what it does; standing, head
                    // first unless set to back.
                    if (const auto* h = net.console_head(chosen->id)) {
                        std::string head = h->head == 0 ? tr("unknown") : h->head == 2 ? tr("at its last car") : tr("at its first car");
                        if (h->head_by_dispatcher) head += std::string(", ") + tr("set here");
                        else if (h->head != 0) head += std::string(", ") + tr("by the driver's cab");
                        if (h->cab_car != 0xFFFF && !h->head_by_dispatcher) head += ", " + trf("the driver in car %u", static_cast<unsigned>(h->cab_car) + 1u);
                        ImGui::Text("%s %s", tr("Head:"), head.c_str());
                        const auto head_button = [&](const char* label, const char* word, const bool now) {
                            ImGui::SameLine();
                            ImGui::BeginDisabled(now);
                            if (ImGui::SmallButton(label)) net.send_command("head " + id + " " + word);
                            ImGui::EndDisabled();
                        };
                        head_button(tr("At the first car"), "first", h->head_by_dispatcher && h->head == 1);
                        head_button(tr("At the last car (head at the rear)"), "last", h->head_by_dispatcher && h->head == 2);
                        head_button(tr("By the driver's cab"), "cab", !h->head_by_dispatcher);
                        const char* way = h->motion == 1   ? tr("runs head first")
                                          : h->motion == 2 ? tr("backs (away from its head)")
                                          : h->motion == 3 ? tr("moves (its head unknown)")
                                          : h->way_set == 2 ? tr("stands; goes back next (set here)")
                                          : h->way_set == 1 ? tr("stands; goes head first next (set here)")
                                                            : tr("stands; goes head first next");
                        ImGui::Text("%s %s", tr("Way:"), way);
                        const auto way_button = [&](const char* label, const char* word, const bool now) {
                            ImGui::SameLine();
                            ImGui::BeginDisabled(now);
                            if (ImGui::SmallButton(label)) net.send_command("way " + id + " " + word);
                            ImGui::EndDisabled();
                        };
                        way_button(tr("Head first"), "ahead", h->way_set == 1);
                        way_button(tr("Backing"), "back", h->way_set == 2);
                        way_button(tr("As it goes"), "auto", h->way_set == 0);
                    } else {
                        ImGui::TextDisabled("%s", tr("The server tells no head and way (a server before 0.53)."));
                    }
                    // Uncoupling (the server's "cut"): the cars after the
                    // coupling picked become a train of their own. The
                    // couplings named by their cars as this game draws the
                    // train (its car list's order), by numbers when it does
                    // not draw it with as many cars.
                    if (chosen->cars >= 2) {
                        const auto drawn = trains.inspected_cars(net.view_train(chosen->id));
                        const auto car_name = [&](const std::uint32_t i) -> std::string {
                            if (drawn.size() == chosen->cars) {
                                const auto& car = drawn[i - 1];
                                if (!car.name.empty()) return car.name;
                                auto file = car.file.substr(car.file.find_last_of('/') + 1);
                                return file.substr(0, file.rfind('.'));
                            }
                            return trf("car %u", i);
                        };
                        const auto label = [&](const std::uint32_t i) {
                            return trf("between cars %u and %u: %s | %s", i, i + 1, car_name(i).c_str(), car_name(i + 1).c_str());
                        };
                        if (cut_train_ != chosen->id || cut_at_ == 0 || cut_at_ >= chosen->cars) {
                            cut_train_ = chosen->id;
                            cut_at_ = 1;
                        }
                        ImGui::TextUnformatted(tr("Uncouple cars:"));
                        ImGui::SameLine();
                        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 22.0f);
                        if (ImGui::BeginCombo("##cut_at", label(cut_at_).c_str())) {
                            for (std::uint32_t i = 1; i < chosen->cars; ++i)
                                if (ImGui::Selectable(label(i).c_str(), i == cut_at_)) cut_at_ = i;
                            ImGui::EndCombo();
                        }
                        ImGui::SameLine();
                        if (ImGui::Button(tr("Uncouple"))) net.send_command("cut " + id + " " + std::to_string(cut_at_));
                        ImGui::TextWrapped("%s", tr("The cars after the coupling (to the last one) become a train of their own, of the same kind and "
                                                    "owner; a TRAFFIC one stands till it is told to go."));
                    }
                    // Its kind, the train left where it stands (as RTS's console).
                    {
                        static constexpr const char* words[] = {"static", "player", "traffic", "loose"};
                        static constexpr std::uint16_t kinds[] = {0, 1, 2, 3};
                        ImGui::TextUnformatted(tr("Kind:"));
                        for (int k = 0; k < 4; ++k) {
                            ImGui::SameLine();
                            const bool now = chosen->kind == kinds[k];
                            ImGui::BeginDisabled(now);
                            if (ImGui::RadioButton(kind_name(kinds[k]), now)) net.send_command("kind " + id + " " + words[k]);
                            ImGui::EndDisabled();
                        }
                    }
                    // Its category, the speed limits it obeys, set by hand or
                    // by its number and cars; its kept state reset (testers
                    // 2026-12-21: the server's "category" and "resetstate").
                    {
                        const char* categories[] = {tr("Other"), tr("Passenger"), tr("Freight")};
                        static constexpr const char* words[] = {"other", "passenger", "freight"};
                        ImGui::TextUnformatted(trf("Category: %s", categories[chosen->subtype < 3 ? chosen->subtype : 0]).c_str());
                        for (const int k : {1, 2, 0}) {
                            ui::same_line_for(categories[k]);
                            if (ImGui::SmallButton((std::string(categories[k]) + "##category").c_str())) net.send_command("category " + id + " " + words[k]);
                        }
                        ui::same_line_for(tr("By its number and cars"));
                        if (ImGui::SmallButton(tr("By its number and cars"))) net.send_command("category " + id + " auto");
                        const char* states[] = {tr("Cold, everything off"), tr("Switched on, standing"), tr("Running")};
                        static constexpr const char* state_words[] = {"cold", "on", "running"};
                        ImGui::TextUnformatted(tr("Reset its state:"));
                        ImGui::BeginDisabled(chosen->owner != 0);
                        for (int s = 0; s < 3; ++s) {
                            ui::same_line_for(states[s]);
                            if (ImGui::SmallButton((std::string(states[s]) + "##reset_state").c_str()))
                                net.send_command("resetstate " + id + " " + state_words[s]);
                        }
                        ImGui::EndDisabled();
                        ImGui::TextWrapped("%s", chosen->owner != 0 ? tr("Take it back from its player first to reset its state.")
                                                                    : tr("What was kept of it (air, devices, the DLLs' memory) is dropped; its number "
                                                                         "and place stay; its next driver gets it as chosen."));
                    }
                    // A TRAFFIC train the server drives (RTS's ДСП: "Начать
                    // движение" / "Остановить", "Изменить направление",
                    // "Задать скорость", "Разрешить прицепку").
                    if (chosen->kind == 2) {
                        if (const auto* t = net.console_traffic(chosen->id)) {
                            const std::string traffic_state = !t->driven ? std::string(tr("TRAFFIC: not driven (only nobody's and on the track)"))
                                                      : t->going ? std::string(tr("TRAFFIC: goes by the signals, the way the junctions lie"))
                                                                 : std::string(tr("TRAFFIC: stands till it is told to go"));
                            ImGui::TextWrapped("%s", traffic_state.c_str());
                            if (ImGui::Button(t->going ? tr("Stop it") : tr("Start moving")))
                                net.send_command("traffic " + id + (t->going ? " stop" : " go"));
                            ImGui::SameLine();
                            if (ImGui::Button(tr("Change direction"))) net.send_command("traffic " + id + " turn");
                            bool couples = t->couples;
                            if (ImGui::Checkbox(tr("Couple to cars standing on its way"), &couples))
                                net.send_command("traffic " + id + " couple " + (couples ? "on" : "off"));
                            ImGui::TextWrapped("%s", trf("Speed: up to %.0f km/h, speeding up %.2f, slowing down %.2f m/s2%s",
                                                         static_cast<double>(t->top_speed) * 3.6, static_cast<double>(t->acceleration),
                                                         static_cast<double>(t->deceleration),
                                                         t->own_speeds ? tr(" (its own)") : tr(" (set by the dispatcher)"))
                                                         .c_str());
                            if (traffic_form_ != chosen->id) {
                                traffic_form_ = chosen->id;
                                traffic_kmh_ = t->top_speed * 3.6f;
                                traffic_up_ = t->acceleration;
                                traffic_down_ = t->deceleration;
                            }
                            ImGui::SetNextItemWidth(140.0f);
                            ImGui::DragFloat(tr("Top speed, km/h##traffic"), &traffic_kmh_, 0.5f, 5.0f, 300.0f, "%.0f");
                            ImGui::SetNextItemWidth(140.0f);
                            ImGui::DragFloat(tr("Speeding up, m/s2##traffic"), &traffic_up_, 0.01f, 0.05f, 3.0f, "%.2f");
                            ImGui::SetNextItemWidth(140.0f);
                            ImGui::DragFloat(tr("Slowing down, m/s2##traffic"), &traffic_down_, 0.01f, 0.05f, 3.0f, "%.2f");
                            if (ImGui::Button(tr("Set the speed"))) {
                                char line[96];
                                std::snprintf(line, sizeof line, " speed %.1f %.2f %.2f", static_cast<double>(traffic_kmh_), static_cast<double>(traffic_up_),
                                              static_cast<double>(traffic_down_));
                                net.send_command("traffic " + id + line);
                            }
                            ImGui::SameLine();
                            if (ImGui::Button(tr("Its own speed"))) {
                                net.send_command("traffic " + id + " speed 0");
                                traffic_form_ = 0;
                            }
                        } else {
                            ImGui::TextDisabled("%s", tr("The server drives no TRAFFIC trains (a server before 0.67)."));
                        }
                    }
                } else {
                    ImGui::TextDisabled("%s", tr("Pick a train in the list: the map shows it."));
                }
            }
            // A new train.
            // OPENRTS_TEST_PLACE (automated captures; track_control.cpp): its consist chosen.
            if (static bool asked = false; const char* text = std::exchange(asked, true) ? nullptr : std::getenv("OPENRTS_TEST_PLACE")) {
                if (const auto test = simulation::read_test_place(text)) {
                    for (const auto& path : trains.consist_list())
                        if (consist_name(path) == test->consist) consist_ = own_cargo_of_ = path;
                    TrainView::ConsistLayout layout;
                    if (!consist_.empty() && trains.consist_layout(consist_, layout).empty()) own_cargoes_ = std::move(layout.own_cargoes);
                    own_cargo_ = test->cargo;
                    ImGui::SetNextItemOpen(true);
                }
            }
            if (ImGui::CollapsingHeader(tr("New train"))) {
                ImGui::SetNextItemWidth(-FLT_MIN);
                ImGui::InputTextWithHint("##consist_filter", tr("filter the consists"), consist_filter_, sizeof consist_filter_);
                std::string filter = consist_filter_;
                for (auto& c : filter) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                if (ImGui::BeginListBox("##consists", ImVec2(-FLT_MIN, 130.0f))) {
                    for (const auto& path : trains.consist_list()) {
                        const auto name = consist_name(path);
                        std::string lower = name;
                        for (auto& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                        if (!filter.empty() && lower.find(filter) == std::string::npos) continue;
                        if (ImGui::Selectable((name + "##" + path).c_str(), path == consist_)) consist_ = path;
                    }
                    ImGui::EndListBox();
                }
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (ImGui::BeginCombo("##path", path_.empty() ? tr("the path whose start it stands at...") : path_.c_str())) {
                    for (const auto& p : trains.route_paths()) {
                        if (ImGui::Selectable(p.file.c_str(), p.file == path_)) path_ = p.file;
                    }
                    ImGui::EndCombo();
                }
                ImGui::SetNextItemWidth(100.0f);
                ImGui::InputTextWithHint("##number", tr("number"), number_, sizeof number_, ImGuiInputTextFlags_CharsDecimal);
                ImGui::SameLine();
                ImGui::SetNextItemWidth(-FLT_MIN);
                ImGui::InputTextWithHint("##new_name", tr("name (the map shows it)"), new_name_, sizeof new_name_);
                new_train_kind_and_state(new_kind_, new_state_);
                ImGui::SameLine();
                new_train_chocks(new_chocks_);
                if (consist_ != own_cargo_of_) {
                    own_cargo_of_ = consist_;
                    own_cargo_ = {};
                    TrainView::ConsistLayout layout;
                    own_cargoes_.clear();
                    if (!consist_.empty() && trains.consist_layout(consist_, layout).empty()) own_cargoes_ = std::move(layout.own_cargoes);
                }
                new_train_cargo(own_cargo_, own_cargoes_);
                ImGui::BeginDisabled(consist_.empty() || path_.empty());
                if (ImGui::Button(tr("Put it on the track"))) {
                    // By its cars: the consist is ours, the server needs only the cars.
                    std::string error;
                    if (auto place = consist_place(vfs, consist_, error)) {
                        place->path = net::from_utf8(path_);
                        place->number = number_[0] ? static_cast<std::uint32_t>(std::strtoul(number_, nullptr, 10)) : 0u;
                        place->name = net::from_utf8(new_name_);
                        place->kind = static_cast<std::uint16_t>(new_train_kind(new_kind_));
                        place->state = static_cast<std::uint8_t>(new_state_);
                        put_chocks(*place, static_cast<std::uint8_t>(new_chocks_));
                        trains.name_own_cargo(*place, own_cargo_);
                        net.send_place(*place);
                    } else {
                        net.note(consist_name(consist_) + ": " + error);
                    }
                }
                ImGui::EndDisabled();
                ImGui::TextDisabled("%s", tr("It stands with its rear at the path's start; then give it to a player."));
            }
            if (placement_first) ImGui::SetNextItemOpen(true, ImGuiCond_Always);
            if (ImGui::CollapsingHeader(tr("Placement generator"))) {
                if (placement_first) ImGui::SetScrollHereY(0.0f);
                generator(net);
            }
            placement_first = false;
            // Trains lifted off the track (the server's "lift", 2026-12-12).
            net.ask_lifted();
            const auto& lifted = net.lifted_trains();
            if (ImGui::CollapsingHeader((trf("Lifted off the track (%zu)", lifted.size()) + "###lifted_trains").c_str())) {
                ImGui::TextWrapped("%s", tr("Kept with their state (the player's, the cargo) till put again. Elsewhere: right-click the track "
                                            "on the map, \"Put a lifted train here\"; the player gets his train back."));
                if (lifted.empty()) ImGui::TextDisabled("%s", tr("none"));
                for (const auto& t : lifted) {
                    ImGui::PushID(static_cast<int>(t.lifted_key));
                    if (ImGui::SmallButton(tr("Put where it stood"))) net.send_command("lifted put " + std::to_string(t.lifted_key));
                    ImGui::SameLine();
                    if (ImGui::SmallButton(tr("Delete for good"))) net.send_command("lifted forget " + std::to_string(t.lifted_key));
                    ImGui::SameLine();
                    auto label = t.number ? "№" + std::to_string(t.number) : std::string(tr("no number"));
                    if (!t.name.empty()) label += " " + net::to_utf8(t.name);
                    label += trf(", %zu cars", t.cars.size());
                    if (!t.owner.empty()) label += trf(", %s's", t.owner.c_str());
                    if (!t.lifted_by.empty()) label += trf("; lifted by %s", t.lifted_by.c_str());
                    ImGui::TextWrapped("%s", label.c_str());
                    ImGui::PopID();
                }
            }
            if (ImGui::CollapsingHeader(tr("Placements"))) placements(net, trains);
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem(tr("Server"), nullptr, weather_first ? ImGuiTabItemFlags_SetSelected : 0)) {
            // The players.
            if (ImGui::CollapsingHeader(tr("Players"), ImGuiTreeNodeFlags_DefaultOpen) && state) {
                if (ImGui::BeginTable("##users", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders, ImVec2(ui::visible_width(), 0.0f))) {
                    ImGui::TableSetupColumn(tr("Nick"));
                    ImGui::TableSetupColumn(tr("Status"));
                    ImGui::TableSetupColumn(tr("Trains"));
                    ImGui::TableHeadersRow();
                    for (const auto& u : state->users) {
                        ImGui::TableNextRow();
                        ImGui::TableNextColumn();
                        const auto nick = net::to_utf8(u.nick);
                        if (ImGui::Selectable((nick + "##user" + std::to_string(u.id)).c_str(), selected_user_ == u.id, ImGuiSelectableFlags_SpanAllColumns)) {
                            selected_user_ = u.id;
                        }
                        ImGui::TableNextColumn();
                        ImGui::TextUnformatted(u.console ? tr("dispatcher") : !u.connected ? tr("away") : u.playing ? tr("playing") : tr("in the menu"));
                        ImGui::TableNextColumn();
                        std::string list;
                        for (const auto t : u.trains) {
                            for (const auto& train : state->trains) {
                                if (train.id == t) list += (list.empty() ? "" : ", ") + std::to_string(train.number);
                            }
                        }
                        ImGui::TextUnformatted(list.empty() ? "-" : list.c_str());
                    }
                    ImGui::EndTable();
                }
                const auto who = user_name(selected_user_);
                ImGui::SetNextItemWidth(-FLT_MIN);
                ImGui::InputTextWithHint("##message", who.empty() ? tr("a message to everyone") : trf("a message to %s", who.c_str()).c_str(), message_,
                                         sizeof message_);
                if (ImGui::Button(tr("Send")) && message_[0]) {
                    net.send_command("say " + (who.empty() ? std::string("*") : in_quotes(who)) + " " + std::string(message_));
                    message_[0] = 0;
                }
                ImGui::SameLine();
                if (ImGui::Button(tr("To everyone"))) selected_user_ = 0;
                ImGui::SameLine();
                ImGui::BeginDisabled(who.empty());
                if (ImGui::Button(tr("Drop the player"))) net.send_command("kick " + in_quotes(who));
                ImGui::EndDisabled();
                ImGui::SameLine();
                if (state->admits) {
                    if (ImGui::Button(tr("Take no new players"))) net.send_command("admit off");
                } else if (ImGui::Button(tr("Take new players"))) {
                    net.send_command("admit on");
                }
            }
            if (weather_first) ImGui::SetNextItemOpen(true, ImGuiCond_Always);
            if (ImGui::CollapsingHeader(tr("Weather##console"))) weather(net);
            if (ImGui::CollapsingHeader(tr("Signals"))) signals(net, trains);
            // What the server answered, and any command.
            if (ImGui::CollapsingHeader(tr("Log and commands"), ImGuiTreeNodeFlags_DefaultOpen)) {
                bell_settings(trains, vfs);
                const auto& log = net.console_log();
                if (ImGui::BeginChild("##log", ImVec2(ui::visible_width(), 140.0f), ImGuiChildFlags_Borders)) {
                    ImGui::PushTextWrapPos(ui::wrap_pos_here());
                    for (const auto& line : log) ImGui::TextUnformatted(line.c_str());
                    ImGui::PopTextWrapPos();
                    if (log.size() != log_seen_) {
                        ImGui::SetScrollHereY(1.0f);
                        log_seen_ = log.size();
                    }
                }
                ImGui::EndChild();
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (ImGui::InputTextWithHint("##command", tr("a server command (help)"), command_, sizeof command_, ImGuiInputTextFlags_EnterReturnsTrue) &&
                    command_[0]) {
                    net.send_command(command_);
                    command_[0] = 0;
                    ImGui::SetKeyboardFocusHere(-1);
                }
            }
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::PopTextWrapPos();
    ImGui::End();
}

// The placement generator (testers 2026-11-29), as the server window's:
// the server's `generate` command from the rules; what it put comes in the
// log ("Сервер" tab), saved then as any placement.
bool ConsolePanel::approach_bell() {
    if (!approach_bell_) approach_bell_ = remembered("console_approach_bell").value_or("0") == "1";
    if (!bell_picked_only_) {
        const auto kept = remembered("console_approach_stations").value_or("*");
        bell_picked_only_ = kept != "*";
        if (*bell_picked_only_) {
            std::size_t from = 0;
            while (from <= kept.size()) {
                const auto end = (std::min)(kept.find('|', from), kept.size());
                if (end > from) bell_stations_.insert(kept.substr(from, end - from));
                from = end + 1;
            }
        }
    }
    return *approach_bell_;
}

bool ConsolePanel::station_picked(const std::string& station) const {
    return !bell_picked_only_ || !*bell_picked_only_ || bell_stations_.contains(station);
}

bool ConsolePanel::approach(const net::ConsoleApproach& a) {
    const bool bell = approach_bell();
    if (!approach_notices_) approach_notices_ = remembered("console_approach_notices").value_or("1") == "1";
    if (!station_picked(net::to_utf8(a.station))) return false;
    if (*approach_notices_) {
        const auto signal = net::to_utf8(a.signal);
        const auto station = net::to_utf8(a.station);
        const auto where = station.empty() ? signal : station + ", " + signal;
        auto text = a.section == 1 ? trf("No. %u: before home signal %s", static_cast<unsigned>(a.number), where.c_str())
                                   : trf("No. %u: before the signal in front of home signal %s", static_cast<unsigned>(a.number), where.c_str());
        notices_.push_back({.text = std::move(text), .item = a.item, .id = next_notice_++});
        if (notices_.size() > 4) notices_.erase(notices_.begin());
    }
    return bell;
}

void ConsolePanel::radio_call(const std::string& text, const std::uint64_t view_train) {
    notices_.push_back({.text = text, .id = next_notice_++, .call = true, .train = view_train});
    if (notices_.size() > 4) notices_.erase(notices_.begin());
}

void ConsolePanel::notices(TrackControl* map, const simulation::SignalSystem* signals, TrainView* trains) {
    if (notices_.empty()) return;
    const double now = ImGui::GetTime();
    std::erase_if(notices_, [&](const Notice& n) { return n.shown_at >= 0.0 && now - n.shown_at > (n.call ? 12.0 : 15.0); });
    if (notices_.empty()) return;
    const auto view = ui::game_view();
    const float width = (std::min)(380.0f, view.size.x * 0.4f);
    // The bottom right corner (at the top they hid the map's cross).
    ImGui::SetNextWindowPos(ImVec2(view.pos.x + view.size.x - 12.0f, view.pos.y + view.size.y - 40.0f), ImGuiCond_Always, ImVec2(1.0f, 1.0f));
    ImGui::SetNextWindowSize(ImVec2(width, 0.0f), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.0f);
    const auto flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                       ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_AlwaysAutoResize;
    if (ImGui::Begin("###approach_notices", nullptr, flags)) {
        std::optional<std::uint64_t> shut;
        for (auto& n : notices_) {
            if (n.shown_at < 0.0) n.shown_at = now;
            ImGui::PushID(static_cast<int>(n.id));
            // A radio call's on an amber ground (the chat's colour for it).
            ImGui::PushStyleColor(ImGuiCol_ChildBg, n.call ? IM_COL32(88, 58, 18, 235) : IM_COL32(40, 46, 60, 235));
            // Its height from its text wrapped (no child auto-size: it lagged a
            // frame and cut the last line off).
            const auto& style = ImGui::GetStyle();
            const float cross = ImGui::GetFrameHeight();
            const float wrap = (std::max)(40.0f, width - style.WindowPadding.x * 4.0f - cross - style.ItemSpacing.x);
            const float height = ImGui::CalcTextSize(n.text.c_str(), nullptr, false, wrap).y + style.ItemSpacing.y + ImGui::GetTextLineHeight() +
                                 style.WindowPadding.y * 2.0f;
            if (ImGui::BeginChild("##notice", ImVec2(0.0f, height), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar)) {
                ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + wrap);
                ImGui::TextUnformatted(n.text.c_str());
                ImGui::PopTextWrapPos();
                ImGui::TextDisabled("%s", !n.call ? tr("Click: the map to the signal")
                                          : n.train != 0 ? tr("A radio call. Click: the map to the train")
                                                         : tr("A radio call"));
                // The cross at the top right; a click anywhere else: the map.
                ImGui::SetCursorPos(ImVec2(ImGui::GetWindowWidth() - style.WindowPadding.x - cross, style.WindowPadding.y));
                if (ImGui::SmallButton("x")) shut = n.id;
                const bool on_cross = ImGui::IsItemHovered();
                const bool clicked = !on_cross && ImGui::IsWindowHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && map;
                if (clicked && !n.call && signals) (void)map->show_signal(*signals, n.item);
                if (clicked && n.call && n.train != 0 && trains) map->show_train(*trains, n.train);
            }
            ImGui::EndChild();
            ImGui::PopStyleColor();
            ImGui::PopID();
        }
        if (shut) std::erase_if(notices_, [&](const Notice& n) { return n.id == *shut; });
    }
    ImGui::End();
}

void ConsolePanel::save_bell_stations() {
    if (!*bell_picked_only_) {
        remember("console_approach_stations", "*");
        return;
    }
    std::string joined;
    for (const auto& s : bell_stations_) joined += (joined.empty() ? "" : "|") + s;
    remember("console_approach_stations", joined);
}

// The bell on or off, for every station or for those ticked (the route
// database's stations, read once).
void ConsolePanel::bell_settings(const TrainView& trains, const core::Vfs& vfs) {
    (void)approach_bell();
    if (!approach_notices_) approach_notices_ = remembered("console_approach_notices").value_or("1") == "1";
    if (ui::wrapped_checkbox(tr("A bell as a train takes an approach section of a station (the two block sections before its home signal)"),
                             &*approach_bell_))
        remember("console_approach_bell", *approach_bell_ ? "1" : "0");
    if (ui::wrapped_checkbox(tr("Notices of it in the corner (a click: the map to the home signal)"), &*approach_notices_))
        remember("console_approach_notices", *approach_notices_ ? "1" : "0");
    if (!*approach_bell_ && !*approach_notices_) return;
    ImGui::Indent();
    if (ImGui::RadioButton(tr("For every station"), !*bell_picked_only_)) {
        bell_picked_only_ = false;
        save_bell_stations();
    }
    if (ImGui::RadioButton(tr("Only for the stations ticked"), *bell_picked_only_)) {
        bell_picked_only_ = true;
        save_bell_stations();
    }
    if (*bell_picked_only_) {
        if (!route_stations_read_) {
            route_stations_read_ = true;
            const auto database = formats::load_route_database(vfs, trains.route());
            std::set<std::string> names;
            for (const auto& point : database.points)
                if (!point.station.empty()) names.insert(point.station);
            route_stations_.assign(names.begin(), names.end());
        }
        if (route_stations_.empty()) {
            ImGui::TextUnformatted(tr("The route database has no stations"));
        } else {
            std::size_t ticked = 0;
            for (const auto& s : route_stations_) ticked += bell_stations_.contains(s) ? 1 : 0;
            ImGui::TextUnformatted(trf("%zu of %zu stations ticked", ticked, route_stations_.size()).c_str());
            if (ImGui::SmallButton(tr("Tick all"))) {
                bell_stations_.insert(route_stations_.begin(), route_stations_.end());
                save_bell_stations();
            }
            ImGui::SameLine();
            if (ImGui::SmallButton(tr("Untick all"))) {
                bell_stations_.clear();
                save_bell_stations();
            }
            if (ImGui::BeginChild("##bell_stations", ImVec2(ui::visible_width(), 120.0f), ImGuiChildFlags_Borders)) {
                for (const auto& s : route_stations_) {
                    bool on = bell_stations_.contains(s);
                    if (ui::wrapped_checkbox(s.c_str(), &on)) {
                        if (on) bell_stations_.insert(s);
                        else bell_stations_.erase(s);
                        save_bell_stations();
                    }
                }
            }
            ImGui::EndChild();
        }
    }
    ImGui::Unindent();
}

void ConsolePanel::generator(NetSession& net) {
    ImGui::SetNextItemWidth(120.0f);
    ImGui::InputInt(tr("trains##generate"), &generate_count_);
    generate_count_ = std::clamp(generate_count_, 1, 500);
    const char* kinds[] = {tr("any trains"), tr("passenger trains"), tr("freight trains"), tr("engines alone")};
    ImGui::SetNextItemWidth(180.0f);
    ImGui::Combo(tr("kind##generate"), &generate_kind_, kinds, 4);
    ImGui::SetNextItemWidth(220.0f);
    ImGui::InputFloat2(tr("mass, t (from, to; 0 any)"), generate_mass_, "%.0f");
    ImGui::SetNextItemWidth(220.0f);
    ImGui::InputFloat2(tr("length, m (from, to; 0 any)"), generate_length_, "%.0f");
    ImGui::SetNextItemWidth(400.0f);
    ImGui::InputTextWithHint("##generate_at", tr("stations whose name has (empty: every one)"), generate_at_, sizeof generate_at_);
    ImGui::Checkbox(tr("the engines alone on the depots' tracks (\"депо\", \"ТЧ\", \"отстой\")"), &generate_depots_);
    ImGui::Checkbox(tr("an electric engine only under its line (DC or AC)"), &generate_by_line_);
    ImGui::Checkbox(tr("a rake of cars on a station track gets an engine at its head"), &generate_engine_);
    if (ImGui::Button(tr("Generate"))) {
        static constexpr const char* words[] = {"any", "passenger", "freight", "engines"};
        const auto range = [](const float* r) {
            char text[64];
            std::snprintf(text, sizeof text, "%.0f-%.0f", static_cast<double>((std::max)(r[0], 0.0f)), static_cast<double>((std::max)(r[1], 0.0f)));
            return std::string(text);
        };
        std::string command = "generate " + std::to_string(generate_count_) + " " + words[std::clamp(generate_kind_, 0, 3)];
        if (generate_mass_[0] > 0.0f || generate_mass_[1] > 0.0f) command += " mass " + range(generate_mass_);
        if (generate_length_[0] > 0.0f || generate_length_[1] > 0.0f) command += " length " + range(generate_length_);
        if (generate_at_[0]) command += " at " + in_quotes(generate_at_);
        if (!generate_depots_) command += " nodepots";
        if (!generate_by_line_) command += " anyline";
        if (!generate_engine_) command += " noengine";
        net.send_command(command);
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%s", tr("what it put: the log on the \"Server\" tab; then save it under Placements"));
}

// The dispatching tab: on the left the trains by number and name, their
// colour what they do; on the right the route of the one picked (its
// station routes, a route to a signal), nothing else.
void ConsolePanel::dispatching(NetSession& net, TrainView& trains, TrackControl* map, const net::ConsoleTrain* chosen) {
    const auto& state = net.console_state();
    if (!state) {
        ImGui::TextDisabled("%s", tr("waiting for the server's state..."));
        return;
    }
    if (state->trains.empty()) {
        ImGui::TextWrapped("%s", tr("No trains yet: put them on the track on the \"Trains and placement\" tab."));
        return;
    }
    // OPENRTS_CONSOLE_PICK=<number> (automated captures): that train picked.
    if (static const char* pick = std::getenv("OPENRTS_CONSOLE_PICK"); pick && !selected_train_)
        for (const auto& t : state->trains)
            if (t.number == static_cast<std::uint32_t>(std::atoi(pick))) selected_train_ = t.id;
    const auto user_name = [&](const std::uint32_t id) -> std::string {
        if (id == 0) return {};
        for (const auto& u : state->users)
            if (u.id == id) return net::to_utf8(u.nick);
        return {};
    };
    const ImVec4 moving{0.45f, 0.95f, 0.45f, 1.0f}, waiting_colour{1.0f, 0.55f, 0.0f, 1.0f}, routed{0.45f, 0.7f, 1.0f, 1.0f};
    if (ImGui::BeginTable("##dispatching", 2, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV, ImVec2(ui::visible_width(), 0.0f))) {
        ImGui::TableSetupColumn("##list", ImGuiTableColumnFlags_WidthFixed, 230.0f);
        ImGui::TableSetupColumn("##route", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        // Its order (testers 2026-12-05: a button to sort by the train's
        // number), remembered.
        if (!sort_by_number_) sort_by_number_ = remembered("console_sort_by_number").value_or("0") == "1";
        if (ui::wrapped_checkbox(tr("Sort by the train's number"), &*sort_by_number_))
            remember("console_sort_by_number", *sort_by_number_ ? "1" : "0");
        std::vector<const net::ConsoleTrain*> listed;
        listed.reserve(state->trains.size());
        for (const auto& t : state->trains) listed.push_back(&t);
        if (*sort_by_number_)
            std::stable_sort(listed.begin(), listed.end(), [](const auto* a, const auto* b) { return a->number < b->number; });
        // The list, and under it what its colours say (two lines).
        const float legend = 2.0f * ImGui::GetTextLineHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y;
        // A long name scrolls sideways.
        if (ImGui::BeginChild("##train_list", ImVec2(0.0f, (std::max)(ImGui::GetContentRegionAvail().y - legend, 200.0f)), ImGuiChildFlags_None,
                              ImGuiWindowFlags_HorizontalScrollbar)) {
            for (const auto* listed_train : listed) {
                const auto& t = *listed_train;
                const auto* names = net.train_names(t.id);
                const auto name = names ? net::to_utf8(names->name) : std::string();
                const bool waits = net.console_waiting(t.id) != nullptr || segment_blocked(net, *state, t.id);
                const ImVec4 colour = waits ? waiting_colour : t.route_junctions ? routed : !t.stands ? moving : ImGui::GetStyle().Colors[ImGuiCol_TextDisabled];
                char label[320];
                std::snprintf(label, sizeof label, "%u%s%s##dispatch%u", t.number, name.empty() ? "" : "  ", name.c_str(), t.id);
                ImGui::PushStyleColor(ImGuiCol_Text, colour);
                if (ImGui::Selectable(label, selected_train_ == t.id)) {
                    selected_train_ = t.id;
                    if (map)
                        if (const auto view = net.view_train(t.id)) map->show_train(trains, view);
                }
                ImGui::PopStyleColor();
            }
        }
        ImGui::EndChild();
        ImGui::TextColored(moving, "%s", tr("moves"));
        ImGui::SameLine();
        ImGui::TextDisabled("%s", tr("stands"));
        ImGui::TextColored(routed, "%s", tr("route set"));
        ImGui::SameLine();
        ImGui::TextColored(waiting_colour, "%s", tr("route waits"));
        ImGui::TableNextColumn();
        if (!chosen) {
            ImGui::TextDisabled("%s", tr("Pick a train in the list: the map shows it."));
        } else {
            const auto id = std::to_string(chosen->id);
            const auto* names = net.train_names(chosen->id);
            const auto name = names ? net::to_utf8(names->name) : std::string();
            const auto driver = user_name(chosen->owner);
            ImGui::Text("%u%s%s", chosen->number, name.empty() ? "" : "  ", name.c_str());
            ImGui::SameLine();
            ImGui::TextDisabled("%s, %s", driver.empty() ? tr("no driver") : driver.c_str(),
                                chosen->stands ? tr("stands") : trf("%.0f km/h", std::abs(chosen->speed) * 3.6).c_str());
            route_setting(net, *state);
            // Its route to a signal.
            ImGui::SetNextItemWidth(200.0f);
            ImGui::InputTextWithHint("##route_to", tr("signal (litera), e.g. NM1"), signal_, sizeof signal_);
            // The buttons break to the next row in a narrow column.
            ui::same_line_for(tr("Set the route"));
            if (ImGui::Button(tr("Set the route")) && signal_[0]) net.send_command("route " + id + " " + std::string(signal_));
            ui::same_line_for(tr("Shunting order"));
            // The same as a shunting order (onto cars there, 5 m short of
            // them) or a reception by the invitation signal (2026-12-03).
            if (ImGui::Button(tr("Shunting order")) && signal_[0]) net.send_command("route " + id + " shunt " + std::string(signal_));
            ui::same_line_for(tr("By the invitation signal"));
            if (ImGui::Button(tr("By the invitation signal")) && signal_[0]) net.send_command("route " + id + " invite " + std::string(signal_));
            ui::same_line_for(tr("Cancel the route"));
            const auto* waiting = net.console_waiting(chosen->id);
            ImGui::BeginDisabled(chosen->route_junctions == 0 && !waiting);
            if (ImGui::Button(tr("Cancel the route"))) net.send_command("route " + id + " cancel");
            ImGui::EndDisabled();
            // A route by signals waiting for its junctions (the server sets
            // it once they are free; on the map in orange).
            if (waiting) {
                ImGui::TextColored(ImVec4(1.0f, 0.55f, 0.0f, 1.0f), "%s",
                                   trf("Its route waits (%u s): %s", waiting->waited, net::to_utf8(waiting->why).c_str()).c_str());
                ui::same_line_for(tr("Do not wait"));
                if (ImGui::SmallButton(tr("Do not wait"))) net.send_command("route " + id + " cancel");
            }
            // A route given up as the train approached: its junctions held
            // a while more (on the map in red).
            if (const auto* releasing = net.console_releasing(chosen->id)) {
                ImGui::TextColored(ImVec4(1.0f, 0.35f, 0.3f, 1.0f), "%s",
                                   trf("Route given up as the train approached: junctions %s held %d:%02d more",
                                       net::to_utf8(releasing->why).c_str(), static_cast<int>(releasing->waited / 60),
                                       static_cast<int>(releasing->waited % 60))
                                       .c_str());
            }
            ImGui::TextDisabled("%s", tr("Several signal names in turn give a route through them. The junctions stay set until the train's rear has passed them."));
        }
        ImGui::EndTable();
    }
    if (ImGui::CollapsingHeader(tr("Every train's queue"))) all_queues(net, *state);
    // Routes without a train (2026-12-03): from a signal to a signal by
    // their names; the first train onto one takes it. Listed, cancelled.
    if (net.free_routes_server() && ImGui::CollapsingHeader(tr("Routes without a train"))) {
        ImGui::SetNextItemWidth(120.0f);
        ImGui::InputTextWithHint("##free_from", tr("from signal"), free_from_, sizeof free_from_);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(200.0f);
        ImGui::InputTextWithHint("##free_to", tr("to signal (several: through them)"), free_to_, sizeof free_to_);
        ImGui::BeginDisabled(!free_from_[0] || !free_to_[0]);
        const auto set = [&](const char* label, const char* word, const char* id) {
            if (ImGui::Button((std::string(label) + id).c_str()))
                net.send_command(std::string("route from ") + word + free_from_ + " " + free_to_);
        };
        set(tr("Train order"), "", "##free_train");
        ImGui::SameLine();
        set(tr("Shunting order"), "shunt ", "##free_shunt");
        ImGui::SameLine();
        set(tr("By the invitation signal"), "invite ", "##free_invite");
        ImGui::EndDisabled();
        const auto& routes = net.console_free_routes();
        if (routes.empty()) ImGui::TextDisabled("%s", tr("none"));
        for (const auto& f : routes) {
            const char* kind = f.kind == 1 ? tr("shunting order") : f.kind == 2 ? tr("by the invitation signal") : tr("train order");
            const auto label = net::to_utf8(f.label);
            const auto who = f.train ? trf("taken by train %u", net.train_number(f.train) ? net.train_number(f.train) : f.train) : std::string(tr("no train yet"));
            ImGui::TextUnformatted(trf("%s, %s, %s", label.c_str(), kind, who.c_str()).c_str());
            ImGui::SameLine();
            if (ImGui::SmallButton((std::string(tr("Cancel")) + "##free" + std::to_string(f.number)).c_str()))
                net.send_command("route free " + std::to_string(f.number) + " cancel");
        }
    }
}

void ConsolePanel::route_setting(NetSession& net, const net::ConsoleState& state) {
    static constexpr const char* states[] = {"waiting", "set", "set part of the way", "the train on it", "the train has left it"};
    const auto state_text = [](const net::ConsoleSegment& g) {
        return std::string(tr(g.state < 5 ? states[g.state] : "?")) + ", " + std::to_string(g.thrown) + "/" + std::to_string(g.junctions);
    };
    const auto segment_text = [](const net::ConsoleSegment& g) {
        return net::to_utf8(g.station) + ": " + net::to_utf8(g.name) + (g.reverse ? tr(" (from its end)") : "");
    };
    const auto number_of = [&](const std::uint32_t id) {
        for (const auto& t : state.trains) {
            if (t.id == id) return t.number;
        }
        return id;
    };
    if (!selected_train_) {
        ImGui::TextDisabled("%s", tr("Pick a train in the list: the map shows it."));
    } else {
        // Its queue (rts_server.exe's upper list).
        ImGui::SeparatorText(tr("Its queue"));
        std::uint32_t last = 0;
        for (const auto& g : state.segments) {
            if (g.train != selected_train_) continue;
            last = g.id;
            char label[48];
            std::snprintf(label, sizeof label, "%s##cancel%u", tr("Cancel"), g.id);
            if (ImGui::SmallButton(label)) net.send_command("segment cancel " + std::to_string(g.id));
            ImGui::SameLine();
            ImGui::TextWrapped("%s, %s", segment_text(g).c_str(), state_text(g).c_str());
            segment_wait_line(net, g);
        }
        if (last == 0) ImGui::TextDisabled("%s", tr("nothing queued"));
        // Asked again when the train or its queue's end changes, the way is
        // turned, and every 3 s (the train moves on).
        const auto key = std::to_string(selected_train_) + "/" + std::to_string(last);
        if (key != next_key_) {
            next_key_ = key;
            back_ = false;
            back_by_hand_ = false;
            picked_.reset();
            next_asked_ = -10.0;
        }
        // The way it runs, as the server knows it (its speed's sign, else
        // its driver's cab end, else the way it last moved; organisers
        // 2026-11-28), till a button turns it by hand. Only with nothing
        // queued: from a queue's end "back" means reversing there.
        if (!back_by_hand_ && last == 0) {
            for (const auto& t : state.trains) {
                if (t.id != selected_train_ || t.rear_first == back_) continue;
                back_ = t.rear_first;
                picked_.reset();
                next_asked_ = -10.0;
            }
        }
        const double now = ImGui::GetTime();
        if (now - next_asked_ >= 3.0) {
            net.ask_next_routes(selected_train_, back_);
            next_asked_ = now;
        }
        // What can be set next, from there, the way chosen.
        ImGui::SeparatorText(tr("Routes it can take"));
        const auto& next = net.next_routes();
        const bool current = next && next->train == selected_train_ && next->back == back_;
        // The routes that stand set already ahead of the train (from the АРМ,
        // on another dispatcher's map): the list goes on from the last one's
        // end, one click gives them to the train (2026-12-27).
        const bool any_standing = current && !next->chain.empty();
        const bool go_on = any_standing && from_standing_;
        if (current && next->found) {
            const auto after = net::to_utf8(next->after_name);
            const auto from = go_on ? trf("From the end of %s", net::to_utf8(next->chain.back().name).c_str())
                              : next->after != 0 ? (back_ ? trf("From the end of %s, back (it reverses there)", after.c_str()) : trf("From the end of %s", after.c_str()))
                                                : std::string(back_ ? tr("From the train's rear (it goes rear first)") : tr("From the train's head"));
            ImGui::TextUnformatted(from.c_str());
        }
        if (ImGui::Button(back_ ? tr("Direction: back (change)") : tr("Direction: ahead (change)"))) {
            back_ = !back_;
            back_by_hand_ = true;
            picked_.reset();
            next_asked_ = -10.0;
        }
        if (any_standing && ui::wrapped_checkbox(tr("Go on from the routes set already"), &from_standing_)) picked_.reset();
        ImGui::TextDisabled("%s", tr("green: main track; lilac: onto a wrong track; [П] a platform, then the track's length"));
        if (any_standing) ImGui::TextDisabled("%s", tr("blue: set already, a click gives it to the train"));
        std::string picked_name;
        // The second click of a double one: the list under it is another by then.
        const bool quiet = now - queued_at_ < 0.6;
        const auto name_of = [](const net::ConsoleRouteChoice& c) {
            return net::to_utf8(c.station) + ": " + net::to_utf8(c.name) + (c.reverse ? tr(" (from its end)") : "");
        };
        if (!current) {
            ImGui::TextDisabled("%s", tr("asking the server..."));
        } else if (!next->found) {
            ImGui::TextDisabled("%s", tr("the train is not on the server's track"));
        } else if (ImGui::BeginListBox("##available", ImVec2(-FLT_MIN, (std::max)(ImGui::GetContentRegionAvail().y - 150.0f, 170.0f)))) {
            for (std::size_t k = 0; go_on && k < next->chain.size(); ++k) {
                const auto& c = next->chain[k];
                if (ui::standing_route_row(name_of(c).c_str(), ui::standing_route_words(c.standing), ("chain" + std::to_string(k)).c_str()) && !quiet)
                    queue_routes(net, *next, k + 1, false);
            }
            const auto& offered = go_on ? next->onward : next->routes;
            if (offered.empty()) ImGui::TextDisabled("%s", tr("none from here this way"));
            for (const auto& c : offered) {
                std::string label = name_of(c);
                if (c.standing != 0) {
                    // The first one ahead of the train: a click gives it to it. Another (behind another
                    // train): as any route.
                    const bool first = !go_on && any_standing && next->chain.front().route == c.route && next->chain.front().reverse == c.reverse;
                    const bool is = picked_ && picked_->first == c.route && picked_->second == c.reverse;
                    if (is) picked_name = net::to_utf8(c.name);
                    if (!ui::standing_route_row(label.c_str(), ui::standing_route_words(c.standing), ("next" + std::to_string(c.route) + (c.reverse ? "r" : "")).c_str(), is) || quiet)
                        continue;
                    if (first) {
                        queue_routes(net, *next, 1, false);
                    } else {
                        picked_ = std::pair{c.route, c.reverse};
                        picked_name = net::to_utf8(c.name);
                        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) queue_routes(net, *next, go_on ? next->chain.size() : 0, true);
                    }
                    continue;
                }
                if (c.platform) label += " [П]";
                if (c.track_length > 0.0f) label += ' ' + trf("%.0f m", c.track_length);
                if (c.distance > 50.0f) label += "  " + trf("in %.1f km", c.distance / 1000.0f);
                const bool is = picked_ && picked_->first == c.route && picked_->second == c.reverse;
                if (is) picked_name = net::to_utf8(c.name);
                label += "##next" + std::to_string(c.route) + (c.reverse ? "r" : "");
                const bool colored = c.wrong_way || c.main_track;
                if (c.wrong_way) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.8f, 0.55f, 1.0f, 1.0f));
                else if (c.main_track) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.45f, 0.95f, 0.45f, 1.0f));
                if (ImGui::Selectable(label.c_str(), is, ImGuiSelectableFlags_AllowDoubleClick) && !quiet) {
                    picked_ = std::pair{c.route, c.reverse};
                    picked_name = net::to_utf8(c.name);
                    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) queue_routes(net, *next, go_on ? next->chain.size() : 0, true);
                }
                if (colored) ImGui::PopStyleColor();
            }
            ImGui::EndListBox();
            // Offered no more from the end of those set already.
            if (go_on && picked_name.empty()) picked_.reset();
        }
        ImGui::Checkbox(tr("hold the next"), &hold_);
        ui::same_line_if_fits(110.0f + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize(tr("priority")).x);
        ImGui::SetNextItemWidth(110.0f);
        ImGui::InputInt(tr("priority"), &priority_);
        priority_ = (std::max)(priority_, 0);
        ImGui::BeginDisabled(!picked_ || !current);
        const auto set_label = !picked_ || picked_name.empty() ? std::string(tr("Set the route picked"))
                               : go_on                         ? trf("Set: %s (and those set before it: %zu)", picked_name.c_str(), next->chain.size())
                                                               : trf("Set: %s", picked_name.c_str());
        if (ui::wrapped_button((set_label + "##set_route").c_str()) && current) queue_routes(net, *next, go_on ? next->chain.size() : 0, true);
        ImGui::EndDisabled();
        if (!picked_) ImGui::TextDisabled("%s", tr("pick a route in the list (a double click sets it)"));
    }
}

// Every train's queue (rts_server.exe's lower list).
void ConsolePanel::all_queues(NetSession& net, const net::ConsoleState& state) {
    static constexpr const char* states[] = {"waiting", "set", "set part of the way", "the train on it", "the train has left it"};
    const auto state_text = [](const net::ConsoleSegment& g) {
        return std::string(tr(g.state < 5 ? states[g.state] : "?")) + ", " + std::to_string(g.thrown) + "/" + std::to_string(g.junctions);
    };
    const auto segment_text = [](const net::ConsoleSegment& g) {
        return net::to_utf8(g.station) + ": " + net::to_utf8(g.name) + (g.reverse ? tr(" (from its end)") : "");
    };
    const auto number_of = [&](const std::uint32_t id) {
        for (const auto& t : state.trains) {
            if (t.id == id) return t.number;
        }
        return id;
    };
    if (state.segments.empty()) {
        ImGui::TextDisabled("%s", tr("nothing queued"));
    } else if (ImGui::BeginTable("##segments", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit, ImVec2(ui::visible_width(), 0.0f))) {
        ImGui::TableSetupColumn(tr("train"));
        ImGui::TableSetupColumn(tr("station route"), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn(tr("state"));
        ImGui::TableSetupColumn("");
        ImGui::TableHeadersRow();
        for (const auto& g : state.segments) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::Text("%u", number_of(g.train));
            ImGui::TableNextColumn();
            ui::wrapped_text(segment_text(g).c_str());
            segment_wait_line(net, g);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(state_text(g).c_str());
            ImGui::TableNextColumn();
            char label[48];
            std::snprintf(label, sizeof label, "%s##cancel_all%u", tr("Cancel"), g.id);
            if (ImGui::SmallButton(label)) net.send_command("segment cancel " + std::to_string(g.id));
        }
        ImGui::EndTable();
    }
}

// Queued as the server's "segment" lines: each from its end, rear first when
// the train runs so from there, its priority; the last holding the next.
void ConsolePanel::queue_routes(NetSession& net, const net::ConsoleNext& next, const std::size_t standing, const bool picked) {
    if (!selected_train_) return;
    std::vector<std::pair<std::uint32_t, bool>> routes;
    for (std::size_t k = 0; k < standing && k < next.chain.size(); ++k) routes.emplace_back(next.chain[k].route, next.chain[k].reverse);
    if (picked && picked_) routes.push_back(*picked_);
    for (std::size_t k = 0; k < routes.size(); ++k) {
        std::string line = "segment " + std::to_string(selected_train_) + " " + std::to_string(routes[k].first);
        if (routes[k].second) line += " back";
        if (hold_ && k + 1 == routes.size()) line += " hold";
        if (next.rear_first) line += " rear";
        if (priority_ > 0) line += " priority " + std::to_string(priority_);
        net.send_command(line);
    }
    picked_.reset();
    next_asked_ = -10.0;
    queued_at_ = ImGui::GetTime();
}

void ConsolePanel::weather(NetSession& net) {
    const auto& w = net.server_weather();
    if (!w) {
        ui::wrapped_hint(tr("The server has not told its weather yet (an older openRTS server tells none)."));
        return;
    }
    // What stands, or the dynamic weather (the server's `weather`).
    static constexpr const char* words[] = {"clear", "snow", "rain", "storm"};
    const char* weathers[] = {tr("Clear"), tr("Snow"), tr("Rain"), tr("Thunderstorm")};
    int kind = w->weather < 4 ? w->weather : 0;
    ImGui::BeginDisabled(w->dynamic != 0);
    ImGui::SetNextItemWidth(160.0f);
    if (ImGui::Combo(tr("Weather"), &kind, weathers, 4)) net.send_command(std::string("weather ") + words[kind]);
    ImGui::EndDisabled();
    bool dynamic = w->dynamic != 0;
    if (ui::wrapped_checkbox(tr("Dynamic weather (openRTS)"), &dynamic))
        net.send_command(dynamic ? std::string("weather dynamic") : std::string("weather ") + words[kind]);

    // How hard the rain and snow fall, the wind (`precipitation`, `wind`).
    const auto& e = net.server_weather_effects();
    if (!e) {
        ui::wrapped_hint(tr("This server sets no rain and snow strength or wind (an older openRTS server)."));
        return;
    }
    const ui::WeatherEffectsChoice server{
        .strength = e->strength, .amount = e->amount, .wind_by_hand = e->wind != 0, .wind_speed = e->wind_speed, .wind_from = e->wind_from};
    const auto same = [](const ui::WeatherEffectsChoice& a, const ui::WeatherEffectsChoice& b) {
        return a.strength == b.strength && (a.strength != 4 || std::abs(a.amount - b.amount) < 0.01f) && a.wind_by_hand == b.wind_by_hand &&
               (!a.wind_by_hand || (std::abs(a.wind_speed - b.wind_speed) < 0.05f && std::abs(a.wind_from - b.wind_from) < 0.5f));
    };
    const double now = ImGui::GetTime();
    if (weather_sent_ && (same(*weather_sent_, server) || now - weather_sent_at_ > 3.0)) weather_sent_.reset();
    if (!weather_editing_ && !weather_sent_) weather_edit_ = server;
    const auto edit = ui::weather_effects_controls(weather_edit_);
    weather_editing_ = edit.active;
    if (edit.done && !same(weather_edit_, server)) {
        const auto& c = weather_edit_;
        char line[96];
        if (c.strength != server.strength || (c.strength == 4 && std::abs(c.amount - server.amount) >= 0.01f)) {
            static constexpr const char* strengths[] = {"weather", "drizzle", "rain", "downpour", "", "blizzard"};
            if (c.strength == 4) std::snprintf(line, sizeof line, "precipitation %.2f", static_cast<double>(c.amount));
            else std::snprintf(line, sizeof line, "precipitation %s", strengths[std::clamp(c.strength, 0, 5)]);
            net.send_command(line);
        }
        const bool wind_changed = c.wind_by_hand != server.wind_by_hand ||
                                  (c.wind_by_hand && (std::abs(c.wind_speed - server.wind_speed) >= 0.05f || std::abs(c.wind_from - server.wind_from) >= 0.5f));
        if (wind_changed) {
            if (c.wind_by_hand)
                std::snprintf(line, sizeof line, "wind %.2f %.1f", static_cast<double>(c.wind_speed), static_cast<double>(c.wind_from));
            else
                std::snprintf(line, sizeof line, "wind env");
            net.send_command(line);
        }
        weather_sent_ = c;
        weather_sent_at_ = now;
    }
    ui::wrapped_hint(tr("The weather reaches openRTS players at once; RTS players keep the weather of their login."));
}

void ConsolePanel::signals(NetSession& net, const TrainView& trains) {
    if (!types_read_) {
        // The types of the route's heads, as the server's window lists them.
        types_read_ = true;
        if (const auto* system = trains.signals()) {
            std::set<std::string> found;
            for (const auto& head : system->heads()) {
                if (head.type) found.insert(head.type->name);
            }
            types_.assign(found.begin(), found.end());
        }
    }
    ImGui::TextWrapped("%s", tr("A signal's own actions: right-click it on the map. Here: every signal of a type, and the defaults."));
    const char* type = type_ >= 0 && type_ < static_cast<int>(types_.size()) ? types_[static_cast<std::size_t>(type_)].c_str() : tr("a type...");
    if (ImGui::BeginCombo(tr("Signal type"), type)) {
        for (std::size_t i = 0; i < types_.size(); ++i) {
            if (ImGui::Selectable(types_[i].c_str(), type_ == static_cast<int>(i))) type_ = static_cast<int>(i);
        }
        ImGui::EndCombo();
    }
    ImGui::BeginDisabled(type_ < 0 || type_ >= static_cast<int>(types_.size()));
    const auto picked = type_ >= 0 && type_ < static_cast<int>(types_.size()) ? in_quotes(types_[static_cast<std::size_t>(type_)]) : std::string();
    const auto by_type = [&](const char* label, const char* mode) {
        if (ImGui::Button(label)) net.send_command("signal type " + picked + " " + mode);
    };
    by_type(tr("Manual"), "manual");
    ImGui::SameLine();
    by_type(tr("Open"), "open");
    ImGui::SameLine();
    by_type(tr("Automatic block"), "auto");
    if (ImGui::Button(tr("Show as a train signal"))) net.send_command("signal type " + picked + " normal on");
    ImGui::SameLine();
    if (ImGui::Button(tr("Do not show as a train signal"))) net.send_command("signal type " + picked + " normal off");
    ImGui::EndDisabled();
    ImGui::SeparatorText(tr("Defaults"));
    if (ImGui::Button(tr("Restore the defaults"))) net.send_command("signal defaults");
    if (ImGui::Button(tr("Set as the defaults"))) net.send_command("signal set-defaults");
    if (ImGui::Button(tr("Save the route database"))) net.send_command("signal save");
    ImGui::TextWrapped("%s", tr("Saved on the server, into its own folder (the installation is not touched)."));
}

} // namespace openrts::viewer
#endif

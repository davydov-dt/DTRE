// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "gui.hpp"

#include <iostream>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include <imgui.h>

#include <openrts/core/core.hpp>
#include <openrts/core/installation.hpp>
#include <openrts/formats/zds_route.hpp>

#include "convert.hpp"
#include "signal_set.hpp"
#include "scenery.hpp"
#include "file_dialog.hpp"
#include "layout.hpp"
#include "location.hpp"
#include "menu_style.hpp"
#include "steam.hpp"
#include "ui_fonts.hpp"
#include "ui_text.hpp"
#include "viewer_scene.hpp"
#include "viewer_state.hpp"
#include "window_viewer.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#endif

namespace openrts::zds {
namespace {

namespace fs = std::filesystem;
using viewer::remember;
using viewer::remembered;
using viewer::tr;
using viewer::trf;
using viewer::menu::begin_form;
using viewer::menu::form_row;
using viewer::menu::hint;
using viewer::menu::MenuStyle;
using viewer::menu::panel_flags;
using viewer::menu::warning;

[[nodiscard]] std::string utf8(const fs::path& path) {
    const auto text = path.u8string();
    return {text.begin(), text.end()};
}

[[nodiscard]] fs::path from_utf8(const std::string& text) { return fs::path(std::u8string(text.begin(), text.end())); }

[[nodiscard]] bool is_installation(const fs::path& path) {
    std::error_code error;
    return !path.empty() && fs::is_directory(path / "ROUTES", error);
}

template <std::size_t N>
void set_text(std::array<char, N>& buffer, const std::string& text) {
    const auto n = (std::min)(text.size(), N - 1);
    std::copy_n(text.data(), n, buffer.data());
    buffer[n] = '\0';
}

// What the list shows of a route once it is read.
struct RouteInfo {
    std::string error;
    std::array<std::size_t, 2> elements{};
    std::array<double, 2> length{};
    std::size_t stations{}, stops{}, timetable_stops{};
    std::string first_station, last_station;
    std::size_t single_track{}; // stretches where track 2 is track 1's
    std::size_t side_tracks{}, signals{}, warnings{};
};

[[nodiscard]] RouteInfo read_info(const RouteSource& source) {
    RouteInfo info;
    const auto route = formats::load_zds_route(source.folder, viewer::ui_language() == viewer::UiLanguage::english ? "English" : "Russian");
    if (!route.ok()) {
        info.error = route.error;
        return info;
    }
    const auto layout = lay_out(route);
    for (std::size_t t = 0; t < 2; ++t) {
        info.elements[t] = route.tracks[t].size();
        info.length[t] = layout.length[t];
        info.side_tracks += route.branches[t].size();
        info.signals += route.signals[t].size();
    }
    info.stations = route.stations.size();
    for (const auto& station : route.stations) {
        info.stops += station.stop ? 1 : 0;
        info.timetable_stops += station.timetable ? 1 : 0;
    }
    if (!route.stations.empty()) {
        info.first_station = route.stations.front().name;
        info.last_station = route.stations.back().name;
    }
    bool previous = false;
    for (std::size_t i = 0; i < route.tracks[0].size() && i < route.tracks[1].size(); ++i) {
        const auto& a = route.tracks[0][i];
        const auto& b = route.tracks[1][i];
        const bool same = std::hypot(a.begin.x - b.begin.x, a.begin.y - b.begin.y) < 0.2 && std::hypot(a.end.x - b.end.x, a.end.y - b.end.y) < 0.2;
        if (same && !previous) ++info.single_track;
        previous = same;
    }
    info.warnings = route.warnings.size();
    return info;
}

// The next radio button on this line when it fits, else on the next one.
void radio_line(const char* label, const bool first) {
    if (first) return;
    const auto& style = ImGui::GetStyle();
    const float width = ImGui::GetFrameHeight() + style.ItemInnerSpacing.x + ImGui::CalcTextSize(label).x;
    ImGui::SameLine();
    if (ImGui::GetContentRegionAvail().x < width) ImGui::NewLine();
}

enum class Destination { mod, routes };
constexpr int custom_place = -1;

// Why ZDSimulator was not found, as the window says it.
[[nodiscard]] std::string problem_text(const SteamProblem& problem) {
    std::string looked;
    for (const auto& library : problem.libraries) {
        if (!looked.empty()) looked += "; ";
        looked += utf8(library);
    }
    switch (problem.kind) {
    case SteamProblem::Kind::no_steam:
        return tr("Steam is not installed on this computer.");
    case SteamProblem::Kind::not_installed:
        return trf("Steam has no ZDSimulator in its libraries on this computer (looked in: %s). A copy not from Steam (from the "
                   "ZDSimulator site, say) the converter does not read: it needs the Steam one. If the game is installed in Steam, "
                   "check that its library is shown in Steam's settings (Storage).",
                   looked.c_str());
    case SteamProblem::Kind::not_fully_installed:
        return trf("ZDSimulator is not fully installed in Steam (StateFlags %s): let Steam finish downloading or updating it.",
                   problem.detail.c_str());
    case SteamProblem::Kind::folder_missing:
        return trf("Steam lists ZDSimulator in %s, but the game's folder is not there: verify its files in Steam.", problem.detail.c_str());
    }
    return {};
}

struct State {
    // ZDSimulator from Steam and its routes.
    std::optional<SteamInstall> install;
    std::string install_problem;     // in English, for the log
    std::string install_problem_shown; // in the player's language, for the window
    std::vector<RouteSource> routes;
    int route = -1;
    RouteInfo info;
    // RTS.
    fs::path root;
    std::array<char, 1024> root_text{};
    std::vector<EnvironmentSource> environments;
    int environment = -1; // -1: no sky taken
    // The place.
    int place = 0; // an index of places(), or custom_place
    double latitude = 50.4501, longitude = 30.5234;
    // Where to.
    Destination destination = Destination::mod;
    bool winter = true; // ZDS's winter images too (ConvertRequest::winter_textures)
    std::array<char, 128> route_id{};
    std::array<char, 256> name{};
    // The conversion.
    std::future<ConvertResult> job;
    std::optional<ConvertResult> result;
    std::string result_note; // what to do next, or the mod's problem
    // The game's content in the destination's ROUTES (ZDS_General): read
    // again when that folder changes or a conversion ends.
    std::optional<GeneralContent> general;
    fs::path general_for;
    [[nodiscard]] const GeneralContent& general_content() {
        if (!general || general_for != routes_folder()) {
            general_for = routes_folder();
            general = load_general_content(general_for);
        }
        return *general;
    }
    // How far the conversion is, from its thread.
    struct Shared {
        std::mutex mutex;
        std::string stage;
        double fraction = 0.0;
    };
    std::shared_ptr<Shared> progress = std::make_shared<Shared>();

    void load() {
        std::string why;
        std::cout << "zds: looking for ZDSimulator" << std::endl;
        // A failure here (a Steam library that cannot be read, a name the
        // file system refuses) leaves the window without ZDS, with the why,
        // not a crash (testers 2026-12-02: 0xE06D7363 before the first line).
        try {
            SteamProblem problem;
            install = find_zds(why, &problem);
            if (!install) {
                install_problem = why;
                install_problem_shown = problem_text(problem);
            } else {
                std::cout << "zds: ZDSimulator in " << utf8(install->game) << ", reading its routes" << std::endl;
                routes = zds_routes(*install);
            }
        } catch (const std::exception& e) {
            install_problem = std::string("could not read it: ") + e.what();
            install_problem_shown = trf("Steam's files could not be read: %s", e.what());
            install.reset();
            routes.clear();
        }
        std::cout << "zds: ZDSimulator " << (install ? utf8(install->game) : "not found: " + install_problem) << ", " << routes.size() << " routes"
                  << std::endl;
        // The RTS folder: the converter's own choice, the menu's, the registry's.
        fs::path folder;
        for (const char* key : {"zds_root", "root"}) {
            if (const auto value = remembered(key); value && is_installation(from_utf8(*value))) {
                folder = from_utf8(*value);
                break;
            }
        }
        if (folder.empty()) {
            if (const auto registered = core::registered_installation()) folder = *registered;
        }
        std::cout << "zds: RTS folder " << utf8(folder) << std::endl;
        set_root(folder);
        std::cout << "zds: " << environments.size() << " RTS routes for the sky" << std::endl;
        if (const auto value = remembered("zds_place")) {
            place = custom_place;
            const auto list = places();
            for (std::size_t i = 0; i < list.size(); ++i)
                if (*value == list[i].key) place = static_cast<int>(i);
        }
        if (const auto value = remembered("zds_latitude")) latitude = std::atof(value->c_str());
        if (const auto value = remembered("zds_longitude")) longitude = std::atof(value->c_str());
        destination = remembered("zds_destination").value_or("mod") == "routes" ? Destination::routes : Destination::mod;
        winter = remembered("zds_winter").value_or("1") != "0";
        if (const auto value = remembered("zds_route")) {
            std::cout << "zds: the last route " << *value << std::endl;
            for (std::size_t i = 0; i < routes.size(); ++i)
                if (routes[i].name == *value) choose_route(static_cast<int>(i));
        }
        if (route < 0 && !routes.empty()) choose_route(0);
        std::cout << "zds: started" << std::endl;
    }

    void set_root(const fs::path& folder) {
        root = folder;
        set_text(root_text, utf8(root));
        environments = is_installation(root) ? environment_routes(root) : std::vector<EnvironmentSource>{};
        environment = environments.empty() ? -1 : 0;
        // The remembered one, else Kuban_RTS (RTS's own route), else the first.
        const auto wanted = remembered("zds_environment").value_or("Kuban_RTS");
        if (wanted == "-") environment = -1;
        for (std::size_t i = 0; i < environments.size(); ++i)
            if (environments[i].name == wanted) environment = static_cast<int>(i);
    }

    void choose_route(const int index) {
        route = index;
        result.reset();
        info = read_info(routes[static_cast<std::size_t>(index)]);
        const auto& source = routes[static_cast<std::size_t>(index)];
        set_text(route_id, default_route_id(source.name));
        set_text(name, source.name + " (ZDS)");
    }

    [[nodiscard]] fs::path routes_folder() const {
        return destination == Destination::mod ? mod_routes_folder(root) : root / "ROUTES";
    }

    [[nodiscard]] std::optional<Tile> origin() const {
        if (place >= 0) {
            const auto& p = places()[static_cast<std::size_t>(place)];
            return msts_tile(p.latitude, p.longitude);
        }
        return msts_tile(latitude, longitude);
    }

    [[nodiscard]] std::string place_text() const {
        if (place >= 0) return places()[static_cast<std::size_t>(place)].key;
        char text[64];
        std::snprintf(text, sizeof text, "%.4f, %.4f", latitude, longitude);
        return text;
    }

    [[nodiscard]] bool busy() const { return job.valid(); }

    // Why the conversion cannot start (empty: it can).
    [[nodiscard]] std::string blocker() const {
        if (!install) return tr("ZDSimulator from Steam is needed.");
        if (route < 0) return tr("Choose a ZDSimulator route.");
        if (!info.error.empty()) return tr("The route could not be read.");
        if (!is_installation(root)) return tr("Give the RTS folder (the one with ROUTES and TRAINS).");
        if (!origin()) return tr("The place is off the MSTS map.");
        if (std::string(route_id.data()).empty()) return tr("Give the route's folder name.");
        if (existing_route(routes_folder() / from_utf8(route_id.data())) == Existing::other)
            return tr("A route of another author has this folder name: give another one.");
        return {};
    }

    void start() {
        ConvertRequest request;
        request.source = routes[static_cast<std::size_t>(route)];
        request.language = viewer::ui_language() == viewer::UiLanguage::english ? "English" : "Russian";
        request.steam_build = install->build_id;
        request.game_folder = install->game;
        request.routes_folder = routes_folder();
        request.route_id = route_id.data();
        request.name = name.data();
        if (environment >= 0) request.environment_from = environments[static_cast<std::size_t>(environment)].folder;
        // The signals of the installation's Kuban_RTS (signal_set.hpp).
        request.signals_from = default_signal_route(root);
        request.origin = *origin();
        request.place = place_text();
        // RTS's own ROUTES: what RTS reads (DXT1, plain RGBA, UTF-16 shapes).
        request.textures = destination == Destination::routes ? TextureTarget::rts : TextureTarget::openrts;
        request.winter_textures = winter;
        {
            const std::lock_guard lock(progress->mutex);
            progress->stage.clear();
            progress->fraction = 0.0;
        }
        request.progress = [shared = progress](const std::string& stage, const double fraction) {
            const std::lock_guard lock(shared->mutex);
            if (shared->stage != stage) std::cout << "zds: " << stage << std::endl;
            shared->stage = stage;
            shared->fraction = fraction;
        };
        result.reset();
        result_note.clear();
        remember("zds_root", utf8(root));
        remember("zds_route", request.source.name);
        remember("zds_environment", environment >= 0 ? environments[static_cast<std::size_t>(environment)].name : std::string("-"));
        remember("zds_place", place >= 0 ? std::string(places()[static_cast<std::size_t>(place)].key) : std::string("custom"));
        remember("zds_latitude", std::to_string(latitude));
        remember("zds_longitude", std::to_string(longitude));
        remember("zds_destination", destination == Destination::mod ? "mod" : "routes");
        remember("zds_winter", winter ? "1" : "0");
        std::cout << "zds: converting " << request.source.name << " to " << utf8(routes_folder()) << ", textures for "
                  << (destination == Destination::routes ? "RTS" : "openRTS") << ", " << request.place << std::endl;
        job = std::async(std::launch::async, [request] { return convert(request); });
    }

    // The game's content alone, into ZDS_General of the mod's ROUTES.
    void start_general() {
        GeneralRequest request{.game_folder = install->game, .routes_folder = routes_folder(), .steam_build = install->build_id, .winter = winter};
        {
            const std::lock_guard lock(progress->mutex);
            progress->stage.clear();
            progress->fraction = 0.0;
        }
        request.progress = [shared = progress](const std::string& stage, const double fraction) {
            const std::lock_guard lock(shared->mutex);
            if (shared->stage != "game content: " + stage) std::cout << "zds: " << "game content: " + stage << std::endl;
            shared->stage = "game content: " + stage;
            shared->fraction = fraction;
        };
        result.reset();
        result_note.clear();
        remember("zds_root", utf8(root));
        remember("zds_winter", winter ? "1" : "0");
        job = std::async(std::launch::async, [request] {
            const auto made = convert_general_content(request);
            ConvertResult out;
            out.folder = request.routes_folder / general_route_id;
            out.library_only = true;
            out.library_converted = made.ok();
            out.library_shapes = made.shapes;
            out.library_textures = made.textures + made.night_textures + made.winter_textures;
            out.lamps = made.lamps;
            out.source_bytes = made.source_bytes;
            out.ace_bytes = made.ace_bytes;
            out.error = made.error;
            return out;
        });
    }

    void poll() {
        if (!job.valid() || job.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        result = job.get();
        std::cout << "zds: done, " << (result->ok() ? "ok" : "failed: " + result->error) << ", " << utf8(result->folder) << std::endl;
        for (const auto& line : result->lines) std::cout << "  " << line << std::endl;
        general.reset();
        if (!result->ok()) return;
        if (result->library_only) {
            result_note = tr("The routes converted from now on mount it instead of taking their own copies.");
            return;
        }
        if (destination == Destination::mod) {
            std::string error;
            if (!register_mod(root, error)) {
                result_note = trf("The route is made, but openrts.ini could not be changed (%s): add zds_routes to its [Mods] by hand.", error.c_str());
            } else {
                result_note = trf("In the openRTS menu: Single player, the route \"%s\".", name.data());
            }
        } else {
            result_note = trf("In RTS's ROUTES: the route \"%s\" (openRTS and RTS both list it).", name.data());
        }
    }

    void draw_routes(float height);
    void draw_settings(float height);
    void draw_bottom();
};

void State::draw_routes(const float height) {
    ImGui::BeginChild("##routes", {ImGui::GetContentRegionAvail().x * 0.42f, height}, panel_flags);
    if (auto* large = viewer::large_font()) ImGui::PushFont(large);
    ImGui::TextUnformatted(tr("ZDSimulator route"));
    if (viewer::large_font()) ImGui::PopFont();
    if (!install) {
        warning(tr("ZDSimulator from Steam is not found. The converter reads only routes Steam installed for this account."));
        hint(install_problem_shown.c_str());
        ImGui::EndChild();
        return;
    }
    hint(trf("ZDSimulator: %s (Steam build %s, DLC installed: %zu)", utf8(install->game).c_str(), install->build_id.c_str(),
             install->dlc.size())
             .c_str());
    const float info_height = ImGui::GetTextLineHeightWithSpacing() * 7.5f;
    if (ImGui::BeginListBox("##route_list", {-FLT_MIN, (std::max)(80.0f, ImGui::GetContentRegionAvail().y - info_height)})) {
        for (std::size_t i = 0; i < routes.size(); ++i) {
            std::string label = routes[i].name;
            if (!routes[i].workshop_item.empty()) label += "   " + trf("(Workshop item %s)", routes[i].workshop_item.c_str());
            if (ImGui::Selectable((label + "##" + std::to_string(i)).c_str(), route == static_cast<int>(i)) && !busy())
                choose_route(static_cast<int>(i));
        }
        if (routes.empty()) hint(tr("No routes in ZDSimulator's folder or its Workshop items."));
        ImGui::EndListBox();
    }
    if (route >= 0) {
        if (!info.error.empty()) {
            warning(trf("The route could not be read: %s", info.error.c_str()).c_str());
        } else {
            ImGui::TextWrapped("%s", trf("Track 1: %.1f km, %zu elements; track 2: %.1f km, %zu elements", info.length[0] / 1000.0,
                                         info.elements[0], info.length[1] / 1000.0, info.elements[1])
                                         .c_str());
            if (info.stations > 0)
                ImGui::TextWrapped("%s", trf("Stations: %zu, from %s to %s", info.stations, info.first_station.c_str(), info.last_station.c_str()).c_str());
            if (info.stops > 0)
                ImGui::TextWrapped("%s", trf("Stopping points among them: %zu (found in the scenarios' timetables: %zu)", info.stops, info.timetable_stops).c_str());
            ImGui::TextWrapped("%s", trf("Single-track stretches (track 2 runs on track 1, joined by turnouts): %zu", info.single_track).c_str());
            hint(trf("Converted now: the main tracks (drivable), all of route1.map's scenery, their %zu signals, the speed limits, the platforms "
                     "and the electrification. Later stages: %zu side tracks.",
                     info.signals, info.side_tracks)
                     .c_str());
        }
    }
    ImGui::EndChild();
}

void State::draw_settings(const float height) {
    ImGui::BeginChild("##settings", {0.0f, height}, panel_flags);
    const float spacing = ImGui::GetStyle().ItemSpacing.x;
    if (begin_form("##form", 230.0f)) {
        // The RTS folder.
        form_row(tr("RTS folder"));
        const char* browse = tr("Browse...");
        const char* registry = tr("From the registry");
        const float pad = ImGui::GetStyle().FramePadding.x * 2.0f + 24.0f;
        const float browse_width = ImGui::CalcTextSize(browse).x + pad;
        const float registry_width = ImGui::CalcTextSize(registry).x + pad;
        ImGui::SetNextItemWidth(-(browse_width + registry_width + spacing * 2.0f));
        if (ImGui::InputText("##root", root_text.data(), root_text.size(), ImGuiInputTextFlags_EnterReturnsTrue)) set_root(from_utf8(root_text.data()));
        ImGui::SameLine();
        if (ImGui::Button(browse, {browse_width, 0.0f})) {
            fs::path from = from_utf8(root_text.data());
            std::error_code error;
            if (!from.empty() && !fs::is_directory(from, error)) from = from.parent_path();
            if (const auto folder = viewer::open_folder_dialog(from, from_utf8(tr("Choose the RTS folder (the one with ROUTES and TRAINS)")).wstring()))
                set_root(*folder);
        }
        ImGui::SameLine();
        if (ImGui::Button(registry, {registry_width, 0.0f})) {
            if (const auto folder = core::registered_installation()) set_root(*folder);
        }
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TableNextColumn();
        if (is_installation(root)) {
            hint(tr("Taken from the openRTS menu's settings (or the registry); the converter only reads it, except where the route goes."));
        } else {
            warning(tr("There is no ROUTES folder here: give the RTS folder."));
        }

        // The sky.
        form_row(tr("Sky and weather"));
        const std::string none = tr("none (a grey sky)");
        const std::string current = environment >= 0 ? environments[static_cast<std::size_t>(environment)].name : none;
        if (ImGui::BeginCombo("##environment", current.c_str())) {
            if (ImGui::Selectable(none.c_str(), environment < 0)) environment = -1;
            for (std::size_t i = 0; i < environments.size(); ++i)
                if (ImGui::Selectable(environments[i].name.c_str(), environment == static_cast<int>(i))) environment = static_cast<int>(i);
            ImGui::EndCombo();
        }
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TableNextColumn();
        hint(tr("The route takes this RTS route's ENVFILES (sky, clouds, rain, snow by season): ZDS has none that RTS reads."));

        // Winter.
        form_row(tr("Winter"));
        ImGui::Checkbox(tr("Winter textures (houses, bridges, platforms under snow in winter)"), &winter);
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TableNextColumn();
        hint(winter ? tr("ZDS's winter images (<name>_snow) go to TEXTURES/SNOW: shown in winter, and in spring or autumn while it snows. The route grows by them.")
                    : tr("Without winter images: the objects look as in summer all year (the route smaller)."));

        // The place.
        form_row(tr("Place on the map"));
        const auto list = places();
        for (std::size_t i = 0; i < list.size(); ++i) {
            radio_line(tr(list[i].name), i == 0);
            if (ImGui::RadioButton(tr(list[i].name), place == static_cast<int>(i))) place = static_cast<int>(i);
        }
        radio_line(tr("Own coordinates"), false);
        if (ImGui::RadioButton(tr("Own coordinates"), place == custom_place)) place = custom_place;
        if (place == custom_place) {
            form_row(tr("Latitude, longitude"));
            const float half = (ImGui::GetContentRegionAvail().x - spacing) * 0.5f;
            ImGui::SetNextItemWidth(half);
            ImGui::InputDouble("##latitude", &latitude, 0.0, 0.0, "%.4f");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(half);
            ImGui::InputDouble("##longitude", &longitude, 0.0, 0.0, "%.4f");
            latitude = std::clamp(latitude, -89.0, 89.0);
            longitude = std::clamp(longitude, -180.0, 180.0);
        }
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TableNextColumn();
        if (const auto tile = origin()) {
            const auto at = msts_place(*tile);
            hint(trf("MSTS tile %d, %d (%.2f N, %.2f E). openRTS puts the sun by it; in a network game everyone converts for the same place.",
                     tile->x, tile->z, at ? at->latitude : 0.0, at ? at->longitude : 0.0)
                     .c_str());
        } else {
            warning(tr("The place is off the MSTS map."));
        }

        // Where to.
        form_row(tr("Put the route into"));
        if (ImGui::RadioButton(tr("openRTS's mod (MODS_OPENRTS)"), destination == Destination::mod)) destination = Destination::mod;
        radio_line(tr("RTS's ROUTES"), false);
        if (ImGui::RadioButton(tr("RTS's ROUTES"), destination == Destination::routes)) destination = Destination::routes;
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TableNextColumn();
        hint(destination == Destination::mod
                 ? tr("A mod of openRTS's own (zds_routes, added to openrts.ini): openRTS lists the route, RTS's own folders stay as they are.")
                 : tr("RTS's own ROUTES folder: RTS lists the route too; its textures then DXT1 or plain and its shapes unpacked (larger)."));
        // The game's library, once for every route (ZDS_General).
        form_row(tr("Game content"));
        if (destination == Destination::routes) {
            hint(tr("RTS cannot mount shared content: a route for RTS's ROUTES takes what it uses of the game's library into its own folder."));
        } else if (install && is_installation(root)) {
            const auto& content = general_content();
            if (!content.ok())
                hint(tr("Not converted yet: it is converted first with the next route (a few minutes), then every route uses it."));
            else if (content.steam_build != install->build_id)
                hint(trf("Of another ZDS build (%s): converted again before the next route.", content.steam_build.c_str()).c_str());
            else if (content.winter != winter)
                hint(content.winter ? tr("Converted with the winter textures: converted again without them before the next route.")
                                    : tr("Converted without the winter textures: converted again with them before the next route."));
            else
                hint(trf("Converted: %zu models, ZDS build %s. Routes for openRTS mount it (ROUTES/ZDS_General) instead of each taking its own copy.",
                         content.shape_names.size(), content.steam_build.c_str())
                         .c_str());
            ImGui::BeginDisabled(busy());
            if (ImGui::Button(content.ok() ? tr("Convert the game's content again##general") : tr("Convert the game's content##general"))) start_general();
            ImGui::EndDisabled();
        }
        form_row(tr("Route folder"));
        ImGui::InputText("##route_id", route_id.data(), route_id.size());
        form_row(tr("Name in the menu"));
        ImGui::InputText("##name", name.data(), name.size());
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TableNextColumn();
        const auto target = routes_folder() / from_utf8(route_id.data());
        hint(utf8(target).c_str());
        if (route_id[0] != '\0' && existing_route(target) == Existing::converted) hint(tr("A route made before is there: it is made again; the files the converter did not make stay."));
        ImGui::EndTable();
    }
    ImGui::Spacing();
    hint(tr("Only routes of ZDSimulator Steam installed for this account. A converted route is for this computer: it is not to be shared, each player converts his own."));
    ImGui::EndChild();
}

void State::draw_bottom() {
    constexpr float button_width = 260.0f, button_height = 46.0f;
    const auto problem = blocker();
    ImGui::BeginDisabled(busy() || !problem.empty());
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4{0.16f, 0.52f, 0.30f, 1.0f});
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4{0.20f, 0.62f, 0.36f, 1.0f});
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4{0.14f, 0.45f, 0.26f, 1.0f});
    if (ImGui::Button(busy() ? tr("Converting...") : tr("Convert"), {button_width, button_height})) start();
    ImGui::PopStyleColor(3);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginGroup();
    if (!problem.empty() && !busy()) {
        warning(problem.c_str());
    } else if (busy()) {
        std::string stage;
        double fraction = 0.0;
        {
            const std::lock_guard lock(progress->mutex);
            stage = progress->stage;
            fraction = progress->fraction;
        }
        // "game content: textures: x.bmp": the game's content's own stages.
        std::string before;
        if (stage.starts_with("game content: ")) {
            before = std::string(tr("game content")) + ": ";
            stage = stage.substr(14);
        }
        // "textures: x.bmp": its first part in the interface's language.
        if (const auto colon = stage.find(": "); colon != std::string::npos) {
            stage = std::string(tr(stage.substr(0, colon).c_str())) + stage.substr(colon);
        } else if (!stage.empty()) {
            stage = tr(stage.c_str());
        }
        stage = before + stage;
        ImGui::ProgressBar(static_cast<float>(fraction), {-FLT_MIN, 0.0f});
        hint(stage.empty() ? tr("Reading the route, fitting its tracks, writing the files...") : stage.c_str());
    } else if (result && !result->ok()) {
        warning(trf("Not converted: %s", result->error.c_str()).c_str());
    } else if (result && result->library_only) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4{0.55f, 0.85f, 0.55f, 1.0f});
        ImGui::TextWrapped("%s", trf("Done: %s", utf8(result->folder).c_str()).c_str());
        ImGui::PopStyleColor();
        ImGui::TextWrapped("%s", result_note.c_str());
        hint(trf("The game's content is converted: %zu models, %zu textures, %zu lamps: %.0f MB of images kept in %.0f MB.", result->library_shapes,
                 result->library_textures, result->lamps, static_cast<double>(result->source_bytes) / 1048576.0,
                 static_cast<double>(result->ace_bytes) / 1048576.0)
                 .c_str());
    } else if (result) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4{0.55f, 0.85f, 0.55f, 1.0f});
        ImGui::TextWrapped("%s", trf("Done: %s", utf8(result->folder).c_str()).c_str());
        ImGui::PopStyleColor();
        ImGui::TextWrapped("%s", result_note.c_str());
        hint(trf("Track 1: %.1f km, track 2: %.1f km; %zu track nodes, %zu junctions at single-track stretches.", result->length[0] / 1000.0,
                 result->length[1] / 1000.0, result->nodes, result->junctions)
                 .c_str());
        if (result->statics > 0)
            hint(trf("Objects: %zu, shapes: %zu, textures: %zu (BC1 %zu, BC7 %zu): %.0f MB of images kept in %.0f MB.", result->statics, result->shapes,
                     result->textures, result->bc1_textures, result->bc7_textures, static_cast<double>(result->source_bytes) / 1048576.0,
                     static_cast<double>(result->ace_bytes) / 1048576.0)
                     .c_str());
        if (result->lamps > 0) hint(trf("Lamps lighting at night: %zu.", result->lamps).c_str());
        if (result->library_converted)
            hint(trf("The game's content was converted first: %zu models, %zu textures.", result->library_shapes, result->library_textures).c_str());
        if (result->shared_objects > 0)
            hint(trf("Objects from the game's content: %zu (ROUTES/ZDS_General, mounted by the route).", result->shared_objects).c_str());
        if (result->left_out > 0) hint(trf("Objects of types neither the route nor ZDS's library names, left out: %zu.", result->left_out).c_str());
        if (result->platforms > 0) hint(trf("Platforms: %zu (stopping points among the stations: %zu).", result->platforms, result->stops).c_str());
        if (result->own_electrification) {
            hint(tr("The route's own electrification (made in RTS's editor) was kept: none made from ZDS."));
            if (result->own_electrification_moved)
                hint(tr("The route's track is not the one its own electrification was made on (the converter lays it otherwise now, or the route "
                        "has another place): check the electrification in RTS's route extensions editor."));
        } else if (result->substations > 0) {
            const char* current = result->ac && result->dc ? tr("25 kV AC and 3 kV DC") : result->ac ? tr("25 kV AC") : tr("3 kV DC");
            hint(trf("Electrification from ZDS's current (%s): %zu substations, an electrosection each.", current, result->substations).c_str());
        }
        if (result->replaced) hint(trf("The route made before was made again: %zu of its old files it no longer makes removed.", result->removed_files).c_str());
        if (!result->kept_files.empty()) {
            std::string names;
            for (std::size_t i = 0; i < result->kept_files.size() && i < 4; ++i) names += (i ? ", " : "") + result->kept_files[i];
            if (result->kept_files.size() > 4) names += ", ...";
            hint(trf("Files the converter did not make, kept: %zu (%s).", result->kept_files.size(), names.c_str()).c_str());
        }
        if (result->skipped_lines > 0) hint(trf("Lines of the ZDS files skipped: %zu.", result->skipped_lines).c_str());
#ifdef _WIN32
        if (ImGui::Button(tr("Open the folder"))) {
            ShellExecuteW(nullptr, L"open", result->folder.wstring().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
#endif
    } else {
        hint(tr("The main tracks with their signals and the scenery are converted: the route can be driven. Side tracks come in the next stages."));
    }
    ImGui::EndGroup();
}

class ConverterWindow final : public viewer::ViewerScene {
public:
    ConverterWindow() : state_(std::make_unique<State>()) { state_->load(); }

    [[nodiscard]] std::string_view title() const override { return "openRTS ZDS"; }
    [[nodiscard]] std::string attach(const viewer::SceneGpu&, viewer::ViewerCamera&) override { return {}; }
    void detach() override {}
    void update(renderer::ModelRenderer&, viewer::ViewerCamera&, const viewer::SceneClock&, const viewer::SceneInput&) override { state_->poll(); }
    [[nodiscard]] viewer::SceneEnvironment environment() const override {
        viewer::SceneEnvironment environment;
        environment.clear_colour = {0.10f, 0.11f, 0.13f, 1.0f};
        return environment;
    }
    void submit(renderer::ModelRenderer&, const viewer::FrameView&) override {}

    void draw_overlay(const viewer::ViewerCamera&) const override {
        auto& s = *state_;
        const auto& io = ImGui::GetIO();
        const MenuStyle style;
        ImGui::SetNextWindowPos({0.0f, 0.0f});
        ImGui::SetNextWindowSize(io.DisplaySize);
        constexpr auto flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                               ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollbar;
        ImGui::Begin("##zds_converter", nullptr, flags);
        if (auto* title = viewer::title_font()) ImGui::PushFont(title);
        ImGui::TextUnformatted(tr("ZDSimulator route converter"));
        if (viewer::title_font()) ImGui::PopFont();
        ImGui::Spacing();
        const auto& style_now = ImGui::GetStyle();
        const float bottom = 46.0f + style_now.ItemSpacing.y * 3.0f + ImGui::GetTextLineHeightWithSpacing() * 2.0f;
        const float middle = (std::max)(320.0f, ImGui::GetContentRegionAvail().y - bottom);
        s.draw_routes(middle);
        ImGui::SameLine();
        s.draw_settings(middle);
        ImGui::Separator();
        ImGui::Spacing();
        s.draw_bottom();
        ImGui::End();
    }

private:
    std::unique_ptr<State> state_;
};

} // namespace

int run_window(const char* capture) {
    // The menu's language, before the route's station names are read.
    viewer::set_ui_language(remembered("language").value_or("ru") == "en" ? viewer::UiLanguage::english : viewer::UiLanguage::russian);
    ConverterWindow window;
    viewer::WindowOptions options;
    options.menu = true;
    options.placement_key = "window_zds_converter";
    options.title = std::string(tr("ZDSimulator route converter")) + " - openRTS " + core::version_text();
    options.sound = false;
    options.msaa = 1;
    options.discord = false;
    if (capture) {
        options.capture_path = capture;
        options.capture_at = 1.0f;
        options.capture_ui = true; // the window is all interface
    }
    return viewer::run_window_viewer(window, options);
}

} // namespace openrts::zds

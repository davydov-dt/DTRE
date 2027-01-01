// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "viewer_scene.hpp"

#ifdef OPENRTS_HAS_IMGUI
#include <openrts/editor/host.hpp>
#endif
#include <openrts/assets/terrain_tile.hpp>

#include <openrts/core/load_budget.hpp>
#include <openrts/assets/height_field.hpp>
#include <openrts/assets/route_content.hpp>
#include <openrts/assets/model_loader.hpp>
#include <openrts/assets/texture.hpp>
#include <openrts/core/core.hpp>
#include <openrts/core/profile.hpp>
#include "rts_config.hpp"

#include "ui_text.hpp"
#include "key_layout.hpp"
#include "hud_style.hpp"

#ifdef OPENRTS_HAS_WGPU
#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <limits>
#include <future>
#include <thread>
#include <iostream>
#include <cstdio>
#include <fstream>
#include <iomanip>
#include <map>
#include <set>
#include <sstream>
#include <optional>
#include <tuple>

#include <glm/common.hpp>
#include <glm/vec4.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <openrts/formats/environment.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/formats/terrain.hpp>
#include <openrts/audio/world_sounds.hpp>
#include <deque>
#include <unordered_map>
#include <unordered_set>
#include <openrts/renderer/benchmark_overrides.hpp>
#include <openrts/renderer/photometric.hpp>
#include <openrts/renderer/weather_particles.hpp>
#include <openrts/renderer/bc7.hpp>
#include <openrts/renderer/depth.hpp>
#include <openrts/renderer/gpu_pass_timer.hpp>
#include <openrts/renderer/forest_clearance.hpp>
#include <openrts/renderer/grass_blockers.hpp>
#include <openrts/renderer/occlusion_probe.hpp>
#include <openrts/renderer/frustum.hpp>
#include <openrts/renderer/rts_material.hpp>
#include <openrts/assets/content_resolver.hpp>
#include <openrts/formats/shape_description.hpp>
#include <openrts/renderer/model_assets.hpp>
#include <openrts/renderer/model_library.hpp>
#include <openrts/renderer/route_space.hpp>
#include <openrts/renderer/route_streamer.hpp>
#include <openrts/renderer/native_sky.hpp>
#include <openrts/renderer/lightning.hpp>
#include <openrts/renderer/sky_renderer.hpp>
#include <openrts/renderer/terrain_renderer.hpp>
#include <openrts/formats/ace_file.hpp>
#include <openrts/renderer/glow_sprites.hpp>
#include <openrts/renderer/task_pool.hpp>
#include <openrts/renderer/screen_quads.hpp>
#include <openrts/renderer/wide_lines.hpp>
#include <openrts/net/world.hpp>
#include <openrts/simulation/signal_reading.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/simulation/alsn.hpp>

#include "track_view.hpp"
#include "exit_codes.hpp"
#include "players_panel.hpp"
#include "cargo_view.hpp"
#include "object_bounds.hpp"
#include "crossing_view.hpp"
#include "retarder_sounds.hpp"
#include "coupler_sounds.hpp"
#include "speed_post_view.hpp"
#include "particle_effects.hpp"
#include "graphics_settings.hpp"
#include "road_traffic.hpp"
#include "person_models.hpp"
#include "platform_people.hpp"
#include "player_figures.hpp"
#include "mod_objects_view.hpp"
#include "stores_view.hpp"
#include "works_view.hpp"
#include "signal_view.hpp"
#include "missing_models.hpp"
#include "viewer_state.hpp"
#include "track_control.hpp"
#include "inspector.hpp"
#include "desks.hpp"
#include "signal_report.hpp"
#include "tape_handin.hpp"
#include "tape_view.hpp"
#include "net_session.hpp"
#include "chat_window.hpp"
#include "console_bell.hpp"
#include "radio_call.hpp"
#include "console_panel.hpp"
#include "arm_console.hpp"
#include "activity_view.hpp"
#include "train_view.hpp"
#include "game_mods_world.hpp"
#include "train_displays.hpp"
#include "thunder_view.hpp"
#include "weather_cycle.hpp"
#include "scene_lists.hpp"
#include "still_objects.hpp"
#include "update_parts.hpp"

#include <openrts/ui/weather_controls.hpp>

#ifdef OPENRTS_HAS_IMGUI
#include <imgui.h>
#include <openrts/ui/fonts.hpp>
#include <openrts/ui/game_view.hpp>
#include <openrts/ui/layout.hpp>
#endif

namespace openrts::viewer {
namespace {

// The dispatcher's radio zone as the console keeps it for a route
// (viewer_state.ini's "console_radio_zone"; the station radio's in
// "console_station_zone"): the route's folder, a tab, then
// its circles and rectangles (net::radio_zone_text, 2026-12-21: an older
// game reads the circles of it and skips the rectangles).
std::string radio_zone_text(const std::string& route, const net::RadioZone& zone) {
    return route + '\t' + net::radio_zone_text(zone);
}

std::optional<net::RadioZone> radio_zone_of(const std::string& route, const std::string& text) {
    const auto tab = text.find('\t');
    if (tab == std::string::npos || text.substr(0, tab) != route) return std::nullopt;
    return net::radio_zone_from_text(std::string_view(text).substr(tab + 1));
}

using renderer::ModelRenderer;
using renderer::RenderModel;

// `line`: what was set (its count said in it), then the ones that did not fit.
void report_snapshot(std::string line, const net::WorldApplied& applied) {
    if (!applied.problems.empty()) line += trf(", %zu do not fit (%s)", applied.problems.size(), applied.problems.front().c_str());
    std::cout << line << std::endl;
}

// An RTS startup snapshot (--mp-snapshot, docs/net.md): the junctions as it
// has them and its trains, put on the track at the next update. The
// client's own train (assigned "mine") is driven; the rest stand. The
// heads' aspects follow once the signals have loaded (the scene's update).
void apply_snapshot(const net::Snapshot& snapshot, simulation::TrackNetwork& network, TrainView& trains) {
    const auto junctions = net::apply_junctions(network, snapshot);
    report_snapshot(trf("snapshot: %zu junctions set", junctions.applied), junctions);
    std::vector<TrainView::PlacedTrain> placed;
    bool driven = false;
    for (const auto& train : snapshot.trains) {
        TrainView::PlacedTrain p;
        p.name = net::train_name(train);
        std::string why;
        p.front = net::train_front(network, train, &why);
        if (!p.front) {
            std::cout << trf("snapshot: train %u: %s", train.id, why.c_str()) << '\n';
            continue;
        }
        if (train.mine() && !driven) {
            p.role = TrainView::Role::driven;
            driven = true;
        }
        for (const auto& car : train.cars) {
            const auto file = net::car_file(car);
            formats::ConsistEntry entry;
            entry.engine = file.engine;
            entry.uid = car.uid;
            entry.name = file.name;
            entry.folder = file.folder;
            entry.flipped = car.flipped();
            entry.cold = (car.flags & 2u) != 0;
            if (car.handbrake) entry.handbrake = *car.handbrake * 100.0f;
            p.cars.push_back(std::move(entry));
        }
        placed.push_back(std::move(p));
    }
    std::cout << trf("snapshot: %zu of %zu trains to put on the track", placed.size(), snapshot.trains.size()) << std::endl;
    if (!placed.empty()) trains.request_trains(std::move(placed), "snapshot");
}

[[nodiscard]] core::VirtualPath child(const core::VirtualPath& directory, const std::string_view name) {
    return directory.resolve(name).value_or(directory);
}

// A route with no environment of its own (one made from nothing in the map
// editor: no ENVFILES, no Environment block): openRTS's, so that the world
// is lit and openRTS's sky is drawn. A sun up from 05:00 to 21:00 and a
// moon for the night; no dome's layers and no textures (RTS's sky then
// shows the sun's colour only), no rain or snow of its own.
[[nodiscard]] const formats::EnvironmentDefinition& builtin_environment() {
    static const formats::EnvironmentDefinition made = [] {
        formats::EnvironmentDefinition e;
        e.fog_distance = 4000.0f;
        e.fog_day_colour = 0xFFB4C4D4u;
        e.fog_night_colour = 0xFF05070Au;
        formats::SkySatellite sun;
        sun.low_scale = 150;
        sun.high_scale = 100;
        sun.rise_position = 90;
        sun.rise_time = 5 * 3600;
        sun.set_time = 21 * 3600;
        sun.direct_colours[0] = 0xFFB0A27Cu, sun.direct_colours[1] = 0xFFFFFFFFu, sun.direct_colours[2] = 0xFFB0A688u;
        sun.ambient_colours[0] = 0xFF666460u, sun.ambient_colours[1] = 0xFF808080u, sun.ambient_colours[2] = 0xFF666460u;
        sun.light = true;
        formats::SkySatellite moon;
        moon.low_scale = 80;
        moon.high_scale = 70;
        moon.rise_position = 90;
        moon.rise_time = 21 * 3600 - 86400; // before the midnight, as the parser keeps it
        moon.set_time = 5 * 3600;
        moon.direct_colours[0] = 0xFF15151Bu, moon.direct_colours[1] = 0xFF0A0A0Au, moon.direct_colours[2] = 0xFF15151Bu;
        moon.ambient_colours[0] = 0xFF171717u, moon.ambient_colours[1] = 0xFF101010u, moon.ambient_colours[2] = 0xFF171717u;
        e.satellites = {sun, moon};
        return e;
    }();
    return made;
}

// The world a scenario's events see (ActivityView): the trains by their
// scenario ids (TrainView), the signals by their world objects.
class SceneActivityWorld final : public ActivityWorld {
public:
    SceneActivityWorld(TrainView& trains, SignalView* view) : trains_(trains), view_(view), signals_(view ? view->system() : nullptr) {}

    [[nodiscard]] bool in_cab(const ActivityTrainId train) const override { return trains_.activity_in_cab({train.service, train.train}); }
    [[nodiscard]] std::optional<std::size_t> reverse_points_reached(const ActivityTrainId train) const override {
        return trains_.activity_reverse_points({train.service, train.train});
    }
    [[nodiscard]] std::size_t car_count(const ActivityTrainId train) const override {
        return trains_.activity_car_count({train.service, train.train});
    }
    [[nodiscard]] std::vector<ActivityUncoupling> take_uncouplings() override {
        std::vector<ActivityUncoupling> out;
        for (const auto& cut : trains_.take_activity_cuts()) {
            ActivityUncoupling u{.train = {cut.train.first, cut.train.second}, .head = cut.head, .tail = cut.tail, .cut = {}};
            for (const auto& [origin, uid] : cut.cut)
                u.cut.push_back({.train = {origin.first, origin.second}, .number = static_cast<std::int32_t>(uid), .by_id = true});
            if (cut.cut_id) u.cut_id = ActivityTrainId{cut.cut_id->first, cut.cut_id->second};
            out.push_back(std::move(u));
        }
        return out;
    }
    void set_default_uncouple(const ActivityTrainId train, const ActivityUncoupleRule& rule) override {
        TrainView::UncoupleRule own;
        if (rule.new_id) own.new_id = TrainView::ActivityId{rule.new_id->service, rule.new_id->train};
        std::string type = rule.new_type;
        for (auto& c : type) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        own.standing = type == "static";
        if (rule.main_wagon)
            own.main = std::pair{TrainView::ActivityId{rule.main_wagon->train.service, rule.main_wagon->train.train},
                                 static_cast<std::uint32_t>(rule.main_wagon->number)};
        trains_.activity_default_uncouple({train.service, train.train}, std::move(own));
    }
    void set_service_startup(const std::uint32_t service, const bool starts) override { trains_.activity_service_startup(service, starts); }
    void set_speed_limit(const ActivityTrainId train, const float limit) override {
        trains_.activity_speed_limit({train.service, train.train}, limit);
    }
    [[nodiscard]] bool near(const ActivityTrainId train, const formats::ActivityPoint& at, const double radius,
                            const std::string_view reach) const override {
        return trains_.activity_near({train.service, train.train}, route(at), radius, reach);
    }
    [[nodiscard]] std::optional<double> car_value(const ActivityCarRef& car, const std::string_view area, const std::string_view name,
                                                  const int idx, const int sub) const override {
        return trains_.activity_car_value({car.train.service, car.train.train}, car.number, car.by_id, area, name, idx, sub);
    }
    void sound_trigger(const std::int32_t object, const std::uint32_t code, const ActivityCarRef& car) override {
        trains_.activity_sound_trigger(object, code, {car.train.service, car.train.train}, car.number);
    }
    void modify_wagons(const ActivityTrainId train, const formats::ActivityWagonGroup& group) override {
        trains_.activity_modify_wagons({train.service, train.train}, group);
    }
    [[nodiscard]] std::vector<std::pair<ActivityTrainId, ActivityTrainId>> take_couplings() override {
        std::vector<std::pair<ActivityTrainId, ActivityTrainId>> out;
        for (const auto& [a, b] : trains_.take_activity_couplings()) out.emplace_back(ActivityTrainId{a.first, a.second}, ActivityTrainId{b.first, b.second});
        return out;
    }
    void reassign(const ActivityTrainId from, const ActivityTrainId to, const ActivityAssignment& how) override {
        trains_.retag_activity({from.service, from.train}, {to.service, to.train}, how);
    }
    [[nodiscard]] bool has_train(const ActivityTrainId train) const override {
        return trains_.activity_train_id({train.service, train.train}).has_value();
    }
    [[nodiscard]] std::optional<ActivityTrainId> player_train() const override {
        const auto id = trains_.activity_player_train();
        return id ? std::optional{ActivityTrainId{id->first, id->second}} : std::nullopt;
    }
    [[nodiscard]] std::optional<double> to_path_end(const ActivityTrainId train) const override {
        return trains_.activity_to_path_end({train.service, train.train});
    }
    [[nodiscard]] bool station_reached(const ActivityTrainId train, const std::int32_t station, const bool left) const override {
        return trains_.activity_station({train.service, train.train}, station, left);
    }
    void remove_train(const ActivityTrainId train) override { trains_.activity_remove_train({train.service, train.train}); }
    bool uncouple(const ActivityCutOrder& order) override { return trains_.activity_uncouple(order); }
    void emergency_brake(const ActivityTrainId train, const std::int32_t car, const double time) override {
        trains_.activity_emergency_brake({train.service, train.train}, car, time);
    }
    void set_signal_mode(const ActivityTrainId train, const bool shunting) override {
        const auto id = trains_.activity_train_id({train.service, train.train});
        if (!id || !signals_) return;
        auto settings = signals_->train_settings(*id);
        settings.mode = shunting ? std::optional{simulation::SignalMode::shunt} : std::nullopt;
        signals_->set_train_settings(*id, settings);
    }
    [[nodiscard]] std::vector<ActivityFailure> take_failures() override {
        auto out = trains_.take_activity_failures();
        if (!view_) return out;
        const auto* player = trains_.train();
        for (const auto& pass : view_->take_danger_passes()) {
            if (!player || pass.train != player->id()) continue;
            out.push_back(pass.aspect == static_cast<std::uint8_t>(formats::SignalAspect::stop) ? ActivityFailure::stop_signal
                                                                                               : ActivityFailure::red_signal);
        }
        return out;
    }
    [[nodiscard]] std::vector<ActivityTrainId> take_started() override {
        std::vector<ActivityTrainId> out;
        for (const auto& [service, train] : trains_.take_activity_started()) out.push_back({service, train});
        return out;
    }
    void set_block_point(const std::uint32_t service, const std::int32_t point, const bool enabled, const double distance) override {
        trains_.activity_block_point(service, point, enabled, distance);
    }
    void modify_velocity(const ActivityTrainId train, const float speed, const float acceleration, const float deceleration) override {
        trains_.activity_modify_velocity({train.service, train.train}, speed, acceleration, deceleration);
    }
    void ignore_signals(const ActivityTrainId train, const bool on) override {
        trains_.activity_ignore({train.service, train.train}, on, std::nullopt);
    }
    void ignore_speed_limits(const ActivityTrainId train, const bool on) override {
        trains_.activity_ignore({train.service, train.train}, std::nullopt, on);
    }
    void wait_here(const ActivityTrainId train, const double time) override {
        trains_.activity_wait_here({train.service, train.train}, time);
    }
    bool override_signal(const formats::ActivityPoint& at, const std::optional<simulation::SignalOverride>& value) override {
        if (!signals_) return false;
        // The signal object standing there (within 10 m): all its heads.
        const auto& objects = signals_->objects();
        std::size_t best = objects.size();
        double nearest = 10.0;
        for (std::size_t i = 0; i < objects.size(); ++i) {
            const auto& p = objects[i].placement.position;
            const double dx = static_cast<double>(p.tile_x - at.tile_x) * 2048.0 + p.x - at.x;
            const double dz = static_cast<double>(p.tile_z - at.tile_z) * 2048.0 + p.z - at.z;
            const double d = std::hypot(dx, dz);
            if (d < nearest) {
                nearest = d;
                best = i;
            }
        }
        if (best >= objects.size()) return false;
        for (const auto head : objects[best].heads) {
            if (value) {
                signals_->set_override(head, *value);
            } else {
                signals_->clear_override(head);
            }
        }
        return true;
    }

private:
    [[nodiscard]] static formats::RoutePosition route(const formats::ActivityPoint& p) {
        return {.tile_x = p.tile_x, .tile_z = p.tile_z, .x = p.x, .y = p.y, .z = p.z};
    }
    TrainView& trains_;
    SignalView* view_;
    simulation::SignalSystem* signals_;
};

// Content state shared by both scenes: VFS change polling for hot reload and
// the overlay block describing sources, generations and reloads.
class ContentView {
public:
    explicit ContentView(SceneContent content) : content_(std::move(content)) {}

    [[nodiscard]] const std::shared_ptr<core::Vfs>& vfs() const noexcept { return content_.vfs; }
    [[nodiscard]] const std::string& consist() const noexcept { return content_.consist; }
    [[nodiscard]] int start_state() const noexcept { return content_.start_state; }
    [[nodiscard]] bool start_chocks() const noexcept { return content_.start_chocks; }
    [[nodiscard]] const std::filesystem::path& situation() const noexcept { return content_.situation; }
    [[nodiscard]] int start_view() const noexcept { return content_.start_view; }
    [[nodiscard]] bool realistic_air() const noexcept { return content_.realistic_air; }
    [[nodiscard]] const BrakeSettings& brakes() const noexcept { return content_.brakes; }
    [[nodiscard]] bool physical_air() const noexcept { return content_.physical_air; }
    [[nodiscard]] bool no_derail() const noexcept { return content_.no_derail; }
    [[nodiscard]] const std::string& save_situation() const noexcept { return content_.save_situation; }
    [[nodiscard]] const std::shared_ptr<const net::Snapshot>& snapshot() const noexcept { return content_.snapshot; }
    [[nodiscard]] const std::shared_ptr<net::RtsConnection>& connection() const noexcept { return content_.connection; }
    [[nodiscard]] const std::string& server_address() const noexcept { return content_.server_address; }
    [[nodiscard]] const std::string& server_nick() const noexcept { return content_.server_nick; }
    [[nodiscard]] const std::string& server_password() const noexcept { return content_.server_password; }
    [[nodiscard]] std::vector<net::ReceivedPackage> take_early() { return std::exchange(content_.early, {}); }
    [[nodiscard]] const std::string& path() const noexcept { return content_.path; }
    [[nodiscard]] const std::shared_ptr<const formats::Activity>& activity() const noexcept { return content_.activity; }
    [[nodiscard]] const std::string& activity_name() const noexcept { return content_.activity_name; }
    [[nodiscard]] const std::filesystem::path& load_game() const noexcept { return content_.load_game; }
    [[nodiscard]] const core::VirtualPath& activity_folder() const noexcept { return content_.activity_folder; }
    [[nodiscard]] const std::filesystem::path& root() const noexcept { return content_.root; }
    [[nodiscard]] bool track_control() const noexcept { return content_.track_control; }
    [[nodiscard]] bool console() const noexcept { return content_.console; }
    [[nodiscard]] bool host() const noexcept { return content_.host; }
    // RTS's config.ini text (read once from the installation folder).
    [[nodiscard]] const std::string& rts_config() const {
        if (!rts_config_read_) {
            rts_config_ = read_rts_config(content_.root);
            rts_config_read_ = true;
        }
        return rts_config_;
    }
    // Its game window, asked for every frame (rts_pixels_per_pixel): read
    // from the text once.
    struct RtsWindow {
        float fov = 45.0f; // vertical, degrees
        bool fullscreen = true;
        float height = 768.0f; // pixels
    };
    [[nodiscard]] const RtsWindow& rts_window() const {
        if (!rts_window_) {
            const auto& config = rts_config();
            rts_window_ = RtsWindow{.fov = rts_config_value(config, "fov").value_or(45.0f),
                                    .fullscreen = rts_config_value(config, "fullscreen").value_or(1.0f) != 0.0f,
                                    .height = rts_config_value(config, "windowheight").value_or(768.0f)};
        }
        return *rts_window_;
    }

    // Hands this frame's VFS changes to the model library; they returned
    // for the rest of the scene.
    std::vector<core::VirtualPath> forward_changes(renderer::ModelLibrary& library) {
        if (!content_.watching) return {};
        auto changes = content_.vfs->poll_changes();
        if (changes.empty()) return {};
        last_changes_ = changes.size();
        library.notify_changes(changes);
        return changes;
    }

    void draw_overlay([[maybe_unused]] const renderer::ModelLibrary* library) const {
#ifdef OPENRTS_HAS_IMGUI
        if (!ImGui::CollapsingHeader(tr("Content"), ImGuiTreeNodeFlags_DefaultOpen)) return;
        const auto stats = content_.vfs->stats();
        ImGui::Text(tr("VFS: %zu sources, %zu files, generation %llu"), stats.sources, stats.files,
                    static_cast<unsigned long long>(stats.generation));
        ImGui::Text(tr("Overrides: %zu  |  rescans: %zu (lost events: %zu)"), stats.conflicts, stats.rescans,
                    stats.lost_event_rescans);
        ImGui::Text(tr("Hot reload: %s  |  last change batch: %zu file(s)"), content_.watching ? "on" : "off", last_changes_);
        if (library) {
            const auto models = library->stats();
            ImGui::Text(tr("Reloaded: %zu models, %zu textures in %zu batches%s"), models.reloaded_models,
                        models.reloaded_textures, models.reload_batches, models.reloading ? " (loading...)" : "");
            for (const auto& error : models.errors) ImGui::TextColored({1.0f, 0.5f, 0.3f, 1.0f}, "%s", error.c_str());
        }
        for (const auto& source : content_.vfs->sources()) {
            if (source.error.empty()) continue;
            ImGui::TextColored({1.0f, 0.5f, 0.3f, 1.0f}, "%s: %s", source.name.c_str(), source.error.c_str());
        }
#endif
    }

private:
    mutable std::string rts_config_;
    mutable bool rts_config_read_ = false;
    mutable std::optional<RtsWindow> rts_window_;
    SceneContent content_;
    std::size_t last_changes_ = 0;
};

// Shows a single shape file, orbiting around its bounding box.
class ShapeScene final : public ViewerScene {
public:
    ShapeScene(SceneContent content, renderer::StreamedModelAsset asset, const float initial_frame)
        : content_(std::move(content)), asset_(std::move(asset)), path_(asset_->source_path), frame_(initial_frame) {}

    [[nodiscard]] std::string_view title() const override { return "Shape model"; }
    // The game's files for the editor's windows that need no route (its
    // consist editor: docs/consist-editor.md, "Without a route").
    [[nodiscard]] std::shared_ptr<const core::Vfs> shared_vfs() const override { return content_.vfs(); }

    [[nodiscard]] std::string attach(const SceneGpu& gpu, ViewerCamera& camera) override {
        frame_vertices(camera, asset_->model);
        library_ = std::make_unique<renderer::ModelLibrary>(gpu.models, content_.vfs());
        library_->add(std::move(*asset_));
        asset_.reset();
        // The model may be made on a loading thread (models_made_off_thread):
        // taken in by a later update, so wait for it here (it froze the shape
        // view: "GPU shape model creation failed" and out, 2026-11-22).
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(120);
        library_->update();
        while (!library_->find(path_) && library_->stats().queued_uploads > 0 &&
               std::chrono::steady_clock::now() < until) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            library_->update();
        }
        if (!library_->find(path_)) return "GPU shape model creation failed.";
        std::cout << trf("shape: %s ready", path_.str().c_str()) << std::endl;
        return {};
    }

    void detach() override { library_.reset(); }

    void update(ModelRenderer&, ViewerCamera&, const SceneClock& clock, const SceneInput& input) override {
        content_.forward_changes(*library_);
        library_->update();
        // Up/Down step through the shape's animation (switch blades, doors).
        if (auto* model = library_->find(path_); model && model->animation().frame_count > 0) {
            const auto animation = model->animation();
            const float rate = static_cast<float>((std::max)(animation.frame_rate, 1u)) * 0.1f;
            if (input.step_up) frame_ += clock.elapsed * rate;
            if (input.step_down) frame_ -= clock.elapsed * rate;
            frame_ = std::clamp(frame_, 0.0f, static_cast<float>(animation.frame_count));
        }
    }

    void submit(ModelRenderer& renderer, const FrameView&) override {
        if (auto* model = library_->find(path_)) renderer.submit(*model, renderer::ModelTransform{1.0f}, frame_);
    }

    void draw_overlay([[maybe_unused]] const ViewerCamera& camera) const override {
#ifdef OPENRTS_HAS_IMGUI
        const auto eye = camera.eye();
        ImGui::Text("%s", path_.str().c_str());
        ImGui::Text(tr("XYZ: %.1f, %.1f, %.1f"), eye.x, eye.y, eye.z);
        if (auto* model = const_cast<ShapeScene*>(this)->library_->find(path_); model && model->animation().frame_count > 0) {
            ImGui::Text(tr("Animation frame %.2f of %u (Up/Down)"), frame_, model->animation().frame_count);
        }
        content_.draw_overlay(library_.get());
#endif
    }

private:
    static void frame_vertices(ViewerCamera& camera, const assets::Model& model) {
        const auto position = [](const formats::ShapeMeshVertex& vertex) {
            return glm::vec3{vertex.position[0], vertex.position[1], vertex.position[2]};
        };
        auto low = position(model.vertices.front());
        auto high = low;
        for (const auto& vertex : model.vertices) {
            low = (glm::min)(low, position(vertex));
            high = (glm::max)(high, position(vertex));
        }

        const auto size = high - low;
        camera.target = (low + high) * 0.5f;
        camera.distance = (std::max)((std::max)({size.x, size.y, size.z}) * 1.6f, 1.0f);
    }

    ContentView content_;
    std::optional<renderer::StreamedModelAsset> asset_;
    core::VirtualPath path_;
    std::unique_ptr<renderer::ModelLibrary> library_;
    float frame_ = 0.0f;
};

// Streams the static objects of a route around the camera and draws those
// within draw distance and the view frustum.
class RouteScene final : public ViewerScene {
public:
    RouteScene(SceneContent content,
               core::VirtualPath route,
               const formats::RoutePosition origin,
               const formats::RouteGeo& geo,
               std::vector<formats::RouteEnvironment> environments,
               std::unique_ptr<simulation::TrackNetwork> network)
        : content_(std::move(content)),
          route_(std::move(route)),
          origin_(origin),
          geo_(geo),
          environments_(std::move(environments)) {
        if (network) track_.emplace(std::move(network), origin_);
        // A console's game: its window docks the АРМ's windows and has its fonts (arm_console.hpp).
        if (content_.console()) ArmConsole::set_mode(true);
    }

    [[nodiscard]] std::string_view title() const override { return "Route props"; }

    [[nodiscard]] std::string attach(const SceneGpu& gpu, ViewerCamera& camera) override {
        // The tracks' and roads' axes the forests keep their trees from (an
        // openRTS option), before any forest is built.
        {
            const auto started = std::chrono::steady_clock::now();
            auto axes = route_way_axes(*content_.vfs(), route_, track_ ? &track_->network() : nullptr);
            const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
            std::cout << trf("forest clearance: %zu pieces of track and road, %lld ms", axes->size(), static_cast<long long>(ms)) << std::endl;
            renderer::set_forest_clearance_axes(std::move(axes));
            forest_distance_ = renderer::forest_clearance_distance();
        }
        // Over some 1.9 km the next ring of world tiles too (the setting's,
        // as the route loads).
        // The remembered setting itself: the window may not have read it yet.
        if (const auto kept = remembered("world_draw_distance")) world_draw_distance() = std::strtof(kept->c_str(), nullptr);
        streamer_ = std::make_unique<renderer::RouteStreamer>(content_.vfs(), route_, origin_, draw_distance_now() > 1900.0f ? tile_radius + 1 : tile_radius);
        streamer_->update(origin_);
        library_ = std::make_unique<renderer::ModelLibrary>(gpu.models, content_.vfs(), streamer_->texture_directories());
        still_.clear();
        scene_lists_.clear();

        sky_renderer_ = std::make_unique<renderer::SkyRenderer>(gpu.device, gpu.target_format);
        if (!sky_renderer_->ready()) sky_renderer_.reset();
        native_sky_ = std::make_unique<renderer::NativeSky>(gpu.device, gpu.target_format);
        if (!native_sky_->ready()) native_sky_.reset();
        lightning_ = std::make_unique<renderer::LightningRenderer>(gpu.device, gpu.target_format);
        if (!lightning_->ready()) lightning_.reset();
        // The pantographs' arcs: threads of light as lightning's.
        arc_threads_ = std::make_unique<renderer::LightningRenderer>(gpu.device, gpu.target_format);
        if (!arc_threads_->ready()) arc_threads_.reset();
        thunder_ = std::make_unique<ThunderView>(content_.vfs());
        test_strikes_.clear();
        terrain_ = std::make_unique<renderer::TerrainRenderer>(gpu.device, gpu.target_format, content_.vfs(), route_,
                                                               origin_, terrain_radius);
        if (!terrain_->ready()) terrain_.reset();
        wide_lines_ = std::make_unique<renderer::WideLineRenderer>(gpu.device, gpu.target_format);
        if (!wide_lines_->ready()) wide_lines_.reset();
        screens_ = std::make_unique<renderer::ScreenQuadRenderer>(gpu.device, gpu.target_format);
        if (!screens_->ready()) screens_.reset();
#ifdef OPENRTS_HAS_RMLUI
        // The trains' displays drawn by RmlUi (docs/train-displays.md).
        if (train_) train_->set_displays(nullptr);
        displays_.reset();
        displays_ = std::make_unique<TrainDisplays>(gpu.device, *content_.vfs());
        if (!displays_->ready()) displays_.reset();
        if (displays_) displays_->set_watch(watch_displays_);
        if (train_) train_->set_displays(displays_.get());
#endif
        // The speed posts' numbers: drawn straight (never prepared into
        // images, as the supersampled cab screens are).
        post_digits_ = std::make_unique<renderer::ScreenQuadRenderer>(gpu.device, gpu.target_format);
        if (!post_digits_->ready()) post_digits_.reset();
        post_textures_.clear();
        train_glows_ = std::make_unique<renderer::GlowSpriteRenderer>(gpu.device, gpu.target_format);
        if (!train_glows_->ready()) train_glows_.reset();
        train_glow_textures_.clear();
        screen_textures_.clear();
        probe_ = std::make_unique<renderer::OcclusionProbe>(gpu.device, gpu.target_format);
        if (!probe_->ready()) probe_.reset();
        if (track_) {
            track_->attach(gpu.device, gpu.target_format);
            // Where cars are loaded and unloaded: a network game's server tells it.
            signals_ = std::make_unique<SignalView>(content_.vfs(), route_, origin_, track_->network(), content_.connection() == nullptr);
            // Objects whose model is found nowhere: a list in the user data folder.
            missing_models_ = std::make_unique<MissingModels>(content_.vfs(), route_);
            signals_->attach(gpu.device, gpu.target_format);
            crossings_ = std::make_unique<CrossingView>(content_.vfs(), route_, &track_->network());
            retarder_sounds_ = std::make_unique<RetarderSounds>(content_.vfs(), route_);
            posts_ = std::make_unique<SpeedPostView>(content_.vfs(), route_, &track_->network());
        }
        people_ = std::make_unique<PersonModels>(content_.vfs());
        if (!figures_) figures_ = std::make_unique<AnimatedFigures>(content_.vfs());
        player_figures_ = std::make_unique<PlayerFigures>(*people_, *figures_);
        if (track_) platform_people_ = std::make_unique<PlatformPeopleView>(content_.vfs(), route_, track_->network(), *people_, *figures_);
        if (platform_people_ && !platform_people_->ready()) platform_people_.reset();
        roads_ = std::make_unique<RoadTraffic>(content_.vfs(), route_, origin_);
        if (!roads_->ready()) roads_.reset();
        precipitation_ = std::make_unique<PrecipitationView>(gpu.device, gpu.target_format, content_.vfs());
        if (!precipitation_->ready()) precipitation_.reset();
        smoke_ = std::make_unique<SmokeView>(gpu.device, gpu.target_format, content_.vfs());
        if (!smoke_->ready()) smoke_.reset();
        snow_dust_ = std::make_unique<SmokeView>(gpu.device, gpu.target_format, content_.vfs());
        if (!snow_dust_->ready()) snow_dust_.reset();
        audio_ = gpu.audio;
        if (audio_) world_sounds_ = std::make_unique<audio::WorldSounds>(content_.vfs(), route_, origin_);

        // Start at the route start, a little above the ground, looking along it.
        camera.distance = 1000.0f;
        camera.position = glm::vec3{0.0f, start_ground_height() + 30.0f, 0.0f};
        camera.pitch = 0.08f;
        camera.fly = true;
        if (track_) {
            train_ = std::make_unique<TrainView>(content_.vfs(), route_, origin_, track_->network());
            train_->set_desks(&desks_);
            // The cars' data before a train is built (the server's steps,
            // mods/train_spawn.hpp; single player's trains.Spawning).
            train_->set_car_spawning([this](const mods::SpawnTrain& draft, const mods::SpawnBuild& build) { return mod_world()->spawn(draft, build); });
#ifdef OPENRTS_HAS_RMLUI
            train_->set_displays(displays_.get());
#endif
            // Cargo before any train: the cars' loading comes from its catalogue.
            cargo_ = std::make_unique<CargoView>(content_.vfs(), route_);
            train_->set_cargo_catalog(&cargo_->catalog());
            stores_ = std::make_unique<StoresView>(content_.vfs(), route_, origin_);
            train_->set_rts_config(content_.rts_config());
            train_->set_install_root(content_.root());
            // A shape the route places too stays while the route keeps it.
            train_->set_shape_keeper([this](const std::string& key) { return streamer_ && streamer_->holds_model(key); });
            if (content_.realistic_air()) train_->set_realistic_air(true);
            train_->set_brake_settings(content_.brakes());
            if (content_.physical_air()) train_->set_physical_air_run();
            if (content_.no_derail()) train_->set_no_derail_run();
            // In a network game the server and its dispatchers own the
            // trains and the track (docs/net.md): the dispatcher's console
            // is the map; a player's is a view only (the trains, junctions
            // and signals, their info, "Teleport here"; 2026-11-30).
            track_control_ = std::make_unique<TrackControl>(track_->network(), origin_);
            if (content_.connection() && !content_.console() && !content_.host()) track_control_->set_read_only(true);
            if (content_.track_control() || content_.console() || content_.host()) track_control_->open();
            if (signals_ && track_control_) {
                track_control_->set_signal_names([signals = signals_.get()](const std::uint32_t object) {
                    return signals->object_name(object);
                });
                track_control_->set_signal_head_names([signals = signals_.get()](const std::uint32_t head) { return signals->head_name(head); });
            }
            // Signals beyond a routed train's reserved way stay at danger.
            if (signals_) {
                signals_->set_authority([dispatcher = &train_->dispatcher()](const simulation::Train& train) {
                    return dispatcher->reserved_way(train.id());
                });
                // The keyboard-driven train is the player's (RTS type 1).
                signals_->set_player([trains = train_.get()](const simulation::Train& train) { return trains->is_player(train.id()); });
            }
            train_->set_start_state(content_.start_state());
            train_->set_start_chocks(content_.start_chocks());
            train_->set_start_view(static_cast<TrainView::StartView>(std::clamp(content_.start_view(), 0, 3)));
            if (!content_.situation().empty()) {
                // A bare name: the route's situation folder.
                auto file = content_.situation();
                if (!file.has_parent_path()) file = train_->situation_folder() / file.replace_extension(".situation");
                train_->request_situation(file);
            }
            if (!content_.save_situation().empty()) train_->save_situation_when_placed(content_.save_situation());
            if (const auto& snapshot = content_.snapshot()) {
                if (content_.connection()) {
                    // Watching a live game: the session puts the trains on
                    // the track and keeps the world as the server says.
                    net_ = std::make_unique<NetSession>(content_.connection(), *snapshot, content_.take_early(), content_.console(),
                                                        content_.host());
                    train_->set_network(true);
                    train_->set_console(content_.console());
                    track_->network().set_switches_stay(true);
                    if (track_control_) {
                        // A player's map is a view only until the server gives
                        // him dispatcher powers (the host, an assistant host).
                        track_control_->set_read_only(!content_.console() && !net_->dispatches());
                        if (net_->dispatches() && !content_.console()) track_control_->open();
                    }
                    if (track_control_) {
                        // The console's and the host's map: junctions and signals are the server's.
                        track_control_->set_network_actions({
                            .report_signal = [this](const std::uint32_t object) { signal_report_.open(object); },
                            .takes_signal_reports = [net = net_.get()] { return net->takes_signal_reports(); },
                            .throw_junction = [net = net_.get()](const std::uint32_t node, const std::uint32_t branch) {
                                net->send_command("junction " + std::to_string(node) + " " + std::to_string(branch));
                            },
                            .set_signal = [net = net_.get()](const std::uint32_t item, const std::optional<formats::SignalAspect> aspect) {
                                net->send_command("signal " + std::to_string(item) + " " +
                                                  (aspect ? std::to_string(static_cast<int>(*aspect)) : std::string("auto")));
                            },
                            .place_consist = [net = net_.get(), trains = train_.get(), vfs = content_.vfs()](const std::string& consist,
                                                                                    const simulation::TrackLocation& front,
                                                                                    const TrackControl::NetworkActions::PlaceOptions& options) {
                                // By its cars, not its name: the consist is the
                                // dispatcher's, the server needs only the cars' files.
                                std::string error;
                                if (auto place = consist_place(*vfs, consist, error)) {
                                    place->node = front.node;
                                    place->offset = front.offset;
                                    place->forward = front.forward;
                                    place->number = options.number;
                                    place->name = net::from_utf8(options.name);
                                    place->kind = options.kind;
                                    place->state = options.state;
                                    put_chocks(*place, options.chocks);
                                    trains->name_own_cargo(*place, options.own_cargo);
                                    net->send_place(*place);
                                } else {
                                    net->note(consist + ": " + error);
                                }
                            },
                            .remove_train = [net = net_.get()](const std::uint64_t train) {
                                if (const auto id = net->server_train(train)) net->send_command("remove " + std::to_string(id));
                            },
                            // RTS's hand route: the way from the train's head
                            // (or rear) to the place, its junctions thrown on the
                            // server one by one, then the length (0x4619).
                            .route_to = [net = net_.get(), trains = train_.get(), network = &track_->network()](
                                            const std::uint64_t train, const std::vector<simulation::TrackLocation>& via,
                                            const simulation::TrackLocation& to) -> std::string {
                                const auto id = net->server_train(train);
                                const auto* t = trains->train_by_id(train);
                                if (!id || !t || !t->placed()) return tr("the train is not on the track");
                                // Another train on the way: the first one met
                                // along the leg (its cars looked at every 5 m).
                                const auto blocker = [&](const simulation::RouteLeg& leg) -> std::optional<std::string> {
                                    for (const auto& s : trains->summaries()) {
                                        if (s.id == train) continue;
                                        const auto* other = trains->train_by_id(s.id);
                                        const auto front = other && other->placed() ? other->front_end() : std::nullopt;
                                        if (!front) continue;
                                        auto walk = *front;
                                        walk.reverse();
                                        for (double done = 0.0; done <= other->length() + 0.1; done += 5.0) {
                                            if (const auto at = leg.locate(walk.node(), walk.offset()); at && *at > 1.0) return s.name;
                                            if (!walk.move((std::min)(5.0, other->length() - done + 0.1)).ok()) break;
                                        }
                                    }
                                    return std::nullopt;
                                };
                                std::optional<simulation::TrainRoute> best;
                                bool rear_first = false;
                                std::string blocked;
                                for (const bool rear : {false, true}) {
                                    const auto end = rear ? t->rear_end() : t->front_end();
                                    if (!end) continue;
                                    simulation::PathPlan plan;
                                    plan.name = "route";
                                    plan.start = {end->node(), end->offset(), rear ? !end->forward() : end->forward()};
                                    // The points to pass, marked in any order, then the end.
                                    for (const auto& p : via) plan.points.push_back({.kind = simulation::PlanPointKind::via, .node = p.node, .offset = p.offset});
                                    plan.points.push_back({.kind = simulation::PlanPointKind::end, .node = to.node, .offset = to.offset});
                                    auto route = simulation::build_route(*network, simulation::order_points(*network, std::move(plan)));
                                    if (!route.ok() || route.legs.size() != 1) continue;
                                    // Not through a train standing there (testers
                                    // 2026-11-21: the shortest way ran through them).
                                    if (const auto who = blocker(route.legs[0])) {
                                        if (blocked.empty()) blocked = *who;
                                        continue;
                                    }
                                    if (!best || route.legs[0].length() < best->legs[0].length()) {
                                        best = std::move(route);
                                        rear_first = rear;
                                    }
                                }
                                if (!best) {
                                    const auto text = blocked.empty() ? trf("train %u: no way to there", id)
                                                                      : trf("train %u: the way runs into %s; add a point to pass round it", id, blocked.c_str());
                                    net->note(text);
                                    return text;
                                }
                                // The train's old route first lets its switches go.
                                if (net->route_left(id)) net->send_route(id, -1.0f, false);
                                for (const auto& j : best->legs[0].junctions) {
                                    const auto* state = network->junction(j.junction);
                                    if (state && state->selected != j.branch) net->request_junction(j.junction, j.branch);
                                }
                                net->send_route(id, static_cast<float>(best->legs[0].length()), rear_first);
                                return {};
                            },
                            .cancel_route = [net = net_.get()](const std::uint64_t train) {
                                if (const auto id = net->server_train(train)) net->send_route(id, -1.0f, false);
                            },
                            .console_route = [net = net_.get()](const std::uint64_t train, net::ConsoleRouteAsk ask) {
                                // A route without a train (its start signal in `ask.from`): train 0.
                                const auto id = train == 0 ? std::uint32_t{0} : net->server_train(train);
                                if (train != 0 && !id) return false;
                                ask.train = id;
                                net->send_console_route(ask);
                                return true;
                            },
                            .console_route_answer = [net = net_.get()] { return net->take_route_answer(); },
                            .route_length = [net = net_.get()](const std::uint64_t train, const float length, const bool rear_first) {
                                if (const auto id = net->server_train(train)) net->send_route(id, length, rear_first);
                            },
                            .route_left = [net = net_.get()](const std::uint64_t train) -> std::optional<std::pair<float, bool>> {
                                const auto id = net->server_train(train);
                                return id ? net->route_left(id) : std::nullopt;
                            },
                            .rear_first = [net = net_.get()](const std::uint64_t train) {
                                const auto id = net->server_train(train);
                                const auto& state = net->console_state();
                                if (!id || !state) return false;
                                for (const auto& t : state->trains)
                                    if (t.id == id) return t.rear_first;
                                return false;
                            },
                            .driver_car = [net = net_.get()](const std::uint64_t train) -> std::optional<std::size_t> {
                                const auto id = net->server_train(train);
                                const auto* head = id ? net->console_head(id) : nullptr;
                                if (!head || head->cab_car == 0xFFFF) return std::nullopt;
                                return static_cast<std::size_t>(head->cab_car);
                            },
                            .waiting_routes = [net = net_.get()] {
                                std::vector<std::vector<net::ConsoleRouteSpan>> out;
                                for (const auto& w : net->console_waiting()) out.push_back(w.spans);
                                return out;
                            },
                            .releasing_routes = [net = net_.get()] {
                                std::vector<std::vector<net::ConsoleRouteSpan>> out;
                                for (const auto& r : net->console_releasing()) out.push_back(r.spans);
                                return out;
                            },
                            .free_routes_available = [net = net_.get()] { return net->free_routes_server(); },
                            .free_routes = [net = net_.get()] { return net->console_free_routes(); },
                            .cancel_free_route = [net = net_.get()](const std::uint32_t number) {
                                net->send_command("route free " + std::to_string(number) + " cancel");
                            },
                            .train_names = [net = net_.get()](const std::uint64_t train) -> std::pair<std::string, std::string> {
                                const auto id = net->server_train(train);
                                if (!id) return {};
                                const auto* names = net->train_names(id);
                                const auto number = net->train_number(id);
                                std::string title = number ? "№" + std::to_string(number) : std::string();
                                if (names && !names->name.empty()) title += (title.empty() ? "" : " ") + net::to_utf8(names->name);
                                return {title, names ? net::to_utf8(names->notes) : std::string()};
                            },
                            .train_form = [net = net_.get()](const std::uint64_t train) -> std::pair<std::uint32_t, std::string> {
                                const auto id = net->server_train(train);
                                if (!id) return {};
                                const auto* names = net->train_names(id);
                                return {net->train_number(id), names ? net::to_utf8(names->name) : std::string()};
                            },
                            .set_train_form = [net = net_.get()](const std::uint64_t train, const std::uint32_t number, const std::string& name) {
                                const auto id = net->server_train(train);
                                if (!id) return;
                                if (number && number != net->train_number(id)) net->send_command("number " + std::to_string(id) + " " + std::to_string(number));
                                const auto* names = net->train_names(id);
                                const auto old_name = names ? names->name : std::u16string();
                                if (net::from_utf8(name) != old_name)
                                    net->send_train_names(id, net::from_utf8(name), names ? names->notes : std::u16string());
                            },
                            .move_train = [net = net_.get()](const std::uint64_t train, const simulation::TrackLocation& head) {
                                const auto id = net->server_train(train);
                                if (!id) return;
                                char line[96];
                                std::snprintf(line, sizeof line, "move %u %u %.3f %d", id, head.node, head.offset, head.forward ? 1 : 0);
                                net->send_command(line);
                            },
                            .set_chocks = [net = net_.get()](const std::uint64_t train, const std::uint8_t chocks) {
                                static constexpr const char* words[] = {"none", "head", "tail", "both"};
                                if (const auto id = net->server_train(train)) net->send_command("chocks " + std::to_string(id) + " " + words[chocks & 3u]);
                            },
                            // Off the track, its state kept, and put again
                            // (the server's "lift", 2026-12-12).
                            .lift_train = [net = net_.get()](const std::uint64_t train) {
                                if (const auto id = net->server_train(train)) net->send_command("lift " + std::to_string(id));
                            },
                            .lifted_trains = [net = net_.get()]() -> const std::vector<net::PlacementTrain>& { return net->lifted_trains(); },
                            .ask_lifted = [net = net_.get()] { net->ask_lifted(); },
                            .put_lifted = [net = net_.get()](const std::uint32_t key, const simulation::TrackLocation& head) {
                                char line[96];
                                std::snprintf(line, sizeof line, "lifted put %u %u %.3f %d", key, head.node, head.offset, head.forward ? 1 : 0);
                                net->send_command(line);
                            },
                            // Another owner (train-owners.md): the players
                            // in the game, as the console's state lists them.
                            .player_nicks = [net = net_.get()] {
                                std::vector<std::string> out;
                                if (const auto& state = net->console_state()) {
                                    for (const auto& u : state->users) {
                                        if (u.connected && !u.console) out.push_back(net::to_utf8(u.nick));
                                    }
                                }
                                return out;
                            },
                            .set_owner = [net = net_.get()](const std::uint64_t train, const std::string& nick, const bool add) {
                                if (const auto id = net->server_train(train))
                                    net->send_command("owner " + std::to_string(id) + " \"" + nick + "\"" + (add ? "" : " off"));
                            },
                            .assign_train = [net = net_.get()](const std::uint64_t train, const std::string& nick) {
                                if (const auto id = net->server_train(train))
                                    net->send_command("assign " + std::to_string(id) + " \"" + nick + "\"");
                            },
                            // Its category and its state reset (testers
                            // 2026-12-21): the server's record as the
                            // console's state lists it, its commands.
                            .train_record = [net = net_.get()](const std::uint64_t train) -> std::optional<TrackControl::NetworkActions::TrainRecord> {
                                const auto id = net->server_train(train);
                                const auto& state = net->console_state();
                                if (!id || !state) return std::nullopt;
                                for (const auto& t : state->trains)
                                    if (t.id == id) return TrackControl::NetworkActions::TrainRecord{.subtype = t.subtype, .owned = t.owner != 0};
                                return std::nullopt;
                            },
                            .set_category = [net = net_.get()](const std::uint64_t train, const int category) {
                                static constexpr const char* words[] = {"other", "passenger", "freight"};
                                if (const auto id = net->server_train(train))
                                    net->send_command("category " + std::to_string(id) + " " + (category >= 0 && category < 3 ? words[category] : "auto"));
                            },
                            .reset_state = [net = net_.get()](const std::uint64_t train, const std::uint8_t state) {
                                static constexpr const char* words[] = {"cold", "on", "running"};
                                if (const auto id = net->server_train(train)) net->send_command("resetstate " + std::to_string(id) + " " + words[state % 3]);
                            },
                        });
                        // The line: the dispatcher's console sets it on the server.
                        if (content_.console()) track_control_->set_power_actions(
                            [net = net_.get()](const std::uint32_t section, const int source) {
                                net->send_command("section " + std::to_string(section) + " source " +
                                                  (source >= 0 ? std::to_string(source) : source == -1 ? std::string("own") : std::string("off")));
                            },
                            [net = net_.get()](const std::uint32_t substation, const bool off) {
                                net->send_command("substation " + std::to_string(substation) + (off ? " off" : " on"));
                            },
                            [net = net_.get()] { return net->power_loads(); });
                        // The track retarders: the console's drag goes to the server (0x464B).
                        if (content_.console()) track_control_->set_retarder_action(
                            [net = net_.get()](const std::uint32_t retarder, const std::uint32_t point, const float setting) {
                                net->send_retarder(retarder, point, setting);
                            });
                        // The dispatcher's radio zone (net/voice.hpp): the one
                        // kept for this route sent at once, each change kept.
                        if (content_.console()) {
                            const auto route = core::fold_case(std::string(route_.filename()));
                            if (const auto kept = radio_zone_of(route, remembered("console_radio_zone").value_or("")); kept && !kept->empty())
                                net_->send_radio_zone(*kept);
                            // The station radio's own, under a key of its own.
                            if (const auto kept = radio_zone_of(route, remembered("console_station_zone").value_or("")); kept && !kept->empty())
                                net_->send_radio_zone(*kept, net::RadioChannel::station);
                            track_control_->set_radio_zone_actions(
                                [net = net_.get()](const net::RadioChannel channel) {
                                    return channel == net::RadioChannel::station ? net->station_zone() : net->radio_zone();
                                },
                                [net = net_.get(), route](const net::RadioZone& zone, const net::RadioChannel channel) {
                                    net->send_radio_zone(zone, channel);
                                    remember(channel == net::RadioChannel::station ? "console_station_zone" : "console_radio_zone",
                                             radio_zone_text(route, zone));
                                },
                                [net = net_.get()] { return net->radio_zones(); },
                                [net = net_.get()] { return net->radio_rectangles(); }, [net = net_.get()] { return net->station_channel(); });
                        }
                    }
                } else {
                    apply_snapshot(*snapshot, track_->network(), *train_);
                    snapshot_signals_ = true;
                }
            }
            if (const auto& activity = content_.activity()) {
                // A scenario: its trains and the player's start (TrainView),
                // its messages (ActivityView) once they stand.
                activity_ = std::make_unique<ActivityView>(activity);
                train_->request_activity(activity, content_.activity_folder());
            } else if (!content_.consist().empty()) {
                if (const auto error = train_->load(content_.consist()); !error.empty()) {
                    std::cout << trf("train: %s", error.c_str()) << '\n';
                } else if (const auto* path = train_->find_path(content_.path())) {
                    train_->select_path(*path);
                } else if (content_.path().empty()) {
                    train_->request_start(); // a route with no paths: by its start
                } else {
                    std::cout << trf("train: no path '%s' on the route", content_.path().c_str()) << '\n';
                }
            }
        }
        std::cout << tr("route streaming: 3x3 tiles, async world/shape/ACE jobs") << '\n';
        std::cout << tr("flycam: RMB look, WASD move, Q/E vertical, Shift boost, F toggle") << std::endl;
        // The loading screen till the world around the start is in; time
        // stands for a start in the cab (its DLLs start when it is shown).
        loading_ = {};
        loading_.done = false;
        loading_.hold_time = track_ && ((!content_.consist().empty() && content_.start_view() == 1)
                                        || (content_.activity() && content_.activity()->player_train));
        loading_.progress = 0.0f;
        loading_.stage = "Loading the route";
        loading_.title = std::string(route_.filename());
        if (!content_.consist().empty()) loading_.title += "  \xE2\x80\x94  " + content_.consist();
        if (content_.activity()) loading_.title += "  \xE2\x80\x94  " + content_.activity()->name;
        if (const auto picture = route_.resolve("load.ace"); picture && content_.vfs() && assets::exists(*content_.vfs(), *picture))
            loading_.picture = picture->str();
        loading_since_ = std::chrono::steady_clock::now();
        loading_quiet_ = 0;
        loading_peak_ = 0;
        loading_report_ = 0.0;
        return {};
    }

    void detach() override {
        // Off the server first, while the GPU is still up: the reader thread
        // waits in recv, and a graphics layer that hooks it (ReShade) is
        // unloaded with the device; returning into it crashed the viewer on
        // closing (seen 2026-11-06).
        if (content_.connection()) content_.connection()->close();
        if (world_sounds_ && audio_) world_sounds_->stop(*audio_);
        if (train_ && audio_) train_->stop_sound(*audio_);
        if (crossings_ && audio_) crossings_->stop_sound(*audio_);
        if (retarder_sounds_ && audio_) retarder_sounds_->stop(*audio_);
        if (coupler_sounds_ && audio_) coupler_sounds_->stop(*audio_);
        if (cargo_ && audio_) cargo_->stop_sound(*audio_);
        weather_stop(weather_out_);
        weather_stop(weather_in_);
        if (thunder_ && audio_) thunder_->stop(*audio_);
#ifdef OPENRTS_HAS_IMGUI
        chat_.stop(audio_);
#endif
        thunder_.reset();
        track_control_.reset();
        if (signals_) {
            signals_->set_authority({});
            signals_->set_player({});
        }
        train_.reset();
        cargo_.reset();
        world_sounds_.reset();
        audio_ = nullptr;
        signals_.reset();
        missing_models_.reset();
        if (track_) track_->detach();
        terrain_.reset();
        sky_renderer_.reset();
        native_sky_.reset();
        lightning_.reset();
        arc_threads_.reset();
        lightning_channels_.clear();
        wide_lines_.reset();
        screens_.reset();
        screen_textures_.clear();
        train_glows_.reset();
        train_glow_textures_.clear();
        probe_.reset();
        still_.clear();
        scene_lists_.clear();
        library_.reset();
        streamer_.reset();
    }

    void update(ModelRenderer& scene_models, ViewerCamera& camera, const SceneClock& given, const SceneInput& input) override {
        // The dynamic weather (weather_cycle.hpp) decides the weather this
        // frame: RTS's weather and the storm from it.
        SceneClock clock = given;
        apply_dynamic_weather(clock);
        last_clock_ = clock;
        time_ahead_ = 0.0;
        OPENRTS_ZONE("scene: update");
        if (input.toggle_labels) labels_ = !labels_;
        rebase_near(camera, input.game_camera);
        // Track control's "Teleport here": the camera at eye height over the
        // point (the track's height, else the ground), free flight.
        if (track_control_) {
            if (const auto teleport = track_control_->take_teleport()) {
                constexpr double tile = formats::route_tile_size;
                constexpr float eye_height = 1.7f;
                const auto x = static_cast<float>((teleport->at.tile_x - origin_.tile_x) * tile + teleport->at.x - origin_.x);
                const auto z = static_cast<float>((teleport->at.tile_z - origin_.tile_z) * tile + teleport->at.z - origin_.z);
                float y = camera.eye().y;
                if (teleport->on_track) {
                    y = static_cast<float>(teleport->at.y - origin_.y) + eye_height;
                } else if (train_) {
                    if (const auto ground = train_->ground_at({x, 0.0f, z})) y = *ground + eye_height;
                }
                if (train_) train_->stop_following();
                camera.fly = true;
                camera.position = {x, y, z};
                camera.yaw = teleport->yaw;
                camera.pitch = 0.0f;
                camera.target = camera.position + camera.forward() * camera.distance;
            }
        }
        // The map editor's Map tab: made with the editor, its "go there" for
        // the Edit camera (window_viewer moves it, the tab switched to Edit).
        if (input.editor && track_ && !editor_map_) {
            editor_map_ = std::make_unique<TrackControl>(track_->network(), origin_);
            editor_map_->set_editor_tab();
            if (signals_) {
                editor_map_->set_signal_names([signals = signals_.get()](const std::uint32_t object) { return signals->object_name(object); });
                editor_map_->set_signal_head_names([signals = signals_.get()](const std::uint32_t head) { return signals->head_name(head); });
            }
        }
        if (editor_map_) {
            if (const auto teleport = editor_map_->take_teleport()) {
                constexpr double tile = formats::route_tile_size;
                const auto x = static_cast<float>((teleport->at.tile_x - origin_.tile_x) * tile + teleport->at.x - origin_.x);
                const auto z = static_cast<float>((teleport->at.tile_z - origin_.tile_z) * tile + teleport->at.z - origin_.z);
                std::optional<float> ground;
                if (train_) ground = train_->ground_at({x, 0.0f, z});
                editor_teleport_ = glm::vec3{x, ground.value_or(camera.eye().y - 25.0f), z};
            }
        }
        if (track_) {
            track_->update(input, clock.elapsed);
        }
        if (input.toggle_track_control && track_control_) track_control_->toggle();
        if (input.signal_names) signal_names_ = !signal_names_;
        if (input.place_names) place_names_ = !place_names_;
        if (input.object_bounds) {
            object_bounds_ = !object_bounds_;
            if (train_) train_->say(object_bounds_ ? tr("Object bounds and loading zones: shown (Ctrl+Num*)")
                                                   : tr("Object bounds and loading zones: hidden (Ctrl+Num*)"));
        }
        cab_labels_ = input.cab_labels;
        // The map editor: its Edit tab or not, its helper lines; the
        // inspector docked in it, always open.
        editor_ = input.editor;
        editor_edit_ = input.editor_edit;
        editor_other_camera_ = input.editor_edit ? input.game_camera : input.edit_camera;
        editor_grid_ = input.editor_grid;
        editor_tile_borders_ = input.editor_tile_borders;
        editor_selection_ = input.editor_selection;
        if (input.editor) inspector_.set_editor(true, input.editor_edit, input.editor_pick, input.editor_lamp_gizmo, input.editor_world_axes);
        // The editor's live world: its Hierarchy and Inspector; this one's
        // properties the Model window of its active object.
        if (input.editor) inspector_.set_objects_mode(input.editor_objects, input.editor_active_object);
        inspector_.set_claimed(input.editor_tree, input.editor_properties);
        inspector_.set_shared_undo(input.editor ? input.editor_undo : nullptr);
        editor_objects_ = input.editor_objects;
        editor_marks_ = input.editor_marks;
        // F12 turns "for developers" on and off (window_viewer); the
        // inspector opens and shuts with it, and shuts with its checkbox.
        if (!input.editor && (input.inspector || (inspector_.open() && !developer_mode()))) inspector_.set_open(developer_mode());
        if (input.editor_focus) inspector_.fly_to_chosen(inspector_world());
        if (input.editor_deselect) inspector_.deselect();
        // The editor's Edit tab: the trains drive the Play tab's camera.
        ViewerCamera& train_camera = input.game_camera ? *input.game_camera : camera;
        // A car's light the lamps' editor held on goes back to its rules.
        if (train_ && !inspector_.open()) train_->hold_car_light(0, 0, std::nullopt);
        if (train_ && editor_lamp_ >= 0 && editor_consist_id_ != 0) {
            const auto cars = train_->inspected_cars(editor_consist_id_);
            const auto it = std::find_if(cars.begin(), cars.end(), [&](const auto& car) { return core::fold_case(car.file) == editor_lamp_car_; });
            if (it != cars.end()) train_->hold_car_light(editor_consist_id_, it->index, std::pair{static_cast<std::size_t>(editor_lamp_), std::size_t{0}});
        }
        // The inspector or the editor chooses models by their meshes: kept
        // from now on (ModelRenderer::editor_resources), the models made
        // without them made again (ModelLibrary).
        if (inspector_.open() || input.editor) scene_models.want_editor_resources();
        if (input.tape_window) tape_view_.toggle();
        desks_.read(clock.elapsed, train_ && train_->cab_hands() != nullptr);
        // The ray under the mouse, from the last frame's camera.
        std::optional<glm::vec3> direction;
        if (input.pointer) direction = ray_at(input.pointer_x, input.pointer_y);
        // The inspector choosing with a click: the click is its, not a control's.
        bool click = input.click;
        // The lamps' gizmo first: a lamp's marker, a handle dragged while
        // the button is held (inspector_lamps.cpp).
        inspector_.hover(last_eye_, direction);
        if (inspector_.dragging()) {
            if (!input.held) {
                inspector_.end_drag();
            } else if (direction) {
                inspector_.drag(last_eye_, *direction, inspector_world());
            }
            click = false;
        }
        if (click && direction && inspector_.picking()) {
            // The lamp's ImGuizmo gizmo has the click while the mouse is on it.
            if (!inspector_.gizmo_wants_mouse() && !inspector_.begin_drag(last_eye_, *direction, inspector_world()))
                inspector_.pick(last_eye_, *direction, inspector_world());
            click = false;
        }
        // Ctrl+F (openRTS): from the engineer to the free camera where his
        // eyes are, as the inspector's "fly to" leaves him; again, back by
        // the chair of the driving cab. In a cab with a DLL every letter may
        // be the cab's, F among them, and nothing let the player out but the
        // panel (testers 2026-11-18).
        if (input.free_camera && train_) {
            if (train_->walking()) {
                const auto eye = camera.eye();
                train_->set_walking(false, last_eye_);
                train_->stop_following();
                camera.fly = true;
                camera.position = eye;
                camera.target = eye + camera.forward() * camera.distance;
            } else if (train_->has_driving_cab()) {
                train_->enter_cab();
            } else {
                camera.toggle_fly();
            }
        }
        if (const auto fly = inspector_.take_fly_to()) {
            if (train_ && !input.game_camera) {
                if (train_->walking()) train_->set_walking(false, last_eye_);
                train_->stop_following();
            }
            const glm::vec3 look = glm::normalize(fly->second - fly->first);
            camera.fly = true;
            camera.position = fly->first;
            camera.yaw = std::atan2(-look.x, -look.z);
            camera.pitch = std::asin(std::clamp(-look.y, -1.0f, 1.0f));
            camera.target = fly->second;
        }
        auto& parts = update_parts();
        parts.mark(UpdatePart::controls);
        if (train_) {
            // The cursor in RTS's pixels (a dragged control moves as in RTS).
            const float scale = rts_pixels_per_pixel();
            train_->pointer(last_eye_, direction, click, input.click_shift, input.scroll, input.release,
                            {input.cursor_x * scale, input.cursor_y * scale}, input.held);
            if (input.car_menu) {
                // Aimed with the cursor when it is over the scene, else the screen's middle.
                const glm::vec2 aim = input.pointer ? glm::vec2{input.pointer_x, input.pointer_y} : glm::vec2{0.0f};
                // A pickup or a car's menu, whichever shows nearer the aim
                // (RTS 0x415A34 picks over both; off the cab only).
                const auto pickup = cargo_ && !train_->car_menu_open() && !train_->viewing_inside()
                                        ? cargo_->pick(last_eye_, last_view_projection_, aim)
                                        : std::nullopt;
                const auto car = pickup ? train_->car_menu_score(last_eye_, last_view_projection_, aim) : std::nullopt;
                if (pickup && (!car || *pickup < *car)) {
                    cargo_->use(input.car_menu_unload, *train_);
                } else {
                    train_->car_menu_key(last_eye_, last_view_projection_, aim);
                }
            }
        }
        if (train_) {
            if (input.car_info) train_->car_info_key(input.car_info_shift);
            if (input.tape) train_->tape_key();
            if (input.tape_which) train_->tape_which();
            if (input.cassette) train_->cassette_key();
            if (input.limits_panel) train_->toggle_limits_panel();
            if (input.stations_panel) train_->toggle_stations_panel();
            if (input.drive_panel) train_->toggle_drive_panel();
            if (input.profile_strip) train_->toggle_profile_strip();
            if (input.activity_journal && activity_) activity_->toggle_journal();
            if (input.savpe_timetable) train_->toggle_savpe_timetable();
            if (input.activity_menu && activity_) activity_->toggle_menu();
            if (input.car_view) train_->car_view_key(train_camera);
        }
        if (train_) {
            train_->set_signals(signals_ ? signals_->system() : nullptr);
            if (signals_ && !signal_names_set_) {
                signal_names_set_ = true;
                train_->set_signal_names([this](const std::uint32_t object) { return signals_ ? signals_->object_name(object) : std::string{}; });
                train_->set_signal_intake([this](const std::span<const simulation::Train* const> trains) {
                    if (signals_) signals_->take_new_trains(trains);
                });
            }
            train_->set_obstacles(streamer_ ? &streamer_->visible_instances() : nullptr);
            train_->set_world_clock(clock.time_of_day, sky_state_ && sky_state_->night);
            train_->set_world_light(sky_state_ ? sky_state_->world_lit : 1.0f, static_cast<std::uint8_t>(clock.weather),
                                    static_cast<std::uint8_t>(clock.season));
            if (net_) {
#ifdef OPENRTS_HAS_IMGUI
                watch_connection();
#endif
                net_->update(track_->network(), signals_ ? signals_->system() : nullptr, *train_,
                             renderer::route_position(camera.eye(), origin_));
            }
            // OPENRTS_SPAWN_CHECK=<consist>: with no train, 3 s after the
            // loading one put on the track as Track control would, and for 6 s
            // what holds the keyboard from the free camera, logged.
            spawn_check(clock, camera);
            // Placements: a click in the free flight picks trains. In the
            // free camera a click on a car takes the camera to that car;
            // F3 then comes back to the cab.
            if (train_->selecting() && input.click && input.pointer && !train_->walking()) {
                train_->select_at(last_eye_, last_view_projection_, {input.pointer_x, input.pointer_y}, input.click_ctrl, input.click_shift);
            } else if (input.click && input.pointer && !train_->walking() && !train_->viewing_inside()) {
                train_->focus_car_at(last_eye_, last_view_projection_, {input.pointer_x, input.pointer_y}, train_camera);
            }
            train_->set_display_clock(clock.time_of_day_exact);
            train_->set_pace(clock.pace);
            train_->update(input, train_camera, clock.elapsed, *library_, audio_);
            if (net_ && !net_->console()) step_tapes(clock.elapsed);
            // With no train to run the time goes as fast as asked.
            time_ahead_ = train_->ran() ? train_->time_ahead() : static_cast<double>(clock.elapsed) * (clock.pace - 1);
            // --load: the saved game once the world stands (a scenario's
            // trains placed, its start not run: the save has its state).
            if (!content_.load_game().empty() && !start_game_loaded_ && loading_.done
                && (!activity_ || train_->activity_started())) {
                start_game_loaded_ = true;
                if (const auto error = load_game(content_.load_game()); !error.empty())
                    std::cout << trf("saved game: %s: %s", core::path_text(content_.load_game()).c_str(), error.c_str()) << std::endl;
            }
            if (activity_) {
                // The start's events once the trains stand and the loading
                // screen is gone; then the events every frame.
                SceneActivityWorld world(*train_, signals_.get());
                if (!activity_->started() && train_->activity_started() && loading_.done) activity_->start(clock.time_of_day_exact, world);
                activity_->update(clock.elapsed, clock.time_of_day_exact, world, clock.elapsed + static_cast<float>(time_ahead_));
            }
        }
        desks_.answer(train_ ? train_->cab_hands() : nullptr, train_ ? train_->cab_panel() : CabPanel{}, clock.elapsed);
        parts.mark(UpdatePart::train);
        if (signals_) {
            const auto trains = train_ ? train_->trains() : std::vector<const simulation::Train*>{};
            OPENRTS_ZONE("signals");
            signals_->set_gradual_lamps(experimental_ && input.gradual_signals);
            signals_->update((std::min)(clock.elapsed, 0.25f) + static_cast<float>(time_ahead_), train_ ? train_->train() : nullptr, trains, camera.eye());
            if (signals_->system()) {
                if (!alsn_) alsn_ = std::make_unique<simulation::AlsnSystem>();
                alsn_->update(*signals_->system(), trains, clock.elapsed);
            }
            if (train_ && !train_->hand_switches().sought()) train_->hand_switches().seek(track_->network(), signals_->database());
            if (train_) {
                train_->set_alsn(alsn_.get());
                if (auto found = signals_->take_pickups()) train_->find_car_works(std::move(found->database), std::move(found->pickups));
            }
            if (train_ && !net_) {
                if (const auto made = train_->car_works().take_industries()) {
                    works_.set_up(*content_.vfs(), route_, *made);
                    if (const auto* stocks = works_.stocks()) train_->car_works().set_works(stocks->works());
                }
                works_.step(clock.elapsed + time_ahead_);
            } else if (net_) {
                for (const auto& told : net_->take_works()) works_.tell(told);
            }
            if (stores_ && train_) {
                if (auto places = signals_->take_stores()) stores_->load(std::move(*places));
                if (!net_) stores_->step(clock.elapsed + time_ahead_, *train_, works_.stocks());
                else if (stores_->read()) {
                    if (const auto* told = net_->take_stores()) stores_->tell(*told);
                }
            }
            // OPENRTS_TEST_HELD_SIGNALS (automated runs): every 5 s the heads
            // a scenario holds (SignalOverride), as they show.
            if (static const bool trace = std::getenv("OPENRTS_TEST_HELD_SIGNALS") != nullptr; trace && signals_->system()) {
                static double since = 0.0;
                since += clock.elapsed;
                if (since >= 5.0) {
                    since = 0.0;
                    const auto& system = *signals_->system();
                    const auto& heads = system.heads();
                    if (activity_) {
                        std::cout << "scenario: " << activity_->events_fired() << " of " << activity_->activity().event_count() << " events, waits for";
                        for (const auto& w : activity_->waiting()) {
                            std::cout << ' ' << w.service << '/' << w.event->id << ' '
                                      << (w.suspended > 0.0 ? std::string("suspend") : w.event->conditions.front().name) << (w.in_play ? "," : " (no train),");
                        }
                        std::cout << '\n';
                    }
                    if (const auto* player = train_ ? train_->train() : nullptr) {
                        const auto ahead = system.ahead(*player);
                        if (const auto* p = train_->dispatcher().progress(player->id())) {
                            std::cout << std::fixed << std::setprecision(1) << "player's way: on route " << p->on_route << ", leg " << p->leg << ", head "
                                      << p->head << ", reserved to " << p->authority << ", stopped at junction "
                                      << (p->blocked_at ? static_cast<std::int64_t>(*p->blocked_at) : -1) << " by " << p->blocked_by
                                      << ", block point " << (p->blocked_point ? static_cast<std::int64_t>(*p->blocked_point) : -1) << '\n';
                            if (p->blocked_by) std::cout << "  held by " << train_->describe_train(p->blocked_by) << '\n';
                            if (const auto* blocks = train_->dispatcher().blocks(player->id()))
                                for (const auto& b : *blocks)
                                    std::cout << "  block " << b.key << " leg " << b.leg << " at " << b.distance << (train_->dispatcher().block_enabled(b.key) ? " on" : " off") << '\n';
                        } else {
                            std::cout << "player's way: none\n";
                        }
                        std::cout << "player's next signal: ";
                        if (ahead.valid) {
                            const auto& at = system.objects()[ahead.object].placement.position;
                            std::cout << "object " << ahead.object << " (" << at.tile_x << ' ' << at.tile_z << ' ' << at.x << ' ' << at.z << ") in "
                                      << ahead.distance << " m, aspect " << static_cast<int>(ahead.aspect);
                            for (const auto h : system.objects()[ahead.object].heads)
                                std::cout << " [" << heads[h].track_item << ' ' << (heads[h].type ? heads[h].type->name : std::string("?"))
                                          << ' ' << simulation::reading_of(heads[h]).state << ']';
                        } else {
                            std::cout << "none";
                        }
                        std::cout << '\n';
                    }
                    for (std::uint32_t h = 0; h < heads.size(); ++h) {
                        if (!system.override_of(h)) continue;
                        const auto& head = heads[h];
                        const auto shown = simulation::reading_of(head);
                        std::cout << "held signal: item " << head.track_item << ' ' << (head.type ? head.type->name : std::string("?"))
                                  << ": aspect " << shown.state << ", draw state " << shown.draw_state << ", mode " << head.mode << '\n';
                    }
                }
            }
            if (snapshot_signals_ && signals_->system() && content_.snapshot()) {
                snapshot_signals_ = false;
                const auto heads = net::apply_signals(*signals_->system(), *content_.snapshot());
                signals_->settle_lamps();
                report_snapshot(trf("snapshot: %zu signal heads set", heads.applied), heads);
            }
        }
        parts.mark(UpdatePart::signals);
        const auto camera_position = renderer::route_position(camera.eye(), origin_);
        apply_conditions(clock.season, clock.weather);
        if (terrain_) {
            terrain_->update(camera_position);
            terrain_->update_water(clock.elapsed, camera.eye());
        }
        if (sky_simulation_) {
            // openRTS's own sun: its colours steady in both (RTS's formula
            // would tint them), its height by a place on the map.
            // A route with a point of its own on the globe: by its latitude.
            const bool own = environment_ == &builtin_environment();
            const auto place = geo_.anchor() ? geo_.geo_point(camera_position.tile_x, camera_position.tile_z, camera_position.x, camera_position.z)
                                             : std::nullopt;
            const auto row = place ? renderer::rts::latitude_row(place->latitude)
                             : own ? renderer::rts::own_sky_row(camera_position.tile_z)
                                   : camera_position.tile_z;
            // The physically based path lights by the sun's steady colours
            // (rts_sky.cpp: RTS's leap about with the time of day).
            sky_state_ = sky_simulation_->update(clock.time_of_day_exact, clock.elapsed, row, clock.season, experimental_ || own);
        }
        // A thunderstorm: the game's (or the server's) with the rain.
        storm_ = clock.weather == renderer::rts::Weather::rain && (clock.storm || (net_ && net_->server_storm()));
        take_probe_results();
        {
            // How open the sky is round the eye (sky_open_seen_): the flashes
            // light the scene as much, up in half a second, down in two.
            const float target = storm_ ? sky_open_seen_ : 1.0f;
            const float speed = target > sky_open_ ? 3.0f : 0.7f;
            sky_open_ += (target - sky_open_) * (1.0f - std::exp(-speed * clock.elapsed));
            // The sky's light near the eye (PBR stage 2): open in half a
            // second, closed in a second (a tunnel's mouth passed).
            const float light_speed = sky_light_seen_ > sky_light_open_ ? 2.0f : 1.0f;
            sky_light_open_ += (sky_light_seen_ - sky_light_open_) * (1.0f - std::exp(-light_speed * clock.elapsed));
            // The echo's: as the sky's light, without its saturation.
            enclosure_ += (enclosure_seen_ - enclosure_) * (1.0f - std::exp(-1.5f * clock.elapsed));
        }
        parts.mark(UpdatePart::terrain);
        update_lightning(clock, camera.eye(), camera.forward(), camera_position);
        update_mist(clock, camera.eye());
        if (native_sky_ && sky_state_) {
            // openRTS's own sky: RTS's lighting satellite as its sun (well
            // below the horizon while RTS hides it), the eye's place, the
            // weather's cover, the environment's lowest wind three times as
            // strong up at the clouds.
            renderer::NativeSkyFrame sky;
            const auto sun = sky_state_->satellites.empty() ? renderer::rts::SatelliteState{} : sky_state_->satellites.front();
            sky.to_sun = -renderer::rts_sun_direction(sun.azimuth_degrees, sun.visible ? sun.elevation_degrees : -30.0f);
            sky.altitude = static_cast<float>(camera_position.y);
            sky.eye_route = {static_cast<double>(camera_position.tile_x) * formats::route_tile_size + camera_position.x,
                             static_cast<double>(camera_position.tile_z) * formats::route_tile_size + camera_position.z};
            // The cover the player chose, else the dynamic weather's, else the weather's.
            sky.coverage = renderer::cloud_cover() >= 0.0f                    ? renderer::cloud_cover()
                           : dynamic_weather_                               ? sky_cover(weather_cycle().shown)
                           : storm_                                         ? 0.97f
                           : clock.weather == renderer::rts::Weather::rain ? 0.92f
                           : clock.weather == renderer::rts::Weather::snow ? 0.95f
                                                                           : 0.42f;
            glm::vec2 wind{0.0f};
            if (environment_ && !environment_->wind.empty()) {
                const auto& lowest = environment_->wind.front();
                wind = glm::vec2{lowest.direction[0], lowest.direction[2]} * lowest.speed * 3.0f;
            }
            if (glm::length(wind) < 3.0f) wind = glm::vec2{4.0f, 1.5f};
            sky.wind = wind;
            // The clouds drift with the time of day: still while it is
            // stopped, a time-lapse while it runs faster, up to 60 times (at
            // 600 or 3600 they would jump hundreds of metres a frame).
            sky.elapsed = clock.elapsed * std::clamp(clock.time_speed, 0.0f, 60.0f);
            // The dynamic weather's storm darkens the clouds as it gathers.
            sky.storm = dynamic_weather_ ? std::clamp(weather_cycle().shown.storm, 0.0f, 1.0f) : storm_ ? 1.0f : 0.0f;
            if (bare_ground_) sky.ground_below = (std::max)(static_cast<float>(camera_position.y), 2.0f);
            sky.flash_id = sky_flash_id_;
            sky.flash_at = sky_flash_at_;
            sky.flash = sky_flash_;
            native_sky_->update(sky);
        }
        parts.mark(UpdatePart::sky);

        streamer_->update(camera_position);
        // Behind the loading screen the models load on most of the cores; in
        // the background too, so its 30 frames/s do not slow the streaming.
        // None more read while the models read and not yet made carry more
        // than waiting_image_budget of decoded images: they were read faster
        // than made, 700 of them waited at once, each with its own copy of
        // its textures in RGBA8, and a route's first load took 10 GB of the
        // system's memory for a moment (2026-12-15; testers' PCs with 4 GB
        // cards crashed loading).
        const bool images_full = library_->stats().waiting_image_bytes > waiting_image_budget;
        // The loading threads' shared budget (core::LoadSlot, every loader's
        // jobs in it): its in-game slots once the game is shown. The
        // streamer asks one job more than the slots (the next one read as
        // soon as one is done); OPENRTS_LOAD_THREADS=legacy: the old limits.
        const bool playing = loading_.done && !clock.background && load_caught_up();
        core::set_load_playing(playing);
        const auto budget = core::load_budget();
        const std::size_t legacy_tasks = playing ? 4 : (std::max)(4u, std::thread::hardware_concurrency() / 2 + 2);
        streamer_->set_task_limit(images_full ? 0 : budget.legacy ? legacy_tasks : budget.slots + 1);
        streamer_->poll();
        for (auto& asset : streamer_->take_ready_models()) library_->add(std::move(asset));
        let_go_world_models();
        parts.mark(UpdatePart::streaming);

        // GPU uploads stay on the render thread; one model per frame keeps the
        // frame time bounded while a tile fills in. Hot-reload batches are
        // published here as a whole.
        // Night, season and weather for the models' alternative textures
        // (TEXTURES\NIGHT, \WINTER, ...): RTS reloads them when night falls.
        const renderer::TextureVariant variant{.night = sky_state_ && sky_state_->night && renderer::night_textures(),
                                               .night_over_day = renderer::night_over_day(),
                                               .season = clock.season,
                                               .weather = clock.weather};
        library_->set_texture_variant(variant);
        streamer_->set_texture_variant(variant);
        // The textures' size limit changed: every loaded model again, its
        // textures uploaded anew at the new size.
        if (const auto limit = renderer::texture_size_limit(); !texture_limit_ || *texture_limit_ != limit) {
            if (texture_limit_) library_->reload_textures();
            texture_limit_ = limit;
        }
        // The forests' clearance changed: the loaded forests are built again.
        if (const float distance = renderer::forest_clearance_distance(); distance != forest_distance_) {
            forest_distance_ = distance;
            library_->reload_extension(".forest");
        }
        // The editor's road through a forest: once it is let be, the trees
        // are planted again off it.
        if (!changed_structures_.empty() && std::chrono::steady_clock::now() - structures_changed_ > std::chrono::milliseconds(500)) replant_forests();
        // The terrain's tiles changed (a build of the project): drawn and
        // stood on as they are now.
        if (const auto changed = content_.forward_changes(*library_); !changed.empty()) {
            if (terrain_) terrain_->notify_changes(changed);
            if (figures_) figures_->notify_changes(changed);
            if (train_) train_->forget_ground();
            terrain_files_changed_ = true;
        }
        // Behind the loading screen uploads for up to 20 ms a frame: nobody
        // watches it.
        // Made on loading threads: more at once when nobody watches.
        {
            const auto budget = core::load_budget();
            const bool playing = loading_.done && !clock.background;
            library_->set_making_limit(budget.legacy ? (playing ? 2 : 4) : (std::max)(budget.slots / 2, std::size_t{1}));
        }
        library_->update();
        if (renderer::models_made_off_thread()) {
            // Taken in as made, however many a frame.
        } else if (!loading_.done) {
            const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(20);
            while (library_->stats().queued_uploads > 0 && std::chrono::steady_clock::now() < until) library_->update();
        } else if (clock.background) {
            // In the background a frame comes every 33 ms (frame_limiter.hpp),
            // where in front it is one model uploaded and the tasks refilled
            // each of many more frames: here they go on for up to 12 ms of
            // it, so the models and their textures come in no slower.
            const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(12);
            while (std::chrono::steady_clock::now() < until) {
                streamer_->poll();
                for (auto& asset : streamer_->take_ready_models()) library_->add(std::move(asset));
                if (library_->stats().queued_uploads == 0) break;
                library_->update();
            }
        }
        // The lists by kind, after the library's changes of this frame (a
        // model let go above: its pointer gone, the lists built at once).
        if (streamer_ && library_) scene_lists_.refresh(*streamer_, *library_);
        parts.mark(UpdatePart::library);
        // OPENRTS_TEST_FLASHLIGHT=<s> (automated runs): on at that second.
        static const double flashlight_test = [] {
            // NOLINTNEXTLINE(concurrency-mt-unsafe): read once
            const char* text = std::getenv("OPENRTS_TEST_FLASHLIGHT");
            return text ? std::atof(text) : -1.0;
        }();
        static const auto started = std::chrono::steady_clock::now();
        static bool flashlight_tested = false;
        if (!flashlight_tested && flashlight_test >= 0.0
            && std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count() >= flashlight_test) {
            flashlight_tested = true;
            flashlight_ = true;
            std::cout << "[test] flashlight on" << std::endl;
        }
        if (input.flashlight) {
            flashlight_ = !flashlight_;
            if (train_) train_->say(flashlight_ ? tr("flashlight on") : tr("flashlight off"));
        }
        flashlight_forward_ = camera.forward();
        collect_lights(camera.eye(), clock.elapsed);
        if (experimental_ && input.signal_lamps) collect_signal_lamps(camera.eye(), input.light_on_ground);
        parts.mark(UpdatePart::lights);

        // The free camera is an external camera for sound activation; RTS
        // activates the world's sounds by ExternalCam in the cab too
        // (0x44AB7C: not the player's train). Heard from the engineer's room,
        // they pass its doors and windows (docs/sound.md).
        const float outside_gain = train_ ? train_->outside_gain() : 1.0f;
        if (world_sounds_ && audio_) {
            // Night as the night textures have it (the environment's sunset to sunrise).
            const auto night = sky_state_ ? std::optional<bool>(sky_state_->night) : std::nullopt;
            // The listener where the camera is this frame (the Doppler shift).
            audio_->set_listener(camera.eye(), camera.forward(), train_ ? train_->listener_velocity() : glm::vec3{0.0f});
            world_sounds_->update(clock.elapsed, camera.eye(), audio::SoundCamera::external, *audio_, outside_gain, night);
        }
        if (crossings_) {
            const auto trains = train_ ? train_->trains() : std::vector<const simulation::Train*>{};
            crossings_->set_commands(net_ && !net_->down() ? &net_->level_crossings() : nullptr);
            crossings_->update(clock.elapsed, streamer_->visible_instances(), scene_lists_.crossings(), trains, camera.eye(), audio_, outside_gain,
                               train_ ? &train_->speed_limits() : nullptr);
        }
        // OPENRTS_TEST_RETARDERS=<%> (automated runs): every retarder's
        // point set so at the start, each point's place on the track logged.
        if (static bool retarders_tested = false; !retarders_tested && track_ && track_->network().retarders()) {
            retarders_tested = true;
            // NOLINTNEXTLINE(concurrency-mt-unsafe): read once
            if (const char* text = std::getenv("OPENRTS_TEST_RETARDERS")) {
                if (auto* retarders = track_->network().retarders()) {
                    for (const auto& p : retarders->points()) {
                        retarders->set(p.retarder, p.index, static_cast<float>(std::atof(text)));
                        std::cout << "[test] retarder " << p.retarder << " point " << p.index << " node " << p.node << " offset " << p.offset
                                  << (p.placed ? "" : " (not placed)") << std::endl;
                    }
                }
            }
        }
        // The track retarders' sound (retarder_sounds.hpp).
        if (retarder_sounds_ && track_) {
            if (const auto* retarders = track_->network().retarders()) {
                const auto trains = train_ ? train_->trains() : std::vector<const simulation::Train*>{};
                retarder_sounds_->update(clock.elapsed, *retarders, trains, origin_, camera.eye(), audio_, outside_gain);
            }
        }
        // openRTS's couplers' jerks (coupler_sounds.hpp): taken every frame.
        if (train_) {
            std::vector<CouplerJerkSound> jerks;
            for (const auto& jerk : train_->take_coupler_jerks()) jerks.push_back({.at = jerk.at, .speed = jerk.speed});
            if (!coupler_sounds_) coupler_sounds_ = std::make_unique<CouplerSounds>(content_.vfs());
            coupler_sounds_->update(clock.elapsed, jerks, camera.eye(), audio_, outside_gain);
        }
        if (roads_ && effects_.traffic) roads_->update(clock.elapsed, streamer_->visible_instances(), scene_lists_.spawners(), crossings_.get(), *library_);
        if (people_) people_->update(*library_);
        if (figures_) figures_->begin(clock.elapsed);
        if (platform_people_)
            platform_people_->update(renderer::route_position(last_eye_, origin_),
                                     static_cast<PeopleAmount>(platform_people_shown(platform_people_setting(), experimental_)));
        if (cargo_) cargo_->set_works(works_.stocks());
        if (cargo_ && train_) cargo_->update(clock.elapsed + static_cast<float>(time_ahead_), streamer_->visible_instances(), scene_lists_.pickups(), *library_, *train_, camera.eye(), audio_, outside_gain);
        parts.mark(UpdatePart::world);
        refresh_wind();
        if (precipitation_ || smoke_) {
            // The light on a surface facing up, as RTS's prec / smoke shaders take it.
            const auto& lighting = environment().lighting;
            const float factor = std::clamp(-lighting.sun_direction.y * 2.0f, 0.0f, 1.0f);
            const glm::vec4 light{glm::max(glm::max(lighting.sun_ambient, lighting.sun_diffuse * factor), glm::vec4{0.0f}) + lighting.flash};
            const glm::vec4 opaque{glm::vec3{light}, 1.0f};
            if (precipitation_) {
                const auto forward = camera.forward();
                glm::vec3 right{forward.z, 0.0f, -forward.x};
                right = glm::length(right) > 1e-4f ? glm::normalize(right) : glm::vec3{1.0f, 0.0f, 0.0f};
                // Under a thunderstorm heavier; the dynamic weather's by its amount.
                const float amount = weather_precipitation();
                precipitation_->set_room(train_ ? train_->light_shaft_room() : std::nullopt);
                precipitation_->set_ground([this](const float x, const float z) {
                    return train_ ? train_->ground_at({x, 0.0f, z}) : std::optional<float>{};
                });
                precipitation_->set_lamps(lighting.light_rings.all, camera.eye(), input.lamp_strength);
                // The air round the eye: the cars it flows round, the snow
                // thrown up from under them (instead of the puffs below).
                if (precipitation_->air_on()) {
                    std::vector<renderer::SnowDustEmitter> dust;
                    if (train_) train_->snow_dust_emitters(dust, snow_cover_, effects_.snow_dust, camera.eye());
                    precipitation_->set_air(snow_cover_, moving_cars(), std::move(dust),
                                            renderer::snow_dust_rate * (effects_.snow_dust >= 2 ? 1.0f : 0.5f));
                } else {
                    precipitation_->set_air(snow_cover_, {}, {}, renderer::snow_dust_rate);
                }
                precipitation_->update(clock.elapsed, camera.eye(), right, effects_.precipitation ? amount : 0.0f, opaque);
            }
            if (smoke_) {
                exhausts_.clear();
                if (train_ && effects_.smoke) train_->collect_exhausts(exhausts_, camera.eye(), culling_ ? draw_distance_now() : 0.0f);
                smoke_->update(clock.elapsed, exhausts_, opaque);
            }
            // The lying snow blown up from under the wheels.
            if (snow_dust_) {
                exhausts_.clear();
                // With the air round the eye its own grains instead (PrecipitationView).
                if (train_ && !(precipitation_ && precipitation_->air_on()))
                    train_->collect_snow_dust(exhausts_, snow_cover_, effects_.snow_dust, camera.eye());
                snow_dust_->update(clock.elapsed, exhausts_, opaque);
            }
        }
        // The snow lying on the models (their materials' snow maps): it
        // gathers in a snowfall (some 4 minutes to all of it), stays in
        // winter, goes in some 10 minutes otherwise. In winter it is there
        // from the start.
        {
            const bool snowing = precipitation_ && precipitation_->drops() > 0 && precipitation_->snow();
            const bool winter = clock.season == renderer::rts::Season::winter;
            const float target = snowing ? 1.0f : winter ? 0.8f : 0.0f;
            // From the start, and when the season is changed: at once.
            if (!snow_cover_started_ || winter != snow_cover_winter_) {
                snow_cover_started_ = true;
                snow_cover_winter_ = winter;
                snow_cover_ = winter ? target : 0.0f;
            }
            const float rate = target > snow_cover_ ? 1.0f / 240.0f : 1.0f / 600.0f;
            snow_cover_ += std::clamp(target - snow_cover_, -rate * clock.elapsed, rate * clock.elapsed);
        }
        // The rain's clock (raindrops on the glass): when it began.
        rain_clock_ += clock.elapsed;
        {
            const bool raining = precipitation_ && precipitation_->drops() > 0;
            if (raining && !was_raining_) rain_since_ = rain_clock_;
            was_raining_ = raining;
        }
        update_weather_sound(clock.elapsed, camera.eye(), outside_gain);
        // The thunder of the strikes seen (update_lightning), as it comes.
        if (thunder_) thunder_->update(clock.time_of_day_exact, outside_gain, audio_);
        update_loading();
        parts.mark(UpdatePart::effects);
    }

    // The loading screen's end: the train on the track with its start view,
    // its shapes (and the cab, for a start in it), the world tiles around
    // the camera with their models on the GPU, the terrain with its
    // textures; all of it for a few frames running (a tile asks for its
    // ground textures when first drawn). Given up after loading_limit.
    void update_loading() {
        if (loading_.done) return;
        TrainView::Loading train;
        if (train_) train = train_->loading();
        const auto streamed = streamer_->stats();
        const auto library = library_->stats();
        std::size_t world = streamed.waiting_tiles + streamed.pending_model_assets + streamed.ready_model_assets
            + library.queued_uploads + (library.reloading ? 1 : 0);
        if (terrain_) world += terrain_->pending_jobs() + terrain_->pending_textures();
        const std::size_t pending = train.pending + world;
        loading_.stage = !train.settled ? "Loading the train" : train.cab && train.pending > 0 ? "Loading the cab" : "Loading the route";
        // The train put on the track is the first tenth; the rest by what is
        // left to load against the most there was.
        if (train.settled) {
            loading_peak_ = (std::max)(loading_peak_, pending);
            const float share = loading_peak_ ? 1.0f - static_cast<float>(pending) / static_cast<float>(loading_peak_) : 1.0f;
            loading_.progress = (std::max)(loading_.progress, 0.1f + 0.9f * share);
        }
        loading_quiet_ = train.settled && pending == 0 ? loading_quiet_ + 1 : 0;
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - loading_since_).count();
        const std::size_t models_waiting = streamed.pending_model_assets + streamed.ready_model_assets;
        const std::size_t ground_waiting = terrain_ ? terrain_->pending_jobs() + terrain_->pending_textures() : std::size_t{0};
        const char* settled_word = train.settled ? tr("yes") : tr("no");
        if (seconds >= loading_report_ + 5.0) {
            // What the start still waits for, every 5 s (a slow start's log).
            loading_report_ = seconds;
            std::cout << trf("loading: %d s, train settled %s, %zu of its shapes; tiles %zu, models %zu, uploads %zu, terrain %zu",
                             static_cast<int>(seconds), settled_word, train.pending, streamed.waiting_tiles, models_waiting,
                             library.queued_uploads, ground_waiting)
                      << std::endl;
        }
        if (loading_quiet_ < 5 && seconds < loading_limit) return;
        loading_.done = true;
        loading_.hold_time = false;
        loading_.progress = 1.0f;
        // Given up with the world still coming in: the loaders keep the
        // loading's slots till it is in (load_caught_up).
        if (loading_quiet_ < 5 && needed_behind() > load_behind_floor) {
            load_catching_up_ = true;
            load_behind_since_ = std::chrono::steady_clock::now();
        }
        if (loading_quiet_ >= 5) {
            std::cout << trf("loading: done in %.1f s", seconds) << std::endl;
        } else {
            std::cout << trf("loading: given up after %g s, %zu still loading (train settled %s, %zu of its shapes; tiles %zu, models %zu, "
                             "uploads %zu, terrain %zu)",
                             seconds, pending, settled_word, train.pending, streamed.waiting_tiles, models_waiting, library.queued_uploads,
                             ground_waiting)
                      << std::endl;
        }
    }

    [[nodiscard]] SceneEnvironment environment() const override {
        if (!sky_state_) return {};
        // The sky's fog block is shared by every RTS shader (terrain, shapes).
        auto lighting = sky_state_->lighting;
        lighting.flash = flash_light_;
        lighting.light_rings = light_rings_;
        if (train_) lighting.interior_lights = train_->interior_lights();
        if (train_) lighting.portals = train_->portals();
        if (train_) {
            if (const auto room = train_->light_shaft_room()) lighting.room = renderer::ModelRoom{room->to_room, room->lower, room->upper};
            // Raindrops on its glass while it rains, snowflakes while it
            // snows; in winter also the ice the cab's heating keeps off.
            const bool precipitation_drawn = effects_.precipitation && precipitation_ && precipitation_->drops() > 0;
            if (lighting.room && effects_.rain_glass &&
                (precipitation_drawn || last_clock_.season == renderer::rts::Season::winter)) {
                const float amount = precipitation_drawn ? weather_precipitation() * 0.6f : 0.0f;
                // Once a frame: environment() is asked several times a
                // frame, and the wipers' sweep is costly (testers: 10 FPS).
                if (!rain_cached_ || rain_cached_clock_ != rain_clock_ || rain_cached_amount_ != amount) {
                    rain_cached_value_ = train_->rain_glass(amount, rain_clock_, rain_since_);
                    rain_cached_clock_ = rain_clock_;
                    rain_cached_amount_ = amount;
                    rain_cached_ = true;
                }
                lighting.rain = rain_cached_value_;
                if (lighting.rain) lighting.rain->snow = precipitation_->snow();
            }
        }
        lighting.snow_cover = effects_.precipitation && effects_.body_snow ? snow_cover_ : 0.0f;
        lighting.fog_colour = sky_state_->fog_colour;
        lighting.fog_start = sky_state_->fog_start;
        lighting.fog_end = sky_state_->fog_end;
        glm::vec4 clear{glm::vec3{sky_state_->clear_colour}, 1.0f};
        if (native_sky_on()) {
            // The land fogs into openRTS's sky's horizon behind it (FogRing;
            // RTS's fog strength kept: its colour's alpha). RTS's fog ends at
            // its dome's edge (Novokuznetsk: 2000 m), the land beyond the dome
            // hidden; without the dome only the land's end is to hide, the
            // terrain's loaded tiles round the eye.
            lighting.fog_colour = glm::vec4{native_sky_->horizon_colour(), lighting.fog_colour.w};
            lighting.fog_ring = native_sky_->fog_ring();
            lighting.mist = mist_;
            lighting.wet = wet_;
            lighting.wet_ground = wet_.any() ? ground_mist_map_ : nullptr;
            lighting.fog_end = land_end;
            lighting.fog_start = 0.4f * land_end;
            // Black under the sky: it adds itself over the moon drawn first.
            clear = glm::vec4{0.0f, 0.0f, 0.0f, 1.0f};
            // The player's air (renderer::atmosphere(), not the Earth's): the
            // environment's sun and sky colours as they come through it
            // (linear tints, the colours display encoded).
            if (const auto sun = native_sky_->sun_tint(), sky = native_sky_->sky_tint(); sun != glm::vec3{1.0f} || sky != glm::vec3{1.0f}) {
                const auto encoded = [](const glm::vec3& tint) { return glm::pow(glm::max(tint, glm::vec3{0.0f}), glm::vec3{1.0f / 2.2f}); };
                lighting.sun_diffuse = glm::vec4{glm::vec3{lighting.sun_diffuse} * encoded(sun), lighting.sun_diffuse.w};
                lighting.sun_ambient = glm::vec4{glm::vec3{lighting.sun_ambient} * encoded(sky), lighting.sun_ambient.w};
            }
        }
        // A light fog while it rains or snows (openRTS): the farther land
        // greyed, the nearer the heavier it falls.
        if (effects_.fog && effects_.precipitation && precipitation_ && precipitation_->drops() > 0) {
            // Past a downpour's the fog closes in fast: a blizzard's (3) some 70 m.
            const float amount = weather_precipitation();
            const float beyond = (std::max)(amount - 2.0f, 0.0f);
            // The player's reach (testers 2026-11-29: farther in snow), x0.5 .. x4.
            const float end = effects_.fog_reach * (precipitation_->snow() ? 2200.0f : 3500.0f) / (1.0f + 1.5f * amount + 25.0f * beyond * beyond);
            if (lighting.fog_end > end) {
                lighting.fog_end = end;
                lighting.fog_start = (std::min)(lighting.fog_start, 0.05f * end);
            }
            // A blizzard at night: the snow in the air a dim grey, not the
            // night's black (the lamps' light it scatters).
            if (beyond > 0.0f) {
                const float grey = 0.09f * (std::min)(beyond, 1.0f);
                lighting.fog_colour = glm::max(lighting.fog_colour, glm::vec4{grey, grey, grey * 1.05f, lighting.fog_colour.w});
            }
        }
        return {
            .lighting = std::move(lighting),
            .clear_colour = clear,
            .time_of_day_applies = true,
            .cloud_shadow = native_sky_on() ? native_sky_->cloud_shadow() : renderer::CloudShadow{},
            .sky_probe = sky_renderer_ ? sky_renderer_->reflection_probe() : nullptr,
            .sky_openness = sky_light_open_,
        };
    }

    // Sky first (no depth test), then terrain; models follow. The new
    // renderer's terrain after the solid models (draw_after_solids), unless a
    // see-through water layer lies on it.
    void draw_background(const WGPURenderPassEncoder pass, const FrameView& frame) override {
        // openRTS's own sky is drawn after the opaque objects instead
        // (draw_before_translucent), where only the sky is left; the RTS
        // moon goes first, on the far plane, the clouds then over it.
        // (The marks: the main pass's split, GpuPassTimer's groups.)
        renderer::gpu_group_mark(pass, renderer::GpuGroup::sky);
        if (sky_renderer_ && sky_state_) {
            if (native_sky_on()) {
                sky_renderer_->render_satellites(pass, frame.projection, frame.view, *sky_state_, 0);
            } else {
                sky_renderer_->render(pass, frame.projection, frame.view, *sky_state_);
            }
        }
        terrain_after_solids_ =
            experimental_ && renderer::ground_after_models() && terrain_ && !terrain_->lays_clear_water(frame.projection * frame.view);
        if (!terrain_after_solids_) draw_terrain(pass, frame);
    }

    void draw_after_solids(const WGPURenderPassEncoder pass, const FrameView& frame) override {
        if (std::exchange(terrain_after_solids_, false)) draw_terrain(pass, frame);
    }

    void draw_terrain(const WGPURenderPassEncoder pass, const FrameView& frame) {
        if (!terrain_) return;
        renderer::gpu_group_mark(pass, renderer::GpuGroup::terrain);
        terrain_->set_sky_probe(sky_renderer_ ? sky_renderer_->reflection_probe() : nullptr);
        terrain_->render(pass, frame.projection * frame.view, environment().lighting, frame.effects);
    }

    void draw_depth(const WGPURenderPassEncoder pass, const std::uint32_t slot, const glm::mat4& view_projection,
                    const renderer::DepthPassKind kind) override {
        if (terrain_) terrain_->render_depth(pass, slot, view_projection, kind);
    }

    void prepare_depth() override {
        if (terrain_) terrain_->prepare_depth();
    }

    void draw_cover(const WGPUCommandEncoder encoder, const std::function<void(WGPURenderPassEncoder, const glm::mat4&)>& draw) override {
        if (precipitation_) precipitation_->draw_cover(encoder, draw);
    }

    // Not drawn as the renderer keeps it: still_'s special ones.
    [[nodiscard]] bool moves_or_hides(const renderer::StreamedInstance& instance) const {
        using Kind = formats::WorldObjectKind;
        return instance.kind == Kind::signal || instance.kind == Kind::level_crossing || (instance.static_flags & renderer::rts::static_flag_animate) != 0
               || (track_ && track_->is_switch(instance));
    }

    // A world object that moves, is posed or has parts hidden (still_'s
    // special ones; every one while the cranes work).
    void submit_special(ModelRenderer& renderer, const std::size_t k, renderer::RenderModel* const model) {
        const auto& instance = streamer_->visible_instances()[k];
        // Switch shapes follow their junction; other shapes stay at rest.
        // Switch blades and crossing gates move: the sun's shadow cache
        // draws them every frame.
        if (const auto blade = track_ ? track_->switch_frame(instance) : std::nullopt) {
            renderer.set_moving(true);
            renderer.submit(*model, instance.transform, *blade);
            renderer.set_moving(false);
        } else if (const auto gates = crossings_ ? crossings_->adjustments(instance, *library_) : std::nullopt) {
            renderer.set_moving(true);
            renderer.submit(*model, instance.transform, *gates);
            renderer.set_moving(false);
        } else if (const auto crane = cargo_ ? cargo_->adjustments(instance, *library_) : std::nullopt) {
            renderer.set_moving(true);
            renderer.submit(*model, instance.transform, *crane);
            renderer.set_moving(false);
        } else if (const auto hidden = signals_ ? signals_->hidden_parts(instance, *model)
                                                : std::span<const renderer::NodeAdjustment>{};
                   !hidden.empty()) {
            renderer.submit(*model, instance.transform, hidden);
        } else if (const auto looped = (instance.static_flags & renderer::rts::static_flag_animate) != 0 ? model->animation()
                                                                                                     : renderer::ModelAnimationInfo{};
                   looped.frame_count > 0) {
            // The Animate flag: its animation looped by the game's clock
            // (stopped with it), at its frame rate. The crossings' lights
            // stood dark (testers 2026-12-03). One of a single frame
            // stands at it: Pavlovsk's gates (a Static rm_vorota2_2.s)
            // swung by themselves in front of a standing train (testers
            // 2026-12-27).
            const float at = renderer::rts::looped_frame(looped.frame_count, looped.frame_rate, last_clock_.time_of_day_exact);
            renderer.set_moving(looped.frame_count > 1);
            renderer.submit(*model, instance.transform, at);
            renderer.set_moving(false);
        } else {
            renderer.submit_still(k);
            return;
        }
        renderer.set_world_object(instance.static_flags, instance.kind == formats::WorldObjectKind::transfer);
        // Its tag, as the still objects' (ModelRenderer::set_still).
        renderer.set_owner(k + 1);
        if (instance.kind == formats::WorldObjectKind::forest) renderer.set_forest(true);
    }

    void show_side_mirrors(const bool on) override {
        if (train_) train_->show_side_mirrors(on);
    }

    [[nodiscard]] std::vector<renderer::MirrorGlass> side_mirrors(const glm::vec3& eye, const float distance) override {
        return train_ && library_ ? train_->side_mirrors(*library_, eye, distance) : std::vector<renderer::MirrorGlass>{};
    }

    // What stands in the world, the people on the platforms, the trains and
    // the road traffic. Not the mods' objects nor the other players' figures:
    // theirs is stepped by being drawn.
    void submit_mirror(ModelRenderer& renderer, const FrameView& frame, const std::uint64_t id, const float draw_distance) override {
        OPENRTS_ZONE("scene: submit a side mirror");
        if (terrain_) terrain_->set_shading_path(renderer.shading_path());
        const auto frustum = renderer::Frustum::from_view_projection(frame.projection * frame.view);
        const float distance = (std::min)(draw_distance, draw_distance_now());
        renderer.set_cover(false);
        still_.refresh(*streamer_, origin_, *library_, renderer, [this](const renderer::StreamedInstance& instance) { return moves_or_hides(instance); });
        const auto& spheres = still_.spheres();
        renderer::cull_spheres(spheres, frustum, frame.eye, distance, 0.0f, mirror_seen_);
        // How far one of a metre's radius is four pixels of the image.
        const float small = 0.25f * std::fabs(frame.projection[1][1]) * frame.viewport_height;
        const bool cranes = cargo_ && cargo_->cranes_work();
        for (const auto [k, in_view] : mirror_seen_) {
            auto* model = in_view ? still_.model(k) : nullptr;
            if (!model || glm::distance(glm::vec3{spheres.x[k], spheres.y[k], spheres.z[k]}, frame.eye) > small * spheres.radius[k]) continue;
            if (still_.special(k) || cranes) submit_special(renderer, k, model);
            else renderer.submit_still(k);
        }
        if (platform_people_) platform_people_->submit(last_clock_.season, origin_, renderer, *library_, &frustum, frame.eye, frame.pool, false);
        if (train_) {
            renderer.set_train(true);
            train_->submit(renderer, *library_, {.frustum = &frustum, .eye = frame.eye, .draw_distance = draw_distance_now(), .mirror = id});
            renderer.set_train(false);
        }
        if (roads_ && effects_.traffic) roads_->submit(renderer, *library_, &frustum, frame.eye, distance);
    }

    // The main pass's order (draw_background .. draw_after_translucent),
    // without what a mirror does not need: the lines, the grass, the smoke,
    // the rain, the probes.
    void draw_mirror(const WGPURenderPassEncoder pass, ModelRenderer& renderer, const FrameView& frame) override {
        const bool experimental = renderer.shading_path() == renderer::ShadingPath::experimental;
        const bool own_sky = native_sky_on();
        if (sky_renderer_ && sky_state_) {
            if (own_sky) sky_renderer_->render_satellites(pass, frame.projection, frame.view, *sky_state_, 0);
            else sky_renderer_->render(pass, frame.projection, frame.view, *sky_state_);
        }
        const auto ground = [&] {
            if (!terrain_) return;
            terrain_->set_sky_probe(sky_renderer_ ? sky_renderer_->reflection_probe() : nullptr);
            terrain_->render(pass, frame.projection * frame.view, environment().lighting, frame.effects, false);
        };
        const bool after = experimental && renderer::ground_after_models();
        if (!after) ground();
        renderer.render(
            pass,
            [&] {
                if (own_sky) native_sky_->render_second(pass, frame.projection, frame.view);
                if (terrain_) terrain_->render_water(pass);
            },
            [&] {
                const auto blend = experimental ? renderer::GlowBlend::added : renderer::GlowBlend::over;
                if (signals_) signals_->draw_lights(pass, frame, frame.viewport_height, blend);
                draw_train_glows(pass, frame, blend);
            },
            after ? std::function<void()>(ground) : std::function<void()>{});
    }

    void submit(ModelRenderer& renderer, const FrameView& frame) override {
        OPENRTS_ZONE("scene: submit");
        // The terrain draws by the models' path, in this frame's main pass already.
        if (terrain_) terrain_->set_shading_path(renderer.shading_path());
        experimental_ = renderer.shading_path() == renderer::ShadingPath::experimental;
        last_view_projection_ = frame.steady_projection.value_or(frame.projection) * frame.view;
        last_eye_ = frame.eye;
        {
            // The angle and aspect the scene is drawn with, from its projection.
            const auto& p = frame.steady_projection.value_or(frame.projection);
            inspector_.set_camera(frame.view, 2.0f * std::atan(1.0f / p[1][1]), p[1][1] / p[0][0]);
        }
        last_viewport_height_ = frame.viewport_height;
        last_vertical_fov_ = frame.vertical_fov;
        const auto frustum = renderer::Frustum::from_view_projection(frame.projection * frame.view);
        // The snow's shelters drawn from above this frame (draw_cover): the
        // still world round the eye wanted then, out of view too.
        const bool cover = precipitation_ && precipitation_->cover_wanted();
        renderer.set_cover(cover || frame.cover_range > 0.0f);
        const float caster_range = (std::max)({frame.shadow_range, frame.cover_range, cover ? precipitation_->cover_range() : 0.0f});

        drawn_instances_ = 0;
        const auto& visible = streamer_->visible_instances();
        still_.refresh(*streamer_, origin_, *library_, renderer, [this](const renderer::StreamedInstance& instance) { return moves_or_hides(instance); });
        update_grass_blockers(frame.eye);
        // Those in view, and with `caster_range` those out of it but near:
        // they may still cast a shadow into it.
        if (culling_) {
            renderer::cull_spheres(still_.spheres(), frustum, frame.eye, draw_distance_now(), caster_range, seen_);
        } else {
            seen_.resize(visible.size());
            for (std::size_t k = 0; k < visible.size(); ++k) seen_[k] = {static_cast<std::uint32_t>(k), true};
        }
        const bool cranes = cargo_ && cargo_->cranes_work();
        for (const auto [k, in_view] : seen_) {
            if (!in_view) {
                renderer.submit_still(k, true);
                continue;
            }
            auto* model = still_.model(k);
            if (!model) continue;
            ++drawn_instances_;
            // Nearly all are at rest and whole, as the renderer keeps them.
            if (!still_.special(k) && !cranes) {
                renderer.submit_still(k);
                continue;
            }
            submit_special(renderer, k, model);
        }
        if (platform_people_)
            platform_people_->submit(last_clock_.season, origin_, renderer, *library_, culling_ ? &frustum : nullptr, frame.eye, frame.pool);
        // Trains and road traffic move (the sun's shadow cache).
        renderer.set_moving(true);
        if (train_) {
            renderer.set_train(true);
            train_->submit(renderer, *library_,
                           {.frustum = culling_ ? &frustum : nullptr, .eye = frame.eye, .draw_distance = culling_ ? draw_distance_now() : 0.0f,
                            .shadow_range = frame.shadow_range});
            renderer.set_train(false);
        }
        if (cargo_) cargo_->submit(renderer, *library_);
        if (stores_ && !stores_->empty())
            stores_->submit(renderer, *library_, [this](const glm::vec3& at) { return train_ ? train_->ground_at(at) : std::nullopt; },
                            culling_ ? &frustum : nullptr, frame.eye, culling_ ? draw_distance_now() : 0.0f);
        if (mod_objects_) {
            if (auto* displays = displays_.get())
                mod_objects_->set_screens([displays](const std::uint64_t object, const renderer::RenderModel& model, renderer::ModelRenderer& r,
                                                     std::vector<renderer::TextureOverride>& out) { displays->mod_object_overrides(object, model, r, out); });
            else
                mod_objects_->set_screens(nullptr);
            mod_objects_->submit(renderer, *library_, origin_, culling_ ? &frustum : nullptr, frame.eye, culling_ ? draw_distance_now() : 0.0f, frame.pool);
        }
        // The other players of a network game, on foot and in the cabs.
        if (net_ && player_figures_)
            player_figures_->submit(*net_, train_.get(), origin_, last_clock_.season == renderer::rts::Season::winter, renderer, *library_,
                                    culling_ ? &frustum : nullptr, frame.eye, frame.pool);
        if (roads_ && effects_.traffic) roads_->submit(renderer, *library_, culling_ ? &frustum : nullptr, frame.eye, culling_ ? draw_distance_now() : 0.0f);
        renderer.set_moving(false);
        // The lists as the visible instances are now (an editor's change
        // since the update makes them again).
        if (streamer_ && library_) scene_lists_.refresh(*streamer_, *library_);
        if (signals_) signals_->collect_lights(streamer_->visible_instances(), scene_lists_.signals(), *library_, frame.eye, draw_distance_now(), frame.view_zoom);
    }

    [[nodiscard]] std::optional<formats::RoutePosition> origin() const override { return origin_; }
    void set_route_geo(const formats::RouteGeo& geo) override { geo_ = geo; }

    // Signal and train light glows where RTS draws its lights (0x408574):
    // after every object of passes -2..2, the glass included, and before the
    // cab (pass 3), without writing depth. RTS lays them over by their alpha;
    // the experimental path adds them (emissive, HDR).
    bool draw_reactive_mask(const WGPURenderPassEncoder pass) override {
        return precipitation_ && precipitation_->render_mask(pass);
    }

    void set_precipitation_late(const bool late) override { precipitation_late_ = late; }

    void set_screens_late(const bool late) override { screens_late_ = late; }

    bool draw_screens_late(const WGPURenderPassEncoder pass, const FrameView& frame, const bool last = true) override {
        if (!screens_late_ || !screens_ || !train_ || !screen_work()) return false;
        if (!screens_set_) set_screens();
        screens_->render(pass, frame.projection * frame.view, frame.eye, true);
        if (last) screens_set_ = false;
        return true;
    }

    bool draw_precipitation_late(const WGPURenderPassEncoder pass, const FrameView& frame) override {
        if (!precipitation_late_ || !precipitation_ || !precipitation_->own_particles()) return false;
        precipitation_->set_cars(moving_cars());
        precipitation_->render(pass, frame.projection, frame.view, frame.viewport_height, true, precipitation_effects(frame));
        return true;
    }

    // The experimental path's effects for the rain and snow (lit as the
    // surfaces are, in its linear frame); none: RTS's look.
    [[nodiscard]] WGPUBindGroup precipitation_effects(const FrameView& frame) const {
        return experimental_ && renderer::frame_linear() ? frame.effects : nullptr;
    }

    void draw_after_translucent(const WGPURenderPassEncoder pass, const FrameView& frame) override {
        // Rain or snow, then the smoke (RTS 0x408574: the precipitation in
        // the object passes, the smoke after them).
        // The smoke and the snow from the wheels first, the falling snow over
        // them (else the flakes were lost in a cloud behind them).
        renderer::gpu_group_mark(pass, renderer::GpuGroup::transparent);
        if (smoke_) smoke_->render(pass, frame.projection, frame.view, frame.viewport_height);
        if (snow_dust_) snow_dust_->render(pass, frame.projection, frame.view, frame.viewport_height);
        if (precipitation_ && !(precipitation_late_ && precipitation_->own_particles())) {
            // The cars as this frame drew them (set_air's are the last frame's).
            precipitation_->set_cars(moving_cars());
            precipitation_->render(pass, frame.projection, frame.view, frame.viewport_height, false, precipitation_effects(frame));
        }
        const auto blend = experimental_ ? renderer::GlowBlend::added : renderer::GlowBlend::over;
        if (signals_) signals_->draw_lights(pass, frame, frame.viewport_height, blend);
        draw_train_glows(pass, frame, blend);
    }

    void draw_train_glows(const WGPURenderPassEncoder pass, const FrameView& frame, const renderer::GlowBlend blend) {
        if (!train_glows_ || !train_ || train_->light_glows().empty()) return;
        std::vector<renderer::GlowSprite> sprites;
        for (const auto& glow : train_->light_glows()) {
            auto sprite = glow.sprite;
            sprite.texture = glow.texture.empty() ? 0u : glow_texture(glow.texture);
            sprites.push_back(sprite);
        }
        train_glows_->set_sprites(std::move(sprites));
        train_glows_->render(pass, frame.projection, frame.view, frame.viewport_height, blend);
    }

    // The bloom's lights: the signals' and the train's glows as drawn (a
    // scenery lamp blooms by its bulb's texture: its light's Position is
    // where it lights from, often away from the bulb).
    void draw_bloom_sources(const WGPURenderPassEncoder pass, const FrameView& frame) override {
        if (!experimental_) return;
        if (lightning_ && !lightning_->empty())
            lightning_->render_bloom(pass, frame.projection * frame.view, {frame.viewport_height * frame.aspect, frame.viewport_height});
        if (arc_threads_ && !arc_threads_->empty())
            arc_threads_->render_bloom(pass, frame.projection * frame.view, {frame.viewport_height * frame.aspect, frame.viewport_height});
        if (signals_) signals_->draw_bloom(pass, frame, frame.viewport_height);
        if (train_glows_ && train_ && !train_->light_glows().empty())
            train_glows_->render_bloom(pass, frame.projection, frame.view, frame.viewport_height);
    }

    // The track lines, the helper lines and the labels' occlusion tests:
    // after the solid models, before the glass (which writes depth: anything
    // drawn after it vanished behind the windows).
    void draw_before_translucent(const WGPURenderPassEncoder pass, const FrameView& frame) override {
        // openRTS's own sky where the opaque objects left the far plane
        // (over the RTS moon, drawn there first); then the openRTS water over
        // the opaque models (what stands in it shows through), before the
        // translucent ones.
        renderer::gpu_group_mark(pass, renderer::GpuGroup::sky);
        if (native_sky_on()) native_sky_->render(pass, frame.projection, frame.view, renderer::NativeSky::frame_slot);
        // Lightning over the sky, behind whatever stands in front of it.
        if (lightning_ && !lightning_->empty())
            lightning_->render(pass, frame.projection * frame.view, {frame.viewport_height * frame.aspect, frame.viewport_height});
        if (arc_threads_ && train_) {
            arc_threads_->set_strips(train_->arc_strips());
            if (!arc_threads_->empty())
                arc_threads_->render(pass, frame.projection * frame.view, {frame.viewport_height * frame.aspect, frame.viewport_height});
        }
        if (terrain_) {
            renderer::gpu_group_mark(pass, renderer::GpuGroup::water);
            terrain_->render_water(pass);
        }
        renderer::gpu_group_mark(pass, renderer::GpuGroup::lines);
        if (signals_) signals_->draw(pass, frame, frame.viewport_height);
        if (track_) track_->draw(pass, frame.projection * frame.view, train_ && train_->placed() ? train_->head_position() : frame.eye);
        if (wide_lines_) {
            wide_lines_->render(pass, pending_lines_, frame.projection * frame.view,
                                {frame.viewport_height * frame.aspect, frame.viewport_height});
        }
        pending_lines_.clear();
        if (probe_) {
            // The labels' tests (draw_world_labels) and, under a storm, how
            // much of the view is sky: points on the far plane over the
            // whole view pass only where nothing is drawn in front.
            auto points = std::move(label_probe_points_);
            auto keys = std::move(label_probe_keys_);
            label_probe_points_.clear();
            label_probe_keys_.clear();
            std::size_t sky = 0;
            if (storm_) {
                for (int row = 0; row < sky_probe_rows; ++row) {
                    for (int column = 0; column < sky_probe_columns; ++column) {
                        if (points.size() >= renderer::OcclusionProbe::max_points) break;
                        const float x = -0.9f + 1.8f * (static_cast<float>(column) + 0.5f) / static_cast<float>(sky_probe_columns);
                        const float y = -0.8f + 1.75f * (static_cast<float>(row) + 0.5f) / static_cast<float>(sky_probe_rows);
                        points.push_back({.ndc = {x, y}, .depth = 0.0f});
                        ++sky;
                    }
                }
            }
            // The sky's openness round the eye for its light (PBR stage 2):
            // ways of the view above the horizon, each tested twice, 6 m out
            // (past the cab or salon round the eye: a way out through a
            // window) and on the far plane (the sky itself). Of the ways
            // out, the share that reach the sky; none out (looking down, at
            // a wall close by): the last answer kept.
            std::size_t sky_light_ways = 0;
            std::vector<std::uint8_t> sky_light_bins;
            if (renderer::frame_sky_light()) {
                const glm::mat4 to_world = glm::inverse(frame.projection * frame.view);
                const glm::vec4 out = frame.projection * glm::vec4{0.0f, 0.0f, -6.0f, 1.0f};
                const float out_depth = out.w != 0.0f ? out.z / out.w : 0.0f;
                for (int row = 0; row < sky_light_rows; ++row) {
                    for (int column = 0; column < sky_light_columns; ++column) {
                        if (points.size() + 2 > renderer::OcclusionProbe::max_points) break;
                        const float x = -0.92f + 1.84f * (static_cast<float>(column) + 0.5f) / static_cast<float>(sky_light_columns);
                        const float y = -0.9f + 1.85f * (static_cast<float>(row) + 0.5f) / static_cast<float>(sky_light_rows);
                        const glm::vec4 far = to_world * glm::vec4{x, y, 0.5f, 1.0f};
                        if (far.w == 0.0f) continue;
                        const glm::vec3 way = glm::normalize(glm::vec3{far} / far.w - frame.eye);
                        if (way.y < 0.05f) continue;
                        points.push_back({.ndc = {x, y}, .depth = out_depth});
                        points.push_back({.ndc = {x, y}, .depth = 0.0f});
                        ++sky_light_ways;
                        // Its bin: the azimuth in twelfths, the height in thirds of the way up.
                        const float turn = (std::atan2(way.z, way.x) + 3.14159265f) / 6.2831853f;
                        const int azimuth = std::clamp(static_cast<int>(turn * open_azimuths), 0, open_azimuths - 1);
                        const int height = way.y < 0.35f ? 0 : way.y < 0.7f ? 1 : 2;
                        sky_light_bins.push_back(static_cast<std::uint8_t>(height * open_azimuths + azimuth));
                    }
                }
            }
            ++probe_tag_;
            probe_->request(points, probe_tag_, {frame.viewport_height * frame.aspect, frame.viewport_height});
            if (!points.empty())
                probe_frames_.push_back({probe_tag_, std::move(keys), sky, sky_light_ways, std::move(sky_light_bins), frame.eye});
            while (probe_frames_.size() > 8) probe_frames_.pop_front();
            probe_->draw(pass);
        }
    }

    // The probe's newest answer: the labels hidden behind the scene, the sky's share of the view.
    void take_probe_results() {
        if (!probe_) return;
        std::uint64_t tag = 0;
        std::vector<bool> visible;
        if (!probe_->take(tag, visible)) return;
        while (!probe_frames_.empty() && probe_frames_.front().tag < tag) probe_frames_.pop_front();
        if (probe_frames_.empty() || probe_frames_.front().tag != tag) return;
        const auto& asked = probe_frames_.front();
        if (!asked.labels.empty()) {
            hidden_labels_.clear();
            for (std::size_t i = 0; i < asked.labels.size() && i < visible.size(); ++i) {
                if (!visible[i]) hidden_labels_.insert(asked.labels[i]);
            }
        }
        if (asked.sky > 0) {
            std::size_t open = 0;
            for (std::size_t i = asked.labels.size(); i < asked.labels.size() + asked.sky && i < visible.size(); ++i) open += visible[i] ? 1 : 0;
            // A quarter of the view's sky (a field, a cab's windows: less) lights it all.
            sky_open_seen_ = std::clamp(4.0f * static_cast<float>(open) / static_cast<float>(asked.sky), 0.0f, 1.0f);
        }
        if (asked.sky_light > 0) {
            // This answer's ways out by their bins: each bin seen now takes
            // its share reaching the sky.
            std::array<int, open_azimuths * open_heights> out{};
            std::array<int, open_azimuths * open_heights> open{};
            const std::size_t first = asked.labels.size() + asked.sky;
            for (std::size_t k = 0; k < asked.sky_light && k < asked.sky_light_bins.size(); ++k) {
                const std::size_t at = first + 2 * k;
                if (at + 1 >= visible.size()) break;
                if (!visible[at]) continue; // a wall within 6 m: says nothing of the sky
                const auto bin = asked.sky_light_bins[k];
                ++out[bin];
                open[bin] += visible[at + 1] ? 1 : 0;
            }
            for (std::size_t b = 0; b < open_bins_.size(); ++b) {
                if (out[b] == 0) continue;
                open_bins_[b] = {.known = true, .open = static_cast<float>(open[b]) / static_cast<float>(out[b]), .where = asked.eye};
            }
            // The bins' mean, weighing less those seen 30 m and more off.
            // Half the ways out reaching the sky (a street, a station): all
            // of its light; a twentieth or less (a tunnel): none here, the
            // renderer keeps the least its mouths let in
            // (SceneEffectSettings::sky_light_tunnel, a tenth by default).
            float sum = 0.0f, weight = 0.0f;
            int known = 0;
            for (const auto& bin : open_bins_) {
                if (!bin.known) continue;
                const float w = std::exp(-glm::distance(bin.where, asked.eye) / 30.0f);
                sum += w * bin.open;
                weight += w;
                ++known;
            }
            if (known >= 2 && weight > 1e-6f) {
                sky_light_seen_ = std::clamp(2.0f * sum / weight - 0.1f, 0.0f, 1.0f);
                enclosure_seen_ = std::clamp(1.0f - sum / weight, 0.0f, 1.0f);
            }
        }
        probe_frames_.pop_front();
    }

    // A thunderstorm's lightning (lightning.hpp): the strikes alight round
    // the eye, their light on the scene (every one by its distance, as much
    // as the sky round the eye is open: none deep in a tunnel), on the
    // clouds (the one most seen, kept between its strokes) and their
    // channels. None while the clock stands (a flash would stay lit) nor in a
    // time-lapse past 16 times.
    void update_lightning(const SceneClock& clock, const glm::vec3& eye, const glm::vec3& forward, const formats::RoutePosition& at) {
        flash_light_ = glm::vec4{0.0f};
        sky_flash_id_ = 0;
        sky_flash_ = 0.0f;
        std::vector<renderer::LightningStrip> strips;
        // The panel's test strike: taken now, kept only under a running storm.
        const auto test = renderer::lightning_test_request();
        renderer::lightning_test_request().reset();
        if (!storm_ || clock.time_speed <= 0.0f || clock.time_speed > 16.0f) {
            lightning_channels_.clear();
            test_strikes_.clear();
            if (lightning_) lightning_->set_strips({});
            return;
        }
        const glm::dvec2 eye_route{static_cast<double>(at.tile_x) * formats::route_tile_size + at.x,
                                   static_cast<double>(at.tile_z) * formats::route_tile_size + at.z};
        // The dynamic weather's storm strikes as often as it is strong.
        const float rate = renderer::lightning_rate() * (dynamic_weather_ ? std::clamp(weather_cycle().shown.storm, 0.0f, 1.0f) : 1.0f);
        auto strikes = renderer::lightning_strikes(eye_route, clock.time_of_day_exact, rate);
        if (test) {
            // Straight ahead along the ground (scene x, z are the route's).
            glm::dvec2 way{forward.x, forward.z};
            way = glm::length(way) > 1e-4 ? glm::normalize(way) : glm::dvec2{0.0, 1.0};
            ++test_strikes_made_;
            renderer::LightningStrike strike;
            strike.id = (0xF1ull << 56) | test_strikes_made_;
            strike.ground = eye_route + way * static_cast<double>(std::clamp(*test, 50.0f, renderer::lightning_radius));
            strike.start = clock.time_of_day_exact;
            strike.to_ground = true;
            strike.seed = static_cast<std::uint32_t>(test_strikes_made_ * 2654435761ull);
            strike.strength = 1.0f;
            test_strikes_.push_back(strike);
            std::cout << trf("lightning: a test strike %d m ahead", static_cast<int>(*test)) << std::endl;
        }
        std::erase_if(test_strikes_, [&clock](const renderer::LightningStrike& s) {
            const double age = clock.time_of_day_exact - s.start;
            return age < 0.0 || age >= renderer::lightning_duration;
        });
        strikes.insert(strikes.begin(), test_strikes_.begin(), test_strikes_.end());
        const float brightness = std::clamp(renderer::lightning_brightness(), 0.0f, 3.0f);
        // The clouds' base and top above sea (the last frame's).
        const float base = native_sky_on() ? native_sky_->cloud_base() : static_cast<float>(at.y) + 1200.0f;
        const float top = native_sky_on() ? native_sky_->cloud_top() : base + 2200.0f;
        // The scene's height of the base (its y: the route's less the origin's).
        const float scene_base = base - static_cast<float>(origin_.y);
        // The frame's encoding (gamma 2.2) of the flash's colour.
        const glm::vec3 encoded = glm::pow(renderer::lightning_colour, glm::vec3{1.0f / 2.2f});
        float land = 0.0f;
        float most_seen = 0.0f;
        std::unordered_set<std::uint64_t> alive;
        // The frame's span of the clock: each strike's brightest within it.
        const double span = std::clamp(static_cast<double>(clock.elapsed) * clock.time_speed, 0.0, 0.1);
        for (const auto& strike : strikes) {
            alive.insert(strike.id);
            const float light = renderer::lightning_flash_seen(strike, clock.time_of_day_exact - strike.start, span) * brightness;
            const glm::dvec2 offset = strike.ground - eye_route;
            const auto distance = static_cast<float>(glm::length(offset));
            // The land lit by the clouds round it: falling off over kilometres.
            const float near = 1.0f / (1.0f + (distance / 2500.0f) * (distance / 2500.0f));
            land += light * (strike.to_ground ? 1.0f : 0.6f) * near;
            const float seen = strike.strength / (1.0f + (distance / 4000.0f) * (distance / 4000.0f));
            if (seen > most_seen) {
                most_seen = seen;
                sky_flash_id_ = strike.id;
                sky_flash_ = light;
                // A strike to the ground lights the cloud's base; one within
                // the cloud, its middle.
                const float height = strike.to_ground ? base + 300.0f : base + 0.4f * (top - base);
                sky_flash_at_ = glm::vec3{static_cast<float>(offset.x), height, static_cast<float>(offset.y)};
            }
            // Its thunder: from the ground point (a strike to it), else from
            // the flash in the cloud; heard once, when its sound arrives.
            glm::vec3 foot{eye.x + static_cast<float>(offset.x), eye.y - 2.0f, eye.z + static_cast<float>(offset.y)};
            if (train_) {
                if (const auto ground = train_->ground_at(foot)) foot.y = *ground;
            }
            if (thunder_) {
                const float up = strike.to_ground ? 0.0f : (std::max)(scene_base - eye.y, 0.0f);
                thunder_->strike(strike, std::sqrt(distance * distance + up * up), foot + glm::vec3{0.0f, up, 0.0f});
            }
            if (!strike.to_ground || light <= 0.01f || !lightning_) continue;
            // Its channel from the ground there up into the cloud's base.
            auto& channel = lightning_channels_[strike.id];
            if (channel.empty()) channel = renderer::lightning_channel(strike, (std::max)(scene_base - foot.y + 250.0f, 300.0f));
            // Dimmed by the rain's haze over the way.
            const float core = light * 7.0f * std::exp(-distance / 6000.0f);
            for (const auto& piece : channel) {
                renderer::LightningStrip strip;
                strip.a = foot + piece.a;
                strip.b = foot + piece.b;
                strip.width = 1.5f * piece.width;
                strip.light_a = glm::vec4{encoded * (core * piece.brightness_a), 1.0f};
                strip.light_b = glm::vec4{encoded * (core * piece.brightness_b), 1.0f};
                strips.push_back(strip);
            }
        }
        std::erase_if(lightning_channels_, [&alive](const auto& entry) { return !alive.contains(entry.first); });
        flash_light_ = glm::vec4{encoded * ((std::min)(land, 1.5f) * 0.45f * sky_open_), 0.0f};
        // OPENRTS_LIGHTNING_TRACE: each strike as it begins, and its
        // brightest moment's light on the scene and the channel drawn.
        static const bool trace = [] {
#ifdef _WIN32
            char* value = nullptr;
            std::size_t size = 0;
            const bool set = _dupenv_s(&value, &size, "OPENRTS_LIGHTNING_TRACE") == 0 && value != nullptr;
            std::free(value);
            return set;
#else
            return std::getenv("OPENRTS_LIGHTNING_TRACE") != nullptr;
#endif
        }();
        if (trace) {
            for (const auto& strike : strikes) {
                const auto [entry, fresh] = lightning_traced_.try_emplace(strike.id, 0.0f, std::size_t{0});
                auto& seen = entry->second;
                const float light = renderer::lightning_flash_seen(strike, clock.time_of_day_exact - strike.start, span) * brightness;
                if (fresh) {
                    const auto distance = glm::length(strike.ground - eye_route);
                    std::cout << "lightning: strike " << (strike.id % 100000) << (strike.to_ground ? " to the ground" : " within the cloud")
                              << " " << static_cast<int>(distance) << " m away, strength " << strike.strength << std::endl;
                }
                if (light > seen.first) seen.first = light;
                seen.second = (std::max)(seen.second, strike.to_ground ? lightning_channels_[strike.id].size() : std::size_t{0});
            }
            for (auto it = lightning_traced_.begin(); it != lightning_traced_.end();) {
                if (alive.contains(it->first)) {
                    ++it;
                    continue;
                }
                std::cout << "lightning: strike " << (it->first % 100000) << " out: brightest " << it->second.first << ", "
                          << it->second.second << " pieces; the scene's flash now " << flash_light_.z << ", sky open " << sky_open_
                          << " (seen " << sky_open_seen_ << ")" << std::endl;
                it = lightning_traced_.erase(it);
            }
            if (flash_light_.z > lightning_traced_peak_) {
                lightning_traced_peak_ = flash_light_.z;
                std::cout << "lightning: the scene's flash up to " << flash_light_.z << " (sky open " << sky_open_ << ", strips "
                          << strips.size() << ")" << std::endl;
            }
        }
        if (lightning_) lightning_->set_strips(std::move(strips));
    }

    // The cab screens (КЛУБ, САУТ ...) after the whole cab, as RTS draws them
    // (0x408574 calls 0x46B668 after the object passes, depth writes off):
    // the cab is drawn last of the models (its pass 3), and its panel would
    // cover screens drawn before it.
    void draw_foreground(const WGPURenderPassEncoder pass, const FrameView& frame) override {
        renderer::gpu_group_mark(pass, renderer::GpuGroup::cab);
        draw_post_digits(pass, frame);
        // Over DLAA's or the temporal AA's output instead (draw_screens_late).
        if (screens_late_) return;
        if (screens_ && train_ && screen_work()) {
            // Not laid out before the pass (no before_main_pass this frame):
            // straight onto the panel.
            if (!screens_set_) set_screens();
            screens_->render(pass, frame.projection * frame.view, frame.eye);
        }
        screens_set_ = false;
    }

    // The numbers on the speed and kilometre posts near the eye, lit as the
    // scene (the sun's and the sky's light, a flash), never brighter.
    void draw_post_digits(const WGPURenderPassEncoder pass, const FrameView& frame) {
        if (!post_digits_ || !posts_ || !streamer_) return;
        if (library_) scene_lists_.refresh(*streamer_, *library_);
        const auto batches = posts_->collect(streamer_->visible_instances(), scene_lists_.posts(), frame.eye);
        if (batches.empty()) return;
        const std::uint32_t colour = scene_light_colour();
        std::vector<renderer::ScreenQuadVertex> vertices;
        std::vector<renderer::ScreenQuadDraw> draws;
        for (const auto& batch : batches) {
            const auto texture = post_texture(batch.texture);
            if (texture == 0 || batch.vertices.empty()) continue;
            draws.push_back({texture, true, static_cast<std::uint32_t>(vertices.size()), static_cast<std::uint32_t>(batch.vertices.size()), 0});
            for (const auto& v : batch.vertices) vertices.push_back({v.position, {v.u, v.v}, colour, {}});
        }
        if (draws.empty()) return;
        post_digits_->set(std::move(vertices), std::move(draws), {});
        post_digits_->render(pass, frame.projection * frame.view, frame.eye);
    }
    // The scene's light (the sun's and the sky's, a flash) as an RGBA8 tint,
    // never brighter than white: what lights the post digits and the trains'
    // displays that do not glow.
    [[nodiscard]] std::uint32_t scene_light_colour() {
        const auto& lighting = environment().lighting;
        const float factor = std::clamp(-lighting.sun_direction.y * 2.0f, 0.0f, 1.0f);
        const glm::vec3 light = glm::clamp(glm::vec3{glm::max(glm::max(lighting.sun_ambient, lighting.sun_diffuse * factor), glm::vec4{0.0f})
                                                     + lighting.flash},
                                           glm::vec3{0.0f}, glm::vec3{1.0f});
        const auto byte = [](const float v) { return static_cast<std::uint32_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
        return byte(light.r) | byte(light.g) << 8 | byte(light.b) << 16 | 0xFFu << 24;
    }
    // Cab screens or trains' displays on triangles to draw this frame.
    [[nodiscard]] bool screen_work() const {
        return train_ && (!train_->screen_batches().empty() || !train_->scene_displays().empty());
    }
    std::uint32_t post_texture(const core::VirtualPath& path) {
        if (const auto it = post_textures_.find(path.key()); it != post_textures_.end()) return it->second;
        std::uint32_t id = 0;
        const auto decoded = assets::load_texture_image(*content_.vfs(), path);
        if (decoded.ok()) {
            const auto& image = *decoded.image;
            id = post_digits_->add_texture({.width = image.width, .height = image.height, .pixels = &image.pixels, .mips = &image.mips});
        } else {
            std::cout << trf("speed post digits %s: %s", path.str().c_str(), decoded.error.c_str()) << '\n';
        }
        post_textures_.emplace(path.key(), id);
        return id;
    }

    // This frame's cab screens to the renderer: the supersampled ones blend
    // premultiplied textures (renderer::cab_screens_supersampled).
    void set_screens() {
        screens_set_ = true;
        const bool supersampled = renderer::cab_screens_supersampled();
        std::vector<renderer::ScreenQuadVertex> vertices;
        std::vector<renderer::ScreenQuadDraw> draws;
        std::vector<renderer::ScreenSurface> surfaces;
        for (const auto& batch : train_->screen_batches()) {
            const auto texture = batch.image ? screen_image(*batch.image, supersampled && batch.blend)
                                             : screen_texture(batch.texture, supersampled && batch.blend);
            if (texture == 0 || batch.vertices.empty()) continue;
            draws.push_back({texture, batch.blend, static_cast<std::uint32_t>(vertices.size()),
                             static_cast<std::uint32_t>(batch.vertices.size()), batch.screen});
            for (const auto& v : batch.vertices) vertices.push_back({v.position, v.uv, v.colour, v.local});
        }
        for (const auto& plane : train_->screen_planes()) {
            surfaces.push_back({plane.top_left, plane.top_right, plane.bottom_right, glm::length(plane.top_right - plane.top_left),
                                glm::length(plane.bottom_right - plane.top_right)});
        }
        screens_->set(std::move(vertices), std::move(draws), std::move(surfaces));
        // The trains' displays on planes of their own and on parts of their
        // images (docs/train-displays.md): after the screens, the same way;
        // those that do not glow in the scene's light.
        std::vector<renderer::ScreenImageVertex> image_vertices;
        std::vector<renderer::ScreenImageDraw> image_draws;
        const auto& displays = train_->scene_displays();
        const std::uint32_t lit = displays.empty() ? 0xFFFFFFFFu : scene_light_colour();
        for (const auto& display : displays) {
            if (!display.view || display.vertices.empty()) continue;
            image_draws.push_back({display.view, static_cast<std::uint32_t>(image_vertices.size()),
                                   static_cast<std::uint32_t>(display.vertices.size())});
            for (auto v : display.vertices) {
                if (!display.glow) v.colour = lit;
                image_vertices.push_back(v);
            }
        }
        screens_->set_images(std::move(image_vertices), std::move(image_draws));
    }
    bool screens_set_ = false; // set_screens() this frame

    [[nodiscard]] WGPUQuerySet occlusion_query_set() const override { return probe_ ? probe_->query_set() : nullptr; }
    [[nodiscard]] bool seated_in_cab() const override { return train_ && train_->seated_in_cab(); }
    [[nodiscard]] bool has_train_panel() const override { return true; }
    [[nodiscard]] bool has_track_control() const override { return track_control_ != nullptr; }
    void open_track_control() override {
        if (track_control_) track_control_->open();
    }
    void apply_brake_settings(const BrakeSettings& settings) override {
        if (train_) train_->take_brake_settings(settings);
    }
    void draw_train_panel() const override {
#ifdef OPENRTS_HAS_IMGUI
        if (train_) {
            train_->draw_panel();
        } else {
            ImGui::TextDisabled("%s", tr("No train yet."));
        }
#endif
    }

    // openRTS's own sky's clouds for this frame's view (half its size); the
    // cab screens' images (supersampled).
    void before_main_pass(const WGPUCommandEncoder encoder, const FrameView& frame) override {
        // Snow in the wind's eddies: the flakes moved before they are drawn;
        // the falling ones lit (the lit look).
        if (precipitation_) precipitation_->simulate(encoder, precipitation_effects(frame));
#ifdef OPENRTS_HAS_RMLUI
        // The trains' displays seen this frame, into their images (the
        // script mods' documents too, with no train).
        if (displays_) displays_->render(encoder);
#endif
        if (screens_ && train_ && screen_work()) {
            set_screens();
            screens_->prepare(encoder);
        }
        if (native_sky_on()) {
            native_sky_->render_clouds(encoder, frame.projection, frame.view, static_cast<std::uint32_t>(frame.viewport_width),
                                       static_cast<std::uint32_t>(frame.viewport_height));
        }
    }

    void after_main_pass(const WGPUCommandEncoder encoder) override {
        if (probe_) probe_->resolve(encoder);
        // openRTS's own sky's atmosphere, for the next frame.
        if (native_sky_on()) native_sky_->render_table(encoder);
        // The sky the openRTS water reflects, and the sky's light is made
        // from (PBR stage 2, the window's SkyLight), for the next frame.
        const bool water_sky = terrain_ && terrain_->draws_native_water();
        if (sky_renderer_ && sky_state_ && (water_sky || renderer::frame_sky_light())) {
            if (native_sky_on()) {
                sky_renderer_->render_reflection_probe(
                    encoder, *sky_state_,
                    [&](const WGPURenderPassEncoder face, const glm::mat4& projection, const glm::mat4& view, const std::uint32_t slot) {
                        sky_renderer_->render_satellites(face, projection, view, *sky_state_, slot);
                        native_sky_->render(face, projection, view, slot);
                    });
            } else {
                sky_renderer_->render_reflection_probe(encoder, *sky_state_);
            }
        }
    }

    void frame_submitted() override {
        if (probe_) probe_->submitted();
    }

    [[nodiscard]] bool keyboard_captured() const override { return train_ && train_->keyboard_captured(); }
    void open_track_map() override {
        if (track_control_) track_control_->open();
    }
    [[nodiscard]] bool engineer_on_foot() const override { return train_ && train_->engineer_on_foot(); }
    [[nodiscard]] bool takes_scroll() const override { return train_ && train_->viewing_inside(); }
    void restore_screen_focus() override {
        if (train_) train_->restore_screen_focus();
    }
    [[nodiscard]] double time_ahead() const override { return time_ahead_; }
    [[nodiscard]] std::optional<double> take_time_of_day() override {
        return net_ ? net_->take_time_of_day() : std::nullopt;
    }

    // --- saved games (docs/saves.md) ---------------------------------------
    // One text file: a header (route, scenario, clock), then parts after
    // "@@ <part>" lines: the junctions, the trains (TrainView::save_game),
    // the scenario (ActivityView::save).
    [[nodiscard]] bool networked() const override { return net_ != nullptr; }
    [[nodiscard]] bool in_scenario() const override { return activity_ != nullptr; }
    [[nodiscard]] bool networked_without_train() const override { return net_ && net_->without_train(); }

    // The driver's tape in a network game (tape_handin.hpp): kept by itself,
    // the finished ones offered, what is handed in sent on.
    void step_tapes(const double elapsed) {
        train_->keep_tape(network_tape() && !net_->down(), elapsed);
        tape_trip_over_ = net_->without_train() && !net_->down() ? tape_trip_over_ + elapsed : 0.0;
        for (const auto& t : train_->take_tapes_done()) {
            tape_handin_.add(t.file, t.way);
            if (t.by_hand && net_->takes_tapes()) tape_handin_.open();
        }
        const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        // OPENRTS_TEST_TAPE_SEND=<s> (automated runs): the Exit page's row for the tape chosen so long after the start.
        if (static const char* test = std::getenv("OPENRTS_TEST_TAPE_SEND"); test && tape_test_at_ >= 0.0 && (tape_test_at_ += elapsed) >= std::atof(test)) {
            tape_test_at_ = -1.0;
            tape_row_chosen();
        }
        for (const auto& answer : net_->take_tape_answers()) tape_handin_.answer(answer, now);
        tape_handin_.step(now, net_->takes_tapes(), [this](const net::v2::TapePart& part) { return net_->send_tape_part(part); });
    }
    // A signal that shows a wrong light, reported to the server (signal_report.hpp).
    void draw_signal_report() const {
        const bool takes = net_->takes_signal_reports();
        train_->set_signal_report(takes && signals_ ? std::function<void()>([this] { signal_report_.open({}); }) : std::function<void()>());
        for (const auto& answer : net_->take_signal_answers()) signal_report_.answer(answer);
        if (!signals_) return;
        const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        // OPENRTS_TEST_SIGNAL_REPORT=<s>[:<words>] (automated runs): the window opened so long after the first frame, the words (plain Latin) sent.
        if (static const char* test = std::getenv("OPENRTS_TEST_SIGNAL_REPORT"); test && takes && !signal_report_tested_) {
            if (signal_report_from_ == 0.0) signal_report_from_ = now;
            if (now - signal_report_from_ >= std::atof(test)) {
                signal_report_tested_ = true;
                signal_report_.open({});
                if (const std::string_view text = test; text.find(':') != std::string_view::npos) signal_report_.send_words(std::string(text.substr(text.find(':') + 1)));
            }
        }
        const auto* train = train_->train();
        signal_report_.draw(now, takes, signals_->system(), train && signals_->system() ? signals_->system()->positions_ahead(*train) : std::vector<simulation::SignalPosition>(),
                            [this](const std::uint32_t object) { return signals_->object_name(object); },
                            [this](const net::v2::SignalReport& report) { return net_->send_signal_report(report); });
    }
    [[nodiscard]] std::optional<TapeRow> tape_row() const override {
        if (!net_ || !net_->takes_tapes() || !train_) return std::nullopt;
        if (train_->tape_rolling() && train_->tape_way() >= 100.0)
            return TapeRow{.label = tr("Send the tape for decoding"), .note = trf("%.1f km", train_->tape_way() / 1000.0)};
        if (tape_handin_.tapes().empty()) return std::nullopt;
        const auto& last = tape_handin_.tapes().back();
        using Stage = TapeHandIn::Stage;
        const bool offered = last.stage == Stage::ready || last.stage == Stage::refused;
        return TapeRow{.label = offered ? tr("Send the tape for decoding") : last.stage == Stage::decoded ? tr("The tape is decoded") : tr("The tape is sent for decoding"),
                       .note = TapeHandIn::stage_text(last), .window = !offered};
    }
    void tape_row_chosen() override {
        if (!net_ || !train_) return;
        if (train_->tape_rolling() && train_->tape_way() >= 100.0) {
            train_->finish_tape();
            for (const auto& t : train_->take_tapes_done()) tape_handin_.add(t.file, t.way);
        }
        if (tape_handin_.tapes().empty()) return;
        const auto file = tape_handin_.tapes().back().file;
        tape_handin_.hand_in(file); // nothing when it is under way or done
        tape_handin_.open();
    }
    // The script mods' world (game_mods_world.hpp), made on its first use;
    // its parts asked anew each time (the signals come as they load).
    [[nodiscard]] GameModWorld* mod_world() override {
        if (!mod_world_) {
            mod_world_ = std::make_unique<GameModWorld>(GameModWorld::Sources{
                .trains = [this]() -> const TrainView* { return train_.get(); },
                .network = [this]() -> simulation::TrackNetwork* { return track_ ? &track_->network() : nullptr; },
                .signals = [this]() -> const simulation::SignalSystem* { return signals_ ? signals_->system() : nullptr; },
                .signal_names = [this]() -> const std::map<std::uint32_t, std::string>* { return signals_ ? &signals_->item_names() : nullptr; },
                .origin = origin_,
                .geo = [this] { return geo_; },
                .route = std::string(route_.filename()),
                .networked = net_ != nullptr,
                .server_trains = [this] {
                    std::vector<GameModWorld::Sources::ServerTrain> out;
                    if (!net_) return out;
                    for (const auto& [number, s] : net_->structures()) {
                        GameModWorld::Sources::ServerTrain t{.number = number, .local = net_->local_train(number), .his = net_->drives(number)};
                        for (const auto& car : s.cars) t.cars.push_back(net::v2::value(car.id));
                        out.push_back(std::move(t));
                    }
                    return out;
                },
                .train_to_change = [this](const std::uint64_t id) -> simulation::Train* { return train_ ? train_->find_train(id) : nullptr; },
                .spawning = [this](mods::TrainDraft& draft) {
                    if (train_spawning_) train_spawning_(mod_world_.get(), net_ != nullptr, draft);
                },
            });
        }
        // The car's inspector shows what is set for it over its file's values.
        if (train_ && car_overrides_given_ != train_.get()) {
            car_overrides_given_ = train_.get();
            train_->set_car_overrides([this](const simulation::Train& train, const std::size_t car) {
                return mod_world_ ? mod_world_->car_overrides(train, car) : std::vector<simulation::CarDataStore::Row>{};
            });
        }
        return mod_world_.get();
    }
    [[nodiscard]] TrainDisplays* mod_displays() override {
#ifdef OPENRTS_HAS_RMLUI
        return displays_.get();
#else
        return nullptr;
#endif
    }
    [[nodiscard]] std::vector<std::pair<std::uint32_t, std::vector<std::uint8_t>>> take_mods_messages() override {
        return net_ ? net_->take_mods_messages() : std::vector<std::pair<std::uint32_t, std::vector<std::uint8_t>>>{};
    }
    bool send_mods_message(const std::uint32_t type, const std::vector<std::uint8_t>& body) override {
        return net_ && net_->send_mods_message(type, body);
    }
    [[nodiscard]] std::vector<std::pair<std::string, std::string>> cab_keys() const override {
        return train_ ? train_->cab_assigned_keys() : std::vector<std::pair<std::string, std::string>>{};
    }
    void set_mod_lights(std::vector<mods::DrawnLight> lights) override { mod_lights_ = std::move(lights); }
    void set_mod_cars(std::vector<mods::DrawnCar> cars) override {
        mod_car_nodes_.clear();
        mod_car_colours_.clear();
        if (!train_) return;
        // A network game: the mods' cars by their lasting numbers, here the
        // local trains' cars of the same place.
        std::map<std::uint64_t, std::uint64_t> here;
        if (net_ && !cars.empty()) {
            const auto trains = train_->trains();
            for (const auto& [number, s] : net_->structures()) {
                const auto local = net_->local_train(number);
                for (const auto* t : trains) {
                    if (t->id() != local || t->cars().size() != s.cars.size()) continue;
                    for (std::size_t k = 0; k < s.cars.size(); ++k) here[net::v2::value(s.cars[k].id)] = t->cars()[k].id.value;
                }
            }
        }
        for (auto& c : cars) {
            auto id = c.car;
            if (net_) {
                const auto it = here.find(c.car);
                if (it == here.end()) continue;
                id = it->second;
            }
            if (!c.nodes.empty()) {
                auto& nodes = mod_car_nodes_[id];
                nodes.insert(nodes.end(), std::make_move_iterator(c.nodes.begin()), std::make_move_iterator(c.nodes.end()));
            }
            if (c.tint != std::array<float, 3>{1, 1, 1} || c.emission != std::array<float, 3>{0, 0, 0}) {
                auto [it, made] = mod_car_colours_.try_emplace(id, std::pair{glm::vec3{1.0f}, glm::vec3{0.0f}});
                it->second.first *= glm::vec3{c.tint[0], c.tint[1], c.tint[2]};
                it->second.second += glm::vec3{c.emission[0], c.emission[1], c.emission[2]};
            }
        }
        if (mod_car_nodes_.empty()) {
            train_->set_mod_nodes(nullptr);
        } else {
            train_->set_mod_nodes([this](const std::uint64_t car, const renderer::RenderModel& model, std::vector<renderer::NodeAdjustment>& out) {
                if (const auto it = mod_car_nodes_.find(car); it != mod_car_nodes_.end()) append_mod_nodes(model, it->second, out);
            });
        }
        if (mod_car_colours_.empty()) {
            train_->set_mod_colours(nullptr);
        } else {
            train_->set_mod_colours([this](const std::uint64_t car, renderer::ModelRenderer& renderer) {
                if (const auto it = mod_car_colours_.find(car); it != mod_car_colours_.end()) renderer.set_material(it->second.first, it->second.second);
            });
        }
    }
    void set_mod_objects(std::vector<mods::DrawnObject> objects) override {
        if (!mod_objects_ && objects.empty()) return;
        if (!figures_) figures_ = std::make_unique<AnimatedFigures>(content_.vfs());
        if (!mod_objects_) mod_objects_ = std::make_unique<ModObjectsView>(content_.vfs(), *figures_);
        mod_objects_->set(std::move(objects));
    }
    [[nodiscard]] std::vector<mods::AnimationNews> take_mod_animations() override {
        return mod_objects_ ? mod_objects_->take_news() : std::vector<mods::AnimationNews>{};
    }
    [[nodiscard]] std::optional<ServerClock> server_clock() const override {
        if (!net_) return std::nullopt;
        ServerClock out;
        if (const auto& c = net_->server_clock()) {
            out.speed = c->speed;
            out.season = c->season;
        }
        return out;
    }
    [[nodiscard]] std::filesystem::path saves_folder() const override {
        if (!train_ || net_) return {};
        return user_data_directory() / "saves" / std::string(route_.filename());
    }
    [[nodiscard]] std::vector<std::string> saved_games() const override {
        std::vector<std::pair<std::filesystem::file_time_type, std::string>> found;
        std::error_code error;
        for (const auto& entry : std::filesystem::directory_iterator(saves_folder(), error)) {
            if (entry.path().extension() != ".save") continue;
            const auto stem = entry.path().stem().u8string();
            found.emplace_back(entry.last_write_time(error), std::string(stem.begin(), stem.end()));
        }
        std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        std::vector<std::string> names;
        for (auto& [_, name] : found) names.push_back(std::move(name));
        return names;
    }
    [[nodiscard]] std::string save_game(const std::string& name) override {
        // A network game: the player's own train, to the server and kept
        // here (NetSession::save_now); the rest is the server's.
        if (net_) {
            if (!train_) return tr("there is no game to save");
            net_->save_now();
            return {};
        }
        if (!train_ || !track_) return tr("there is no game to save");
        std::string clean;
        for (const char c : name) clean += (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') ? '_' : c;
        if (clean.empty()) return tr("give the save a name");
        std::error_code fs_error;
        std::filesystem::create_directories(saves_folder(), fs_error);
        return save_game_file(saves_folder() / std::filesystem::path(std::u8string(clean.begin(), clean.end())).replace_extension(".save"));
    }
    [[nodiscard]] bool viewing_cab() const override { return train_ && train_->viewing_inside(); }
    [[nodiscard]] std::string save_game_file(const std::filesystem::path& file) override {
        if (net_ || !train_ || !track_) return tr("there is no game to save");
        if (train_->loading_game()) return tr("the saved game is still being put back");
        std::ostringstream out;
        out << std::setprecision(17);
        out << "# openRTS saved game\nversion=1\nroute=" << route_.filename() << '\n';
        if (activity_) out << "activity=" << activity_->activity().name << "\nactivity_file=" << content_.activity_name() << '\n';
        out << "time=" << last_clock_.time_of_day_exact << "\nseason=" << static_cast<int>(last_clock_.season) << "\nweather="
            << static_cast<int>(last_clock_.weather) << "\nstorm=" << (last_clock_.storm ? 1 : 0) << '\n';
        // The dynamic weather's clock and seed: it goes on as it was.
        if (dynamic_weather_) out << "weather_cycle=" << weather_cycle().time << ' ' << weather_cycle().seed << '\n';
        out << "@@ junctions\n";
        const auto& network = track_->network();
        for (std::uint32_t node = 0; node < network.node_count(); ++node) {
            if (const auto* junction = network.junction(node)) out << "junction=" << node << ' ' << junction->selected << '\n';
        }
        // The track retarders' settings (%), every point.
        if (const auto* retarders = network.retarders()) {
            out << "@@ retarders\n";
            for (const auto& p : retarders->points()) out << "retarder=" << p.retarder << ' ' << p.index << ' ' << p.setting << '\n';
        }
        out << "@@ trains\n" << train_->save_game();
        if (const auto stores = stores_ ? stores_->save() : std::string(); !stores.empty()) out << "@@ stores\n" << stores << '\n';
        if (const auto works = net_ ? std::string() : works_.save(); !works.empty()) out << "@@ works\n" << works << '\n';
        if (activity_) out << "@@ activity\n" << activity_->save();
        std::ofstream output(file, std::ios::binary | std::ios::trunc);
        output << out.str();
        if (!output) return tr("the save could not be written");
        std::cout << trf("saved game: %s", core::path_text(file).c_str()) << std::endl;
        return {};
    }
    [[nodiscard]] std::string load_game(const std::filesystem::path& file, const bool none_allowed = false) override {
        if (net_) return tr("loading is not available in a network game");
        if (!train_ || !track_) return tr("there is no game to load into");
        std::ifstream input(file, std::ios::binary);
        if (!input) return tr("the save could not be read");
        std::map<std::string, std::string> header;
        std::map<std::string, std::string> parts;
        std::string part;
        for (std::string line; std::getline(input, line);) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.starts_with("@@ ")) {
                part = line.substr(3);
                continue;
            }
            if (part.empty()) {
                const auto equals = line.find('=');
                if (equals != std::string::npos && !line.starts_with('#')) header[line.substr(0, equals)] = line.substr(equals + 1);
            } else {
                parts[part] += line + '\n';
            }
        }
        if (header["route"] != std::string(route_.filename())) return trf("the save is from another route (%s)", header["route"].c_str());
        const std::string scenario = activity_ ? activity_->activity().name : std::string();
        if (header["activity"] != scenario) {
            return header["activity"].empty() ? std::string(tr("the save is from a free run: start the route without a scenario"))
                                              : trf("the save is from the scenario \"%s\": start it first", header["activity"].c_str());
        }
        auto& network = track_->network();
        std::istringstream junctions(parts["junctions"]);
        std::size_t thrown = 0;
        for (std::string line; std::getline(junctions, line);) {
            std::uint32_t node{}, selected{};
            if (!line.starts_with("junction=")) continue;
            std::istringstream fields(line.substr(9));
            if (!(fields >> node >> selected)) continue;
            const auto* junction = network.junction(node);
            if (junction && junction->selected != selected && network.throw_junction(node, selected)) ++thrown;
        }
        // The track retarders as saved (a save without them: as the route
        // file has them).
        if (auto* retarders = network.retarders()) {
            retarders->reset();
            std::istringstream lines(parts["retarders"]);
            for (std::string line; std::getline(lines, line);) {
                if (!line.starts_with("retarder=")) continue;
                std::istringstream fields(line.substr(9));
                std::uint32_t id{}, point{};
                float setting{};
                if (fields >> id >> point >> setting) retarders->set(id, point, setting);
            }
        }
        if (const auto error = train_->load_game(parts["trains"], none_allowed); !error.empty()) return error;
        if (activity_ && parts.contains("activity")) activity_->load(parts["activity"]);
        if (stores_) stores_->restore(parts["stores"]);
        works_.restore(parts["works"]);
        if (const auto cycle = header.find("weather_cycle"); cycle != header.end()) {
            std::istringstream fields(cycle->second);
            double time = 0.0;
            std::uint64_t seed = 0;
            if (fields >> time >> seed) {
                auto& weather = weather_cycle();
                weather.time = time;
                weather.seed = seed;
                weather.forced.reset();
                weather.shown_valid = false;
                weather_started_ = true;
            }
        }
        saved_clock_ = SavedClock{.time_of_day = std::atof(header["time"].c_str()),
                                  .season = std::atoi(header["season"].c_str()),
                                  .weather = std::atoi(header["weather"].c_str()),
                                  .storm = header["storm"] == "1"};
        if (signals_) signals_->settle_lamps();
        std::cout << trf("saved game: %s put back (%zu junctions thrown)", core::path_text(file).c_str(), thrown) << std::endl;
        return {};
    }
    [[nodiscard]] std::optional<SavedClock> take_saved_clock() override { return std::exchange(saved_clock_, std::nullopt); }
    void close_activity_message() override {
        if (activity_) activity_->close_message();
    }
    void report_activity() override {
        if (!activity_) return;
        const auto* menu = activity_->activity().menu(activity_->main_menu());
        if (!menu || menu->items.empty()) return;
        // The report an event waits for, if the menu shows it now.
        for (const auto& w : activity_->waiting()) {
            if (w.suspended > 0.0) continue;
            for (const auto& condition : w.event->conditions) {
                if (condition.name != "onmenuselect") continue;
                const auto asked = [&](const char* name) {
                    const auto* node = condition.child(name);
                    return node && !node->values.empty() ? static_cast<std::int32_t>(std::strtol(node->values.front().c_str(), nullptr, 10)) : -1;
                };
                if (const auto of = asked("menuid"); of >= 0 && of != menu->id) continue;
                for (const auto& item : menu->items) {
                    const auto state = activity_->menu_item(menu->id, item.id);
                    if (const auto of = asked("menuitemid"); (of >= 0 && of != item.id) || !state || !state->first || !state->second) continue;
                    std::cout << trf("activity: reported %s: %s", menu->name.c_str(), item.label.c_str()) << std::endl;
                    activity_->choose(menu->id, item.id);
                    return;
                }
            }
        }
        if (reported_.contains(menu->id)) return;
        reported_.insert(menu->id);
        std::cout << trf("activity: reported %s: %s", menu->name.c_str(), menu->items.front().label.c_str()) << std::endl;
        activity_->choose(menu->id, menu->items.front().id);
    }
    // A server's pause; a scenario's modal message, till its OK.
    [[nodiscard]] bool paused() const override { return (net_ && net_->paused()) || (activity_ && activity_->holds()); }
    [[nodiscard]] const core::Vfs* vfs() const override { return content_.vfs().get(); }
    [[nodiscard]] std::shared_ptr<const core::Vfs> shared_vfs() const override { return content_.vfs(); }
    [[nodiscard]] std::string editor_selection() const override { return inspector_.chosen_name(inspector_world()); }
    [[nodiscard]] std::optional<glm::vec3> take_editor_teleport() override { return std::exchange(editor_teleport_, std::nullopt); }
    [[nodiscard]] bool wants_close() const override { return leave_; }
    [[nodiscard]] int close_code() const override { return leave_ ? exit_code::server_gone : exit_code::success; }
    [[nodiscard]] SceneLoading loading() const override { return loading_; }
    // The Discord profile: what he does (loading, at the console, on foot,
    // driving which engine, looking round), and the route with the kind of
    // game (a scenario's name; a network game: nothing of the server's).
    [[nodiscard]] std::optional<ScenePresence> presence() const override {
        ScenePresence presence;
        const std::string route(route_.filename());
        const auto engine = train_ ? train_->driven_name() : std::string{};
        if (!loading_.done) {
            presence.details = tr("Loading");
        } else if (content_.console()) {
            presence.details = tr("At the dispatcher's console");
        } else if (train_ && train_->on_foot()) {
            presence.details = tr("On foot");
        } else if (train_ && train_->in_passenger_seat()) {
            presence.details = tr("Rides as a passenger");
        } else if (!engine.empty()) {
            presence.details = trf("Drives %s", engine.c_str());
        } else {
            presence.details = tr("Looks round the route");
        }
        if (content_.connection()) {
            presence.state = trf("%s: a network game", route.c_str());
        } else if (content_.activity() && !content_.activity()->name.empty()) {
            presence.state = trf("%s: scenario \"%s\"", route.c_str(), content_.activity()->name.c_str());
        } else {
            presence.state = trf("Route %s", route.c_str());
        }
        return presence;
    }

    [[nodiscard]] std::string world_report() const override {
        std::string report = "water " + std::to_string(terrain_ ? terrain_->water_quads() : 0) + " quads";
        if (terrain_ && terrain_->draws_native_water()) {
            report += " (openRTS water: " + std::to_string(terrain_->water_surface_draws()) + " tiles drawn, sky probe "
                + (sky_renderer_ && sky_renderer_->reflection_probe() ? "on" : "off") + ")";
        }
        std::size_t forests = 0, crossings = 0, pickups = 0;
        for (const auto& instance : streamer_->visible_instances()) {
            forests += instance.kind == formats::WorldObjectKind::forest ? 1 : 0;
            crossings += instance.kind == formats::WorldObjectKind::level_crossing ? 1 : 0;
            pickups += instance.kind == formats::WorldObjectKind::pickup ? 1 : 0;
        }
        const auto trees = renderer::forest_tree_counts();
        report += ", forests " + std::to_string(forests) + " (trees " + std::to_string(trees.planted) + ", kept off tracks and roads "
            + std::to_string(trees.cleared) + "), level crossings " + std::to_string(crossings) + " ("
            + std::to_string(crossings_ ? crossings_->closed() : 0) + " closed), pickups " + std::to_string(pickups) + ", car spawners "
            + std::to_string(roads_ ? roads_->spawners() : 0) + ", cars " + std::to_string(roads_ ? roads_->cars() : 0) + ", "
            + (precipitation_ && precipitation_->snow() ? "snowflakes " : "raindrops ") + std::to_string(precipitation_ ? precipitation_->drops() : 0)
            + ", smoke puffs " + std::to_string(smoke_ ? smoke_->particles() : 0) + ", snow puffs " + std::to_string(snow_dust_ ? snow_dust_->particles() : 0);
        const auto streamed = streamer_->stats();
        report += "; terrain tiles " + std::to_string(terrain_ ? terrain_->loaded_tiles() : 0) + ", world tiles " + std::to_string(streamed.loaded_tiles) + " of "
            + std::to_string(streamed.requested_tiles) + ", instances " + std::to_string(streamed.visible_instances);
        if (terrain_ && terrain_->own_tiles() > 0) {
            report += " (own terrain " + std::to_string(terrain_->own_tiles()) + " tiles, " + std::to_string(terrain_->own_areas()) + " areas, "
                + std::to_string(terrain_->own_triangles()) + " triangles)";
        }
        if (roads_) report += std::string(1, '\n') + "road traffic" + roads_->report(crossings_.get());
        if (platform_people_) report += std::string(1, '\n') + platform_people_->report();
        if (net_ && player_figures_) report += std::string(1, '\n') + trf("players' figures: %zu, %zu drawn", net_->figures().size(), player_figures_->drawn());
        if (train_ && train_->placed()) report += std::string(1, '\n') + "trains: " + train_->systems_report();
        return report;
    }
    [[nodiscard]] std::optional<std::pair<std::uint32_t, std::uint32_t>> cab_switch_state(const std::uint32_t id) const override {
        return train_ ? train_->cab_switch_state(id) : std::nullopt;
    }
    [[nodiscard]] std::string air_report() const override { return train_ ? train_->air_report() : std::string{}; }
    void set_cab_switch(const std::uint32_t id, const std::uint32_t state) override {
        if (train_) train_->set_cab_switch(id, state);
    }
    [[nodiscard]] std::optional<glm::mat4> train_car_transform(const std::size_t car) const override {
        return train_ && train_->placed() ? train_->car_transform(car) : std::nullopt;
    }
    void enter_cab() override {
        if (train_ && train_->placed()) train_->enter_cab();
    }
    void choose_car_menu_item(const int id) override {
        if (train_) train_->choose_car_menu_item(id);
    }
    void uncouple_driven(const std::size_t index) override {
        if (train_) train_->uncouple_driven(index);
    }
    void couple_driven(const bool front) override {
        if (train_) train_->couple_driven(front);
    }
    void drive_unit(const std::size_t index) override {
        if (train_) train_->drive_unit(index);
    }
    void stand_at_passage(const std::size_t index) override {
        if (train_) train_->stand_at_passage(index);
    }
    void stand_at_hand_switch() override {
        if (train_) train_->stand_at_hand_switch();
    }
    void click_screen(const std::uint32_t display, const std::size_t object) override {
        if (train_) train_->click_screen(display, object);
    }
    bool click_display(const std::string& display, const float x, const float y) override {
        return train_ && train_->click_display(display, x, y);
    }
    void set_watch_displays(const bool on) override {
#ifdef OPENRTS_HAS_RMLUI
        watch_displays_ = on;
        if (displays_) displays_->set_watch(on);
#else
        (void)on;
#endif
    }
    void report_hand_switch() const override {
        if (train_) train_->report_hand_switch();
    }
    void stand_at_cab_door(const std::size_t index) override {
        if (train_) train_->stand_at_cab_door(index);
    }
    [[nodiscard]] std::string car_menu_report() const override { return train_ ? train_->car_menu_report() : std::string{}; }
    [[nodiscard]] bool escape_taken() const override {
        return (train_ && train_->car_menu_open()) || (track_control_ && track_control_->is_open() && track_control_->placing())
#ifdef OPENRTS_HAS_IMGUI
               || arm_console_.takes_escape()
#endif
            ;
    }
    [[nodiscard]] std::string inspector_report() const override { return inspector_.report(inspector_world()); }
    [[nodiscard]] std::string tape_report() const override { return tape_view_.report(); }
    void open_desks() override { desks_.open(); }
    [[nodiscard]] bool desks_open() const override { return desks_.is_open(); }
    void open_air_inspector(const std::size_t car) override {
        if (train_) train_->open_air_inspector(car);
    }
    [[nodiscard]] std::string air_inspector_report() const override { return train_ ? train_->air_inspector_report() : std::string{}; }
    [[nodiscard]] std::string timetable_report() const override { return train_ ? train_->timetable_report() : std::string(); }
    [[nodiscard]] std::optional<glm::mat4> riding_body() const override { return train_ ? train_->riding_body() : std::nullopt; }
    [[nodiscard]] std::span<const renderer::MovingCar> moving_cars() const override {
        return train_ ? std::span<const renderer::MovingCar>(train_->drawn_cars()) : std::span<const renderer::MovingCar>{};
    }
    [[nodiscard]] std::optional<glm::vec3> player_train_place() const override {
        if (!train_ || !train_->loaded()) return std::nullopt;
        return train_->head_position();
    }

    [[nodiscard]] std::optional<renderer::ShadowFocus> shadow_focus() const override {
        return train_ ? train_->cab_shadow_focus() : std::nullopt;
    }
    [[nodiscard]] std::optional<renderer::LightShaftRoom> light_shaft_room() const override {
        return train_ ? train_->light_shaft_room() : std::nullopt;
    }
    // While it snows or rains the lamps' beams light the air: the same cones
    // that light the flakes, the air as thick as the fog it makes (snow
    // scatters three times its fog's extinction, rain one).
    [[nodiscard]] renderer::LightShaftBeams light_shaft_beams() const override {
        renderer::LightShaftBeams out;
        if (!effects_.precipitation || !effects_.fog || !precipitation_ || precipitation_->drops() == 0) return out;
        const auto& weather = precipitation_->weather();
        // The beams first, then the lamps shining every way (a ball of
        // lit air round each, tangent < 0), the nearest each.
        out.count = 0;
        for (const bool spheres : {false, true}) {
            for (std::size_t k = 0; k < weather.lamp_count && out.count < out.beams.size(); ++k) {
                const auto& lamp = weather.lamps[k];
                if ((lamp.cone.tangent < 0.0f) != spheres) continue;
                out.beams[out.count++] = {.apex = lamp.cone.apex, .axis = lamp.cone.axis, .reach = lamp.cone.reach,
                                          .tangent = lamp.cone.tangent, .colour = lamp.colour};
            }
        }
        const float amount = weather_precipitation();
        const float beyond = (std::max)(amount - 2.0f, 0.0f);
        const bool snow = precipitation_->snow();
        const float end = (snow ? 2200.0f : 3500.0f) / (1.0f + 1.5f * amount + 25.0f * beyond * beyond);
        out.air = (snow ? 3.0f : 1.0f) / end;
        return out;
    }
    [[nodiscard]] float lamp_air(const float mist) const override {
        if (!sky_state_) return 0.0f;
        auto weather = air_weather_;
        if (native_sky_on()) weather.haze = native_sky_->fog_ring().haze;
        weather.precipitation = 0.0f;
        if (effects_.precipitation && effects_.fog && precipitation_ && precipitation_->drops() > 0) {
            weather.precipitation = weather_precipitation();
            weather.snow = precipitation_->snow();
        }
        return renderer::air_scattering(weather, renderer::scaled_mist(mist_, mist).mist);
    }
    [[nodiscard]] const renderer::SceneMist& mist() const override { return mist_; }

    // This frame's mist (renderer/mist.hpp) by the weather, the hour and the
    // season. In a network game all of them are the server's: the clouds as
    // its weather has them, not the cover the player chose for his own sky.
    void update_mist(const SceneClock& clock, const glm::vec3& eye) {
        using renderer::rts::Weather;
        auto& w = air_weather_;
        w.season = clock.season;
        w.time_of_day = clock.time_of_day_exact;
        w.sun = {};
        if (environment_ && !environment_->satellites.empty())
            w.sun = {static_cast<double>(environment_->satellites.front().rise_time), static_cast<double>(environment_->satellites.front().set_time)};
        const bool falls = clock.weather != Weather::clear;
        const auto& cycle = weather_cycle();
        w.cloud = renderer::cloud_cover() >= 0.0f && !net_ ? renderer::cloud_cover()
                  : dynamic_weather_                       ? sky_cover(cycle.shown)
                  : storm_                                 ? 0.97f
                  : clock.weather == Weather::rain         ? 0.92f
                  : clock.weather == Weather::snow         ? 0.95f
                                                           : 0.42f;
        w.precipitation = !falls ? 0.0f : dynamic_weather_ ? 0.3f + 1.4f * cycle.shown.precipitation : storm_ ? 1.7f : 1.0f;
        w.snow = clock.weather == Weather::snow;
        // The rain gone by: asked once a second.
        mist_asked_ -= clock.elapsed;
        if (!dynamic_weather_) {
            // OPENRTS_TEST_WET=<0..1> (automated captures): the rain gone by of a weather that stands.
            static const float test_wet = [] {
                const char* value = std::getenv("OPENRTS_TEST_WET");
                return value ? std::clamp(static_cast<float>(std::atof(value)), 0.0f, 1.0f) : 0.0f;
            }();
            w.wet = clock.weather == Weather::rain ? 1.0f : test_wet;
            rain_left_ = {w.wet, w.wet};
        } else if (mist_asked_ <= 0.0f) {
            mist_asked_ = 1.0f;
            w.wet = cycle.lately(clock.season);
            rain_left_ = cycle.rain_left(clock.season);
        }
        wet_ = experimental_ ? renderer::scene_wet(w, rain_left_) : renderer::SceneWet{};
        mist_.mist = experimental_ ? renderer::mist_of(w) : renderer::Mist{};
        if (!mist_.mist.any()) return;
        constexpr double tile = formats::route_tile_size;
        const double x = static_cast<double>(origin_.tile_x) * tile + origin_.x + eye.x;
        const double z = static_cast<double>(origin_.tile_z) * tile + origin_.z + eye.z;
        mist_.waves = renderer::mist_waves(x, z, clock.time_of_day_exact);
        mist_.base = mist_ground(x, z);
        ground_mist_eye_ = {x, z};
        ground_mist_wait_ -= clock.elapsed;
        update_ground_mist_map(x, z);
    }
    // The map the morning's patches and dew lie on and the puddles go by, anew as the eye goes on
    // and when the tracks round it are read. On the way its heights are read
    // some a frame and the map made on another thread (it alone takes some
    // 2 ms, every 48 m); at a start or after a jump, whole.
    void update_ground_mist_map(const double x, const double z) {
        if (mist_.mist.patches <= 0.0f && mist_.mist.dew <= 0.0f && !wet_.any()) {
            ground_mist_map_.reset();
            ground_mist_survey_.reset();
            return;
        }
        using Map = renderer::GroundMistMap;
        constexpr double tile = formats::route_tile_size;
        const auto ground = [this, east = static_cast<double>(origin_.tile_x) * tile + origin_.x,
                             north = static_cast<double>(origin_.tile_z) * tile + origin_.z](const double at_x, const double at_z) -> std::optional<float> {
            const auto height = editor_ground({static_cast<float>(at_x - east), 0.0f, static_cast<float>(at_z - north)});
            return height ? std::optional<float>{static_cast<float>(*height + origin_.y)} : std::nullopt;
        };
        const auto far_from = [&](const double west, const double south) {
            return (std::max)(std::abs(x - west - 0.5 * Map::side), std::abs(z - south - 0.5 * Map::side)) > 4.0 * Map::snap;
        };
        if (ground_mist_making_.valid() && ground_mist_making_.wait_for(std::chrono::seconds{0}) == std::future_status::ready)
            ground_mist_map_ = std::make_shared<const Map>(ground_mist_making_.get());
        if (!ground_mist_map_ || far_from(ground_mist_map_->west, ground_mist_map_->south)) {
            const auto beds = track_beds(x, z);
            ground_mist_beds_ = beds.size();
            ground_mist_wait_ = 2.0f;
            ground_mist_survey_.reset();
            ground_mist_map_ = std::make_shared<const Map>(renderer::make_ground_mist_map(x, z, ground, beds));
        } else if (ground_mist_survey_) {
            ground_mist_survey_->read(ground, 1000);
            if (ground_mist_survey_->whole() && !ground_mist_making_.valid()) {
                ground_mist_making_ = std::async(std::launch::async, [survey = std::move(*ground_mist_survey_)] { return renderer::make_ground_mist_map(survey); });
                ground_mist_survey_.reset();
            }
        } else if (!ground_mist_making_.valid() && (ground_mist_wait_ <= 0.0f || !ground_mist_map_->covers(x, z))) {
            ground_mist_wait_ = 2.0f;
            const auto beds = track_beds(x, z);
            if (!ground_mist_map_->covers(x, z) || beds.size() != ground_mist_beds_) {
                ground_mist_beds_ = beds.size();
                ground_mist_survey_ = renderer::survey_ground_mist(x, z, beds);
            }
        }
    }
    // The beds of the tracks within the ground mist's map round a point of
    // the route: their models' footprints.
    [[nodiscard]] std::vector<renderer::GroundMistBed> track_beds(const double x, const double z) const {
        std::vector<renderer::GroundMistBed> beds;
        if (!streamer_) return beds;
        const auto& visible = streamer_->visible_instances();
        const auto found = still_.models();
        if (found.size() != visible.size()) return beds;
        for (std::size_t k = 0; k < visible.size(); ++k) {
            using Kind = formats::WorldObjectKind;
            const auto& instance = visible[k];
            if ((instance.kind != Kind::track && instance.kind != Kind::dynamic_track) || !found[k]) continue;
            const double from_x = instance.position.tile_x * formats::route_tile_size + instance.position.x;
            const double from_z = instance.position.tile_z * formats::route_tile_size + instance.position.z;
            constexpr double reach = 0.5 * renderer::GroundMistMap::side + renderer::GroundMistMap::snap;
            if (std::abs(from_x - x) > reach + 300.0 || std::abs(from_z - z) > reach + 300.0) continue;
            const auto bounds = found[k]->bounds();
            const glm::vec3 size = bounds.max - bounds.min, middle = 0.5f * (bounds.min + bounds.max);
            const glm::vec3 axis{instance.transform * glm::vec4{1.0f, 0.0f, 0.0f, 0.0f}}, turned{instance.transform * glm::vec4{middle, 0.0f}};
            const float flat = std::hypot(axis.x, axis.z);
            if (flat < 1e-3f || size.x <= 0.0f || size.z <= 0.0f) continue;
            const glm::vec3 other{instance.transform * glm::vec4{0.0f, 0.0f, 1.0f, 0.0f}}; // the second axis: (-az, ax)
            const float along = (other.z * axis.x - other.x * axis.z) / flat;
            const float rise = std::abs(along) > 1e-3f ? other.y / along : 0.0f;
            beds.push_back({.x = from_x + turned.x, .z = from_z + turned.z, .ax = axis.x / flat, .az = axis.z / flat, .half_a = 0.5 * size.x, .half_b = 0.5 * size.z,
                            .y = instance.position.y + turned.y - middle.y, .rise_a = axis.y / flat, .rise_b = rise});
        }
        return beds;
    }
    void fill_ground_mist(renderer::GroundMistFrame& frame) const override {
        frame.map = ground_mist_map_;
        frame.eye_x = ground_mist_eye_.x;
        frame.eye_z = ground_mist_eye_.y;
        frame.origin_y = origin_.y;
        frame.time_of_day = air_weather_.time_of_day;
    }
    // The ground the mist lies on: its height (scene, m) smoothed over some
    // 500 m round a point of the route by a cubic spline over points 256 m
    // apart, the route's own, so it goes smoothly under a moving eye and is
    // the same for everyone there. Hills stand out of the layer, hollows
    // hold it.
    [[nodiscard]] float mist_ground(const double x, const double z) {
        constexpr double step = 256.0;
        const double u = x / step, v = z / step;
        const auto column = static_cast<std::int64_t>(std::floor(u)), row = static_cast<std::int64_t>(std::floor(v));
        if (!mist_cell_ || *mist_cell_ != std::pair{column, row}) {
            mist_cell_ = std::pair{column, row};
            constexpr double tile = formats::route_tile_size;
            for (std::size_t j = 0; j < 4; ++j) {
                for (std::size_t i = 0; i < 4; ++i) {
                    const double at_x = static_cast<double>(column + static_cast<std::int64_t>(i) - 1) * step;
                    const double at_z = static_cast<double>(row + static_cast<std::int64_t>(j) - 1) * step;
                    mist_heights_[j * 4 + i] = editor_ground({static_cast<float>(at_x - static_cast<double>(origin_.tile_x) * tile - origin_.x), 0.0f,
                                                              static_cast<float>(at_z - static_cast<double>(origin_.tile_z) * tile - origin_.z)});
                }
            }
        }
        const auto shares = [](const double t) {
            const double s = 1.0 - t;
            return std::array<double, 4>{s * s * s / 6.0, (3.0 * t * t * t - 6.0 * t * t + 4.0) / 6.0, (3.0 * s * s * s - 6.0 * s * s + 4.0) / 6.0,
                                         t * t * t / 6.0};
        };
        const auto across = shares(u - std::floor(u)), along = shares(v - std::floor(v));
        double sum = 0.0, weight = 0.0;
        for (std::size_t j = 0; j < 4; ++j) {
            for (std::size_t i = 0; i < 4; ++i) {
                if (const auto& height = mist_heights_[j * 4 + i]) {
                    sum += *height * across[i] * along[j];
                    weight += across[i] * along[j];
                }
            }
        }
        // Off the terrain: as it last lay.
        return weight > 1e-6 ? static_cast<float>(sum / weight) : mist_.base;
    }
    renderer::AirWeather air_weather_; // the season, the hour, the weather of this frame
    renderer::SceneMist mist_;
    renderer::RainLeft rain_left_;
    renderer::SceneWet wet_;
    float mist_asked_ = 0.0f; // s: until the rain gone by is asked again
    std::shared_ptr<const renderer::GroundMistMap> ground_mist_map_;
    std::optional<renderer::GroundMistSurvey> ground_mist_survey_;  // the next one's heights, read so far
    std::future<renderer::GroundMistMap> ground_mist_making_;
    std::size_t ground_mist_beds_ = 0;
    float ground_mist_wait_ = 0.0f; // s: until the tracks round the eye are looked at again
    glm::dvec2 ground_mist_eye_{0.0};
    std::optional<std::pair<std::int64_t, std::int64_t>> mist_cell_;
    std::array<std::optional<float>, 16> mist_heights_{};
    // In flight the lamps' shadows go where the camera looks: along the view
    // to the ground (up to 200 m; looking up or level, 40 m), the sphere over
    // that stretch from the camera, bigger the farther. Low over a station it
    // takes the near lamps and the far ones; from above it lies on the ground.
    // In the cab: the cab's own focus.
    [[nodiscard]] std::optional<renderer::ShadowFocus> lamp_shadow_focus(const ViewerCamera& camera) const override {
        if (!train_ || train_->cab_shadow_focus()) return std::nullopt;
        const glm::vec3 eye = camera.eye();
        const glm::vec3 forward = camera.forward();
        float reach = 40.0f;
        if (forward.y < -0.01f) {
            reach = 200.0f;
            for (float t = 2.0f; t <= 200.0f; t += (std::max)(2.0f, t * 0.03f)) {
                const glm::vec3 at = eye + forward * t;
                if (const auto ground = train_->ground_at(at); ground && at.y <= *ground) {
                    reach = t;
                    break;
                }
            }
        }
        renderer::ShadowFocus focus;
        focus.centre = eye + forward * (0.6f * reach);
        focus.radius = (std::max)(25.0f, 0.5f * reach + 15.0f);
        return focus;
    }

    // The World tab's part for developers: where the camera is, the sky,
    // what is loaded and drawn, culling and the labels.
    void draw_world_debug(const ViewerCamera& camera) const {
        ImGui::SeparatorText(tr("For developers"));
        const auto position = renderer::route_position(camera.eye(), origin_);
        ImGui::Text(tr("Local XYZ: %.1f, %.1f, %.1f"), position.x, position.y, position.z);
        ImGui::Text(tr("Tile X/Z: %d, %d"), position.tile_x, position.tile_z);
        if (sky_state_) {
            ImGui::Text(tr("Sky: %s%s"), environment_name_.c_str(), sky_state_->night ? " (night)" : "");
            if (!sky_state_->satellites.empty() && sky_state_->satellites.front().visible) {
                const auto& sun = sky_state_->satellites.front();
                ImGui::Text(tr("Sun: azimuth %.1f, elevation %.1f"), sun.azimuth_degrees, sun.elevation_degrees);
            }
        } else {
            ImGui::TextUnformatted(tr("Sky: no environment"));
        }
        if (terrain_) ImGui::Text(tr("Terrain: %zu tiles, %zu loading"), terrain_->loaded_tiles(), terrain_->pending_jobs());
        if (terrain_ && terrain_->own_tiles() > 0) {
            ImGui::Text(tr("Own terrain (CDLOD): %zu tiles, %zu areas, %.2f M triangles"), terrain_->own_tiles(), terrain_->own_areas(),
                        static_cast<double>(terrain_->own_triangles()) / 1e6);
        }
        ImGui::Text(tr("Lights: %zu scenery lamps lit nearby, %zu in the rings, %zu in the nearest one (of 9)"), scenery_lamps_lit_,
                    light_rings_.placed(), light_rings_.lights[0].size());
        ImGui::Checkbox(tr("Distance and frustum culling"), &culling_);
        ImGui::TextDisabled(tr("Water %zu patches, cars %zu, %s %zu, smoke puffs %zu"), terrain_ ? terrain_->water_quads() : std::size_t{0},
                            roads_ ? roads_->cars() : std::size_t{0}, precipitation_ && precipitation_->snow() ? tr("snowflakes") : tr("raindrops"),
                            precipitation_ ? precipitation_->drops() : std::size_t{0}, smoke_ ? smoke_->particles() : std::size_t{0});

        const auto stream = streamer_->stats();
        const auto models = library_->stats();
        ImGui::Text(tr("Tiles: %zu/%zu  |  Instances: %zu"), stream.loaded_tiles, stream.requested_tiles,
                    stream.visible_instances);
        ImGui::Text(tr("Drawn: %zu within %.0f m"), drawn_instances_, draw_distance_now());
        if (world_sounds_) {
            const auto sounds = world_sounds_->stats();
            ImGui::Text(tr("World sounds: %zu sources (%zu active, %zu voices), %zu scripts, %zu clips"), sounds.sources,
                        sounds.active, sounds.voices, sounds.scripts, sounds.clips);
        }
        ImGui::Text(tr("Models: %zu GPU, %zu CPU queued, %zu pending"), models.models, models.queued_uploads,
                    stream.pending_model_assets);
        ImGui::Checkbox(tr("Labels: junctions and signals (L)"), &labels_);
    }

    void draw_overlay([[maybe_unused]] const ViewerCamera& camera) const override {
#ifdef OPENRTS_HAS_IMGUI
        // The player's: the world's extras, on foot, the windows.
        if (ImGui::Checkbox(tr("Cars on the roads"), &effects_.traffic)) remember("world_traffic", effects_.traffic ? "1" : "0");
        ImGui::SameLine();
        if (ImGui::Checkbox(tr("Rain and snow"), &effects_.precipitation)) remember("world_precipitation", effects_.precipitation ? "1" : "0");
        ImGui::SameLine();
        if (ImGui::Checkbox(tr("Diesel smoke"), &effects_.smoke)) remember("world_smoke", effects_.smoke ? "1" : "0");
        ImGui::SameLine();
        {
            const char* levels[] = {tr("Snow from the wheels: off"), tr("Snow from the wheels: little"), tr("Snow from the wheels: normal")};
            ImGui::SetNextItemWidth(230.0f);
            if (ImGui::Combo("##snow_dust", &effects_.snow_dust, levels, 3)) remember("world_snow_dust", std::to_string(effects_.snow_dust));
        }
        {
            // The snow maps' snow (the bodies'): none without "Rain and snow",
            // nor in RTS's renderer (all_material_maps).
            const char* label = tr("Snow on the bodies (new renderer)");
            ui::same_line_if_fits(ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize(label).x);
            ImGui::BeginDisabled(!effects_.precipitation || !experimental_);
            if (ImGui::Checkbox(label, &effects_.body_snow)) remember("world_body_snow", effects_.body_snow ? "1" : "0");
            ImGui::EndDisabled();
        }
        ImGui::SameLine();
        if (ImGui::Checkbox(tr("Raindrops on the cab's glass"), &effects_.rain_glass))
            remember("world_rain_glass", effects_.rain_glass ? "1" : "0");
        ImGui::SameLine();
        if (ImGui::Checkbox(tr("Rain and snow: DTRE's"), &renderer::own_precipitation()))
            remember("world_own_precipitation", renderer::own_precipitation() ? "1" : "0");
        ImGui::SameLine();
        if (ImGui::Checkbox(tr("Fog in rain and snow"), &effects_.fog)) remember("world_precipitation_fog", effects_.fog ? "1" : "0");
        ImGui::BeginDisabled(!effects_.fog);
        ImGui::SetNextItemWidth(160.0f);
        if (ImGui::SliderFloat(tr("How far one sees in rain and snow"), &effects_.fog_reach, 0.5f, 4.0f, "x%.1f"))
            remember("world_precipitation_fog_reach", std::to_string(effects_.fog_reach));
        ImGui::EndDisabled();
        ImGui::BeginDisabled(!renderer::own_precipitation());
        ImGui::SetNextItemWidth(160.0f);
        if (ImGui::SliderFloat(tr("Rain and snow reach"), &renderer::precipitation_reach(), 18.0f, 60.0f, tr("%.0f m")))
            remember("world_precipitation_reach", std::to_string(renderer::precipitation_reach()));
        {
            // Beside the reach while it fits, else on its own line.
            const char* label = tr("Snow whirls in the wind's eddies (each flake on its own path)");
            ui::same_line_if_fits(ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize(label).x);
        }
        if (ImGui::Checkbox(tr("Snow whirls in the wind's eddies (each flake on its own path)"), &renderer::snow_eddies()))
            remember("world_snow_eddies", renderer::snow_eddies() ? "1" : "0");
        // The air round the eye: with the eddies only.
        ImGui::BeginDisabled(!renderer::snow_eddies());
        if (ui::wrapped_checkbox(tr("The wind flows round the trains and shelters: the snow drifts along the ground, the wheels' snow is carried (with the eddies)"),
                                 &renderer::snow_wind_volume()))
            remember("world_snow_volume", renderer::snow_wind_volume() ? "1" : "0");
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        {
            // How hard it rains or snows and the wind (ui/weather_controls):
            // the player's, or in a network game the server's, shown greyed.
            const bool by_server = net_ && net_->server_weather_effects();
            auto choice = weather_effects_now();
            std::string environment_words;
            if (const auto blows = environment_wind_now())
                environment_words = trf("in the route's environment: %s", ui::wind_words(blows->speed, blows->from).c_str());
            else if (environment_)
                environment_words = tr("in the route's environment: calm");
            if (by_server) ui::wrapped_hint(tr("In a network game the server sets the rain's and snow's strength and the wind (its window or a dispatcher)."));
            ImGui::BeginDisabled(by_server);
            const auto edit = ui::weather_effects_controls(choice, environment_words.empty() ? nullptr : environment_words.c_str());
            ImGui::EndDisabled();
            if (!by_server && edit.changed) {
                effects_.strength = choice.strength;
                effects_.strength_custom = std::clamp(choice.amount, 0.1f, 3.0f);
                effects_.wind = {.by_hand = choice.wind_by_hand, .speed = choice.wind_speed, .from = choice.wind_from};
            }
            // Written down once a pick is made or a slider let go.
            if (!by_server && edit.done) {
                remember("world_precipitation_strength", std::to_string(effects_.strength));
                remember("world_precipitation_custom", std::to_string(effects_.strength_custom));
                remember("world_wind", effects_.wind.by_hand ? "1" : "0");
                remember("world_wind_speed", std::to_string(effects_.wind.speed));
                remember("world_wind_from", std::to_string(effects_.wind.from));
            }
        }
        // Walking is the player's (with a train or without): on foot from
        // where the camera is; off, the free camera.
        if (train_) {
            bool walking = train_->walking();
            if (ImGui::Checkbox(tr(wasd_walking() ? "On foot (arrows or W A S D walk, Enter at a cab door gets in)" : "On foot (arrows walk, Enter at a cab door gets in)"), &walking)) {
                train_->set_walking(walking, last_eye_);
            }
        }
        if (track_control_) {
            bool open = track_control_->is_open();
            if (ImGui::Checkbox(track_control_->read_only() ? tr("Map (Ctrl+Alt+F7)") : tr("Track control (Ctrl+Alt+F7)"), &open)) track_control_->toggle();
            ImGui::SameLine();
        }
        ImGui::Checkbox(tr("Names (F7)"), &place_names_);
        ImGui::SameLine();
        ImGui::Checkbox(tr("Signal names (Ctrl+F7)"), &signal_names_);
        {
            // RTS's Ctrl+Num*: for checking a route (object_bounds.hpp).
            const char* label = tr("Object bounds and loading zones (Ctrl+Num*)");
            ui::same_line_if_fits(ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize(label).x);
            ui::wrapped_checkbox(label, &object_bounds_);
        }
        {
            bool tape_open = tape_view_.is_open();
            if (ImGui::Checkbox(tr("Speed recorder tape (Ctrl+F9)"), &tape_open)) tape_view_.toggle();
        }
        // The rest is for developers (F12): where the camera is, counts, culling, labels.
        if (developer_mode()) draw_world_debug(camera);
        draw_scene_marks();
        {
            const auto world = inspector_world();
            inspector_.draw(world);
            // The editor's marks only in its Edit tab: the Play tab is the game's picture.
            if (!editor_ || (editor_edit_ && editor_selection_ && !editor_objects_)) inspector_.add_selection_lines(world, pending_lines_);
            if (editor_edit_ && editor_selection_ && editor_objects_) add_editor_marks();
            if (editor_edit_ && editor_selection_) add_consist_marks();
        }
        // The map editor's Edit tab: its grid and the tiles' borders.
        if (editor_edit_) add_editor_lines(camera);
        if (train_) train_->add_placement_lines(pending_lines_);
        if (developer_mode()) {
            if (track_) track_->draw_overlay();
            if (signals_) signals_->draw_overlay();
        }
        if (train_) train_->draw_overlay();
        if (track_control_ && train_) {
            if (net_) {
                const bool view_only = !content_.console() && !net_->dispatches();
                if (view_only != track_control_->read_only()) {
                    track_control_->set_read_only(view_only);
                    if (!view_only) track_control_->open();
                }
            }
            track_control_->set_viewer(camera.eye(), camera.forward(), origin_);
            track_control_->draw(*train_, signals_ ? signals_->system() : nullptr);
        }
        if (editor_map_ && train_) {
            // Both of the editor's cameras: `camera` is the tab shown's.
            const ViewerCamera* edit = editor_edit_ ? &camera : editor_other_camera_;
            const ViewerCamera* game = editor_edit_ ? editor_other_camera_ : &camera;
            if (edit) editor_map_->set_viewer(edit->eye(), edit->forward(), origin_);
            editor_map_->set_game_viewer(game ? std::optional{std::pair{game->eye(), game->forward()}} : std::nullopt);
            editor_map_->draw(*train_, signals_ ? signals_->system() : nullptr);
        }
        if (net_ && rejoin_) draw_reconnecting();
        else if (net_ && net_->down() && gone_decided_) draw_server_gone();
        // The chat and the radio, the players' and the dispatcher's.
        if (net_ && !net_->down()) {
            check_route_build();
            // The radio call's sound, once (radio_call.hpp: a mod's, the
            // locomotives' radio station's, else made).
            if (audio_ && !chat_.has_call_sound()) {
                std::string from;
                chat_.set_call_sound(radio_call_sound(content_.vfs(), &from));
                std::cout << (from.empty() ? std::string(tr("radio call: no call tone in the installation, openRTS's own"))
                                           : trf("radio call: the call tone %s", from.c_str()))
                          << std::endl;
            }
            chat_.frame(*net_, audio_, origin_);
        }
        if (net_ && net_->console() && train_) console_panel_.draw(*net_, *train_, track_control_.get(), *content_.vfs());
        // The interlocking's АРМ of a console: its button and its window (after the game's own, which stay as they are).
        if (net_ && net_->console()) arm_console_.draw(*net_, content_.server_address());
        // The approach bell (0x45DC): once a frame however many came. The
        // content's SOUND/OPENRTS/CONSOLE/approach_bell.wav (a mod's) when
        // there, else console_bell.cpp's.
        if (net_ && net_->console()) {
            // Two bells: on the way to the signal in front of the home
            // signal, and past it (testers 2026-12-09), each once a frame.
            bool far_bell = false, home_bell = false;
            for (const auto& a : net_->take_approaches())
                if (console_panel_.approach(a)) (a.section == 1 ? home_bell : far_bell) = true;
            const auto ring = [&](std::shared_ptr<const audio::AudioClip>& clip, const char* file, const auto& make) {
                if (!clip) {
                    const auto path = core::VirtualPath::parse(file);
                    if (path && assets::exists(*content_.vfs(), *path)) clip = audio::SoundBank(content_.vfs()).get(*path);
                    if (!clip) clip = make();
                }
                // Its volume given: a voice starts silent until set (the
                // САВПЭ's announcements were played at 0 so, 2026-12-20).
                if (const auto bell = audio_->play(clip, audio::VoicePlayback::once, audio::VoiceSpace::flat))
                    audio_->set(bell, 1.0f, 1.0f, glm::vec3(0.0f));
            };
            if (far_bell && audio_) ring(approach_bell_, "SOUND/OPENRTS/CONSOLE/approach_bell.wav", [] { return make_approach_bell(); });
            if (home_bell && audio_) ring(home_bell_, "SOUND/OPENRTS/CONSOLE/approach_bell_home.wav", [] { return make_home_bell(); });
            // The radio calls the chat heard: notices too, a click on one
            // the map to the caller's train.
            for (const auto& c : chat_.take_calls())
                console_panel_.radio_call(radio_caller_text(c, net_->station_channel()), c.train != 0 ? net_->view_train(c.train) : 0);
            console_panel_.notices(track_control_.get(), signals_ ? signals_->system() : nullptr, train_.get());
        }
        if (net_ && !net_->console() && train_) {
            if (draw_players_section(*net_, *train_, camera.eye(), origin_, player_names_)) {
                remember("player_names", player_names_ ? "1" : "0");
            }
            draw_helper_windows(*net_);
            if (signals_)
                for (const auto& p : signals_->take_danger_passes()) net_->signal_passed(p.train, p.item, p.aspect);
            draw_state_offer(*net_, *train_);
        }
        // A guest waits for the host to assign a train, flying freely around
        // the map; the plate is in the F4 panel's style. The host assigns
        // trains rather than waiting for one.
        if (net_ && !net_->console() && !net_->host() && net_->without_train()) {
            const auto view = ui::game_view();
            const std::string label = tr("Waiting for assignment");
            auto* face = ui::hud_title_font();
            const float size = 20.0f;
            const float text_width = hud::text_width(face, size, label);
            const ImVec2 plate_size{text_width + 52.0f, size * 1.25f + 22.0f};
            ImGui::SetNextWindowPos(view.offset(view.size.x * 0.5f, 24.0f), ImGuiCond_Always, ImVec2(0.5f, 0.0f));
            ImGui::SetNextWindowSize(plate_size, ImGuiCond_Always);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2{0.0f, 0.0f});
            ImGui::SetNextWindowBgAlpha(0.0f);
            if (ImGui::Begin("###waiting_assignment", nullptr,
                             ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove |
                                 ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs |
                                 ImGuiWindowFlags_NoBackground)) {
                const auto pos = ImGui::GetWindowPos();
                const auto window_size = ImGui::GetWindowSize();
                hud::plate(ImGui::GetWindowDrawList(), pos, window_size);
                hud::centred_baseline(ImGui::GetWindowDrawList(), face, size, pos.x + window_size.x * 0.5f,
                                      pos.y + window_size.y * 0.5f + size * 0.34f, hud::text_colour, label);
            }
            ImGui::End();
            ImGui::PopStyleVar();
        }
        {
            // The tape window: the file rolling now, and the RTS installation's tapes.
            static const std::filesystem::path none;
            const bool takes = net_ && net_->takes_tapes();
            tape_view_.draw(train_ && train_->tape_rolling() ? train_->tape_path() : none, content_.root(),
                            takes ? std::function<void(const std::filesystem::path&)>([this](const std::filesystem::path& tape) {
                                tape_handin_.hand_in(tape);
                                tape_handin_.open();
                            })
                                  : std::function<void(const std::filesystem::path&)>());
            if (net_ && !net_->console())
                if (const auto tape = tape_handin_.draw(takes, tape_trip_over_ > 3.0)) tape_view_.show(*tape);
        }
        if (net_ && !net_->console() && train_) draw_signal_report();
        desks_.draw(train_ ? train_->cab_hands() : nullptr);
        // The game's HUD: not in the map editor's Edit tab.
        if (!editor_edit_) {
            if (train_) train_->draw_hud();
            if (cargo_ && train_) {
                cargo_->draw_ui(*train_);
                works_.draw_ui(cargo_->works_on(), cargo_->catalog());
            }
            if (activity_) activity_->draw();
        }
        if (developer_mode()) content_.draw_overlay(library_.get()); // the content: VFS, hot reload
#endif
    }

private:
    static constexpr int tile_radius = 1;

#ifdef OPENRTS_HAS_IMGUI
    // A route built from an openRTS project (docs/editor.md, 2.4): its
    // build here and the server's compared once the server answered the
    // hello; another build is said in the chat (the world may differ).
    void check_route_build() const {
        if (route_build_checked_ || !net_->hello_answered()) return;
        route_build_checked_ = true;
        const auto here = assets::read_route_manifest(*content_.vfs(), route_);
        const auto& there = net_->server_route_hash();
        std::string line;
        if (here && there && here->hash != *there)
            line = trf("The route %s here is another build than the server's (here build %u): update it to play the same world.",
                       here->id.c_str(), here->build);
        else if (here && !there)
            line = trf("The route %s here is built from an openRTS project, the server's is not.", here->id.c_str());
        else if (!here && there)
            line = tr("The server's route is built from an openRTS project, the one here is not.");
        if (line.empty()) return;
        std::cout << line << std::endl;
        chat_.note(line, ImGui::GetTime());
    }
    mutable bool route_build_checked_ = false;

    // The connection to the server ended (NetSession::down): the server's
    // goodbye says why. Let go for a reason of its own (a kick, a flood,
    // the server stopping, the nick logged in elsewhere): said, as before.
    // Else (the link broke, the server or we heard nothing for too long,
    // TCP stuck): logged in again by itself for a minute, the world kept
    // meanwhile (2026-12-20); only then said.
    void watch_connection() {
        if (rejoin_) {
            if (auto joined = rejoin_->take()) {
                const int attempts = rejoin_->attempt();
                rejoin_.reset();
                net_->restart(std::move(joined->connection), std::move(joined->snapshot), std::move(joined->early), *train_);
                down_seen_ = false;
                std::cout << trf("net: the connection to the server is back (attempt %d)", attempts) << std::endl;
                chat_.note(tr("The connection to the server is back."), ImGui::GetTime());
            } else if (rejoin_->failed()) {
                std::cout << trf("net: the game could not log in again: %s", rejoin_->failure().c_str()) << std::endl;
                gone_try_ = rejoin_->failure();
                rejoin_.reset();
                gone_decided_ = true;
            }
            return;
        }
        if (!net_->down() || down_seen_) return;
        down_seen_ = true;
        const auto bye = net_->bye();
        gone_text_ = bye ? bye->text : std::string();
        gone_detail_ = "lost";
        bool again = true;
        if (bye) {
            switch (bye->reason) {
            case net::v2::ByeReason::kicked: gone_detail_ = "kicked"; again = false; break;
            case net::v2::ByeReason::flooding: gone_detail_ = "flooding"; again = false; break;
            case net::v2::ByeReason::server_stops: gone_detail_ = "stops"; again = false; break;
            case net::v2::ByeReason::taken_over: gone_detail_ = "taken-over"; again = false; break;
            case net::v2::ByeReason::timed_out: gone_detail_ = "timed-out"; break;
            default: break;
            }
        }
        switch (net_->drop()) {
        case net::RtsConnection::Drop::silence: std::cout << tr("net: nothing came from the server for too long") << std::endl; break;
        case net::RtsConnection::Drop::tcp_stalled: std::cout << tr("net: TCP stuck while UDP came from the server") << std::endl; break;
        default: break;
        }
        if (!again || content_.server_address().empty() || content_.server_nick().empty()) {
            gone_decided_ = true;
            return;
        }
        std::cout << tr("net: the connection to the server is lost: logging in again") << std::endl;
        rejoin_ = std::make_unique<NetRejoin>(NetRejoin::Ask{.address = content_.server_address(),
                                                             .nick = content_.server_nick(),
                                                             .password = content_.server_password(),
                                                             .program = "openRTS " + std::string(core::version_text()),
                                                             .console = content_.console()});
    }

    // Logging in again: a line in the middle of the screen, the world as it is.
    void draw_reconnecting() const {
        ImGui::SetNextWindowPos(ui::game_view().at(0.5f, 0.2f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ui::keep_in_game_view("###reconnecting");
        ImGui::Begin(tr("The connection###reconnecting"), nullptr,
                     ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                         ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
        ImGui::TextUnformatted(trf("The connection to the server is lost, reconnecting... (attempt %d)", rejoin_->attempt()).c_str());
        ImGui::End();
    }

    // The server of the network game is gone (it stopped, or the connection
    // broke): a window says so in the middle of the screen; the game goes
    // back to the menu in 15 s, or at once, or stays to look round the world.
    void draw_server_gone() const {
        const double now = ImGui::GetTime();
        if (!server_gone_at_) {
            server_gone_at_ = now;
            std::cout << "status: server_gone " << gone_detail_ << std::endl;
        }
        if (stay_) return;
        constexpr double wait = 15.0;
        const double left = wait - (now - *server_gone_at_);
        if (left <= 0.0) leave_ = true;
        const auto view = ui::game_view();
        const float width = std::clamp(view.size.x * 0.38f, 420.0f, 560.0f);
        ImGui::SetNextWindowPos(view.at(0.5f, 0.42f), ImGuiCond_Always, ImVec2{0.5f, 0.5f});
        ImGui::SetNextWindowSizeConstraints(ImVec2{width, 0.0f}, ImVec2{width, view.size.y * 0.8f});
        hud::push_window_style(24.0f, 20.0f);
        ImGui::SetNextWindowBgAlpha(0.0f);
        ui::keep_in_game_view("###server_gone"); // in the map editor: inside the game's picture
        if (ImGui::Begin("###server_gone", nullptr,
                         ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                             ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav |
                             ImGuiWindowFlags_NoBackground)) {
            hud::push_window_font();
            hud::plate(ImGui::GetWindowDrawList(), ImGui::GetWindowPos(), ImGui::GetWindowSize());
            hud::heading(tr("The server is gone"), 22.0f);
            ImGui::Separator();
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextUnformatted(tr("The connection to the server is lost: it stopped, or the network broke."));
            ImGui::TextUnformatted(tr("The network game is over."));
            ImGui::PopTextWrapPos();
            ImGui::Spacing();
            const float gap = ImGui::GetStyle().ItemSpacing.x;
            const float button_width = (ImGui::GetContentRegionAvail().x - gap) * 0.5f;
            if (ImGui::Button(trf("To the menu (in %.0f s)", (std::max)(0.0, std::ceil(left))).c_str(),
                              ImVec2{button_width, 34.0f}))
                leave_ = true;
            ImGui::SameLine();
            if (ImGui::Button(tr("Stay and look round"), ImVec2{button_width, 34.0f})) stay_ = true;
            hud::pop_window_font();
        }
        ImGui::End();
        hud::pop_window_style();
    }
#endif
    mutable std::optional<double> server_gone_at_;
    mutable bool stay_ = false;
    mutable bool leave_ = false;
    // The connection's end (watch_connection): seen, the game logging in
    // again meanwhile, said (and why: the launcher's word, the server's text).
    bool down_seen_ = false;
    std::unique_ptr<NetRejoin> rejoin_;
    bool gone_decided_ = false;
    std::string gone_detail_ = "lost";
    std::string gone_text_;
    std::string gone_try_; // why logging in again failed

    static constexpr int terrain_radius = 2;
    // The nearest the loaded terrain ends (m): its tiles round the eye's.
    static constexpr float land_end = static_cast<float>(terrain_radius) * 2048.0f;

    // Terrain height at the route start (the scene origin), 0 without terrain.
    [[nodiscard]] float start_ground_height() const {
        // On the terrain's own triangles (assets::HeightField), as it is drawn.
        const assets::HeightField ground(assets::HeightField::route_tiles(*content_.vfs(), route_));
        const auto height = ground.height(origin_.tile_x, origin_.tile_z, origin_.x, origin_.z);
        return height ? *height - static_cast<float>(origin_.y) : 0.0f;
    }

    // Switches the environment file and terrain textures when the season or
    // weather changes, as RTS selects them from the .trk Environment block.
    void apply_conditions(const renderer::rts::Season season, const renderer::rts::Weather weather) {
        if (conditions_ && conditions_->first == season && conditions_->second == weather) return;
        conditions_ = std::pair{season, weather};
        if (terrain_) terrain_->set_conditions(season, weather);

        const auto* entry = find_environment(renderer::rts::environment_condition(season, weather));
        if (!entry) entry = environments_.empty() ? nullptr : &environments_.front();
        environment_name_ = entry ? entry->file : std::string{};
        environment_ = nullptr;
        sky_simulation_.reset();
        sky_state_.reset();

        const auto envfiles = child(route_, "ENVFILES");
        if (entry) {
            auto [it, inserted] = loaded_environments_.try_emplace(entry->file);
            if (inserted) {
                it->second = formats::load_environment(*content_.vfs(), child(envfiles, entry->file));
                if (!it->second.ok()) std::cout << trf("environment '%s' not loaded: %s", entry->file.c_str(), it->second.error.c_str()) << '\n';
            }
            if (it->second.ok()) environment_ = &it->second;
        }
        if (!environment_) {
            // None of its own (a route made in the map editor), or it does
            // not read: openRTS's, said once.
            environment_ = &builtin_environment();
            environment_name_ = "openRTS";
            if (!builtin_environment_said_) std::cout << tr("environment: the route has none of its own, openRTS's sun and sky are used") << '\n';
            builtin_environment_said_ = true;
        }
        sky_simulation_.emplace(*environment_);
        if (terrain_) {
            // The environment's water over the water patches (RTS 0x4A2144).
            terrain_->set_water(environment_->water ? &*environment_->water : nullptr,
                                {child(envfiles, "TEXTURES"), *core::VirtualPath::parse("GLOBAL/TEXTURES")});
        }
        // The wind near the ground: the environment's (--wind's speed), or
        // the player's or the server's set by hand (refresh_wind keeps it).
        const auto wind = wind_now();
        wind_key_.reset();
        if (precipitation_) {
            precipitation_->set_environment(environment_->precipitation ? &*environment_->precipitation : nullptr, wind,
                                            {child(envfiles, "TEXTURES"), *core::VirtualPath::parse("GLOBAL/TEXTURES")});
        }
        if (smoke_) smoke_->set_wind(wind);
        if (snow_dust_) snow_dust_->set_wind(wind);
        if (sky_renderer_) {
            sky_renderer_->load(*environment_, *content_.vfs(),
                                {child(envfiles, "TEXTURES"), *core::VirtualPath::parse("GLOBAL/TEXTURES")});
        }
    }

    [[nodiscard]] const formats::RouteEnvironment* find_environment(const std::string_view condition) const {
        const auto it = std::find_if(environments_.begin(), environments_.end(), [&](const auto& entry) {
            return entry.condition.size() == condition.size()
                && std::equal(entry.condition.begin(), entry.condition.end(), condition.begin(), [](char a, char b) {
                       return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
                   });
        });
        return it == environments_.end() ? nullptr : &*it;
    }
    static float draw_distance_now() { return std::clamp(world_draw_distance(), 500.0f, 4000.0f); }

    // Horizontal-only distance test, matching a ground-level view range.
    [[nodiscard]] static bool beyond_draw_distance(const glm::vec3& center, const float radius, const glm::vec3& eye) {
        const auto dx = center.x - eye.x;
        const auto dz = center.z - eye.z;
        const auto limit = draw_distance_now() + radius;
        return dx * dx + dz * dz > limit * limit;
    }

    ContentView content_;
    std::future<bool> mounting_; // editor_route_built; before content_ goes
    core::VirtualPath route_;
    formats::RoutePosition origin_;
    formats::RouteGeo geo_; // where the route is on the globe
    std::vector<formats::RouteEnvironment> environments_;
    std::map<std::string, formats::EnvironmentDefinition> loaded_environments_;
    std::optional<std::pair<renderer::rts::Season, renderer::rts::Weather>> conditions_;
    const formats::EnvironmentDefinition* environment_ = nullptr;
    std::string environment_name_;
    bool builtin_environment_said_ = false;
    std::unique_ptr<renderer::TerrainRenderer> terrain_;
    audio::AudioEngine* audio_ = nullptr;
    std::unique_ptr<audio::WorldSounds> world_sounds_;
    // Debug switch in the overlay; the overlay callback is const.
    mutable bool culling_ = true;

    // Floating origin: positions are floats relative to origin_, which at
    // 100+ km (Kuban: 132 km from RouteStart) step by centimetres and make
    // everything shake. When the camera is more than 1 km from the origin,
    // the origin moves under it (whole metres, same height) and every part
    // of the scene follows.
    // The rain or the snow heard (RTS 0x55859C: the environment's sound, else
    // rain_ex.sms / snow_ex.sms), while it falls.
    // In the cab RTS plays the outside sound too, through the room's doors
    // and windows: rain_in / snow_in list only CabCam and PassengerCam, which
    // RTS starts for the player's train's objects, never for the weather's
    // (0x44AB7C), so they stay silent (docs/sound.md). openRTS (the "Rain on
    // the body inside" sound setting, on by default): in the train's cab or
    // salon they play as well, the drops on the roof, at the listener.
    struct WeatherSound {
        std::shared_ptr<const formats::SoundScript> script;
        std::unique_ptr<audio::SoundInstance> sound;
        bool snow = false;
        bool missing = false; // no such script: not looked for again until the weather changes
    };
    void weather_load(WeatherSound& slot, const bool snow, const bool inside) {
        slot = {};
        slot.snow = snow;
        const std::string name = std::string(snow ? "snow" : "rain") + (inside ? "_in.sms" : "_ex.sms");
        std::vector<core::VirtualPath> candidates{child(child(route_, "SOUND"), name)};
        if (const auto global = core::VirtualPath::parse("SOUND/" + name)) candidates.push_back(*global);
        for (const auto& candidate : candidates) {
            if (!assets::exists(*content_.vfs(), candidate)) continue;
            auto script = std::make_shared<formats::SoundScript>(formats::load_sound_script(*content_.vfs(), candidate));
            const auto* group = script->ok() ? script->select_group(formats::SoundOwner::environment) : nullptr;
            if (!group) continue;
            if (!weather_bank_) weather_bank_ = std::make_unique<audio::SoundBank>(content_.vfs());
            auto lookup = [this, candidate](const std::string& file) -> std::shared_ptr<const audio::AudioClip> {
                const auto found = audio::find_sound_file(*content_.vfs(), candidate, file);
                return found ? weather_bank_->get(*found) : nullptr;
            };
            slot.script = std::move(script);
            slot.sound = std::make_unique<audio::SoundInstance>(slot.script, *group, formats::SoundOwner::environment, std::move(lookup),
                                                                inside ? 8u : 7u);
            return;
        }
        slot.missing = true;
    }
    void weather_stop(WeatherSound& slot) {
        if (slot.sound && audio_) slot.sound->stop(*audio_);
        slot = {};
    }
    void update_weather_sound(const float elapsed, const glm::vec3& eye, const float gain) {
        const bool falling = audio_ && precipitation_ && precipitation_->drops() > 0;
        const bool snow = precipitation_ && precipitation_->snow();
        // The dynamic weather's light rain is quieter, its heavy one louder.
        const float amount = dynamic_weather_ ? std::clamp(0.3f + 0.8f * weather_cycle().shown.precipitation, 0.3f, 1.1f) : 1.0f;
        if ((weather_out_.sound || weather_out_.missing) && (!falling || snow != weather_out_.snow)) weather_stop(weather_out_);
        const auto camera = train_ ? train_->sound_camera() : audio::SoundCamera::external;
        const bool inside = falling && sound_extras().rain_inside && camera != audio::SoundCamera::external;
        if ((weather_in_.sound || weather_in_.missing) && (!inside || snow != weather_in_.snow)) weather_stop(weather_in_);
        if (!falling) return;
        if (!weather_out_.sound && !weather_out_.missing) weather_load(weather_out_, snow, false);
        if (weather_out_.sound) {
            audio::SoundInputs inputs{.camera = audio::SoundCamera::external, .position = eye};
            inputs.gain = gain * amount;
            weather_out_.sound->update(elapsed, inputs, *audio_);
        }
        if (!inside) return;
        if (!weather_in_.sound && !weather_in_.missing) weather_load(weather_in_, snow, true);
        if (weather_in_.sound) {
            audio::SoundInputs inputs{.camera = camera, .position = eye};
            inputs.gain = amount;
            inputs.at_listener = true;
            weather_in_.sound->update(elapsed, inputs, *audio_);
        }
    }

    // `other`: a second camera kept in the same space (the map editor's
    // Play tab's camera while its Edit tab shows).
    void rebase_near(ViewerCamera& camera, ViewerCamera* other = nullptr) {
        constexpr float rebase_distance = 1000.0f;
        const auto eye = camera.eye();
        if (std::abs(eye.x) < rebase_distance && std::abs(eye.z) < rebase_distance) return;
        const glm::vec3 shift{std::round(eye.x), 0.0f, std::round(eye.z)};
        origin_ = renderer::route_position(shift, origin_);
        camera.position -= shift;
        camera.target -= shift;
        if (other) {
            other->position -= shift;
            other->target -= shift;
        }
        if (streamer_) streamer_->set_origin(origin_);
        grass_blockers_generation_ = ~std::uint64_t{0}; // those round the eye here
        if (terrain_) terrain_->set_origin(origin_);
        if (track_) track_->set_origin(origin_);
        if (train_) train_->set_origin(origin_);
        if (signals_) signals_->set_origin(origin_);
        if (roads_) roads_->set_origin(origin_);
        if (stores_) stores_->set_origin(origin_);
        if (smoke_) smoke_->set_origin_shift(shift);
        if (snow_dust_) snow_dust_->set_origin_shift(shift);
        if (precipitation_) precipitation_->set_origin_shift(shift);
        if (world_sounds_) world_sounds_->set_origin(origin_);
    }
    // The map editor (SceneInput::editor...), as the last update said.
    bool editor_ = false;
    bool editor_edit_ = false;
    bool editor_grid_ = false;
    bool editor_tile_borders_ = false;
    bool editor_selection_ = true;
    bool editor_objects_ = false;           // the editor's live world
    std::vector<EditorMark> editor_marks_; // its chosen objects

    // The ground's height under a point of the scene, else `otherwise`.
    [[nodiscard]] float ground_or(const float x, const float z, const float otherwise) const {
        if (train_) {
            if (const auto ground = train_->ground_at({x, 0.0f, z})) return *ground;
        }
        return otherwise;
    }

    // The consist editor's chosen cars on the track (docs/consist-editor.md):
    // their models' boxes, the active one brighter.
    void add_consist_marks() const {
        if (!train_ || !library_ || editor_consist_id_ == 0 || editor_consist_marks_.empty()) return;
        static constexpr int edges[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
        const auto cars = train_->inspected_cars(editor_consist_id_);
        for (std::size_t i = 0; i < editor_consist_marks_.size(); ++i) {
            const auto place = editor_consist_marks_[i];
            if (place >= cars.size() || !cars[place].transform || cars[place].shape.empty()) continue;
            const auto* model = library_->find(cars[place].shape);
            if (!model || model->bounds().radius <= 0.0f) continue;
            const auto bounds = model->bounds();
            glm::vec3 corners[8];
            for (int k = 0; k < 8; ++k) {
                const glm::vec3 local{(k & 1) ? bounds.max.x : bounds.min.x, (k & 2) ? bounds.max.y : bounds.min.y, (k & 4) ? bounds.max.z : bounds.min.z};
                corners[k] = glm::vec3{*cars[place].transform * glm::vec4{local, 1.0f}};
            }
            const bool active = i + 1 == editor_consist_marks_.size();
            for (const auto& edge : edges) pending_lines_.push_back({corners[edge[0]], corners[edge[1]], active ? 0xff20e0ffu : 0xffffa040u, active ? 2.5f : 1.8f});
        }
    }

    // The map editor's helper lines in the Edit tab: a grid of 5 m round the
    // camera's foot and the 2048 m tiles' borders near it, laid over the
    // ground, seen through nothing (drawn with the scene's depth).
    // The live world's chosen objects (docs/editor.md 3.1): a world object's
    // box by its model, the active one brighter; one without a model a cross;
    // a prefab's copy one box round all that stands in it.
    void add_editor_marks() const {
        if (!streamer_ || !library_ || editor_marks_.empty()) return;
        constexpr double tile_size = formats::route_tile_size;
        // They as they are drawn, by their tile and UiD: one look for all.
        const auto key_of = [](const std::int32_t tile_x, const std::int32_t tile_z, const std::uint32_t uid) {
            return std::uint64_t{uid} | std::uint64_t{static_cast<std::uint16_t>(tile_x)} << 32 | std::uint64_t{static_cast<std::uint16_t>(tile_z)} << 48;
        };
        std::unordered_map<std::uint64_t, const renderer::StreamedInstance*> drawn;
        glm::ivec2 low_tile{(std::numeric_limits<int>::max)()}, high_tile{std::numeric_limits<int>::lowest()}; // the marks'
        for (const auto& mark : editor_marks_) {
            if (mark.uid == 0) continue;
            drawn.emplace(key_of(mark.tile_x, mark.tile_z, mark.uid), nullptr);
            low_tile = glm::min(low_tile, glm::ivec2{mark.tile_x, mark.tile_z});
            high_tile = glm::max(high_tile, glm::ivec2{mark.tile_x, mark.tile_z});
        }
        if (!drawn.empty())
            for (const auto& v : streamer_->visible_instances()) {
                if (v.world_tile_x < low_tile.x || v.world_tile_x > high_tile.x || v.world_tile_z < low_tile.y || v.world_tile_z > high_tile.y) continue;
                if (const auto it = drawn.find(key_of(v.world_tile_x, v.world_tile_z, v.uid)); it != drawn.end() && !it->second) it->second = &v;
            }
        using Corners = std::array<glm::vec3, 8>;
        const auto corners_between = [](const glm::vec3& low, const glm::vec3& high) {
            Corners out;
            for (std::size_t k = 0; k < out.size(); ++k) out[k] = {(k & 1) ? high.x : low.x, (k & 2) ? high.y : low.y, (k & 4) ? high.z : low.z};
            return out;
        };
        // Its model's box in the scene (none: not drawn now).
        const auto box_of = [&](const EditorMark& mark) -> std::optional<Corners> {
            const auto it = mark.uid != 0 ? drawn.find(key_of(mark.tile_x, mark.tile_z, mark.uid)) : drawn.end();
            const auto* instance = it != drawn.end() ? it->second : nullptr;
            const auto* model = instance ? library_->find(instance->source_path) : nullptr;
            if (!model || model->bounds().radius <= 0.0f) return std::nullopt;
            auto corners = corners_between(model->bounds().min, model->bounds().max);
            for (auto& corner : corners) corner = glm::vec3{instance->transform * glm::vec4{corner, 1.0f}};
            return corners;
        };
        const auto add_box = [this](const Corners& corners, const std::uint32_t colour, const float width) {
            static constexpr int edges[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3}, {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
            for (const auto& edge : edges) pending_lines_.push_back({corners[edge[0]], corners[edge[1]], colour, width});
        };
        for (std::size_t i = 0; i < editor_marks_.size(); ++i) {
            const auto& mark = editor_marks_[i];
            if (mark.within) continue; // in its copy's box
            const std::uint32_t colour = mark.open ? 0xffffc785u : mark.active ? 0xff20e0ffu : 0xffffa040u;
            const float width = mark.open ? 1.2f : mark.active ? 2.5f : 1.8f;
            const glm::vec3 at{static_cast<float>((mark.place.tile_x - origin_.tile_x) * tile_size + mark.place.x - origin_.x),
                               static_cast<float>(mark.place.y - origin_.y),
                               static_cast<float>((mark.place.tile_z - origin_.tile_z) * tile_size + mark.place.z - origin_.z)};
            if (mark.whole) {
                // Along the copy's own axes, a little air round it.
                const auto turn = glm::mat3_cast(mark.rotation), back = glm::transpose(turn);
                glm::vec3 low{(std::numeric_limits<float>::max)()}, high{std::numeric_limits<float>::lowest()};
                for (std::size_t k = i + 1; k < editor_marks_.size() && editor_marks_[k].within; ++k)
                    if (const auto box = box_of(editor_marks_[k]))
                        for (const auto& corner : *box) {
                            low = glm::min(low, back * (corner - at));
                            high = glm::max(high, back * (corner - at));
                        }
                if (low.x <= high.x) {
                    auto corners = corners_between(low - 0.1f, high + 0.1f);
                    for (auto& corner : corners) corner = at + turn * corner;
                    add_box(corners, colour, width);
                    continue;
                }
            } else if (const auto box = box_of(mark)) {
                add_box(*box, colour, width);
                continue;
            }
            // A cross of its axes, a metre each way.
            for (int axis = 0; axis < 3; ++axis) {
                glm::vec3 d{0.0f};
                d[axis] = 1.0f;
                d = mark.rotation * d;
                pending_lines_.push_back({at - d, at + d, colour, width});
            }
        }
    }

    // The editor's live world.
    [[nodiscard]] std::shared_ptr<assets::RouteContent> editor_route_content() const override {
        if (!streamer_ || !content_.vfs()) return nullptr;
        return assets::RouteContent::open(*content_.vfs(), route_);
    }

    void apply_editor_changes(const std::span<const renderer::StreamedChange> changes) override {
        if (!streamer_ || changes.empty()) return;
        streamer_->apply(changes);
        // A forest, a transfer, a dynamic track: their models built again.
        if (library_) {
            const auto rebuilt = streamer_->take_rebuilt_models();
            if (!rebuilt.empty()) library_->notify_changes(rebuilt);
            if (const auto roads = streamer_->take_changed_structures(); !roads.empty()) {
                changed_structures_.insert(changed_structures_.end(), roads.begin(), roads.end());
                structures_changed_ = std::chrono::steady_clock::now();
            }
        }
        // The grass's blockers looked for again (the still objects see the
        // change themselves, StillObjects::refresh).
        grass_blockers_generation_ = ~std::uint64_t{0};
    }

#ifdef OPENRTS_HAS_IMGUI
    // The map editor's ground (3.3): drawn by the terrain's own renderer
    // (its heights, or its weights and holes, by the rectangle; the whole
    // tile at a stroke's end), stood on through the trains' ground. No
    // tile: no ground there (a made tile undone, a tile removed), the
    // trains' ground a hole over it.
    void apply_editor_terrain(const editor::TerrainUpdate& update) override {
        const std::pair key{update.tile_x, update.tile_z};
        if (!update.tile) {
            if (terrain_) terrain_->set_no_tile(update.tile_x, update.tile_z);
            edited_ground_.erase(key);
            removed_ground_.insert(key);
            if (own_ground_) own_ground_->forget(update.tile_x, update.tile_z);
            if (train_) {
                auto none = std::make_shared<assets::HeightGrid>();
                none->samples = 2;
                none->cells = 1;
                none->spacing = assets::terrain_tile_size;
                none->heights.assign(4, 0.0f);
                none->holes.assign(1, 1);
                train_->set_ground_tile(update.tile_x, update.tile_z, std::move(none));
            }
            return;
        }
        const auto& tile = *update.tile;
        if (terrain_) {
            if (update.whole) {
                terrain_->set_own_tile(update.tile);
            } else {
                if (update.heights) terrain_->update_own_heights(update.tile, update.row0, update.column0, update.rows, update.columns);
                if (update.cells) terrain_->update_own_cells(update.tile, update.row0, update.column0, update.rows, update.columns);
            }
        }
        removed_ground_.erase(key);
        auto& grid = edited_ground_[key];
        if (update.whole || !grid || grid->heights.size() != tile.heights.size()) {
            grid = std::make_shared<assets::HeightGrid>(assets::height_grid(tile));
            if (own_ground_) own_ground_->forget(update.tile_x, update.tile_z);
            if (train_) train_->set_ground_tile(update.tile_x, update.tile_z, grid);
            return;
        }
        // In place (the trains' ground holds the same grid): the rectangle's
        // samples, the holes.
        if (update.heights) {
            const auto samples = assets::terrain_samples;
            const auto r1 = (std::min)(update.row0 + update.rows, assets::terrain_cells), c1 = (std::min)(update.column0 + update.columns, assets::terrain_cells);
            for (auto r = update.row0; r <= r1; ++r)
                for (auto c = update.column0; c <= c1; ++c) grid->heights[static_cast<std::size_t>(r) * samples + c] = tile.height(r, c);
        }
        if (update.cells) grid->holes = tile.holes;
    }
    [[nodiscard]] bool take_terrain_files_changed() override { return std::exchange(terrain_files_changed_, false); }
    std::map<std::pair<std::int32_t, std::int32_t>, std::shared_ptr<assets::HeightGrid>> edited_ground_;
    std::set<std::pair<std::int32_t, std::int32_t>> removed_ground_; // the editor's tiles taken off: no ground there
#else
    [[nodiscard]] bool take_terrain_files_changed() override { return std::exchange(terrain_files_changed_, false); }
#endif
    bool terrain_files_changed_ = false;
    void show_bare_ground(const bool on) override { bare_ground_ = on; }
    // The ground asked with no trains' view (editor_ground): a route with no track.
    mutable std::unique_ptr<assets::HeightField> own_ground_;

    [[nodiscard]] std::vector<EditorObjectId> editor_object_ids() const override {
        std::vector<EditorObjectId> ids;
        if (!streamer_) return ids;
        const auto& visible = streamer_->visible_instances();
        ids.reserve(visible.size());
        for (const auto& v : visible) ids.push_back({v.world_tile_x, v.world_tile_z, v.uid});
        return ids;
    }

    [[nodiscard]] std::optional<float> editor_ground(const glm::vec3& local) const override {
        if (train_) return train_->ground_at(local);
        // No trains' view: a route with no track yet (one made from nothing
        // in the map editor). Its ground all the same, so that the first
        // track and objects land on it: the editor's tiles first, a removed
        // one no ground, else the route's files.
        if (!own_ground_)
            own_ground_ = std::make_unique<assets::HeightField>(
                [this, route = assets::HeightField::route_tiles(*content_.vfs(), route_)](const std::int32_t x, const std::int32_t z)
                    -> std::shared_ptr<const assets::HeightGrid> {
#ifdef OPENRTS_HAS_IMGUI
                    if (const auto it = edited_ground_.find({x, z}); it != edited_ground_.end()) return it->second;
                    if (removed_ground_.contains({x, z})) return nullptr;
#endif
                    return route(x, z);
                });
        constexpr double tile_size = formats::route_tile_size;
        const double absolute_x = static_cast<double>(origin_.tile_x) * tile_size + origin_.x + local.x;
        const double absolute_z = static_cast<double>(origin_.tile_z) * tile_size + origin_.z + local.z;
        const auto tile_x = static_cast<std::int32_t>(std::floor((absolute_x + tile_size * 0.5) / tile_size));
        const auto tile_z = static_cast<std::int32_t>(std::floor((absolute_z + tile_size * 0.5) / tile_size));
        const auto height = own_ground_->height(tile_x, tile_z, absolute_x - static_cast<double>(tile_x) * tile_size,
                                                absolute_z - static_cast<double>(tile_z) * tile_size);
        if (!height) return std::nullopt;
        return *height - static_cast<float>(origin_.y);
    }

    void show_signals(std::shared_ptr<const editor::SignalsShown> signals) override {
        if (signals_) signals_->show(std::move(signals));
    }

    [[nodiscard]] std::optional<std::pair<glm::vec3, float>> editor_track_near(const glm::vec3& local, const float metres) const override {
        if (!track_) return std::nullopt;
        constexpr double tile_size = formats::route_tile_size;
        auto& network = const_cast<TrackView&>(*track_).network();
        const double x = origin_.x + local.x, z = origin_.z + local.z;
        const auto tx = static_cast<std::int32_t>(std::floor((x + tile_size * 0.5) / tile_size));
        const auto tz = static_cast<std::int32_t>(std::floor((z + tile_size * 0.5) / tile_size));
        simulation::TrackPoint target;
        target.tile_x = origin_.tile_x + tx;
        target.tile_z = origin_.tile_z + tz;
        target.x = x - tx * tile_size;
        target.y = origin_.y + local.y;
        target.z = z - tz * tile_size;
        const auto found = network.locate(target, metres);
        if (!found) return std::nullopt;
        const auto point = network.point(found->node, found->offset);
        if (!point) return std::nullopt;
        const glm::vec3 at{static_cast<float>((point->tile_x - origin_.tile_x) * tile_size + point->x - origin_.x),
                           static_cast<float>(point->y - origin_.y),
                           static_cast<float>((point->tile_z - origin_.tile_z) * tile_size + point->z - origin_.z)};
        return std::pair{at, point->heading};
    }

    [[nodiscard]] std::string editor_show_consist(const std::filesystem::path& file, const glm::vec3& near,
                                                  std::optional<std::pair<glm::vec3, glm::vec3>>& look) override {
        if (!train_ || !track_ || !loading_.done) return tr("the route is not loaded yet");
        if (editor_consist_id_ != 0) {
            if (train_->remove_train(editor_consist_id_)) std::cout << tr("editor: the consist taken off the track") << std::endl;
            editor_consist_id_ = 0;
        }
        if (file.empty()) {
            editor_consist_where_.reset();
            return {};
        }
        constexpr double tile_size = formats::route_tile_size;
        constexpr int reach = 2000; // m
        auto& network = track_->network();
        const bool again = editor_consist_where_.has_value();
        simulation::TrackLocation where;
        if (again) {
            where = *editor_consist_where_;
        } else {
            const double x = origin_.x + near.x, z = origin_.z + near.z;
            const auto tx = static_cast<std::int32_t>(std::floor((x + tile_size * 0.5) / tile_size));
            const auto tz = static_cast<std::int32_t>(std::floor((z + tile_size * 0.5) / tile_size));
            simulation::TrackPoint target;
            target.tile_x = origin_.tile_x + tx;
            target.tile_z = origin_.tile_z + tz;
            target.x = x - tx * tile_size;
            target.y = origin_.y + near.y;
            target.z = z - tz * tile_size;
            const auto found = network.locate(target, reach);
            if (!found) return trf("no track within %d m of the Edit camera", reach);
            where = {found->node, found->offset, true};
        }
        // Its front there, its cars behind it: along the track, else against it.
        const auto name = core::path_text(file);
        std::string error;
        std::uint64_t id = 0;
        double length = 0.0;
        simulation::TrackPoint head, tail;
        for (int attempt = 0; attempt < (again ? 1 : 2); ++attempt) {
            if (attempt == 1) where.forward = !where.forward;
            error = train_->put_asleep(name, where, id, length, head, tail);
            if (error.empty()) break;
        }
        if (!error.empty()) return error;
        editor_consist_id_ = id;
        editor_consist_where_ = where;
        std::cout << trf("editor: the consist put on the track (%.0f m)", length) << std::endl;
        // Looked at anew when first put down and when it grew or shrank
        // (an edit that keeps its length leaves the view where it is).
        if (again && std::abs(length - editor_consist_length_) < 0.5) return {};
        editor_consist_length_ = length;
        const auto local = [&](const simulation::TrackPoint& point) {
            return glm::vec3{static_cast<float>((point.tile_x - origin_.tile_x) * tile_size + point.x - origin_.x), static_cast<float>(point.y - origin_.y),
                             static_cast<float>((point.tile_z - origin_.tile_z) * tile_size + point.z - origin_.z)};
        };
        const auto front = local(head), rear = local(tail);
        glm::vec3 along{front.x - rear.x, 0.0f, front.z - rear.z};
        if (glm::dot(along, along) < 1.0f) return {};
        along = glm::normalize(along);
        // The head to the left of the view, as the window's side view has it
        // (the screen's right is {-cos yaw, 0, sin yaw}: ViewerCamera::move).
        const glm::vec3 side{-along.z, 0.0f, along.x};
        const auto middle = (front + rear) * 0.5f;
        const float away = std::clamp(glm::distance(front, rear) * 0.75f, 30.0f, 600.0f);
        look = std::pair{middle + side * away + glm::vec3{0.0f, 4.0f + away * 0.12f, 0.0f}, middle + glm::vec3{0.0f, 2.0f, 0.0f}};
        return {};
    }

    void editor_hide_consist() override {
        if (!train_ || editor_consist_id_ == 0) return;
        (void)train_->remove_train(editor_consist_id_);
        editor_consist_id_ = 0;
    }

    [[nodiscard]] bool editor_consist_place(editor::PlayStart& start) override {
        if (!track_ || editor_consist_id_ == 0 || !editor_consist_where_) return false;
        const auto& where = *editor_consist_where_;
        const auto at = simulation::TrackTraveller(track_->network(), where.node, where.offset, where.forward).pose();
        start.kind = editor::PlayStart::Kind::place;
        start.place = {.tile_x = at.tile_x, .tile_z = at.tile_z, .x = at.x, .y = at.y, .z = at.z};
        start.heading = at.heading;
        return true;
    }

    void editor_mark_consist(const std::vector<std::size_t>& cars) override { editor_consist_marks_ = cars; }

    void editor_route_built(const std::filesystem::path& installation) override {
        // One after another; mounted already while the build only began it:
        // read again.
        mounting_ = std::async(std::launch::async, [before = std::move(mounting_), files = content_.vfs(), installation] {
            if (before.valid()) before.wait();
            return core::mount_new_built_routes(*files, installation) > 0 || core::reread_built_routes(*files, installation);
        });
    }
    void editor_car_companions(const std::map<std::string, std::string>& companions, const std::string& route) override {
        if (train_) train_->set_car_companions(companions, core::VirtualPath::parse(route).value_or(core::VirtualPath{}));
    }
    void editor_car_lamp(const std::string& folder, const std::string& name, const bool engine, const std::int32_t lamp) override {
        editor_lamp_ = lamp;
        if (lamp >= 0) editor_lamp_car_ = core::fold_case("TRAINS/TRAINSET/" + folder + "/" + name + (engine ? ".eng" : ".wag"));
    }
    [[nodiscard]] bool editor_cars_outdated() const override { return train_ && train_->cars_outdated(); }

    [[nodiscard]] std::optional<std::pair<std::size_t, float>> editor_consist_car_at(const float x, const float y, const bool through) const override {
        if (!train_ || editor_consist_id_ == 0) return std::nullopt;
        const auto direction = ray_at(x * 2.0f - 1.0f, 1.0f - y * 2.0f);
        if (!direction) return std::nullopt;
        const auto hit = inspector_.pick_car(last_eye_, *direction, inspector_world(), editor_consist_id_, through);
        if (!hit) return std::nullopt;
        // The ground before it hides it as an object does.
        if (!through) {
            constexpr int steps = 64;
            for (int i = 1; i < steps; ++i) {
                const auto at = last_eye_ + *direction * (hit->second * static_cast<float>(i) / steps);
                if (const auto ground = editor_ground(at); ground && at.y < *ground - 0.5f) return std::nullopt;
            }
        }
        // How far along it from the end towards the train's head: by where its
        // neighbour stands (the first car's: away from the second), alone by
        // its own front.
        const auto cars = train_->inspected_cars(editor_consist_id_);
        const auto place = hit->first;
        if (place >= cars.size() || !cars[place].transform) return std::pair{place, 0.0f};
        const auto& transform = *cars[place].transform;
        const auto* model = library_->find(cars[place].shape);
        const auto bounds = model ? model->bounds() : renderer::ModelBounds{};
        const float extent = bounds.max.z - bounds.min.z;
        if (extent < 0.1f) return std::pair{place, 0.0f};
        const glm::vec3 local{glm::inverse(transform) * glm::vec4{last_eye_ + *direction * hit->second, 1.0f}};
        const float from_back = std::clamp((local.z - bounds.min.z) / extent, 0.0f, 1.0f);
        const glm::vec3 centre{transform[3]}, front{transform[2]};
        glm::vec3 ahead = front;
        if (place > 0 && cars[place - 1].transform) ahead = glm::vec3{(*cars[place - 1].transform)[3]} - centre;
        else if (place + 1 < cars.size() && cars[place + 1].transform) ahead = centre - glm::vec3{(*cars[place + 1].transform)[3]};
        return std::pair{place, glm::dot(front, ahead) >= 0.0f ? 1.0f - from_back : from_back};
    }

    [[nodiscard]] bool editor_has_track() const override {
        if (!track_) return false;
        const auto& network = const_cast<TrackView&>(*track_).network();
        for (std::uint32_t i = 0; i < network.node_count(); ++i)
            if (const auto* node = network.node(i); node && node->kind == formats::TrackNodeKind::vector && !node->sections.empty()) return true;
        return false;
    }

#ifdef OPENRTS_HAS_IMGUI
    // A consist by its name: the one the built route carries, by its place in
    // the route (in the editor it is not over TRAINS), else the name itself.
    [[nodiscard]] std::string own_consist(const std::string& name) const {
        auto file = core::fold_case(name);
        if (!file.ends_with(".con")) file += ".con";
        if (const auto vfs = content_.vfs())
            for (const auto& path : assets::route_consists(*vfs, route_))
                if (core::fold_case(path.filename()) == file) return path.str();
        return name;
    }

    [[nodiscard]] std::string editor_play(const editor::PlayStart& start) override {
        using Kind = editor::PlayStart::Kind;
        if (net_) return {}; // the server's trains
        if (!train_ || !editor_has_track()) return tr("the route has no track: lay it (Track, Y) and build the route");
        if (!start.consist.empty()) {
            // The consist editor's, in place of the trains there are: Stop
            // puts them back.
            if (activity_) return tr("the scenario has its own trains");
            if (audio_) train_->stop_sound(*audio_);
            if (const auto error = train_->load(core::path_text(start.consist)); !error.empty()) return error;
        }
        // A scenario has its own trains.
        if (start.kind == Kind::as_is && (activity_ || (train_->loaded() && train_->placed()))) return {};
        std::string why;
        if (!train_->loaded()) {
            const auto consist = remembered("launcher_consist").value_or("");
            if (consist.empty()) why = tr("no consist chosen yet: Shift+Esc, Train, Consist");
            else if (const auto error = train_->load(own_consist(consist)); !error.empty()) why = trf("consist %s: %s", consist.c_str(), error.c_str());
        }
        // (One chosen later stands there too.)
        switch (start.kind) {
        case Kind::as_is:
            if (start.path.nodes.empty()) train_->request_start();
            else train_->request_start({.path = start.path, .place = {}, .heading = {}});
            break;
        case Kind::path: train_->request_start({.path = start.path, .place = {}, .heading = {}}); break;
        case Kind::place: train_->request_start({.path = {}, .place = start.place, .heading = start.heading}); break;
        }
        train_->set_start_view(TrainView::StartView::cab);
        return why;
    }
#endif

    [[nodiscard]] std::optional<std::pair<std::string, std::vector<formats::ShapeLight>>> editor_model_lamps(const std::string& model) const override {
        const auto vfs = content_.vfs();
        if (!vfs) return std::nullopt;
        const assets::ContentResolver resolver(vfs);
        const auto resolved = resolver.resolve(assets::AssetKind::shape, model, {.route_name = std::string(route_.filename())});
        if (!resolved.found()) return std::nullopt;
        const auto& shape = *resolved.resolved_path;
        // As the game has them: a model drawn, else its .openrts's (or
        // the inspector's held ones), else its .sd's.
        if (library_)
            if (const auto* drawn = library_->find(shape)) return std::pair{shape.str(), drawn->lights()};
        std::vector<formats::ShapeLight> lights;
        if (const auto description = formats::load_shape_description(*vfs, shape.with_extension(".sd")); description.ok())
            lights = description.value->lights;
        if (const auto own = renderer::find_shape_override(*vfs, shape); own.lights) lights = *own.lights;
        return std::pair{shape.str(), std::move(lights)};
    }

    void editor_set_model_lamps(const std::string& shape, const std::vector<formats::ShapeLight>& lights) override {
        const auto path = core::VirtualPath::parse(shape);
        const auto vfs = content_.vfs();
        if (!path || !vfs) return;
        // Held for this run over the file's (the models read later take
        // them), and the drawn model's at once.
        auto over = renderer::find_shape_override(*vfs, *path);
        over.lights = lights;
        renderer::hold_shape_override(*path, over);
        if (library_)
            if (auto* drawn = library_->find(*path)) drawn->set_lights(lights);
    }

    [[nodiscard]] std::string editor_unsaved_model() const override { return inspector_.unsaved_model(); }
    std::string editor_save_model() override { return inspector_.save_models(inspector_world()); }
    [[nodiscard]] std::vector<editor::ModelEdit> editor_model_edits() const override { return inspector_.edits(inspector_world()); }
    bool editor_put_model_back(const editor::ModelEdit& edit) override { return inspector_.put_back(inspector_world(), edit); }

    [[nodiscard]] std::optional<std::pair<glm::vec3, glm::vec3>> editor_model_box(const EditorObjectId& id) const override {
        if (!streamer_ || !library_) return std::nullopt;
        for (const auto& v : streamer_->visible_instances()) {
            if (v.uid != id.uid || v.world_tile_x != id.tile_x || v.world_tile_z != id.tile_z) continue;
            auto* model = library_->find(v.source_path);
            if (!model) return std::nullopt;
            const auto bounds = model->bounds();
            return std::pair{bounds.min, bounds.max};
        }
        return std::nullopt;
    }

    void add_editor_lines(const ViewerCamera& camera) const {
        const glm::vec3 eye = camera.eye();
        const float foot = ground_or(eye.x, eye.z, eye.y - 1.7f);
        const auto line_on_ground = [&](glm::vec3 a, glm::vec3 b, const float step, const std::uint32_t colour, const float thickness) {
            const float length = glm::distance(glm::vec2{a.x, a.z}, glm::vec2{b.x, b.z});
            const int pieces = (std::max)(1, static_cast<int>(std::ceil(length / step)));
            glm::vec3 from{a.x, ground_or(a.x, a.z, foot) + 0.05f, a.z};
            for (int i = 1; i <= pieces; ++i) {
                const float t = static_cast<float>(i) / static_cast<float>(pieces);
                const float x = a.x + (b.x - a.x) * t, z = a.z + (b.z - a.z) * t;
                const glm::vec3 to{x, ground_or(x, z, foot) + 0.05f, z};
                pending_lines_.push_back({from, to, colour, thickness});
                from = to;
            }
        };
        if (editor_grid_) {
            // Up to 100 m round the camera's foot, if the camera is not too high.
            constexpr float cell = 5.0f, reach = 100.0f;
            if (eye.y - foot < 400.0f) {
                const float x0 = std::floor((eye.x - reach) / cell) * cell, z0 = std::floor((eye.z - reach) / cell) * cell;
                const int count = static_cast<int>(2.0f * reach / cell);
                for (int i = 0; i <= count; ++i) {
                    const float x = x0 + static_cast<float>(i) * cell, z = z0 + static_cast<float>(i) * cell;
                    const std::uint32_t colour = 0x60ffffffu;
                    line_on_ground({x, 0.0f, z0}, {x, 0.0f, z0 + 2.0f * reach}, cell, colour, 1.0f);
                    line_on_ground({x0, 0.0f, z}, {x0 + 2.0f * reach, 0.0f, z}, cell, colour, 1.0f);
                }
            }
        }
        if (editor_tile_borders_) {
            // The scene's origin in metres of the whole route; a tile's
            // borders lie at 2048 n + 1024 there.
            constexpr double tile = formats::route_tile_size;
            const double origin_x = origin_.tile_x * tile + origin_.x, origin_z = origin_.tile_z * tile + origin_.z;
            const double eye_x = origin_x + eye.x, eye_z = origin_z + eye.z;
            const auto nearest = [&](const double at) { return std::floor((at - tile * 0.5) / tile); };
            constexpr float reach = 1500.0f;
            const std::uint32_t colour = 0xd000a0ffu; // orange
            for (double n = nearest(eye_x) - 1.0; n <= nearest(eye_x) + 2.0; n += 1.0) {
                const auto x = static_cast<float>(n * tile + tile * 0.5 - origin_x);
                if (std::abs(x - eye.x) > reach) continue;
                line_on_ground({x, 0.0f, eye.z - reach}, {x, 0.0f, eye.z + reach}, 16.0f, colour, 2.5f);
            }
            for (double n = nearest(eye_z) - 1.0; n <= nearest(eye_z) + 2.0; n += 1.0) {
                const auto z = static_cast<float>(n * tile + tile * 0.5 - origin_z);
                if (std::abs(z - eye.z) > reach) continue;
                line_on_ground({eye.x - reach, 0.0f, z}, {eye.x + reach, 0.0f, z}, 16.0f, colour, 2.5f);
            }
        }
    }

    mutable bool labels_ = false;
    glm::mat4 last_view_projection_{1.0f};
    glm::vec3 last_eye_{};
    float last_viewport_height_ = 0.0f; // pixels
    float last_vertical_fov_ = 0.0f;    // radians

    // RTS turns a dragged control's cursor move into frames per pixel of its
    // own window (0x437E64): the same move looks the same in RTS when it is
    // the same angle of view. This many RTS pixels make one of ours: RTS's
    // window height over twice the tangent of half its vertical FOV (its
    // config: FOV, WindowHeight; FullScreen: our height), over ours.
    [[nodiscard]] float rts_pixels_per_pixel() const {
        if (last_viewport_height_ <= 0.0f || last_vertical_fov_ <= 0.0f) return 1.0f;
        const auto& window = content_.rts_window();
        const float fov = window.fov * 3.14159265f / 180.0f;
        const float height = window.fullscreen ? last_viewport_height_ : window.height;
        if (fov <= 0.0f || height <= 0.0f) return 1.0f;
        const float rts = height / (2.0f * std::tan(fov * 0.5f));
        const float ours = last_viewport_height_ / (2.0f * std::tan(last_vertical_fov_ * 0.5f));
        return ours > 0.0f ? rts / ours : 1.0f;
    }
    // Helper lines in the scene pass, and labels hidden behind the scene.
    std::unique_ptr<renderer::WideLineRenderer> wide_lines_;
    std::unique_ptr<renderer::ScreenQuadRenderer> screens_;
#ifdef OPENRTS_HAS_RMLUI
    std::unique_ptr<TrainDisplays> displays_; // outlives train_ (declared before it), which points at it
    bool watch_displays_ = false;             // set_watch_displays
#endif
    std::unique_ptr<renderer::GlowSpriteRenderer> train_glows_; // the train's lamps
    std::unordered_map<std::string, std::uint32_t> train_glow_textures_;
    // This frame's further lights of the shaders: the train's beams and the
    // scenery's lamps, the nearest nine (RTS Shader.NumLights 10, the sun first).
    renderer::LightRings light_rings_;

    // A scenery lamp (ESD_LightSources) as a light of lights.glsl: light space
    // z towards PointsTo, x along the shape's x; a cone (LIGHT_CONE) spreads
    // Radius at the PointsTo plane, a sphere or a box (neither) takes Radius
    // as its half sizes.
    [[nodiscard]] static renderer::ModelExtraLight scenery_light(const formats::ShapeLight& lamp, const glm::mat4& transform) {
        const glm::vec3 from{lamp.position[0], lamp.position[1], lamp.position[2]};
        glm::vec3 to{lamp.points_to[0], lamp.points_to[1], lamp.points_to[2]};
        if (glm::distance(from, to) < 1e-3f) to = from - glm::vec3{0.0f, 1.0f, 0.0f};
        const float reach = glm::distance(from, to);
        const glm::vec3 z = glm::normalize(to - from);
        glm::vec3 x = glm::vec3{1.0f, 0.0f, 0.0f} - z * z.x;
        if (glm::length(x) < 1e-3f) x = glm::vec3{0.0f, 0.0f, 1.0f} - z * z.z;
        x = glm::normalize(x);
        const glm::vec3 y = glm::cross(z, x);
        glm::mat4 local{1.0f};
        local[0] = glm::vec4{x, 0.0f};
        local[1] = glm::vec4{y, 0.0f};
        local[2] = glm::vec4{z, 0.0f};
        local[3] = glm::vec4{from, 1.0f};
        const glm::mat4 world = transform * local;
        renderer::ModelExtraLight light;
        const bool cone = lamp.flags.find("light_cone") != std::string::npos;
        light.kind = cone ? 4.0f : lamp.flags.find("light_sphere") != std::string::npos ? 2.0f : 3.0f;
        if (lamp.shadow_priority <= 0) light.kind += 64.0f; // no shadow (SceneEffects::choose_lamp_shadows)
        light.shadow_priority = static_cast<std::uint8_t>(std::clamp(lamp.shadow_priority, 0, 5));
        const float rx = (std::max)(lamp.radius[0], 0.01f);
        const float rz = (std::max)(lamp.radius[1] > 0.0f ? lamp.radius[1] : lamp.radius[0], 0.01f);
        light.size = cone ? glm::vec4{rx / reach, rz / reach, reach, lamp.source_radius} : glm::vec4{rx, rz, reach, lamp.source_radius};
        light.to_light = glm::inverse(world);
        light.direction = glm::normalize(glm::vec3{world[2]});
        light.spot_exponent = std::clamp(lamp.spot_exponent, 0.0f, 1.0f) * 128.0f;
        light.attenuation = glm::vec4{lamp.attenuation[0], lamp.attenuation[1], lamp.attenuation[2], 0.0f};
        const std::uint32_t c = lamp.colour;
        light.diffuse = glm::vec4{static_cast<float>((c >> 16) & 0xFFu) / 255.0f, static_cast<float>((c >> 8) & 0xFFu) / 255.0f,
                                  static_cast<float>(c & 0xFFu) / 255.0f, 1.0f};
        // Its temperature's hue, its lightness kept (openRTS's ORTSKelvin).
        light.diffuse = glm::vec4{renderer::kelvin_tint(glm::vec3{light.diffuse}, lamp.kelvin), 1.0f};
        // openRTS's photometric lamp: its cone's half angle by its widest radius.
        light.photometric = renderer::photometric_light(lamp.candela, lamp.lumens, lamp.kelvin, cone ? std::atan((std::max)(rx, rz) / reach) : 0.0f,
                                                        glm::pow(glm::vec3{light.diffuse}, glm::vec3{2.2f}));
        return light;
    }

    // The mods' lights (render.Light, stage 6): spheres of their range at
    // their places, no shadow, as a scenery lamp's sphere is lit.
    void add_mod_lights() {
        constexpr double tile = formats::route_tile_size;
        for (const auto& m : mod_lights_) {
            formats::WorldObjectPlacement p;
            p.position.tile_x = static_cast<std::int32_t>(std::floor((m.position.x + tile / 2.0) / tile));
            p.position.tile_z = static_cast<std::int32_t>(std::floor((m.position.z + tile / 2.0) / tile));
            p.position.x = m.position.x - p.position.tile_x * tile;
            p.position.y = m.position.y;
            p.position.z = m.position.z - p.position.tile_z * tile;
            const auto world = renderer::placement_transform(p, origin_);
            renderer::ModelExtraLight light;
            light.kind = 2.0f + 64.0f;
            light.size = glm::vec4{m.range, m.range, m.range, 0.05f};
            light.to_light = glm::inverse(world);
            light.direction = glm::vec3{0.0f, -1.0f, 0.0f};
            // Round: no RTS attenuation along its z (0), the fade's start and
            // length for the physical path (reach = Range).
            light.attenuation = glm::vec4{0.0f, 0.6f, 0.4f, 0.0f};
            light.diffuse = glm::vec4{m.colour[0], m.colour[1], m.colour[2], 1.0f};
            light.shadow_priority = 0;
            light_rings_.add(light, glm::vec3{world[3]}, m.range);
        }
    }

    // Whether a scenery lamp burns (rts1.exe 0x4B0284): RUNNING burns;
    // NIGHT_AUTO burns at night or, with AutoWhenWorldLit, while the world is
    // at most that lit (SkyState::world_lit); NIGHT_ONLY never by day; a lamp
    // with none of them does not burn.
    [[nodiscard]] static bool scenery_lamp_lit(const formats::ShapeLight& lamp, const bool night, const float world_lit) {
        const auto has = [&](const char* flag) { return lamp.flags.find(flag) != std::string::npos; };
        bool lit = has("running");
        if (has("night_auto")) lit = lamp.auto_when_world_lit > 0.0f ? world_lit <= lamp.auto_when_world_lit : night;
        if (has("night_only") && !night) lit = false;
        return lit;
    }

    // The sphere a scenery lamp's light is taken to fill (0x408574): its
    // larger Radius plus LightFade (sic), times the attenuation's start and
    // length shares plus 0.1, at least 1.1.
    [[nodiscard]] static float scenery_lamp_reach(const formats::ShapeLight& lamp) {
        const float rx = lamp.radius[0] != 0.0f ? std::abs(lamp.radius[0]) : 1.0f;
        const float rz = lamp.radius[1] != 0.0f ? std::abs(lamp.radius[1]) : rx;
        return ((std::max)(rx, rz) + lamp.light_fade) * (std::max)(1.1f, lamp.attenuation[1] + lamp.attenuation[2] + 0.1f);
    }

    // The train's beams, then the lamps of the loaded scenery, into RTS's
    // rings of further lights (renderer::LightRings, rts1.exe 0x408574): a
    // scenery lamp takes part when its object is within MaxLightDistance
    // (ViewDistance without it) and its own Distance, it burns, and its reach
    // is in view (the last frame's).
    // A scenery lamp's fade (rts1.exe 0x4B0284, the record's +52 level and
    // its fading bits): the level moves by the frame's milliseconds over
    // LightFade's first value (the main loop's time step, 8..1000 ms, so the
    // fade takes LightFade milliseconds), up while the lamp burns, down while
    // it does not; without LightFade it follows at once. The record is the
    // shape's, shared by its instances, each of which steps it again.
    struct LampFade {
        float level = 0.0f;
        std::uint8_t state = 0; // 1 fading in, 2 fading out, 4 fully on (RTS's bits)
    };
    std::unordered_map<std::string, std::vector<LampFade>> lamp_fades_;
    // The visible instances by what is done with them (scene_lists.hpp),
    // and the fades of its lamps' list (a shape's, an object's own), as
    // they were at its build `lamp_fade_revision_`.
    SceneLists scene_lists_;
    std::vector<std::pair<std::vector<LampFade>*, std::vector<LampFade>*>> lamp_fade_slots_;
    std::uint64_t lamp_fade_revision_ = ~std::uint64_t{0};

    static void step_lamp(LampFade& fade, const bool lit, const float fade_time, const float step_ms) {
        if (fade_time == 0.0f) {
            fade.level = lit ? 1.0f : 0.0f;
            return;
        }
        if (lit) {
            if ((fade.state & 4u) == 0) fade.state |= 1u;
            fade.state &= static_cast<std::uint8_t>(~2u);
        } else {
            if ((fade.state & 4u) != 0) fade.state |= 2u;
            fade.state &= static_cast<std::uint8_t>(~1u);
        }
        if ((fade.state & 1u) != 0) {
            fade.level += step_ms / fade_time;
            if (fade.level >= 1.0f) {
                fade.level = 1.0f;
                fade.state = static_cast<std::uint8_t>((fade.state & ~3u) | 4u);
            }
        } else if ((fade.state & 2u) != 0) {
            fade.level -= step_ms / fade_time;
            if (fade.level <= 0.0f) {
                fade.level = 0.0f;
                fade.state = static_cast<std::uint8_t>(fade.state & ~6u);
            }
        }
    }

    void collect_lights(const glm::vec3& eye, const float elapsed) {
        if (view_distance_ <= 0.0f) {
            view_distance_ = rts_config_value(content_.rts_config(), "viewdistance").value_or(1000.0f);
            max_light_distance_ = rts_config_value(content_.rts_config(), "maxlightdistance").value_or(0.0f);
        }
        const float rts_limit = max_light_distance_ > 0.0f ? max_light_distance_ : view_distance_;
        // The experimental path's light range (panel, «Фонари светят в
        // пределах»): which objects' lamps take part, by their distance from
        // the camera; each lamp keeps its own Distance. Until 2026-12-21 the
        // Distance was stretched by the range over RTS's limit too (3000 m
        // over 400: every lamp lit 7.5 times as far), and far lamps flooded
        // the scene.
        const bool wider = experimental_ && renderer::light_range() > 0.0f && rts_limit > 0.0f;
        const float object_limit = wider ? renderer::light_range() : rts_limit;
        const float distance_scale = 1.0f;
        light_rings_.reset(eye, max_light_distance_, view_distance_);
        const auto frustum = renderer::Frustum::from_view_projection(last_view_projection_);
        if (flashlight_) {
            // RTS's flashlight (0x409A2C, Num2; its record 0x5E03D4, set at
            // 0x405F15, flashlight.* settings at 0x4070FB): a spotlight at the
            // eye along the view, the first light of the frame.
            renderer::ModelExtraLight light;
            light.diffuse = glm::vec4{0.643f, 0.4745f, 0.1725f, 1.0f};
            glm::vec3 z = glm::length(flashlight_forward_) > 1e-4f ? glm::normalize(flashlight_forward_) : glm::vec3{0.0f, 0.0f, -1.0f};
            glm::vec3 x = glm::cross(glm::vec3{0.0f, 1.0f, 0.0f}, z);
            x = glm::length(x) > 1e-4f ? glm::normalize(x) : glm::vec3{1.0f, 0.0f, 0.0f};
            const glm::vec3 y = glm::cross(z, x);
            glm::mat4 world{1.0f};
            world[0] = glm::vec4{x, 0.0f};
            world[1] = glm::vec4{y, 0.0f};
            world[2] = glm::vec4{z, 0.0f};
            world[3] = glm::vec4{eye, 1.0f};
            light.to_light = glm::inverse(world);
            light.direction = z;
            light.size = glm::vec4{0.436f, 0.233f, 50.0f, 0.0f};
            light.kind = 1.0f;
            light.spot_exponent = 90.0f;
            light.attenuation = glm::vec4{2.0f, 0.2f, 0.8f, 0.0f};
            // openRTS: as strong by day as at night (flag 128, the shaders'
            // effects_lamp_by_day): the other lamps a quarter by day, and
            // the hand lamp was not seen in an engine room (testers
            // 2026-12-11, 2ТЭ10Л by day).
            light.kind += 128.0f;
            light_rings_.add(light, eye, light.size.z);
        }
        if (train_) {
            // The experimental path stretches their reach (panel); the shape
            // of the beam and its fall-off keep their proportions.
            const float reach = experimental_ ? (std::max)(renderer::headlight_reach(), 0.1f) : 1.0f;
            for (auto beam : train_->light_beams()) {
                beam.size.z *= reach;
                light_rings_.add(beam, glm::vec3{glm::inverse(beam.to_light)[3]}, (std::max)(beam.size.z, 1.0f));
            }
        }
        add_mod_lights();
        const bool night = sky_state_ && sky_state_->night;
        const float world_lit = sky_state_ ? sky_state_->world_lit : 1.0f;
        // RTS's frame step in milliseconds, as its main loop clamps it.
        const float step_ms = std::clamp(elapsed * 1000.0f, 8.0f, 1000.0f);
        std::size_t lamps = 0;
        // The inspector's lamp held on (its editor: set by day, paused too).
        const auto held = inspector_.held_lamp();
        if (streamer_ && library_) {
            const auto& visible = streamer_->visible_instances();
            // The instances with lamps (SceneLists) and their fades, found
            // once a build of the lists; OPENRTS_SCENE_LISTS=off: every
            // instance, each model and fade by its name every frame, as before.
            const auto& lamp_entries = scene_lists_.lamps();
            const bool keep_fades = SceneLists::enabled();
            const auto own_key = [](const renderer::StreamedInstance& instance) {
                return "own:" + std::to_string(instance.world_tile_x) + ":" + std::to_string(instance.world_tile_z) + ":" + std::to_string(instance.uid);
            };
            if (keep_fades && lamp_fade_revision_ != scene_lists_.revision()) {
                lamp_fade_slots_.clear();
                for (const auto& entry : lamp_entries) {
                    const auto& instance = visible[entry.index];
                    auto* model_fades = entry.model && !entry.model->lights().empty() ? &lamp_fades_[instance.source_path.key()] : nullptr;
                    auto* own_fades = instance.lights && !instance.lights->empty() ? &lamp_fades_[own_key(instance)] : nullptr;
                    lamp_fade_slots_.push_back({model_fades, own_fades});
                }
                lamp_fade_revision_ = scene_lists_.revision();
            }
            for (std::size_t at = 0; at < lamp_entries.size(); ++at) {
                const std::size_t index = lamp_entries[at].index;
                if (index >= visible.size()) break;
                const auto& instance = visible[index];
                const auto* model = lamp_entries[at].model ? lamp_entries[at].model
                                    : instance.source_path.empty() ? nullptr
                                                                   : library_->find(instance.source_path);
                const bool own = instance.lights && !instance.lights->empty();
                if ((!model || model->lights().empty()) && !own) continue;
                const auto centre = model ? glm::vec3{instance.transform * glm::vec4{model->bounds().center, 1.0f}} : glm::vec3{instance.transform[3]};
                // The experimental path from the shape's near side, not its
                // middle: a platform 200 m long keeps its far lamps (each
                // lamp's Distance is then its own, below).
                const float scale = glm::length(glm::vec3{instance.transform[0]});
                const float object_distance = experimental_ && model
                    ? (std::max)(glm::distance(eye, centre) - model->bounds().radius * scale, 0.0f)
                    : glm::distance(eye, centre);
                if (object_distance > object_limit) continue;
                // The model's lamps (fading together, one fade a shape, as
                // RTS), then the object's own (its scene's Light components:
                // its own fades).
                const auto take = [&](const std::vector<formats::ShapeLight>& list, std::vector<LampFade>& fades, const bool can_hold) {
                fades.resize(list.size());
                for (std::size_t k = 0; k < list.size(); ++k) {
                    const auto& lamp = list[k];
                    const bool held_here = can_hold && held && held->index == k && held->uid == instance.uid && held->tile_x == instance.world_tile_x
                                        && held->tile_z == instance.world_tile_z;
                    if (!held_here && lamp.distance > 0.0f && object_distance > lamp.distance * distance_scale) continue;
                    // A shape's lamps fade together (one fade a shape, as RTS);
                    // the held one is full on, its own.
                    LampFade held_fade{1.0f, 4u};
                    auto& fade = held_here ? held_fade : fades[k];
                    const bool lit = held_here || scenery_lamp_lit(lamp, night, world_lit);
                    step_lamp(fade, lit, lamp.light_fade, step_ms);
                    // Ringed while it burns or is still fading (0x408574).
                    if (!lit && (fade.state & 3u) == 0) continue;
                    const glm::vec3 at{instance.transform * glm::vec4{lamp.position[0], lamp.position[1], lamp.position[2], 1.0f}};
                    const float reach = scenery_lamp_reach(lamp);
                    // A row of lamps (LightArray): the RTS path takes it as
                    // one light whose nearest lamp lights each point, as RTS's
                    // shader does; its ring by the row's middle and length.
                    // The experimental path takes every lamp as a light of its
                    // own: its clusters and its shadows are each lamp's.
                    // Seen or not by the whole row (a platform's 200 m: from
                    // its far end the first lamp is out of view while the
                    // others light the platform), each lamp on its own on the
                    // experimental path, its Distance by its own place too.
                    const glm::vec3 step{instance.transform * glm::vec4{lamp.array_step[0], lamp.array_step[1], lamp.array_step[2], 0.0f}};
                    const auto row = lamp.array_count >= 2 ? lamp.array_count : 1u;
                    const float half_row = glm::length(step) * static_cast<float>(row - 1) * 0.5f;
                    const glm::vec3 middle = at + step * (static_cast<float>(row - 1) * 0.5f);
                    auto light = scenery_light(lamp, instance.transform);
                    // The experimental path: kept while its own reach (a
                    // cone's by its spread, as it lights) meets the view.
                    // RTS's reach is shorter for a wide cone: a station lamp
                    // behind the cab lit its pillar through the window and was
                    // dropped as the head turned, its light with it (testers
                    // 2026-11-29). RTS's path keeps RTS's test.
                    const float bound = experimental_ ? (std::max)(reach, renderer::light_bounding_sphere(light).second) : reach;
                    if (!frustum.intersects_sphere(middle, bound + half_row)) continue;
                    light.owner = static_cast<std::uint32_t>(index + 1); // its instance's tag (submit)
                    {
                        // Out of the air over the last fifth of its distance.
                        const float last = lamp.distance > 0.0f ? (std::min)(object_limit, lamp.distance * distance_scale) : object_limit;
                        light.air = held_here ? 1.0f : std::clamp((last - object_distance) / (0.2f * (std::max)(last, 1.0f)), 0.0f, 1.0f);
                    }
                    if (fade.level < 1.0f) {
                        // RTS's packing (0x4AEBEC) scales red and alpha by the
                        // level, green by it twice and blue not at all; the
                        // experimental path scales the colour.
                        auto& d = light.diffuse;
                        if (experimental_) {
                            d *= fade.level;
                            light.photometric = glm::vec4{glm::vec3{light.photometric} * fade.level, light.photometric.w};
                        } else {
                            d.r *= fade.level;
                            d.g *= fade.level * fade.level;
                            d.a *= fade.level;
                        }
                    }
                    if (row == 1) {
                        light_rings_.add(light, at, reach);
                    } else if (!experimental_) {
                        const glm::vec3 local_step{light.to_light * glm::vec4{step, 0.0f}};
                        light.array_count = row;
                        light.array_step = glm::vec4{local_step, glm::dot(local_step, local_step)};
                        light_rings_.add(light, middle, reach + half_row);
                    } else {
                        for (std::uint32_t n = 0; n < row; ++n) {
                            const glm::vec3 shift = step * static_cast<float>(n);
                            const glm::vec3 place = at + shift;
                            if (lamp.distance > 0.0f && glm::distance(eye, place) > lamp.distance * distance_scale) continue;
                            if (!frustum.intersects_sphere(place, bound)) continue;
                            auto one = light;
                            one.to_light = light.to_light * glm::translate(glm::mat4{1.0f}, -shift);
                            light_rings_.add(one, place, reach);
                        }
                    }
                    ++lamps;
                }
                };
                const auto* slots = keep_fades && at < lamp_fade_slots_.size() ? &lamp_fade_slots_[at] : nullptr;
                if (model && !model->lights().empty())
                    take(model->lights(), slots && slots->first ? *slots->first : lamp_fades_[instance.source_path.key()], true);
                if (own) take(*instance.lights, slots && slots->second ? *slots->second : lamp_fades_[own_key(instance)], false);
            }
        }
        scenery_lamps_lit_ = lamps;
        update_parts().lamps = static_cast<std::uint32_t>(lamps);
    }
    std::size_t scenery_lamps_lit_ = 0;
    // The new renderer: the signals' lenses burning in view light the track
    // too, and near the eye their own hoods (signal_lamp.hpp). In full
    // daylight the hoods alone: a lens does nothing to a sunlit track.
    void collect_signal_lamps(const glm::vec3& eye, const float light_on_ground) {
        const float strength = renderer::signal_lamps_at_dawn(light_on_ground);
        const float hoods = renderer::signal_hoods_by_day(light_on_ground);
        if (!signals_ || !streamer_ || !library_) return;
        const float distance = strength > 0.0f ? renderer::signal_lamp_far : renderer::signal_hood_far;
        signals_->collect_lamps(streamer_->visible_instances(), scene_lists_.signals(), *library_, eye, distance, signal_lenses_, signal_hoods_);
        const auto frustum = renderer::Frustum::from_view_projection(last_view_projection_);
        const auto add = [&](const renderer::SignalLens& lens, const renderer::ModelExtraLight& light) {
            if (light.photometric.w < 0.5f) return;
            const float reach = renderer::light_bounding_sphere(light).second + lens.hood_radius; // (a hood's starts a little ahead)
            if (frustum.intersects_sphere(lens.at, reach)) light_rings_.add_clustered(light, lens.at, reach);
        };
        for (const auto& lens : signal_lenses_)
            for (const auto& light : renderer::signal_lamps(lens, eye, strength)) add(lens, light);
        for (const auto& lens : signal_hoods_) add(lens, renderer::signal_hood(lens, eye, hoods));
    }
    std::vector<renderer::SignalLens> signal_lenses_, signal_hoods_;
    // submit(): the visible instances as they are drawn, and this frame's in view.
    StillObjects still_;
    std::vector<renderer::SeenSphere> seen_;
    std::vector<renderer::SeenSphere> mirror_seen_; // submit_mirror's
    // The world's models no loaded tile around has placed for half a minute
    // leave the library (and the card), unless a train or the road traffic
    // uses them: they stayed for the whole run, so the memory grew all along
    // the line (testers 2026-11-18, a multiplayer event coming).
    static constexpr auto world_model_linger = std::chrono::seconds(30);
    // So many a frame at most: a tile's edge leaves hundreds behind, some
    // milliseconds of one frame.
    static constexpr std::size_t world_models_a_frame = 32;
    // The decoded images the models read and not yet made may carry before
    // the streamer reads more (update()): enough to keep the making busy.
    static constexpr std::uint64_t waiting_image_budget = std::uint64_t{1024} << 20;
    std::chrono::steady_clock::time_point world_models_checked_{};
    std::optional<std::uint32_t> texture_limit_; // renderer::texture_size_limit() at the last update
    std::size_t world_models_let_go_ = 0;
    std::size_t world_models_letting_go_ = 0; // of them those of this turn, not told yet
    bool world_models_more_ = false;          // the last frame let go of as many as it may
    void let_go_world_models() {
        const auto now = std::chrono::steady_clock::now();
        if (!streamer_ || !library_ || (!world_models_more_ && now - world_models_checked_ < std::chrono::seconds(2))) return;
        world_models_checked_ = now;
        const auto released = streamer_->take_released_models(world_model_linger, world_models_a_frame);
        world_models_more_ = released.size() == world_models_a_frame;
        if (released.empty() && world_models_letting_go_ == 0) return;
        const auto trains = train_ && !released.empty() ? train_->shapes_in_use() : std::unordered_set<std::string>{};
        std::size_t let_go = 0;
        for (const auto& path : released) {
            const auto key = path.key();
            if (trains.contains(key) || (roads_ && roads_->holds_shape(key)) || (mod_objects_ && mod_objects_->holds_shape(key))
                || (stores_ && stores_->holds_shape(key)))
                continue;
            // The still objects look their models up again before the next
            // use (StillObjects::refresh: ModelLibrary::changes).
            if (let_go == 0) grass_blockers_generation_ = ~std::uint64_t{0};
            library_->remove(path);
            ++let_go;
        }
        world_models_let_go_ += let_go;
        world_models_letting_go_ += let_go;
        if (world_models_letting_go_ > 0 && !world_models_more_)
            std::cout << trf("world: %zu models of tiles left behind let go (%zu in all; the route keeps %zu, the library %zu)",
                             std::exchange(world_models_letting_go_, std::size_t{0}), world_models_let_go_, streamer_->held_models(),
                             library_->stats().models)
                      << std::endl;
    }
    bool experimental_ = false; // the renderer's shading path, from the last frame
    bool terrain_after_solids_ = false; // this frame's terrain waits for draw_after_solids
    float max_light_distance_ = 0.0f; // RTS config MaxLightDistance, m (0: none)
    float view_distance_ = 0.0f;      // RTS config ViewDistance, m (RTS: 1000 without it)

    // A lamp's LightTexture for the glows (0: the built-in round glow).
    std::uint32_t glow_texture(const core::VirtualPath& path) {
        const auto it = train_glow_textures_.find(path.key());
        if (it != train_glow_textures_.end()) return it->second;
        std::uint32_t id = 0;
        const auto decoded = assets::load_texture_image(*content_.vfs(), path);
        if (decoded.ok()) {
            const auto& image = *decoded.image;
            id = train_glows_->add_texture({.width = image.width, .height = image.height, .pixels = &image.pixels, .mips = &image.mips}, true);
        }
        train_glow_textures_.emplace(path.key(), id);
        return id;
    }
    std::unordered_map<std::string, std::uint32_t> screen_textures_; // ACE path key (+ "|p") -> texture (0: failed)

    // A cab screen texture, decoded the first time it is asked for;
    // `premultiplied` as the supersampled screens blend it.
    std::uint32_t screen_texture(const core::VirtualPath& path, const bool premultiplied) {
        const auto key = premultiplied ? path.key() + "|p" : path.key();
        const auto it = screen_textures_.find(key);
        if (it != screen_textures_.end()) return it->second;
        std::uint32_t id = 0;
        const auto decoded = assets::load_texture_image(*content_.vfs(), path);
        if (decoded.ok()) {
            const auto& image = *decoded.image;
            id = screens_->add_texture({.width = image.width, .height = image.height, .pixels = &image.pixels, .mips = &image.mips},
                                       premultiplied);
        } else {
            std::cout << trf("cab screen texture %s: %s", path.str().c_str(), decoded.error.c_str()) << '\n';
        }
        screen_textures_.emplace(key, id);
        return id;
    }

    // An image made for a cab screen (a glowing font: screen_glow.hpp), by
    // its name; each of the frame's encodings has its own.
    std::uint32_t screen_image(const ScreenImage& image, const bool premultiplied) {
        const bool linear = renderer::frame_linear();
        const auto key = image.name + (premultiplied ? "|p" : "") + (linear ? "|l" : "");
        if (const auto it = screen_textures_.find(key); it != screen_textures_.end()) return it->second;
        const auto pixels = screen_image_pixels(image, linear);
        const auto id = screens_->add_texture({.width = image.width, .height = image.height, .pixels = &pixels}, premultiplied);
        screen_textures_.emplace(key, id);
        return id;
    }
    std::unique_ptr<renderer::OcclusionProbe> probe_;
    mutable std::vector<renderer::WideLine> pending_lines_;
    // A request of the probe: its tag, the labels tested first, then this
    // many points of the sky.
    struct ProbeFrame {
        std::uint64_t tag = 0;
        std::vector<std::size_t> labels;
        std::size_t sky = 0;
        std::size_t sky_light = 0; // ways tested for the sky's light, two points each, after the sky's
        std::vector<std::uint8_t> sky_light_bins; // each way's bin round the eye (open_bins_)
        glm::vec3 eye{};                          // where the eye was
    };
    mutable std::deque<ProbeFrame> probe_frames_;
    mutable std::vector<renderer::OcclusionProbe::Point> label_probe_points_; // this frame's labels to test
    mutable std::vector<std::size_t> label_probe_keys_;
    mutable std::unordered_set<std::size_t> hidden_labels_;
    mutable std::uint64_t probe_tag_ = 0;
    static constexpr int sky_probe_columns = 6;
    static constexpr int sky_probe_rows = 4;
    double spawn_check_time_ = 0.0;
    bool spawn_check_done_ = false;
    bool click_check_done_ = false;
    bool click_check_seated_ = false;
    void spawn_check(const SceneClock& clock, const ViewerCamera& camera) {
        static const std::string consist = [] {
#ifdef _WIN32
            char* value = nullptr;
            std::size_t size = 0;
            std::string text;
            if (_dupenv_s(&value, &size, "OPENRTS_SPAWN_CHECK") == 0 && value) text = value;
            std::free(value);
            return text;
#else
            const char* value = std::getenv("OPENRTS_SPAWN_CHECK");
            return std::string(value ? value : "");
#endif
        }();
        if (consist.empty() || !train_ || !track_ || !loading_.done) return;
        spawn_check_time_ += clock.elapsed;
        if (!spawn_check_done_ && spawn_check_time_ > 3.0) {
            spawn_check_done_ = true;
            const auto& network = track_->network();
            simulation::TrackLocation where{};
            for (std::uint32_t node = 1; node < network.node_count(); ++node) {
                const auto* n = network.node(node);
                if (n && n->kind == formats::TrackNodeKind::vector && n->length > 600.0) {
                    where = {node, n->length * 0.5, true};
                    break;
                }
            }
            // OPENRTS_SPAWN_CHECK=load:<consist>[:cold|on]: the Train window's
            // "Load on the path" instead, in that start state.
            // drive:<consist>: put down cold far off, then "Drive" it (Track control).
            if (consist.starts_with("drive:")) {
                const auto name = consist.substr(6, consist.find('@') == std::string::npos ? std::string::npos : consist.find('@') - 6);
                auto error = train_->spawn(name, where, TrainView::Role::standing, std::nullopt, 0);
                if (error.empty()) error = train_->set_role(train_->last_train_id(), TrainView::Role::driven);
                std::cout << "spawn check: " << name << " put down cold and driven: " << (error.empty() ? "ok" : error) << std::endl;
                return;
            }
            // couple:<consist>: put down just ahead of the player's train, to couple.
            if (consist.starts_with("couple:")) {
                // couple:<consist>:<its length, m>
                auto name = consist.substr(7, consist.find('@') == std::string::npos ? std::string::npos : consist.find('@') - 7);
                const auto colon = name.rfind(':');
                const double length = colon == std::string::npos ? 60.0 : std::atof(name.c_str() + colon + 1);
                if (colon != std::string::npos) name.resize(colon);
                const auto at = train_->ahead_of_player(length, 0.05);
                const auto error = at ? train_->spawn(name, *at, TrainView::Role::standing, std::nullopt, 0) : std::string("no place");
                std::cout << "spawn check: " << name << " ahead of the player, cold: " << (error.empty() ? "put down" : error) << std::endl;
                return;
            }
            if (consist.starts_with("load:")) {
                auto name = consist.substr(5, consist.find('@') == std::string::npos ? std::string::npos : consist.find('@') - 5);
                int state = -1;
                if (name.ends_with(":cold")) state = 0, name.resize(name.size() - 5);
                else if (name.ends_with(":on")) state = 1, name.resize(name.size() - 3);
                train_->set_start_state(state);
                train_->request_load(name);
                std::cout << "spawn check: loading " << name << " (start " << state << ")" << std::endl;
                return;
            }
            const auto error = train_->spawn(consist.substr(0, consist.find('@')), where, TrainView::Role::standing, std::nullopt, -1);
            std::cout << "spawn check: " << consist << " at node " << where.node << ": " << (error.empty() ? "put down" : error) << std::endl;
        }
        // OPENRTS_SPAWN_CHECK=...@<switch id>: at 12 s the engineer sits in
        // the cab and the mouse clicks that switch (a ray at its Position).
        if (const auto at = consist.find('@'); at != std::string::npos && spawn_check_done_ && !click_check_seated_ && spawn_check_time_ > 12.0) {
            click_check_seated_ = true;
            train_->enter_cab();
        }
        if (const auto at = consist.find('@'); at != std::string::npos && click_check_seated_ && !click_check_done_ && spawn_check_time_ > 14.0) {
            click_check_done_ = true;
            const auto id = static_cast<std::uint32_t>(std::atoi(consist.c_str() + at + 1));
            if (const auto point = train_->cab_switch_point(id)) {
                const auto eye = camera.eye();
                train_->pointer(eye, glm::normalize(*point - eye), true, false, 0.0f, false, {0.0f, 0.0f}, false);
                std::cout << "spawn check: under the mouse switch " << train_->hovered_switch() << ", viewing inside " << train_->viewing_inside()
                          << std::endl;
                train_->pointer(eye, glm::normalize(*point - eye), false, false, 0.0f, true, {0.0f, 0.0f}, false);
                std::cout << "spawn check: clicked switch " << id << " from " << glm::distance(eye, *point) << " m" << std::endl;
            } else {
                std::cout << "spawn check: switch " << id << " not in the engineer's cab" << std::endl;
            }
        }
        if (spawn_check_done_ && spawn_check_time_ < 9.5 && std::fmod(spawn_check_time_, 1.0) < clock.elapsed) {
            std::cout << "spawn check: " << spawn_check_time_ << " s: keyboard captured " << keyboard_captured() << ", on foot "
                      << engineer_on_foot() << ", walking " << train_->walking() << ", camera fly " << camera.fly << " at "
                      << camera.position.x << " " << camera.position.y << " " << camera.position.z << std::endl;
        }
    }
    // A thunderstorm this frame, and its lightning (update_lightning).
    bool storm_ = false;
    // The dynamic weather runs (weather_cycle.hpp: on, and not a network
    // game, whose weather is the server's); begun from the weather chosen.
    bool dynamic_weather_ = false;
    bool weather_started_ = false;
    // The weather this frame from the dynamic weather: its clock on by the
    // game's, the mix shown eased towards the cycle's (a setting changed by
    // hand comes over some 20 game seconds, also with the clock stopped).
    // It starts from the weather chosen (the start menu's, a scenario's),
    // held a spell, then the cycle's.
    void apply_dynamic_weather(SceneClock& clock) {
        auto& cycle = weather_cycle();
        // OPENRTS_WEATHER_CHECK set: on for this run, 600 times as fast,
        // what it shows logged every game hour.
        static const bool check = [] {
#ifdef _WIN32
            char* value = nullptr;
            std::size_t size = 0;
            const bool set = _dupenv_s(&value, &size, "OPENRTS_WEATHER_CHECK") == 0 && value != nullptr;
            std::free(value);
            return set;
#else
            return std::getenv("OPENRTS_WEATHER_CHECK") != nullptr;
#endif
        }();
        if (check) cycle.settings.dynamic = true;
        dynamic_weather_ = cycle.settings.dynamic && !content_.connection();
        if (!dynamic_weather_) {
            cycle.shown_valid = false;
            weather_started_ = false;
            return;
        }
        if (!weather_started_) {
            weather_started_ = true;
            WeatherMix chosen;
            chosen.snow = clock.season == renderer::rts::Season::winter;
            if (clock.weather == renderer::rts::Weather::rain || clock.weather == renderer::rts::Weather::snow) {
                chosen.snow = clock.weather == renderer::rts::Weather::snow;
                chosen.cloud = clock.storm ? 0.97f : chosen.snow ? 0.95f : 0.92f;
                chosen.precipitation = clock.storm ? 0.85f : 0.6f;
                chosen.storm = clock.storm ? 0.9f : 0.0f;
            }
            cycle.shown = chosen;
            cycle.shown_valid = true;
            cycle.force(chosen);
        }
        const double before = cycle.time;
        const float pace = (std::max)(clock.time_speed, 0.0f) * (check ? 600.0f : 1.0f);
        cycle.time += static_cast<double>(clock.elapsed) * pace;
        if (check && std::floor(cycle.time / 3600.0) != std::floor(before / 3600.0))
            std::cout << "weather check: hour " << std::floor(cycle.time / 3600.0) << ": clouds " << cycle.shown.cloud << ", precipitation "
                      << cycle.shown.precipitation << ", storm " << cycle.shown.storm << ", rts weather " << static_cast<int>(clock.weather)
                      << (clock.storm ? " (storm)" : "") << ", drops " << (precipitation_ ? precipitation_->drops() : 0) << std::endl;
        const auto target = cycle.now(clock.season);
        if (!cycle.shown_valid) {
            cycle.shown = target;
            cycle.shown_valid = true;
        } else {
            const float k = 1.0f - std::exp(-clock.elapsed * (std::max)(pace, 1.0f) / 20.0f);
            cycle.shown = blend(cycle.shown, target, k);
            // Gone: none (not a trace of it for ever).
            if (cycle.shown.precipitation < 1e-4f) cycle.shown.precipitation = 0.0f;
            if (cycle.shown.storm < 1e-4f) cycle.shown.storm = 0.0f;
        }
        clock.weather = rts_weather(cycle.shown);
        clock.storm = storming(cycle.shown);
    }
    float sky_open_seen_ = 1.0f; // the view's sky share the probe last saw (0..1, a quarter or more: 1)
    float sky_open_ = 1.0f;      // that, eased
    // The sky's openness round the eye for its light (PBR stage 2): the
    // probe's last answer, and eased.
    static constexpr int sky_light_columns = 8;
    static constexpr int sky_light_rows = 6;
    float sky_light_seen_ = 1.0f;
    float sky_light_open_ = 1.0f;
    // The share of the ways out round the eye (above the horizon, past 6 m)
    // that the world closes (the bins' mean, 1 - open), and eased: the
    // sounds' echo (echo_amount). Only while the sky's light is measured
    // (PBR stage 2); else 0.
    float enclosure_seen_ = 0.0f;
    float enclosure_ = 0.0f;

public:
    // A street or a station's tracks keep most of the sky (no echo), a
    // cutting or a platform's roof about half, a tunnel all of it.
    [[nodiscard]] glm::vec3 listener_velocity() const override { return train_ ? train_->listener_velocity() : glm::vec3{0.0f}; }
    [[nodiscard]] float echo_amount() const override {
        if (!renderer::frame_sky_light()) return 0.0f;
        const float t = std::clamp((enclosure_ - 0.3f) / 0.55f, 0.0f, 1.0f);
        return t * t * (3.0f - 2.0f * t);
    }

private:
    // What the probe last saw each way round the eye in the world (azimuth
    // by height above the horizon): the share of its ways out that reached
    // the sky, and where the eye was then. The openness is their mean, those
    // seen from further off weighing less, so turning the head leaves it as
    // it is (it took the view's ways alone until 2026-11-17: in a cab the
    // sky's light dimmed looking at a dark corner and rose at the windows,
    // as an auto exposure turned the wrong way round, testers).
    static constexpr int open_azimuths = 12;
    static constexpr int open_heights = 3;
    struct OpenBin {
        bool known = false;
        float open = 1.0f;
        glm::vec3 where{};
    };
    std::array<OpenBin, open_azimuths * open_heights> open_bins_{};
    std::unique_ptr<renderer::LightningRenderer> lightning_;
    std::unique_ptr<renderer::LightningRenderer> arc_threads_; // the pantographs' arcs (TrainView::arc_strips)
    std::unique_ptr<ThunderView> thunder_;
    std::vector<renderer::LightningStrike> test_strikes_; // the panel's, alight
    std::uint64_t test_strikes_made_ = 0;
    std::unordered_map<std::uint64_t, std::vector<renderer::LightningSegment>> lightning_channels_;
    glm::vec4 flash_light_{0.0f};       // ModelLighting::flash
    bool bare_ground_ = false;          // NativeSkyFrame's ground_below
    std::uint64_t sky_flash_id_ = 0;    // NativeSkyFrame's flash
    glm::vec3 sky_flash_at_{0.0f};
    float sky_flash_ = 0.0f;
    // OPENRTS_LIGHTNING_TRACE: each strike's brightest light and pieces.
    std::unordered_map<std::uint64_t, std::pair<float, std::size_t>> lightning_traced_;
    float lightning_traced_peak_ = 0.0f;

    // Service labels over the 3D view (behind the panels), from the last
    // submitted frame's camera.
    // Service labels (L), signal names (Ctrl+F7), platform and siding names
    // (F7) and the lines tying signals and names to their track.
    void draw_scene_marks() const {
        std::vector<WorldLabel> labels;
        std::vector<WorldLine> lines;
        if (labels_) {
            constexpr float range = 600.0f;
            if (track_) track_->collect_labels(labels, last_eye_, range);
            if (signals_) signals_->collect_labels(labels, last_eye_, range);
        }
        if (signal_names_ && signals_) signals_->collect_names(labels, last_eye_);
        if ((signal_names_ || labels_) && signals_) signals_->collect_links(lines, last_eye_, labels_ ? 600.0f : 150.0f);
        if (place_names_ && track_) track_->collect_places(labels, lines, last_eye_, 2000.0f);
        if (place_names_ && train_) train_->collect_car_numbers(labels, last_eye_, 60.0f);
        if (train_) train_->collect_cab_labels(labels, last_eye_, cab_labels_);
        // The other players of a network game, where their cameras are.
        if (net_ && !net_->console() && player_names_) collect_player_labels(*net_, train_.get(), labels, last_eye_, origin_, 3000.0f);
        // Ctrl+Num*: the objects' bounds and the pickups' loading zones.
        if (object_bounds_ && streamer_ && library_) {
            if (!bounds_view_) bounds_view_ = std::make_unique<ObjectBoundsView>(content_.vfs());
            const auto zones = cargo_ ? cargo_->zones(last_eye_, object_bounds_range) : std::vector<PickupZone>{};
            simulation::TrackNetwork* network = track_ ? &const_cast<TrackView&>(*track_).network() : nullptr;
            bounds_view_->collect(streamer_->visible_instances(), *library_, zones, network, origin_, last_eye_, object_bounds_range,
                                  lines, labels);
        }
        draw_world_lines(lines);
        draw_world_labels(std::move(labels));
        if (object_bounds_ && bounds_view_) bounds_view_->draw_legend(object_bounds_range);
    }

    // Lines of the scene: drawn in this frame's scene pass when the wide-line
    // renderer is there (hidden behind the models), else over the 3D view.
    void draw_world_lines(const std::vector<WorldLine>& lines) const {
        if (wide_lines_) {
            // This frame's lines replace the last ones: a frame that is not
            // drawn (a minimised window, no surface texture) must not pile them up.
            pending_lines_.clear();
            for (const auto& line : lines) pending_lines_.push_back({line.a, line.b, line.colour, line.thickness});
            return;
        }
#ifdef OPENRTS_HAS_IMGUI
        // On the game's picture (the window, or the map editor's panel).
        const auto view = ui::game_view();
        const auto size = view.size;
        auto* list = ui::game_background();
        constexpr float near_w = 0.1f;
        for (const auto& line : lines) {
            auto a = last_view_projection_ * glm::vec4{line.a, 1.0f};
            auto b = last_view_projection_ * glm::vec4{line.b, 1.0f};
            if (a.w < near_w && b.w < near_w) continue;
            if (a.w < near_w) a = a + (b - a) * ((near_w - a.w) / (b.w - a.w));
            if (b.w < near_w) b = b + (a - b) * ((near_w - b.w) / (a.w - b.w));
            const auto screen = [&](const glm::vec4& c) {
                return ImVec2{(c.x / c.w * 0.5f + 0.5f) * size.x, (0.5f - c.y / c.w * 0.5f) * size.y};
            };
            const auto sa = screen(a), sb = screen(b);
            if ((sa.x < 0 && sb.x < 0) || (sa.y < 0 && sb.y < 0) || (sa.x > size.x && sb.x > size.x) || (sa.y > size.y && sb.y > size.y)) continue;
            list->AddLine(view.offset(sa.x, sa.y), view.offset(sb.x, sb.y), line.colour, line.thickness);
        }
#else
        (void)lines;
#endif
    }

    // Labels at points of the scene, the far ones first (near ones on top);
    // the background follows the text's alpha.
    void draw_world_labels(std::vector<WorldLabel> labels) const {
#ifdef OPENRTS_HAS_IMGUI
        const auto view = ui::game_view();
        const auto size = view.size;
        auto* list = ui::game_background();
        // An earlier frame's occlusion tests (take_probe_results): a label is
        // hidden when no part of a small square at its depth passed against
        // the solid scene.
        std::vector<renderer::OcclusionProbe::Point> probe_points;
        std::vector<std::size_t> probe_labels;
        const auto label_key = [](const WorldLabel& label) {
            if (label.key != 0) return label.key;
            std::size_t key = std::hash<std::string>{}(label.text);
            for (const float v : {label.position.x, label.position.y, label.position.z}) {
                key = key * 1000003u ^ std::hash<long long>{}(static_cast<long long>(std::floor(v * 4.0f)));
            }
            return key;
        };
        // Far labels first, so near ones are drawn on top.
        std::sort(labels.begin(), labels.end(), [&](const WorldLabel& a, const WorldLabel& b) {
            return glm::distance(a.position, last_eye_) > glm::distance(b.position, last_eye_);
        });
        for (const auto& label : labels) {
            const auto clip = last_view_projection_ * glm::vec4{label.position, 1.0f};
            if (clip.w <= 0.1f) continue;
            const auto ndc = glm::vec3{clip} / clip.w;
            if (ndc.x < -1.2f || ndc.x > 1.2f || ndc.y < -1.2f || ndc.y > 1.2f || ndc.z < 0.0f || ndc.z > 1.0f) continue;
            const ImVec2 anchor{(ndc.x * 0.5f + 0.5f) * size.x, (0.5f - ndc.y * 0.5f) * size.y};
            if (label.occludable && probe_) {
                const auto key = label_key(label);
                if (anchor.x >= 0.0f && anchor.y >= 0.0f && anchor.x < size.x && anchor.y < size.y &&
                    probe_points.size() < renderer::OcclusionProbe::max_points) {
                    probe_points.push_back({.ndc = {ndc.x, ndc.y}, .depth = ndc.z});
                    probe_labels.push_back(key);
                }
                if (hidden_labels_.contains(key)) continue;
            }
            if (label.hint) {
                const auto box = hud::hint_size(label.text);
                const ImVec2 corner{anchor.x - box.x * 0.5f, anchor.y - box.y};
                const float opacity = static_cast<float>((label.colour >> 24) & 0xffu) / 255.0f;
                hud::hint(list, corner, label.text, label.colour, 10.0f, 10.0f, 5.0f, opacity, true);
                continue;
            }
            const auto text_size = ImGui::CalcTextSize(label.text.c_str());
            const ImVec2 corner = view.offset(anchor.x - text_size.x * 0.5f, anchor.y - text_size.y);
            const auto alpha = static_cast<std::uint32_t>(((label.colour >> 24) & 0xffu) * 0xb0u / 0xffu);
            list->AddRectFilled({corner.x - 3.0f, corner.y - 2.0f}, {corner.x + text_size.x + 3.0f, corner.y + text_size.y + 2.0f},
                                alpha << 24, 3.0f);
            list->AddText(corner, label.colour, label.text.c_str());
        }
        // Tested in this frame's scene pass (draw_before_translucent).
        if (probe_) {
            label_probe_points_ = std::move(probe_points);
            label_probe_keys_ = std::move(probe_labels);
        }
#endif
    }
    std::optional<renderer::rts::SkySimulation> sky_simulation_;
    std::optional<renderer::rts::SkyState> sky_state_;
    std::unique_ptr<renderer::SkyRenderer> sky_renderer_;
    std::unique_ptr<renderer::NativeSky> native_sky_; // openRTS's own sky (renderer::native_sky())
    [[nodiscard]] bool native_sky_on() const { return native_sky_ && sky_state_ && renderer::native_sky(); }
    std::unique_ptr<renderer::RouteStreamer> streamer_;
    std::unique_ptr<renderer::ModelLibrary> library_;
    float forest_distance_ = 0.0f; // the forests' clearance they were built with
    // RTS's flashlight (Num2 / Shift+`): off at the start, as RTS's (0x4044B9).
    bool flashlight_ = false;
    glm::vec3 flashlight_forward_{0.0f, 0.0f, -1.0f};
    // F12: the map's objects and their properties.
    mutable Inspector inspector_;
    // Ctrl+F9: the tapes drawn as a speed recorder's paper.
    mutable TapeView tape_view_;
    mutable TapeHandIn tape_handin_;
    mutable SignalReportWindow signal_report_;
    mutable double signal_report_from_ = 0.0;
    mutable bool signal_report_tested_ = false;
    double tape_trip_over_ = 0.0; // s he has had no train
    double tape_test_at_ = 0.0;
    // The player's own control desks: read here, at work in the train
    // (TrainView::step_desk), their window drawn with the others.
    mutable Desks desks_;
    // The ray through a point of the picture (-1..1, up), by the last frame's camera.
    [[nodiscard]] std::optional<glm::vec3> ray_at(const float x, const float y) const {
        const glm::vec4 far = glm::inverse(last_view_projection_) * glm::vec4{x, y, 0.5f, 1.0f};
        if (std::abs(far.w) <= 1e-9f) return std::nullopt;
        const glm::vec3 to = glm::vec3(far) / far.w - last_eye_;
        if (glm::length(to) <= 1e-6f) return std::nullopt;
        return glm::normalize(to);
    }
    [[nodiscard]] InspectorWorld inspector_world() const {
        return {.instances = streamer_ ? &streamer_->visible_instances() : nullptr,
                .library = library_.get(),
                .vfs = content_.vfs().get(),
                .origin = origin_,
                .trains = train_.get(),
                .root = content_.root(),
                .camera_tile = camera_tile()};
    }
    // The tile the camera's eye is in (none before the route's origin).
    [[nodiscard]] std::optional<std::pair<std::int32_t, std::int32_t>> camera_tile() const {
        if (!track_ && !streamer_) return std::nullopt;
        const auto at = renderer::route_position(last_eye_, origin_);
        return std::pair{at.tile_x, at.tile_z};
    }
    // The loaders' in-game budget (core::set_load_playing) or the loading's:
    // the loading's while what the driver needs around the camera stays
    // behind (needed_behind), more than load_behind_floor tiles, models
    // and uploads waiting for
    // load_behind_after running (a slow PC's backlog, the loading given up
    // at its limit), till no more than that floor wait. A tile's edge
    // crossed on a usual PC is in long before: its budget stays the game's.
    // Without it a weak CPU held to two cores never got the rails left at
    // the loading's limit (testers' FX bench, 2026-12-15).
    bool load_caught_up() {
        const std::size_t behind = needed_behind();
        const auto now = std::chrono::steady_clock::now();
        if (behind <= load_behind_floor) {
            load_behind_since_.reset();
            if (load_catching_up_) {
                load_catching_up_ = false;
                std::cout << tr("loading: the world around the camera is in; the loaders keep to the game's threads again") << std::endl;
            }
            return true;
        }
        if (!load_behind_since_) load_behind_since_ = now;
        if (!load_catching_up_ && now - *load_behind_since_ >= load_behind_after) {
            load_catching_up_ = true;
            std::cout << trf("loading: the world around the camera is behind (%zu to load for %d s); the loaders take the loading's threads till it is in",
                             behind, static_cast<int>(std::chrono::duration_cast<std::chrono::seconds>(now - *load_behind_since_).count()))
                      << std::endl;
        }
        return !load_catching_up_;
    }
    // What the driver needs that is still loading: the tiles around the
    // camera, the track's, signals', posts', crossings' and trains' models
    // (load_rank below first_scenery_rank). Trees, houses and cars come with
    // the game's slots: with them counted the loaders held the loading's
    // slots for the whole flight on the FX held to two cores, the frame's
    // 1% low 26 -> 15 fps (testers' bench, 2026-12-15).
    [[nodiscard]] std::size_t needed_behind() const {
        const auto streamed = streamer_->stats();
        const auto library = library_->stats();
        return streamed.waiting_tiles + streamed.needed_model_assets + library.needed_uploads;
    }
    static constexpr std::size_t load_behind_floor = 4;
    static constexpr std::chrono::seconds load_behind_after{8};
    bool load_catching_up_ = false;
    std::optional<std::chrono::steady_clock::time_point> load_behind_since_;

    // The start's loading screen (update_loading).
    static constexpr double loading_limit = 120.0;
    SceneLoading loading_;
    std::chrono::steady_clock::time_point loading_since_{};
    int loading_quiet_ = 0;
    std::size_t loading_peak_ = 0;
    double loading_report_ = 0.0; // s into the loading of its last progress line
    std::optional<TrackView> track_;
    std::unique_ptr<TrainView> train_;
    // The consist editor's train on the track (editor_show_consist) and where it stands.
    std::uint64_t editor_consist_id_ = 0;
    std::int32_t editor_lamp_ = -1; // editor_car_lamp
    std::string editor_lamp_car_;
    std::optional<simulation::TrackLocation> editor_consist_where_;
    double editor_consist_length_ = 0.0;
    std::vector<std::size_t> editor_consist_marks_; // its cars outlined
    std::unique_ptr<ActivityView> activity_; // a scenario (--activity)
    std::set<std::int32_t> reported_;        // --capture-report: the menus picked from
    std::unique_ptr<NetSession> net_; // --mp-connect: the server's game
    std::unique_ptr<GameModWorld> mod_world_; // the script mods' (mod_world)
    const TrainView* car_overrides_given_ = nullptr; // this train_ knows where to ask what is set for a car
    double time_ahead_ = 0.0;              // the last update's (time_ahead())
    SceneClock last_clock_;                // the last update's (a save takes it)
    bool start_game_loaded_ = false;        // --load's save put back
    std::optional<SavedClock> saved_clock_; // a loaded game's, for the window's clock
#ifdef OPENRTS_HAS_IMGUI
    mutable ConsolePanel console_panel_; // --mp-console: the dispatcher's window
    mutable ArmConsole arm_console_;     // ... and the interlocking's АРМ in it (after net_: it goes first)
    mutable ChatWindow chat_;            // a network game's chat and radio
#endif
    std::unique_ptr<TrackControl> track_control_;
    std::unique_ptr<TrackControl> editor_map_;      // the map editor's Map tab (a view only)
    std::optional<glm::vec3> editor_teleport_;      // its double click, for the Edit camera
    const ViewerCamera* editor_other_camera_ = nullptr; // the tab not shown's camera (window_viewer's, lives on)
    mutable bool signal_names_ = false; // Ctrl+F7
    mutable bool place_names_ = false;  // F7
    // Ctrl+Num* (RTS's): the objects' bounds and the pickups' loading zones
    // within object_bounds_range m of the eye (object_bounds.hpp).
    // OPENRTS_OBJECT_BOUNDS=1: shown from the start (a check's capture).
    mutable bool object_bounds_ = std::getenv("OPENRTS_OBJECT_BOUNDS") != nullptr;
    mutable std::unique_ptr<ObjectBoundsView> bounds_view_;
    static constexpr float object_bounds_range = 500.0f;
    bool signal_names_set_ = false;     // the F4 panel has the signals' names
    // The other players' names over the world (a network game).
    mutable bool player_names_ = remembered("player_names").value_or("1") != "0";
    mutable bool cab_labels_ = false;   // Alt held in the 3-D cab
    std::unique_ptr<SignalView> signals_;
    std::unique_ptr<simulation::AlsnSystem> alsn_; // the codes along the route
    std::unique_ptr<MissingModels> missing_models_;
    bool snapshot_signals_ = false; // the snapshot's aspects wait for the signals to load
    std::unique_ptr<CrossingView> crossings_;
    std::unique_ptr<RetarderSounds> retarder_sounds_;
    std::unique_ptr<CouplerSounds> coupler_sounds_; // openRTS's couplers' jerks
    std::unique_ptr<CargoView> cargo_; // pickups and the cars' cargo (docs/cargo.md)
    std::unique_ptr<SpeedPostView> posts_;                        // the speed posts' numbers
    std::unique_ptr<renderer::ScreenQuadRenderer> post_digits_;
    std::unordered_map<std::string, std::uint32_t> post_textures_; // ACE path key -> texture (0: failed)
    std::unique_ptr<RoadTraffic> roads_;
    std::unique_ptr<PersonModels> people_; // the figures of people, for those below
    std::unique_ptr<AnimatedFigures> figures_;
    std::unique_ptr<PlayerFigures> player_figures_;
    std::unique_ptr<PlatformPeopleView> platform_people_;
    std::unique_ptr<ModObjectsView> mod_objects_; // the script mods' world objects (stage 4)
    std::unique_ptr<StoresView> stores_;          // the open stores
    WorksView works_;                             // the route's works
    std::vector<mods::DrawnLight> mod_lights_;    // and their lights (stage 6)
    std::map<std::uint64_t, std::vector<mods::DrawnNode>> mod_car_nodes_; // the cars' posed nodes, by simulation car id
    std::map<std::uint64_t, std::pair<glm::vec3, glm::vec3>> mod_car_colours_; // their colours: tint, emission
    std::unique_ptr<PrecipitationView> precipitation_;
    bool precipitation_late_ = false; // set_precipitation_late: drawn over DLAA's output
    bool screens_late_ = false;       // set_screens_late: the cab screens over DLAA's or the TAA's output
    std::unique_ptr<SmokeView> smoke_;
    std::unique_ptr<SmokeView> snow_dust_; // the snow from under the wheels
    std::vector<ExhaustSource> exhausts_;  // this frame's nozzles, for each in turn
    std::unique_ptr<audio::SoundBank> weather_bank_;
    mutable std::shared_ptr<const audio::AudioClip> approach_bell_; // the console's (make_approach_bell)
    mutable std::shared_ptr<const audio::AudioClip> home_bell_;     // ... past the signal in front of the home signal (make_home_bell)
    WeatherSound weather_out_; // rain_ex / snow_ex
    WeatherSound weather_in_;  // rain_in / snow_in (openRTS)
    // The world's extras the viewer panel turns on and off (remembered).
    struct WorldEffects {
        bool traffic = true;
        bool precipitation = true;
        bool smoke = true;
        int snow_dust = 2; // the snow from under the wheels: 0 none, 1 little, 2 normal
        bool body_snow = true; // the snow maps' snow on the trains' bodies (docs/pbr-materials.md)
        bool rain_glass = true; // raindrops on the cab's glass, the wipers wiping them (openRTS)
        // How hard it rains or snows: 0 the weather's, 1 a drizzle, 2 rain,
        // 3 a downpour, 4 the player's (`strength_custom`, 0.1..3), 5 a
        // blizzard (3: half again a downpour's flakes, the fog some 200 m).
        int strength = 0;
        float strength_custom = 1.0f;
        bool fog = true; // a light fog while it rains or snows
        float fog_reach = 1.0f; // its distances times this (0.5 .. 4)
        // The wind near the ground (weather_cycle.hpp, scene_wind): the
        // environment's, or set by hand (2026-12-20, the user).
        WindChoice wind;
    };
    // How hard it rains or snows and the wind as they are now: the server's
    // (openrts_weather_effects) while it sends them, else the player's.
    [[nodiscard]] ui::WeatherEffectsChoice weather_effects_now() const {
        if (net_ && net_->server_weather_effects()) {
            const auto& e = *net_->server_weather_effects();
            return {.strength = e.strength, .amount = e.amount, .wind_by_hand = e.wind != 0, .wind_speed = e.wind_speed, .wind_from = e.wind_from};
        }
        return {.strength = effects_.strength,
                .amount = effects_.strength_custom,
                .wind_by_hand = effects_.wind.by_hand,
                .wind_speed = effects_.wind.speed,
                .wind_from = effects_.wind.from};
    }
    // The precipitation's amount (0..2) by the strength (the player's or
    // the server's), from the weather's.
    [[nodiscard]] float precipitation_amount(const float weather) const {
        // A strength chosen by hand: the dynamic weather's rain still comes
        // and goes by its own, grown to it from the first drops (a third of
        // it); the server's dynamic weather and strength alike.
        const float ramp = dynamic_weather_ ? std::clamp(weather_cycle().shown.precipitation / 0.24f, 0.0f, 1.0f) : 1.0f;
        const auto now = weather_effects_now();
        switch (now.strength) {
        case 1: return 0.35f * ramp;
        case 2: return 1.0f * ramp;
        case 3: return 1.9f * ramp;
        case 4: return std::clamp(now.amount, 0.1f, 3.0f) * ramp;
        case 5: return 3.0f * ramp;
        default: return weather;
        }
    }
    // The wind the rain, snow, smoke and snow dust take now (scene_wind):
    // set again when the choice (the player's, the server's, --wind) or
    // the environment changes, not only as the environment loads.
    [[nodiscard]] std::vector<formats::EnvWindLayer> wind_now() const {
        const auto now = weather_effects_now();
        static const std::vector<formats::EnvWindLayer> none;
        return scene_wind(environment_ ? environment_->wind : none, {.by_hand = now.wind_by_hand, .speed = now.wind_speed, .from = now.wind_from},
                          renderer::wind_override());
    }
    // What the route's environment blows now (its lowest layer that blows,
    // --wind's speed on it): for the panel's words.
    [[nodiscard]] std::optional<WindAt> environment_wind_now() const {
        if (!environment_) return std::nullopt;
        return environment_wind(scene_wind(environment_->wind, {}, renderer::wind_override()));
    }
    void refresh_wind() {
        const auto now = weather_effects_now();
        const std::tuple key{environment_, now.wind_by_hand, now.wind_by_hand ? now.wind_speed : 0.0f, now.wind_by_hand ? now.wind_from : 0.0f,
                             renderer::wind_override()};
        if (wind_key_ && *wind_key_ == key) return;
        wind_key_ = key;
        const auto wind = wind_now();
        if (precipitation_) precipitation_->set_wind(wind);
        if (smoke_) smoke_->set_wind(wind);
        if (snow_dust_) snow_dust_->set_wind(wind);
    }
    std::optional<std::tuple<const formats::EnvironmentDefinition*, bool, float, float, float>> wind_key_;
    [[nodiscard]] float weather_precipitation() const {
        return precipitation_amount(dynamic_weather_ ? 0.3f + 1.4f * weather_cycle().shown.precipitation : storm_ ? 1.7f : 1.0f);
    }
    float rain_clock_ = 0.0f, rain_since_ = 0.0f; // s
    // The cab glass's rain of this frame (environment()).
    mutable bool rain_cached_ = false;
    mutable float rain_cached_clock_ = 0.0f, rain_cached_amount_ = 0.0f;
    mutable std::optional<renderer::ModelRainGlass> rain_cached_value_;
    float snow_cover_ = 0.0f; // the snow on the models (0..1)
    bool snow_cover_started_ = false, snow_cover_winter_ = false;
    bool was_raining_ = false;
    mutable WorldEffects effects_ = [] {
        WorldEffects effects;
        effects.traffic = remembered("world_traffic").value_or("1") != "0";
        effects.precipitation = remembered("world_precipitation").value_or("1") != "0";
        effects.smoke = remembered("world_smoke").value_or("1") != "0";
        effects.snow_dust = std::clamp(std::atoi(remembered("world_snow_dust").value_or("2").c_str()), 0, 2);
        effects.body_snow = remembered("world_body_snow").value_or("1") != "0";
        effects.rain_glass = remembered("world_rain_glass").value_or("1") != "0";
        effects.strength = std::clamp(std::atoi(remembered("world_precipitation_strength").value_or("0").c_str()), 0, 5);
        effects.strength_custom = std::clamp(static_cast<float>(std::atof(remembered("world_precipitation_custom").value_or("1").c_str())), 0.1f, 3.0f);
        effects.fog = remembered("world_precipitation_fog").value_or("1") != "0";
        effects.fog_reach = std::clamp(static_cast<float>(std::atof(remembered("world_precipitation_fog_reach").value_or("1").c_str())), 0.5f, 4.0f);
        effects.wind.by_hand = remembered("world_wind").value_or("0") == "1";
        effects.wind.speed = std::clamp(static_cast<float>(std::atof(remembered("world_wind_speed").value_or("5").c_str())), 0.0f, 30.0f);
        effects.wind.from = std::clamp(static_cast<float>(std::atof(remembered("world_wind_from").value_or("270").c_str())), 0.0f, 360.0f);
        renderer::own_precipitation() = remembered("world_own_precipitation").value_or("1") != "0";
        renderer::precipitation_reach() =
            std::clamp(static_cast<float>(std::atof(remembered("world_precipitation_reach").value_or("30").c_str())), 18.0f, 60.0f);
        renderer::snow_eddies() = remembered("world_snow_eddies").value_or("0") == "1";
        renderer::snow_wind_volume() = remembered("world_snow_volume").value_or("0") == "1";
        return effects;
    }();
    std::size_t drawn_instances_ = 0;
    // The grass's blockers (renderer/grass_blockers.hpp): built from the
    // objects around the camera when they or their models change.
    void update_grass_blockers(const glm::vec3& eye) {
        if (!streamer_ || !library_) return;
        if (!experimental_ || renderer::grass_density() <= 0.0f) return; // no grass grown
        const auto& visible = streamer_->visible_instances();
        const auto found = still_.models();
        if (found.size() != visible.size()) return;
        const auto models = static_cast<std::size_t>(std::count_if(found.begin(), found.end(), [](const auto* m) { return m != nullptr; }));
        if (streamer_->visible_generation() == grass_blockers_generation_ && models == grass_blockers_models_) return;
        grass_blockers_generation_ = streamer_->visible_generation();
        grass_blockers_models_ = models;
        auto blockers = std::make_shared<renderer::GrassBlockers>();
        for (std::size_t k = 0; k < visible.size(); ++k) {
            const auto* model = found[k];
            const auto& instance = visible[k];
            if (instance.structure) {
                // openRTS's own road, platform or fence: the ground it covers.
                const double x = instance.position.tile_x * 2048.0 + instance.position.x, z = instance.position.tile_z * 2048.0 + instance.position.z;
                for (const auto& box : instance.structure->footprint) {
                    const auto centre = glm::vec3{instance.transform * glm::vec4{box.centre[0], 0.0f, box.centre[1], 0.0f}};
                    const auto along = glm::vec3{instance.transform * glm::vec4{box.along[0], 0.0f, box.along[1], 0.0f}};
                    blockers->add(x + centre.x, z + centre.z, along.x, along.z, box.half_length, box.half_width);
                }
                continue;
            }
            if (!model) continue;
            using Kind = formats::WorldObjectKind;
            if (instance.kind != Kind::static_object && instance.kind != Kind::collide_object && instance.kind != Kind::level_crossing
                && instance.kind != Kind::pickup)
                continue;
            const auto bounds = model->bounds();
            const glm::vec3 size = bounds.max - bounds.min;
            // Standing on the ground (its bottom near the shape's origin), not a wire or a bridge's span.
            if (bounds.min.y > 1.0f || size.x <= 0.0f || size.z <= 0.0f || size.x > 300.0f || size.z > 300.0f) continue;
            const glm::vec3 middle{(bounds.min.x + bounds.max.x) * 0.5f, 0.0f, (bounds.min.z + bounds.max.z) * 0.5f};
            const glm::vec3 at = glm::vec3{instance.transform * glm::vec4{middle, 1.0f}};
            if (glm::length(glm::vec2{at.x - eye.x, at.z - eye.z}) > 250.0f + 0.5f * std::max(size.x, size.z)) continue;
            // Not plants (trees, bushes, the routes' own grass and flowers);
            // the name looked at last, for the objects near the eye only.
            std::string name(instance.source_path.filename());
            for (auto& ch : name) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            static constexpr const char* plants[] = {"tree", "bush", "grass", "flower", "derev", "kust", "trava", "cvet", "les", "forest", "plant", "hedge"};
            if (std::any_of(std::begin(plants), std::end(plants), [&](const char* p) { return name.find(p) != std::string::npos; })) continue;
            const glm::vec3 axis = glm::vec3{instance.transform * glm::vec4{1.0f, 0.0f, 0.0f, 0.0f}};
            const float flat = std::hypot(axis.x, axis.z);
            if (flat < 1e-3f) continue;
            // In route metres: the instance's place plus the middle turned.
            const glm::vec3 turned = glm::vec3{instance.transform * glm::vec4{middle, 0.0f}};
            const double cx = instance.position.tile_x * 2048.0 + instance.position.x + turned.x;
            const double cz = instance.position.tile_z * 2048.0 + instance.position.z + turned.z;
            blockers->add(cx, cz, axis.x / flat, axis.z / flat, size.x * 0.5, size.z * 0.5);
        }
        renderer::set_grass_blockers(std::move(blockers));
    }
    void replant_forests() {
        std::vector<core::VirtualPath> forests;
        for (const auto& instance : streamer_->visible_instances()) {
            if (instance.kind != formats::WorldObjectKind::forest) continue;
            const auto* model = library_->find(instance.source_path);
            const double reach = (model ? model->bounds().radius + glm::length(model->bounds().center) : 300.0f) + 80.0; // a piece of a road: some 100 m
            const auto& p = instance.position;
            if (std::any_of(changed_structures_.begin(), changed_structures_.end(), [&](const formats::RoutePosition& o) {
                    return std::hypot((o.tile_x - p.tile_x) * 2048.0 + o.x - p.x, (o.tile_z - p.tile_z) * 2048.0 + o.z - p.z) < reach;
                }))
                forests.push_back(instance.source_path);
        }
        changed_structures_.clear();
        if (!forests.empty()) library_->notify_changes(forests);
    }
    std::vector<formats::RoutePosition> changed_structures_; // pieces put or taken away, their forests not planted again yet
    std::chrono::steady_clock::time_point structures_changed_{};
    std::uint64_t grass_blockers_generation_ = ~0ull;
    std::size_t grass_blockers_models_ = 0;
};

} // namespace

SceneLoadResult load_shape_scene(SceneContent content, const core::VirtualPath& shape, const float initial_frame) {
    // Said as it goes: a big shape's textures take seconds (2026-11-22).
    std::cout << trf("shape: loading %s and its textures", shape.str().c_str()) << std::endl;
    auto asset = renderer::load_model_asset(*content.vfs, shape, {});
    if (!asset.ok()) return {.error = "Shape load failed: " + asset.error};
    return {.scene = std::make_unique<ShapeScene>(std::move(content), std::move(asset), initial_frame)};
}

SceneLoadResult load_route_scene(SceneContent content, const core::VirtualPath& route) {
    const auto definition = formats::load_route_definition(*content.vfs, route);
    if (!definition.ok() || !definition.start) {
        return {.error = "Route load failed: "
                    + (definition.error.empty() ? std::string("RouteStart missing.") : definition.error)};
    }
    std::string track_error;
    auto network = simulation::TrackNetwork::load(*content.vfs, route, &track_error);
    if (!network) std::cout << trf("track network not loaded: %s", track_error.c_str()) << '\n';
    if (network) {
        // The hump's retarders (.objectindex).
        const auto retarders = simulation::load_retarders(*content.vfs, route, *network);
        if (!retarders.error.empty()) std::cout << trf("track retarders: %s", retarders.error.c_str()) << '\n';
        if (retarders.retarders)
            std::cout << trf("track retarders: %zu, their points %zu (not on the track %zu)", retarders.retarders, retarders.points, retarders.unplaced)
                      << '\n';
    }
    return {.scene = std::make_unique<RouteScene>(std::move(content), route, *definition.start,
                                                  formats::RouteGeo(definition.geo_anchor), definition.environments,
                                                  std::move(network))};
}

} // namespace openrts::viewer
#endif

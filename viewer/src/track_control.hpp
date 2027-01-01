// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#ifdef OPENRTS_HAS_WGPU
#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <utility>
#include <string>
#include <vector>

#include <openrts/formats/route_world.hpp>
#include <openrts/net/placement.hpp>
#include <openrts/net/play.hpp>
#include <openrts/net/voice.hpp>
#include <openrts/simulation/signals.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/simulation/train_route.hpp>
#include <openrts/trackmap/track_map.hpp>

#include "train_view.hpp"

namespace openrts::viewer {

// The Track control window (RTS's in-game "RTS track control", 0x549A60,
// docs/reverse/dispatcher.md): the route's map (trackmap::TrackMap) with
// the trains, their paths and routes; context menus on a train (jump to it,
// its path, role, uncouple, remove), on a junction (throw it, or switch it
// on the edited path), on a signal (its heads), on the track (spawn a
// consist, place path points). F7 opens it.
class TrackControl {
public:
    TrackControl(simulation::TrackNetwork& network, formats::RoutePosition origin);

    void toggle() noexcept { open_ = !open_; }
    // Signal names (route database, Ctrl+F7) by signal object, and by head
    // (each name by the track of its own heads, trackmap::TrackMap).
    void set_signal_names(std::function<std::string(std::uint32_t)> names) { map_.signal_name = std::move(names); }
    void set_signal_head_names(std::function<std::string(std::uint32_t head)> names) { map_.signal_head_name = std::move(names); }
    [[nodiscard]] bool is_open() const noexcept { return open_; }
    // A consist is being placed (Esc drops it).
    [[nodiscard]] bool placing() const noexcept { return placement_.active; }
    // The camera this frame, in scene coordinates against the scene's
    // current (floating) origin: the player's figure on the map.
    void set_viewer(const glm::vec3& eye, const glm::vec3& forward, const formats::RoutePosition& scene_origin) noexcept {
        eye_ = eye;
        forward_ = forward;
        scene_origin_ = scene_origin;
    }
    // "Teleport here": where to put the camera, on the route (absolute), the
    // track's height when known (else the ground there) and the yaw.
    struct Teleport {
        formats::RoutePosition at;
        bool on_track = false; // at.y is the track's height
        float yaw{};
    };
    [[nodiscard]] std::optional<Teleport> take_teleport() {
        auto request = teleport_;
        teleport_.reset();
        return request;
    }
    // Draws the window (ImGui builds) and acts on the trains and the network.
    void draw(TrainView& trains, simulation::SignalSystem* signals);

    // In a network game the server decides junctions and signals: a throw
    // and a signal's aspect go to it as requests (NetSession) instead of
    // acting here. `set_signal` empty: no signal control (a player).
    struct NetworkActions {
        // A signal that shows a wrong light, reported to the server (signal_report.hpp); whether it takes such reports.
        std::function<void(std::uint32_t object)> report_signal;
        std::function<bool()> takes_signal_reports;
        std::function<void(std::uint32_t node, std::uint32_t branch)> throw_junction;
        std::function<void(std::uint32_t item, std::optional<formats::SignalAspect> aspect)> set_signal;
        // The console: a consist placed on the map goes to the server (it
        // stands there, nobody's, until given to a player); a train removed.
        // Empty: a player, who cannot.
        struct PlaceOptions {
            std::uint32_t number{}; // 0: the server's lowest free
            std::string name;
            std::uint16_t kind{};   // RTS's: 0 STATIC, 1 PLAYER, 2 TRAFFIC, 3 LOOSE
            std::uint8_t state{};   // 0 cold, 1 on, 2 running
            std::uint8_t chocks{};  // under its head 1, its tail 2 (RTS's PlaceDrag)
            simulation::OwnCargoChoice own_cargo; // its loaded cars' (docs/cargo.md)
        };
        std::function<void(const std::string& consist, const simulation::TrackLocation& front, const PlaceOptions& options)> place_consist;
        std::function<void(std::uint64_t train)> remove_train; // the train as drawn here
        // RTS's hand route from the console: the selected train to a place
        // of the track (its junctions thrown, then 0x4619), cancelled; and
        // the route a train has (the distance left, laid from its rear).
        // Through the points to pass (Track control's "Точка проезда"),
        // marked in any order, not through another train; what was wrong, or empty.
        std::function<std::string(std::uint64_t train, const std::vector<simulation::TrackLocation>& via, const simulation::TrackLocation& to)> route_to;
        std::function<void(std::uint64_t train)> cancel_route;
        // Setting a route on the map as the server's own map does
        // (console_route): the ask (its train the server's, from `train`
        // drawn here), and the server's answers as they come.
        std::function<bool(std::uint64_t train, net::ConsoleRouteAsk ask)> console_route;
        std::function<std::optional<net::ConsoleRouteAnswer>()> console_route_answer;
        // RTS's own way: the route's length from the train's head (its rear,
        // `rear_first`) along the junctions as they stand (0x4619); the
        // dispatcher throws them first, then sets the end on the line.
        std::function<void(std::uint64_t train, float length, bool rear_first)> route_length;
        std::function<std::optional<std::pair<float, bool>>(std::uint64_t train)> route_left;
        // Whether the server has a train running rear first (consoles).
        std::function<bool(std::uint64_t train)> rear_first;
        // The car a train's driver sits in, as the server knows it
        // (consoles: its nick drawn by that car).
        std::function<std::optional<std::size_t>(std::uint64_t train)> driver_car;
        // The routes by signals waiting for their junctions: their ways
        // (consoles, 2026-11-29), drawn in orange over the junctions.
        std::function<std::vector<std::vector<net::ConsoleRouteSpan>>()> waiting_routes;
        // The routes given up as their train approached: the stretches whose
        // junctions are still held (2026-12-03), drawn in red.
        std::function<std::vector<std::vector<net::ConsoleRouteSpan>>()> releasing_routes;
        // Routes without a train (2026-12-03): whether the server takes them,
        // those it holds (drawn by their kind), one cancelled by its number.
        std::function<bool()> free_routes_available;
        std::function<std::vector<net::ConsoleFreeRoute>()> free_routes;
        std::function<void(std::uint32_t number)> cancel_free_route;
        // The train's number and name as the server keeps them ("№101
        // name", empty: its own label) and its notes (0x461A).
        std::function<std::pair<std::string, std::string>(std::uint64_t train)> train_names;
        // Its number and name as the server keeps them, and set (the
        // train's menu; 2026-11-21, the organiser).
        std::function<std::pair<std::uint32_t, std::string>(std::uint64_t train)> train_form;
        std::function<void(std::uint64_t train, std::uint32_t number, const std::string& name)> set_train_form;
        // A standing train put again by the server (2026-11-21): elsewhere
        // (the front of its first car) or with chocks under its ends (1 the
        // head, 2 the tail). Its chocks as the train here has them.
        std::function<void(std::uint64_t train, const simulation::TrackLocation& head)> move_train;
        std::function<void(std::uint64_t train, std::uint8_t chocks)> set_chocks;
        // Trains lifted off the track and put again later (the server's
        // "lift", 2026-12-12): one lifted (kept with its state, its cargo,
        // its player's); the server's list of them (asked for once); one put
        // again with its front there.
        std::function<void(std::uint64_t train)> lift_train;
        std::function<const std::vector<net::PlacementTrain>&()> lifted_trains;
        std::function<void()> ask_lifted;
        std::function<void(std::uint32_t key, const simulation::TrackLocation& head)> put_lifted;
        // Another owner of a train (the server's "owner", train-owners.md):
        // the players' nicks, one added or taken off.
        std::function<std::vector<std::string>()> player_nicks;
        std::function<void(std::uint64_t train, const std::string& nick, bool add)> set_owner;
        // Giving a train to a player with none (the console's "assign"): a
        // host's Track control assigns waiting players too.
        std::function<void(std::uint64_t train, const std::string& nick)> assign_train;
        // The server's record of a train (testers 2026-12-21): its category
        // (0 other, 1 passenger, 2 freight: the speed limits it obeys) and
        // whether a player has it; its category set by hand (-1: by its
        // number and cars again, the server's "category"); its kept state
        // dropped, started anew 0 cold, 1 switched on, 2 running (the
        // server's "resetstate").
        struct TrainRecord {
            std::uint16_t subtype{};
            bool owned = false;
        };
        std::function<std::optional<TrainRecord>(std::uint64_t train)> train_record;
        std::function<void(std::uint64_t train, int category)> set_category;
        std::function<void(std::uint64_t train, std::uint8_t state)> reset_state;
        // The console's Electrification panel (2026-11-29): an electrosection's
        // source (by its id: >= 0 that one, -1 as the route has it, -2 off)
        // and a substation switched, by the server for everyone; what the
        // trains draw by substation << 32 | phase (W), as the server relays
        // the players' 0x4649.
        std::function<void(std::uint32_t section, int source)> set_section_source;
        std::function<void(std::uint32_t substation, bool off)> set_substation;
        std::function<std::vector<std::pair<std::uint64_t, float>>()> power_loads;
        // A track retarder's point set by the console (0x464B to the server,
        // which tells everyone); empty in a network game: not set here.
        std::function<void(std::uint32_t retarder, std::uint32_t point, float setting)> set_retarder;
        // The dispatcher's radio zone (net/voice.hpp, 2026-12-12): his own
        // (circles and, since 2026-12-21, rectangles on this map; none: the
        // whole route), set (to the server, kept for the route), and every
        // dispatcher's as the server tells; whether the server takes
        // rectangles (none: not told yet). Each of the radio's channels has
        // its own (2026-12-31, the station radio's; none drawn there: as the
        // train radio's), and whether the server has the station radio's.
        std::function<net::RadioZone(net::RadioChannel)> radio_zone;
        std::function<void(const net::RadioZone&, net::RadioChannel)> set_radio_zone;
        std::function<std::vector<net::DispatcherZone>()> radio_zones;
        std::function<std::optional<bool>()> radio_rectangles;
        std::function<bool()> station_channel;
    };
    // The train picked on the map (as drawn here, 0 none).
    [[nodiscard]] std::uint64_t selected() const noexcept { return selected_; }
    void set_network_actions(NetworkActions actions) { network_actions_ = std::move(actions); }
    // The console's hand on the line (NetworkActions' set_section_source,
    // set_substation, power_loads), after set_network_actions.
    void set_power_actions(std::function<void(std::uint32_t, int)> section, std::function<void(std::uint32_t, bool)> substation,
                           std::function<std::vector<std::pair<std::uint64_t, float>>()> loads) {
        network_actions_.set_section_source = std::move(section);
        network_actions_.set_substation = std::move(substation);
        network_actions_.power_loads = std::move(loads);
    }
    // The console's hand on the track retarders (NetworkActions'
    // set_retarder), after set_network_actions.
    void set_retarder_action(std::function<void(std::uint32_t, std::uint32_t, float)> action) {
        network_actions_.set_retarder = std::move(action);
    }
    // The console's radio zone (NetworkActions' radio_zone, set_radio_zone,
    // radio_zones, radio_rectangles, station_channel), after set_network_actions.
    void set_radio_zone_actions(std::function<net::RadioZone(net::RadioChannel)> own,
                                std::function<void(const net::RadioZone&, net::RadioChannel)> set,
                                std::function<std::vector<net::DispatcherZone>()> all,
                                std::function<std::optional<bool>()> rectangles = {}, std::function<bool()> station_channel = {}) {
        network_actions_.radio_zone = std::move(own);
        network_actions_.set_radio_zone = std::move(set);
        network_actions_.radio_zones = std::move(all);
        network_actions_.radio_rectangles = std::move(rectangles);
        network_actions_.station_channel = std::move(station_channel);
    }
    void open() noexcept { open_ = true; }
    // A player's map in a network game (2026-11-30): a view only — the
    // trains, junctions and signals as they are, their info, "Teleport
    // here"; nothing thrown, set, placed or changed (the server's and its
    // dispatchers').
    void set_read_only(bool on) noexcept { read_only_ = on; }
    // The map editor's "Map" tab (docs/editor.md; the user, 2026-12-05: to
    // jump about the route): a view only, docked beside its Edit and Play
    // tabs, always open; a double click (or Ctrl+T) puts the Edit camera
    // there (take_teleport).
    // Its Play tab's camera too (set_viewer: the Edit tab's), scene
    // coordinates as set_viewer's; none: not drawn.
    void set_game_viewer(const std::optional<std::pair<glm::vec3, glm::vec3>>& eye_forward) noexcept { game_viewer_ = eye_forward; }
    void set_editor_tab() noexcept {
        editor_tab_ = true;
        read_only_ = true;
        open_ = true;
    }
    [[nodiscard]] bool read_only() const noexcept { return read_only_; }
    // Selects a train and centres the map on it.
    void show_train(TrainView& trains, std::uint64_t train);
    // Opens the map centred on a signal (its head's TDB item); the camera
    // stays (the console's approach notices, 2026-12-10). False: not found.
    bool show_signal(const simulation::SignalSystem& signals, std::uint32_t item);
    // Whether a train's arrow on the map is at its last car's end: moving,
    // the end it goes towards; standing, `standing_rear_first` (the end its
    // driver's active cab faces, or the server's head and way).
    [[nodiscard]] static bool map_rear_first(const simulation::Train& train, bool standing_rear_first);

private:
    enum class PickKind : std::uint8_t { none, train, junction, signal, track, start_point, plan_point, placement, retarder };
    struct Pick {
        PickKind kind = PickKind::none;
        std::uint64_t train{};
        std::uint32_t junction{};
        std::uint32_t signal{};     // signal object
        std::uint32_t retarder{}, retarder_point{}; // a track retarder's point
        std::size_t point{};        // plan point
        simulation::TrackLocation location; // track
        double x{}, z{};            // route metres of the click
    };

    [[nodiscard]] double world_x(const simulation::TrackPoint& point) const;
    [[nodiscard]] double world_z(const simulation::TrackPoint& point) const;
    [[nodiscard]] Pick pick(float mouse_x, float mouse_y, TrainView& trains, const simulation::SignalSystem* signals) const;
    // The track point nearest to the cursor within `reach` pixels.
    [[nodiscard]] std::optional<simulation::TrackLocation> nearest_track(float mouse_x, float mouse_y, double reach) const;
    void draw_map(TrainView& trains, const simulation::SignalSystem* signals);
    void draw_panel(TrainView& trains, simulation::SignalSystem* signals);
    // "Signal info": a window with everything about one signal object.
    void draw_signal_window(simulation::SignalSystem* signals);
    std::optional<std::uint32_t> signal_window_;
    void draw_menu(TrainView& trains, simulation::SignalSystem* signals);
    void apply_plan(TrainView& trains);
    void start_editing(TrainView& trains, std::uint64_t id);

    simulation::TrackNetwork* network_;
    formats::RoutePosition origin_;
    glm::vec3 eye_{};
    glm::vec3 forward_{0.0f, 0.0f, -1.0f};
    formats::RoutePosition scene_origin_;
    std::optional<std::pair<glm::vec3, glm::vec3>> game_viewer_; // the map editor's Play camera: eye, forward
    std::optional<Teleport> teleport_;
    // Map metres (against origin_) of a scene point.
    [[nodiscard]] double map_x(double scene_x) const;
    [[nodiscard]] double map_z(double scene_z) const;
    // A teleport to map point (x, z); `track` gives the height and heading.
    void request_teleport(double x, double z, const simulation::TrackPoint* track);
    trackmap::TrackMap map_;
    bool open_ = false;
    bool centred_ = false;
    std::uint64_t selected_ = 0;
    std::optional<std::uint32_t> selected_signal_;
    bool editing_ = false;
    simulation::PathPlan plan_;
    Pick menu_;
    std::string message_;
    char path_name_[64]{};
    // The uncouple menu's item under the cursor (testers 2026-12-13: which
    // end is car 1?): the map shows the cut it makes. The menu comes after
    // the map in a frame, so it sets the next one and the map draws it a
    // frame late; a closed menu clears it.
    struct CutHover {
        std::uint64_t train = 0;
        std::size_t at = 0; // cut before this car (0-based), 0 none
    };
    CutHover cut_hover_{};
    CutHover cut_hover_next_{};
    float wait_seconds_ = 60.0f;
    // A new radio zone circle's (the console's map menu), and a new
    // rectangle's (2026-12-21), along the track clicked: the train radio's,
    // the station radio's.
    float radio_radius_km_[2]{5.0f, 2.0f};
    float radio_length_km_[2]{10.0f, 4.0f}, radio_width_km_[2]{2.0f, 1.0f};
    // One shape of the dispatcher's own radio zone: a circle or a rectangle
    // (net::RadioZone's), by its index there; of which channel's zone.
    struct RadioShape {
        bool rectangle = false;
        std::size_t index{};
        net::RadioChannel channel = net::RadioChannel::train;
        bool operator==(const RadioShape&) const = default;
    };
    // The one being edited on the map (2026-12-12, the menu's "Edit the
    // circle" by a right click inside it; rectangles 2026-12-21): only that
    // one is dragged, by a point inside (moved), a circle by its edge (its
    // radius), a rectangle by an end (its length) or a side (its width), the
    // other end or side staying, or by its turning handle beyond an end (its
    // angle); Enter, Escape or a click outside it ends the editing.
    std::optional<RadioShape> radio_editing_;
    enum class RadioHandle : std::uint8_t { move, radius, end_ahead, end_behind, side_left, side_right, turn };
    // A drag of it: the zone as it is being changed, sent as the button is
    // let go; the zone as it was pressed, where, the centre against that
    // point (map metres), whether the cursor went 3 px yet (a click changes
    // nothing).
    struct RadioDrag {
        RadioShape shape;
        RadioHandle handle = RadioHandle::move;
        net::RadioZone zone;
        net::RadioZone pressed;
        ImVec2 press;
        double offset_x{}, offset_z{};
        bool moving = false;
    };
    std::optional<RadioDrag> radio_drag_;
    // The map point the menu was opened at (map metres), and the track's
    // way there when a track was clicked (degrees as a rectangle's angle).
    double menu_map_x_{}, menu_map_z_{};
    std::optional<float> menu_track_angle_;
    // The handle of the shape being edited under a screen point; none
    // outside it or when none is edited.
    [[nodiscard]] std::optional<RadioHandle> radio_handle_at(ImVec2 mouse) const;
    // The right click menu's part for a channel's radio zone (draw_menu).
    void radio_zone_menu(net::RadioChannel channel);
    // The server has the station radio's channel.
    [[nodiscard]] bool station_radio() const { return network_actions_.station_channel && network_actions_.station_channel(); }
    // The other dispatchers' zones as the server tells them (this console's
    // own left out).
    [[nodiscard]] std::vector<net::DispatcherZone> others_radio_zones() const;
    // The radio zone's shapes on the map (the overlay; their labels put
    // among the map's names before it is drawn).
    void radio_zone_labels();
    void draw_radio_zones(ImDrawList* draw) const;
    // The zone being edited as dragged now: the drag's, else the console's.
    [[nodiscard]] net::RadioZone own_radio_zone(net::RadioChannel channel) const;
    // A route point (map metres) as a radio circle's tile and tile metres.
    [[nodiscard]] net::RadioCircle radio_circle_at(double x, double z, float radius) const;
    // A rectangle's centre (map metres) and its corners on the screen
    // (its length's ends ahead, then behind; anticlockwise on the map).
    [[nodiscard]] std::pair<double, double> radio_centre(const net::RadioRectangle& rectangle) const;
    [[nodiscard]] std::array<ImVec2, 4> radio_corners(const net::RadioRectangle& rectangle) const;
    // Its turning handle on the screen: beyond its end ahead.
    [[nodiscard]] ImVec2 radio_turn_handle(const net::RadioRectangle& rectangle) const;
    char consist_filter_[64]{};
    int consist_choice_ = -1;
    bool spawn_ai_ = true;
    // The consist put down (as the ТЧД console's train form): its type, 0
    // by its cars, 1 passenger, 2 freight, 3 other; its state, 0 running, 1
    // on and standing, 2 cold (no air, pantographs down).
    int spawn_category_ = 0;
    int spawn_state_ = 0;
    void spawn_options();
    // A network game's placement: the number, name, kind and state the
    // server puts it with (STATIC and cold by default).
    char net_number_[16]{};
    char net_name_[128]{};
    int net_kind_ = 0;
    int net_state_ = 0;
    void net_spawn_options();
    // The train menu's number and name, for that train.
    std::uint64_t form_train_ = 0;
    char form_number_[16]{};
    char form_name_[128]{};
    bool focused_ = false; // the window has the keyboard focus

    // Putting a consist down: first a preview on the map, with the front car
    // and the way it faces marked; dragged along the track, turned, then
    // placed or dropped.
    struct Placement {
        bool active = false;
        std::string consist; // what TrainView::spawn takes
        TrainView::ConsistLayout layout;
        simulation::OwnCargoChoice own_cargo; // its loaded cars', out of layout.own_cargoes
        simulation::TrackLocation head; // the front of car 0, facing the way the train runs
        int grabbed = -1;               // the car being dragged
        // From the last layout: each car's front and rear where it fits.
        std::vector<std::pair<simulation::TrackPoint, simulation::TrackPoint>> cars;
        bool fits = false;
        std::string overlaps; // a train the preview runs into
        std::uint64_t moving = 0; // a train put again (its id), 0: a consist put on the track
        std::uint32_t lifted = 0; // a train lifted off the track put again (its key), 0: none
    };
    Placement placement_;
    // The train menu's "Move it": the preview made from the train's cars,
    // its front where the train's is.
    void start_moving(TrainView& trains, std::uint64_t id);
    // The train menu's chocks (none, head, tail, both).
    void chocks_menu(TrainView& trains, std::uint64_t id);
    // A network game's train menu: its category and its state reset (the
    // server's; NetworkActions' train_record, set_category, reset_state).
    void server_train_menus(std::uint64_t id);
    // The consist put down: its chocks (0 none, 1 head, 2 tail, 3 both).
    int spawn_chocks_ = 0;
    // The network's hand route: the points to pass, for train route_via_train_.
    // A route set on the map as the server's (console_route): the request,
    // the server's way for it, asked again when the request changes.
    struct Routing {
        bool active = false;
        std::uint64_t train = 0;
        bool free = false;     // a route without a train, from ask.from
        std::string from_name; // its start signal's name
        net::ConsoleRouteAsk ask;
        std::optional<net::ConsoleRouteAnswer> preview;
        bool dirty = true;
        double asked_at = -10.0;
    } routing_;
    // The way each train driven here had its active cab face last (its
    // arrow standing while he has none; no network game).
    std::map<std::uint64_t, bool> cab_rear_;
    void start_routing(std::uint64_t train, bool edit);
    // Its kind from the start (the signal menu's "Open for a train / shunting
    // route...", "Open by the invitation signal..."); the banner changes it.
    void start_free_routing(simulation::SignalSystem& signals, std::uint32_t object, bool shunting, bool invitation);
    void send_routing(net::ConsoleRouteAsk::Kind kind);
    void poll_routing();
    void routing_banner();
    void routing_menu();
    [[nodiscard]] std::vector<std::size_t> routing_numbers() const;
    void draw_routing(ImDrawList* draw);
    std::vector<simulation::TrackLocation> route_via_;
    std::uint64_t route_via_train_ = 0;
    // The way a train would go from its head (or rear) along the junctions
    // as they stand: drawn for the train picked, its route's end set on it.
    static constexpr double route_preview_metres = 6000.0;
    [[nodiscard]] std::optional<double> way_to(const simulation::TrackLocation& from, const simulation::TrackLocation& to) const;
    int net_chocks_ = 0;
    void start_placement(TrainView& trains, const std::string& consist, simulation::TrackLocation where);
    // A train lifted off the track (the server's list) shown at `where`.
    void start_lifted(TrainView& trains, const net::PlacementTrain& train, simulation::TrackLocation where);
    void lay_placement(TrainView& trains);
    // Moves the preview `metres` along the track (positive: the way it
    // faces); refused when the cars would leave the track.
    void slide_placement(TrainView& trains, double metres);
    // Moves the front to `where`, keeping the way it faces on the screen.
    void move_placement(TrainView& trains, simulation::TrackLocation where);
    // The same stretch of track, the front car at the other end.
    void turn_placement(TrainView& trains);
    void finish_placement(TrainView& trains);
    // The preview car under the cursor, -1 when none.
    [[nodiscard]] int placement_car_at(float mouse_x, float mouse_y) const;
    bool show_all_paths_ = false;
    bool show_electrification_ = false;
    bool name_settings_loaded_ = false; // the signal names' size and plates read from viewer_state.ini
    // The electrification layer: each node's stretches, built when first drawn.
    std::vector<std::vector<simulation::Electrification::Stretch>> electro_stretches_;
    std::vector<bool> electro_built_;
    double electro_built_at_ = -10.0; // ImGui's time they were last dropped to be read again
    void draw_electrification_panel(TrainView& trains);
    // The track retarders: whether they can be set here (not a player's
    // map, not while placing), one set (here, and by the console's server
    // too: every 0.1 s of a drag and as it ends), and their list.
    [[nodiscard]] bool retarders_editable() const noexcept;
    void set_retarder(std::uint32_t retarder, std::uint32_t point, float setting, bool done);
    void draw_retarder_panel();
    double retarder_sent_at_ = -1.0;
    bool show_retarder_list_ = false;
    NetworkActions network_actions_;
    bool read_only_ = false;
    bool editor_tab_ = false;
};

} // namespace openrts::viewer
#endif

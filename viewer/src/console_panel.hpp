// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <openrts/core/vfs.hpp>
#include <openrts/net/placement.hpp>
#include <openrts/net/play.hpp>
#include <openrts/ui/weather_controls.hpp>
#include <openrts/simulation/cargo.hpp>

namespace openrts::viewer {

// A consist of this installation (its name or virtual path) as the console
// sends it: by its cars, so the server needs only the cars' files.
[[nodiscard]] std::optional<net::ConsolePlace> consist_place(const core::Vfs& vfs, const std::string& consist, std::string& error);
// A new train's kind and state: the lists (ImGui builds), the kind as RTS's.
void new_train_kind_and_state(int& kind, int& state);
// Its chocks: 0 none, 1 under its head, 2 its tail, 3 both (RTS's PlaceDrag).
void new_train_chocks(int& chocks);
// The cargo of a new train's loaded cars, out of `cargoes` (a kind's code and
// name; none: no such cars, nothing drawn), and on how many of them.
void new_train_cargo(simulation::OwnCargoChoice& choice, const std::vector<std::pair<std::uint16_t, std::string>>& cargoes);
// Chocks under a place's head (1) and tail (2), beside the consist's own.
void put_chocks(net::ConsolePlace& place, std::uint8_t chocks);
[[nodiscard]] int new_train_kind(int choice);
}

#ifdef OPENRTS_HAS_IMGUI
namespace openrts::simulation {
class SignalSystem;
}
namespace openrts::viewer {

class NetSession;
class TrackControl;
class TrainView;

// The dispatcher's console (Пульт ДСП) on an openRTS server (--mp-console,
// docs/server.md): the game as the server holds it (players, trains with
// their owners and routes, the time) and its commands; station routes and
// signals as the server's window has them. The map is Track control: a
// junction thrown or a signal's aspect there goes to the server.
class ConsolePanel {
public:
    void draw(NetSession& net, TrainView& trains, TrackControl* map, const core::Vfs& vfs);
    // A train took an approach section (0x45DC): a notice kept for
    // notices() and true when the bell rings for it. Each on or off by the
    // log's checkboxes ("console_approach_bell" off by default, the user
    // 2026-12-11; "console_approach_notices" on; testers 2026-12-10: the notices also with
    // the bell off), for every station or for those picked
    // ("console_approach_stations": "*" every one, else the names joined by
    // '|'; testers 2026-12-10: a dispatcher with half the map rang all the
    // time).
    bool approach(const net::ConsoleApproach& approach);
    // A radio call heard (net::v2::RadioCall, the chat window's; 2026-12-13):
    // a notice of its own among them, "Calling: …" (`text`), the caller's
    // train as the map has it (0 none: a dispatcher, on foot).
    void radio_call(const std::string& text, std::uint64_t view_train);
    // The notices: small ones in the game's bottom right corner, 4 at most,
    // each 15 s (a call's 12 s); a click on one centres the map on its home
    // signal (the camera stays: the map's Ctrl+T takes it there), a call's
    // on the caller's train; its cross shuts it.
    void notices(TrackControl* map, const simulation::SignalSystem* signals, TrainView* trains = nullptr);

private:
    // "Станционные маршруты" (the server window's, rts_server.exe's
    // "Собрать маршрут"): the picked train's queue, what it can take next
    // (asked from the server), every train's queue.
    // The dispatching tab; the picked train's route setting (its queue, the
    // routes it can take); every train's queue.
    void dispatching(NetSession& net, TrainView& trains, TrackControl* map, const net::ConsoleTrain* chosen);
    void route_setting(NetSession& net, const net::ConsoleState& state);
    void all_queues(NetSession& net, const net::ConsoleState& state);
    // Queued for the train: the first `standing` of the routes set already
    // ahead of it, then the one picked (`picked`).
    void queue_routes(NetSession& net, const net::ConsoleNext& next, std::size_t standing, bool picked);
    // "Сигналы": every signal of a type, the defaults, the save.
    void signals(NetSession& net, const TrainView& trains);
    // "Погода" (2026-12-20, the user): the server's weather for everyone, as
    // its window's "Time and weather": what stands or the dynamic one, how
    // hard the rain and snow fall, the wind; sent as its commands (weather,
    // precipitation, wind).
    void weather(NetSession& net);
    // The strength and the wind as being set here: kept while a slider is
    // held, and after a change until the server's comes back so (3 s at most).
    ui::WeatherEffectsChoice weather_edit_;
    bool weather_editing_ = false;
    std::optional<ui::WeatherEffectsChoice> weather_sent_;
    double weather_sent_at_ = -10.0; // ImGui time

    bool back_ = false;                                      // the routes looked for the other way
    bool back_by_hand_ = false;                              // turned by the button: no more following its motion
    std::optional<std::pair<std::uint32_t, bool>> picked_;   // a route's ID, from its end
    bool from_standing_ = true;                              // the routes looked for from the end of those set already
    double queued_at_ = -10.0;                               // ImGui time of the last queue_routes
    bool hold_ = false;
    int priority_ = 0;
    std::string next_key_;     // the train and its queue's end the routes were asked for
    double next_asked_ = -10.0; // ImGui time
    std::vector<std::string> types_; // the route's signal types
    bool types_read_ = false;
    int type_ = -1;
    std::uint32_t selected_train_ = 0; // the server's id
    std::uint64_t map_selected_ = 0;   // the map's pick last followed
    // The dispatching tab's train list by the trains' numbers, else in the
    // server's order (as they were put on); remembered ("console_sort_by_number").
    std::optional<bool> sort_by_number_;
    std::optional<bool> approach_bell_;
    std::optional<bool> approach_notices_;
    bool approach_bell();
    [[nodiscard]] bool station_picked(const std::string& station) const;
    struct Notice {
        std::string text;
        std::uint32_t item{};
        double shown_at = -1.0; // ImGui time, -1 not drawn yet
        std::uint64_t id{};
        bool call = false;       // a radio call's (radio_call), not a bell's
        std::uint64_t train{};   // a call's: the caller's train on the map, 0 none
    };
    std::vector<Notice> notices_;
    std::uint64_t next_notice_ = 1;
    void bell_settings(const TrainView& trains, const core::Vfs& vfs);
    void save_bell_stations();
    std::optional<bool> bell_picked_only_;     // only the stations picked
    std::set<std::string> bell_stations_;      // those
    std::vector<std::string> route_stations_;  // the route database's, read once
    bool route_stations_read_ = false;
    std::uint32_t selected_user_ = 0;
    char signal_[64]{};
    char free_from_[64]{}; // a route without a train: its start signal
    char free_to_[128]{};  // and the signals it runs to
    char message_[256]{};
    char command_[256]{};
    char time_[16]{};
    char number_[16]{};
    // A new train's name, kind (STATIC, PLAYER, LOOSE, TRAFFIC) and state
    // (cold, on, running): STATIC and cold by default (the organiser,
    // 2026-11-21).
    char new_name_[128]{};
    int new_kind_ = 0;
    int new_state_ = 0;
    int new_chocks_ = 0;
    // The cargoes its loaded cars may have (the consist they were found for), the one chosen.
    std::string own_cargo_of_;
    std::vector<std::pair<std::uint16_t, std::string>> own_cargoes_;
    simulation::OwnCargoChoice own_cargo_;
    // Placements: a name; the trains of the one shown (the server's or one
    // kept here) with the ones picked to put; what the next file from the
    // server is for.
    void placements(NetSession& net, TrainView& trains);
    // The placement generator's form: the server's `generate` command.
    void generator(NetSession& net);
    int generate_count_ = 10;
    int generate_kind_ = 0; // any, passenger, freight, engines alone
    float generate_mass_[2]{}, generate_length_[2]{};
    char generate_at_[96]{};
    bool generate_depots_ = true, generate_by_line_ = true, generate_engine_ = true;
    char placement_name_[80]{};
    std::vector<net::PlacementTrain> shown_;
    std::vector<char> placement_picked_;
    std::string shown_from_;
    // Where the one shown is: the server's (by name) or here (by name); its
    // includes; the picked saved as another placement.
    std::string shown_server_, shown_local_;
    std::vector<std::string> shown_includes_;
    char subset_name_[80]{};
    enum class Awaited { none, show, keep } awaited_ = Awaited::none;
    std::string keep_as_;
    bool clear_first_ = false;
    std::vector<std::string> local_;
    bool local_listed_ = false;
    // The chosen train's form: its number, name and notes (0x461A), loaded
    // when another train is chosen; another dispatcher's change taken where
    // this one is not edited.
    std::uint32_t form_train_ = 0;
    char form_number_[16]{};
    char form_name_[256]{};
    char form_notes_[6144]{}; // within RTS's 0x3C00 a package, as UTF-16
    std::string form_name_seen_, form_notes_seen_;
    // A TRAFFIC train's speed form (km/h, m/s2), for that train.
    std::uint32_t traffic_form_ = 0;
    float traffic_kmh_ = 0.0f, traffic_up_ = 0.0f, traffic_down_ = 0.0f;
    // The train panel's uncoupling: the train and the coupling picked
    // (after car cut_at_, from 1).
    std::uint32_t cut_train_ = 0;
    std::uint32_t cut_at_ = 1;
    char consist_filter_[64]{};
    std::string consist_;
    std::string path_;
    std::size_t log_seen_ = 0; // log lines shown: scrolls down when more come
};

} // namespace openrts::viewer
#endif

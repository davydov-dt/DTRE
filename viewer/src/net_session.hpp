// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <glm/vec3.hpp>

#include <openrts/formats/route_world.hpp>
#include <openrts/net/connection.hpp>
#include <openrts/net/placement.hpp>
#include <openrts/net/play.hpp>
#include <openrts/net/snapshot.hpp>
#include <openrts/net/v2/messages.hpp>
#include <openrts/net/voice.hpp>
#include <openrts/net/world.hpp>
#include <openrts/net/player_figures.hpp>
#include <openrts/simulation/crossings.hpp>
#include <openrts/simulation/rail_code.hpp>

#include "stores_view.hpp"

namespace openrts::simulation {
class SignalSystem;
class TrackNetwork;
} // namespace openrts::simulation

namespace openrts::viewer {

class TrainView;

// openRTS watching a game on an RTS server (--mp-connect, docs/net.md,
// "Observer"): the server's world (time of day, junctions, signal aspects)
// and its trains, which other clients and the server drive. They are drawn
// one package interval behind and interpolated along the track, with the
// lights and pantographs their owners send. It sends the camera's place
// (player_pos, so the server relays the trains' looks to it) and asks each
// train's owner for its look (state_request 2); nothing else yet.
// The handover (2026-11-30): `ours` (TrainView::own_state of our train)
// with `theirs` (the cars handed over: "cars=" their uids in order, then
// their own_state) over their cars, found by uid in `uids` (our train's
// cars in order). Their cars' motion stays ours; the DLLs' states are
// theirs alone (ours run on).
struct HandoverMerge {
    std::string text;
    std::size_t cars{}, lines{}, dlls{};
};
[[nodiscard]] HandoverMerge merge_handover(const std::string& ours, const std::string& theirs, const std::vector<std::uint32_t>& uids);

class NetSession {
public:
    // The player's save (F2 in a network game): the driven train's state sent
    // to the server at once (its placements and autosave keep it) and kept
    // here as a dated copy, offered back when the train is his again.
    void save_now() noexcept { save_now_ = true; }
    // Our train passed a signal at danger: told to the server, its
    // dispatchers see it (2026-11-28: they did not).
    void signal_passed(std::uint64_t view_train, std::uint32_t item, std::uint8_t aspect);
    // A player with no train of his own and helping nobody (the free camera).
    [[nodiscard]] bool without_train() const noexcept {
        return !console_ && owned_.empty() && !(help_ && help_->at_controls());
    }
    // `early`: packages that came with the snapshot, after its end.
    // `console`: logged in as the dispatcher's console (--mp-console).
    // `host`: the room's host, a player whose Track control and console
    // window have the dispatcher's powers (user-hosted rooms).
    NetSession(std::shared_ptr<net::RtsConnection> connection, net::Snapshot snapshot,
               std::vector<net::ReceivedPackage> early, bool console = false, bool host = false);

    // The first call puts the snapshot's trains on the track; every call
    // applies what the server sent and moves the trains.
    // `camera`: where the player looks from, for player_pos.
    void update(simulation::TrackNetwork& network, simulation::SignalSystem* signals, TrainView& trains,
                const std::optional<formats::RoutePosition>& camera);
    // The server's time of day, once after it came.
    [[nodiscard]] std::optional<double> take_time_of_day() { return std::exchange(time_of_day_, std::nullopt); }
    [[nodiscard]] bool down() const noexcept { return down_; }
    // The level crossings the server's interlocking runs, by their track items; empty: none.
    [[nodiscard]] const simulation::CrossingSystem::Commands& level_crossings() const noexcept { return level_crossings_; }
    // How full the server says the open stores are (StoresView::tell); once a change.
    [[nodiscard]] const StoresView::Told* take_stores() noexcept { return std::exchange(stores_changed_, false) ? &stores_ : nullptr; }
    // What it said of the route's works since the last call (WorksView::tell).
    [[nodiscard]] std::vector<net::v2::Works> take_works() { return std::exchange(works_, {}); }
    // Why the connection ended: the server's goodbye (protocol v2; none:
    // the link broke, or an older server), and our side's word on it (the
    // server silent too long, TCP stuck while UDP came).
    [[nodiscard]] std::optional<net::v2::Bye> bye() const { return connection_ ? connection_->bye() : std::nullopt; }
    [[nodiscard]] net::RtsConnection::Drop drop() const noexcept { return connection_ ? connection_->drop() : net::RtsConnection::Drop::none; }
    // Logged in again after the connection broke (NetRejoin): the trains
    // this session put on the track go, a session on `connection` takes
    // this one's place with the server's world as on a join (this object
    // stays: what holds it holds the new one).
    void restart(std::shared_ptr<net::RtsConnection> connection, net::Snapshot snapshot, std::vector<net::ReceivedPackage> early,
                 TrainView& trains);
    // The link (docs/net.md, "Protocol v2"): 2 logged in by openRTS's
    // protocol v2, 1 by RTS's; the last ping's round trip (ms, -1 none yet,
    // and always in RTS's protocol); every train's cars as the server last
    // told them in v2 (train_structure), by server train.
    [[nodiscard]] int protocol() const noexcept { return connection_ ? connection_->protocol() : 1; }
    [[nodiscard]] double round_trip_ms() const noexcept { return connection_ ? connection_->round_trip_ms() : -1.0; }
    // The server's clock as the pongs give it (revision 3, the one clock:
    // net/v2/clock.hpp), as this frame's update read it.
    [[nodiscard]] const net::v2::ClockReading& shared_clock() const noexcept { return shared_clock_; }
    [[nodiscard]] const std::map<std::uint32_t, net::v2::TrainStructure>& structures() const noexcept { return structures_; }
    // A server's train in TrainView (another's or his own), 0 not on the track here.
    [[nodiscard]] std::uint64_t local_train(std::uint32_t server_train) const;
    // His own (this computer runs it) or one he is at the controls of.
    [[nodiscard]] bool drives(std::uint32_t server_train) const;
    // The dispatcher paused the game (0x4616): time and trains stand.
    [[nodiscard]] bool paused() const noexcept { return paused_; }

    // The dispatcher's console (openRTS's server, docs/server.md).
    [[nodiscard]] bool console() const noexcept { return console_; }
    // The host of a user-hosted room: a player with the dispatcher's powers.
    [[nodiscard]] bool host() const noexcept { return host_; }
    // An assistant host the host made (openrts_host_rights): the same
    // dispatcher powers, given and taken by the server while in the game.
    [[nodiscard]] bool assistant() const noexcept { return assistant_; }
    [[nodiscard]] bool dispatches() const noexcept { return console_ || host_ || assistant_; }
    // A command line for the server, as typed at its console.
    void send_command(std::string_view line);
    // A consist put on the track by its cars (console_place).
    void send_place(const net::ConsolePlace& place);
    // The station routes server train `train` can take next (console_next),
    // `back` the other way; the server's answer comes in next_routes().
    void ask_next_routes(std::uint32_t train, bool back);
    // A route set on the console's map as the server's map sets it
    // (console_route): its answer comes in take_route_answer().
    void send_console_route(const net::ConsoleRouteAsk& ask);
    [[nodiscard]] std::optional<net::ConsoleRouteAnswer> take_route_answer() { return std::exchange(route_answer_, std::nullopt); }
    // The build hash of the server's route when it is built from an openRTS
    // project (its hello's answer; docs/editor.md, 2.4).
    [[nodiscard]] const std::optional<net::RouteHash>& server_route_hash() const noexcept { return server_route_hash_; }
    [[nodiscard]] bool hello_answered() const noexcept { return hello_answered_; }
    [[nodiscard]] const std::optional<net::ConsoleNext>& next_routes() const noexcept { return next_routes_; }
    // The game's weather as the server last told it (openrts_weather), and
    // how many times it has: nothing from an older server.
    [[nodiscard]] const std::optional<net::OpenrtsWeather>& server_weather() const noexcept { return server_weather_; }
    // The server's clock pace and season (openrts_clock); none from a server
    // without it (its clock runs as real time).
    [[nodiscard]] const std::optional<net::OpenrtsClock>& server_clock() const noexcept { return server_clock_; }
    // How hard the rain and snow fall and the wind, as the server last told
    // them (openrts_weather_effects): over the player's own while there;
    // none from an older server.
    [[nodiscard]] const std::optional<net::OpenrtsWeatherEffects>& server_weather_effects() const noexcept { return server_weather_effects_; }
    [[nodiscard]] std::uint32_t weather_serial() const noexcept { return weather_serial_; }
    // Placements (docs/server.md, "Placements"): the server's list
    // ("placement list") and a placement's file ("placement get [name]"),
    // as its last answers came; the file taken once.
    [[nodiscard]] const std::vector<std::string>& placement_names() const noexcept { return placement_names_; }
    [[nodiscard]] std::optional<std::string> take_placement_text() { return std::exchange(placement_text_, std::nullopt); }
    // The trains lifted off the track (the server's "lift", 2026-12-12):
    // as the server last told them ("lifted get", and anew after each
    // change), each with its key (lifted_key); asked for once (ask_lifted).
    [[nodiscard]] const std::vector<net::PlacementTrain>& lifted_trains() const noexcept { return lifted_; }
    void ask_lifted() {
        if (!lifted_asked_) send_command("lifted get");
        lifted_asked_ = true;
    }
    // A line in the console's log (a problem found here).
    void note(std::string line) { console_log_.push_back(std::move(line)); }
    // The game as the server last told the console (every second).
    [[nodiscard]] const std::optional<net::ConsoleState>& console_state() const noexcept { return console_state_; }
    // Each train's head and way, apart (openrts_console_heads, 2026-11-29);
    // none from a server before 0.53.
    // The routes by signals waiting for their junctions (openrts_console_waiting).
    [[nodiscard]] const std::vector<net::ConsoleWaitingRoute>& console_waiting() const noexcept { return console_waiting_; }
    // A console: what the players' trains draw from each substation phase
    // (key substation << 32 | phase, W), from the reports of the last 2.5 s
    // the server relays (0x4649).
    [[nodiscard]] std::vector<std::pair<std::uint64_t, float>> power_loads() const;
    [[nodiscard]] const net::ConsoleWaitingRoute* console_waiting(const std::uint32_t train) const {
        for (const auto& w : console_waiting_)
            if (w.train == train) return &w;
        return nullptr;
    }
    // The routes given up as their train approached, their junctions still
    // held (openrts_console_releasing, 2026-12-03): `why` the junctions,
    // `waited` the seconds left, the spans the stretch held.
    [[nodiscard]] const std::vector<net::ConsoleWaitingRoute>& console_releasing() const noexcept { return console_releasing_; }
    [[nodiscard]] const net::ConsoleWaitingRoute* console_releasing(const std::uint32_t train) const {
        for (const auto& r : console_releasing_)
            if (r.train == train) return &r;
        return nullptr;
    }
    [[nodiscard]] const net::ConsoleHead* console_head(const std::uint32_t train) const {
        const auto it = console_heads_.find(train);
        return it != console_heads_.end() ? &it->second : nullptr;
    }
    // A TRAFFIC train as the server drives it (after the heads, 2026-12-09);
    // none from an older server.
    [[nodiscard]] const net::ConsoleTraffic* console_traffic(const std::uint32_t train) const {
        const auto it = console_traffic_.find(train);
        return it != console_traffic_.end() ? &it->second : nullptr;
    }
    // The commands sent and what the server answered, the dispatchers'
    // messages, oldest first.
    [[nodiscard]] const std::vector<std::string>& console_log() const noexcept { return console_log_; }
    // A junction's new position for the server (0x460A, as RTS's console
    // sends its route's junctions); rts_server.exe sets it as sent, its lock
    // byte too (0x40C52C), and sends everyone the result.
    void request_junction(std::uint32_t node, std::uint32_t branch);
    // Switches our train set and asked the server for (node: branch, when),
    // and those it refused, left to its word till then (2026-11-28: asked
    // again each step, a refused switch went back and forth here, the
    // КЛУБ reading another signal's red).
    std::map<std::uint32_t, std::pair<std::uint32_t, double>> asked_junctions_;
    std::map<std::uint32_t, double> refused_junctions_;
    double junction_clock_ = 0.0;
    // A hand switch thrown on foot (0x4642, rts1.exe 0x4D1EB8: the junction
    // and the branch): the server throws it unless it is locked or reserved
    // (rts_server.exe 0x40C5A4) and sends everyone the result.
    void ask_junction(std::uint32_t node, std::uint32_t branch);
    // RTS's hand route (0x4619, the console's "Задать маршрут"): `length` m
    // from the train's head along the junctions as they stand, from its rear
    // when `rear_first`; below 0 cancels it. The junctions go first
    // (request_junction), as RTS's console sends them.
    void send_route(std::uint32_t server_train, float length, bool rear_first);
    // The distance a train's route has left, as the server last sent it
    // (0x4619), and whether it is laid from the rear; nothing: no route.
    [[nodiscard]] std::optional<std::pair<float, bool>> route_left(std::uint32_t server_train) const;
    // A train's name and notes (0x461A, the console's train form's
    // "Название" and "Заметки"; RTS's server sends them to everyone, its
    // clients keep none): as the server last sent them, nothing none.
    struct TrainNames {
        std::u16string name, notes;
    };
    [[nodiscard]] const TrainNames* train_names(std::uint32_t server_train) const;
    // Its number as the console's state has it (0: not known).
    [[nodiscard]] std::uint32_t train_number(std::uint32_t server_train) const;
    // The console's: a train's name and notes for the server (0x461A), which
    // sends them to everyone.
    void send_train_names(std::uint32_t server_train, const std::u16string& name, const std::u16string& notes);
    // The console's: a track retarder's point set (0x464B, RTS's own), which
    // the server sends to everyone.
    void send_retarder(std::uint32_t retarder, std::uint32_t point, float setting);
    // The TrainView train a server train is drawn as (0 none), and back.
    [[nodiscard]] std::uint64_t view_train(std::uint32_t server_train) const;
    [[nodiscard]] std::uint32_t server_train(std::uint64_t view_train) const;

    // --- Chat and voice (net/voice.hpp, docs/net.md, "Chat and voice").
    // The server takes them (its hello's answer; a dispatcher's console:
    // any openRTS server).
    [[nodiscard]] bool chat_server() const noexcept { return console_ || chat_server_; }
    [[nodiscard]] bool voice_server() const noexcept { return console_ || voice_server_; }
    // The server records the talks (its hello; a console hears it in the chat).
    [[nodiscard]] bool voice_recorded() const noexcept { return voice_recorded_; }
    void send_chat(const net::ChatMessage& message);
    // By UDP while the datagrams get through, else TCP (RtsConnection::send_voice).
    void send_voice(const net::VoiceFrame& frame);
    // What came since the last take (the chat's lines, the talks' frames).
    [[nodiscard]] std::vector<net::ChatMessage> take_chat() { return std::exchange(chat_in_, {}); }
    [[nodiscard]] std::vector<net::VoiceFrame> take_voice() { return std::exchange(voice_in_, {}); }
    // The radio call (protocol v2's radio_call, net/v2/messages.hpp): an
    // openRTS server of protocol 2 takes it (one of RTS's protocol has
    // none); ours sent bare (the server says who calls); the calls that
    // came since the last take, ours back too (`echo`), those older than
    // 10 s left out (they came while no game window took them).
    [[nodiscard]] bool radio_calls() const noexcept { return connection_ && connection_->protocol() == 2; }
    // The server is known to answer radio calls: of protocol 2 and of a
    // version that has them (the welcome's program; one that names none is
    // taken to). After the event of 2026-12-19 a late answer was said as
    // "the server takes no calls".
    [[nodiscard]] bool server_takes_calls() const;
    void send_radio_call(net::RadioChannel channel = net::RadioChannel::train);
    // The station radio's channel beside the train radio's (net/voice.hpp,
    // RadioChannel; 2026-12-31): the server has it (protocol v2's revision 8;
    // an older one would relay a talk on it as the train radio's: none is
    // sent it); the channels heard here (a bit each), said to it when they
    // change.
    [[nodiscard]] bool station_channel() const noexcept { return connection_ && connection_->revision() >= net::v2::station_channel_revision; }
    void hear_radio(std::uint32_t channels);
    [[nodiscard]] std::vector<net::v2::RadioCall> take_radio_calls();
    // The script mods' messages and the forms (protocol v2 revision 3,
    // docs/mods-api.md §1.4, §6.8, §6.10): those the server sent since the
    // last take (type, body), and ours to it; false when this server takes none.
    [[nodiscard]] std::vector<std::pair<std::uint32_t, net::Bytes>> take_mods_messages();
    // A speed recorder's tape handed in for decoding (tape_handin.hpp): the
    // server knows of it at all, a piece of it, the server's answers.
    [[nodiscard]] bool takes_tapes() const noexcept;
    bool send_tape_part(const net::v2::TapePart& part);
    [[nodiscard]] std::vector<net::v2::TapeAnswer> take_tape_answers() { return std::exchange(tape_answers_, {}); }
    // A signal that shows a wrong light (signal_report.hpp): this server keeps such reports
    // (it says so as we join), one of ours, its answers.
    [[nodiscard]] bool takes_signal_reports() const noexcept;
    bool send_signal_report(const net::v2::SignalReport& report);
    [[nodiscard]] std::vector<net::v2::SignalAnswer> take_signal_answers() { return std::exchange(signal_answers_, {}); }
    bool send_mods_message(std::uint32_t type, const net::Bytes& body);
    // The interlocking's messages of a dispatcher's console (protocol v2,
    // types 48 to 79, net/v2/signalling.hpp; the АРМ's window, arm_console.cpp):
    // those the server sent since the last take (type, text), and ours to it;
    // false when this is no console or the server's protocol is not v2.
    [[nodiscard]] std::vector<std::pair<std::uint32_t, std::string>> take_signalling();
    bool send_signalling(std::uint32_t type, std::string_view text);
    // The approach bells come since the last take (a console's, 0x45DC).
    [[nodiscard]] std::vector<net::ConsoleApproach> take_approaches() { return std::exchange(approaches_, {}); }
    // The dispatcher's radio zone (a console's, net/voice.hpp): his own,
    // sent to the server and kept here, and every dispatcher's as the
    // server tells (0x45DA). The station radio's a zone of its own (none
    // drawn: as the train radio's), kept here too when the server has no
    // such channel.
    void send_radio_zone(const net::RadioZone& zone, net::RadioChannel channel = net::RadioChannel::train);
    [[nodiscard]] const net::RadioZone& radio_zone() const noexcept { return radio_zone_; }
    [[nodiscard]] const net::RadioZone& station_zone() const noexcept { return station_zone_; }
    [[nodiscard]] const std::vector<net::DispatcherZone>& radio_zones() const noexcept { return radio_zones_; }
    // Whether the server takes rectangles (its list came with them,
    // 2026-12-21); none: no list yet. An older one takes the circles that
    // stand for them (net/voice.hpp).
    [[nodiscard]] std::optional<bool> radio_rectangles() const noexcept { return radio_rectangles_; }

    // --- Players and helpers (docs/net.md, "Players and helpers").
    // The server is openRTS's: it answered openrts_hello (helpers need it).
    [[nodiscard]] bool openrts_server() const noexcept { return openrts_server_; }
    // The server keeps trains' owners (net::openrts_feature_owners): nobody
    // asks to be a helper.
    [[nodiscard]] bool owners_server() const noexcept { return owners_server_; }
    // The server takes routes without a train (openrts_feature_free_routes,
    // 2026-12-03), and those it holds (openrts_console_free_routes).
    [[nodiscard]] bool free_routes_server() const noexcept { return free_routes_server_; }
    [[nodiscard]] const std::vector<net::ConsoleFreeRoute>& console_free_routes() const noexcept { return console_free_routes_; }
    // Why a queued segment waits (openrts_console_segment_waits,
    // 2026-12-05); none when it does not, or from a server before it.
    [[nodiscard]] const net::ConsoleSegmentWait* segment_wait(const std::uint32_t segment) const {
        const auto it = segment_waits_.find(segment);
        return it != segment_waits_.end() ? &it->second : nullptr;
    }
    // Our rights for another player on our trains (docs/train-owners.md,
    // stage 2; net::rights_*), kept on this computer and told to the server.
    [[nodiscard]] std::uint8_t rights_for(const std::string& nick) const;
    void set_rights(const std::string& nick, std::uint8_t rights);
    // Its game is a thunderstorm (its answer to openrts_hello).
    [[nodiscard]] bool server_storm() const noexcept { return server_storm_; }
    // The server lets its game be joined from Discord: the address it gives
    // (empty: the one we connected to), its players and places (0 no
    // limit); nothing: not allowed.
    struct DiscordJoin {
        std::string address;
        int players = 0;
        int places = 0;
    };
    [[nodiscard]] const std::optional<DiscordJoin>& discord_join() const noexcept { return discord_join_; }
    // A server train as the players know it: its name or number.
    [[nodiscard]] std::string train_label(std::uint32_t server_train) const;
    // The other players as the server relays their places (player_pos),
    // heard within the last 20 s.
    struct Player {
        std::uint32_t user{};
        std::string nick;
        std::uint32_t train{};          // the server train he is in, 0 none
        formats::RoutePosition at;      // his camera's place
        double heard{};                 // when, s of this session
    };
    // `trains`: those riding in a train drawn here placed on its car as it
    // is drawn now (their PlayerPlace, revision 4), else by their camera's
    // place as heard.
    [[nodiscard]] std::vector<Player> players(const TrainView* trains = nullptr) const;
    // The other players' figures as they stand now (v2::PlayerBody, revision
    // 8): on the ground, or in the car `key` of TrainView (0: this game has
    // no such car drawn). None for who is in the free camera or on an older
    // openRTS: their name alone.
    struct PlayerFigure {
        std::uint32_t user{};
        std::uint32_t key{};
        net::FigureTrail::Shown shown;
    };
    [[nodiscard]] std::vector<PlayerFigure> figures() const;
    // Our help: asked for, given, refused, ended (the server's last word).
    struct Help {
        std::uint32_t train{};          // the server train
        std::uint32_t engineer{};
        std::string nick;               // the engineer's
        net::HelperState state = net::HelperState::ended;
        std::uint32_t seat{};           // an owner's car (its uid), 0 none
        // At its controls: a helper, or an owner of it (docs/train-owners.md).
        [[nodiscard]] bool at_controls() const noexcept {
            return state == net::HelperState::helping || state == net::HelperState::owner || guest();
        }
        [[nodiscard]] bool guest() const noexcept { return state == net::HelperState::guest || state == net::HelperState::guest_controls; }
        [[nodiscard]] bool owner() const noexcept { return state == net::HelperState::owner || state == net::HelperState::owner_away; }
    };
    [[nodiscard]] const std::optional<Help>& help() const noexcept { return help_; }
    void ask_to_help(std::uint32_t server_train);
    void stop_helping();
    // The engineer's: players asking to help him, and his helpers.
    struct Helper {
        std::uint32_t user{};
        std::uint32_t train{};
        std::string nick;
        bool owner = false; // owns it with us (docs/train-owners.md)
    };
    [[nodiscard]] const std::vector<Helper>& asking() const noexcept { return asking_; }
    [[nodiscard]] const std::vector<Helper>& helpers() const noexcept { return helpers_; }
    void answer(std::uint32_t user, bool take);
    void drop_helper(std::uint32_t user);

private:
    struct Remote {
        net::SnapshotTrain record;
        std::uint64_t train = 0; // in TrainView; 0 while not on the track
        net::RemoteMotion motion;
        bool warned = false;
        std::vector<std::uint8_t> pantographs; // the masks last logged, by car
        // The camera was more than 3 km off: the server sent none of its
        // lights, looks and sounds meanwhile (audience 4 goes by the
        // player's place, which is the camera's).
        bool far = false;
        double next_relay = 0.0; // laid again from its head now and then (move_trains)
        // Its owner's motion 10 times a second (openrts_train_motion): the
        // sender's clock put on ours. `least`: ours minus theirs at the
        // earliest arrival seen (let rise 0.1 ms a second: the clocks
        // drift); `base`: what the samples are put at, eased towards it at
        // 2 ms a second, so their spacing stays the sender's (a jump of a
        // frame's 33 ms made a steady 12 m/s drawn 11.8..12.2); `late`: how
        // late they came lately. While they come, its RTS positions only
        // keep the record.
        struct FastClock {
            bool set = false;
            std::uint32_t last_ms = 0;
            double sent = 0.0;
            double least = 0.0;
            double base = 0.0;
            double late = 0.0;
            double interval = 0.1; // between the sender's packages, smoothed (0.05 by UDP)
            // Revision 3 (the one clock): its samples timed by the server's
            // clock (the motion's server_us on ours by the pongs), `sent`
            // then on our clock and `base` 0: every train on one time line
            // from its first sample (a joiner's first ones, held up behind
            // the world, set its delay for minutes before).
            bool shared = false;
            // Our time of its first sample: the others taken in that frame
            // (a joiner's backlog, oldest first) set `late` anew, the
            // newest one's lateness kept, not the backlog's age.
            double first_at = -1.0;
        } fast;
        double fast_heard = -1e9; // when the last one came
        // A TRAFFIC train's top speed and rate up as the consoles set them
        // (0x4508; 0: its own, default_traffic_settings): its engines'
        // seeming throttle for their sound (move_trains).
        float traffic_top = 0.0f, traffic_acceleration = 0.0f;
    };

    void apply(const net::ReceivedPackage& package, simulation::TrackNetwork& network, simulation::SignalSystem* signals,
               TrainView& trains, double now);
    // `timed`: from openrts_train_motion, at that time (our clock) and
    // acceleration; else an RTS position, which moves the train only while
    // no timed ones come.
    struct Timed {
        double time{};
        float acceleration{};
        bool late = false; // older than the last (by UDP): the record keeps the newer place
    };
    void position(Remote& remote, const net::TrainPos& pos, simulation::TrackNetwork& network, TrainView& trains,
                  double now, const Timed* timed = nullptr);
    void move_trains(simulation::TrackNetwork& network, TrainView& trains, double now);
    // The trains the server gave us (docs/net.md, "Own trains"): simulated
    // here, one of them driven, all sent out.
    struct Owned {
        net::SnapshotTrain record;
        std::uint64_t train = 0;              // in TrainView; 0 while off the track
        std::optional<net::TrainPos> back_at; // the server's place for it while off the track
        bool moving = false;
        bool announced = false;     // stood still once since it was placed here
        bool waiting = false;       // a part cut off: no server id yet (0x4610 brings it)
        double next_position = 0.0; // train_pos due while it moves
        double next_motion = 0.0;   // openrts_train_motion due while it moves (the server's fast positions)
        double next_look = 0.0;     // car_state at most every 250 ms
        double next_sound = 0.0;    // sound_values at most every 200 ms
        std::vector<std::array<float, 9>> sound_sent;          // by car: Var1..8, travelled
        std::vector<std::vector<std::uint8_t>> lights_sent;    // by car, by light
        std::vector<std::pair<std::uint8_t, bool>> looks_sent; // by car: pantographs, running
        // openrts_car_view (2026-11-29): by car, the lights and the sound's
        // streams last sent; a change at most every 250 ms, the whole every 5 s.
        std::vector<std::pair<std::vector<std::uint8_t>, std::vector<std::uint16_t>>> views_sent;
        std::vector<int> ends_sent; // each car's pipe ends last sent in its view (-1 none)
        double next_view = 0.0;
        double next_view_whole = 0.0;
        std::size_t derailed_sent = 0; // derailed cars the last 0x4636 named
        double next_state = 0.0;       // 0x45FB, its own state for the server, every 30 s
        std::uint8_t rear_cab_sent = 0xFF; // its driver's cab end last told (0x45EE)
        std::uint16_t cab_car_sent = 0xFFFF; // the car he drives from, last told
        std::size_t cars_sent = 0;           // its cars then (a coupling or a cut: told again)
        // Its state kept on this computer too (train_states): written once
        // it has been ours a while (a state put back is in by then), the
        // last one put back when the server has none.
        double ours_since = -1.0;      // t it came on the track here
        double next_keep = 0.0;        // the next dated copy
        bool offered = false;          // its kept states offered once (the window)
        std::vector<std::uint8_t> doors_sent; // 0x45FC, the doors as last sent
        // The cars of another client's train it took in here: not ours to
        // hand over (their state here is only his train as drawn).
        std::set<std::uint32_t> taken_uids;
    };
    // Puts an own train on the track at record.pos; `drive`: the player
    // takes it (its DLLs start in the server's state).
    bool place_owned(std::uint32_t id, Owned& own, simulation::TrackNetwork& network, TrainView& trains, bool drive);
    // Our train placed from the world on a join: the speed the server gave
    // with it (kept since our connection was lost) put on it.
    void resume_speed(const Owned& own, TrainView& trains);
    // Off the track here (`keep`: it stays ours, to be put back).
    void take_off(std::uint32_t id, Owned& own, TrainView& trains);
    void assigned(const net::TrainAssignUpdate& a, simulation::TrackNetwork& network, TrainView& trains, double now);
    // Couplings and cuts: ours to the server, the others' from it.
    void send_couplings(TrainView& trains);
    // Protocol v2 revision 2: the couplings and cuts asked here, to the
    // server by its train ids; its refusals said on the screen.
    void send_structure_asks(TrainView& trains);
    struct CutAsked {
        std::uint32_t car{};
        bool close_cocks = false, keep_open = false;
        double at{};
    };
    std::map<std::uint32_t, CutAsked> cut_asked_; // our trains' cuts asked (the cocks and couplers as asked once it cuts)
    std::vector<std::string> refusals_;           // the server's, for the screen
    // Another client's coupling, or the server's own into one of ours.
    void coupled(const net::Coupling& c, simulation::TrackNetwork& network, TrainView& trains);
    void uncoupled(const net::Uncoupling& u, TrainView& trains);
    void renamed(std::uint32_t from, std::uint32_t to);
    std::uint32_t next_local_ = 100000; // ids of parts we cut off, until the server's (rts1.exe: 100244, ...)
    [[nodiscard]] std::uint32_t driven_id(const TrainView& trains) const;
    void send_own(TrainView& trains, double now);
    double last_push_ = -1.0; // the pushes sent last (send_own)
    void send_look(std::uint32_t id, Owned& own, TrainView& trains, bool all);
    // Its cars' lights and looping sounds as a whole (openrts_car_view), to
    // a server that relays them; `whole`: every car now (asked, or due).
    void send_view(std::uint32_t id, Owned& own, TrainView& trains, double now, bool whole);
    void send_sound(std::uint32_t id, Owned& own, TrainView& trains, double now);
    [[nodiscard]] double now() const;

    std::shared_ptr<net::RtsConnection> connection_;
    net::Snapshot snapshot_;
    std::vector<net::ReceivedPackage> early_;
    bool started_ = false;
    bool down_ = false;
    bool paused_ = false;
    std::map<std::uint32_t, Remote> remotes_;
    std::optional<net::SignalHeads> heads_;
    std::vector<net::SignalHeadState> waiting_heads_; // until the signals have loaded
    std::optional<double> time_of_day_;
    std::chrono::steady_clock::time_point start_ = std::chrono::steady_clock::now();
    std::map<std::uint16_t, std::size_t> received_;    // ids since the last report, with counts
    std::map<std::uint16_t, std::size_t> not_handled_; // of them, the ones the observer leaves
    double report_at_ = 10.0;
    std::map<std::uint32_t, Owned> owned_;
    // Protocol v2: the structures (structures()); the trains asked for again
    // after a digest that differed, and when; the trains whose cars differed
    // from this game's at the last report, and those already told.
    std::map<std::uint32_t, net::v2::TrainStructure> structures_;
    // Per-car packages' stamps (protocol v2, step 3; net.md, "Stamped
    // per-car packages"): by server train, the structure version our cars
    // of it last matched (the server's cars in order, by uid), set each
    // frame before the sends (match_stamps); stamp() for a package about
    // that train. Cars not as the server's for over 3 s (unmatched_since):
    // no stamp, as before stamps, rather than every package dropped.
    std::map<std::uint32_t, std::uint64_t> matched_;
    std::map<std::uint32_t, double> unmatched_since_;
    void match_stamps(double t);
    // Where the cars go to be worked, as the server tells it (docs/cargo.md,
    // "Destinations"): the places by number, the cars by their CarId; shown
    // on this game's cars of the trains whose structure is the server's.
    std::map<std::uint32_t, net::v2::WorkPlace> work_places_;
    std::map<std::uint64_t, net::v2::CarDestination> car_destinations_;
    bool car_works_changed_ = false;
    std::map<std::uint32_t, std::vector<std::uint32_t>> crossing_items_; // by the server's number for a crossing
    simulation::CrossingSystem::Commands level_crossings_;
    // The codes in the rails under the trains' ends (rail_codes), by the server's trains; `time`: which word of it.
    struct RailsTold {
        simulation::RailCodes codes;
        std::uint32_t time = 0;
    };
    std::map<std::uint32_t, RailsTold> rail_codes_;
    std::uint32_t rail_codes_time_ = 0;
    void show_rail_codes(TrainView& trains) const;
    StoresView::Told stores_;
    bool stores_changed_ = false;
    std::vector<net::v2::Works> works_;
    double car_works_shown_at_ = -1.0;
    void show_car_works(TrainView& trains, double t);
    [[nodiscard]] net::v2::Stamp stamp(std::uint32_t train) const;
    std::map<std::uint32_t, double> structure_asked_;
    std::set<std::uint32_t> structure_differed_;
    std::set<std::uint32_t> structure_told_;
    bool bye_told_ = false; // the server's goodbye written to the console
    void v2_messages(double t);
    void compare_structures();
    // The car keys the game's other records hold now (all but `record`'s):
    // a server uid already given to one of them gets a new car (uids repeat
    // with train numbers).
    [[nodiscard]] std::set<std::uint32_t> record_keys_but(const net::SnapshotTrain& record) const;
    // Our trains' own states (0x45FB): coming in parts, and those waiting for
    // their train to be on the track here.
    std::map<std::uint32_t, std::vector<net::Bytes>> state_parts_;
    std::map<std::uint32_t, std::string> pending_states_;
    // The handover (2026-11-30): cars handed over to us coming in parts,
    // and those waiting for their train to be ours here; the car we drove
    // from when another player's train took ours in (its uid: we help him
    // from its cab); the help asked before his train was here.
    std::map<std::uint32_t, std::vector<net::Bytes>> handover_parts_;
    std::map<std::uint32_t, std::string> handover_pending_;
    std::uint32_t handover_seat_ = 0;
    // Another client's trains our train took in here (by server id), as
    // they were: both clients see the meeting and tell the server; the one
    // it took second hears the other's coupling of a train he no longer
    // has (testers 2026-12-01: his cab lost, the train gone from view).
    std::map<std::uint32_t, net::SnapshotTrain> taken_remotes_;
    bool help_retry_ = false;
    void out_of_cab_for_now(TrainView& trains);
    // The car (its uid) we sat in at the controls of another's train when
    // it was cut: the part with it ours again, we get into that cab (not
    // the one its DLL picks); 0 none.
    std::uint32_t cut_seat_ = 0;
    std::size_t take_cut_seat(const std::vector<net::TrainCar>& cars);
    void hand_over(const net::HandoverAsk& ask, TrainView& trains);
    void handover_part(const net::HandoverPart& part, TrainView& trains);
    void put_handovers(TrainView& trains);
    // The car (index) of `seat` (a car's uid) in that train, else the handover's.
    [[nodiscard]] std::size_t seat_of(std::uint32_t server_train, std::uint32_t seat) const;
    [[nodiscard]] std::size_t handover_seat(std::uint32_t server_train) const;
    // The cab doors on the train we are on (ours, or the one we help on),
    // by car, as last sent or taken (0x45FD).
    std::uint32_t cab_doors_train_ = 0;
    std::map<std::size_t, std::vector<std::uint8_t>> cab_doors_seen_;
    std::map<std::size_t, std::vector<std::uint8_t>> cab_windows_seen_; // its InteriorWindows alike
    std::map<std::size_t, const void*> cab_doors_view_; // the cab's view last seen per car
    void send_states(TrainView& trains, double t);
    void put_back_state(std::uint32_t id, TrainView& trains);
    // A car's cargo from the network (0x461C, openRTS's body): on its train
    // here, else kept with the train's record till it is placed.
    void apply_cargo(net::ByteView body, TrainView& trains);
    // The cargo the server kept for a train (its snapshot record), on it.
    void apply_record_cargo(const std::vector<net::Bytes>& bodies, TrainView& trains);
    // The folder of an own train's states kept here: by its name and cars.
    [[nodiscard]] std::filesystem::path kept_states_folder(const Owned& own, const TrainView& trains) const;
    void keep_state(const Owned& own, const TrainView& trains, const std::string& text, double t, bool dated);
    bool save_now_ = false; // F2: the driven train's state to the server and kept here, at once
    std::optional<std::filesystem::path> restore_asked_;

public:
    // The states of the train driven here kept on this computer, newest
    // first: (file, label). Put back by hand (it goes to the server too).
    struct KeptState {
        std::filesystem::path file;
        std::string label;
    };
    [[nodiscard]] std::vector<KeptState> kept_states(const TrainView& trains) const;
    void ask_restore(const std::filesystem::path& file) { restore_asked_ = file; }

private:
    // kept_states read again at most every 2 s, or after a state was kept:
    // the window and the players panel ask every frame, and each file is
    // about 90 KB (review of 2026-11-29).
    [[nodiscard]] std::vector<KeptState> read_kept_states(const std::filesystem::path& folder) const;
    mutable std::vector<KeptState> kept_cache_;
    mutable std::filesystem::path kept_cache_folder_;
    mutable std::chrono::steady_clock::time_point kept_cache_time_{};
    mutable bool kept_cache_valid_ = false;

public:
    // The server's address: the kept states are by server.
    void set_server_key(const std::string& address) { server_key_ = address; }
    // Kept states to choose from when the train became ours (the window):
    // shown while true, closed by its answer.
    [[nodiscard]] bool states_offered() const noexcept { return states_offer_; }
    void answer_states_offer(const std::optional<std::filesystem::path>& file) {
        states_offer_ = false;
        if (file) restore_asked_ = *file;
    }

private:
    std::string server_key_;
    bool states_offer_ = false;
    std::size_t triggers_sent_ = 0, values_sent_ = 0; // for the log
    std::size_t sound_messages_sent_ = 0;              // revision 4's TrainSound, for the log
    std::uint64_t report_written_ = 0;                 // the connection's packages written at the last report
    double report_written_at_ = 0.0;
    double position_at_ = 0.0;                           // the next player_pos due
    double range_at_ = 0.0;                              // the next check of the remote trains' distance
    std::optional<formats::RoutePosition> sent_camera_; // the last one sent
    bool console_ = false;
    bool host_ = false;
    bool assistant_ = false;
    // Players and helpers.
    bool hello_sent_ = false;
    bool openrts_server_ = false;
    bool owners_server_ = false;
    bool free_routes_server_ = false;
    bool chat_server_ = false;
    bool voice_server_ = false;
    bool voice_recorded_ = false;
    std::vector<net::ChatMessage> chat_in_;
    std::vector<net::ConsoleApproach> approaches_;
    net::RadioZone radio_zone_, station_zone_;
    // The channels the server was last told we hear (what it takes till told).
    std::uint32_t radio_heard_told_ = net::radio_channel_bit(net::RadioChannel::train);
    std::vector<net::DispatcherZone> radio_zones_;
    std::optional<bool> radio_rectangles_;
    std::vector<net::VoiceFrame> voice_in_;
    std::vector<std::pair<double, net::v2::RadioCall>> radio_calls_; // as they came (now()), with the call
    std::vector<std::pair<std::uint32_t, net::Bytes>> mods_in_; // take_mods_messages
    std::vector<net::v2::TapeAnswer> tape_answers_;
    std::vector<net::v2::SignalAnswer> signal_answers_;
    bool signal_reports_ = false; // the server's word: it takes them
    std::size_t mods_in_bytes_ = 0;
    bool mods_in_full_told_ = false;
    std::vector<std::pair<std::uint32_t, std::string>> signalling_in_; // take_signalling
    std::size_t signalling_in_bytes_ = 0;
    std::map<std::string, std::uint8_t> grants_;
    bool grants_loaded_ = false;
    void send_rights();
    void send_rights_load();
    bool server_storm_ = false;
    // The server's hello says its players send their trains' motion 10
    // times a second (net::openrts_feature_fast_positions).
    bool fast_positions_ = false;
    // The server's hello says it relays openrts_car_view (2026-11-29).
    bool car_views_ = false;
    std::set<std::uint32_t> views_heard_; // remote trains whose views came (logged once)
    bool udp_live_ = false; // the positions by UDP get through (RtsConnection::datagrams_live)
    std::optional<DiscordJoin> discord_join_;
    std::map<std::uint32_t, Player> players_;
    // Each player's places of the last seconds (heard time, place): one in
    // a train drawn behind by its delay is shown as far behind (players()).
    std::map<std::uint32_t, std::deque<std::pair<double, formats::RoutePosition>>> player_trails_;
    // Each player's place in the car he rides in (PlayerPlace, revision 4)
    // and when it came; none: on foot or an older openRTS. Ours as last
    // sent (riding_sent_: a place in a train went out, its end is told).
    struct Ride {
        std::uint32_t train{}, car{};
        glm::vec3 at{0.0f};
        float heading{};
        double heard{};
    };
    std::map<std::uint32_t, Ride> rides_;
    bool riding_sent_ = false;
    // The players' figures by what was told of them, and ours as last sent.
    std::map<std::uint32_t, net::FigureTrail> figures_;
    std::optional<net::v2::PlayerBody> body_sent_;
    double body_at_ = 0.0;
    void send_body(const TrainView& trains, double now);
    // The car of TrainView key `key` in a train of the game: (the server's
    // train, its index there).
    [[nodiscard]] std::optional<std::pair<std::uint32_t, std::uint32_t>> server_car_of(std::uint32_t key) const;
    [[nodiscard]] std::uint32_t car_key_of(std::uint32_t train, std::uint32_t car) const;
    std::optional<Help> help_;
    // Double traction: the seat the server gave us in a coupled train (guest
    // side), or the guest group we host (the train is in owned_).
    struct DriverSeat {
        std::uint32_t train{};
        std::vector<std::uint32_t> cars;
        double next_control = 0.0;
        std::uint32_t seq{};
    };
    std::optional<DriverSeat> driver_seat_;
    void driver_seat_note(const net::DriverSeat& seat, TrainView& trains);
    void send_driver_control(TrainView& trains, double now);
    std::vector<Helper> asking_, helpers_;
    void helper_note(const net::HelperNote& note, TrainView& trains);
    void helper_streams(TrainView& trains, double now);
    double cab_due_ = 0.0;       // the engineer's next cab stream
    double helper_cars_due_ = 0.0; // the engineer's train's cars next sent to his helpers (0x45E5)
    bool helper_cars_heard_ = false; // the engineer's cars came once (said in the log)
    double watch_due_ = 0.0;     // the helper's next "I am in car N"
    struct SentCab {
        net::Bytes packed;
        double at{};
    };
    std::map<std::uint32_t, SentCab> cab_sent_;        // by car: the last stream
    std::map<std::uint32_t, double> cab_watched_;      // by car: until when a helper is in it
    bool helping_view_ = false;                        // TrainView::help done for help_
    // Tests (environment): OPENRTS_MP_HELP=<nick> asks to help him,
    // OPENRTS_MP_TAKE_HELPERS takes every helper, OPENRTS_MP_HELP_SWITCH=
    // <id>:<state> works that switch of the engineer's cab once it is here.
    bool test_asked_ = false, test_switched_ = false;
    std::map<std::uint32_t, std::pair<std::size_t, std::uint32_t>> cab_seen_; // by car: packages, the test switch's state
    std::map<std::uint32_t, std::pair<float, bool>> routes_; // by server train: 0x4619
    std::map<std::uint32_t, TrainNames> names_;             // by server train: 0x461A
    std::vector<std::string> placement_names_;
    std::optional<net::OpenrtsWeather> server_weather_;
    std::optional<net::OpenrtsClock> server_clock_;
    std::optional<net::OpenrtsWeatherEffects> server_weather_effects_;
    net::v2::ClockReading shared_clock_;
    bool world_told_ = false, clock_told_ = false; // logged once
    std::uint32_t weather_serial_ = 0;
    std::optional<std::string> placement_text_;
    std::vector<net::PlacementTrain> lifted_;
    bool lifted_asked_ = false;
    std::optional<net::ConsoleState> console_state_;
    std::map<std::uint32_t, net::ConsoleHead> console_heads_;
    std::map<std::uint32_t, net::ConsoleTraffic> console_traffic_;
    std::vector<net::ConsoleWaitingRoute> console_waiting_;
    std::vector<net::ConsoleWaitingRoute> console_releasing_;
    std::vector<net::ConsoleFreeRoute> console_free_routes_;
    std::map<std::uint32_t, net::ConsoleSegmentWait> segment_waits_;
    struct PowerReport {
        std::uint64_t key{};
        float power{};
        double at{};
    };
    std::vector<PowerReport> power_reports_; // the relayed 0x4649 of the last seconds
    std::optional<net::ConsoleNext> next_routes_;
    std::optional<net::ConsoleNext> next_standing_; // what of the next answer stands set already (openrts_console_standing)
    std::optional<net::ConsoleRouteAnswer> route_answer_;
    std::optional<net::RouteHash> server_route_hash_;
    bool hello_answered_ = false;
    std::vector<std::string> console_log_;
};

// The way back after the connection to the server broke (2026-12-20; the
// event of 2026-12-19 lost players to a few seconds of a bad link): the
// same login again on a thread of its own, every couple of seconds for a
// minute, then the world as on a join (the server gives the same nick its
// trains and its place back). The scene keeps its world meanwhile and puts
// the new connection in with NetSession::restart.
class NetRejoin {
public:
    struct Ask {
        std::string address, nick, password, program;
        bool console = false;
        double seconds = 60.0; // tried so long
    };
    struct Joined {
        std::shared_ptr<net::RtsConnection> connection;
        net::Snapshot snapshot;
        std::vector<net::ReceivedPackage> early;
    };
    explicit NetRejoin(Ask ask);
    // Stops trying (a try under way ends on its own: the thread is let go).
    ~NetRejoin();
    NetRejoin(const NetRejoin&) = delete;
    NetRejoin& operator=(const NetRejoin&) = delete;
    // The try under way, from 1.
    [[nodiscard]] int attempt() const noexcept;
    // Given up (the minute is over, or a refusal no new try changes), and why.
    [[nodiscard]] bool failed() const noexcept;
    [[nodiscard]] std::string failure() const;
    // Once: the new connection and its world.
    [[nodiscard]] std::optional<Joined> take();

private:
    struct State;
    std::shared_ptr<State> state_;
};

} // namespace openrts::viewer

// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/core/json5.hpp>
#include <openrts/server/forms.hpp>
#include <openrts/server/game_server.hpp>
#include <openrts/server/packet_dump.hpp>
#include <openrts/server/server_route.hpp>
#include <openrts/server/tape_desk.hpp>
#include <openrts/server/transport.hpp>

namespace openrts::mods {
class ModHost;
}

// A running openRTS server (docs/server.md): its route loaded, its port
// open, its game. The console program and the server's window both run one.
namespace openrts::server {

class SignallingHost;
class SignallingRouteHost;
class SpawnPoints;
class ExitPoints;

struct SessionSettings {
    std::filesystem::path root;  // the RTS installation
    std::string route;           // a folder under ROUTES
    std::filesystem::path data;  // where the server keeps its files (empty: openRTS's user data folder)
    std::uint16_t port = 800;
    std::uint8_t season = 1;     // 0 spring .. 3 winter
    std::uint8_t weather = 0;    // 0 clear, 1 snow, 2 rain, 3 storm
    bool weather_dynamic = false; // openRTS's dynamic weather from the start
    // How hard the rain and snow fall and the wind from the start
    // (ServerOptions::weather_effects; the window keeps the last ones).
    net::OpenrtsWeatherEffects weather_effects;
    double time_of_day = 12.0 * 3600.0;
    bool admit = true;
    bool old_versions = false;   // openRTS older than this server let in (ServerOptions::oldest_program; --old-versions)
    bool local = false;          // listens on 127.0.0.1 alone (tests: no firewall prompt)
    // Dispatcher consoles (0x4500) are taken. A user-hosted room turns them
    // off: its host is a player with dispatcher powers, and every relayed
    // guest comes from 127.0.0.1.
    bool consoles = true;
    // The host of a user-hosted room: the player with host_nick, logging in
    // with host_token as its password, has the dispatcher's powers and plays
    // as a player.
    std::string host_nick;
    std::string host_token;
    // The proxies in front of the server whose PROXY headers give the
    // players' own addresses (--proxy-protocol, proxy_protocol.hpp): their
    // addresses by commas; empty (the default): none read from anyone.
    std::string proxy_protocol;
    // The dispatcher's console from another computer logs in with it (empty:
    // only from this one; ServerOptions::dispatcher_password).
    std::string dispatcher_password;
    // The players' Discord "Join" (ServerOptions::discord_join) and the
    // address it hands over (empty: the one each player connected to).
    bool discord_join = false;
    std::string public_address;
    std::uint32_t max_players = 0; // places (ServerOptions::max_players), 0 no limit
    bool fast_positions = true;    // ServerOptions::fast_positions
    bool udp_positions = false;    // ServerOptions::udp_positions (experimental)
    bool server_runs_trains = false; // ServerOptions::server_runs_trains (experimental)
    bool physical_air = false;     // ServerOptions::physical_air (experimental)
    bool derailment = true;        // ServerOptions::derailment (--no-derail: off)
    bool release_delay = true;     // ServerOptions::release_delay (--no-release-delay: off)
    unsigned tick_threads = 1;     // ServerOptions::tick_threads (--tick-threads; 0: the cores less one)
    bool voice = true;             // ServerOptions::voice
    // Each talk kept (VoiceRecorder) in <data>/voice_records/<the start's
    // date and time> (ServerOptions::voice_records).
    bool record_voice = false;
    // The drivers' speed recorder tapes taken for decoding (tape_desk.hpp;
    // --no-tapes, the console's `tapes on|off`): into <data>/tapes.
    bool tapes = true;
    // Every train on the track saved as the placement "autosave" so often
    // and when the server stops (0: never); at the start the last run's is
    // kept as "autosave-previous" (docs/server.md, "Placements").
    double autosave_minutes = 2.0;
    // The packet dump (packet_dump.hpp) written from the start: into
    // packet_dump_file, or <data>/packet_dumps/<the start>.mpdump.
    bool packet_dump = false;
    std::filesystem::path packet_dump_file;
    // Past 4 GiB a dump goes on in a new file and keeps this many of its
    // own, the oldest deleted (0: it stops at 4 GiB; --packet-dump-keep).
    unsigned packet_dump_keep = 4;
    // ServerOptions::silence_limit, s (--silence-limit).
    double silence_limit = 45.0;
    // The network protocol (ServerOptions::protocol): 2, openRTS's protocol
    // v2 (openRTS v0.72.0 and newer); 1, RTS's (older openRTS, RTS's programs).
    int protocol = 2;
    // The script mods the server runs (--mod <id>, docs/mods-api.md §1.4):
    // each from MODS_OPENRTS/<id> (a folder or <id>.zip) or a pack with that
    // id; their server/ and shared/ scripts run in the mods' slot of each tick.
    std::vector<std::string> mods;
    // Their files watched from the start: a changed mod reloaded by itself
    // (on by default, the user 2026-12-18; --no-mod-watch, the start form).
    bool mods_watch = true;
    // The folder whose MODS_OPENRTS and PACKS the mods come from (empty: root; --mods-folder).
    std::filesystem::path mods_folder;
    // The mods' native modules (DLL; docs/mods-api.md "Native modules"): off
    // unless the admin turns them on (--native-modules, the start form, the
    // console's `mod native on`); a module is loaded only when its file's
    // SHA-256 is confirmed: here (--native-module <sha256>, each) or in
    // <data>/server/native_modules.txt (the console's `mod native allow`,
    // the window's button).
    bool native_modules = false;
    std::vector<std::string> native_files;
    // The dispatchers' consoles' line (signalling_host.hpp; --signalling-line):
    // a line's file of the interlocking's library, kept for the АРМ's that
    // log in as dispatchers; empty: none. `signalling_trainer`: every console
    // may use the trainer's menu (faults, trains, the time).
    std::filesystem::path signalling_line;
    bool signalling_trainer = true;
    // The interlocking on the server's own route (signalling_route_host.hpp;
    // --signalling-route): off by default, and without it nothing of the
    // server changes.
    bool signalling_route = false;
    // With it: the route's own signals compared with the interlocking's, the differences in a journal
    // (signalling_compare.hpp; --signalling-compare). It changes nothing of either.
    bool signalling_compare = false;
    // With it, and with a map that has zones in its signalling file (signalling/signalling_file.hpp): who lights their
    // signals, openRTS or the map (--signalling-lights openrts|map). A map without the file is lit by its scripts.
    bool signalling_lights = true;
};

class ServerSession {
public:
    // The route loaded, the port open, the game made. Nothing and `error`
    // when not; `lines` gets what the loading tells (notes, the route).
    [[nodiscard]] static std::unique_ptr<ServerSession> start(SessionSettings settings, std::string& error, std::vector<std::string>& lines);
    ~ServerSession();
    ServerSession(const ServerSession&) = delete;
    ServerSession& operator=(const ServerSession&) = delete;

    // The network's events, then the game's step; `now`: seconds since the start.
    void step(double now);
    // A console line (help, trains, signal ...); "quit" sets `quit`.
    [[nodiscard]] std::string command(std::string_view line, bool& quit);

    [[nodiscard]] GameServer& game() noexcept { return *game_; }
    [[nodiscard]] ServerRoute& route() noexcept { return *route_; }
    [[nodiscard]] const SessionSettings& settings() const noexcept { return settings_; }
    [[nodiscard]] std::uint16_t port() const;
    // Each open connection's traffic since it opened (the window's players).
    [[nodiscard]] std::vector<ConnectionTraffic> traffic() const;
    // What went out and came in by kind of package and message since the
    // start or the last reset_kinds() (KindTraffic), as the console's
    // `packets counts` prints it: a line a kind, the largest first, with
    // what it is a second and of the whole.
    [[nodiscard]] std::string kinds_report() const;
    void reset_kinds();
    // The script mods' host (null: no --mod given).
    [[nodiscard]] mods::ModHost* mods() noexcept;
    // A mod reloaded between ticks (docs/mods-api.md §9.3; the console's
    // `mod reload`, the window's button): its answer, also in the journal.
    std::string reload_mod(std::string_view id, bool keep_state = true);
    // A mod's setting set by the admin and kept in <data>/server/mod_settings
    // (MOD.SettingsChanged at the next tick); false and why when it does not
    // fit. `who` set it (the journal names him, the setting's old and new value).
    bool set_mod_setting(std::string_view id, std::string_view name, const core::json5::Value& value, std::string& error, std::string_view who);
    // The watch: a mod whose script files change is reloaded (on by default,
    // SessionSettings::mods_watch; the console's `mod watch on|off`, the window's tab).
    [[nodiscard]] bool watching_mods() const noexcept;
    void watch_mods(bool on);
    // The mods' native modules: whether they are on; a file confirmed by
    // its SHA-256 (64 hex digits; kept in <data>/server/native_modules.txt)
    // with the answer for the console. The mods whose modules may load now
    // are reloaded.
    [[nodiscard]] bool native_modules() const noexcept;
    void set_native_modules(bool on);
    std::string confirm_native_module(std::string_view hash);
    // The forms the server opens at its players (forms.hpp): the mods'
    // (ui.ShowTo) and the server's own (open_own).
    [[nodiscard]] FormService& forms() noexcept { return *forms_; }
    // The dispatchers' consoles' line; null without one.
    [[nodiscard]] SignallingHost* signalling() noexcept { return signalling_.get(); }
    // The interlocking on the route; null without it (--signalling-route).
    [[nodiscard]] SignallingRouteHost* signalling_route() noexcept { return signalling_route_.get(); }
    // The points where freight trains appear (spawn_points.hpp).
    [[nodiscard]] SpawnPoints& spawn_points() noexcept { return *spawn_points_; }
    // The points where they leave the map (exit_points.hpp).
    [[nodiscard]] ExitPoints& exit_points() noexcept { return *exit_points_; }
    // The tapes the drivers handed in.
    [[nodiscard]] TapeDesk& tapes() noexcept { return *tapes_; }

private:
    ServerSession() = default;
    SessionSettings settings_;
    std::unique_ptr<ServerRoute> route_;
    std::unique_ptr<TcpServer> tcp_;
    // Before game_: the game sends through dumping_ (packet_dump.hpp).
    std::unique_ptr<PacketDump> dump_;
    std::unique_ptr<DumpingTransport> dumping_;
    std::unique_ptr<GameServer> game_;
    // After game_: it takes its hook off the game as it goes. Shared, for a
    // build without the diagrams' library has only the class's name.
    std::shared_ptr<SignallingHost> signalling_;
    std::shared_ptr<SignallingRouteHost> signalling_route_;
    // After game_ and route_: its trains' making reads them.
    std::unique_ptr<SpawnPoints> spawn_points_;
    std::unique_ptr<ExitPoints> exit_points_;
    // After game_: it answers its players.
    std::unique_ptr<TapeDesk> tapes_;
    double autosaved_at_ = 0.0; // `now` of the last autosave
    // The journal's status line a minute (server_log.hpp): its last `now`,
    // the network's counters then, the steps since.
    double status_at_ = 0.0;
    TcpStats status_net_{};
    double status_steps_ms_ = 0.0;
    double status_longest_ms_ = 0.0;
    std::size_t status_steps_ = 0;
    double kinds_began_ = 0.0; // `now` when the kinds' counts began (reset_kinds)
    std::uint64_t kinds_base_out_ = 0, kinds_base_in_ = 0; // the sockets' bytes then (TcpStats)
    // The journal's status line (players, steps, traffic, memory).
    void log_status(double now);
    // The industry's statistics: their changes when last written, and when.
    std::uint64_t industry_saved_ = 0;
    double industry_saved_at_ = 0.0;
    // The open stores' stocks as last written, and when.
    std::string stores_saved_;
    double stores_saved_at_ = 0.0;
    std::string works_saved_; // the works' the same way, at the same time
    // The script mods (session.cpp): their host, the clock as they last saw it.
    struct Mods;
    std::unique_ptr<Mods> mods_;
    void start_mods(std::vector<std::string>& lines);
    void step_mods(double now);
    void after_tick_mods();
    [[nodiscard]] std::string mods_command(const std::vector<std::string>& words);
    // Protocol v2 revision 3 (docs/net-protocol-v2.md "Mods and forms"):
    // the forms, the players connected at the last tick (a player gone: his
    // forms closed), the session's `now` then.
    std::unique_ptr<FormService> forms_;
    std::set<std::uint32_t> players_;
    double now_ = 0.0;
    // A mods' message from a player (GameServer::set_mods_handler).
    void mods_message(std::uint32_t user, std::uint32_t type, net::ByteView body);
    // After the tick: the players gone and come (the mods' list to those),
    // the mods' parts asked sent within each player's budget.
    void step_players(double real_dt);
    // A mod's part for the players (mods/bundle.hpp) made anew after its
    // reload: when it changed, the list again to those told it.
    void remake_bundle(std::string_view id);
    void send_mod_list(std::uint32_t user);
};

} // namespace openrts::server

#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/server/game_server.hpp>
#include <openrts/server/packet_dump.hpp>
#include <openrts/server/server_route.hpp>
#include <openrts/server/transport.hpp>

// A running openRTS server (docs/server.md): its route loaded, its port
// open, its game. The console program and the server's window both run one.
namespace openrts::server {

struct SessionSettings {
    std::filesystem::path root;  // the RTS installation
    std::string route;           // a folder under ROUTES
    std::filesystem::path data;  // where the server keeps its files (empty: openRTS's user data folder)
    std::uint16_t port = 800;
    std::uint8_t season = 1;     // 0 spring .. 3 winter
    std::uint8_t weather = 0;    // 0 clear, 1 snow, 2 rain, 3 storm
    bool weather_dynamic = false; // openRTS's dynamic weather from the start
    double time_of_day = 12.0 * 3600.0;
    bool admit = true;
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
    bool voice = true;             // ServerOptions::voice
    // Each talk kept (VoiceRecorder) in <data>/voice_records/<the start's
    // date and time> (ServerOptions::voice_records).
    bool record_voice = false;
    // Every train on the track saved as the placement "autosave" so often
    // and when the server stops (0: never); at the start the last run's is
    // kept as "autosave-previous" (docs/server.md, "Placements").
    double autosave_minutes = 2.0;
    // The packet dump (packet_dump.hpp) written from the start: into
    // packet_dump_file, or <data>/packet_dumps/<the start>.mpdump.
    bool packet_dump = false;
    std::filesystem::path packet_dump_file;
    // The network protocol (ServerOptions::protocol): 2, openRTS's protocol
    // v2 (openRTS v0.72.0 and newer); 1, RTS's (older openRTS, RTS's programs).
    int protocol = 2;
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

private:
    ServerSession() = default;
    SessionSettings settings_;
    std::unique_ptr<ServerRoute> route_;
    std::unique_ptr<TcpServer> tcp_;
    // Before game_: the game sends through dumping_ (packet_dump.hpp).
    std::unique_ptr<PacketDump> dump_;
    std::unique_ptr<DumpingTransport> dumping_;
    std::unique_ptr<GameServer> game_;
    double autosaved_at_ = 0.0; // `now` of the last autosave
    // The journal's status line a minute (server_log.hpp): its last `now`,
    // the network's counters then, the steps since.
    double status_at_ = 0.0;
    TcpStats status_net_{};
    double status_steps_ms_ = 0.0;
    double status_longest_ms_ = 0.0;
    std::size_t status_steps_ = 0;
    // The journal's status line (players, steps, traffic, memory).
    void log_status(double now);
    // The industry's statistics: their changes when last written, and when.
    std::uint64_t industry_saved_ = 0;
    double industry_saved_at_ = 0.0;
};

} // namespace openrts::server

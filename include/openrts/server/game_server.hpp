// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/core/json5.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/formats/route_database.hpp>
#include <openrts/mods/world_data.hpp>
#include <openrts/net/play.hpp>
#include <openrts/net/snapshot.hpp>
#include <openrts/net/v2/ids.hpp>
#include <openrts/net/v2/messages.hpp>
#include <openrts/net/voice.hpp>
#include <openrts/net/wire.hpp>
#include <openrts/server/car_destinations.hpp>
#include <openrts/server/industry_stats.hpp>
#include <openrts/industry/stores.hpp>
#include <openrts/industry/works.hpp>
#include <openrts/server/server_route.hpp>
#include <openrts/server/transport.hpp>
#include <openrts/simulation/car_registry.hpp>
#include <openrts/simulation/rail_code.hpp>
#include <openrts/simulation/traffic.hpp>

namespace openrts::formats {
struct WagonDefinition;
} // namespace openrts::formats

namespace openrts::simulation {
class Electrification;
class SignalSystem;
class TrackNetwork;
class Train;
} // namespace openrts::simulation

// The openRTS server's game (docs/server.md), Legacy on: it speaks the RTS
// protocol (docs/reverse/multiplayer.md, multiplayer-protocol.md) so that
// rts1.exe and openRTS clients play together, as on rts_server.exe:
// - the login and its reply, the startup snapshot;
// - each client simulates its own trains and sends their places; the server
//   relays them, and the lights, looks and sounds to players within 3 km;
// - the server decides junctions, signals and the time of day: the signals
//   run their scripts on the server's network with every train on it;
// - couplings and cuts are carried out on the server's copy as RTS does
//   them, and passed on;
// - the dispatcher (the server's console) places trains, assigns them,
//   throws junctions, sets signals, sends messages and pauses.
// It knows no sockets: a Transport carries its bytes; the caller feeds it
// what came in and ticks it.
namespace openrts::server {

class PacketDump;

struct ServerOptions {
    std::string route_id;          // as the login reply names the route (rts_server.exe: lower case)
    std::u16string description;    // "Маршрут: …\r\nСезон: …"
    std::uint8_t season = 1;       // 0 spring .. 3 winter
    std::uint8_t weather = 0;      // 0 clear, 1 snow, 2 rain
    // openRTS's dynamic weather from the start (the weather above its
    // first; openrts_weather), its seed (0: one drawn).
    bool weather_dynamic = false;
    std::uint64_t weather_seed = 0;
    // A thunderstorm (openRTS's own; the weather is rain): told to openRTS
    // players in the answer to their openrts_hello.
    bool storm = false;
    // How hard the rain and snow fall and the wind from the start
    // (openrts_weather_effects; the server window's saved choice).
    net::OpenrtsWeatherEffects weather_effects;
    RouteCounts counts;
    double time_of_day = 12.0 * 3600.0; // s
    // rts_server.exe sends the time every 300 s (live capture 2026-11-05).
    double time_period = 300.0;
    bool admit = true;             // new players taken (else 0x4702)
    // The oldest openRTS let in ("0.80.0"), the game's and the dispatchers'
    // АРМ's (testers 2026-12-27: players and dispatchers of an older one do
    // not see what the server does): an older one is refused at its hello
    // and told which version it takes (v2::Refuse::needs). Empty: any that
    // speaks a common revision. The server program gives its own version
    // (--old-versions: empty). By RTS's protocol no version is said: not checked.
    std::string oldest_program;
    // Dispatcher consoles (0x4500: openRTS's in the game; rts_server_DSP.exe
    // expects replies not read yet). Off: refused with 0x4702. Hidden from
    // 2026-11-09 until the server was done; on since 2026-11-21.
    bool consoles = false;
    // A console from this computer comes in with any nick. From another one
    // it needs this password (0x4707 when wrong); without one it is refused
    // (0x4702). Until 2026-11-21 a nick of `dispatchers` alone let it in.
    std::string dispatcher_password;
    // When not empty, a console from another computer also needs one of
    // these nicks.
    std::vector<std::string> dispatchers;
    // The game may be joined from the players' Discord profiles (their
    // "Join" button; told to openRTS players in the hello's answer), at this
    // address (empty: the one each player connected to).
    bool discord_join = false;
    std::string public_address;
    // Places: a new player beyond so many playing is refused (0x4702), as
    // when new players are not taken; one coming back under his nick is not.
    // 0: no limit.
    std::uint32_t max_players = 0;
    // A user-hosted room's host (relay/README.md): the player with this
    // nick, logging in with host_token as its password, has the dispatcher's
    // powers (Track control and the console window) and plays as a player.
    // Empty: an ordinary server without a host player.
    std::string host_nick;
    std::string host_token;
    // Fast positions (openRTS's, 2026-11-26): the hello's answer tells
    // openRTS players to send their trains' motion 10 times a second
    // (openrts_train_motion), relayed to the others, who draw them a fifth
    // of a second behind instead of 1.75 s. Off: positions as RTS's alone.
    bool fast_positions = true;
    // Lean sending (2026-12-25, net.md, "What the server sends"): what the
    // server said again though nothing changed goes out less: the switches'
    // round and the walkers' places packed for protocol v2's revision 5
    // (v2::Junctions, v2::PlayerAt), the place of a train it steps that
    // stands where it was told to openRTS's players every 15 s, not every
    // 1.5 s, and the whole looks of the trains it runs every 30 s, not every
    // 5 s; what changed goes at once, and as before for 8 s after. Off: all
    // of it as before (the console's "lean on|off").
    bool lean_sending = true;
    // Experimental (2026-11-28): the fast positions by UDP between this
    // server and its openRTS players (net/datagram.hpp), TCP while UDP does
    // not get through. Off: by TCP as all else.
    bool udp_positions = false;
    // 2026-11-30 (docs/car-architecture.md step 5 part 6): the server runs
    // the trains it gives to openRTS players (their physics and DLLs here,
    // the players at their controls as its helpers). Off: each player's
    // client runs his. The server program's default since 2026-12-14
    // (protocol v2 step 3, every motion on the server): on, its window and
    // --client-runs-trains turn it off; off here for those who embed it
    // (the tests choose).
    bool server_runs_trains = false;
    // Experimental (2026-12-14, docs/pneumatics.md): the trains this server
    // runs take the physical air (simulation::TrainSettings::physical_air):
    // the pipe, the 395 and the freight cars' ВР 483 of the component
    // pneumatics library. Off: the realistic air's own.
    bool physical_air = false;
    // Cars come off the rails (simulation::TrainSettings::derailment) in
    // every train this server steps: the ones it runs, its TRAFFIC, nobody's
    // cars (2026-12-20). Off (--no-derail): none of them derails, for routes
    // whose limits do not match their curves. A train a player's openRTS
    // runs (server_runs_trains off) derails as his game has it: on.
    bool derailment = true;
    // A route given up with its train at its signal keeps its junctions 3 min (a shunting one 1 min), as
    // the ЭЦ does (GameServer's own routes and the interlocking's). Off (--no-release-delay, testers
    // 2026-12-26): 4 s, as with no train near; of a train's own route the junctions it cannot stop short
    // of, and those up to the next signal, stay held while it is going.
    bool release_delay = true;
    // The threaded tick (docs/net-protocol-v2.md, step 4): how many threads
    // step the trains this server runs (their DLL hosts' exchanges and
    // their physics, a train a job; the tick's own thread is one of them).
    // 1: all on the tick's thread, one train after another, as before step
    // 4 (the default while the numbers are looked at); 0: the computer's
    // cores less one. The same world whatever the number.
    unsigned tick_threads = 1;
    // Voice between openRTS players and dispatchers (2026-12-06, docs/net.md,
    // "Chat and voice"): the server relays each talk to those within its
    // reach (net::voice_level). Off: no voice; the text chat stays.
    bool voice = true;
    // The network protocol (docs/net.md, "Protocol v2"): 1, RTS's (RTS's
    // programs and openRTS before v0.72.0); 2, openRTS's protocol v2 (its
    // hello, messages of its own, RTS's packages in legacy envelopes). One
    // game never mixes them: in protocol 2 an RTS login is refused (0x4705).
    // The TCP side is set to the same (TcpServer::set_protocol).
    int protocol = 1;
    // Where the talks are recorded (VoiceRecorder: an Ogg Opus file each
    // and talks.csv); empty: not recorded. The players are told
    // (openrts_feature_voice_recorded, a server line in the chat).
    std::filesystem::path voice_records;
    // A player from whom nothing came this long is let go, s (15 before
    // 2026-12-20: a few seconds of loss with TCP's backoff dropped players
    // at the event of 2026-12-19). A v2 client hears it in its welcome and
    // waits at least as long itself. TCP silent tcp_stall_limit while his
    // UDP still comes: TCP is stuck in its retries, let go at once (his
    // openRTS logs in again by itself).
    double silence_limit = 45.0;
    double tcp_stall_limit = 15.0;
    // Tests: the newest protocol v2 revision this server speaks (an older
    // server's behaviour); 0 the newest.
    std::uint32_t newest_revision = 0;
};

// A train the dispatcher puts on the track.
struct NewTrain {
    std::vector<simulation::CarSetup> cars;
    std::vector<net::TrainCar> records;
    std::uint32_t node{};  // the front of car 0
    double offset{};
    bool forward = true;
    std::uint16_t kind = 0;    // 0 STATIC, 1 PLAYER, 3 LOOSE
    std::uint16_t subtype = 0; // 0 "Прочий", 1 "Пассажирский", 2 "Грузовой"
    std::uint8_t state = 0;    // 0 "Холодный", 1 "Включен", 2 "Движется"
    float top_speed{};         // m/s
    std::uint32_t number{};    // the train number (the cars' uids carry it)
    std::u16string name;       // the console's name, may be empty
    // What was set for each car alone (simulation/car_data.hpp), as a saved
    // placement kept it: a JSON5 object's text a car, empty none; shorter
    // than `cars`: none for the rest.
    std::vector<std::string> data;
    // Each car's loads from the start (its consist's own, ConsistTrain::cargo;
    // the bytes of set_train_cargo); shorter than `cars`: none for the rest.
    std::vector<net::Bytes> cargo;
    // Where a placement kept each car going (industry::destination_line);
    // shorter than `cars`, empty: the server chooses.
    std::vector<std::string> destinations;
};

// A train about to be made, as the script mods see it before it is built
// (docs/mods-api.md §6.5, trains.Spawning): its cars with their data (their
// files' and what their placement kept), changed here, Spawn fields too
// (a car's length, its model). The one draft of the server and of single
// player (mods/train_spawn.hpp makes it); add_train gives it to the
// session's hook after its cars got their numbers and before the train is
// built; it lives only inside that call.
using TrainDraft = mods::TrainDraft;

// A train as it stands, for a placement saved (docs/server.md,
// "Placements"): its cars, the front of its first car, its number, names,
// kind and state.
struct StandingTrain {
    std::uint32_t id{}, number{};
    std::u16string name, notes;
    std::uint16_t kind{}, subtype{};
    std::uint8_t state{};
    float top_speed{};
    std::uint32_t node{};
    double offset{};
    bool forward = true;
    std::vector<net::TrainCar> cars;
    // Whose it is (its owner's nick, or the one it waits for) and its own
    // state as the owner's openRTS sent it (0x45FB), empty none (2026-11-21).
    std::u16string owner;
    net::Bytes own_state;
    // Each car's loads (train_cargo), empty bytes: none (2026-12-12).
    std::vector<net::Bytes> cargo;
    // What is set for each car alone (car_data_set), empty: none.
    std::vector<std::string> data;
    // Where each goes to be worked (industry::destination_line), empty: none.
    std::vector<std::string> destinations;
};

// One line of a report for the console.
struct TrainSummary {
    std::uint32_t id{}, number{};
    std::size_t route_junctions{}; // held for its route
    std::uint16_t kind{};
    std::string owner;   // the player's nick, empty none
    std::vector<std::string> owners; // its other owners' nicks (docs/train-owners.md)
    bool by_server = false;          // the server runs it
    std::size_t cars{};
    std::vector<bool> engines; // by car: a locomotive (the map marks them)
    bool placed = false; // on the server's track
    bool stands = false;
    float speed{};
    bool rear_first = false; // the way it runs for its routes (Train::rear_first)
    std::string where;   // "node 12 at 340.1 m"
    // Its category (0 other, 1 passenger, 2 freight: the speed limits it
    // obeys), whether set by hand (GameServer::set_category), and its state
    // for its next driver (0 cold, 1 on, 2 running).
    std::uint16_t subtype{};
    bool category_by_hand = false;
    std::uint8_t state{};
};

// A train's category (SnapshotTrain::subtype: 0 "Прочий", 1 "Пассажирский",
// 2 "Грузовой") as the server gives it (testers 2026-12-21: a locomotive
// coupled to passenger cars kept freight speed limits): its number decides
// when it is in a range of one kind (2001-2998 freight; 301-698 and
// 6001-6998 passenger), else its cars (a passenger car makes it passenger,
// else a freight car freight, else other).
[[nodiscard]] std::optional<std::uint16_t> category_by_number(std::uint32_t number) noexcept;
[[nodiscard]] constexpr std::uint16_t category_by_cars(const bool passenger, const bool freight) noexcept {
    return passenger ? 1 : freight ? 2 : 0;
}

struct UserSummary {
    std::uint32_t id{};
    std::string nick;
    std::string address;
    bool connected = false;
    bool playing = false;
    bool console = false; // the dispatcher's console
    std::vector<std::uint32_t> trains;
    // The last 0x462D place: the camera's (tile and the place in it), and
    // how far it is from the user's trains; empty none.
    std::string where;
    bool openrts = false;     // an openRTS player (said openrts_hello)
    std::uint32_t helping{};  // the train he helps on (помощник машиниста), 0 none
    std::uint32_t asking{};   // the train he asked to help on, its engineer not yet answering
    std::vector<std::uint32_t> owns; // trains he owns with another (docs/train-owners.md)
    // Protocol v2: he speaks it, his program as his hello names it, the
    // round trip of the server's last ping (ms, -1 none yet), how many of
    // his packages were refused as not his to write (item 2) and how many
    // per-car ones dropped as stale (their stamp, step 3).
    bool v2 = false;
    std::uint32_t revision{}; // the v2 revision agreed (0: RTS's protocol)
    std::string program;
    double round_trip_ms = -1.0;
    std::uint32_t refused{};
    std::uint32_t stale{};
    ConnectionId connection{}; // his connection now (0: away), its traffic (ServerSession::traffic)
};

class GameServer {
public:
    // `signals` may be nullptr (a route without them). Both outlive the server.
    GameServer(Transport& transport, ServerOptions options, simulation::TrackNetwork& network, simulation::SignalSystem* signals);
    ~GameServer();
    GameServer(const GameServer&) = delete;
    GameServer& operator=(const GameServer&) = delete;

    // What the transport saw: an RTS-format package (in protocol 2 out of
    // its legacy envelope), a protocol v2 message of its own.
    void connected(ConnectionId connection, std::string address);
    // `stamp`: a per-car package's from its v2 envelope; one whose train's
    // cars changed since that version is dropped (net.md, "Stamped per-car
    // packages"). `arrived_us`: when it came off the socket (NetEvent::at_us;
    // 0: now), a player's motion put on the server's clock by it.
    // `datagram`: it came by UDP (no word on the TCP connection's health).
    void received(ConnectionId connection, std::uint16_t id, net::ByteView body, net::v2::Stamp stamp = {}, std::uint64_t arrived_us = 0,
                  bool datagram = false);
    void received_message(ConnectionId connection, std::uint32_t type, net::ByteView body);
    void closed(ConnectionId connection);
    // Steps the world to `now` (seconds of a steady clock): the time of day,
    // the trains between their places, the signals; sends what changed.
    // Call it at least 20 times a second (the signals' 0.05 s step).
    void tick(double now);
    // The trains the server runs itself, `dt` s of the game (tick).
    void step_own_trains(double dt);

    // The dispatcher's actions. Each sends what RTS's server sends for it.
    // A train is not put where another stands ("occupied by train N").
    [[nodiscard]] std::optional<std::uint32_t> add_train(NewTrain train, std::string& error);
    // Whether a train `length` m long may be put there now by the server
    // itself (spawn_points.hpp), stricter than add_train: the whole of it on
    // the track, no other train on it, near it or running at it, none of it
    // on a route, no junction under it or by its ends in use or locked.
    struct PlaceCheck {
        enum class Why : std::uint8_t { free, no_track, junction, train, route };
        Why why = Why::free;
        std::uint32_t by{}; // the train's id, the junction's node; 0: not known
    };
    [[nodiscard]] PlaceCheck check_place(std::uint32_t node, double offset, bool forward, double length) const;
    bool assign(std::uint32_t train, std::string_view nick, std::string& error);
    bool unassign(std::uint32_t train, std::string& error);
    // A TDB signal item's name for the journal (the route database's).
    void set_signal_namer(std::function<std::string(std::uint32_t)> namer);
    // Its kind changed where it stands (the organisers, 2026-11-28, as RTS's
    // console does): 0 STATIC (taken back from its driver), 1 PLAYER (its
    // driver kept), 2 TRAFFIC (taken back, the server drives it), 3 LOOSE
    // (taken back, rolling).
    bool set_kind(std::uint32_t train, std::uint16_t kind, std::string& error);
    // Its category (TrainSummary::subtype) set by hand (RTS's ТЧД train
    // form; testers 2026-12-21), kept over couplings, cuts and number
    // changes; none: by its number and cars again (category_by_number). Told
    // to everyone (0x4607), the speed limits its driver obeys with it.
    bool set_category(std::uint32_t train, std::optional<std::uint16_t> subtype, std::string& error);
    // A train's kept state dropped (testers 2026-12-21: a VL10's battery ran
    // flat, only putting it again helped): its own state (0x45FB, given to
    // every next driver) cleared, `state` (0 cold, 1 on, 2 running) for its
    // next driver; its number and place stay. Not a player's (take it back
    // first). A train the server runs is put again by the console
    // (reset_train_state), its run made anew.
    bool reset_state(std::uint32_t train, std::uint8_t state, std::string& error);
    // A TRAFFIC train the server drives (docs/server.md, "Traffic"; RTS's
    // ДСП menu for TRAFFIC): it goes or stands ("Начать движение" /
    // "Остановить"); its way turned ("Изменить направление": the other way
    // next; on the move it stands first); its top speed, m/s, and rates,
    // m/s^2 (RTS's "Задать скорость"; 0: its engines' and openRTS's own);
    // whether it couples to cars standing on its way ("Разрешить
    // прицепку"). The consoles are told as RTS's server tells them (0x4505,
    // 0x4506, 0x4509; 0x4508 to the players too).
    bool traffic_go(std::uint32_t train, bool go, std::string& error);
    bool traffic_turn(std::uint32_t train, std::string& error);
    bool traffic_speed(std::uint32_t train, float top_speed, float acceleration, float deceleration, std::string& error);
    // The most such a train may go, m/s, as the signal of the hump it is pushed up says (docs/server.md, "A hump yard"); 0:
    // it stands; none: it is on no hump. A top speed it was given by traffic_speed comes before it, a stand does not.
    // `even`: it does not slow down behind each cut let go.
    void hump_speed(std::uint32_t train, std::optional<float> most, bool even = false);
    bool traffic_couple(std::uint32_t train, bool allowed, std::string& error);
    struct TrafficSummary {
        bool going = false;
        bool couples = false;
        bool driven = false; // TRAFFIC, nobody's, on the track: driven here now
        bool rear_first = false; // the way it goes (next, when turned on the move)
        // In force while driven (else as set, 0 its own); none set: its own.
        float top_speed{}, acceleration{}, deceleration{};
        bool own_speeds = true;
        float target_speed{}; // what it may run at now, m/s (driven)
    };
    [[nodiscard]] std::optional<TrafficSummary> traffic_of(std::uint32_t train) const;
    // A train's head and its way, apart (2026-11-29). `head_at_rear`: its
    // head at its last car's end (true), its first car's (false), or none
    // (as its driver's cab says: RTS's ТЧД "Голова сзади" set or not).
    // `backing`, standing: it goes away from its head (true), head first
    // (false), or none (head first). Both go with a coupling or a cut; the
    // way once it moves.
    bool set_head(std::uint32_t train, std::optional<bool> head_at_rear, std::string& error);
    bool set_way(std::uint32_t train, std::optional<bool> backing, std::string& error);
    struct HeadSummary {
        std::uint32_t train{};
        std::optional<bool> head_at_rear; // where its head is now (unknown: none)
        bool head_by_dispatcher = false;
        std::uint16_t cab_car = 0xFFFF;
        std::optional<bool> backing_set;
        std::uint8_t motion{}; // 0 stands, 1 head first, 2 backing, 3 moving, head unknown
        bool rear_first = false;
    };
    [[nodiscard]] std::optional<HeadSummary> head_of(std::uint32_t train) const;
    // The routes by signals that wait for their junctions: why, and their
    // way as last planned (for the maps; 2026-11-29: they were seen nowhere).
    struct WaitingSummary {
        std::uint32_t train{};
        std::string why;
        simulation::RouteLeg leg;
        double waited{}; // s
    };
    [[nodiscard]] std::vector<WaitingSummary> waiting_routes() const;
    // Routes given up while their train approached them (ЭЦ's approach
    // locking, 2026-12-03): their signals closed, their junctions held
    // `left` s more (3 min a train route, 1 min a shunting one), freed
    // behind the train's rear meanwhile. `from`..`to`: the stretch of `leg`
    // still held (from the train's rear to past its last junction held).
    struct ReleasingSummary {
        std::uint32_t train{};
        std::vector<std::uint32_t> junctions;
        simulation::RouteLeg leg;
        double from{}, to{};
        double left{}; // s
        bool shunting = false;
        bool quick = false; // no train at its signals: the few seconds of a cancel (ЭЦ)
    };
    [[nodiscard]] std::vector<ReleasingSummary> releasing_routes() const;
    bool remove_train(std::uint32_t train, std::string& error);
    // The console's train form (testers, 2026-11-21): its number (0x4605 to
    // everyone, as rts_server.exe sends it when the console changes it: RTS
    // numbers the cars by it; not one another train has), and its name and
    // notes (0x461A to everyone; the console's free text "Название" and its
    // memo "Заметки"; empty both: none).
    bool set_number(std::uint32_t train, std::uint32_t number, std::string& error);
    bool set_names(std::uint32_t train, std::u16string name, std::u16string notes, std::string& error);
    // A placement's train put back (2026-11-21): given to the player of
    // that nick, at once when logged in, else when he logs in; its own
    // state (0x45FB), given back to its owner's openRTS.
    void give_when_back(std::uint32_t train, std::u16string nick);
    void set_train_state(std::uint32_t train, net::Bytes state);
    // Its cars' loads as the players last told them (car_cargo, 0x461C):
    // each car's body past the train and the car, by car, empty bytes: none
    // (2026-12-12, a train put again keeps them).
    [[nodiscard]] std::vector<net::Bytes> train_cargo(std::uint32_t train) const;
    // Them on a train put again: kept and sent to the players.
    void set_train_cargo(std::uint32_t train, const std::vector<net::Bytes>& cargo);
    // Its owner's openRTS asked for its own state now (openrts_state_ask),
    // not in up to 30 s; false: nobody to ask (nobody's, rts1.exe, the
    // server runs it). take_state_answers: the trains asked whose state has
    // come since, or that waited `seconds`, with the note asked with;
    // state_asked: one waiting.
    bool ask_train_state(std::uint32_t train, std::string note);
    // Its owner's openRTS asked for its state now, nothing waiting for the
    // answer (after a coupling or a cut: the state kept was of the train
    // before).
    void ask_fresh_state(std::uint32_t train);
    [[nodiscard]] std::vector<std::pair<std::uint32_t, std::string>> take_state_answers(double seconds);
    [[nodiscard]] bool state_asked(std::uint32_t train) const;
    // The packet dump the session writes (packet_dump.hpp), for the console's
    // `packets` and the window; null: none (tests).
    void set_packet_dump(PacketDump* dump) noexcept { packet_dump_ = dump; }
    [[nodiscard]] PacketDump* packet_dump() const noexcept { return packet_dump_; }
    // The nick of the dispatcher whose console command runs now (empty: the
    // server's own console or window).
    [[nodiscard]] const std::string& command_by() const noexcept { return command_by_; }
    // A text to every dispatcher's console (console_reply), as an answer.
    void tell_consoles(const std::string& text);
    // A train's name and notes, empty none.
    [[nodiscard]] std::pair<std::u16string, std::u16string> names(std::uint32_t train) const;
    // The server joins two trains standing end to end (the nearest ends
    // within 50 m), as rts_server.exe does with a LOOSE train run into
    // another (0x40DCDC -> 0x4501E0): `0x460F` to everyone, A's owner too.
    bool couple(std::uint32_t a, std::uint32_t b, std::string& error);
    // The server cuts a train before car `car` (from 0): the part with the
    // cars from it on is a train of its own, kind and owner as the train's;
    // `0x460E` to everyone, its owner too. `front`: the part is the cars
    // before it.
    bool cut(std::uint32_t train, std::uint32_t car, std::string& error, bool front = false);
    // Cars cut off on the move that nobody runs go on as they roll (a hump's cut, signalling/hump.hpp), a TRAFFIC
    // train's as LOOSE ones; without it they stand where they were cut. A player's go on by themselves: that game
    // runs them until they stand.
    void let_roll(std::uint32_t train);
    // The trains the server runs itself (docs/car-architecture.md step 5
    // part 6): the content they load their DLLs from (the route's VFS and
    // folder; set by the session).
    void set_content(const core::Vfs* vfs, core::VirtualPath route, const formats::RouteDatabase* database = nullptr);
    // Who runs train `train`: the server (its physics here, its DLLs in the
    // 32-bit host beside the server, stepped 20 times a second; its places
    // sent to everyone as an owner's openRTS sends them) or, false, the
    // client of the player who drives it (as always). For now a train no
    // player has; its hand comes from the console (server_hand).
    // `chosen`: the dispatcher's own choice for this train (the train menu,
    // the console's runby), kept: giving it to a player later does not
    // overrule it with the setting "the server runs the players' trains".
    bool run_by_server(std::uint32_t train, bool server, std::string& error, bool chosen = true);
    [[nodiscard]] bool server_runs(std::uint32_t train) const;
    // A hand on a train the server runs: switch `control` of its cab to
    // `state` (its DLL's CanSwitch / Switched).
    bool server_hand(std::uint32_t train, std::uint32_t control, std::uint32_t state, std::string& error);
    // The server runs every train it gives a player (assign) from now on
    // (ServerOptions::server_runs_trains); off: their clients do.
    void set_server_runs_trains(bool on);
    [[nodiscard]] bool server_runs_trains() const noexcept { return options_.server_runs_trains; }
    // ServerOptions::physical_air, for the trains it runs now and from now on.
    void set_physical_air(bool on);
    [[nodiscard]] bool physical_air() const noexcept { return options_.physical_air; }
    // ServerOptions::derailment, for every train it steps from its next step.
    void set_derailment(bool on);
    [[nodiscard]] bool derailment() const noexcept { return options_.derailment; }
    [[nodiscard]] bool release_delay() const noexcept { return options_.release_delay; }
    // ServerOptions::tick_threads, from the next step of its trains (0: the
    // computer's cores less one); the number in use.
    void set_tick_threads(unsigned threads);
    [[nodiscard]] unsigned tick_threads() const noexcept;
    // How long the steps of the trains it runs took (each 0.05 s of the
    // game: their DLLs' exchanges, then the world's step), since the last
    // reset: real time, ms. `late`: the ticks whose step came more than
    // 150 ms after the one before (the server busy).
    struct TickTimes {
        std::uint64_t steps{}, late{};
        double mean_ms{}, worst_ms{};
        double dlls_ms{}, world_ms{}; // the two parts' means
        // Of the DLLs' part: what they are told worked out (the line, the
        // route; one train after another) and the exchanges with the hosts
        // (on the threads); the rest of it is their answers taken.
        double feed_ms{}, exchange_ms{};
        std::size_t trains{};         // stepped in the last step
        unsigned threads = 1;
    };
    [[nodiscard]] TickTimes tick_times(bool reset = false);
    // To one player (by nick) or to everyone ("*").
    bool message(std::string_view nick, std::u16string_view text, std::string& error);
    // The server's own line in the openRTS chat, to everyone (net/voice.hpp).
    void chat(std::u16string_view text);
    // The voice relayed or not (ServerOptions::voice): the openRTS players
    // are told at once.
    void set_voice(bool on);
    [[nodiscard]] bool voice() const noexcept { return options_.voice; }
    void set_paused(bool paused);
    [[nodiscard]] bool paused() const noexcept { return paused_; }

    // The line (docs/server.md, "Electrification"; RTS's console
    // "Электроснабжение"): the route's substations and electrosections as
    // the dispatcher sets them, told to every player and console (0x4646,
    // 0x4647; the snapshot has what was set) and kept in `electrification`
    // (the route's, outliving the server; null: a route without sections).
    // What the trains draw comes from the players (0x4649, the last 5 s),
    // relayed to the consoles.
    void set_electrification(simulation::Electrification* electrification) noexcept;
    [[nodiscard]] const simulation::Electrification* electrification() const noexcept;
    struct PowerSubstation {
        std::uint32_t id{};
        std::string name;
        std::string type;        // its supply type's name
        bool ac = false;         // the type's frequency > 0
        bool off = false;
        float voltage{};         // V as set (the file's when not set)
        float file_voltage{};    // V
        float rating{};          // MW (Power)
        std::uint32_t phases{};
        std::vector<std::pair<std::uint32_t, float>> load; // (phase, W) the trains draw
    };
    struct PowerSection {
        std::uint32_t id{};
        std::string name;
        // >= 0 that source, -1 as the route file has it, -2 off.
        int told = -1;
        int current = -1;        // the source feeding it now (-1: by the Active flags / none)
        std::string type;        // the supply type it gives now ("" none)
        struct Source {
            std::uint32_t substation{};
            std::uint32_t phase{};
            std::string name;    // the substation's
            std::string type;
        };
        std::vector<Source> sources;
    };
    [[nodiscard]] std::vector<PowerSubstation> power_substations() const;
    [[nodiscard]] std::vector<PowerSection> power_sections() const;
    // `voltage` <= 0: the file's.
    bool set_substation(std::uint32_t id, bool off, float voltage, std::string& error);
    // `source`: >= 0 that one of the section's, -1 as the route file has it,
    // -2 off ("отключено").
    bool set_section_source(std::uint32_t section_id, int source, std::string& error);
    // A track retarder's point (docs/track.md, "Track retarders"): its
    // setting in percent (0..100) for everyone (0x464B); `point` -1 every
    // point of it. The route's retarders as they stand: the network's.
    bool set_retarder(std::uint32_t retarder, int point, float setting, std::string& error);
    void set_time(double seconds);
    [[nodiscard]] double time_of_day() const noexcept { return time_; }
    // The clock's pace (1 real time .. 3600) and the season: openrts_clock
    // to the openRTS players and consoles, the time again to everyone. RTS's
    // players keep their login's season (a new one logs in with this one)
    // and see the time jump at each of its syncs when it runs faster.
    void set_clock(float speed, std::uint8_t season);
    [[nodiscard]] float clock_speed() const noexcept { return speed_; }
    // The server's world's cars (car_registry.hpp): a train's by identity,
    // front to rear (none: no such train, or not on the track).
    [[nodiscard]] std::vector<simulation::CarId> car_ids(std::uint32_t train) const;
    // Its cars' lasting numbers (protocol v2's WagonId, the players know
    // them from train_structure) in car_ids' order: the script mods' car
    // ids (docs/mods-api.md §4.2). Empty when the two lists differ.
    [[nodiscard]] std::vector<std::uint64_t> car_numbers(std::uint32_t train) const;
    // The numbers up to this one were cars' in an earlier run and are still
    // known by them (spawn_points.hpp): a new car gets a higher one.
    void keep_car_numbers(std::uint64_t highest);
    // A train's cars' definitions in car_ids' order (null where a car has
    // none): the mods' car components read theirs (docs/mods-api.md §6.4).
    [[nodiscard]] std::vector<const formats::WagonDefinition*> car_definitions(std::uint32_t train) const;
    // A car's data (simulation/car_data.hpp; docs/mods-api.md §6.5): the
    // values its file gives every car of it, and those set for this car
    // alone over them. `car` is its lasting number, `path` the files' names
    // ("mass", "brakes.max_brake_force", "engine.max_power"). A value set
    // is read by the train from its next step on (the server's physics; a
    // legacy DLL reads its own files itself and does not see it). Kept with
    // the car in a saved placement.
    [[nodiscard]] std::optional<core::json5::Value> car_data(std::uint32_t train, std::uint64_t car, std::string_view path, std::string& error) const;
    // The value is checked before it is set (its type, a number finite and
    // within the field's least and most, a list's item there): `error` says
    // what is wrong. `by`: who sets it (a mod's id), shown beside the value.
    bool set_car_data(std::uint32_t train, std::uint64_t car, std::string_view path, const core::json5::Value& value, std::string& error,
                      std::string_view by = {});
    // An empty path: everything set for the car. False: nothing was set.
    bool reset_car_data(std::uint32_t train, std::uint64_t car, std::string_view path, std::string& error);
    // The fields set for the car as one JSON5 object's text; "{}": none.
    [[nodiscard]] std::string car_data_set(std::uint64_t car) const;
    // Who set them, the same way ({ path: mod }); "{}": nobody named.
    [[nodiscard]] std::string car_data_by(std::uint64_t car) const;
    // The script mods' say on a train before it is built (trains.Spawning):
    // add_train calls it with the train's draft once its cars have their
    // numbers and their placement's kept data. A train that does not build
    // as the mods changed it is built without their changes (a journal line
    // says so). Empty: nobody is asked. The steps are mods::spawn_train's
    // (mods/train_spawn.hpp), the same as single player's.
    void set_spawning(std::function<void(TrainDraft&)> ask);
    // The cars whose set fields changed since this was last asked (the
    // session tells the mods' host: their players are sent them).
    [[nodiscard]] std::vector<std::uint64_t> take_car_data_changes();
    // A car's looks as the server keeps them (keep_look), for the mods'
    // car:Get("Doors"), "Lights", "Pantographs" (stage 6): its passenger
    // doors' sides open (bit n: side n + 1; known when its train sent them),
    // its pantographs up (car_state), its lamps lit by their number.
    struct CarLooks {
        bool doors_known = false;
        std::uint8_t sides_open{};
        bool pantographs_known = false;
        std::uint8_t pantographs{};
        std::vector<std::pair<std::uint32_t, bool>> lights;
    };
    [[nodiscard]] std::optional<CarLooks> car_looks(std::uint32_t train, std::uint64_t car) const;
    [[nodiscard]] const simulation::CarRegistry& car_registry() const noexcept;
    // The industry's statistics (industry_stats.hpp, docs/server.md):
    // what each player loaded and unloaded at the pickups and the loaded
    // cars his trains ran.
    [[nodiscard]] const IndustryStats& industry() const noexcept;
    [[nodiscard]] IndustryStats& industry() noexcept;
    // The loads the server keeps for each car of a train, front to rear, a
    // cargo a load (the last its driver's openRTS told); empty: none known.
    [[nodiscard]] std::vector<std::vector<IndustryStats::Load>> car_loads(std::uint32_t train) const;
    // Says which cargo the loaded files' own is (docs/cargo.md, "The loaded
    // file's own cargo") on these cars of a train, by their lasting numbers:
    // a kind by its id or its name, any case, or "not named" again. The cars
    // it was said of (those with some of it left that take such a kind);
    // empty: none, no such kind, a route without industries.
    std::vector<std::uint64_t> name_own_cargo(std::uint32_t train, const std::vector<std::uint64_t>& cars, std::string_view cargo);
    // A cargo of the statistics as the players see it: a kind's name
    // (openRTS's own in Russian), a cargo object's id as it is.
    [[nodiscard]] std::string cargo_name(const std::string& cargo) const;
    // Where the cars go to be loaded and unloaded (car_destinations.hpp,
    // docs/cargo.md "Destinations"): the route's industries, set by the
    // session; without them, or on a route with none, no car goes anywhere.
    void set_industries(std::shared_ptr<const industry::RouteIndustries> route);
    [[nodiscard]] bool has_industries() const noexcept;
    // Whether the cars have anywhere to go: industries or ways off the map.
    [[nodiscard]] bool has_destinations() const noexcept;
    // The ways off the map (exit_points.hpp): the destinations they are, and
    // the places on the track where a TRAFFIC train the server drives runs
    // on past the end. On a route without industries too.
    void set_exits(const std::vector<industry::Exit>& exits, std::vector<simulation::TrafficExit> ways,
                   const std::optional<std::pair<std::string, std::string>>& renamed = {});
    // The TRAFFIC trains it drives that have come to one of those `ways`,
    // going out: the train and the way's index.
    [[nodiscard]] std::vector<std::pair<std::uint32_t, std::size_t>> trains_at_exits() const;
    // «Случайные назначения»: a car just worked goes to any place that can
    // work it, or off the map; off: the nearest.
    void set_random_destinations(bool on);
    [[nodiscard]] bool random_destinations() const noexcept;
    [[nodiscard]] std::vector<CarsGoing> cars_going(std::uint32_t train, std::optional<std::uint32_t> car = {}) const;
    // The places for car `car` of the train (its index), or for any of its cars.
    [[nodiscard]] std::vector<PlaceForCars> places_for_cars(std::uint32_t train, std::optional<std::uint32_t> car = {}) const;
    [[nodiscard]] std::vector<RoutePlace> work_places() const; // the route's
    // The route's open stores (industry/stores.hpp, docs/cargo.md "Open
    // stores"): their stocks are kept here, moved by the cars worked near
    // them, and told to the players.
    void set_stores(std::shared_ptr<const std::vector<industry::Store>> stores);
    [[nodiscard]] const industry::StoreStocks& stores() const noexcept;
    bool read_stores(std::string_view text, std::string& error); // StoreStocks::text's
    void set_store(std::size_t store, double share); // 0..1, by the host
    // Whether an open store is a works' own: as full as that has in stock.
    [[nodiscard]] bool store_of_works(std::size_t store) const noexcept;
    // The route's works (industry/works.hpp, docs/cargo.md "Works"): they
    // run here, their stocks moved by the cars worked at their pickups, all
    // of it told to the players. Set again (the host changed them), those
    // that stay keep their stocks.
    void set_works(industry::WorksStocks works);
    [[nodiscard]] const industry::WorksStocks& works() const noexcept;
    bool read_works(std::string_view text, std::string& error); // WorksStocks::text's
    void set_works_stock(std::size_t works, std::size_t cargo, double mass); // kg, by the host
    // The host's or a dispatcher's choice for a car or the whole train.
    struct DestinationOrder {
        enum class What : std::uint8_t { place, nowhere, by_itself }; // by_itself: the server's choice again
        What what = What::place;
        std::string place; // industry::Industry::key
        industry::Action action = industry::Action::none;
        std::optional<std::uint32_t> car;
    };
    // `who` for the journal. How many cars it was done to; 0: `error`.
    std::uint32_t order_destination(std::uint32_t train, const DestinationOrder& order, const std::string& who, std::string& error);
    [[nodiscard]] std::uint8_t season() const noexcept { return options_.season; }
    // Throws junction `node` (TDB node number); `lock` set or cleared when given. `between_cuts`: a hump's switch, thrown
    // right before the next cut, which runs at it already; otherwise not before a train that close.
    bool set_junction(std::uint32_t node, std::optional<std::uint32_t> branch, std::optional<bool> lock, std::string& error, bool between_cuts = false);
    // Locked by the dispatcher (set_junction's `lock`): the players do not throw it.
    [[nodiscard]] bool junction_locked(std::uint32_t node) const;
    // Holds the signal of TDB signal item `item` at `aspect`, the dispatcher's
    // pick (the console's "set aspect": manual, a route leaves it so), or
    // with nothing puts it under automatic block. With the signals run as
    // rts_server.exe runs them (SignalSystem::dispatched; docs/server.md
    // "Signals") it is the signal unit's; else an override of its heads.
    bool set_signal(std::uint32_t item, std::optional<formats::SignalAspect> aspect, std::string& error);
    // The console's other signal actions (rts_server.exe's TfPult menu):
    // open (its script runs until a train passes it), automatic block,
    // close (manual at STOP_AND_PROCEED, as unticking "Открыт" /
    // "Автоблокировка", 0x40C648), back to its defaults from the route
    // database.
    enum class SignalAction : std::uint8_t { open, automatic, close, defaults };
    bool control_signal(std::uint32_t item, SignalAction action, std::string& error);
    // Every signal unit with a head of signal type `type` (sigcfg's name,
    // case ignored) in `mode` (the console's "Сигналы" by type, 0x40CAF0);
    // how many in `count`.
    bool set_signal_type_mode(std::string_view type, simulation::UnitMode mode, std::size_t& count, std::string& error);
    // Every signal back to its defaults (the console's "restore defaults").
    bool restore_signal_defaults(std::string& error);
    // "Задать как умолчания" (0x4499F0): every signal's defaults become its
    // mode and aspect now (ServerRoute::save_signal_defaults writes them).
    bool set_signal_defaults(std::string& error);
    // A signal type shown as normal or not (the console's "Отображать как
    // поездной" by type, 0x40CAF0; the route database's
    // SignalTypeShownAsNormal): its heads count for their unit's aspect.
    // How many units have such a head in `count`.
    bool set_signal_type_shown(std::string_view type, bool on, std::size_t& count, std::string& error);
    // A console's 0x4618 (rts_server.exe 0x40FB90): the unit takes the mode;
    // manual holds the aspect, the dispatcher's when `pinned` is set.
    bool control_signal_unit(const net::SignalControl& control, std::string& error);
    // One line on the signal of TDB item `item`: its mode, aspect, whether
    // the dispatcher picked it, its defaults.
    [[nodiscard]] std::string signal_report(std::uint32_t item) const;
    bool kick(std::string_view nick, std::string& error);
    // The server stops: protocol v2's players and consoles told so (bye,
    // server_stops) and their connections closed; how many were told.
    std::size_t farewell();
    // The dispatcher makes a player another's helper (помощник машиниста) on
    // `train`, as RTS's dispatcher assigns helpers; nothing: he helps no
    // more. Both are openRTS players (docs/server.md, "Helpers").
    bool set_helper(std::string_view nick, std::optional<std::uint32_t> train, std::string& error);
    // The dispatcher adds an owner to a train (`add`) or takes him off it
    // (docs/train-owners.md): an openRTS player at its controls with the
    // one whose openRTS runs it, or with the server (its own train given up).
    bool add_owner(std::uint32_t train, std::string_view nick, bool add, std::string& error);
    // The host of a user-hosted room makes a player his assistant (or takes
    // the rights back): the same dispatcher powers as the host (Track
    // control, console commands). Told to the player's openRTS at once.
    bool set_assistant(std::string_view nick, bool on, std::string& error);
    // A train's route, as the console assembles one: from the train's front
    // (else its rear, when it runs rear first) through each stop in turn,
    // the shortest way; a stop is the TDB signal items it may be (one name
    // can stand at several stations: the nearest along the way is taken).
    // Every junction on it is set, facing and trailing alike, and held:
    // players cannot throw it until the train's rear has passed it. Its
    // manual signals facing the train open (0x40918C; not those whose aspect
    // the dispatcher picked) and close again as the train passes each, or
    // when the route is cancelled or ends. `result`: what was set, or why not.
    //
    // Its kind (2026-12-03, by the ЭЦ's track sections, cut at the signals
    // on the way): a train route needs its way and the whole section it ends
    // in free of other trains; a shunting order (its signals white,
    // RESTRICTING) and a reception by the invitation signal (a train route
    // onto an occupied track, its signals at STOP_AND_PROCEED, the white
    // invitation) may end in a section other cars stand in, stopping 5 m
    // short of them; neither passes cars in an earlier section. By the
    // invitation signal only past train signals that have the light for it
    // (invitation_light): one on the way without it refuses the order.
    enum class RouteKind : std::uint8_t { train, shunting, invitation };
    // The signal of TDB item `item` has a light for the invitation, or is no
    // train signal (simulation::invitation_lamps: a white lens among its
    // mast's lamps). False: a train signal with no white lens, an additional
    // entry signal's yellow, red, yellow.
    [[nodiscard]] bool invitation_light(std::uint32_t item) const;
    bool set_route(std::uint32_t train, const std::vector<std::vector<std::uint32_t>>& stops, std::string& result,
                   RouteKind kind = RouteKind::train);
    bool cancel_route(std::uint32_t train, std::string& error);
    // RTS's hand route (the console's "Задать маршрут", 0x4619): `length` m
    // from the train's head along the junctions as they stand (from its rear
    // when `rear_first`, the console's direction flag). Its junctions are held
    // as set_route's; the distance left goes to everyone as 0x4619 every 0.5
    // s while it changes, -1 when it ends.
    bool lay_route(std::uint32_t train, double length, bool rear_first, std::string& result);
    // The train's route along the junctions as they stand from its head (its
    // rear when `rear_first`) to `to` (the console's map); false when `to` is
    // not ahead of it.
    bool lay_route_to(std::uint32_t train, const simulation::TrackLocation& to, bool rear_first, std::string& result);
    // The console's map's "route here": the shortest way not onto other
    // trains' track, its junctions thrown as it needs.
    bool lay_free_route_to(std::uint32_t train, const simulation::TrackLocation& to, bool rear_first, std::string& result);
    // A route the console's map asks for (its "Задать маршрут" mode): from
    // the train's head (its rear, `rear_first`: the other way) through the
    // `via` points in order to `end`, by the chosen branches of junctions
    // (else the shortest way), never through another train's track. As a
    // train order (its signals opened), a shunting order (theirs
    // RESTRICTING, the white, each closed as the head passes it) or a
    // reception by the invitation signal (theirs STOP_AND_PROCEED); the
    // other trains on it as set_route's kinds take them (RouteKind).
    struct RouteRequest {
        bool rear_first = false;
        std::vector<simulation::TrackLocation> via;
        std::optional<simulation::TrackLocation> end;
        std::map<std::uint32_t, std::uint32_t> branches; // junction node -> branch
        bool shunting = false;
        bool invitation = false; // a reception by the invitation signal (RouteKind)
        // A route without a train (set_free_route): its start signal's
        // place, facing the way it protects.
        std::optional<simulation::TrackLocation> from;
    };
    struct RoutePreview {
        bool ok = false;
        simulation::RouteLeg leg;
        std::string error;   // no way: why, as plainly as it can be told
        std::string warning; // a way, but setting it now would be refused: why
        // Why, for the console's plate (ConsoleRouteAnswer::block): 1 a
        // hostile route, 2 the track occupied, 0 another reason or none.
        std::uint8_t block = 0;
    };
    // The way such a request would take, nothing set.
    [[nodiscard]] RoutePreview preview_route(std::uint32_t train, const RouteRequest& request) const;
    // Sets it (the old route of the train freed first); kept for editing.
    // `shown`: the way the dispatcher was shown; another way now is refused
    // ("the way changed", nothing set).
    bool set_requested_route(std::uint32_t train, const RouteRequest& request, std::string& result,
                             const simulation::RouteLeg* shown = nullptr);
    // The request the train's route was set by, if the map set it.
    [[nodiscard]] std::optional<RouteRequest> route_request(std::uint32_t train) const;
    // A route without a train (2026-12-03, the ДСП console's step 4а, as an
    // ЭЦ's): from a signal (`request.from`) to the end through the points by
    // the branches, of the request's kind; preview_route with train 0 shows
    // its way. Its junctions are thrown and held, its signals opened, the
    // other trains on it taken by its kind, as a train's route; the first
    // train whose cars come onto its way takes it (its end farther along
    // leading) and it runs as that train's route from there. Cancelled with
    // a train on its approach (going back from its start signal along the
    // junctions as they stand), its junctions stay held as a train route's.
    // Its number (the console's), or none: `result` says why.
    std::optional<std::uint32_t> set_free_route(const RouteRequest& request, std::string& result, const simulation::RouteLeg* shown = nullptr);
    // The same from a signal by its TDB items (the console's `route from`),
    // to each stop's in turn as set_route's.
    std::optional<std::uint32_t> set_free_route(const std::vector<std::uint32_t>& start, const std::vector<std::vector<std::uint32_t>>& stops,
                                                RouteKind kind, std::string& result);
    struct FreeRouteSummary {
        std::uint32_t number{};
        std::string label;     // its number, start signal and end, as messages name it
        std::uint32_t train{}; // the train that took it (its cars on it, or its own route laid over it), 0 none yet
        RouteKind kind = RouteKind::train;
        simulation::RouteLeg leg;
        double from{}; // where along its way it is still held from (the train's trailing end)
    };
    // The interlocking's own routes (RouteSystem::standing_routes) are among them, numbered from
    // net::console_standing_route_base on.
    [[nodiscard]] std::vector<FreeRouteSummary> free_routes() const;
    bool cancel_free_route(std::uint32_t number, std::string& result);
    // The train's simulation id (its signals' settings are kept by it).
    [[nodiscard]] std::optional<std::uint64_t> train_sim_id(std::uint32_t train) const;
    // The junctions a train's route holds (TDB nodes), in its order.
    [[nodiscard]] std::vector<std::uint32_t> route_junctions(std::uint32_t train) const;
    // For a map: each car's ends where the server has the train (empty when
    // it is not on its track), and the way its route was laid.
    [[nodiscard]] std::vector<simulation::CarPlacement> train_cars(std::uint32_t train) const;
    // Where the train's head stands facing the way it goes (its rear facing
    // back when `rear`: running rear first); nothing when not on the track.
    [[nodiscard]] std::optional<simulation::TrackLocation> train_end(std::uint32_t train, bool rear) const;
    [[nodiscard]] std::optional<simulation::RouteLeg> route_leg(std::uint32_t train) const;
    // Where every train stands on the server's track, for the
    // interlocking's occupancy (signalling_route_host.hpp): the vector nodes
    // under it from its rear end to its front. `silent`: a player's train
    // last told on the move whose place has not come for longer than the
    // server carries it on (5 s): where it is now is not known.
    struct TrainPlace {
        struct Span {
            std::uint32_t node{};
            double low{}, high{};
            bool forward = true; // the train's front is toward the node's end
        };
        std::uint32_t id{}, number{};
        std::uint16_t kind{}, subtype{};
        bool stands = false;
        bool rear_first = false;
        bool silent = false;
        bool by_server = false; // the server drives it (its own, a TRAFFIC train's line)
        double speed = 0.0;     // m/s, as last known
        std::string driver;     // the player it is given to (his nick); empty: nobody's
        std::vector<Span> spans;
        // What it is made of, for the consoles' card of a train (0, empty: not known).
        double length = 0.0;    // m
        double mass = 0.0;      // kg
        std::uint32_t axles = 0, cars = 0, engines = 0;
        std::string loco;       // the first vehicle with traction from its front: its file's name
    };
    [[nodiscard]] std::vector<TrainPlace> train_places() const;
    // A train as it stands on the server's track, for the tests that read the signals from it; null: none there.
    [[nodiscard]] const simulation::Train* train_body(std::uint32_t train) const;

    // The station routes segments are made of (ServerRoute::station_routes;
    // it must outlive the server). Without them there are no segments.
    void set_station_routes(const StationRoutes* routes) noexcept;
    // A segment of a train's route, a station route of the route database
    // (rts_server.exe's "Сборка маршрута поезда", 0x450B; docs/server.md,
    // "Station routes").
    struct SegmentRequest {
        std::uint32_t train{};
        std::uint32_t route{};  // the station route's ID
        bool reverse = false;   // run from its end to its start
        bool hold = false;      // the train's next segment waits
        bool reversed = false;  // the train runs it rear first
        std::uint32_t priority{};
    };
    struct SegmentSummary {
        std::uint32_t id{};
        std::uint32_t train{};
        std::uint32_t route{};
        std::string name;    // the station route's
        std::string station;
        bool reverse = false, hold = false, reversed = false;
        std::uint32_t priority{};
        std::uint8_t state{}; // 0 waiting, 1 set, 2 set part of the way, 3 the train on it, 4 left
        std::uint16_t thrown{};
        std::size_t junctions{};
        float length{};
        // Why it waits: 0 it does not, 1 its turn has not come, 2 the one
        // before holds it, 3 something is in its way (`waits` says what).
        std::uint8_t waits_kind{};
        std::string waits;
    };
    // Checked as rts_server.exe checks a segment (0x469804: the train, an
    // oncoming route on the stretch it leads to, a way from the train's
    // previous segment) and queued by its priority (0x41F520); each step
    // sets those whose turn it is (0x46A348). Its id, or why not.
    std::optional<std::uint32_t> add_segment(const SegmentRequest& request, std::string& error);
    // Several one after another (the station routes standing ahead of the train and the one after them,
    // one click): up to the first refused, `error` why. The last one queued.
    std::optional<std::uint32_t> add_segments(const std::vector<SegmentRequest>& requests, std::string& error);
    // Cancelled (0x469C68): the train's route goes (to its previous
    // segment's end when it has one).
    bool cancel_segment(std::uint32_t id, std::string& error);
    [[nodiscard]] std::vector<SegmentSummary> segments() const;
    // Where a train's next segment is looked for from (rts_server.exe's
    // "Собрать маршрут", StationRoutes::available): the end of its last
    // segment, else its head; `back` the other way ("Направление": it
    // reverses there, or starts rear first).
    struct NextFrom {
        simulation::TrackLocation at;
        bool rear_first = false;               // the segment run so
        double behind = 0.0;                   // m back to look for the point a train stands at
        std::optional<std::uint32_t> after;    // the segment it follows, nothing from the train
    };
    [[nodiscard]] std::optional<NextFrom> next_from(std::uint32_t train, bool back) const;
    // Whose route the whole way of a station route stands set by already, for train `train` to run
    // (2026-12-27: a ДСП sets a route from the АРМ, a dispatcher at the map goes on from it): a ДСП's from
    // his console or the automation's, one without a train set on a map, the train's own. Nobody's:
    // some of it is not set, or it is another train's.
    enum class StandsBy : std::uint8_t { nobody = 0, console = 1, map = 2, train = 3 };
    [[nodiscard]] StandsBy route_stands(std::uint32_t train, const simulation::RouteLeg& leg) const;
    // The station routes standing so one after another ahead of the train from `from` on, none of them
    // behind another driven train; `end`: where the next one is looked for from (`from`, with none).
    struct StandingRoute {
        std::size_t route{}; // StationRoutes::routes() index
        bool reverse = false;
        double distance{};
        StandsBy by = StandsBy::nobody;
    };
    struct StandingChain {
        std::vector<StandingRoute> routes;
        NextFrom end;
    };
    [[nodiscard]] StandingChain standing_chain(std::uint32_t train, const NextFrom& from) const;
    // The station routes the train can take next from there (as the
    // window's "Станционные маршруты" lists them: main tracks first, onto a
    // wrong track last, the nearest first between): a console's
    // console_next answered. `standing`: with those that stand set already marked, the standing chain
    // and the routes on from its end.
    [[nodiscard]] net::ConsoleNext next_routes(std::uint32_t train, bool back, bool standing = true) const;
    void set_admit(bool admit) noexcept { options_.admit = admit; }
    // Fast positions on or off (ServerOptions::fast_positions): the openRTS
    // players are told at once.
    void set_fast_positions(bool on);
    [[nodiscard]] bool fast_positions() const noexcept { return options_.fast_positions; }
    // Lean sending on or off (ServerOptions::lean_sending), from the next
    // thing sent.
    void set_lean_sending(bool on) noexcept { options_.lean_sending = on; }
    [[nodiscard]] bool lean_sending() const noexcept { return options_.lean_sending; }
    // The fast positions by UDP on or off (ServerOptions::udp_positions).
    void set_udp_positions(bool on);
    [[nodiscard]] bool udp_positions() const noexcept { return options_.udp_positions; }
    [[nodiscard]] bool admits() const noexcept { return options_.admit; }
    // The oldest openRTS let in (ServerOptions::oldest_program), for those
    // who log in from now on; empty: any.
    void set_oldest_program(std::string version) { options_.oldest_program = std::move(version); }
    [[nodiscard]] const std::string& oldest_program() const noexcept { return options_.oldest_program; }
    // What a console's command line (console_command) runs: the server's
    // console commands; its answer goes back as console_reply.
    void set_console_commands(std::function<std::string(std::string_view line)> run) { console_commands_ = std::move(run); }
    // What a console's consist (console_place) does: put on the track.
    void set_console_place(std::function<std::string(const net::ConsolePlace&)> place) { console_place_ = std::move(place); }

    [[nodiscard]] std::vector<TrainSummary> trains() const;
    // A train's cars in its list's order, each by its file's name (no
    // folder, no extension): the window's menus name the couplings by them.
    [[nodiscard]] std::vector<std::string> car_names(std::uint32_t train) const;
    // The game's weather while it runs (openrts_weather to the openRTS
    // players and consoles; RTS's players keep their login's). The clock of
    // a dynamic one the server's.
    void set_weather(net::OpenrtsWeather weather);
    [[nodiscard]] const net::OpenrtsWeather& weather() const noexcept { return weather_; }
    // How hard the rain and snow fall and the wind near the ground
    // (openrts_weather_effects to the openRTS players and consoles, over
    // their own settings; RTS's players keep theirs). A change is logged.
    void set_weather_effects(net::OpenrtsWeatherEffects effects);
    [[nodiscard]] const net::OpenrtsWeatherEffects& weather_effects() const noexcept { return options_.weather_effects; }
    // Every train on the server's track as it stands (StandingTrain).
    [[nodiscard]] std::vector<StandingTrain> standing_trains() const;
    [[nodiscard]] std::vector<UserSummary> users() const;
    [[nodiscard]] std::uint32_t free_number() const; // the lowest train number not in use, from 101
    // Lines worth logging since the last call (logins, couplings, refusals).
    [[nodiscard]] std::vector<std::string> take_log();
    // A line into the log as the game's own (the window's journal, the
    // server's file: server_log.hpp).
    void log_line(std::string line);
    // Protocol v2 revision 3's mods' messages (net/v2/messages.hpp:
    // mod_event ... form_closed, docs/net-protocol-v2.md "Mods and forms"):
    // one to a player whose openRTS speaks revision 3 (false: he is not
    // connected or speaks an older one); those that come from such players
    // handed to `handler` (the session's mods and forms).
    bool send_mods_message(std::uint32_t user, std::uint32_t type, const net::Bytes& body);
    void set_mods_handler(std::function<void(std::uint32_t user, std::uint32_t type, net::ByteView body)> handler);
    // The dispatchers' consoles' own messages (protocol v2, the numbers 48
    // to 79: net/v2/signalling.hpp; signalling_host.hpp): one to a console
    // that speaks protocol v2 (false: it is not connected, or is not a
    // console); those that come from such consoles handed to `handler`.
    bool send_signalling_message(std::uint32_t user, std::uint32_t type, const net::Bytes& body);
    void set_signalling_handler(std::function<void(std::uint32_t user, std::uint32_t type, net::ByteView body)> handler);
    // The players' reports of wrong signals (net/v2/messages.hpp, SignalReport): with a handler, each player who
    // joins is told that they are taken; its answer goes to the one who asked. Set before the first player is in.
    void set_signal_reports(std::function<void(std::uint32_t user, const net::v2::SignalReport& report)> handler);
    bool answer_signal_report(std::uint32_t user, const net::v2::SignalAnswer& answer);
    // The selector's voice (net::VoiceFrame::selector, a console's talk with
    // the other dispatchers, not on the radio): `hears` names the users who
    // hear a console's microphone now, by the selector's model (the consoles'
    // room: the DNC's channel, a line of two neighbours). The server relays a
    // selector's frame to them alone; without it (no signalling line) to nobody.
    void set_selector_hears(std::function<std::vector<std::uint32_t>(std::uint32_t user)> hears);

    // One route system (--signalling-route; docs/native-signalling-implementation.md,
    // stage 1, its last part). With the route's interlocking running, the
    // server's own routes (the console's `route`, the map's, a train's hand
    // route 0x4619, a route without a train, the .rtsdb segments) are no
    // second set of locks beside it: each is a way on the track, and the
    // interlocking is asked for it (signalling/way.hpp): the routes of its
    // table along the way, and the switches no route covers. What the
    // interlocking has (the junctions bound to its switches, the units bound
    // to its signals) the server's route neither throws, holds nor opens; it
    // keeps the way itself: the distance left (0x4619), the current by the
    // route, the segments' order. What the interlocking has not (track
    // outside its graph) goes on as before. Without it set nothing changes.
    class RouteSystem {
    public:
        virtual ~RouteSystem() = default;
        [[nodiscard]] virtual bool owns_junction(std::uint32_t node) const = 0;
        [[nodiscard]] virtual bool owns_unit(std::uint32_t unit) const = 0;
        struct Answer {
            bool ok = false;     // it can be asked (set_way: it was)
            bool waits = false;  // some of it stands in the interlocking's queue
            // Refused as a train's way for a signal no train route leaves along it, and whole as a
            // shunting order (a way from a shunting signal): a segment of the route database, which
            // names no kind, is then laid so.
            bool as_shunting = false;
            std::uint8_t block = 0; // RoutePreview::block
            std::size_t routes = 0, switches = 0;
            std::string text;    // what was asked, or why not
        };
        // `way`: the train's id, or a route without a train's. `from_signal`: it begins at a signal.
        [[nodiscard]] virtual Answer look_way(std::uint32_t way, const simulation::RouteLeg& leg, RouteKind kind, bool from_signal) const = 0;
        // The switches ahead of a place as the routes standing there hold them (junction, branch), in
        // their order: the route the place lies in, then those set on from its end.
        [[nodiscard]] virtual std::vector<std::pair<std::uint32_t, std::uint32_t>> standing_ahead(const simulation::TrackLocation& from) const = 0;
        // Asked; what the way's earlier asking set and this one does not keep is cancelled.
        virtual Answer set_way(std::uint32_t way, const simulation::RouteLeg& leg, RouteKind kind, bool from_signal) = 0;
        // Given up: its routes not yet run are cancelled the interlocking's way (with its time delays).
        virtual void cancel_way(std::uint32_t way) = 0;
        // Run to its end: nothing is cancelled, the train's passing frees its routes.
        virtual void end_way(std::uint32_t way) = 0;
        // A junction's throw asked of the interlocking. Nothing: not its junction (thrown as before);
        // empty: asked, the game's junction follows when its switch has arrived; else why not.
        [[nodiscard]] virtual std::optional<std::string> throw_junction(std::uint32_t node, std::uint32_t branch) = 0;
        // Who asks the ways from now on, in words (RouteOrigin); empty: the server itself.
        virtual void set_origin(std::string) {}
        // The routes that stand and are no way's: a ДСП's from his console, the automation's, one whose
        // train has gone on. For the maps (free_routes), which know the server's ways alone.
        struct Standing {
            std::uint32_t id = 0;    // the interlocking's instance
            std::string label;       // the station, the route, who set it
            std::uint32_t train = 0; // the train on it, or whose way runs over it; 0: none yet
            RouteKind kind = RouteKind::train;
            simulation::RouteLeg leg; // what of it is still locked
        };
        [[nodiscard]] virtual std::vector<Standing> standing_routes() const { return {}; }
        // Whether the whole of a way stands set by train routes locked now, each still free for a train
        // coming to its signal (way.hpp, standing_over), and whose they are.
        struct Stands {
            bool on_line = false;            // the way is on the interlocking's track
            bool whole = false;
            bool consoles = false;           // one of them is no way's: a ДСП's from his console, the automation's
            std::vector<std::uint32_t> ways; // the ways that set the others or run over any
        };
        [[nodiscard]] virtual Stands stands_over(const simulation::RouteLeg&) const { return {}; }
        // One of them cancelled the interlocking's way. False: no such one, or its train has come onto it.
        virtual bool cancel_standing(std::uint32_t, std::string&) { return false; }
        // Whether a train may not be put on a stretch of track now (`node`, m along it): a section
        // under it is locked in a route, occupied, blocked or closed.
        struct Stretch {
            std::uint32_t node{};
            double low{}, high{};
            bool forward = true; // the train's front toward the node's end
        };
        [[nodiscard]] virtual bool track_taken(const std::vector<Stretch>&) const { return false; }
    };
    void set_route_system(RouteSystem* system) noexcept;
    // The level crossings the interlocking runs, each by its LevelCrItems (none:
    // not its to run), and their states as they are now (0 open, 1 closing,
    // 2 closed): the players of revision 7 are told both, a joiner all of them.
    void set_level_crossings(std::vector<std::vector<std::uint32_t>> items);
    void level_crossings_now(std::span<const std::uint8_t> states);
    // The codes in the rails under the trains' ends, where openRTS's signalling codes them, all of them as they
    // are now: the server's own trains take them, the players of revision 8 are told what changed, a joiner all.
    struct TrainRails {
        std::uint32_t train{};
        simulation::RailCodes codes;
    };
    void rail_codes_now(const std::vector<TrainRails>& trains);
    [[nodiscard]] simulation::RailCodes rail_codes(std::uint32_t train) const;
    [[nodiscard]] RouteSystem* route_system() const noexcept;
    // Who asks the routes set while it lives: a player from his map, a mod, the server's console.
    // The interlocking's consoles show it beside a route that waits in their queue («Поставил»).
    // Without one the server itself asks (its trains' ways, their segments as their time comes).
    class RouteOrigin {
    public:
        RouteOrigin(const GameServer& server, std::string who) : system_(server.route_system()) {
            if (system_) system_->set_origin(std::move(who));
        }
        ~RouteOrigin() {
            if (system_) system_->set_origin({});
        }
        RouteOrigin(const RouteOrigin&) = delete;
        RouteOrigin& operator=(const RouteOrigin&) = delete;

    private:
        RouteSystem* system_;
    };

private:
    // A route's leg held for `train`: its junctions free and thrown as it
    // needs, held until its rear has passed them, the signals along opened.
    bool hold_leg(std::uint32_t train, const simulation::RouteLeg& leg, bool from_rear, std::string& result, bool shunting = false,
                  bool invitation = false);
    // A route without a train held on its way: its number.
    std::optional<std::uint32_t> hold_free_leg(const simulation::RouteLeg& leg, RouteKind kind, std::string& result);
    // The train's route from its head to `to` by these branches of the junctions on the way (a segment's
    // own; one route system: the interlocking throws them, lay_route_to follows them as they stand).
    bool lay_route_along(std::uint32_t train, const simulation::TrackLocation& to, bool rear_first,
                         const std::vector<std::pair<std::uint32_t, std::uint32_t>>& branches, std::string& result);
    // «Ток по маршруту»: the route's pieces at a station of two kinds of
    // current onto its train's current, told to everyone (0x4645).
    void route_supply(std::uint32_t train, const simulation::RouteLeg& leg);
    // Its category by its number and cars again (not one set by hand),
    // told to everyone when it changed (couplings, cuts, a new number);
    // `tell` false: the caller sends its 0x4605 (set_number's).
    void recategorise(std::uint32_t train, bool tell = true);
    struct User;
    struct Train;
    struct Impl;
    // A login asked: RTS's (0x4600, a console's 0x4500) or protocol v2's
    // hello (`v2`, its revision agreed and its program).
    struct LoginAsk {
        std::u16string nick;
        bool console = false;
        std::u16string password;
        bool v2 = false;
        std::uint32_t revision = 0;
        std::string program;
    };
    void login(ConnectionId connection, const std::string& address, const LoginAsk& ask);
    // A package from a logged-in user or the login (received() then
    // publishes what it changed in the trains' structure).
    void handle_package(ConnectionId connection, std::uint16_t id, net::ByteView body, net::v2::Stamp stamp, std::uint64_t arrived_us,
                        bool datagram = false);
    // Lets a connection go at once (Transport::drop): its queue dropped, a
    // v2 user's bye with `reason` and `text` (an RTS user's `rts_code`,
    // 0 none) the last thing sent; what comes from it after is not read
    // (one journal line, not one a package: the event of 2026-12-19 had
    // 6 813 of a flood's).
    void let_go(ConnectionId connection, bool v2, net::v2::ByeReason reason, const std::string& text, std::uint16_t rts_code = 0);
    // The newest protocol v2 revision this server speaks (ServerOptions::newest_revision).
    [[nodiscard]] std::uint32_t newest_revision() const noexcept;
    // A train's sound values in one (protocol v2 revision 4, TrainSound)
    // from its driver: checked as the packages a car would be, kept, and
    // relayed within the looks' range as this message to a peer of revision
    // 4, as a sound_values package a car to an older one.
    void train_sound(User& user, const net::v2::TrainSound& sound, net::ByteView body);
    // A train's sound values to the players: `message` (a TrainSound) to
    // those of revision 4, `packages` (its cars' sound_values) to the rest;
    // `except` none of it; `ranged`: only within the looks' range of the
    // train (or who asked for its looks).
    void send_train_sound(const Train& t, const net::Bytes& message, const net::Bytes& packages, std::uint32_t except, bool ranged);
    // One writer per field (docs/net-protocol-v2.md item 2): why `user` may
    // not send this package about this train, empty when he may.
    [[nodiscard]] std::string writer_refusal(const User& user, std::uint16_t id, net::ByteView body) const;
    // Protocol v2's trains' structure: each train's cars against what was
    // last published, a new version and its train_structure to the v2
    // users where they changed, train_gone for the trains no more.
    void publish_structures();
    // The trains' cars given their destinations, the changes told to the
    // players (protocol v2, revision 5).
    void tend_destinations();
    // The open stores back to their usual level by themselves, and those
    // whose stock moved told to the players (protocol v2, revision 8).
    void tend_stores(double seconds);
    // The works run, and what changed of them told (protocol v2, revision 8).
    void tend_works(double seconds);
    void send_structure(const User& user, net::v2::TrainId train);
    void send_all_structures(const User& user);
    // 0x4619 to everyone, kept in the train's record for the snapshot.
    void send_route_left(std::uint32_t train, float left, bool rear_first);
    // The segments' step (0x46A348).
    void step_segments();
    // A segment's packages to the consoles: 0x450B, 0x450E, 0x450D.
    void send_segment(std::size_t index, std::uint16_t package);
    [[nodiscard]] net::RouteSegment segment_record(std::size_t index) const;
    // A coupling or a cut, a player's (`sender`, not sent back to them) or
    // the server's own (sender 0: to everyone). The cut's part is named to
    // its sender as `local_part` (0x4610).
    // `sims_coupled`: the server's own step coupled their simulations
    // already (two trains it runs met): the records and the players alone.
    // `asked`: the sender asked it of the server (protocol v2 revision 2,
    // CouplingAsk / CutAsk) and made nothing himself: he hears of it as
    // everyone does.
    bool couple_trains(std::uint32_t a, std::uint32_t b, std::uint8_t end_a, std::uint8_t end_b, std::uint32_t sender,
                       bool sims_coupled = false, bool asked = false);
    // `broke`: a coupler broke there (the server's step): the hoses torn,
    // the open pipe ends vent both parts, the couplers left closed.
    std::optional<std::uint32_t> cut_train(std::uint32_t train, std::uint32_t car, std::uint8_t side, std::uint32_t local_part,
                                           std::uint32_t sender, bool asked = false, bool broke = false);
    // Protocol v2 revision 2: a player's coupling or cut asked (step 3 of
    // docs/net-protocol-v2.md): checked, made and told to all, or refused
    // with why (StructureRefused).
    void coupling_asked(User& user, const net::v2::CouplingAsk& ask);
    void cut_asked(User& user, const net::v2::CutAsk& ask);
    void refuse_structure(const User& user, net::v2::MessageType asked, net::v2::TrainId train, net::v2::StructureRefusal reason,
                          const std::string& text);
    // Helpers (openRTS's own packages, to openRTS players only).
    void send_helper(const User& user, const net::HelperNote& note);
    // openrts_host_rights to one player: his own dispatcher powers (host or
    // assistant), or the rights as the server has them now.
    void send_host_rights(const User& user);
    // The cabs of the trains the server runs, to their helpers.
    void send_own_cabs();
    // Each TRAFFIC train nobody has, on the track, driven here (its run
    // kinematic, a TrafficDriver, its line as the consoles set it); one no
    // more such left standing where it is.
    void drive_traffic();
    // The dispatcher's approach bell (0x45DC): each train whose leading end
    // passed a signal into one of the two block sections before a station's
    // home signal, to the consoles (on the signals' step).
    void ring_approaches();
    // A TRAFFIC flag (0x4505, 0x4506, 0x4509: train, u8) to the consoles but
    // `except` (a console's user id, 0 none).
    void tell_traffic_flag(std::uint32_t train, std::uint16_t package, std::uint8_t value, std::uint32_t except);
    // The trains the server runs: their DLLs' states by car key; the cars
    // into the host (anew or regrouped) with states put back; a train's
    // state as a player's openRTS hands it over; the route's data for
    // their ALSN and КЛУБ.
    using DllStates = std::vector<std::pair<std::uint32_t, std::vector<std::uint8_t>>>;
    bool regroup_dlls(Train& t, const DllStates& states, bool fresh);
    // Its DLL host died (a DLL crashed it, or it hung and was killed): a new
    // host, its DLLs started anew on the running train (their state then is
    // lost), a journal line; at most dll_restarts_a_minute times a minute a
    // train, then it goes on without them (testers 2026-12-21).
    void restart_dlls(Train& t);
    static constexpr std::size_t dll_restarts_a_minute = 3;
    std::string own_state_text(Train& t);
    bool own_state_into(Train& t, DllStates& dlls);
    void make_route_data();
    // Their sounds, lights and cars (6c), as an owner's openRTS sends them.
    void send_own_looks();
    // Protocol v2 step 2 (item 4): the looks the server keeps of each train
    // (keep_look: a package of them as it goes out), served to a joiner with
    // the world and to one who asks (state_request) without asking the
    // train's owner, when they are whole; RTS-format packages, framed.
    void keep_look(Train& t, std::uint16_t id, net::ByteView body);
    [[nodiscard]] bool looks_whole(const Train& t) const;
    [[nodiscard]] std::vector<std::pair<std::uint16_t, net::Bytes>> kept_looks(const Train& t, const User& to) const;
    // The world for a joiner (0x4608 asked): RTS's packages, or for a
    // protocol v2 user of revision 3 one World message.
    void send_world(User& user);
    // `helper` asks or helps no more: he and the engineer are told. An
    // owner kept (`keep_owner`: away, or his train's openRTS away) stays
    // one of the train's owners.
    void end_helping(User& helper, net::HelperState why, bool keep_owner = false);
    // He owns no train with others any more (another given him to run).
    void give_shares_up(User& user);
    // A player's rights on a train (net::rights_*): all for its owners, else
    // what its owners gave him (docs/train-owners.md, stage 2).
    [[nodiscard]] std::uint8_t rights_on(const Train& t, const User& user) const;
    // The players connected (not the consoles).
    [[nodiscard]] std::uint32_t players_connected() const;
    // The answer to an openRTS player's hello: the storm, the Discord join
    // with the players and the places.
    [[nodiscard]] net::Bytes hello_answer() const;
    // He helps on `train` now: he and its engineer are told.
    void start_helping(User& helper, std::uint32_t train);
    // A helper's train gone or given to another: his help ends.
    void check_helpers();
    std::unique_ptr<Impl> impl_;
    // The positions by UDP offered to an openRTS player, the voice by it to
    // him and to a dispatcher's console (ServerOptions::udp_positions).
    void offer_udp(User& user);
    // A chat line to everyone who takes the chat, kept for those who come later.
    void chat_to_all(const net::ChatMessage& message);
    // A voice frame that came: what it brings of the talk, each frame once
    // (its own, and those it repeats that were lost), relayed.
    void voice_came(User& speaker, net::VoiceFrame frame);
    // A frame to one who hears it (net::send_voice): by UDP with the frames
    // before it while his gets through, else by TCP.
    void send_voice(const User& to, const net::VoiceFrame& frame, std::vector<net::VoiceRepeat> before);
    // A player's or dispatcher's voice frame to those who hear him.
    void relay_voice(User& speaker, net::VoiceFrame frame);
    // A console's frame on the selector to those in its talk (set_selector_hears).
    void relay_selector_voice(User& speaker, net::VoiceFrame frame);
    // How `listener` hears `speaker` (net/voice.hpp): by radio, or `aloud`
    // around him; a dispatcher within his radio zone alone, two players by
    // the distance between their places, a near one directly from the
    // speaker's place; none: not at all. The voice's rule, and the radio
    // call's. By radio on `channel` (2026-12-31) to those who hear that one:
    // the station radio's has a shorter reach and the dispatchers' zones of
    // its own, and two dispatchers hear each other on it where those meet.
    struct HowHeard {
        net::VoiceLevel level;
        std::uint32_t distance = net::voice_no_distance;
        std::optional<net::VoicePlace> place;
    };
    [[nodiscard]] std::optional<HowHeard> how_heard(const User& speaker, const User& listener, bool aloud,
                                                    net::RadioChannel channel = net::RadioChannel::train) const;
    // A radio call (protocol v2's radio_call, net/v2/messages.hpp) from
    // `caller`: to those who would hear his voice by radio, back to him with
    // how many it reached; one every net::v2::radio_call_interval s.
    void relay_radio_call(User& caller, net::ByteView body);
    // Every dispatcher's radio zone (net/voice.hpp) to the consoles, or to
    // one console (`to`).
    void send_radio_zones(const User* to = nullptr);
    [[nodiscard]] net::Bytes recording_notice() const;
    Transport& transport_;
    ServerOptions options_;
    net::OpenrtsWeather weather_;
    double weather_sent_ = -1.0; // when openrts_weather last went out (server clock)
    double time_{};
    float speed_ = 1.0f; // the clock's pace (set_clock)
    bool paused_ = false;
    std::function<std::string(std::string_view)> console_commands_;
    std::function<void(std::uint32_t, std::uint32_t, net::ByteView)> mods_handler_;
    std::function<void(std::uint32_t, std::uint32_t, net::ByteView)> signalling_handler_;
    std::function<void(std::uint32_t, const net::v2::SignalReport&)> signal_reports_;
    std::function<std::vector<std::uint32_t>(std::uint32_t)> selector_hears_;
    std::string command_by_;
    PacketDump* packet_dump_ = nullptr;
    std::function<std::string(const net::ConsolePlace&)> console_place_;
};

} // namespace openrts::server

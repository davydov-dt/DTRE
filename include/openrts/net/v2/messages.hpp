// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <openrts/net/v2/codec.hpp>
#include <openrts/net/v2/ids.hpp>
#include <openrts/net/voice.hpp>

// Protocol v2's messages (docs/net.md, "Protocol v2"; the plan in
// docs/net-protocol-v2.md). Step 1 has the session (hello, welcome, refuse,
// bye, ping, pong), the legacy envelope that carries the packages not yet
// moved to messages of their own, and the trains' structure with its
// version. Field numbers are for good: a field is added under a new number,
// never renumbered or reused.
namespace openrts::net::v2 {

// The protocol revisions this build speaks: the hello offers the range, the
// server takes the newest both speak or refuses with its own range.
// Revision 2 (2026-12-14, step 3 of docs/net-protocol-v2.md): couplings and
// cuts are asked of the server (CouplingAsk, CutAsk), the clients no longer
// make them on their own.
// Revision 3 (2026-12-18, step 2): a joiner takes the world as one message
// (World) with the trains' structures and looks the server keeps; the
// motion carries the server's time (clock.hpp). The same unreleased
// revision carries the script mods' messages (docs/mods-api.md, stage 3):
// their net events, the server's mods' client parts the players download,
// and forms (a document with a data model the server opens at a player).
// Revision 4 (2026-12-20, after the event of 2026-12-19): a train's sound
// values for all its cars in one message (TrainSound) instead of a package
// a car every 200 ms; the server converts it for peers of an older revision.
// The same unreleased revision (2026-12-21): a player in a train told by
// his place in its car (PlayerPlace), the others drawing him on their own
// copy of the car; to an older peer nothing (the world place as before).
// Revision 5 (2026-12-25): a consist put on the track by its cars
// (console_place, 0x45F3) carries each car's loads after its notes; a server
// of an older revision takes nothing after them, so the client sends them
// only to one that agreed on revision 5. The same unreleased revision: where
// the cars go to be loaded and unloaded (CarDestinations); an older client is
// not told it, and a message it does not know it leaves. And
// what the server said again and again made smaller (the event of
// 2026-12-19 by its packet dumps: a quarter of what it sent was the other
// players' places, 84 of their 134 bytes the name each time; 8 % the
// switches told round and round, a package each): the switches told again
// go several in one message (Junctions), another player's place without
// his name once he was told it (PlayerAt); the client's connection hands
// both on as the packages they stand for, an older peer gets those.
// Revision 6 (2026-12-27): the voice at a poor link (net/voice.hpp): a frame
// has its talk's number and by UDP the two frames before it again, and a
// dispatcher's console has its voice by UDP too; an older peer gets the
// voice as before.
// Revision 7 (2026-12-28): the level crossings the interlocking closes and
// opens (LevelCrossings), for the gates and lights a player sees; an older
// client is not told them and closes them by its own rule, as before.
// Revision 8 (2026-12-30): a driver hands his speed recorder's tape in for
// decoding (TapePart, TapeAnswer; docs/tape.md): an older server is sent
// none. And how full the route's open stores are (Stores; docs/cargo.md): an
// older client shows none of them. And what the route's works have in stock
// (Works): an older client loads there without end, as anywhere. And a wrong
// signal said by a player (SignalReport, SignalAnswer): sent only to a server
// that has said it takes them. And the code in the rails under a train's ends where
// openRTS codes them by sections (RailCodes): an older client's cab goes on
// reading the signals' heads, which it has in every case. And whether a
// player has a body, how it stands and where (PlayerBody): their figure is
// drawn from it; an older peer is sent none and draws names alone, and a
// player of an older one has a name alone.
// And the station radio's channel beside the train radio's (net/voice.hpp, RadioChannel): a
// client says which it hears (RadioChannels), a talk and a radio call go on
// one of them; an older peer has the train radio's alone, as before.
inline constexpr std::uint32_t revision = 8;
inline constexpr std::uint32_t oldest_revision = 1;
// The revision from which the server alone couples and cuts trains.
inline constexpr std::uint32_t structure_by_server_revision = 2;
// The revision from which the world comes as one World message.
inline constexpr std::uint32_t world_revision = 3;
// The revision from which the mods' events, the mods' client parts and forms cross.
inline constexpr std::uint32_t mods_revision = 3;
// The revision from which a train's sound values cross as one TrainSound.
inline constexpr std::uint32_t train_sound_revision = 4;
// The revision from which a player's place in a train's car crosses (PlayerPlace).
inline constexpr std::uint32_t player_place_revision = 4;
// The revision from which console_place carries its cars' loads (net/play.hpp).
inline constexpr std::uint32_t place_loads_revision = 5;
// The revision from which the cars' destinations are told (CarDestinations).
inline constexpr std::uint32_t car_destinations_revision = 5;
// The revision from which the switches told again cross several in one
// (Junctions) and another player's place without his name (PlayerAt).
inline constexpr std::uint32_t compact_revision = 5;
// The revision from which a voice frame has its talk's number and, by UDP,
// the frames before it again, and a dispatcher's console is offered UDP for
// its voice (net/voice.hpp).
inline constexpr std::uint32_t voice_repeats_revision = 6;
// The revision from which the level crossings' states are told (LevelCrossings).
inline constexpr std::uint32_t level_crossings_revision = 7;
// The revision from which a tape is handed in for decoding (TapePart).
inline constexpr std::uint32_t tapes_revision = 8;
// The revision from which the open stores' stocks are told (Stores).
inline constexpr std::uint32_t stores_revision = 8;
// The revision from which the works and their stocks are told (Works).
inline constexpr std::uint32_t works_revision = 8;
// The revision from which a player reports a wrong signal (SignalReport).
inline constexpr std::uint32_t signal_reports_revision = 8;
// The revision from which the codes in the rails are told (RailCodes).
inline constexpr std::uint32_t rail_codes_revision = 8;
// The revision from which a player's figure is told (PlayerBody).
inline constexpr std::uint32_t player_body_revision = 8;
// How far from a player others' figures are told them, m (farther a person is a few pixels).
inline constexpr double player_body_reach = 2000.0;
// The revision from which there is the station radio's channel (RadioChannels).
inline constexpr std::uint32_t station_channel_revision = 8;

enum class MessageType : std::uint32_t {
    hello = 1,   // client -> server, first
    welcome = 2, // server -> client: taken in
    refuse = 3,  // server -> client: not taken in, why; then the end
    bye = 4,     // either way: the end, why (kicked, the server stops, …)
    ping = 5,    // either way, every 2 s
    pong = 6,
    legacy = 7, // an RTS-format package (net/packages.hpp) in an envelope
    train_structure = 16, // server -> clients: a train's cars, with a version
    train_gone = 17,      // server -> clients: a train is no more
    structure_digest = 18, // server -> clients: every train's version, every 5 s
    structure_ask = 19,    // client -> server: send these trains' structure again
    radio_call = 20,       // both ways: a call on the radio (RadioCall)
    coupling_ask = 21,     // client -> server: our train met another, couple them (revision 2)
    cut_ask = 22,          // client -> server: cut our train there (revision 2)
    structure_refused = 23, // server -> client: a coupling or cut asked and not made, why
    world = 24,             // server -> client: the whole world for a joiner, one cut (revision 3)
    // Revision 3, the script mods (docs/mods-api.md §6.8, §6.10, §1.4):
    mod_event = 25,         // both ways: a mod's net event, in the ordered stream
    mod_event_latest = 26,  // both ways: an unreliable one: the latest of its name wins, older ones may be dropped
    mod_list = 27,          // server -> client: the server's mods' client parts, each a bundle with its hash
    mod_ask = 28,           // client -> server: a piece of a bundle
    mod_part = 29,          // server -> client: that piece
    form_open = 30,         // server -> client: a form (a document and its data model) opened at the player
    form_model = 31,        // server -> client: members of its data model changed
    form_close = 32,        // server -> client: the form closed
    form_event = 33,        // client -> server: the player's button in a form, with its fields
    form_closed = 34,       // client -> server: the player closed the form
    // The world's objects of the server's mods (docs/mods-api.md §6.3,
    // stage 4): each player's share, their changes since he was last sent
    // them, the whole of those new to him, those gone. Its body is the mods'
    // host's own (a JSON5 text, mods/src/object_modules.cpp), as a mod
    // event's is.
    world_objects = 35,     // server -> client
    // Revision 4: a train's exterior sound values, every car in one message.
    train_sound = 36,       // both ways
    // Revision 4: a player's place in the car of a train he rides in.
    player_place = 37,      // both ways
    // Revision 5: the switches as the server has them, several in one.
    junctions = 38,         // server -> client
    // Revision 5: another player's place, his name left out.
    player_at = 39,         // server -> client
    // Revision 5: where the cars go to be loaded and unloaded.
    car_destinations = 40,  // server -> client
    // Revision 7: the level crossings the interlocking closes and opens.
    level_crossings = 41,   // server -> client
    // Revision 8: a speed recorder's tape handed in for decoding.
    tape_part = 42,         // client -> server: a piece of it
    tape_answer = 43,       // server -> client: go on, taken, decoded, refused
    // Revision 8: how full the open stores are.
    stores = 44,            // server -> client
    // Revision 8: the works of the route and what each has in stock.
    works = 45,             // server -> client
    // Revision 8: a signal that shows a wrong light, said by a player.
    signal_report = 46,     // client -> server
    signal_answer = 47,     // server -> client: such reports are taken here; one was written down, or not
    // (48 to 79: the interlocking's with the consoles, net/v2/signalling.hpp.)
    // Revision 8: the codes in the rails under the trains' ends.
    rail_codes = 80,        // server -> client
    // Revision 8: how a player's figure stands and where.
    player_body = 81,       // both ways
    // Revision 8: which of the radio's channels the client hears.
    radio_channels = 82,    // client -> server
};

[[nodiscard]] std::string_view message_name(std::uint32_t type) noexcept;

enum class Role : std::uint8_t { player = 0, console = 1 };

struct Hello {
    std::uint32_t oldest = oldest_revision;
    std::uint32_t newest = revision;
    std::string program; // "openRTS 0.72.0": for the journal and the server's check (older_program)
    std::string nick;    // UTF-8, 1 to 15 characters
    Role role = Role::player;
    std::string password; // a dispatcher console from another computer
    std::vector<std::string> features;
};

struct Welcome {
    std::uint32_t revision = v2::revision;
    std::string program;
    std::uint64_t user{};      // the server's number for this user
    std::string route;         // the route id, lower case
    std::string description;   // route title, "Сценарий: …", "Сезон: …"
    std::uint8_t season{};
    std::uint8_t weather{};
    std::array<std::uint32_t, 4> counts{}; // junctions, signals, substations, sections
    std::uint64_t largest_frame = 0;       // the largest frame the server takes
    // After how long without a word from the client the server closes its
    // connection (ms; 0: not said, a server before 2026-12-20): the client
    // waits at least as long before it gives the server up.
    std::uint32_t silence_ms = 0;
};

enum class RefuseReason : std::uint32_t {
    other = 0,
    revision = 1,       // no revision in common
    not_a_hello = 2,    // the first message was not a hello
    bad_nick = 3,       // empty or longer than 15 characters
    nick_busy = 4,
    not_admitted = 5,   // the server takes no new players
    full = 6,           // all places taken
    wrong_password = 7, // a dispatcher console's password
    consoles_off = 8,   // the server takes no consoles
    not_a_dispatcher = 9,
    broken = 10,        // a message that does not read
};

struct Refuse {
    RefuseReason reason = RefuseReason::other;
    std::string text; // the server's words for its journal
    std::uint32_t oldest = 0, newest = 0; // the server's revisions
    // The openRTS version the server asks for ("0.80.0"), with the reason
    // `revision`: the program is older, whatever revisions it speaks. An
    // openRTS that does not know the field says "another version" (2026-12-27).
    std::string needs;
};

// Whether a hello's program is an openRTS older than `version` ("0.80.0"): by the number in its name
// ("openRTS 0.79.0 (nightly f1a6b90)", "openrts-arm 0.79.0"). An openRTS that names none is taken
// for 0.79.0, the last whose АРМ did not. Another's program is never older.
[[nodiscard]] bool older_program(std::string_view program, std::string_view version);

enum class ByeReason : std::uint32_t {
    other = 0,
    kicked = 1,
    flooding = 2,
    server_stops = 3,
    taken_over = 4, // the same nick logged in again elsewhere
    timed_out = 5,  // nothing heard for too long
    broken = 6,     // a message that does not read
};

struct Bye {
    ByeReason reason = ByeReason::other;
    std::string text;
};

// The sender's steady clock in microseconds; the pong sends it back with the
// answering side's own, so each side has the round trip (and step 2 the
// clock's offset).
struct Ping {
    std::uint64_t sequence{};
    std::uint64_t sent_us{};
};

struct Pong {
    std::uint64_t sequence{};
    std::uint64_t sent_us{};
    std::uint64_t answered_us{};
};

// A per-car package's stamp (2026-12-14): the train it is about and the
// structure version of it whose cars the sender wrote it for (its cars as
// the sender had them matched that version's). Version 0: no stamp.
struct Stamp {
    std::uint32_t train{};
    std::uint64_t version{};
};

// An RTS-format package (u16 id, its body as net/play.hpp writes it), with
// a stamp when it addresses cars of a train (fields 3 and 4, skipped by
// older peers): a server drops one whose train's cars changed since
// (net.md, "Stamped per-car packages").
struct Legacy {
    std::uint16_t id{};
    ByteView body;
    Stamp stamp;
};

// A train's cars as the server has them, front first. The version grows by
// one at each change of the train's structure (a coupling, a cut, a car
// turned, cars added or taken off) and is never given twice to one train.
// `uid` is the car's RTS uid, while RTS-format packages address cars by it.
struct StructureCar {
    CarId id = CarId::none;
    std::uint32_t uid{};
    bool flipped = false;
};

struct TrainStructure {
    TrainId train = TrainId::none;
    std::uint64_t version{};
    std::vector<StructureCar> cars;
};

struct TrainGone {
    TrainId train = TrainId::none;
    std::uint64_t version{}; // its last
};

struct StructureDigest {
    std::vector<TrainId> trains;
    std::vector<std::uint64_t> versions; // by train
};

struct StructureAsk {
    std::vector<TrainId> trains;
};

// A call on the train radio (2026-12-13; docs/net.md, "The radio call"): an
// action of its own, not a sound at each talk (testers: a call tone at every
// key press would fill the air with beeps). The client sends it bare; the
// server fills in who calls and from which train, sends it to those who
// would hear his voice (the voice's rules: a dispatcher's radio zone, the
// players' distance; net/voice.hpp) with how they hear it, and back to the
// caller with `echo` and how many it reached. It goes on the channel its
// caller chose, to those who hear that one (2026-12-31: the station radio's
// beside the train radio's; before it, and to a server of an older revision,
// the train radio's alone; a server drops a channel it does not know). The
// addressee is for the train radio's fuller model (a call to one
// dispatcher): a call to one nick goes to him alone.
using net::RadioChannel;

struct RadioCall {
    std::uint64_t caller{};  // the server's user id (none from a client)
    std::string nick;        // the caller's (the server's)
    bool dispatcher = false; // the caller is a dispatcher's console
    std::uint32_t train{};   // the server's train the caller is in, 0 none
    std::uint32_t number{};  // its number as the players know it, 0 none
    std::string train_name;  // its name, when it has one
    RadioChannel channel = RadioChannel::train;
    std::string to;          // one addressee's nick; empty: everyone within reach
    // How this listener hears it (the server's, as the voice: 0..1), and the
    // caller's distance from him (m; 0xFFFFFFFF none: a dispatcher, unknown).
    float gain = 1.0f;
    float signal = 1.0f;
    std::uint32_t distance = 0xFFFFFFFFu;
    bool echo = false;       // the caller's own call back to him
    std::uint32_t heard{};   // with `echo`: how many it reached
};

// Revision 8: the radio's channels the client hears now (net/voice.hpp,
// radio_channel_bit): a driver the one they are on, or both, a dispatcher's
// console those switched on. Said when it changes; till it is said, the
// train radio's alone. The server sends nobody a talk of another channel
// (so the talks heard at once, net::voice_channels, are of those heard), and
// a radio call's count is of those it did reach.
struct RadioChannels {
    std::uint32_t heard = radio_channel_bit(RadioChannel::train);
};

// Revision 2: a train's structure is the server's alone (step 3 of
// docs/net-protocol-v2.md, "State ownership" 5). A client whose train meets
// another one it would couple to holds it at the buffers and asks
// (CouplingAsk); a player's cut is asked too (CutAsk). The server checks the
// asker may, that the trains are as he saw them (their structure versions)
// and that their ends are close, makes it and tells everyone, the asker
// too, as before (the couple / uncouple packages, then the new structures);
// or it answers StructureRefused. A coupler that breaks is no ask: the
// train's owner's simulation broke it, and it tells the cut as it did.
struct CouplingAsk {
    TrainId train = TrainId::none; // the asker's
    TrainId other = TrainId::none; // the train it met
    bool front = false;            // the asker's end that met: its front
    bool other_front = false;      // the other's end that met: its front
    std::uint64_t version{};       // the structures the asker saw (0: not known)
    std::uint64_t other_version{};
};

struct CutAsk {
    TrainId train = TrainId::none;
    std::uint32_t car{};      // cut before this car (1 .. cars - 1), front first
    bool front_part = false;  // the part that leaves (a train of its own): the cars before the cut, else those from it
    bool close_cocks = false; // the end cocks at the cut closed first (Train::uncouple)
    bool keep_open = false;   // the couplers held open till the parts are apart
    std::uint64_t version{};  // the structure the asker saw (0: not known)
};

enum class StructureRefusal : std::uint32_t {
    other = 0,
    not_yours = 1, // the asker neither owns the train nor is of its crew
    no_train = 2,  // a train named is not (any more)
    changed = 3,   // a train's cars changed since the asker saw them
    too_far = 4,   // the ends are not close on the server's track
    same = 5,      // the train met itself, or they are one train already
    no_cut = 6,    // no coupling there (the first car, past the last)
    moving = 7,    // the train is moving: stop it to uncouple
};

struct StructureRefused {
    MessageType asked = MessageType::coupling_ask; // which ask
    TrainId train = TrainId::none;                 // the asker's train
    StructureRefusal reason = StructureRefusal::other;
    std::string text; // the server's words
};

// A caller's calls: one every radio_call_interval s at most, the server
// drops the rest; the client offers the next one a second later still
// (RTS's call tone is 4.3 s long).
inline constexpr double radio_call_interval = 4.0;

// Revision 3 (step 2 of docs/net-protocol-v2.md, item 4): the world for a
// joiner, cut at one moment of the server's and sent as one message, so
// nothing changes between its parts: what the startup snapshot's packages
// held (from the empty 0x4600 to 0x4608, then the weather, the clock and a
// console's signals and segments), every train's structure with its
// version, and the trains' looks the server keeps (each car's whole view,
// pantographs and engine, sound values and state; the passenger doors).
// The looks come from the server, never by asking each train's owner.
// The client's connection hands the parts on as if they had come one by
// one: the packages, the structures, then the looks.
struct World {
    std::uint64_t server_us{};             // the server's clock at the cut (clock.hpp)
    std::vector<Legacy> packages;          // in order
    std::vector<TrainStructure> structures;
    std::vector<Legacy> looks;
};

// Revision 3: a script mod's net event (docs/mods-api.md §6.8). `name` is
// "<mod id>/<event>"; `body` its values as the mods pack them
// (mods/src/net_storage.cpp: tagged, handles as their kind and id). The
// server takes a client's as that player's and checks it (MaxSize,
// MaxRate) before a handler sees it. Sent as mod_event (reliable, in the
// stream's order) or mod_event_latest (unreliable: the latest of a name
// wins; a receiver given several in one batch hands on the last).
struct ModEvent {
    std::string name;
    std::string body;
};

// The server's mods' client parts (docs/mods-api.md §1.4): each mod's
// files a player needs (all but its server/ and the content folders) as one
// bundle, named by its hash. A player keeps bundles by hash and asks only
// for those he lacks; the list comes again when a mod is reloaded with
// other files.
struct ModListEntry {
    std::string id;
    std::string version;
    std::string name;
    std::string hash;      // the bundle's xxh3-128, 32 hex digits
    std::uint64_t size{};  // the bundle's bytes
};

struct ModList {
    std::vector<ModListEntry> mods; // in the server's load order
};

// A piece of a bundle from `offset`: the server answers each ask with one
// piece of at most mod_part_most bytes (the client keeps a few asks out).
struct ModAsk {
    std::string id;
    std::string hash;
    std::uint64_t offset{};
};

inline constexpr std::size_t mod_part_most = 64u << 10;

struct ModPart {
    std::string id;
    std::string hash;
    std::uint64_t offset{};
    std::uint64_t total{};  // the bundle's bytes
    std::string data;
    std::string error;      // not sent, why (the mod changed since the list: ask the new list's)
};

// A form (docs/mods-api.md §6.10): a document in RML with a data model the
// server opens at a player: a server mod's (ui.ShowTo) or the server's own
// (a dispatcher's blank later, docs/native-signalling-implementation.md,
// "Forms"). The document's text comes with it; `mod` and `source` say
// where its links (style sheets, pictures) are read from at the player: a
// server mod's downloaded files, or none (the server's own: self-contained).
// Its model is a JSON5 object, its members bound by name in the document.
struct FormOpen {
    std::uint64_t form{};       // the server's number for it, never given twice in a session
    std::string mod;            // the server mod whose files its links read ("" none)
    std::string source;         // the document's path in that mod ("client/ui/panel.rml")
    std::string title;
    std::string document;       // RML
    std::string model;          // a JSON5 object
    bool closable = true;       // the player may close it himself (else only its own buttons close it, through the server)
    std::uint32_t width{}, height{}; // its size in pixels; 0: the player's default
};

// Members of its model changed: a JSON5 object of those members, each
// replacing the one of that name.
struct FormModel {
    std::uint64_t form{};
    std::string model;
};

struct FormClose {
    std::uint64_t form{};
};

// A button of the form pressed (data-event-click="name(value)"): its name,
// its value and the form's fields (inputs, selects, text areas) by name.
struct FormEvent {
    std::uint64_t form{};
    std::string name;
    std::string value;
    std::vector<std::pair<std::string, std::string>> values;
};

struct FormClosed {
    std::uint64_t form{};
};

// Revision 4 (2026-12-20): a train's exterior sound values (RTS's 0x463D,
// net/play.hpp SoundValues) for all its cars at once, instead of a package
// a car every 200 ms (the event of 2026-12-19: 200 to 240 packages a second
// from each driver, almost all of them sound). The driver's client sends it
// with the structure version its cars match (the stamp); the server keeps
// each car's values and relays it within 3 km as it does the packages: as
// this message to a peer of revision 4, as a package a car to an older one.
// A client of revision 4 hands its cars on as packages (receive()).
struct CarSound {
    std::uint32_t car{};          // its place in the train, front first
    std::uint16_t slot = 3;       // RTS's sound slot (3: the exterior)
    std::array<float, 8> vars{};  // Var1..8
    float travelled{};            // m
    float volume = 1.0f;
};

struct TrainSound {
    std::uint32_t train{};
    std::uint64_t version{}; // the structure version its cars were written for (0: no stamp)
    std::vector<CarSound> cars;
};

// A player riding in a train (a cab or a car, seated, standing or on its
// outside) told by his car, not by his place in the world (revision 4,
// testers 2026-12-21: placed by the world place 4 times a second, people
// in a moving train lagged behind it and jumped, the train itself drawn
// smoothly). The client sends it with each player_pos (which stays: the
// server's map, the relays' 3 km, older peers); train 0: in no train (on
// foot, the free camera), sent once after riding. The server fills in
// the user and relays it to the players of revision 4; they draw him on
// their own drawn car every frame, by the world place when they lack the
// car.
struct PlayerPlace {
    std::uint32_t user{};  // the server's, who (a client's own: absent)
    std::uint32_t train{}; // the server's train, 0 none
    std::uint32_t car{};   // its index in the train (the server's order)
    float x{}, y{}, z{};   // the eye in the car's shape space (m: x right, y up, z its front)
    float heading{};       // where he faces in it (rad about its up axis, 0 its +z)
};

// A player's figure (revision 8, 2026-12-31): whether they have one, how it
// stands and where. PlayerPosition is the camera's place, which may be the
// free camera's, high over the station: a figure drawn by it would hang in
// the air. The client says it with its player_pos, at once when the figure
// comes or goes, every 5 s while it stays; the server fills in the user and
// hands it to the players of revision 8 within player_body_reach (its end,
// `none`, to all of them).
struct PlayerBody {
    enum class Stance : std::uint8_t {
        none = 0,     // no figure: the free camera, an outside view of nobody's
        standing = 1, // or walking: which, the receiver sees by its moves
        seated = 2,
    };
    std::uint32_t user{};  // the server's, who (a client's own: absent)
    Stance stance = Stance::none;
    std::uint32_t train{}; // the server's train they are in or on, 0 on the ground
    std::uint32_t car{};   // its index in the train (the server's order)
    // On the ground: the tile; the place is in it (as formats::RoutePosition).
    std::int32_t tile_x{}, tile_z{};
    // Standing: what is under the feet; seated: the seat. In a car: in its
    // shape's space (m: x right, y up, z its front).
    float x{}, y{}, z{};
    float heading{}; // where the figure faces there (rad about the up axis, 0 +z)
};

// Where the cars go to be worked next (docs/cargo.md, "Destinations";
// revision 5): the server's choice, or the host's and the dispatchers'. The
// whole of it to a joiner after the world, with the route's places by
// number; then the cars whose destination changed. A car is told by its
// lasting number, so it keeps its own through couplings and cuts; one never
// told goes nowhere.
struct WorkPlace {
    std::uint32_t id{};  // CarDestination::place
    std::string name;    // «Краснодар-2»
    std::string tracks;  // «18», «1–4»; empty: no number
    std::string purpose; // «выгр. зерна», as the route's label says; empty: none
};

struct CarDestination {
    CarId car{};
    std::uint8_t action{}; // 0 nowhere, 1 to be loaded, 2 to be unloaded, 3 off the map
    bool by_hand = false;  // with 0: left out by the host or a dispatcher
    std::uint32_t place{}; // 0 none
};

struct CarDestinations {
    bool whole = false; // all of it: forget what was told before
    std::vector<WorkPlace> places; // with `whole`
    std::vector<CarDestination> cars;
};

// The level crossings the server's interlocking runs (revision 7): to a
// joiner all of them, then those that changed. A crossing is known by its
// items of the track database, which its world objects name; one not among
// them the client closes by its own rule.
struct LevelCrossingAt {
    std::uint32_t id{};
    std::uint8_t state{};             // 0 open, 1 closing: its lights flash, 2 closed
    std::vector<std::uint32_t> items; // with `whole`: its LevelCrItems
};

struct LevelCrossings {
    bool whole = false; // all of them: forget what was told before
    std::vector<LevelCrossingAt> crossings;
};

// The codes in the rails (АЛСН) where openRTS's signalling codes them by
// sections (docs/net.md, "The codes in the rails"): of a train's front end
// and its rear one, each facing away from it. A train not told of, or told of
// again with neither end given: its cab reads the signals ahead, as before.
struct RailCodeAt {
    bool given = false;
    std::uint8_t code = 0;    // 0 none, 1 КЖ, 2 Ж, 3 З
    std::int32_t border = -1; // m to where the block ends without a mast; -1: at a mast, or not known
    friend bool operator==(const RailCodeAt&, const RailCodeAt&) = default;
};

struct TrainRailCodes {
    TrainId train{};
    RailCodeAt front, rear;
};

struct RailCodes {
    bool whole = false; // all of them: forget what was told before
    std::vector<TrainRailCodes> trains;
};

// The route's open stores (docs/cargo.md, "Open stores"), each by its
// transfer in the world files, and how full it is, in thousandths.
struct StoreAt {
    std::int32_t tile_x{}, tile_z{};
    std::uint32_t uid{};
    std::uint32_t share{}; // 0..1000
};

struct Stores {
    bool whole = false; // all of them: forget what was told before
    std::vector<StoreAt> stores;
};

// The route's works (docs/cargo.md, "Works"): all of them as
// industry::WorksStocks::whole writes them (forget what was told before), or
// what some of their stocks are now.
struct WorksStock {
    std::uint32_t works{}, cargo{}; // their places in the whole's lists
    std::uint64_t mass{};           // kg
};

struct Works {
    std::optional<std::string> whole;
    std::vector<WorksStock> stocks;
};

// A speed recorder's tape handed in for decoding (docs/tape.md, "Handed in
// for decoding"; revision 8): the zip of the tape and its journal
// (tape/archive.hpp) in pieces, one at a time, the next when the server has
// answered with where to go on from, so the train's own messages and the
// voice are never behind it.
inline constexpr std::size_t tape_part_most = 32u << 10;
struct TapePart {
    std::uint32_t tape{};   // the client's number for it, from 1, never given twice in a connection
    std::uint64_t total{};  // the zip's bytes
    std::uint64_t offset{};
    std::string data;       // tape_part_most at most
};

struct TapeAnswer {
    enum class State : std::uint8_t {
        go_on = 0,   // the pieces up to `next` are there
        taken = 1,   // all of it is; being decoded
        decoded = 2, // `text`: what was found (tape/report.hpp, report_text)
        refused = 3, // `text`: why; nothing of it is kept
    };
    std::uint32_t tape{};
    State state = State::go_on;
    std::uint64_t next{};
    std::string text;
};

// A signal that shows a wrong light (docs/server.md, "A wrong signal
// reported"): where the player saw it, by its item of the track database, his
// words, and what he expected there (an aspect's key of the interlocking's,
// signalling/case_file.hpp; empty: not said).
struct SignalReport {
    std::uint32_t item{};
    std::string words;
    std::string expected;
};
struct SignalAnswer {
    enum class State : std::uint8_t {
        open = 0,    // such reports are taken on this server: said as the player joins
        taken = 1,   // written down; `text`: which signal
        refused = 2, // `text`: why not
    };
    State state = State::open;
    std::string text;
};

// The switches as the server has them, several in one (revision 5): what
// it tells again round and round (40 every 0.25 s, so a client that missed
// one or moved one itself has it back within seconds), until then a
// `junction` package (0x460A) each. A client's connection hands them on as
// those packages (receive()).
struct JunctionAt {
    std::uint32_t index{};  // the TDB node less one, as 0x460A has it
    std::uint32_t branch{}; // the branch selected
    std::uint8_t lock{};
    bool operator==(const JunctionAt&) const = default;
};

struct Junctions {
    std::vector<JunctionAt> junctions;
};

// Another player's place (the relayed `player_pos`, 0x462D) without his
// name (revision 5): the server sends a player the whole package the first
// time it tells him of that player (and whenever it tells an older peer),
// this after it. The place is the package's 40 bytes after the user (the
// train he is in, the camera's tile, place and view, as the client sent
// them); the client's connection puts the name it has from the package
// back and hands it on as that package (receive()), one whose name it
// never had dropped.
inline constexpr std::size_t player_at_bytes = 40;
struct PlayerAt {
    std::uint32_t user{};
    std::array<std::uint8_t, player_at_bytes> place{};
};

[[nodiscard]] Bytes encode(const Hello& m);
[[nodiscard]] Bytes encode(const Welcome& m);
[[nodiscard]] Bytes encode(const Refuse& m);
[[nodiscard]] Bytes encode(const Bye& m);
[[nodiscard]] Bytes encode(const Ping& m);
[[nodiscard]] Bytes encode(const Pong& m);
[[nodiscard]] Bytes encode(const Legacy& m);
[[nodiscard]] Bytes encode(const TrainStructure& m);
[[nodiscard]] Bytes encode(const TrainGone& m);
[[nodiscard]] Bytes encode(const StructureDigest& m);
[[nodiscard]] Bytes encode(const StructureAsk& m);
[[nodiscard]] Bytes encode(const RadioCall& m);
[[nodiscard]] Bytes encode(const RadioChannels& m);
[[nodiscard]] Bytes encode(const CouplingAsk& m);
[[nodiscard]] Bytes encode(const CutAsk& m);
[[nodiscard]] Bytes encode(const StructureRefused& m);
[[nodiscard]] Bytes encode(const World& m);
[[nodiscard]] Bytes encode(const ModEvent& m);
[[nodiscard]] Bytes encode(const ModList& m);
[[nodiscard]] Bytes encode(const ModAsk& m);
[[nodiscard]] Bytes encode(const ModPart& m);
[[nodiscard]] Bytes encode(const FormOpen& m);
[[nodiscard]] Bytes encode(const FormModel& m);
[[nodiscard]] Bytes encode(const FormClose& m);
[[nodiscard]] Bytes encode(const FormEvent& m);
[[nodiscard]] Bytes encode(const FormClosed& m);
[[nodiscard]] Bytes encode(const TrainSound& m);
[[nodiscard]] Bytes encode(const PlayerPlace& m);
[[nodiscard]] Bytes encode(const PlayerBody& m);
[[nodiscard]] Bytes encode(const CarDestinations& m);
[[nodiscard]] Bytes encode(const LevelCrossings& m);
[[nodiscard]] Bytes encode(const RailCodes& m);
[[nodiscard]] Bytes encode(const Stores& m);
[[nodiscard]] Bytes encode(const SignalReport& m);
[[nodiscard]] Bytes encode(const SignalAnswer& m);
[[nodiscard]] Bytes encode(const Works& m);
[[nodiscard]] Bytes encode(const TapePart& m);
[[nodiscard]] Bytes encode(const TapeAnswer& m);
[[nodiscard]] Bytes encode(const Junctions& m);
[[nodiscard]] Bytes encode(const PlayerAt& m);

[[nodiscard]] std::optional<Hello> decode_hello(ByteView body);
[[nodiscard]] std::optional<Welcome> decode_welcome(ByteView body);
[[nodiscard]] std::optional<Refuse> decode_refuse(ByteView body);
[[nodiscard]] std::optional<Bye> decode_bye(ByteView body);
[[nodiscard]] std::optional<Ping> decode_ping(ByteView body);
[[nodiscard]] std::optional<Pong> decode_pong(ByteView body);
[[nodiscard]] std::optional<Legacy> decode_legacy(ByteView body);
[[nodiscard]] std::optional<TrainStructure> decode_train_structure(ByteView body);
[[nodiscard]] std::optional<TrainGone> decode_train_gone(ByteView body);
[[nodiscard]] std::optional<StructureDigest> decode_structure_digest(ByteView body);
[[nodiscard]] std::optional<StructureAsk> decode_structure_ask(ByteView body);
[[nodiscard]] std::optional<RadioCall> decode_radio_call(ByteView body);
[[nodiscard]] std::optional<RadioChannels> decode_radio_channels(ByteView body);
[[nodiscard]] std::optional<CouplingAsk> decode_coupling_ask(ByteView body);
[[nodiscard]] std::optional<CutAsk> decode_cut_ask(ByteView body);
[[nodiscard]] std::optional<StructureRefused> decode_structure_refused(ByteView body);
// Its packages' and looks' bodies point into `body`.
[[nodiscard]] std::optional<World> decode_world(ByteView body);
[[nodiscard]] std::optional<ModEvent> decode_mod_event(ByteView body);
[[nodiscard]] std::optional<ModList> decode_mod_list(ByteView body);
[[nodiscard]] std::optional<ModAsk> decode_mod_ask(ByteView body);
[[nodiscard]] std::optional<ModPart> decode_mod_part(ByteView body);
[[nodiscard]] std::optional<FormOpen> decode_form_open(ByteView body);
[[nodiscard]] std::optional<FormModel> decode_form_model(ByteView body);
[[nodiscard]] std::optional<FormClose> decode_form_close(ByteView body);
[[nodiscard]] std::optional<FormEvent> decode_form_event(ByteView body);
[[nodiscard]] std::optional<FormClosed> decode_form_closed(ByteView body);
[[nodiscard]] std::optional<TrainSound> decode_train_sound(ByteView body);
// None for a place that is not finite (a broken peer).
[[nodiscard]] std::optional<PlayerPlace> decode_player_place(ByteView body);
// None for a place that is not finite or a stance there is not.
[[nodiscard]] std::optional<PlayerBody> decode_player_body(ByteView body);
[[nodiscard]] std::optional<CarDestinations> decode_car_destinations(ByteView body);
[[nodiscard]] std::optional<LevelCrossings> decode_level_crossings(ByteView body);
[[nodiscard]] std::optional<RailCodes> decode_rail_codes(ByteView body);
[[nodiscard]] std::optional<Stores> decode_stores(ByteView body);
[[nodiscard]] std::optional<SignalReport> decode_signal_report(ByteView body);
[[nodiscard]] std::optional<SignalAnswer> decode_signal_answer(ByteView body);
[[nodiscard]] std::optional<Works> decode_works(ByteView body);
// None for a piece longer than tape_part_most, or past its total.
[[nodiscard]] std::optional<TapePart> decode_tape_part(ByteView body);
[[nodiscard]] std::optional<TapeAnswer> decode_tape_answer(ByteView body);
// None when its lists are not as long as each other.
[[nodiscard]] std::optional<Junctions> decode_junctions(ByteView body);
// None when its place is not player_at_bytes long.
[[nodiscard]] std::optional<PlayerAt> decode_player_at(ByteView body);

// A whole frame of a message (frames.hpp).
template <class M>
[[nodiscard]] Bytes frame_of(MessageType type, const M& message);

// The newest revision both ranges hold, 0 when none.
[[nodiscard]] constexpr std::uint32_t common_revision(const std::uint32_t oldest_a, const std::uint32_t newest_a, const std::uint32_t oldest_b,
                                                      const std::uint32_t newest_b) noexcept {
    const auto high = newest_a < newest_b ? newest_a : newest_b;
    const auto low = oldest_a > oldest_b ? oldest_a : oldest_b;
    return high >= low ? high : 0;
}

} // namespace openrts::net::v2

#include <openrts/net/v2/frames.hpp>

namespace openrts::net::v2 {

template <class M>
Bytes frame_of(const MessageType type, const M& message) {
    return make_frame(static_cast<std::uint32_t>(type), encode(message));
}

} // namespace openrts::net::v2

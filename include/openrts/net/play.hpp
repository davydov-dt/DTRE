// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <vector>
#include <string>

#include <openrts/net/snapshot.hpp>
#include <openrts/net/wire.hpp>

// Packages of an RTS game in progress, one body at a time (docs/net.md;
// docs/reverse/multiplayer-protocol.md). The snapshot's packages come again
// in play; these decode the ones an observing client needs. Each gives
// nothing when the body does not parse whole.
namespace openrts::net {

[[nodiscard]] std::optional<float> decode_time(ByteView body);
[[nodiscard]] std::optional<JunctionState> decode_junction(ByteView body);
[[nodiscard]] std::optional<SignalHeadState> decode_signal_head(ByteView body);

// 0x4618 signal_control, console <-> server (rts_server.exe 0x451F3C, read
// by 0x40FB90): a signal unit (the server's signal object, by its table
// index), its aspect (+0), its mode (+4: 0 manual, 1 open, 2 automatic
// block) and whether the dispatcher picked the aspect (+17).
struct SignalControl {
    std::uint32_t unit{};
    std::uint16_t aspect{};
    float mode{};
    std::uint8_t pinned{};
};
[[nodiscard]] std::optional<SignalControl> decode_signal_control(ByteView body);
[[nodiscard]] Bytes encode_signal_control(const SignalControl& value);

// 0x450B route_segment, console <-> server (rts_server.exe 0x453F80 writes,
// 0x454194 reads): a segment of a train's route, a station route of the
// route database. `tile_x` / `tile_z`: the tile of the station route's
// start point (Point1), a check; `reverse`: it is run from its end; `hold`:
// the train's next segment waits; `reversed`: the train runs it rear
// first; `path`: its TrainPath (index + 1, 0 none); `thrown`: how many of
// its junctions are set so far.
struct RouteSegment {
    std::uint32_t id{};
    std::uint32_t train{};
    std::uint32_t route{};
    std::u16string station;
    std::int16_t tile_x{};
    std::int16_t tile_z{};
    std::uint8_t reverse{};
    std::uint8_t hold{};
    std::uint8_t reversed{};
    float length{};
    std::uint32_t priority{};
    std::uint8_t state{}; // 0 waiting, 1 set, 2 set part of the way, 3 the train on it, 4 left
    std::uint16_t path{};
    std::uint16_t thrown{};
};
[[nodiscard]] std::optional<RouteSegment> decode_route_segment(ByteView body);
[[nodiscard]] Bytes encode_route_segment(const RouteSegment& value);
// 0x450C route_segment_reply (0x454484): the request's id, the segment's
// (0 none), ok, the reason when not.
struct RouteSegmentReply {
    std::uint32_t request{};
    std::uint32_t id{};
    std::uint8_t ok{};
    std::u16string text;
};
[[nodiscard]] std::optional<RouteSegmentReply> decode_route_segment_reply(ByteView body);
[[nodiscard]] Bytes encode_route_segment_reply(const RouteSegmentReply& value);
// 0x450E route_segment_state (0x454600): id, state, path, priority,
// length, junctions set.
[[nodiscard]] std::optional<RouteSegment> decode_route_segment_state(ByteView body);
[[nodiscard]] Bytes encode_route_segment_state(const RouteSegment& value);
[[nodiscard]] std::optional<SnapshotTrain> decode_train_add(ByteView body);

struct TrainPosUpdate {
    std::uint32_t train{};
    TrainPos pos;
};
// 0x4603 train_pos and 0x462F train_pos_forced.
[[nodiscard]] std::optional<TrainPosUpdate> decode_train_pos(ByteView body);
// 0x4606 train_stands: the train id alone.
[[nodiscard]] std::optional<std::uint32_t> decode_train_id(ByteView body);

// What a client sends of its own train (docs/net.md, "Own train").
// 0x4603 train_pos: the rear end, the cars (0x4604 each).
[[nodiscard]] Bytes encode_train_pos(std::uint32_t train, const TrainPos& pos);
// A body of the train id alone: 0x4606 train_stands.
[[nodiscard]] Bytes encode_train_id(std::uint32_t train);
// 0x4636 derail, as rts1.exe sends it of its own train: a u8 per car (1
// derailed), then a 0x4638 per derailed car. The block's layout is the live
// capture's of 2026-11-05 byte for byte (reverse/multiplayer-protocol.md;
// the meanings PROBABLE). Every client runs the falling itself from it.
struct DerailedCar {
    std::uint32_t car{};
    std::array<float, 3> heading{};  // a unit vector along the car, level
    std::array<float, 3> position{}; // in its tile (x, y, z)
    float tip{};                     // the roll now, rad
    float tip_rest{};                // the roll it comes to rest at
    float tip_third{};               // UNKNOWN: about 0.7 of the rest in the capture
    float weight{};                  // m * g, N
    std::uint32_t state{};           // 0 as it comes off, 4 once it rolls (the capture)
};
struct Derail {
    std::uint32_t train{};
    std::vector<std::uint8_t> derailed; // by car
    std::vector<DerailedCar> cars;
};
[[nodiscard]] Bytes encode_derail(const Derail& derail);
[[nodiscard]] std::optional<Derail> decode_derail(ByteView body);
// 0x45FB openrts_train_state (openRTS's own, 2026-11-21): a train's state as
// its owner's openRTS keeps it (the cars' air and switches, its DLLs'
// saved state: TrainView::own_state), compressed and opaque to the server,
// which keeps it with the train (and in its placements) and gives it back
// to the owner who gets the train again. In parts: a package holds 0x3C00
// bytes at most. u32 train, u16 part (0-based), u16 parts, the bytes.
struct TrainStatePart {
    std::uint32_t train{};
    std::uint16_t part{}, parts{};
    Bytes bytes;
};
[[nodiscard]] std::vector<Bytes> encode_train_state(std::uint32_t train, ByteView state);
// Coupling two players' trains (openRTS's own, 2026-11-30): the player whose
// train is taken in becomes the other's helper, seated in the cab he drove
// from, and hands his cars over as his simulation had them (their air, their
// modules, their DLLs' saved state: TrainView::own_state); a part with that
// cab cut off later goes back to him the same way. A player and a server
// with it say so in their hello; without it on either side the one taken in
// loses his train, as in RTS.
constexpr std::uint16_t openrts_feature_handover = 16;
// A train's owners (2026-11-30, docs/train-owners.md): the player whose
// train is taken in, the one the dispatcher adds, a player given a train
// the server runs is its owner, not a helper. The server keeps him on the
// train while he is away and seats him again (helper, HelperState::owner,
// with his car) when he and the train's openRTS are in the game; nobody
// asks the engineer. A player and a server with it say so in their hello;
// without it on either side he is a helper as before.
constexpr std::uint16_t openrts_feature_owners = 32;
// Routes without a train (2026-12-03, the ДСП console's step 4а): the
// server's hello says it takes console_route's start signal (ConsoleRouteAsk
// `from`) and sends openrts_console_free_routes; a console offers them only
// then (an older server would take the ask as broken and say nothing).
constexpr std::uint16_t openrts_feature_free_routes = 64;
// The chat and the voice (net/voice.hpp, 2026-12-06): a player with them
// takes and sends openrts_chat and openrts_voice; the server's answer has
// the voice only while it relays it (ServerOptions::voice).
constexpr std::uint16_t openrts_feature_chat = 128;
constexpr std::uint16_t openrts_feature_voice = 256;
// The server's answer only: the voice is recorded (ServerOptions::voice_records);
// the chat window says so.
constexpr std::uint16_t openrts_feature_voice_recorded = 512;

// 0x45E4 openrts_handover_ask: server -> a train's owner: hand its cars
// over. u32 train (his, whose cars go), u32 into (the train they go into, or
// the part given away, as its new owner knows it), u8 why (1: taken into
// another player's train, 2: a part with another player's cab given to him).
struct HandoverAsk {
    std::uint32_t train{};
    std::uint32_t into{};
    std::uint8_t why{};
};
[[nodiscard]] Bytes encode_handover_ask(const HandoverAsk& ask);
[[nodiscard]] std::optional<HandoverAsk> decode_handover_ask(ByteView body);

// 0x45E3 openrts_handover: the owner -> server -> the cars' new owner:
// their state, in parts as 0x45FB (a package holds 0x3C00 bytes at most).
// u32 into, u32 seat (the uid of the car he drove from, when he goes on as
// the helper; 0 none), u16 part (0-based), u16 parts, the bytes. The whole:
// u32 its size, then zlib of "cars=<uid> ..." (the cars in order, as the
// state numbers them) and TrainView::own_state's lines.
struct HandoverPart {
    std::uint32_t into{};
    std::uint32_t seat{};
    std::uint16_t part{}, parts{};
    Bytes bytes;
};
[[nodiscard]] std::vector<Bytes> encode_handover(std::uint32_t into, std::uint32_t seat, ByteView state);
[[nodiscard]] std::optional<HandoverPart> decode_handover(ByteView body);
// 0x45FC openrts_doors (openRTS's own, 2026-11-21): a train's passenger
// doors as its owner shows them, a byte per car (bit n: the doors of
// GlobalID n + 1 open; 1 the right ones, 2 the left). RTS shares none
// (reverse/multiplayer-protocol.md): sent when they change.
struct OpenrtsDoors {
    std::uint32_t train{};
    std::vector<std::uint8_t> groups; // by car
};
[[nodiscard]] Bytes encode_openrts_doors(const OpenrtsDoors& doors);
[[nodiscard]] std::optional<OpenrtsDoors> decode_openrts_doors(ByteView body);
// 0x45FD openrts_cab_doors (openRTS's own, 2026-11-21): the doors of one
// car's cab or salon (its .sd's doors: to the vestibule, the passageway,
// the passengers' from inside) as whoever is in it opened or shut them, a
// byte each (1 open), for the engineer and his helpers alike. Each as
// wanted (where it is going). Since 0.53.1 its InteriorWindows after them
// (u32 count, a byte each); an older openRTS's package ends before.
struct OpenrtsCabDoors {
    std::uint32_t train{}, car{};
    std::vector<std::uint8_t> open;
    std::vector<std::uint8_t> windows;
    bool has_windows = false; // decoded: the package had them
};
[[nodiscard]] Bytes encode_openrts_cab_doors(const OpenrtsCabDoors& doors);
[[nodiscard]] std::optional<OpenrtsCabDoors> decode_openrts_cab_doors(ByteView body);
// 0x45FE openrts_car_action (openRTS's own, 2026-11-21): a car menu item
// done on a car of any train (a chock, the handbrake, a valve, a hose, a
// cock, a cable), carried out on every openRTS computer, its owner's too:
// RTS keeps them on the one that did it (reverse/multiplayer-protocol.md).
// u32 train, u32 car, u8 coupling (0 a bogie's menu), u8 front, u32 item.
struct OpenrtsCarAction {
    std::uint32_t train{}, car{};
    bool coupling = false, front = true;
    std::uint32_t item{};
};
[[nodiscard]] Bytes encode_openrts_car_action(const OpenrtsCarAction& action);
[[nodiscard]] std::optional<OpenrtsCarAction> decode_openrts_car_action(ByteView body);
// 0x461C car_cargo with openRTS's own body (2026-11-26): the server reads
// its first two fields (u32 train, u32 car), keeps the last of each car and
// gives them to those who join (snapshot.hpp); then u8 'o', u8 version 1,
// u32 n and n loads: u16 cargo (formats::CargoKind's code), text_u16
// object id, i32 area, f32 volume m³, f32 mass kg, i32 count, f32 x 3 its
// place, f32 x 3 its size (simulation::CarLoad). All the car's loads: they
// replace what it had.
// Then, since 2026-12-27, for a car whose loaded file has a cargo of its own
// (docs/cargo.md, "The loaded file's own cargo"): u8 'f', u8 version 1, u16
// its kind (0 not said), f32 volume m³, f32 mass kg left of it, f32 its whole
// mass kg as the sender's file has it. A program from before reads the loads
// and stops: the car is loaded for it as its file says, whatever is left. No
// such tail: the sender does not know of it, the file's own cargo is whole.
// And, since 2026-12-30, by which pickup the loads were changed (a works'
// stock goes by it; docs/cargo.md, "Works"): u8 'p', u8 version 1, i32 x and
// i32 z of its tile, u32 its UiD. A program from before reads no further.
struct OpenrtsCarCargo {
    std::uint32_t train{}, car{};
    struct Load {
        std::uint16_t cargo{};
        std::string object;
        std::int32_t area{};
        float volume{}, mass{};
        std::int32_t count = 1;
        std::array<float, 3> position{}, extent{};
    };
    std::vector<Load> loads;
    struct Own {
        std::uint16_t cargo{};
        float volume{}, mass{}, whole{};
    };
    std::optional<Own> own;
    struct Pickup {
        std::int32_t tile_x{}, tile_z{};
        std::uint32_t uid{};
    };
    std::optional<Pickup> pickup;
};
[[nodiscard]] Bytes encode_openrts_car_cargo(const OpenrtsCarCargo& cargo);
// nullopt: not openRTS's (RTS's own body) or broken.
[[nodiscard]] std::optional<OpenrtsCarCargo> decode_openrts_car_cargo(ByteView body);
// A body of a program that knows nothing of the file's own cargo (no tail),
// with what the server kept of it for the car (`kept`, a body of its); as it
// is when it has its own word, or there is none to keep.
[[nodiscard]] Bytes with_own_cargo(ByteView body, ByteView kept);
[[nodiscard]] std::optional<TrainStatePart> decode_train_state(ByteView body);
// 0x4617 car_light, as rts1.exe sends it: the receiver takes the radius,
// colour and position too (0x4C3DE0).
struct CarLightState {
    std::uint32_t train{};
    std::uint32_t car{};
    std::uint32_t light{};
    bool lit = false;
    float radius{};
    std::uint32_t colour{}; // the .eng's LightColour, AARRGGBB
    std::array<float, 3> position{};
};
[[nodiscard]] Bytes encode_car_light(const CarLightState& light);

// 0x4602 train_remove: 0 off the track (kept), 1 deleted.
struct TrainRemove {
    std::uint32_t train{};
    std::uint8_t remove{};
};
[[nodiscard]] std::optional<TrainRemove> decode_train_remove(ByteView body);

// 0x4605 train_info.
struct TrainInfo {
    std::uint32_t train{};
    std::uint16_t kind{};
    std::uint16_t subtype{};
    std::uint32_t number{};
    std::uint8_t state{};
    std::uint32_t path{};
};
[[nodiscard]] std::optional<TrainInfo> decode_train_info(ByteView body);

// 0x4601 train_assign / 0x461E helper_assign.
struct TrainAssignUpdate {
    std::uint32_t train{};
    TrainAssign assign;
};
[[nodiscard]] std::optional<TrainAssignUpdate> decode_train_assign(ByteView body);

// 0x4617 car_light: a light of a car another client drives (33 bytes; the
// radius, colour and position after `lit` are left).
struct CarLight {
    std::uint32_t train{};
    std::uint32_t car{};
    std::uint32_t light{}; // the car's Lights entry, in file order
    bool lit = false;
};
[[nodiscard]] std::optional<CarLight> decode_car_light(ByteView body);

// 0x463C car_state: how a car another client drives looks (20 bytes).
struct CarLook {
    std::uint32_t train{};
    std::uint32_t car{};
    std::uint8_t kind{};        // 0 wagon, 1 electric, 2 diesel
    std::uint32_t flags{};      // the car's Flags (RTS skips them)
    std::uint32_t value_32{};
    std::uint8_t value_14{};
    std::uint8_t pantographs{}; // bit n-1: pantograph n raised
    bool running = false;       // a diesel's engine runs (else it is cold)
};
[[nodiscard]] std::optional<CarLook> decode_car_state(ByteView body);
[[nodiscard]] Bytes encode_car_state(const CarLook& look);

// A car's sound as its owner sends it (docs/reverse/multiplayer.md, "Who
// sends"). The slot is 3, the exterior .sms, as rts1.exe sends it.
// 0x4639 sound_trigger (20 bytes): one discrete trigger.
struct SoundTrigger {
    std::uint32_t train{};
    std::uint32_t car{};
    std::uint16_t slot = 3;
    std::uint32_t code{};
};
[[nodiscard]] std::optional<SoundTrigger> decode_sound_trigger(ByteView body);
[[nodiscard]] Bytes encode_sound_trigger(const SoundTrigger& trigger);
// 0x463D sound_values (50 bytes): the sound's Var1..Var8, the distance
// travelled and its volume (SMSObject +284, +308).
struct SoundValues {
    std::uint32_t train{};
    std::uint32_t car{};
    std::uint16_t slot = 3;
    std::array<float, 8> vars{};
    float travelled{};
    float volume = 1.0f;
};
[[nodiscard]] std::optional<SoundValues> decode_sound_values(ByteView body);
[[nodiscard]] Bytes encode_sound_values(const SoundValues& values);
// 0x463A sound_state: a car sound's whole state, the owner's answer to
// state_request 2 (rts1.exe 0x4CE290): the 0x463D fields, the number of
// streams, then a 0x463B per stream (0x4CEA38). Read from 3 232 packages of
// the live capture of 2026-11-05.
struct SoundStreamState {
    std::uint32_t flags{};
    std::uint32_t current{};      // the trigger that plays (its loop) + 1; 0 none
    std::uint32_t start{};        // UNKNOWN, 0 in the capture
    std::uint32_t stream_flags{}; // UNKNOWN, 0 in the capture
    std::uint32_t position{};     // PROBABLE the loop's play position (samples)
    float volume = 1.0f;          // the stream's Volume
    float value = 1.0f;           // UNKNOWN, 1.0 in the capture
    std::vector<std::uint32_t> triggers; // per trigger: 1 the current one
};
struct SoundState {
    SoundValues values;
    std::vector<SoundStreamState> streams;
};
[[nodiscard]] std::optional<SoundState> decode_sound_state(ByteView body);
[[nodiscard]] Bytes encode_sound_state(const SoundState& state);

// The line from the server (the console's "Электроснабжение"), as in the
// snapshot: 0x4646 a substation's state, 0x4648 its phases' voltages,
// 0x4647 a section's source, 0x4645 a piece of track's own supply.
[[nodiscard]] std::optional<Substation> decode_substation(ByteView body);
[[nodiscard]] std::optional<std::vector<SubstationPhases>> decode_phase_voltages(ByteView body);
[[nodiscard]] std::optional<SectionSource> decode_section_source(ByteView body);
// The server's side of them (openRTS's server, 2026-11-29): the bodies as
// the snapshot has them.
[[nodiscard]] Bytes encode_substation(const Substation& substation);
[[nodiscard]] Bytes encode_section_source(const SectionSource& source);
[[nodiscard]] std::optional<PieceSupply> decode_piece_supply(ByteView body);
[[nodiscard]] Bytes encode_piece_supply(const PieceSupply& supply);

// 0x464B track_object_value (RTS: both ways; from a dispatcher, to
// everyone): a track retarder's point set (docs/reverse/track.md, "Track
// retarders"): the .objectindex ref's ID, the point's index, its setting in
// percent. The snapshot carries the points set (Snapshot::other).
struct TrackObjectValue {
    std::uint32_t object{};
    std::uint32_t index{};
    float value{};
};
[[nodiscard]] std::optional<TrackObjectValue> decode_track_object_value(ByteView body);
[[nodiscard]] Bytes encode_track_object_value(const TrackObjectValue& value);

// 0x4649 substation_load (14 bytes), to the dispatchers: what a train drew
// from a substation phase over a window of about 2 s (rts1.exe 0x5B6030).
struct SubstationLoadReport {
    std::uint32_t substation{};
    std::uint16_t phase{};
    float energy{}; // the power (PowerConsuming) summed over the window x s
    float window{}; // s
};
[[nodiscard]] Bytes encode_substation_load(const SubstationLoadReport& load);
[[nodiscard]] std::optional<SubstationLoadReport> decode_substation_load(ByteView body);

// Couplings in play (docs/reverse/multiplayer.md, "Coupling in play").
// 0x460F couple: train A took train B in; the ends, 0 the rear (the last
// car's), 1 the front: A's rear to B's front makes A's cars then B's in their
// order (PROBABLE, both live couplings of 2026-11-05).
struct Coupling {
    std::uint32_t a{}, b{};
    std::uint8_t end_a{}, end_b{};
};
[[nodiscard]] std::optional<Coupling> decode_couple(ByteView body);
[[nodiscard]] Bytes encode_couple(const Coupling& coupling);
// 0x460E uncouple: train cut before car `car`; the part gets `part` (the
// sender's local id, the server's id to the others); side 0: the part is
// the cars from `car` on (the live capture), PROBABLE 1: the cars before.
struct Uncoupling {
    std::uint32_t train{}, car{}, part{};
    std::uint8_t side{};
};
[[nodiscard]] std::optional<Uncoupling> decode_uncouple(ByteView body);
[[nodiscard]] Bytes encode_uncouple(const Uncoupling& cut);
// 0x4610 train_id: a train's id changed (old, new).
[[nodiscard]] std::optional<std::pair<std::uint32_t, std::uint32_t>> decode_train_id_change(ByteView body);
// The record's cars after a coupling or a cut (the snapshot's car flags,
// bit 0 flipped).
[[nodiscard]] std::vector<TrainCar> coupled_cars(const std::vector<TrainCar>& a, const std::vector<TrainCar>& b,
                                                 std::uint8_t end_a, std::uint8_t end_b);
// {the cars that stay, the part's}.
[[nodiscard]] std::pair<std::vector<TrainCar>, std::vector<TrainCar>> cut_cars(const std::vector<TrainCar>& cars,
                                                                             std::size_t car, std::uint8_t side);
// The car_cargo bodies kept with a train's record (u32 train, u32 car,
// then the loads) as its cars go (2026-12-12: a loaded part cut off came
// up empty, its bodies dropped or left under the old train and indices).
// Each is taken as its record's train's, whatever train it names; keyed
// again by the car's new train and index. cut_cargo as cut_cars cuts:
// {the stay's (keyed to `train`), the part's (to `part`)}.
[[nodiscard]] std::pair<std::vector<Bytes>, std::vector<Bytes>> cut_cargo(const std::vector<Bytes>& cargo, std::uint32_t train,
                                                                          std::size_t car, std::uint8_t side, std::uint32_t part);
// As coupled_cars joins B (`b_cars` cars) to A (`a_cars`): all keyed to A.
[[nodiscard]] std::vector<Bytes> coupled_cargo(const std::vector<Bytes>& a, std::uint32_t a_id, std::size_t a_cars,
                                               const std::vector<Bytes>& b, std::size_t b_cars, std::uint8_t end_a,
                                               std::uint8_t end_b);
// The train's id changed (train_id): its bodies keyed to `to`.
[[nodiscard]] std::vector<Bytes> renamed_cargo(std::vector<Bytes> cargo, std::uint32_t to);

// 0x4623 state_request: mode 2 asks a train's owner for its whole look
// (lights, sound, car state), as rts1.exe does when it loads another
// player's train; mode 1 a helper's whole cab.
[[nodiscard]] Bytes encode_state_request(std::uint32_t mode, std::uint32_t train);

// 0x462D player_pos as a client sends it (44 bytes): the server keeps it
// and draws the person on the consoles' map; it relays a train's lights,
// look and sounds only to players within 3 km of it.
struct PlayerPosition {
    // The user record's train field (0x462E +4, the train the client takes
    // as its own): rts1.exe always sends 0 here (live capture 2026-11-05);
    // openRTS sent its train in it until 2026-11-06.
    std::uint32_t value_0{};
    std::uint32_t train{};   // the train the player is in, 0 none (rts1.exe: 2, 3, 4 driving)
    std::uint32_t value_8{}; // UNKNOWN: 0, sometimes 1
    std::int16_t tile_x{}, tile_z{};
    float x{}, y{}, z{};             // in the tile
    std::array<float, 4> view{};     // UNKNOWN: the camera's (rts1.exe sends headings and the like)
};
[[nodiscard]] Bytes encode_player_pos(const PlayerPosition& position);

// openRTS's dispatcher console (console_state, server -> consoles): the
// game as the server holds it, which RTS's packages do not carry whole
// (owners, routes).
struct ConsoleUser {
    std::uint32_t id{};
    std::u16string nick;
    bool connected = false;
    bool playing = false;
    bool console = false;
    bool host = false;      // the room's host (flags bit 16; 0 from older servers)
    bool assistant = false; // an assistant host (flags bit 32)
    std::vector<std::uint32_t> trains;
    float camera_x{}, camera_z{}; // route metres (tile * 2048 + x), when `placed`
    bool placed = false;
};
struct ConsoleTrain {
    std::uint32_t id{}, number{};
    std::uint16_t kind{}, subtype{};
    std::uint8_t state{};
    std::uint32_t owner{};           // user id, 0 none
    std::uint32_t route_junctions{}; // held for its route
    float speed{};                   // m/s
    bool stands = false;
    // The way it runs for its routes: its speed's sign while it moves, else
    // its driver's cab end (an openRTS player's), else the way it last
    // moved (2026-11-28). On the wire: the stands byte's bit 1 while it
    // stands (older consoles read the byte as a bool), the speed's sign
    // while it moves.
    bool rear_first = false;
    std::uint32_t cars{};
    std::u16string first_car;        // its first car's file
};
// A segment of a train's route (a station route; GameServer::SegmentSummary).
struct ConsoleSegment {
    std::uint32_t id{}, train{};
    std::uint32_t route{}; // the station route's ID
    std::u16string station, name;
    bool reverse = false;  // from its end
    bool hold = false;     // the train's next segment waits
    bool reversed = false; // the train runs it rear first
    std::uint32_t priority{};
    std::uint8_t state{};  // 0 waiting, 1 set, 2 set part of the way, 3 the train on it, 4 left
    std::uint16_t thrown{};
    std::uint32_t junctions{};
};
struct ConsoleState {
    float time{}; // s of the day
    bool paused = false;
    bool admits = true;
    std::vector<ConsoleUser> users;
    std::vector<ConsoleTrain> trains;
    // Since 2026-11-21, after the trains (a reader without them stops there).
    std::vector<ConsoleSegment> segments;
};
[[nodiscard]] Bytes encode_console_state(const ConsoleState& state);
[[nodiscard]] std::optional<ConsoleState> decode_console_state(ByteView body);

// openrts_console_heads (0x45E7, openRTS's own, 2026-11-29): server ->
// consoles with each console_state, per train its head and its way kept
// apart (console_state's rear_first is only the way its routes go). The
// head is the end it is driven from: as the dispatcher set it (RTS's ТЧД
// "Голова сзади"), else as its openRTS driver's cab faces, else unknown;
// "first" / "last" name the end of its car list, which says nothing of
// the track. The way, moving: head first, or backing (away from its head);
// standing: as the dispatcher set it, else head first. Consoles before it
// leave the package. u32 count, then per train u32 train, u8 head, u8
// flags (1 head set by the dispatcher), u16 cab car, u8 way set, u8 motion.
struct ConsoleHead {
    std::uint32_t train{};
    std::uint8_t head = 0;          // 0 unknown, 1 at its first car's end, 2 at its last car's
    bool head_by_dispatcher = false;
    std::uint16_t cab_car = 0xFFFF; // its driver's car, 0-based (0xFFFF none)
    std::uint8_t way_set = 0;       // the dispatcher's, standing: 0 none, 1 head first, 2 backing
    std::uint8_t motion = 0;        // 0 stands, 1 head first, 2 backing, 3 moving with its head unknown
};
// Since 2026-12-09, after the heads (an older console stops before it): the
// TRAFFIC trains the server drives (docs/server.md, "Traffic"), u32 count,
// then per train u32 train, u8 flags (1 going, 2 couples to cars standing on
// its way, 4 driven now: nobody's, on the track, 8 its own speeds: none
// set), f32 top speed m/s, f32 acceleration and f32 deceleration m/s^2 (in
// force while driven, else as set, 0 its own).
struct ConsoleTraffic {
    std::uint32_t train{};
    bool going = false;
    bool couples = false;
    bool driven = false;
    bool own_speeds = true;
    float top_speed{}, acceleration{}, deceleration{};
};
[[nodiscard]] Bytes encode_console_heads(const std::vector<ConsoleHead>& heads, const std::vector<ConsoleTraffic>& traffic = {});
[[nodiscard]] std::optional<std::vector<ConsoleHead>> decode_console_heads(ByteView body);
// The TRAFFIC part (empty from an older server).
[[nodiscard]] std::vector<ConsoleTraffic> decode_console_traffic(ByteView body);


// console_place: a consist the console puts on the track, by its cars, not
// its name: the dispatcher's own consists need not be on the server, only
// the cars' files. It stands there, nobody's, until given to a player.
//
// A FreightAnim block of the car's entry in the consist that names a cargo
// (docs/cargo.md, "Loaded from the start"): what a load is made of, the
// fields of formats::ConsistFreight the server's cargo rules read. The server
// makes the car's load from it as from a consist of its own.
struct ConsoleFreight {
    std::string cargo_type;   // FreightAnimCargoType: a kind's id, lower case
    std::string cargo_object; // CargoObjectID: a cargo object's id, lower case
    float mass{};             // FreightAnimMass, kg
    float volume{};           // FreightAnimVolume, m³
    std::int32_t area{};      // FreightAnimContainerID
    bool placed = false;      // FreightAnimPosition given
    std::array<float, 3> position{};
    bool operator==(const ConsoleFreight&) const = default;
};
// A car's blocks at most: a place with more of them for one car is broken.
inline constexpr std::uint32_t console_freight_most = 64;
struct ConsoleCar {
    std::u16string folder; // under TRAINS/TRAINSET
    std::u16string name;   // the file's stem
    bool engine = false;   // .eng, else .wag
    bool flipped = false;
    bool cold = false;
    float handbrake = -1.0f; // percent; below 0 none given
    std::uint8_t chocks{};   // PlaceDrag: 1 a chock at its end towards the train's front, 2 the other (2026-11-21)
    // The server's lasting number of the car from a placement (protocol
    // v2), 0 a new one; never on the wire.
    std::uint64_t lasting{};
    // What a placement kept set for this car alone (its "data" line), empty
    // none; never on the wire.
    std::string data;
    // Where a placement kept it going (its "destination" line), empty none;
    // never on the wire.
    std::string destination;
    // Its loads (2026-12-25; on the wire only with `loads`, below): the
    // consist's FreightAnim blocks that name a cargo, the server making the
    // loads of them; and the loads a placement kept for it (the body of
    // car_cargo past the train and the car: net::placement_cargo), empty
    // none, which win over the blocks.
    std::vector<ConsoleFreight> freight;
    Bytes cargo;
};
struct ConsolePlace {
    std::u16string consist;  // its name, for the log
    float max_velocity{};    // the consist's MaxVelocity (m/s), 0 none
    std::vector<ConsoleCar> cars;
    std::uint32_t number{};  // 0: the server's lowest free
    // Where: at a path's start (`path` not empty), else the front of its
    // first car at (node, offset), facing along the node when `forward`.
    std::u16string path;
    std::uint32_t node{};
    double offset{};
    bool forward = true;
    // Since 2026-11-21, after the cars (an older console's place has none):
    // the train's name (0x461A), its kind (0 STATIC, 1 PLAYER, 2 TRAFFIC,
    // 3 LOOSE) and state (0 "Холодный", 1 "Включен", 2 "Движется").
    std::u16string name;
    std::uint16_t kind{};
    std::uint8_t state{};
    std::u16string notes; // after the state (0x461A's second text)
};
// `loads`: each car's loads after the notes (ConsoleCar::freight, cargo).
// Only to a server of protocol v2 revision 5 (v2::place_loads_revision): an
// older one drops a place with anything after its notes. Without them the
// bytes are as before.
[[nodiscard]] Bytes encode_console_place(const ConsolePlace& place, bool loads = false);

// 0x45FA openrts_weather (openRTS's own, 2026-11-21): the game's weather, as
// the server sets it while it runs. `dynamic` 0: `weather` stands (0 clear,
// 1 snow, 2 rain, 3 thunderstorm); 1: openRTS's dynamic weather
// (docs/weather.md), the same for everyone by its seed and clock (the
// game seconds its cycle has run when this was sent; the server sends it
// again every 30 s), its climate by the season or the sliders'.
struct OpenrtsWeather {
    std::uint8_t dynamic{};
    std::uint8_t weather{};
    std::uint64_t seed = 1;
    double clock{};
    std::uint8_t by_season = 1;
    float cloudiness = 0.5f, wet = 0.3f, storms = 0.2f;
    float spell_minutes = 45.0f, change_minutes = 12.0f;
};
[[nodiscard]] Bytes encode_openrts_weather(const OpenrtsWeather& weather);
// openrts_clock (0x45EF): how fast the server's clock runs (1 as real time,
// up to 3600; its pause is RTS's own package) and the season, 0 spring ..
// 3 winter. A package of its own: openrts_weather's length is fixed, and
// an older openRTS drops one it does not know.
struct OpenrtsClock {
    float speed = 1.0f;
    std::uint8_t season = 1;
};
[[nodiscard]] Bytes encode_openrts_clock(const OpenrtsClock& clock);
[[nodiscard]] std::optional<OpenrtsClock> decode_openrts_clock(ByteView body);
// openrts_weather_effects (0x45D8, 2026-12-20): how hard the rain and snow
// fall and the wind near the ground, as the server sets them; an openRTS
// player or console takes them over its own settings while connected (a
// server that sends none, an older one, leaves them its own). A package of
// its own, as openrts_clock: openrts_weather's length is fixed, and an
// older openRTS drops one it does not know. 14 bytes:
//   u8  strength: 0 the weather's, 1 a drizzle, 2 rain, 3 a downpour,
//       4 `amount`, 5 a blizzard (the players' "Rain and snow strength")
//   f32 amount: RTS's density times this, 0.1 .. 3 (strength 4)
//   u8  wind: 0 the route's environment's, 1 set as below
//   f32 wind_speed: m/s, 0 .. 40
//   f32 wind_from: the compass bearing it blows from, degrees clockwise
//       from north (0 north, 90 east), 0 .. 360
// A later build may add fields after these: they are left unread.
struct OpenrtsWeatherEffects {
    std::uint8_t strength{};
    float amount = 1.0f;
    std::uint8_t wind{};
    float wind_speed = 5.0f;
    float wind_from = 270.0f;
    bool operator==(const OpenrtsWeatherEffects&) const = default;
};
[[nodiscard]] Bytes encode_openrts_weather_effects(const OpenrtsWeatherEffects& effects);
// Nothing when short, a number not finite, or a strength or wind kind not
// known; the numbers kept to their ranges.
[[nodiscard]] std::optional<OpenrtsWeatherEffects> decode_openrts_weather_effects(ByteView body);
[[nodiscard]] std::optional<OpenrtsWeather> decode_openrts_weather(ByteView body);
[[nodiscard]] std::optional<ConsolePlace> decode_console_place(ByteView body);

// console_next: the station routes a train can take next, as the server's
// "Собрать маршрут" lists them (docs/server.md, "Station routes"): from the
// end of its last segment, else its head; `back` the other way.
struct ConsoleNextAsk {
    std::uint32_t train{};
    bool back = false;
};
[[nodiscard]] Bytes encode_console_next_ask(const ConsoleNextAsk& ask);
[[nodiscard]] std::optional<ConsoleNextAsk> decode_console_next_ask(ByteView body);
struct ConsoleRouteChoice {
    std::uint32_t route{};  // the station route's ID
    bool reverse = false;   // run from its end
    bool main_track = false;
    bool wrong_way = false; // onto a wrong track
    bool platform = false;  // ends at a platform ("[П]")
    float track_length{};   // m of the track it ends on, 0 not known
    float distance{};       // m along the track to its start
    std::u16string station, name;
    // Its whole way stands set already, and by whom: 0 it does not, 1 from
    // the interlocking's consoles (the АРМ), 2 on a map without a train, 3
    // the train's own route. Not in console_next_reply: console_standing.
    std::uint8_t standing{};
};
struct ConsoleNext {
    std::uint32_t train{};
    bool back = false;
    bool found = false;      // the train is on the server's track
    bool rear_first = false; // a segment set from here is run rear first
    std::uint32_t after{};   // the segment it follows, 0: from the train
    std::u16string after_name;
    std::vector<ConsoleRouteChoice> routes; // main tracks first, onto a wrong track last
    // Those standing set one after another from there on, and what can be
    // set from the end of the last one (as `routes`): console_standing's.
    std::vector<ConsoleRouteChoice> chain, onward;
};
[[nodiscard]] Bytes encode_console_next(const ConsoleNext& next);
[[nodiscard]] std::optional<ConsoleNext> decode_console_next(ByteView body);

// 0x45D7 openrts_console_standing, server -> console just before the
// console_next_reply it belongs to (2026-12-27): which of its routes stand
// set already, the chain of them ahead of the train and the routes on from
// its end. None stands: not sent. Consoles before it leave the package,
// the reply is as it was. u32 train, u8 1 the other way, then three lists,
// each u32 count and per route: of the marks u32 the route's ID, u8 1 from
// its end, u8 by whom (ConsoleRouteChoice::standing); of the chain and of
// the onward ones a console_next_reply's route and u8 by whom. What comes
// after is a later version's.
[[nodiscard]] Bytes encode_console_standing(const ConsoleNext& next); // empty: nothing stands
// Its train, way, chain, onward routes, and the marks as `routes` with
// their ID, direction and `standing` alone.
[[nodiscard]] std::optional<ConsoleNext> decode_console_standing(ByteView body);
// The answer with what of it stands; another answer's left out.
void take_console_standing(ConsoleNext& answer, ConsoleNext standing);

// console_route: a route set on the console's map as the server's own map
// sets it (docs/server.md, "Setting a route on the map"): its end, the
// points to pass, the junctions' branches, from the rear, the order.
// `kind`: preview (the way only), set, or fetch (the request the train's
// route was set by, to edit it). The answer: console_route_reply.
struct ConsoleRouteSpot {
    std::uint32_t node{};
    double offset{};
};
// A route without a train's start: its signal's place, facing the way it
// protects (flag 16, after the branches, 2026-12-03).
struct ConsoleRouteStart {
    std::uint32_t node{};
    double offset{};
    bool forward = true;
};
struct ConsoleRouteAsk {
    enum class Kind : std::uint8_t { preview = 0, set = 1, fetch = 2 };
    Kind kind = Kind::preview;
    std::uint32_t train{};
    bool rear_first = false;
    bool shunting = false;
    bool invitation = false; // a reception by the invitation signal (flag 8, 2026-12-03)
    std::optional<ConsoleRouteSpot> end;
    std::vector<ConsoleRouteSpot> via;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> branches; // junction node, branch
    std::optional<ConsoleRouteStart> from; // a route without a train (`train` 0)
};
[[nodiscard]] Bytes encode_console_route_ask(const ConsoleRouteAsk& ask);
[[nodiscard]] std::optional<ConsoleRouteAsk> decode_console_route_ask(ByteView body);
// The way as spans of vector nodes in its travel order (a preview's, or
// the route set), and for a fetch the request echoed in `request`.
struct ConsoleRouteSpan {
    std::uint32_t node{};
    bool forward = true;
    double from{}, to{};
};
struct ConsoleRouteAnswer {
    ConsoleRouteAsk::Kind kind = ConsoleRouteAsk::Kind::preview;
    std::uint32_t train{};
    bool ok = false;
    std::u16string message; // the error, or the result of setting it
    std::vector<ConsoleRouteSpan> spans;
    std::uint32_t junctions{};
    std::optional<ConsoleRouteAsk> request; // a fetch's: none when the map did not set its route
    // What stops it (flags bits 2-3, 2026-12-12; an older server: 0): the
    // console's plate. 0 nothing (or another reason), 1 a hostile route
    // (a junction on another route, a route coming the other way), 2 the
    // track occupied (a train on the way or on a junction).
    std::uint8_t block{};
};
[[nodiscard]] Bytes encode_console_route_answer(const ConsoleRouteAnswer& answer);
[[nodiscard]] std::optional<ConsoleRouteAnswer> decode_console_route_answer(ByteView body);

// openrts_console_waiting (0x45E6, openRTS's own, 2026-11-29): server ->
// consoles with each console_state, every route by signals waiting for its
// junctions: u32 count, then per route u32 train, text_u32 why (the
// server's words), u32 seconds waited, u32 spans and per span u32 node, u8
// forward, f64 from, f64 to (its way as last planned, for the map).
struct ConsoleWaitingRoute {
    std::uint32_t train{};
    std::u16string why;
    std::uint32_t waited{};
    std::vector<ConsoleRouteSpan> spans;
};
[[nodiscard]] Bytes encode_console_waiting(const std::vector<ConsoleWaitingRoute>& routes);
[[nodiscard]] std::optional<std::vector<ConsoleWaitingRoute>> decode_console_waiting(ByteView body);
// 0x45E1 openrts_console_free_routes, server -> consoles with each
// console_state: the routes without a train. u32 count, then per route u32
// number (the console's `route free <n>`), text_u32 label, u32 the train
// that took it (0 none yet), u8 kind (0 train, 1 shunting, 2 by the
// invitation signal), u32 spans and per span u32 node, u8 forward, f64
// from, f64 to: the stretch still held. An empty list clears them.
// The interlocking's own routes (a ДСП's from his console, 2026-12-26) are
// listed too, numbered from console_standing_route_base on.
constexpr std::uint32_t console_standing_route_base = 10000;
struct ConsoleFreeRoute {
    std::uint32_t number{};
    std::u16string label;
    std::uint32_t train{};
    std::uint8_t kind{};
    std::vector<ConsoleRouteSpan> spans;
};
[[nodiscard]] Bytes encode_console_free_routes(const std::vector<ConsoleFreeRoute>& routes);
[[nodiscard]] std::optional<std::vector<ConsoleFreeRoute>> decode_console_free_routes(ByteView body);
// 0x45E0 openrts_console_segment_waits, server -> consoles with each
// console_state (2026-12-05): why the queue's segments wait, those that do.
// u32 count, then per segment u32 its id, u8 kind (1 its turn has not come,
// 2 the segment before holds it, 3 something is in its way), text_u32 why
// (the server's words, the seconds left in them). An empty list: none
// waits. Consoles before it leave the package.
struct ConsoleSegmentWait {
    std::uint32_t segment{};
    std::uint8_t kind{};
    std::u16string why;
};
[[nodiscard]] Bytes encode_console_segment_waits(const std::vector<ConsoleSegmentWait>& waits);
[[nodiscard]] std::optional<std::vector<ConsoleSegmentWait>> decode_console_segment_waits(ByteView body);

// 0x45DC openrts_console_approach, server -> consoles (2026-12-10): a
// train's leading end passed a signal into one of the two block sections
// before a station's home signal (its unit's UnitFlags bit 0 in the route
// database), whatever that signal shows: the dispatcher's approach bell.
// u32 train, u32 its number, u8 section (1 the one ending at the home
// signal, 2 the one before, ending at the signal in front of it),
// text_u32 the home signal's name, text_u32 its station (either may be
// empty), u32 the TDB item of its first head (where the console's map
// goes from its notice). Consoles before it leave the package.
struct ConsoleApproach {
    std::uint32_t train{};
    std::uint32_t number{};
    std::uint8_t section{};
    std::u16string signal;
    std::u16string station;
    std::uint32_t item{};
};
[[nodiscard]] Bytes encode_console_approach(const ConsoleApproach& approach);
[[nodiscard]] std::optional<ConsoleApproach> decode_console_approach(ByteView body);

// 0x462D player_pos as the server relays it in play: the sender's id in
// front, the 40 bytes after its first field, its name after (rts_server.exe
// and openRTS's server alike). Who is where, for the players' list and
// their names over the world.
struct OtherPlayer {
    std::uint32_t user{};
    std::uint32_t train{}; // the train he is in, 0 none
    std::int16_t tile_x{}, tile_z{};
    float x{}, y{}, z{};
    std::u16string nick;
};
[[nodiscard]] std::optional<OtherPlayer> decode_other_player(ByteView body);

// openrts_hello: u16 the openRTS features the sender has (1: players and
// helpers), then (since 2026-11-16) u8 1 when the game is a thunderstorm
// (the server's answer; its login says rain, all RTS knows). Older readers
// stop after the u16.
constexpr std::uint16_t openrts_features = 1;
// The server's answer with this feature (2026-11-26, the server's setting
// "fast positions", on by default): its openRTS players send their trains'
// motion (openrts_train_motion) 10 times a second, and draw the others'
// from it a fifth of a second behind instead of the RTS position's 1.75 s.
constexpr std::uint16_t openrts_feature_fast_positions = 2;

// openrts_train_motion (0x45EE, openRTS's own): u32 train, u32 the sender's
// clock (ms, wrapping), u32 TDB vector node, f32 offset, u8 direction (as
// 0x4603: the rear end), f32 speed, f32 acceleration (m/s, m/s²: along the
// train). Sent while it moves and once when it stops; the server relays it
// to the other openRTS players.
struct OpenrtsMotion {
    std::uint32_t train{};
    std::uint32_t sent_ms{};
    std::uint32_t node{};
    float offset{};
    std::uint8_t direction{};
    float speed{}, acceleration{};
    // Since 2026-11-28, a trailing u8: 1 the player drives from the cab
    // facing the train's rear (RTS train +4 bit 0x40), 0 the front's;
    // 0xFF (absent) unknown. Sent on a cab change at a stand too.
    std::uint8_t rear_cab = 0xFF;
    // Since 2026-11-29, a trailing u16: the car he drives from (the
    // train's head), 0-based in the train's cars; 0xFFFF (absent) unknown.
    std::uint16_t cab_car = 0xFFFF;
    // Since 2026-12-18 (protocol v2 step 2, the one clock), from the server
    // alone, a trailing u64 (low u32 first): the server's clock (µs, net/v2/clock.hpp) at
    // the place given; 0 (absent) not told. Its own trains' at their step,
    // a player's put on its clock as they came; the clients draw every
    // train by it on one time line.
    std::uint64_t server_us = 0;
};
[[nodiscard]] Bytes encode_openrts_motion(const OpenrtsMotion& motion);
[[nodiscard]] std::optional<OpenrtsMotion> decode_openrts_motion(ByteView body);

// The feature of a hello (2026-11-29): the sender takes openrts_car_view
// (a player), relays it (the server). A server with it sends a player who
// has it a car's lights only by openrts_car_view (no car_light).
constexpr std::uint16_t openrts_feature_car_view = 4;
// What an openRTS player says it has, in the menu and in the game alike
// (2026-11-30: the menu's hello said none, and an owner coming back was
// not known for one till he had the world).
constexpr std::uint16_t openrts_player_features =
    openrts_features | openrts_feature_car_view | openrts_feature_handover | openrts_feature_owners | openrts_feature_chat |
    openrts_feature_voice;
// openrts_car_view (0x45E8, openRTS's own, 2026-11-29): a car of a train as
// its owner shows it, as a whole: u32 train, u32 car, u8 flags (1: the
// periodic whole, every 5 s), u16 lights then a bit each (the car's Lights
// by LightID, bit k of byte k / 8: on), u16 streams then u16 each (its
// exterior sound's streams: the trigger whose loop plays + 1, 0 silent).
// Sent on a change (at most 4 times a second) and whole every 5 s, so a
// change missed (beyond 3 km, a light's car_light lost) mends itself: RTS
// sent the lights on, never the ones off, and sounds by their triggers, and
// a horn whose release was missed sounded for ever (testers 2026-11-28).
// A destination board of sprites is hundreds of lights: one package a car.
struct OpenrtsCarView {
    std::uint32_t train{};
    std::uint32_t car{};
    bool whole = false;
    std::vector<std::uint8_t> lights;   // 0 / 1 per light
    std::vector<std::uint16_t> streams; // per stream: trigger + 1, 0 silent
    // Since 0.53.1, after the streams: u8 its brake pipe's ends (Train's
    // pipe_hose_* / pipe_cock_* / cables bits), as its owner has them: a
    // train taken in by a coupling was made anew elsewhere with every
    // inner joint joined (testers 2026-11-29: hoses joined there, no air
    // here). An older owner's package ends before it.
    std::optional<std::uint8_t> pipe_ends;
};
[[nodiscard]] Bytes encode_openrts_car_view(const OpenrtsCarView& view);
[[nodiscard]] std::optional<OpenrtsCarView> decode_openrts_car_view(ByteView body);
// openrts_host_rights (0x45FF, openRTS's own): server -> a player of a
// user-hosted room: the dispatcher powers the server gives him (the room's
// host, or an assistant host the host made). u8 flags: 1 the host, 2 an
// assistant host. Sent when they change, and with the world and the answer
// to a hello.
struct OpenrtsHostRights {
    bool host = false;
    bool assistant = false;
};
[[nodiscard]] Bytes encode_openrts_host_rights(const OpenrtsHostRights& rights);
[[nodiscard]] std::optional<OpenrtsHostRights> decode_openrts_host_rights(ByteView body);
// The view of a car turned in its train since it was made (a coupling took
// its train in the other way round): its pipe ends are by the train's
// front, so each end's bits change places. One without pipe ends, or not
// read: as it is.
[[nodiscard]] Bytes openrts_car_view_turned(ByteView body);
// 0x45E5 openrts_helper_cars (openRTS's own, 0.53.1): the engineer's train's
// cars as his simulation has them, for his helpers' F5 (their copy of the
// train is not simulated: its air stood at nothing, testers 2026-11-29):
// twice a second while he has helpers on it. u32 train, u32 the car he
// drives from (0xFFFFFFFF none), u16 its УР (1/1000 atm, 0xFFFF none), u16
// cars, a car each: u8 pipe ends, chocks, valves, handbrake (%); u16 pipe,
// auxiliary reservoir, control chamber, cylinder, independent brake's
// cylinder, main reservoir (1/1000
// atm); i16 force, u16 brake force, i16 the coupler behind it (100 N).
struct OpenrtsHelperCar {
    std::uint8_t pipe_ends{}, chocks{}, valves{}, handbrake{};
    float pipe{}, auxiliary{}, control{}, cylinder{}, independent{}, main_reservoir{}; // atm
    float force{}, brake_force{}, joint{};                               // N
};
struct OpenrtsHelperCars {
    std::uint32_t train{};
    std::uint32_t driven = 0xFFFFFFFFu;
    float equalising = -1.0f; // atm, below 0: none
    std::vector<OpenrtsHelperCar> cars;
};
[[nodiscard]] Bytes encode_openrts_helper_cars(const OpenrtsHelperCars& cars);
[[nodiscard]] std::optional<OpenrtsHelperCars> decode_openrts_helper_cars(ByteView body);
// The server's answer since 2026-11-21 then, when its game may be joined
// from Discord: u8 1, the address for the others (text_u16; empty: the one
// the player connected to), u16 the players in it, u16 its places (0: no
// limit). The server sends it again when the players' number changes.
struct OpenrtsDiscord {
    std::u16string address;
    std::uint16_t players = 0;
    std::uint16_t places = 0;
    bool operator==(const OpenrtsDiscord&) const = default;
};
// Since 0.66.0, after the Discord part (its u8 0 when there is none): u8 1
// and the build hash of the server's route (docs/editor.md, 2.4: a route
// built from an openRTS project; 4 x u32, low word first) when it has one.
// A player with the same route built differently is told so.
using RouteHash = std::array<std::uint64_t, 2>;
[[nodiscard]] Bytes encode_openrts_hello(std::uint16_t features = openrts_features, bool storm = false,
                                         std::optional<OpenrtsDiscord> discord = std::nullopt,
                                         std::optional<RouteHash> route_hash = std::nullopt);
[[nodiscard]] std::optional<RouteHash> openrts_hello_route_hash(ByteView body);
[[nodiscard]] std::optional<OpenrtsDiscord> openrts_hello_discord(ByteView body);
[[nodiscard]] std::optional<std::uint16_t> decode_openrts_hello(ByteView body);
// The answer says the game is a thunderstorm (no byte for it: no).
[[nodiscard]] bool openrts_hello_storm(ByteView body);

// helper (openRTS's own): a player becomes another's helper (помощник
// машиниста), as RTS's 0x461F does through the dispatcher; here a player
// asks and the engineer answers, or the dispatcher assigns. One layout for
// every kind.
enum class HelperKind : std::uint8_t {
    ask = 1,     // player -> server: help on `train` (0: stop helping)
    asked = 2,   // server -> engineer: `user` (`nick`) asks to help on `train`
    answer = 3,  // engineer -> server: `user` taken (`value` 1) or not (0)
    helping = 4, // server -> helper: on `train` of `user` (`nick`), `value` a HelperState
    helper = 5,  // server -> engineer: `user` (`nick`) helps on `train` now (`value` 1) or no longer (0)
    drop = 6,    // engineer -> server: `user` helps no more
    // openrts_feature_owners (docs/train-owners.md, stage 2): player ->
    // server, his rights for the player `nick` on his trains (`value`:
    // rights_doors | rights_controls, 0 none). Sent again after each hello.
    rights = 7,
};
constexpr std::uint8_t rights_doors = 1;    // in through a cab's or vestibule's door
constexpr std::uint8_t rights_controls = 2; // a cab's switches
// An ask on a server with owners: in through car `seat` (a uid); `value`
// bit 1: its passenger doors stand open (a multiple unit's vestibule).
enum class HelperState : std::uint8_t {
    ended = 0,   // not (or no longer) a helper
    waiting = 1, // asked, the engineer has not answered
    helping = 2,
    refused = 3, // the engineer said no
    cannot = 4,  // no such train, nobody drives it, or not an openRTS player
    // openrts_feature_owners: an owner of `train` at its controls, `user`
    // (`nick`) the openRTS that runs it (0, «сервер»: the server); an
    // owner of it whose train's openRTS is not in the game (it stands).
    owner = 5,
    owner_away = 6,
    // A guest aboard `train` (stage 2): in by an owner's "doors" right or
    // its open passenger doors, at car `seat`; with the "controls" right
    // his hands work its cab's switches.
    guest = 7,
    guest_controls = 8,
};
struct HelperNote {
    HelperKind kind = HelperKind::ask;
    std::uint32_t train{};
    std::uint32_t user{};
    std::uint8_t value{};
    std::u16string nick;
    // openrts_feature_owners, a trailing u32 when not 0 (to an owner,
    // HelperState::owner): the car he sits in, by its uid (net::TrainCar).
    // To the engineer (HelperKind::helper) `value` 2 says an owner.
    std::uint32_t seat{};
};
[[nodiscard]] Bytes encode_helper_note(const HelperNote& note);
[[nodiscard]] std::optional<HelperNote> decode_helper_note(ByteView body);

// helper_cab: what the engineer's DLLs show in car `car` of `train` (the
// cab a helper is in), as the viewer packs it (zlib over the DLL host's
// CarOutput).
struct HelperCab {
    std::uint32_t train{};
    std::uint32_t car{};
    Bytes packed;
};
[[nodiscard]] Bytes encode_helper_cab(const HelperCab& cab);
[[nodiscard]] std::optional<HelperCab> decode_helper_cab(ByteView body);

// helper_input: a helper's hand on the engineer's cab (car `car` of
// `train`). The engineer's DLLs do it as if his own hand did.
enum class HelperInputKind : std::uint8_t {
    watch = 1,   // the helper is in car `car` (SIZE_MAX as 0xFFFFFFFF: in none): its cab is sent to him
    operate = 2, // switch `id` to `state` (CanSwitch / Switched)
    drag = 3,    // switch `id` dragged `delta` states, `release`: let go
};
struct HelperInput {
    HelperInputKind kind = HelperInputKind::watch;
    std::uint32_t train{};
    std::uint32_t car{};
    std::uint32_t id{};
    std::uint32_t state{};
    float delta{};
    bool release = false;
};
[[nodiscard]] Bytes encode_helper_input(const HelperInput& input);
[[nodiscard]] std::optional<HelperInput> decode_helper_input(ByteView body);

// 0x4611 message: the dispatcher's text.
[[nodiscard]] std::optional<std::u16string> decode_message(ByteView body);
// 0x4616 pause: suspended or not.
[[nodiscard]] std::optional<bool> decode_pause(ByteView body);

// Our double-traction packets, kept for saves and older hosts while the v0.54
// owners' model is the network's own (the server no longer sends them).
constexpr std::uint16_t openrts_feature_double_traction = 8;
struct DriverSeat {
    std::uint32_t train{};
    std::uint32_t user{};
    bool active = true;
    std::vector<std::uint32_t> cars;
};
[[nodiscard]] Bytes encode_driver_seat(const DriverSeat& seat);
[[nodiscard]] std::optional<DriverSeat> decode_driver_seat(ByteView body);
struct DriverControl {
    std::uint32_t train{};
    std::uint32_t seq{};
    float throttle{};
    std::int8_t reverser{};
    std::uint8_t brake{};
    float independent{};
    bool sanding = false;
    bool ep_brake = false;
    float ep_target{};
};
[[nodiscard]] Bytes encode_driver_control(const DriverControl& control);
[[nodiscard]] std::optional<DriverControl> decode_driver_control(ByteView body);

} // namespace openrts::net

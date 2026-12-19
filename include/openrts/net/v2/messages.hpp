#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <openrts/net/v2/codec.hpp>
#include <openrts/net/v2/ids.hpp>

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
inline constexpr std::uint32_t revision = 2;
inline constexpr std::uint32_t oldest_revision = 1;
// The revision from which the server alone couples and cuts trains.
inline constexpr std::uint32_t structure_by_server_revision = 2;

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
};

[[nodiscard]] std::string_view message_name(std::uint32_t type) noexcept;

enum class Role : std::uint8_t { player = 0, console = 1 };

struct Hello {
    std::uint32_t oldest = oldest_revision;
    std::uint32_t newest = revision;
    std::string program; // "openRTS 0.72.0": for the journal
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
};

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
// caller with `echo` and how many it reached. The channel and the addressee
// are for the train radio's fuller model (closed channels, the shunting
// radio within a station, a call to one dispatcher): the server takes the
// train channel alone so far, a call to one nick goes to him alone.
enum class RadioChannel : std::uint32_t {
    train = 0, // the train radio's channel: the trains and the dispatchers (all there is so far)
};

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
[[nodiscard]] Bytes encode(const CouplingAsk& m);
[[nodiscard]] Bytes encode(const CutAsk& m);
[[nodiscard]] Bytes encode(const StructureRefused& m);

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
[[nodiscard]] std::optional<CouplingAsk> decode_coupling_ask(ByteView body);
[[nodiscard]] std::optional<CutAsk> decode_cut_ask(ByteView body);
[[nodiscard]] std::optional<StructureRefused> decode_structure_refused(ByteView body);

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

// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/server/game_server.hpp>

#include <openrts/mods/train_spawn.hpp>

#include <openrts/assets/route_content.hpp>
#include <openrts/server/console.hpp>
#include <openrts/server/server_log.hpp>
#include <openrts/server/voice_recorder.hpp>

#include <openrts/net/datagram.hpp>
#include <openrts/net/v2/clock.hpp>
#include <openrts/net/v2/messages.hpp>
#include <openrts/net/v2/signalling.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cctype>
#include <random>
#include <cmath>
#include <cstdio>
#include <deque>
#include <limits>
#include <set>

#include <openrts/core/core.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/net/packages.hpp>
#include <openrts/net/play.hpp>
#include <openrts/net/world.hpp>
#include <openrts/simulation/joint_items.hpp>
#include <openrts/simulation/track_traveller.hpp>
#include <openrts/simulation/signals.hpp>
#include <openrts/simulation/signal_reading.hpp>
#include <openrts/simulation/electrification.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/simulation/train.hpp>
#include <openrts/simulation/train_route.hpp>
#include <openrts/simulation/car_data.hpp>
#include <openrts/simulation/cargo.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/simulation/dispatcher.hpp>
#include <openrts/simulation/job_pool.hpp>
#include <openrts/simulation/speed_limits.hpp>
#include <openrts/simulation/train_run.hpp>
#include <openrts/simulation/train_lights.hpp>
#include <openrts/trainplugin/legacy_driver.hpp>
#include <openrts/formats/cargo.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/formats/cab_description.hpp>
#include <openrts/simulation/electronic_map.hpp>
#include <openrts/simulation/state_text.hpp>
#include <openrts/ui/cargo_text.hpp>
#include <openrts/ui/text.hpp>
#include <sstream>

#include <cstring>
#include <zlib.h>

namespace openrts::server {

namespace {

using net::Package;
using ui::tr;
using ui::trf;
constexpr std::uint16_t P(const Package p) { return net::id(p); }

constexpr std::uint16_t protocol_version = 101;

// Whether two route requests ask the same way: the end, the points, the
// branches, the direction and (since 2026-12-03: a shunting order stops
// short of cars a train route is refused for) the order's kind.
// Is a place short of where a route begins, on the track the route begins on? The train that has it rolled
// back: it has not run off its route (testers 2026-12-26: a standing train's route was dropped so, its exit
// signal's route left locked).
bool before_leg(const simulation::RouteLeg& leg, const std::uint32_t node, const double offset) {
    if (leg.spans.empty() || leg.spans.front().node != node) return false;
    const auto& first = leg.spans.front();
    return first.forward ? offset < first.from : offset > first.from;
}

bool same_request(const GameServer::RouteRequest& a, const GameServer::RouteRequest& b) {
    const auto same = [](const simulation::TrackLocation& x, const simulation::TrackLocation& y) {
        return x.node == y.node && std::abs(x.offset - y.offset) < 0.01;
    };
    if (a.rear_first != b.rear_first || a.branches != b.branches || a.via.size() != b.via.size() || a.end.has_value() != b.end.has_value() ||
        a.shunting != b.shunting || a.invitation != b.invitation)
        return false;
    if (a.end && !same(*a.end, *b.end)) return false;
    // A route without a train's start signal.
    if (a.from.has_value() != b.from.has_value() || (a.from && (!same(*a.from, *b.from) || a.from->forward != b.from->forward))) return false;
    for (std::size_t i = 0; i < a.via.size(); ++i) {
        if (!same(a.via[i], b.via[i])) return false;
    }
    return true;
}
constexpr std::uint16_t kind_static = 0;
constexpr std::uint16_t kind_player = 1;
constexpr std::uint16_t kind_traffic = 2;
constexpr std::uint16_t kind_loose = 3;
// A train's sound, look and lights reach players within this of it
// (rts_server.exe audience 4, 0x442E10).
constexpr double look_range = 3000.0;
// Without a place for this long a train's extrapolation stops (rts1.exe: 5 s).
constexpr double place_timeout = 5.0;
// A player's train stopped for the others when his connection was lost:
// back with its speed then when he comes back within this many seconds
// (request 2026-12-23-8, testers: a game ended by a crash, the train back
// standing), later standing.
constexpr double owner_back_reach = 300.0;
// The fast motion of a train the server runs: 10 times a second, as an
// openRTS player sends his own by TCP (net_session.cpp).
constexpr double motion_every = 0.1;
// What the server said again though nothing changed, less often
// (2026-12-25, its sending by kind measured; ServerOptions::lean_sending,
// off: all as before): the place of a train it
// steps that stands where it last said goes to openRTS's players again
// every standing_place_every, not every 1.5 s (RTS's players get it as
// before); the whole looks of a train it runs (each car's lights and pipe
// ends, its pantographs and engine) go again every own_whole_every, not
// every 5 s: they went on each change, come with the world and with a
// train's look asked for, and are sent whole at once when its cars change.
constexpr double standing_place_every = 15.0;
constexpr double own_whole_every = 30.0;
// Less often only what has been the same for this long (2026-12-26): after
// a change (it stopped, was put elsewhere, its cars changed, the server
// took it to run) its place and its looks go on as before, every 1.5 s and
// 5 s. The first after a change may have been for nothing: openRTS draws
// a train by its fast motion for 2 s more, so the place told at a stop
// alone would leave it drawn wrong until the next.
constexpr double told_as_before_for = 8.0;
// rts_server.exe lowers a standing train's state: "Включен" 480 s after it
// stopped, "Холодный" 1 200 s after (0x40DCDC, live capture 2026-11-05).
constexpr double warm_after = 480.0;
constexpr double cold_after = 1200.0;
// Flood limits per 5-s window (rts_server.exe's defaults: 1 000 packages a
// second, 500 sound packages a second).
constexpr double flood_window = 5.0;
// A train's owner asked for its look (state_request) at most so often.
constexpr double look_ask_every = 2.0;
// A push (openrts_push) taken only from a pusher's train with an end so near
// the pushed end (m, straight), by the server's copies: their positions lag
// (RTS's every 1.5 s), a ghost kilometres off does not pass.
constexpr double push_reach = 100.0;
constexpr std::uint32_t flood_all = 5000;
constexpr std::uint32_t flood_sound = 2500;
// A protocol v2 client is judged by its rate over half a minute, not by a
// burst (2026-12-20: at the event of 2026-12-19 clients whose link had
// stalled sent what waited at once when it moved again, 5 000 packages in
// 5 s, and were kicked). A bucket each that fills at its rate up to its
// burst, a package (a message) taking one, its bytes their number: empty,
// it floods. RTS's own rates; 30 s of them at once.
constexpr double v2_rate_all = 1000.0;
constexpr double v2_burst_all = 30000.0;
constexpr double v2_rate_sound = 500.0;
constexpr double v2_burst_sound = 15000.0;
constexpr double v2_rate_bytes = 1024.0 * 1024.0;
constexpr double v2_burst_bytes = 32.0 * 1024.0 * 1024.0;
// The chat (net/voice.hpp): at most chat_most lines a player in chat_window
// s (more dropped), the last chat_kept to everyone kept for those who come
// later. The voice: at most voice_most frames a second a speaker (50 is a
// talk's), and voice_burst at once: what a stalled link held comes together
// (until 2026-12-27 counted by the second, so of a dispatcher's second of
// TCP retries only 10 frames came through); a talk whose frames stopped
// coming for voice_quiet s frees its listeners' channel.
constexpr double chat_window = 10.0;
constexpr std::uint32_t chat_most = 8;
constexpr std::size_t chat_kept = 30;
constexpr double voice_most = 60.0;
constexpr double voice_burst = 100.0;
constexpr double voice_quiet = 0.5;
// A route by signals waits for its junctions this long at most (s).
constexpr double waiting_route_limit = 600.0;
// Approach locking (the ЭЦ's, 2026-12-03): a route given up while its
// train approaches it keeps the junctions the train could still run onto
// this long at most (s; the usual МРЦ / БМРЦ delays of the artificial
// release, 3 min a train route, 1 min a shunting one). Those it could run
// onto (2026-12-06; before, every junction of the route not passed yet,
// its train within 1.5 km of the first: a segment cancelled held all of
// its 40 km, and a standing train's route laid anew held the ones under
// its rear 3 minutes, the routes to and from its track waiting, testers):
// the ones ahead of its leading end it cannot stop short of as fast as it
// goes, this margin over its driver's reaction and its braking at this
// deceleration; none while it stands.
constexpr double release_train = 180.0;
constexpr double release_shunting = 60.0;
// A route cancelled with no train at its signal: its junctions held this
// long still (ЭЦ: 3-5 s, testers 2026-12-10).
constexpr double release_quick = 4.0;
constexpr double stop_margin = 10.0;   // m
constexpr double stop_reaction = 5.0;  // s
constexpr double stop_braking = 0.4;   // m/s²
constexpr double standing_speed = 0.5; // m/s
// How far ahead a train going at `speed` (m/s) could still run, the
// signal ahead closing in front of it (m); below 0 when it stands.
[[nodiscard]] double stop_reach(const double speed) {
    const double v = std::abs(speed);
    if (v < standing_speed) return -1.0;
    return stop_margin + v * stop_reaction + v * v / (2.0 * stop_braking);
}
// A shunting order or a reception by the invitation signal onto an
// occupied track ends this short of the first car (m).
constexpr double stop_short = 5.0;
// Routes without a train (the ДСП console's step 4а, 2026-12-03): kept
// with the trains' routes under ids of their own from here on (a train's
// id never comes so high), the dispatcher's number added to it.
constexpr std::uint32_t free_route_base = 0xF0000000u;
[[nodiscard]] constexpr bool is_free_route(const std::uint32_t id) noexcept {
    return id >= free_route_base;
}
// A train standing over the start signal of a route without a train by at
// most this (m) takes it, not stands in its way.
constexpr double free_route_start = 3.0;

// The stretch of a route's way between its distances `from` and `to`, as
// the consoles' spans (vector nodes in its travel order).
std::vector<net::ConsoleRouteSpan> route_spans(const simulation::RouteLeg& leg, const double from, const double to) {
    std::vector<net::ConsoleRouteSpan> out;
    for (const auto& span : leg.spans) {
        const double a = (std::max)(from, span.start);
        const double b = (std::min)(to, span.start + span.length());
        if (b <= a) continue;
        const double o1 = span.forward ? span.from + (a - span.start) : span.from - (a - span.start);
        const double o2 = span.forward ? span.from + (b - span.start) : span.from - (b - span.start);
        out.push_back({.node = span.node, .forward = span.forward, .from = o1, .to = o2});
    }
    return out;
}

net::Bytes framed(const std::uint16_t id, const net::ByteView body) {
    net::WireWriter w;
    w.frame(id, body);
    return w.take();
}

template <class Fill>
net::Bytes package(const std::uint16_t id, Fill fill) {
    net::WireWriter w;
    w.begin(id);
    fill(w);
    w.end();
    return w.take();
}

net::Bytes code_only(const std::uint16_t code) {
    net::WireWriter w;
    w.u16(code);
    return w.take();
}

std::string utf8(const std::u16string_view text) { return net::to_utf8(text); }

std::string base64_encode(const std::vector<std::uint8_t>& data) {
    static constexpr char table[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((data.size() + 2) / 3 * 4);
    for (std::size_t i = 0; i < data.size(); i += 3) {
        const std::uint32_t n = (std::uint32_t{data[i]} << 16) | (i + 1 < data.size() ? std::uint32_t{data[i + 1]} << 8 : 0u) |
                                (i + 2 < data.size() ? std::uint32_t{data[i + 2]} : 0u);
        out += table[(n >> 18) & 63];
        out += table[(n >> 12) & 63];
        out += i + 1 < data.size() ? table[(n >> 6) & 63] : '=';
        out += i + 2 < data.size() ? table[n & 63] : '=';
    }
    return out;
}

// The steady clock in microseconds (protocol v2's pings).
std::uint64_t steady_us() {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

// Protocol v2's keep-alive (docs/net-protocol-v2.md item 13): a ping every
// 2 s; a connection silent for ServerOptions::silence_limit (45 s) is let
// go, one whose TCP is silent for tcp_stall_limit while its UDP came within
// udp_alive s at once.
constexpr double ping_period = 2.0;
constexpr double udp_alive = 3.0;
// Every train's structure version to the v2 users this often.
constexpr double digest_period = 5.0;

// Absolute metres of a route place (x east, z north).
struct Flat {
    double x{}, z{};
};
Flat flat(const std::int32_t tile_x, const std::int32_t tile_z, const double x, const double z) {
    return {tile_x * 2048.0 + x, tile_z * 2048.0 + z};
}

} // namespace

struct GameServer::User {
    std::uint32_t id{};
    std::u16string nick;
    std::string address;
    bool console = false;      // logged in as the dispatcher's console (0x4500)
    bool host = false;         // the host of a user-hosted room: a player with dispatcher powers
    bool assistant = false;    // an assistant host the host made: the same dispatcher powers
    [[nodiscard]] bool dispatches() const noexcept { return console || host || assistant; }
    net::RadioZone radio_zone; // a dispatcher's, his console's (net/voice.hpp); none: the whole route
    net::RadioZone station_zone; // the station radio's, their console's; none: as radio_zone
    // The radio's channels their openRTS hears (v2::RadioChannels, a bit each); not said: the train radio's.
    std::uint32_t radio_heard = net::radio_channel_bit(net::RadioChannel::train);
    [[nodiscard]] bool on(const net::RadioChannel channel) const noexcept { return (radio_heard & net::radio_channel_bit(channel)) != 0; }
    [[nodiscard]] const net::RadioZone& zone_of(const net::RadioChannel channel) const noexcept {
        return channel == net::RadioChannel::station && !station_zone.empty() ? station_zone : radio_zone;
    }
    ConnectionId connection{}; // 0: not connected
    bool playing = false;      // has the snapshot
    bool played = false;       // had it once: may come back with no train (RTS +92 bit 1)
    std::optional<net::Bytes> position; // the last player_pos body (44 bytes)
    bool openrts = false;      // said openrts_hello: takes openRTS's own packages
    std::uint16_t features{};  // its hello's (net::openrts_feature_*)
    [[nodiscard]] bool views() const noexcept { return openrts && (features & net::openrts_feature_car_view) != 0; }
    // An owner of trains, not a helper (net::openrts_feature_owners).
    [[nodiscard]] bool owners() const noexcept { return openrts && (features & net::openrts_feature_owners) != 0; }
    // The train an owner was told stands with its openRTS away (owner_away), 0 none.
    std::uint32_t away_told{};
    // His rights for other players on his trains, by nick (HelperKind::
    // rights; his openRTS sends them again after each hello), and a guest's
    // aboard another's train (net::rights_*) with the car he came in by.
    std::map<std::u16string, std::uint8_t> grants;
    std::uint8_t guest_rights{};
    std::uint32_t guest_seat{};
    std::uint64_t udp_token{}; // the positions by UDP offered with it (0: not)
    // Protocol v2 (docs/net.md, "Protocol v2"): he speaks it; his program as
    // his hello names it; when anything last came from him; the server's
    // pings (every ping_period s, the last one's number) and the round trip
    // the last pong measured (ms, -1 none yet).
    bool v2 = false;
    std::uint32_t revision{}; // the v2 revision agreed (0: RTS's protocol)
    std::string program;
    double heard{};
    double ping_at{};
    std::uint64_t ping_sequence{};
    double round_trip_ms = -1.0;
    // Revision 3 (step 2): when the server last answered his ask for a
    // train's looks from its keeping (the server's clock), and the trains he
    // asked for again within look_ask_every of that: answered once it is up.
    std::map<std::uint32_t, double> looks_given;
    std::set<std::uint32_t> looks_owed;
    // Revision 5: the players whose place he had with their name since he
    // logged in; their places go to him without it after (v2::PlayerAt).
    std::set<std::uint32_t> names_told;
    // A helper (docs/server.md, "Helpers"): the train he asked to help on,
    // its engineer not yet answering, or the train he helps on and whose it
    // was then (the help ends when it is another's).
    std::uint32_t asking{}, helping{}, helping_owner{};
    // At the controls of a train the server runs: the car whose cab he is
    // in (helper_input watch), 0xFFFFFFFF none: a cut takes him with it.
    std::uint32_t watch_car = 0xFFFFFFFFu;
    double window_start{};
    std::uint32_t window_all{}, window_sound{};
    // Protocol v2's buckets (v2_rate_*; bucket_all < 0: not filled yet).
    double bucket_at{};
    double bucket_all = -1.0, bucket_sound{}, bucket_bytes{};
    // When anything last came by TCP and by UDP (TCP stuck while UDP comes).
    double tcp_heard{};
    double udp_heard = -1.0e9;
    // Flood control: RTS's two counters in 5-s windows for RTS's protocol,
    // the buckets for v2. True: too many.
    bool flooding(const double now, const bool sound, const std::size_t bytes) {
        if (!v2) {
            if (now - window_start >= flood_window) {
                window_start = now;
                window_all = window_sound = 0;
            }
            ++window_all;
            if (sound) ++window_sound;
            return window_all > flood_all || window_sound > flood_sound;
        }
        if (bucket_all < 0.0) {
            bucket_all = v2_burst_all;
            bucket_sound = v2_burst_sound;
            bucket_bytes = v2_burst_bytes;
            bucket_at = now;
        }
        const double dt = std::max(0.0, now - bucket_at);
        bucket_at = now;
        bucket_all = std::min(v2_burst_all, bucket_all + dt * v2_rate_all) - 1.0;
        bucket_sound = std::min(v2_burst_sound, bucket_sound + dt * v2_rate_sound) - (sound ? 1.0 : 0.0);
        bucket_bytes = std::min(v2_burst_bytes, bucket_bytes + dt * v2_rate_bytes) - static_cast<double>(bytes);
        return bucket_all < 0.0 || bucket_sound < 0.0 || bucket_bytes < 0.0;
    }
    // Chat and voice (net/voice.hpp): his chat lines in the last
    // chat_window s; the voice frames he may send now (voice_most a second,
    // voice_burst at once); his talks put together, their last frames for
    // the datagrams after them, their number for the listeners; his talk now
    // (its frames, the most who heard it at once); the talks he hears now
    // (the speaker: when his last frame went), at most net::voice_channels.
    double chat_start{};
    std::uint32_t chat_count{};
    double voice_at{};
    double voice_left = voice_burst;
    net::VoiceCollector voice_in;
    net::VoiceHistory voice_said;
    std::uint8_t voice_talk{};
    std::uint32_t talk_frames{}, talk_heard{};
    // The selector: who heard his last frame and when (a talk's end comes
    // after the button's own message: it goes to them).
    std::vector<std::uint32_t> selector_heard;
    double selector_at = -1e9;
    std::map<std::uint32_t, double> hearing;
    double call_at = -1e9; // his last radio call taken (net::v2::radio_call_interval)
    bool chat_told = false; // the chat's history sent (once: his openRTS says hello again in the game)
    [[nodiscard]] bool chats() const noexcept { return console || (openrts && (features & net::openrts_feature_chat) != 0); }
    [[nodiscard]] bool hears() const noexcept { return console || (openrts && (features & net::openrts_feature_voice) != 0); }

    [[nodiscard]] std::optional<Flat> where() const {
        if (!position || position->size() < 28) return std::nullopt;
        net::WireReader r(*position);
        r.skip(12);
        const auto tile_x = r.i16();
        const auto tile_z = r.i16();
        const auto x = r.f32();
        r.f32();
        const auto z = r.f32();
        return flat(tile_x, tile_z, x, z);
    }
    // His place as his player_pos has it (a voice heard directly comes from it).
    [[nodiscard]] std::optional<net::VoicePlace> place() const {
        if (!position || position->size() < 28) return std::nullopt;
        net::WireReader r(*position);
        r.skip(12);
        net::VoicePlace p;
        p.tile_x = r.i16();
        p.tile_z = r.i16();
        p.x = r.f32();
        p.y = r.f32();
        p.z = r.f32();
        return p;
    }
};

struct GameServer::Train {
    net::SnapshotTrain record;
    // The server's copy on its network (run.train; null when it could not be
    // made): its players' trains moved by their positions, a train the
    // server runs itself (by_server) stepped here.
    simulation::TrainRun run;
    // The server runs it (docs/car-architecture.md step 5 part 6): its
    // physics and its DLLs here, their hand from the console (and its
    // engineer, a helper of the server's, later).
    bool by_server = false;
    // Nobody's (no player's, not run by the server, not TRAFFIC): stepped
    // here as a standing body since 2026-12-14 (step 3, every motion on the
    // server), asleep till something moves it (step_own_trains).
    bool loose_here = false;
    // Its derailed cars last told (0x4636 from the server, a train it
    // steps), and when its own state is next kept (a train it runs).
    std::size_t derailed_sent = 0;
    double next_own_state = 0.0;
    // Its DLL host's restarts (restart_dlls): when, the last minute's; given
    // up after too many (its DLLs not started again till it is taken anew).
    std::deque<double> dll_restarts;
    bool dlls_given_up = false;
    // Protocol v2 (publish_structures): its structure's version (0: never
    // published) and the fingerprint of its cars it was published with.
    std::uint64_t version{};
    std::uint64_t structure_hash{};
    // The dispatcher's choice for it (run_by_server's `chosen`): kept over
    // the setting when it is given to a player (2026-11-30: chosen "its
    // player's openRTS", given again, the server took it).
    std::optional<bool> run_choice;
    std::unique_ptr<trainplugin::LegacyDriver> dlls;
    double next_pos = 0.0;    // the server's clock: its next train_pos
    double next_motion = 0.0; // and its next fast motion (a train it runs)
    // Its place as openRTS's players last had it by train_pos, and when (a
    // standing train's unchanged place goes every standing_place_every).
    std::optional<net::TrainPos> place_sent;
    double place_sent_at = -1.0e9;
    // When its place last changed; when its cars did, or the server took it
    // to run: both told as before for a while after (told_as_before_for).
    double place_changed_at = -1.0e9, looks_changed_at = -1.0e9;
    // Its cabs the server's helpers are in (helper_input watch, the
    // engineer of a train the server runs too): until when (the server's
    // clock); the cab's and the libraries' sound triggers since the cab was
    // last sent; the last sent, packed, and when.
    std::map<std::size_t, double> watched;
    std::map<std::size_t, std::vector<std::uint16_t>> cab_triggers;
    std::map<std::size_t, std::vector<std::vector<std::uint16_t>>> aux_triggers;
    struct CabSent {
        net::Bytes packed;
        double at = -1.0;
    };
    std::map<std::size_t, CabSent> cab_sent;
    // Its sounds and look as an owner's openRTS sends them (6c): its cars'
    // exterior triggers of the steps since the last sent; the values and
    // the views last sent; when the next are due.
    std::vector<std::vector<std::uint32_t>> ext_triggers;
    std::vector<std::array<float, 9>> values_sent;
    std::vector<std::vector<std::uint8_t>> lights_sent;
    std::vector<int> ends_sent;
    // Its passenger doors (0x45FC): each car's doors' GlobalIDs by .sd
    // index (its shape's description, read once), the groups last sent.
    std::vector<std::vector<std::uint32_t>> door_ids;
    std::vector<std::uint8_t> doors_sent;
    // Each car's pantographs and engine as last sent (car_state), and when
    // all are sent again (a player who came later sees them).
    std::vector<std::pair<std::uint8_t, bool>> looks_sent;
    double next_looks_whole = 0.0;
    // Protocol v2 step 2 (docs/net-protocol-v2.md items 4 and 5): its
    // player's motion put on the server's clock as it came (0x45EE
    // restamped). Its looks as they last went out are kept by its cars
    // (Impl::car_kept).
    net::v2::SenderClock motion_clock;
    double next_values = 0.0, next_view = 0.0, next_view_whole = 0.0, next_cars = 0.0;
    // A coupling's items that take time, on a train the server runs: an end
    // cock opened for its test shut again (joint_item::cocks_shut), a
    // coupling fixed (joint_item::repair), at `at` on the server's clock.
    struct JointTimer {
        std::uint32_t car{};
        bool front = false;
        int item{};
        double at{};
    };
    std::vector<JointTimer> joint_timers;
    std::uint32_t owner{};                  // user id, 0 none
    std::uint32_t number{};
    bool category_by_hand = false;          // record.subtype set by hand (set_category), not by its number and cars
    double placed_at = -1.0;                // when record.pos last came (server clock)
    double stood_at = -1.0;                 // when it last came to a stand
    // Its owner's connection lost while it ran: its speed then and when
    // (owner_back_reach), -1 none; any position after it ends that.
    float left_speed = 0.0f;
    double left_at = -1.0;
    bool count_warned = false;              // a position with another car count noted
    std::u16string waiting_owner;           // given to this nick when he logs in (a placement put back)
    net::Bytes own_state;                   // its owner's openRTS's state of it (0x45FB), kept and given back
    std::uint32_t own_states = 0;           // how many have come (ask_train_state waits for the next)
    std::int8_t last_sign = 0;              // the way it last moved (-1 rear first, +1 ahead, 0 never)
    float motion_speed = 0.0f;              // its speed in its owner's last motion (0x45EE), along its car list
    double motion_at = -1.0;                // when that came (server clock), -1 never
    std::uint8_t rear_cab = 0xFF;           // its openRTS driver's cab end (0x45EE), 0xFF unknown
    std::uint16_t cab_car = 0xFFFF;         // the car he drives from (0x45EE), 0xFFFF unknown
    // A part cut off without its host's cab (2026-12-12): STATIC, nobody's,
    // once its host's openRTS sent its place after the cut (`release_from`,
    // the server's clock) and it stands; at `release_by` anyway.
    double release_from = -1.0;
    double release_by = -1.0;
    // Its other owners (docs/train-owners.md; besides `owner`, whose openRTS
    // runs it, or the server for a train it runs): players whose trains it
    // took in (the handover, 2026-11-30), the ones the dispatcher added, the
    // players given a train the server runs. The car each sits in (its uid,
    // the last cab he was in), and his train's number and kind for the part
    // with it, should it be cut off (0: the train's). An owner with
    // openrts_feature_owners stays one while away and is seated again when
    // he and the train's openRTS are in the game; an older openRTS is a
    // helper and leaves the list with its help.
    struct Owner {
        std::uint32_t user{};
        std::uint32_t seat{};
        std::uint32_t number{};
        std::uint16_t subtype{};
    };
    std::vector<Owner> owners;
    [[nodiscard]] Owner* owner_entry(const std::uint32_t user) {
        const auto it = std::find_if(owners.begin(), owners.end(), [&](const Owner& o) { return o.user == user; });
        return it == owners.end() ? nullptr : &*it;
    }
    [[nodiscard]] const Owner* owner_entry(const std::uint32_t user) const { return const_cast<Train*>(this)->owner_entry(user); }
    // Its head and its way, two things (2026-11-29, testers). The head is
    // the end it is driven from: the dispatcher's (true: its last car's end;
    // RTS's ТЧД "Голова сзади"), else the end its driver's active cab faces
    // (2026-12-20: the cab and its facing, not the car it is in: a
    // one-section engine may have a cab at each end; the cab he sat down in,
    // not one he walks through); the server only sees cars. With no active
    // cab told (none yet, or he is up: the client tells none), the last one
    // told stays, and with none ever, the way it last moved. The way,
    // standing: the dispatcher's (true: backing, away from its head), else
    // head first. Both the dispatcher's go with a coupling or a cut (another
    // car list) and when its driver turns to another cab (Impl::set_cab);
    // his way once it moves. The routes already laid keep their own way.
    std::optional<bool> head_set;
    std::optional<bool> backing_set;
    [[nodiscard]] bool moving() const { return record.pos && std::abs(record.pos->speed) > 0.01f; }
    [[nodiscard]] std::optional<bool> head_at_rear() const {
        if (head_set) return head_set;
        if (rear_cab != 0xFF) return rear_cab != 0;
        return std::nullopt;
    }
    // The way it runs for its routes: moving, its speed's sign (along its
    // car list); standing, from its head (backing: from the other end),
    // else the way it last moved.
    [[nodiscard]] bool rear_first() const {
        if (moving()) return record.pos->speed < 0.0f;
        return next_rear_first();
    }
    // The way it goes next, as standing: what a TRAFFIC train the server
    // drives goes (turned on the move, it stands first).
    [[nodiscard]] bool next_rear_first() const {
        const auto head = head_at_rear();
        if (head) return *head != backing_set.value_or(false);
        if (backing_set) return *backing_set;
        return last_sign < 0;
    }
    // A TRAFFIC train the server drives (docs/server.md, "Traffic"): the
    // console's flags as RTS's server keeps them (+79): bit 1 going ("Начать
    // движение" / "Остановить", 0x4505), bit 2 its way turned ("Изменить
    // направление", 0x4506), bit 6 coupling allowed ("Разрешить прицепку",
    // 0x4509). Driven here while TRAFFIC, nobody's and on the track: its run
    // kinematic, a TrafficDriver, run.line.
    std::uint8_t traffic_flags = 0;
    // Its top speed (m/s) and rates (m/s^2) as the consoles set them
    // ("Задать скорость", 0x4508); 0: its own (default_traffic_settings).
    float traffic_top{}, traffic_acceleration{}, traffic_deceleration{};
    std::optional<float> hump_most; // GameServer::hump_speed ...
    bool hump_even = false;
    [[nodiscard]] bool traffic_going() const { return (traffic_flags & 0x02u) != 0; }
    [[nodiscard]] bool traffic_couples() const { return (traffic_flags & 0x40u) != 0; }
    [[nodiscard]] bool traffic_driven() const { return run.line.has_value(); }
    // Moving: 1 head first, 2 backing, 3 its head unknown; 0 standing.
    [[nodiscard]] std::uint8_t motion() const {
        if (!moving()) return 0;
        const auto head = head_at_rear();
        if (!head) return 3;
        return (record.pos->speed < 0.0f) == *head ? 1 : 2;
    }
    // Its leading end, facing the way it runs (rear_first): where its routes
    // start from, what "coming this way" means. The consist's front is only
    // its first car's end; a train driven from its rear cab runs the other
    // way (2026-11-29: such a train on a stretch counted as going away, and
    // a route by signals was sought from its first car first).
    [[nodiscard]] std::optional<simulation::TrackLocation> leading_end() const { return end_facing(rear_first()); }
    [[nodiscard]] std::optional<simulation::TrackLocation> end_facing(const bool rear) const {
        if (!run.train || !run.train->placed()) return std::nullopt;
        if (rear) {
            if (const auto end = run.train->rear_end()) return simulation::TrackLocation{end->node(), end->offset(), !end->forward()};
        } else if (const auto end = run.train->front_end()) {
            return simulation::TrackLocation{end->node(), end->offset(), end->forward()};
        }
        return std::nullopt;
    }
};

struct GameServer::Impl {
    simulation::TrackNetwork& network;
    simulation::SignalSystem* signals;
    // The trains it runs itself (step 5 part 6): the content (set_content),
    // the world their step reads (made with the first), the step's clock.
    const core::Vfs* vfs = nullptr;
    core::VirtualPath route;
    // The build hash of a route built from an openRTS project (its
    // route.orc), told to the players in the hello's answer.
    std::optional<net::RouteHash> route_hash;
    std::unique_ptr<simulation::SpeedLimits> limits;
    std::unique_ptr<simulation::Dispatcher> dispatcher;
    // The line for them on a route without sections (as a client's openRTS
    // has it: Electrification::load), else the dispatcher's (electro).
    std::unique_ptr<simulation::Electrification> own_line;
    // The route database (the server's, set_content) for the DLLs' ALSN
    // (its signal units by TDB item) and openRTS's КЛУБ's electronic map,
    // made with the first train the server runs.
    const formats::RouteDatabase* route_database = nullptr;
    std::vector<std::int32_t> item_unit;
    std::unique_ptr<simulation::ElectronicMap> electronic_map;
    bool route_data_made = false;
    // The approach bell (ring_approaches): each signal object's kind from
    // its units in the route database (1 a home signal: UnitFlags bit 0, as
    // the installed routes mark their Н, Ч, НД, ЧД...; 2 automatic block:
    // bit 4), made at the first step; each train's first two NORMAL objects
    // ahead of its leading end at the last step (none: UINT32_MAX).
    std::vector<std::uint8_t> object_kind;
    bool object_kind_made = false;
    struct ApproachSeen {
        std::array<std::uint32_t, 2> ahead{};
        // The last bell: its home signal's object, its section, when; a
        // train standing at a signal, its place jittering across it, rings
        // the same once in 2 minutes.
        std::uint32_t home = 0xFFFFFFFFu;
        std::uint8_t section = 0;
        double rung_at = -1e9;
    };
    std::map<std::uint32_t, ApproachSeen> approach_seen;
    double run_clock = 0.0; // s of the game stepped
    double late_noted = -100.0;
    double run_due = 0.0;   // s not yet stepped
    // The threaded tick (ServerOptions::tick_threads): the pool the trains
    // it runs step on, made at the first step that wants more than one
    // thread; and how long the steps took (GameServer::tick_times), s.
    std::unique_ptr<simulation::JobPool> jobs;
    struct StepTimes {
        std::uint64_t steps = 0, late = 0;
        double total = 0.0, worst = 0.0, dlls = 0.0, world = 0.0, feed = 0.0, exchange = 0.0;
        std::size_t trains = 0;
    } step_times;
    double step_times_said = -1.0; // OPENRTS_SERVER_TICK_TRACE's last line, run_clock
    // The pushes its trains put into players' trains (N s by the pushed
    // train and its end, true: the front), sent to their owners every
    // 0.1 s of run_clock from pushes_since (openrts_push).
    std::map<std::pair<std::uint32_t, bool>, double> pushes_out;
    double pushes_since = -1.0;
    // The world the trains it runs read, made with the first: the route's
    // own limit (its .trk SpeedLimit, as a player's openRTS has it; without
    // it the limits ahead were 0, and the DLLs' КЛУБ and САУТ stood at 43 and
    // 0, 2026-11-30, Kuban) and the dispatcher step_world wants.
    void make_run_world() {
        if (!limits) {
            float route_limit = 0.0f;
            if (vfs) {
                const auto definition = formats::load_route_definition(*vfs, route);
                if (definition.ok()) route_limit = definition.speed_limit;
            }
            limits = std::make_unique<simulation::SpeedLimits>(network, route_limit);
        }
        if (!dispatcher) dispatcher = std::make_unique<simulation::Dispatcher>(network);
    }
    // How far the end of the route laid for train `id` (its own, or one
    // without a train it took) is ahead of its leading end, when it goes the
    // route's way (`rear_first`); nothing without one.
    [[nodiscard]] std::optional<double> route_end_ahead(const std::uint32_t id, const GameServer::Train& t, const bool rear_first) const {
        if (!t.run.train || !t.run.train->placed()) return std::nullopt;
        for (const auto& [rid, held] : routes) {
            if (rid != id && !(is_free_route(rid) && held.bound == id)) continue;
            if (held.rear_first != rear_first) continue;
            const auto lead = rear_first ? t.run.train->rear_end() : t.run.train->front_end();
            if (!lead) return std::nullopt;
            if (const auto at = held.leg.locate(lead->node(), lead->offset())) return (std::max)(0.0, held.leg.length() - *at);
        }
        return std::nullopt;
    }
    // The line (set_electrification): what the dispatcher set, by substation
    // (off, V; <= 0 the file's) and electrosection id (its source), and the
    // trains' loads by substation << 32 | phase, by user: W, when told.
    simulation::Electrification* electro = nullptr;
    std::map<std::uint32_t, std::pair<bool, float>> substation_told;
    std::map<std::uint32_t, std::int16_t> section_told;
    // «Ток по маршруту» (route_supply): pieces of track at a station of two
    // kinds of current given a source by a train's route, node << 32 | piece.
    std::map<std::uint64_t, std::int16_t> piece_told;
    // The track retarders the dispatchers set: by (ref ID, point) the
    // setting (%), and when each changed (its log line once it settles).
    std::map<std::pair<std::uint32_t, std::uint32_t>, float> retarder_told;
    std::map<std::pair<std::uint32_t, std::uint32_t>, double> retarder_changed;
    // The industry's statistics, and the cargo kinds that name the codes
    // of the cars' loads (RTS's, then openRTS's own from the content).
    IndustryStats industry;
    formats::CargoKinds cargo_kinds;
    // Where the cars go to be worked (set_industries), looked over every
    // second and after an order.
    std::unique_ptr<CarDestinations> destinations;
    double destinations_at = -1.0;
    std::shared_ptr<const industry::RouteIndustries> industries; // the route's, with no exits
    std::vector<simulation::TrafficExit> exits;                  // the places of set_exits
    bool random_destinations = false;
    std::mt19937 chance{std::random_device{}()};
    void make_destinations() {
        destinations = std::make_unique<CarDestinations>(industries ? industries : std::make_shared<const industry::RouteIndustries>());
        if (!works.empty()) destinations->set_works(works.works());
        choose_at_random();
    }
    void choose_at_random() {
        if (!destinations) return;
        destinations->set_random(random_destinations ? industry::Random([this](const std::size_t n) { return std::uniform_int_distribution<std::size_t>(0, n - 1)(chance); })
                                                     : industry::Random());
    }
    // The open stores' stocks (set_stores), and each as last told to the
    // players, in thousandths.
    industry::StoreStocks stores;
    std::vector<std::uint32_t> stores_told;
    double stores_at = -1.0;
    [[nodiscard]] net::v2::StoreAt store_now(const std::size_t i) const {
        const auto& place = stores.stores()[i].place;
        return {.tile_x = place.tile_x, .tile_z = place.tile_z, .uid = place.uid, .share = static_cast<std::uint32_t>(std::lround(stores.share(i) * 1000.0))};
    }
    // The route's works (set_works); each stock as last told to the players,
    // kg; whether they were told of the works at all.
    industry::WorksStocks works;
    std::vector<std::vector<std::uint64_t>> works_told;
    bool works_whole_told = true;
    double works_at = -1.0;
    std::vector<bool> works_stores; // by open store: a works' own
    [[nodiscard]] static std::vector<industry::StoreLoad> store_loads(const std::span<const IndustryStats::Load> loads) {
        std::vector<industry::StoreLoad> out;
        for (const auto& load : loads) out.push_back({.cargo = load.cargo, .mass = load.mass_kg});
        return out;
    }
    // Car `car` of the train had `before` on it and has `now`: at the pickup
    // its player's game names, or (a game from before 2026-12-30) by the
    // nearest of a works.
    void work_works(const Train& t, const std::uint32_t car, const std::optional<net::OpenrtsCarCargo::Pickup>& pickup, const bool may_name,
                    const std::span<const IndustryStats::Load> before, const std::span<const IndustryStats::Load> now) {
        if (works.empty()) return;
        if (pickup) {
            if (const auto at = works.at(pickup->tile_x, pickup->tile_z, pickup->uid)) (void)works.worked(*at, store_loads(before), store_loads(now));
            return;
        }
        if (may_name || !t.run.train || !t.run.train->placed()) return;
        const auto centres = t.run.train->car_centres();
        if (car >= centres.size()) return;
        const auto at = centres[car].pose();
        (void)works.worked_near(at.tile_x * simulation::tile_size + at.x, at.tile_z * simulation::tile_size + at.z, store_loads(before), store_loads(now));
    }
    // Car `car` of the train had `before` on it and has `now`.
    void work_stores(const Train& t, const std::uint32_t car, const std::span<const IndustryStats::Load> before,
                     const std::span<const IndustryStats::Load> now) {
        if (stores.empty() || !t.run.train || !t.run.train->placed()) return;
        const auto centres = t.run.train->car_centres();
        if (car >= centres.size()) return;
        const auto at = centres[car].pose();
        const auto of = [](const std::span<const IndustryStats::Load> loads) {
            std::vector<industry::StoreLoad> out;
            for (const auto& load : loads)
                if (!load.own || load.cargo != IndustryStats::unnamed_cargo) out.push_back({.cargo = load.cargo, .mass = load.mass_kg});
            return out;
        };
        (void)stores.worked(of(before), of(now), at.tile_x * simulation::tile_size + at.x, at.tile_z * simulation::tile_size + at.z);
    }
    [[nodiscard]] static CarDestinations::Train destination_train(const std::uint32_t id, const GameServer::Train& t) {
        return {.id = id, .cars = &t.record.cars, .cargo = &t.record.cargo, .run = t.run.train.get()};
    }
    struct LoadTold {
        float power{};
        double at{};
    };
    std::map<std::uint64_t, std::map<std::uint32_t, LoadTold>> loads;
    std::map<std::uint32_t, User> users;
    std::map<std::uint32_t, std::vector<net::Bytes>> state_parts; // a train's 0x45FB as it comes, by train
    // Trains whose owner was asked for its state now (ask_train_state):
    // when, how many states it had then, the note.
    struct StateAsk {
        double at{};
        std::uint32_t states{};
        std::string note;
    };
    std::map<std::uint32_t, StateAsk> state_asks;
    // Cars being handed over (openrts_handover_ask), by the train they go
    // into: who from and to, why, the taken-in train's number and kind, the
    // packages as they came.
    struct Handover {
        std::uint32_t from{}, to{};
        std::uint8_t why{};
        std::uint32_t number{};
        std::uint16_t subtype{};
        double asked{};
        std::vector<net::Bytes> parts;
    };
    std::map<std::uint32_t, Handover> handovers;
    std::map<ConnectionId, std::uint32_t> by_connection; // logged in
    std::map<ConnectionId, std::string> fresh;           // connected, no login yet: address
    std::set<ConnectionId> dropped;                      // let go (let_go), its closed() not yet come
    // Protocol v2: the cars' lasting numbers (net/v2/ids.hpp), the trains
    // whose structure was published (their last version: those gone get a
    // train_gone), when the digest went last.
    net::v2::IdCounter<net::v2::CarId> car_numbers;
    std::map<std::uint32_t, std::uint64_t> published;
    // The looks the server keeps for those who come later (keep_look), by
    // the car's lasting number (2026-12-25; by the train and the car's place
    // in it before, forgotten when the train's cars changed): a coupling or
    // a cut moves cars between trains and their looks go with them, nobody
    // asked. Of each car as its packages last went: its whole view
    // (openrts_car_view; whether the car was turned in its train then: its
    // pipe ends are by the train's front), its pantographs and engine
    // (car_state), its sound values and sound state, an RTS owner's lights
    // one by one (car_light, by the light), its byte of the train's
    // passenger doors. A car no train has any more is forgotten
    // (publish_structures).
    struct CarKept {
        net::Bytes view, state, values, sound;
        std::map<std::uint32_t, net::Bytes> lights;
        std::optional<std::uint8_t> doors;
        bool view_turned = false;
    };
    std::map<std::uint64_t, CarKept> car_kept;
    double digest_at = 0.0;
    // Refusals of packages not the sender's to write, told at most once a
    // minute per (user, package): when last.
    std::map<std::pair<std::uint32_t, std::uint16_t>, double> refusals_told;
    std::map<std::uint32_t, std::uint32_t> refused; // by user
    // Per-car packages dropped as stale (their stamp's version not the
    // train's), by user; told at most once a minute per (user, package).
    std::map<std::uint32_t, std::uint32_t> stale;
    std::map<std::pair<std::uint32_t, std::uint16_t>, double> stale_told;
    std::map<std::uint32_t, Train> trains;
    // The server's world's cars (car_registry.hpp): each car's CarId, made
    // when its train is added, retired when it is deleted.
    // Never shared with a client's world.
    simulation::CarRegistry cars;
    // What is set for a car alone over its file's values, by its lasting
    // number (car_data.hpp); the cars it changed for, until asked.
    simulation::CarDataStore car_data;
    std::vector<std::uint64_t> car_data_changes;
    // The cars that weigh otherwise than their files say, by their lasting
    // numbers: what the players' openRTS loaded on them or took out of them
    // (0x461C) is in the server's own run of them too (2026-12-27: a train it
    // ran weighed the same loaded and unloaded). `file`: the definition the car
    // has without it, its file's or its own (car_data). A copy stays while the
    // car is there: its train and its DLLs' host read it.
    struct Laden {
        const formats::WagonDefinition* file = nullptr;
        std::unique_ptr<formats::WagonDefinition> own;
    };
    std::map<std::uint64_t, Laden> laden;
    [[nodiscard]] const formats::WagonDefinition* file_definition(const std::uint64_t car, const formats::WagonDefinition* now) const {
        const auto it = laden.find(car);
        return it == laden.end() ? now : it->second.file;
    }
    // Car `i` of train `t` weighed again. `afresh`: its own data changed.
    void weigh_car(GameServer::Train& t, const std::size_t i, const bool afresh = false) {
        if (!t.run.train || i >= t.run.train->cars().size() || i >= t.record.cars.size()) return;
        const auto number = t.record.cars[i].lasting;
        const auto* now = t.run.train->cars()[i].definition;
        const auto* own_data = car_data.definition(number);
        const auto* file = own_data ? own_data : file_definition(number, now);
        if (!file) return;
        float change = 0.0f;
        bool emptied = false;
        for (const auto& body : t.record.cargo) {
            net::WireReader r(body);
            if (r.u32() != t.record.id || r.u32() != i || !r.ok()) continue;
            const auto loads = net::placement_loads(net::ByteView(body).subspan(8));
            if (!loads) continue;
            change = simulation::mass_over_file(*loads, file->own_load);
            emptied = file->own_load > 0.0f && std::any_of(loads->begin(), loads->end(), [](const simulation::CarLoad& l) { return l.own() && l.mass <= 0.0f; });
        }
        if (change == 0.0f && !emptied && !laden.contains(number)) return;
        auto& one = laden[number];
        if (!one.own) one.own = std::make_unique<formats::WagonDefinition>(*file);
        else if (afresh || one.file != file) *one.own = *file;
        one.file = file;
        one.own->mass = (std::max)(file->mass + change, 1.0f);
        formats::put_forces(*one.own, formats::pair_forces(*file, emptied));
        t.run.train->set_car_definition(i, one.own.get());
    }
    void weigh_cars(GameServer::Train& t) {
        for (std::size_t i = 0; i < t.record.cars.size(); ++i) weigh_car(t, i);
    }
    // The mods' say on a train before it is built (set_spawning).
    std::function<void(TrainDraft&)> spawning;
    std::uint32_t next_user = 1;
    // Each junction's branch as last told to the players (any change by the
    // server's own trains goes out too).
    std::map<std::uint32_t, std::uint32_t> told_branch;
    double next_junction_check = 0.0;
    std::size_t junction_resync = 0; // the next junction told again (all of them over and over)
    std::set<std::uint32_t> locked; // junction nodes the dispatcher locked
    // Routes the dispatcher set, by train: the leg and its junctions with
    // their distances along it, held until the train's rear has passed.
    struct HeldRoute {
        simulation::RouteLeg leg;
        std::vector<std::pair<std::uint32_t, double>> junctions; // node, distance
        bool rear_first = false; // laid from the rear (0x4619's flag)
        bool ended = false;      // the head has run past its end
        float sent = -2.0f;      // the distance left last sent (0x4619)
        double send_at = 0.0;
        std::vector<std::uint32_t> opened; // the signal units it opened
        // A shunting order: its units held at RESTRICTING (the white), each
        // with its distance along the leg, closed once the head passes it.
        bool shunting = false;
        // A reception by the invitation signal (2026-12-03): its units held
        // at STOP_AND_PROCEED (RTS's white invitation) as a shunting order's.
        bool invitation = false;
        std::vector<std::pair<std::uint32_t, double>> shunt_units;
        std::uint64_t sim_train{}; // the train's signal mode set SHUNT for the order (0 none)
        // A route without a train (is_free_route): the train that took it,
        // its cars onto its way (0 none yet), and how it is named.
        std::uint32_t bound{};
        std::string label;
    };
    std::map<std::uint32_t, GameServer::RouteRequest> requests; // train -> the map's request of its route
    // One route system (GameServer::RouteSystem): the route's interlocking,
    // asked for every way; null: the server's routes are their own.
    GameServer::RouteSystem* route_system = nullptr;
    // The interlocking's level crossings (set_level_crossings), as told last.
    std::vector<net::v2::LevelCrossingAt> level_crossings;
    // The codes in the rails under the trains' ends (rail_codes_now): now, and as the players were told.
    struct Rails {
        simulation::RailCodes now;
        net::v2::TrainRailCodes told;
        double told_at = 0.0;
        bool there = false;
    };
    std::map<std::uint32_t, Rails> rails;
    [[nodiscard]] bool interlocked(const std::uint32_t junction) const { return route_system && route_system->owns_junction(junction); }
    std::string way_text; // what the interlocking was asked for the way held last (hold_free_leg's result)
    bool way_as_shunting = false; // the way refused last would stand as a shunting order (RouteSystem::Answer)
    // A route opens its manual signals facing the train (0x40918C: not those
    // whose aspect the dispatcher picked), the signals being run as
    // rts_server.exe runs them.
    // Whether a unit has a placed head on the route's way facing it.
    bool unit_on(const std::uint32_t unit, const HeldRoute& route) const {
        if (!signals) return false;
        for (const auto& head : signals->heads()) {
            if (!head.placed || signals->unit_of_item(head.track_item) != unit) continue;
            std::size_t span = 0;
            const auto at = route.leg.locate(head.node, head.offset, 0, &span);
            if (at && span < route.leg.spans.size() && route.leg.spans[span].forward == head.forward) return true;
        }
        return false;
    }
    // How far along a route's way a unit's head facing the train is.
    std::optional<double> unit_along(const std::uint32_t unit, const HeldRoute& route) const {
        if (!signals) return std::nullopt;
        for (const auto& head : signals->heads()) {
            if (!head.placed || signals->unit_of_item(head.track_item) != unit) continue;
            std::size_t span = 0;
            const auto at = route.leg.locate(head.node, head.offset, 0, &span);
            if (at && span < route.leg.spans.size() && route.leg.spans[span].forward == head.forward) return at;
        }
        return std::nullopt;
    }
    // How far along its route's way a train's leading end is.
    std::optional<double> train_along(const std::uint32_t tid, const HeldRoute& route) const {
        const auto* t = train(route_train(tid, route));
        if (!t || !t->run.train || !t->run.train->placed()) return std::nullopt;
        const auto end = route.rear_first ? t->run.train->rear_end() : t->run.train->front_end();
        if (!end) return std::nullopt;
        return route.leg.locate(end->node(), end->offset(), 0.5);
    }
    // The first train signal (a NORMAL head facing the train) on a route's
    // way past `from` (m along it), nothing when none is.
    [[nodiscard]] std::optional<double> next_signal_along(const HeldRoute& route, const double from) const {
        if (!signals) return std::nullopt;
        std::optional<double> best;
        for (const auto& head : signals->heads()) {
            if (!head.placed || !head.type || head.type->function != formats::SignalFunction::normal) continue;
            std::size_t span = 0;
            const auto at = route.leg.locate(head.node, head.offset, 0, &span);
            if (!at || span >= route.leg.spans.size() || route.leg.spans[span].forward != head.forward || *at <= from + 0.5) continue;
            if (!best || *at < *best) best = at;
        }
        return best;
    }
    // Where the train's own section on its route ends: the junctions
    // between its leading end and the next train signal on the way are
    // the ones it runs over whatever any signal shows (an ЭЦ holds them
    // till the train has passed them; testers 2026-12-10, Ильичевск-1: the
    // train past the home signal, its route laid anew through another
    // track, a junction thrown just ahead of it). Nothing when no signal
    // is left on the way (stop_reach alone then) or the train is not on it.
    [[nodiscard]] std::optional<double> section_end(const std::uint32_t tid, const HeldRoute& route) const {
        const auto head = train_along(tid, route);
        if (!head) return std::nullopt;
        return next_signal_along(route, *head);
    }
    // Whether a route's junction at `at` along its way is held against
    // being thrown: the train could not stop short of it (can_reach), or it
    // is in the train's own section (section_end).
    [[nodiscard]] bool held_ahead(const std::uint32_t tid, const HeldRoute& route, const double at) const {
        if (can_reach(tid, route, at)) return true;
        const auto head = train_along(tid, route);
        if (!head || at <= *head) return false;
        const auto end = section_end(tid, route);
        return end && at < *end;
    }
    // Whether a junction of a train's set route at `at` along its way is
    // still ahead of the train (not passed; all of them when the train is
    // not on the way yet).
    [[nodiscard]] bool not_passed(const std::uint32_t tid, const HeldRoute& route, const double at) const {
        const auto head = train_along(tid, route);
        return !head || at > *head;
    }
    // A signal's approach (ЭЦ; a train in it is "at the signal": the route
    // from it, cancelled, held 3 minutes, 1 a shunting one): the block
    // section just before it (testers 2026-12-10: "in the simulator, just
    // before the signal"; no longer one where that section is shorter than
    // a braking way). Where along a way the routes a train at the signal
    // `first` (m along it) is in or at end: the next train signal past it,
    // the way's end past it when none is left.
    [[nodiscard]] double approached_end_from(const HeldRoute& route, const double first) const {
        return next_signal_along(route, first).value_or(route.leg.length() + 1.0);
    }
    // The same for a train on the way at `from` (m along it): at the first
    // train signal ahead of it; nothing when none stands ahead (stop_reach
    // alone then).
    [[nodiscard]] std::optional<double> approached_end(const HeldRoute& route, const double from) const {
        const auto first = next_signal_along(route, from);
        if (!first) return std::nullopt;
        return approached_end_from(route, *first);
    }
    // A train at a route's start signal (ЭЦ, testers 2026-12-10): any of
    // its cars in the signal's approach, the block section just before it
    // (going back from it along the junctions as they stand to the train
    // signal before it), whatever its speed. Whether its rear is the end
    // nearer the signal.
    struct Approach {
        std::uint32_t train{};
        bool rear_leads = false;
    };
    [[nodiscard]] std::optional<Approach> train_at_start(const HeldRoute& route) const {
        if (route.leg.spans.empty() || !signals) return std::nullopt;
        struct Seen {
            std::uint32_t id{};
            std::vector<Covered> cars;
            const simulation::Train* sim{};
        };
        std::vector<Seen> seen;
        for (const auto& [id, t] : trains) {
            if (t.run.train && t.run.train->placed()) seen.push_back({id, extent(*t.run.train), t.run.train.get()});
        }
        if (seen.empty()) return std::nullopt;
        const auto& first = route.leg.spans.front();
        simulation::TrackTraveller walk(network, first.node, first.from, !first.forward);
        constexpr double step = 2.0;
        constexpr double farthest = 10000.0;
        for (double done = 0.0; done <= farthest;) {
            for (const auto& s : seen) {
                const bool here = std::any_of(s.cars.begin(), s.cars.end(), [&](const Covered& c) {
                    return c.node == walk.node() && walk.offset() >= c.low - 0.5 && walk.offset() <= c.high + 0.5;
                });
                if (!here) continue;
                const auto front = s.sim->front_end(), rear = s.sim->rear_end();
                const auto gap = [&](const auto& end) {
                    return end && end->node() == walk.node() ? std::abs(end->offset() - walk.offset()) : 1e9;
                };
                return Approach{s.id, gap(rear) < gap(front)};
            }
            const auto moved = walk.move(step, simulation::JunctionMode::probe);
            if (moved.moved <= 0.0) break;
            done += moved.moved;
            if (!moved.ok()) break;
            // A train signal facing the route's way passed going back: the
            // approach ends there.
            for (const auto& head : signals->heads()) {
                if (!head.placed || !head.type || head.type->function != formats::SignalFunction::normal) continue;
                if (head.node != walk.node() || head.forward == walk.forward() || std::abs(head.offset - walk.offset()) > step * 0.5 + 0.01) continue;
                if (done >= 1.0) return std::nullopt;
            }
        }
        return std::nullopt;
    }
    // A new way for a train that would throw a junction its set route holds
    // and it has not passed: refused, the route to be cancelled first (ЭЦ:
    // a junction in a set route, train or shunting, is not thrown, train or
    // not, till the route is cancelled or released; testers 2026-12-10).
    [[nodiscard]] std::optional<std::string> own_route_thrown(const std::uint32_t tid, const simulation::RouteLeg& leg) const {
        const auto own = routes.find(tid);
        if (own == routes.end()) return std::nullopt;
        for (const auto& j : leg.junctions) {
            const auto* state = network.junction(j.junction);
            if (!state || state->selected == j.branch) continue;
            for (const auto& [node, at] : own->second.junctions) {
                if (node == j.junction && not_passed(tid, own->second, at))
                    return trf("junction %u is on train %s's route: cancel it first", j.junction, train_label(tid).c_str());
            }
        }
        return std::nullopt;
    }
    // A unit given up (its route closes it, or the train ahead passed it):
    // another train's route runs through it, that train short of it, so it
    // is that route's now and stays (or is) open for it. rts_server.exe
    // closes only the open ones along what is left of a route; 2026-11-29:
    // trains one after another on one route (МЦД, 5-7 minutes apart), the
    // first's route ending or laid again closed the next one's signal, red
    // in front of it for a few seconds. Its script still shows what the
    // blocks give: STOP while the train ahead is in them.
    bool take_over(const std::uint32_t unit, const HeldRoute* from) {
        for (auto& [tid, other] : routes) {
            if (&other == from || other.shunting || other.invitation) continue;
            const auto at = unit_along(unit, other);
            if (!at) continue;
            // A route without a train not taken yet: no train on it, every
            // unit on it is short of none.
            const bool untaken = is_free_route(tid) && other.bound == 0;
            const auto head = untaken ? std::optional<double>{-1.0e9} : train_along(tid, other);
            if (!head || *at < *head + 2.0) continue;
            if (std::find(other.opened.begin(), other.opened.end(), unit) == other.opened.end()) other.opened.push_back(unit);
            note(is_free_route(tid) ? trf("signal unit %u kept open for route %s (no train)", unit, train_label(tid).c_str())
                                    : trf("signal unit %u kept open for train %s's route", unit, train_label(tid).c_str()));
            return true;
        }
        return false;
    }
    // A train's route laid anew (its next segment, another route): the units
    // the old one opened that the new one runs through stay open, taken over;
    // only the rest close (2026-11-28: closed and opened again, an exit still
    // ahead of the train went red for a moment, the КЛУБ braking on КЖ).
    void replace_route(HeldRoute& route, HeldRoute& old) {
        std::vector<std::uint32_t> kept;
        std::erase_if(old.opened, [&](const std::uint32_t unit) {
            if (signals && signals->unit_mode(unit) == simulation::UnitMode::open && unit_on(unit, route)) {
                kept.push_back(unit);
                return true;
            }
            return false;
        });
        close_signals(old);
        open_signals(route);
        route.opened.insert(route.opened.end(), kept.begin(), kept.end());
    }
    void open_signals(HeldRoute& route) {
        if (!signals || !signals->dispatched()) return;
        std::set<std::uint32_t> done;
        for (const auto& head : signals->heads()) {
            const auto unit = signals->unit_of_item(head.track_item);
            if (!head.placed || !unit || done.contains(*unit)) continue;
            std::size_t span = 0;
            const auto at = route.leg.locate(head.node, head.offset, 0, &span);
            if (!at || span >= route.leg.spans.size() || route.leg.spans[span].forward != head.forward) continue;
            done.insert(*unit);
            if (route_system && route_system->owns_unit(*unit)) continue; // the interlocking opens it by its route
            if (signals->unit_mode(*unit) != simulation::UnitMode::manual || signals->unit_pinned(*unit)) continue;
            if (route.shunting || route.invitation) {
                // The shunting white: RESTRICTING where its type has it; the
                // invitation: STOP_AND_PROCEED.
                signals->hold_aspect(*unit, route.shunting ? formats::SignalAspect::restricting : formats::SignalAspect::stop_and_proceed, false);
                route.shunt_units.emplace_back(*unit, *at);
                continue;
            }
            signals->set_unit_mode(*unit, simulation::UnitMode::open);
            route.opened.push_back(*unit);
        }
    }
    // The dispatcher's segments (station routes, 0x450B) in their queue's
    // order (rts_server.exe's list at dword_54C630).
    struct Segment {
        std::uint32_t id{};
        std::uint32_t train{};
        std::size_t route{}; // StationRoutes::routes() index
        bool reverse = false, hold = false, reversed = false;
        std::uint32_t priority{};
        std::uint8_t state{};
        const StationRoutes::Path* path = nullptr; // the path it was set by (+36)
        std::uint16_t thrown{};
        float length{};
        bool left = false; // state 4 announced: dropped at the next step
        double laid_to = -1.0; // set part of the way: how far along its leg the train's route was laid
        // Why it waits (waiting or set part of the way), as the consoles
        // show it under the segment: its kind (0 it does not, 1 its turn
        // has not come, 2 the one before holds it, 3 something is in its
        // way: noted in the log once per key, the key without the seconds
        // left). 2026-12-05: segments waited without a word, their
        // junctions held by routes given up, and the dispatchers took it
        // for the signalling broken.
        std::uint8_t waits_kind = 0;
        std::string waits, waits_key;
    };
    std::vector<Segment> segments;
    const StationRoutes* station_routes = nullptr;
    [[nodiscard]] const StationRoutes::Route& route_of(const Segment& s) const { return station_routes->routes()[s.route]; }
    [[nodiscard]] static const simulation::RouteLeg* leg_of(const StationRoutes::Path* path, const bool reverse) {
        if (!path) return nullptr;
        const auto& leg = reverse ? path->backward : path->forward;
        return leg ? &*leg : nullptr;
    }
    // The route points it runs from and to.
    [[nodiscard]] std::optional<std::size_t> start_point(const Segment& s) const {
        return s.reverse ? route_of(s).end : route_of(s).start;
    }
    [[nodiscard]] std::optional<std::size_t> end_point(const Segment& s) const {
        return s.reverse ? route_of(s).start : route_of(s).end;
    }
    // A segment ending where a stretch begins (its end point's "leads onto a
    // stretch"), along its way `leg`: the stretch's far end, the next route
    // point beyond (the next station's, before its home signal), when a
    // train signal on the stretch faces the train with its unit manual, so
    // that only a route opens it: the train's route then goes on to there,
    // as a dispatcher's hand route to the next station's entry does. Testers
    // 2026-12-21 (Novokuznetsk, Тальжино — Томусинская, track 2 run the wrong
    // way): the route database leaves the wrong way's signals manual (the
    // right way's are automatic block), the train's route ended at the
    // station's exit and the stretch's block sections stayed shut, no cab
    // codes on a free stretch, until the next station's reception route was
    // set too (not queued yet, waiting there, or held by "hold the next").
    // After the stretch's direction is turned for a train its block works as
    // the right way's. Nothing when the block works by itself that way (an
    // automatic block, Kuban's both ways) or no such stretch is found within
    // `reach` m.
    [[nodiscard]] std::optional<simulation::TrackLocation> stretch_end(const Segment& s, const simulation::RouteLeg& leg, const double reach) const {
        if (!station_routes || !signals || !signals->dispatched()) return std::nullopt;
        const auto end = end_point(s);
        const auto& points = station_routes->points();
        if (!end || !(points[*end].data->flags & point_flag::stretch)) return std::nullopt;
        const auto at = leg.at(leg.length());
        if (!at) return std::nullopt;
        const auto far = station_routes->point_beyond(network, *at, reach, end);
        if (!far) return std::nullopt;
        const auto& place = points[*far].place1 ? points[*far].place1 : points[*far].place2;
        if (!place) return std::nullopt;
        simulation::PathPlan plan;
        plan.name = "stretch";
        plan.start = *at;
        plan.points = {{.kind = simulation::PlanPointKind::end, .node = place->node, .offset = place->offset}};
        const auto built = simulation::build_route(network, plan);
        if (!built.ok() || built.legs.size() != 1 || built.legs[0].length() <= 0.5) return std::nullopt;
        const auto& way = built.legs[0];
        for (const auto& head : signals->heads()) {
            if (!head.placed || !head.type || head.type->function != formats::SignalFunction::normal) continue;
            std::size_t span = 0;
            const auto along = way.locate(head.node, head.offset, 0, &span);
            if (!along || span >= way.spans.size() || way.spans[span].forward != head.forward) continue;
            const auto unit = signals->unit_of_item(head.track_item);
            if (unit && signals->unit_mode(*unit) == simulation::UnitMode::manual) return way.at(way.length());
        }
        return std::nullopt;
    }
    // The train's segment before `index` in the queue (0x46A06C).
    [[nodiscard]] std::optional<std::size_t> previous_segment(const std::size_t index) const {
        for (std::size_t i = index; i-- > 0;) {
            if (segments[i].train == segments[index].train) return i;
        }
        return std::nullopt;
    }
    // The vector nodes other trains than `train` stand on (a route goes
    // round them).
    [[nodiscard]] std::set<std::uint32_t> occupied_by_others(std::uint32_t train) const;
    // Where a train stands on the server's network: per vector node, the
    // stretch it covers.
    struct Covered {
        std::uint32_t node{};
        double low{}, high{};
    };
    [[nodiscard]] std::vector<Covered> extent(const simulation::Train& train) const {
        std::vector<Covered> out;
        const auto rear = train.rear_end();
        if (!rear) return out;
        auto node = rear->node();
        auto offset = rear->offset();
        bool forward = rear->forward();
        double remaining = train.length();
        for (int guard = 0; guard < 200 && remaining > 1e-6; ++guard) {
            const auto* info = network.node(node);
            if (!info) break;
            const double available = forward ? info->length - offset : offset;
            const double take = (std::min)(available, remaining);
            out.push_back(forward ? Covered{node, offset, offset + take} : Covered{node, offset - take, offset});
            remaining -= take;
            if (remaining <= 1e-6) break;
            simulation::MoveStop stop = simulation::MoveStop::completed;
            const auto step = simulation::next_vector_node(network, node, forward, stop);
            if (!step) break;
            node = step->node;
            forward = step->forward;
            const auto* next = network.node(node);
            offset = forward ? 0.0 : (next ? next->length : 0.0);
        }
        return out;
    }
    // Whether a train covers any of the leg between leg distances `from` and `to`.
    [[nodiscard]] bool covers(const std::vector<Covered>& covered, const simulation::RouteLeg& leg, const double from, const double to) const {
        for (const auto& span : leg.spans) {
            const double a = (std::max)(from, span.start);
            const double b = (std::min)(to, span.start + span.length());
            if (b < a) continue;
            const double o1 = span.forward ? span.from + (a - span.start) : span.from - (a - span.start);
            const double o2 = span.forward ? span.from + (b - span.start) : span.from - (b - span.start);
            const double low = (std::min)(o1, o2), high = (std::max)(o1, o2);
            for (const auto& c : covered) {
                if (c.node == span.node && c.high >= low && c.low <= high) return true;
            }
        }
        return false;
    }
    // Other trains' cars on a way: where they are first met from leg
    // distance `from` on, and whose (2026-12-03: a route was laid through
    // the cars on the track it ended on, the search leaving the end's node
    // to it, and through a train ahead on the track it started on).
    struct Met {
        double at{};
        std::uint32_t train{};
    };
    [[nodiscard]] std::optional<Met> first_met(const std::uint32_t train, const simulation::RouteLeg& leg, const double from = 0.0) const {
        std::optional<Met> best;
        for (const auto& [id, t] : trains) {
            if (id == train || !t.run.train || !t.run.train->placed()) continue;
            for (const auto& c : extent(*t.run.train)) {
                for (const auto& span : leg.spans) {
                    if (span.node != c.node) continue;
                    const double low = (std::max)((std::min)(span.from, span.to), c.low);
                    const double high = (std::min)((std::max)(span.from, span.to), c.high);
                    if (high < low) continue;
                    const double near = span.start + (span.forward ? low - span.from : span.from - high);
                    if (near + (high - low) < from) continue;
                    const double at = (std::max)(near, from);
                    if (!best || at < best->at) best = Met{at, id};
                }
            }
        }
        return best;
    }
    // A head that parts track sections: a main or shunting signal (an ЭЦ's
    // insulated joints stand at them), not a distant signal, a repeater or
    // an info sign.
    [[nodiscard]] static bool parts_sections(const simulation::SignalHead& head) {
        if (!head.placed) return false;
        if (!head.type) return true;
        return head.type->function == formats::SignalFunction::normal || head.type->function == formats::SignalFunction::shunting;
    }
    // The leg distances of the signals on a way, either direction: where
    // its track sections end (the ЭЦ's, by the insulated joints at them).
    [[nodiscard]] std::vector<double> section_ends(const simulation::RouteLeg& leg) const {
        std::vector<double> out;
        if (!signals) return out;
        for (const auto& head : signals->heads()) {
            if (!parts_sections(head)) continue;
            if (const auto at = leg.locate(head.node, head.offset)) out.push_back(*at);
        }
        std::sort(out.begin(), out.end());
        return out;
    }
    // Another train in the rest of the section a way ends in: from its end
    // on, on that vector node, to the next signal or the node's end (none
    // when it ends at a signal).
    [[nodiscard]] std::optional<std::uint32_t> beyond_end(const std::uint32_t train, const simulation::RouteLeg& leg) const {
        if (leg.spans.empty()) return std::nullopt;
        const auto& last = leg.spans.back();
        const auto* info = network.node(last.node);
        if (!info) return std::nullopt;
        double stop = last.forward ? info->length : 0.0;
        if (signals) {
            for (const auto& head : signals->heads()) {
                if (!parts_sections(head) || head.node != last.node) continue;
                const double ahead = last.forward ? head.offset - last.to : last.to - head.offset;
                if (ahead < -0.5) continue;
                if (ahead <= 2.0) return std::nullopt; // it ends at a signal
                stop = last.forward ? (std::min)(stop, head.offset) : (std::max)(stop, head.offset);
            }
        }
        const double low = (std::min)(last.to, stop), high = (std::max)(last.to, stop);
        for (const auto& [id, t] : trains) {
            if (id == train || !t.run.train || !t.run.train->placed()) continue;
            for (const auto& c : extent(*t.run.train)) {
                if (c.node == last.node && c.high >= low && c.low <= high) return id;
            }
        }
        return std::nullopt;
    }
    // A way to leg distance `length`: its spans, junctions and marks there.
    [[nodiscard]] static simulation::RouteLeg cut_leg(const simulation::RouteLeg& leg, const double length) {
        simulation::RouteLeg out;
        for (const auto& s : leg.spans) {
            if (s.start >= length) break;
            auto kept = s;
            if (s.start + s.length() > length) {
                const double keep = length - s.start;
                kept.to = s.forward ? s.from + keep : s.from - keep;
            }
            out.spans.push_back(kept);
        }
        for (const auto& j : leg.junctions) {
            if (j.distance <= length) out.junctions.push_back(j);
        }
        for (const auto& m : leg.marks) {
            if (m.distance < length) out.marks.push_back(m);
        }
        auto end = leg.marks.empty() ? simulation::RouteMark{.kind = simulation::RouteMarkKind::end} : leg.marks.back();
        end.distance = length;
        out.marks.push_back(end);
        return out;
    }
    // A way fitted to the other trains on it, by its kind (the ЭЦ's track
    // sections, cut at the signals on it): why not, if not. A train route:
    // none on it, nor in the rest of the section it ends in. A shunting
    // order, a reception by the invitation signal: none in an earlier
    // section; the way cut `stop_short` m short of the cars in the last.
    [[nodiscard]] std::optional<std::string> fit_to_occupancy(const std::uint32_t train, simulation::RouteLeg& leg,
                                                              const GameServer::RouteKind kind) const {
        const double length = leg.length();
        double last_section = 0.0; // where the section it ends in begins
        for (const auto at : section_ends(leg)) {
            if (at < length - 2.0) last_section = (std::max)(last_section, at);
        }
        // A route without a train (`train` 0): the train over its start
        // signal takes it.
        const auto met = first_met(train, leg, train == 0 ? free_route_start : 0.0);
        if (met && met->at < last_section)
            return trf("train %s stands on the way, %.0f m ahead", train_label(met->train).c_str(), met->at);
        if (kind == GameServer::RouteKind::train) {
            const auto in_end = met ? std::optional<std::uint32_t>{met->train} : beyond_end(train, leg);
            if (in_end)
                return trf("train %s stands on the track it ends on: a shunting order, or a reception by the invitation signal",
                           train_label(*in_end).c_str());
            return std::nullopt;
        }
        if (!met) return std::nullopt;
        const double cut = met->at - stop_short;
        if (cut < 1.0) return trf("train %s stands right ahead: no way to set", train_label(met->train).c_str());
        leg = cut_leg(leg, cut);
        return std::nullopt;
    }
    // Its end or cancellation closes those still open (0x4098F4).
    void close_signals(const HeldRoute& route) {
        if (!signals || !signals->dispatched()) return;
        for (const auto unit : route.opened) {
            if (signals->unit_mode(unit) != simulation::UnitMode::open || take_over(unit, &route)) continue;
            signals->set_unit_mode(unit, simulation::UnitMode::manual);
        }
        for (const auto& [unit, _] : route.shunt_units) close_shunt(unit);
        // The train's signal mode back to normal (SetSignalMode NORMAL).
        if (route.sim_train != 0) signals->set_train_settings(route.sim_train, simulation::TrainSignalSettings{.mode = simulation::SignalMode::normal});
    }
    // A unit a shunting order held white: closed as its scripts close it
    // (manual, as a train route's signals close). Until 2026-12-13 STOP
    // held: on a route whose types light nothing at STOP (a mast's heads of
    // the other ways dark) the signal went dark, and the home signal before
    // it, its script taking the next at STOP, showed the invitation
    // aspect for a train route (testers 2026-12-12).
    void close_shunt(const std::uint32_t unit) {
        if (!signals || signals->unit_pinned(unit) || signals->unit_mode(unit) != simulation::UnitMode::manual) return;
        signals->set_unit_mode(unit, simulation::UnitMode::manual);
    }
    std::map<std::uint32_t, HeldRoute> routes;
    // Routes given up with their train approaching (ЭЦ's approach locking,
    // 2026-12-03: a cancel dropped everything at once, a train at speed in
    // front of the signal, its junctions free to throw under it): their
    // signals closed at once, the junctions the train could still run onto
    // held `left` s more, freed one by one behind the train's rear as a
    // route's are, and ahead of it once it can stop short of them
    // (stop_reach, 2026-12-06). Another train's way may not pass them; the
    // train's own route laid anew may, where they stand as it wants them
    // (it holds those then).
    struct Releasing {
        std::uint32_t train{};
        HeldRoute route; // the junctions still held, the way
        double left{};   // s
        bool had_junctions = false;
        // A way without junctions (onto a single-track stretch), kept
        // against routes coming the other way: its signals ahead of the
        // train as it was given up (along its way, m); the train stopping
        // short of one frees it.
        std::vector<double> stops;
        // A route without a train given up, the train coming to its start
        // signal (not on its way yet): looked for again once a second
        // (`next_check`), not met within its reach any more, freed.
        bool before_start = false;
        double next_check = 0.0;
        bool told = false; // said in the log (tell_new_releasing)
        // The train's own section's end on the way as it was given up
        // (section_end): the junctions before it stay held till the train
        // has passed them or the time is up, whatever its speed.
        double section_end = 0.0;
        // By ЭЦ's rule (testers 2026-12-10): held its whole time whatever
        // the train's speed, freed only behind its rear; `quick`, no train
        // at its signals (release_quick).
        bool firm = false;
        bool quick = false;
    };
    std::vector<Releasing> releasing;
    bool release_delay = true; // ServerOptions::release_delay
    // The route given up holding junction `node` against train `train`
    // passing it on `branch` (none: thrown at all): any other train's, or
    // the train's own the other way.
    [[nodiscard]] const Releasing* release_lock(const std::uint32_t node, const std::uint32_t train,
                                                const std::optional<std::uint32_t> branch) const {
        const auto* state = network.junction(node);
        for (const auto& r : releasing) {
            if (!this->train(r.train)) continue; // gone (dropped at the next step)
            for (const auto& [junction, _] : r.route.junctions) {
                if (junction != node) continue;
                if (r.train == train && branch && state && state->selected == *branch) break;
                return &r;
            }
        }
        return nullptr;
    }
    // Whether a route's train could still run onto the point `at` along its
    // way: ahead of its leading end, within stop_reach at its speed.
    [[nodiscard]] bool can_reach(const std::uint32_t tid, const HeldRoute& route, const double at) const {
        const auto* t = train(route_train(tid, route));
        if (!t || !t->run.train || !t->run.train->placed()) return false;
        const auto head = train_along(tid, route);
        return head && at > *head && at - *head <= stop_reach(t->run.train->speed());
    }
    // A train's route given up (cancelled, or laid anew as `kept`): the
    // junctions of it ahead of its train the train could still run onto
    // (stop_reach) and `kept` does not hold stay held, and its way against
    // routes coming the other way; none when it stands. Those it has
    // passed are not: the ones under it stay occupied by its cars. A way
    // without junctions given up stays kept unless the train can stop
    // short of a signal of it ahead. Its signals are the caller's; said
    // in the log by tell_new_releasing. The one made, if any.
    // Are the junctions of the section a train is in let go too? Without the delay, once it stands.
    [[nodiscard]] bool section_free(const double reach) const { return !release_delay && reach < 0.0; }
    Releasing* release_route(const std::uint32_t tid, const HeldRoute& old, const HeldRoute* kept) {
        // One route system: a way whose switches were all the interlocking's leaves nothing held here;
        // the interlocking cancels its routes with its own time delays.
        if (route_system && old.junctions.empty()) return nullptr;
        const auto* t = train(tid);
        if (!t || !t->run.train || !t->run.train->placed()) return nullptr;
        const auto head = train_along(tid, old);
        if (!head) return nullptr;
        const double reach = stop_reach(t->run.train->speed());
        Releasing r{.train = tid, .route = old, .left = old.shunting ? release_shunting : release_train, .had_junctions = !old.junctions.empty()};
        r.section_end = section_end(tid, old).value_or(*head);
        const auto is_kept = [&](const auto& j) {
            return kept && std::any_of(kept->junctions.begin(), kept->junctions.end(), [&](const auto& k) { return k.first == j.first; });
        };
        // A signal ahead on the way (ЭЦ, testers 2026-12-10): the route
        // the train is in and the ones from the signals it is at held their
        // whole time (firm), the rest of the way release_quick. Without the delay (release_delay off): only
        // what it cannot stop short of and its own section, below, and none of it once it stands.
        if (r.had_junctions && release_delay) {
            if (const auto limit = approached_end(old, *head)) {
                r.route.opened.clear();
                r.route.shunt_units.clear();
                r.route.sim_train = 0;
                r.firm = true;
                auto quick = r;
                quick.quick = true;
                quick.told = true;
                quick.left = release_quick;
                std::erase_if(r.route.junctions, [&](const auto& j) { return j.second <= *head || j.second >= *limit || is_kept(j); });
                std::erase_if(quick.route.junctions, [&](const auto& j) { return j.second <= *head || j.second < *limit || is_kept(j); });
                if (!quick.route.junctions.empty()) releasing.push_back(std::move(quick));
                if (r.route.junctions.empty()) return nullptr;
                releasing.push_back(std::move(r));
                return &releasing.back();
            }
        }
        for (const auto unit : old.opened) {
            if (const auto at = unit_along(unit, old); at && *at >= *head) r.stops.push_back(*at);
        }
        for (const auto& [_, at] : old.shunt_units) {
            if (at >= *head) r.stops.push_back(at);
        }
        r.route.opened.clear();
        r.route.shunt_units.clear();
        r.route.sim_train = 0;
        std::erase_if(r.route.junctions, [&](const auto& j) {
            if (j.second <= *head || (j.second - *head > reach && (j.second >= r.section_end || section_free(reach)))) return true;
            return kept && std::any_of(kept->junctions.begin(), kept->junctions.end(), [&](const auto& k) { return k.first == j.first; });
        });
        if (r.had_junctions) {
            if (r.route.junctions.empty()) return nullptr;
        } else {
            if (kept) return nullptr;
            for (const auto at : r.stops) {
                if (at - *head > reach) return nullptr;
            }
        }
        releasing.push_back(std::move(r));
        return &releasing.back();
    }
    void tell_releasing(Releasing& r) {
        r.told = true;
        note(trf("train %s approaches its route given up: junctions %s held %.0f s more", train_label(r.train).c_str(),
                 junction_list(r.route).c_str(), r.left));
    }
    // The routes given up not said yet: said once the train's new route
    // (if any) has taken back what it holds of them.
    void tell_new_releasing() {
        for (auto& r : releasing) {
            if (!r.told) tell_releasing(r);
        }
    }
    // A train's route laid anew: the junctions it holds are its own again.
    void trim_releasing(const std::uint32_t tid, const HeldRoute& kept) {
        for (auto it = releasing.begin(); it != releasing.end();) {
            if (it->train == tid) {
                std::erase_if(it->route.junctions, [&](const auto& j) {
                    return std::any_of(kept.junctions.begin(), kept.junctions.end(), [&](const auto& k) { return k.first == j.first; });
                });
                if (it->route.junctions.empty()) {
                    it = releasing.erase(it);
                    continue;
                }
            }
            ++it;
        }
    }
    [[nodiscard]] static std::string junction_list(const HeldRoute& route) {
        std::string out;
        for (const auto& [junction, _] : route.junctions) out += (out.empty() ? "" : ", ") + std::to_string(junction);
        return out.empty() ? std::string("-") : out;
    }
    // Routes by signals that waited for their junctions (another train's
    // route or a train on them, 2026-11-28: refused before, players asked
    // for them one after another as RTS's queue does): tried again each
    // second till set or cancelled.
    // Dropped when another route is laid or queued for the train, when it
    // changes hands, when it fails for another reason than busy junctions,
    // and after 10 minutes: a stale one set later over a newer route
    // (review of 2026-11-29).
    struct WaitingRoute {
        std::vector<std::vector<std::uint32_t>> stops;
        GameServer::RouteKind kind = GameServer::RouteKind::train;
        std::string why;
        double since{};
        std::uint32_t owner{};
        simulation::RouteLeg leg; // its way as planned, for the maps (renewed on each try)
    };
    void drop_waiting_route(const std::uint32_t train, const std::string& why) {
        if (waiting_routes.erase(train)) note(trf("train %s's waiting route dropped: %s", train_label(train).c_str(), why.c_str()));
    }
    std::map<std::uint32_t, WaitingRoute> waiting_routes;
    std::function<std::string(std::uint32_t)> signal_namer; // a TDB signal item's name (the route database's)
    double next_route_retry = 0.0;
    bool retrying_route = false;
    std::optional<simulation::RouteLeg> retry_leg; // a retry's way, planned again
    [[nodiscard]] std::optional<std::uint32_t> holder(const std::uint32_t node) const {
        for (const auto& [train, route] : routes) {
            for (const auto& [junction, _] : route.junctions) {
                if (junction == node) return train;
            }
        }
        return std::nullopt;
    }
    // A route of another train than `train` through junction `node` that
    // passes it another way than `j` (another branch, or the same one the
    // other way: an opposing, hostile route); none when every other route
    // through it passes it the same way (trains following one another).
    [[nodiscard]] std::optional<std::uint32_t> holder_other_way(const std::uint32_t node, const std::uint32_t train,
                                                               const simulation::RouteJunction& j) const {
        for (const auto& [tid, route] : routes) {
            if (tid == train) continue;
            bool holds = false;
            for (const auto& [junction, _] : route.junctions) holds = holds || junction == node;
            if (!holds) continue;
            bool same = false;
            for (const auto& passed : route.leg.junctions) {
                if (passed.junction != node) continue;
                same = passed.branch == j.branch && passed.facing == j.facing;
                break;
            }
            if (!same) return tid;
        }
        return std::nullopt;
    }
    // The train a route is for: its own id's; a route without a train's,
    // the one that took it (0 none yet).
    [[nodiscard]] static std::uint32_t route_train(const std::uint32_t id, const HeldRoute& route) noexcept {
        return is_free_route(id) ? route.bound : id;
    }
    std::uint32_t next_free_route = 1; // the dispatcher's number of the next route without a train
    // A train's cars onto a route without a train: it takes it, its end
    // farther along the way leading (it runs as that train's route from
    // here: junctions freed behind its other end, the shunting mode).
    void bind_free_route(HeldRoute& route, const std::uint32_t tid) {
        const auto* t = train(tid);
        if (!t || !t->run.train || !t->run.train->placed()) return;
        const auto front = t->run.train->front_end(), rear = t->run.train->rear_end();
        const auto f = front ? route.leg.locate(front->node(), front->offset()) : std::nullopt;
        const auto r = rear ? route.leg.locate(rear->node(), rear->offset()) : std::nullopt;
        route.rear_first = r && (!f || *r > *f);
        route.bound = tid;
        if (route.shunting && signals) {
            route.sim_train = t->run.train->id();
            signals->set_train_settings(route.sim_train, simulation::TrainSignalSettings{.mode = simulation::SignalMode::shunt, .obey_shunting = true});
        }
        note(trf("route %s (no train) taken by train %s", route.label.c_str(), train_label(tid).c_str()));
    }
    // The train on the approach of a route without a train (ЭЦ's approach
    // section): the first met going back from its start signal along the
    // junctions as they stand, if it could not stop short of the signal
    // (stop_reach); whether its rear is the end nearer the signal.
    [[nodiscard]] std::optional<Approach> approaching_free(const HeldRoute& route) const {
        if (route.leg.spans.empty()) return std::nullopt;
        struct Seen {
            std::uint32_t id{};
            std::vector<Covered> cars;
            const simulation::Train* sim{};
        };
        std::vector<Seen> seen;
        double farthest = -1.0; // the farthest any train could still run
        for (const auto& [id, t] : trains) {
            if (!t.run.train || !t.run.train->placed()) continue;
            seen.push_back({id, extent(*t.run.train), t.run.train.get()});
            farthest = (std::max)(farthest, stop_reach(t.run.train->speed()));
        }
        if (seen.empty() || farthest < 0.0) return std::nullopt;
        const auto& first = route.leg.spans.front();
        simulation::TrackTraveller walk(network, first.node, first.from, !first.forward);
        constexpr double step = 2.0;
        for (double done = 0.0; done <= farthest;) {
            for (const auto& s : seen) {
                const bool here = std::any_of(s.cars.begin(), s.cars.end(), [&](const Covered& c) {
                    return c.node == walk.node() && walk.offset() >= c.low - 0.5 && walk.offset() <= c.high + 0.5;
                });
                if (!here) continue;
                if (done > stop_reach(s.sim->speed())) return std::nullopt;
                const auto front = s.sim->front_end(), rear = s.sim->rear_end();
                const auto gap = [&](const auto& end) {
                    return end && end->node() == walk.node() ? std::abs(end->offset() - walk.offset()) : 1e9;
                };
                return Approach{s.id, gap(rear) < gap(front)};
            }
            const auto moved = walk.move(step, simulation::JunctionMode::probe);
            if (moved.moved <= 0.0) break;
            done += moved.moved;
            if (!moved.ok()) break;
        }
        return std::nullopt;
    }
    // The name of the signal standing at a place facing its way (within
    // `within` m): the route database's, else its TDB item's number.
    [[nodiscard]] std::optional<std::string> signal_at(const simulation::TrackLocation& at, const double within) const {
        if (!signals) return std::nullopt;
        for (const auto& head : signals->heads()) {
            if (!head.placed || head.node != at.node || head.forward != at.forward || std::abs(head.offset - at.offset) > within) continue;
            if (signal_namer) {
                if (auto name = signal_namer(head.track_item); !name.empty()) return name;
            }
            return trf("signal %u", head.track_item);
        }
        return std::nullopt;
    }
    // A reception by the invitation signal needs the light for it (the interlocking's rules 16 on the
    // server's own routes): of the train signals the order would hold on its way (open_signals), the
    // first whose mast has no white lens (simulation::invitation_lamps), by its name; none: each has
    // one. The signal the way ends at is not passed and not asked.
    [[nodiscard]] std::optional<std::string> no_invitation_light(const simulation::RouteLeg& leg) const {
        if (!signals || !signals->dispatched()) return std::nullopt;
        const double length = leg.length();
        std::set<std::uint32_t> done;
        std::optional<std::pair<double, std::uint32_t>> first; // its distance, its item
        for (const auto& head : signals->heads()) {
            const auto unit = signals->unit_of_item(head.track_item);
            if (!head.placed || !unit || done.contains(*unit)) continue;
            std::size_t span = 0;
            const auto at = leg.locate(head.node, head.offset, 0, &span);
            if (!at || span >= leg.spans.size() || leg.spans[span].forward != head.forward) continue;
            done.insert(*unit);
            if (*at > length - 1.0) continue;
            if (route_system && route_system->owns_unit(*unit)) continue;
            if (signals->unit_mode(*unit) != simulation::UnitMode::manual || signals->unit_pinned(*unit)) continue;
            if (!simulation::invitation_lamps(signals->heads(), signals->unit_heads(*unit), signals->config()).missing()) continue;
            if (!first || *at < first->first) first = std::pair{*at, head.track_item};
        }
        if (!first) return std::nullopt;
        if (signal_namer)
            if (auto name = signal_namer(first->second); !name.empty()) return name;
        return std::to_string(first->second);
    }
    // A train in a message: its id (the console's commands take it) and its
    // number, as the maps show it, where it has another.
    // The junctions thrown by hand (a console, the dispatcher, a player's
    // request or his train): when and by whom, for a derailment's note
    // (testers 2026-12-21: cars of a train the server ran came off the
    // rails with no cause in the journal).
    struct Thrown {
        double at{};
        std::string by;
    };
    std::map<std::uint32_t, Thrown> thrown;
    void note_thrown(const std::uint32_t node, std::string by) { thrown[node] = {now, std::move(by)}; }
    // The train standing or running on junction `node`, 0 none: any train
    // on the track, whoever drives it (the track's occupancy missed trains
    // nobody drives; testers 2026-12-21).
    [[nodiscard]] std::uint32_t train_on_junction(const std::uint32_t node, const std::uint32_t except = 0, const bool ahead = true) const {
        for (const auto& [tid, t] : trains) {
            if (tid == except || !t.run.train || !t.run.train->placed()) continue;
            const auto under = net::junctions_under(network, *t.run.train, ahead);
            if (std::find(under.begin(), under.end(), node) != under.end()) return tid;
        }
        return 0;
    }
    // One journal line for the cars of train `t` that came off the rails in
    // one step (their events): which, why and at what speed (the blow, the
    // curve against the speed it takes and the limit, the track's end), the
    // junctions under it (one thrown lately: when, by whom), the trains
    // within 200 m.
    [[nodiscard]] std::string derail_note(const Train& t, const std::vector<simulation::TrainEvent>& events) const;
    [[nodiscard]] std::string train_label(const std::uint32_t id) const {
        if (is_free_route(id)) {
            const auto it = routes.find(id);
            return it != routes.end() && !it->second.label.empty() ? it->second.label : trf("No. %u", id - free_route_base);
        }
        const auto* t = train(id);
        if (t && t->number != 0 && t->number != id) return trf("%u (No. %u)", id, t->number);
        return std::to_string(id);
    }
    // Another train's route running the other way over a stretch of `leg`
    // (its part still ahead of its train's trailing end): two trains sent
    // towards each other onto one track. A single-track stretch between
    // stations has no junction to tell it: routes to the entry signals from
    // both ends were both set (2026-12-03).
    // A route given up with its train approaching keeps its way so too, to
    // past its last junction held (all of it when it had none).
    [[nodiscard]] std::optional<std::uint32_t> oncoming_route(const std::uint32_t train, const simulation::RouteLeg& leg) const {
        for (const auto& [tid, route] : routes) {
            if (tid != train && runs_against(tid, route, leg)) return tid;
        }
        for (const auto& r : releasing) {
            if (r.train != train && this->train(r.train) && runs_against(r.train, r.route, leg, releasing_end(r))) return r.train;
        }
        return std::nullopt;
    }
    // How far along its way a route given up still holds it: past its last
    // junction held (the junction's clearance), all of it when it held none.
    [[nodiscard]] static double releasing_end(const Releasing& r) {
        if (!r.had_junctions) return r.route.leg.length();
        double last = 0.0;
        for (const auto& [_, at] : r.route.junctions) last = (std::max)(last, at);
        return (std::min)(last + 30.0, r.route.leg.length());
    }
    [[nodiscard]] bool runs_against(const std::uint32_t tid, const HeldRoute& route, const simulation::RouteLeg& leg,
                                    const double until = std::numeric_limits<double>::infinity()) const {
        double from = 0.0;
        if (const auto* t = this->train(route_train(tid, route)); t && t->run.train && t->run.train->placed()) {
            const auto tail = route.rear_first ? t->run.train->front_end() : t->run.train->rear_end();
            if (tail) {
                if (const auto at = route.leg.locate(tail->node(), tail->offset())) from = *at;
            }
        }
        for (const auto& o : route.leg.spans) {
            if (o.start + o.length() <= from) continue;
            if (o.start >= until) break;
            const double gone = (std::max)(0.0, from - o.start);
            const double kept = (std::min)(o.length(), until - o.start);
            const double o_from = o.forward ? o.from + gone : o.from - gone;
            const double o_to = o.forward ? o.from + kept : o.from - kept;
            const double o_low = (std::min)(o_from, o_to), o_high = (std::max)(o_from, o_to);
            for (const auto& s : leg.spans) {
                if (s.node != o.node || s.forward == o.forward) continue;
                const double low = (std::max)(o_low, (std::min)(s.from, s.to));
                const double high = (std::min)(o_high, (std::max)(s.from, s.to));
                if (high - low > 1.0) return true;
            }
        }
        return false;
    }
    // Whether a route still holds a stretch [lo, hi] of a vector node: its
    // way from its train's trailing end on, up to `until` along it.
    [[nodiscard]] bool holds(const std::uint32_t tid, const HeldRoute& route, const std::uint32_t node, const double lo, const double hi,
                             const double until = std::numeric_limits<double>::infinity()) const {
        double from = 0.0;
        if (const auto* t = this->train(route_train(tid, route)); t && t->run.train && t->run.train->placed()) {
            const auto tail = route.rear_first ? t->run.train->front_end() : t->run.train->rear_end();
            if (tail) {
                if (const auto at = route.leg.locate(tail->node(), tail->offset())) from = *at;
            }
        }
        for (const auto& o : route.leg.spans) {
            if (o.start + o.length() <= from) continue;
            if (o.start >= until) break;
            if (o.node != node) continue;
            const double gone = (std::max)(0.0, from - o.start);
            const double kept = (std::min)(o.length(), until - o.start);
            const double o_from = o.forward ? o.from + gone : o.from - gone;
            const double o_to = o.forward ? o.from + kept : o.from - kept;
            if ((std::min)((std::max)(o_from, o_to), hi) - (std::max)((std::min)(o_from, o_to), lo) > 1e-3) return true;
        }
        return false;
    }
    // A diamond crossing on the way (simulation/diamonds.hpp; the tracks
    // cross with no junction, so no junction tells it): another route over
    // its other track, or a train on that track's span, keeps the way.
    // `k`: the plate's kind, 1 a route, 2 a train.
    [[nodiscard]] std::optional<std::string> diamond_blocked(const std::uint32_t train, const simulation::RouteLeg& leg, std::uint8_t& k) const {
        const auto& diamonds = network.diamonds();
        if (diamonds.empty()) return std::nullopt;
        for (const auto& s : leg.spans)
            for (const auto& hit : simulation::diamonds_on(diamonds, s.node, (std::min)(s.from, s.to), (std::max)(s.from, s.to))) {
                const auto& other = diamonds[hit.diamond].side[1 - hit.side];
                for (const auto& [tid, route] : routes) {
                    if (tid == train || !holds(tid, route, other.node, other.from, other.to)) continue;
                    k = 1;
                    if (is_free_route(tid)) return trf("route %s (no train) crosses this way at a diamond crossing", train_label(tid).c_str());
                    return trf("train %s's route crosses this way at a diamond crossing", train_label(tid).c_str());
                }
                for (const auto& r : releasing) {
                    if (r.train == train || !this->train(r.train) || !holds(r.train, r.route, other.node, other.from, other.to, releasing_end(r)))
                        continue;
                    k = 1;
                    return trf("train %s's route crosses this way at a diamond crossing", train_label(r.train).c_str());
                }
                for (const auto& [id, t] : trains) {
                    if (id == train || !t.run.train || !t.run.train->placed()) continue;
                    for (const auto& c : extent(*t.run.train))
                        if (c.node == other.node && (std::min)(c.high, other.to) - (std::max)(c.low, other.from) > 1e-3) {
                            k = 2;
                            return trf("train %s stands on a diamond crossing of this way", train_label(id).c_str());
                        }
                }
            }
        return std::nullopt;
    }
    // Why a train's way cannot be held now, if it cannot: hold_leg's checks,
    // run on a preview too (2026-12-03: the map showed a way that setting it
    // then refused). Every junction of its way, set as wanted or not
    // (2026-11-29: one already in place was not checked at all, and two
    // opposing routes held one crossover; RTS checks each one of a
    // segment's path):
    // - not locked by the dispatcher;
    // - not on another train's route, unless already in place and that
    //   route passes it the same way: trains following one another share it
    //   (their signals still show what the blocks give);
    // - one to throw, not under a train;
    // and no other train's route coming the other way over its track, none
    // over the other track of a diamond crossing on it, no train there.
    // `busy`: a reason that passes by itself (another train's route, a train
    // on a junction): a route to a signal waits for those.
    // `block`: the kind for the console's plate (RoutePreview::block).
    [[nodiscard]] std::optional<std::string> leg_blocked(const std::uint32_t train, const simulation::RouteLeg& leg, bool& busy,
                                                         std::uint8_t* block = nullptr) const {
        busy = false;
        const auto kind = [&](const std::uint8_t k) {
            if (block) *block = k;
        };
        kind(0);
        bool on_interlocking = false;
        for (const auto& j : leg.junctions) {
            const auto* state = network.junction(j.junction);
            if (!state) continue;
            // The interlocking's own: it answers for it when the way is asked.
            if (interlocked(j.junction)) {
                on_interlocking = true;
                continue;
            }
            if (locked.contains(j.junction)) return trf("junction %u is locked by the dispatcher", j.junction);
            // Held by a route given up with its train approaching; the
            // train's own route as it stands thrown under it, before that.
            if (const auto* r = release_lock(j.junction, train, j.branch)) {
                busy = true;
                kind(1);
                return trf("junction %u is held %.0f s more: train %s approaches its route given up", j.junction, r->left,
                           train_label(r->train).c_str());
            }
            if (state->selected != j.branch) {
                // Its own route's, the train unable to stop short of it.
                if (const auto own = routes.find(train); own != routes.end()) {
                    const auto& held = own->second.junctions;
                    const bool reached = std::any_of(held.begin(), held.end(), [&](const auto& h) {
                        return h.first == j.junction && held_ahead(train, own->second, h.second);
                    });
                    if (reached)
                        return trf("junction %u is on the route train %s approaches: cancel the route (its junctions stay held a while)",
                                   j.junction, train_label(train).c_str());
                }
            }
            if (state->selected == j.branch) {
                if (const auto other = holder_other_way(j.junction, train, j)) {
                    busy = true;
                    kind(1);
                    if (is_free_route(*other))
                        return trf("junction %u is on route %s (no train) the other way", j.junction, train_label(*other).c_str());
                    return trf("junction %u is on train %s's route the other way", j.junction, train_label(*other).c_str());
                }
                continue;
            }
            for (const auto& [tid, route] : routes) {
                if (tid == train) continue;
                for (const auto& [junction, _] : route.junctions) {
                    if (junction != j.junction) continue;
                    busy = true;
                    kind(1);
                    if (is_free_route(tid)) return trf("junction %u is on route %s (no train)", j.junction, train_label(tid).c_str());
                    return trf("junction %u is on train %s's route", j.junction, train_label(tid).c_str());
                }
            }
            if (state->occupied) {
                busy = true;
                kind(2);
                return trf("junction %u is occupied by a train", j.junction);
            }
        }
        // Over the interlocking's track the stretch's direction and its routes say who runs which way
        // (its diamond crossings too).
        if (on_interlocking) return std::nullopt;
        {
            std::uint8_t k = 0;
            if (auto why = diamond_blocked(train, leg, k)) {
                busy = true;
                kind(k);
                return why;
            }
        }
        if (const auto other = oncoming_route(train, leg)) {
            busy = true;
            kind(1);
            if (is_free_route(*other)) return trf("route %s (no train) comes the other way over this track", train_label(*other).c_str());
            return trf("train %s's route comes the other way over this track", train_label(*other).c_str());
        }
        return std::nullopt;
    }
    // Whether the way `outer` runs over the whole of `inner`, the same way through its junctions. The
    // route database's points stand some metres before or past the signals a route runs between: up to
    // `loose` m at either end may lie outside it, no junction there. Where `inner` ends along `outer`,
    // nothing when it does not.
    [[nodiscard]] static std::optional<double> runs_over(const simulation::RouteLeg& outer, const simulation::RouteLeg& inner) {
        constexpr double loose = 60.0, step = 5.0;
        const double length = inner.length();
        // The junctions first: most of the ways asked about lie elsewhere.
        const bool passed = std::all_of(inner.junctions.begin(), inner.junctions.end(), [&](const simulation::RouteJunction& j) {
            return std::any_of(outer.junctions.begin(), outer.junctions.end(),
                               [&](const simulation::RouteJunction& o) { return o.junction == j.junction && o.branch == j.branch && o.facing == j.facing; });
        });
        if (!passed) return std::nullopt;
        const auto along = [&](const double at) -> std::optional<double> {
            const auto place = inner.at(at);
            if (!place) return std::nullopt;
            std::size_t span = 0;
            const auto found = outer.locate(place->node, place->offset, 0, &span);
            return found && outer.spans[span].forward == place->forward ? found : std::nullopt;
        };
        std::optional<double> first, last; // along `outer`
        double from = 0.0, to = length;
        for (; from <= (std::min)(loose, length * 0.5); from += step)
            if ((first = along(from))) break;
        for (; to >= (std::max)(length - loose, length * 0.5); to -= step)
            if ((last = along(to))) break;
        if (!first || !last || std::abs((*last - *first) - (to - from)) > 2.0) return std::nullopt;
        return last;
    }
    // Whether a train's own route has the whole of a way in it, the way's end not run past yet.
    [[nodiscard]] bool own_over(const std::uint32_t train, const simulation::RouteLeg& leg) const {
        const auto own = routes.find(train);
        if (own == routes.end() || own->second.shunting || own->second.invitation) return false;
        const auto end = runs_over(own->second.leg, leg);
        const auto head = train_along(train, own->second);
        return end && (!head || *end > *head + 1.0);
    }
    // The train whose own route runs over a route without a train that no train has come onto: the
    // first one to come will be that. None: 0.
    [[nodiscard]] std::uint32_t taker(const HeldRoute& free) const {
        for (const auto& [id, route] : routes)
            if (!is_free_route(id) && !route.shunting && !route.invitation && runs_over(route.leg, free.leg)) return id;
        return 0;
    }
    // Another route on junction `node`, where train `train` wants to run over it as `leg` does: is it one
    // without a train, waiting for this very train to take it?
    [[nodiscard]] bool waits_for(const std::uint32_t holder, const std::uint32_t train, const std::uint32_t node, const simulation::RouteLeg& leg) const {
        const auto it = routes.find(holder);
        if (it == routes.end() || !is_free_route(holder) || it->second.bound != 0 || it->second.shunting || it->second.invitation) return false;
        const auto passes = [&](const simulation::RouteLeg& l) {
            return std::find_if(l.junctions.begin(), l.junctions.end(), [&](const simulation::RouteJunction& j) { return j.junction == node; });
        };
        const auto a = passes(it->second.leg), b = passes(leg);
        if (a == it->second.leg.junctions.end() || b == leg.junctions.end() || a->branch != b->branch || a->facing != b->facing) return false;
        const auto by = taker(it->second);
        return by == 0 || by == train;
    }
    bool route_busy = false; // the last hold_leg failed for a reason that passes (leg_blocked's `busy`)
    // The way each console was last shown for a train's route (its request
    // and the way), by console user and train: setting it compares ("the
    // way changed", 2026-12-03: a train moved between the look and
    // the click, the shortest way went elsewhere and was set unseen).
    struct ShownWay {
        GameServer::RouteRequest request;
        simulation::RouteLeg leg;
    };
    std::map<std::pair<std::uint32_t, std::uint32_t>, ShownWay> shown_ways;
    std::set<std::uint32_t> manual; // signal items the dispatcher holds
    struct Shown {
        float state{}, draw_state{}, speed{}, mode{};
        bool operator==(const Shown&) const = default;
    };
    std::vector<Shown> shown; // by head: what the players were last sent
    // By signal unit: what the consoles were last sent (0x4618).
    std::vector<net::SignalControl> units_sent;
    [[nodiscard]] net::SignalControl control_of(const std::uint32_t unit) const {
        return {.unit = unit,
                .aspect = static_cast<std::uint16_t>(signals->unit_aspect(unit)),
                .mode = static_cast<float>(static_cast<int>(signals->unit_mode(unit))),
                .pinned = static_cast<std::uint8_t>(signals->unit_pinned(unit) ? 1 : 0)};
    }
    double now{};
    double last_tick = -1.0;
    double next_time = 0.0;
    double signal_step = 0.0; // unspent seconds of the 0.05-s signal step
    double next_console = 0.0; // the consoles' next console_state
    std::optional<std::uint32_t> discord_players; // the players last told for Discord's party
    // Who asked a train's owner for its look (state_request), until when:
    // the answer reaches them wherever they are. A player's place is its
    // camera's (player_pos), not its train's: a client asks when it loads the
    // train, and its camera may then still be kilometres off (its first
    // place is where the camera started), so the 3-km rule dropped the answer.
    std::map<std::pair<std::uint32_t, std::uint32_t>, double> asked; // (train, user) -> until
    // A train's owner asked for its look at most once in look_ask_every s
    // (2026-12-12): after a coupling or a cut every player asks for the new
    // train at once, and as many whole answers of a long train ran its owner
    // over the flood limit (kicked). His answer goes to all who asked
    // (`asked`); one more asked meanwhile is asked once more after.
    struct LookAsk {
        double sent = -1e9;
        bool again = false;
    };
    std::map<std::uint32_t, LookAsk> look_asks; // train -> its owner last asked
    // Trains coupled or cut since the last step: their owners' openRTS asked
    // for their new state then (after the coupling's packages, the cars put
    // together there first).
    std::set<std::uint32_t> fresh_asks;
    // (pusher, pushed train) whose refused push the journal told once.
    std::set<std::pair<std::uint32_t, std::uint32_t>> push_refused;
    std::vector<std::string> log;
    // The chat's last lines to everyone (chat_kept), for those who come later.
    std::deque<net::Bytes> chat_history;
    // A user-hosted room's join notices for the host, until its chat is ready.
    std::vector<net::Bytes> host_notices;
    // The talks recorded (ServerOptions::voice_records).
    VoiceRecorder recorder;

    Impl(simulation::TrackNetwork& n, simulation::SignalSystem* s) : network(n), signals(s) {}

    User* user_of(const ConnectionId connection) {
        const auto it = by_connection.find(connection);
        if (it == by_connection.end()) return nullptr;
        const auto user = users.find(it->second);
        return user == users.end() ? nullptr : &user->second;
    }
    User* user_named(const std::u16string_view nick) {
        for (auto& [_, user] : users) {
            if (user.nick == nick) return &user;
        }
        return nullptr;
    }
    Train* train(const std::uint32_t id) {
        const auto it = trains.find(id);
        return it == trains.end() ? nullptr : &it->second;
    }
    const Train* train(const std::uint32_t id) const {
        const auto it = trains.find(id);
        return it == trains.end() ? nullptr : &it->second;
    }

    // A car's loads for the industry's statistics: by its cargo object
    // (a crane's), else by its kind's id.
    [[nodiscard]] std::vector<IndustryStats::Load> industry_loads(const net::OpenrtsCarCargo& cargo) const {
        std::vector<IndustryStats::Load> out;
        if (cargo.own) {
            const auto* kind = cargo.own->cargo != 0 ? cargo_kinds.find(cargo.own->cargo) : nullptr;
            out.push_back({.cargo = kind ? kind->id : IndustryStats::unnamed_cargo, .mass_kg = static_cast<double>(cargo.own->mass), .own = true});
        }
        for (const auto& load : cargo.loads) {
            std::string id = load.object;
            if (id.empty()) {
                const auto* kind = cargo_kinds.find(load.cargo);
                id = kind ? kind->id : "cargo " + std::to_string(load.cargo);
            }
            out.push_back({.cargo = std::move(id), .mass_kg = static_cast<double>(load.mass)});
        }
        return out;
    }
    // The loads the server keeps for car `car` (its index) of train `t`
    // (the last 0x461C of it; none: empty), and its loaded file's own cargo,
    // whole while nobody has told of it.
    [[nodiscard]] std::vector<IndustryStats::Load> kept_loads(const Train& t, const std::uint32_t tid, const std::uint32_t car) const {
        std::vector<IndustryStats::Load> out;
        for (const auto& body : t.record.cargo) {
            net::WireReader k(body);
            if (k.u32() != tid || k.u32() != car) continue;
            if (const auto decoded = net::decode_openrts_car_cargo(body)) out = industry_loads(*decoded);
            break;
        }
        const auto* file = t.run.train && car < t.run.train->cars().size() ? t.run.train->cars()[car].definition : nullptr;
        if (file && file->own_load > 0.0f && std::none_of(out.begin(), out.end(), [](const IndustryStats::Load& l) { return l.own; }))
            out.insert(out.begin(), {.cargo = IndustryStats::unnamed_cargo, .mass_kg = static_cast<double>(file->own_load), .own = true});
        return out;
    }
    // Who drives train `id` for the statistics: its owner whose openRTS
    // runs it; for one the server runs, the helper at its controls, else
    // its first owner; "" nobody.
    [[nodiscard]] std::string driver_of(const std::uint32_t id, const Train& t) const {
        const auto nick = [&](const std::uint32_t user) {
            const auto it = users.find(user);
            return it == users.end() || it->second.console ? std::string{} : utf8(it->second.nick);
        };
        if (!t.by_server) return nick(t.owner);
        for (const auto& [uid, u] : users) {
            if (u.helping == id && u.watch_car != 0xFFFFFFFFu && !u.console) return utf8(u.nick);
        }
        for (const auto& o : t.owners) {
            if (auto name = nick(o.user); !name.empty()) return name;
        }
        return {};
    }
    // The loaded cars' runs this tick (`dt` real seconds; the trains the
    // server runs step `pace` times faster): each moving train's speed,
    // as its owner's openRTS last told it (stale after 3 s: no run).
    void count_runs(const double dt, const double pace) {
        std::vector<std::uint32_t> ids;
        for (const auto& [id, t] : trains) {
            if (!t.run.train || !t.run.train->placed()) continue;
            double speed = 0.0;
            double seconds = dt;
            if (t.by_server) {
                speed = t.run.train->speed();
                seconds = dt * pace;
            } else if (t.motion_at >= 0.0 && now - t.motion_at < 1.0) {
                speed = t.motion_speed;
            } else if (t.record.pos && t.placed_at >= 0.0 && now - t.placed_at < 3.0) {
                speed = t.record.pos->speed;
            }
            if (std::abs(speed) < 0.01) continue;
            const auto who = driver_of(id, t);
            if (who.empty()) continue;
            const auto car_list = t.run.train->car_ids();
            ids.clear();
            for (std::size_t k = 0; k < car_list.size(); ++k) {
                const auto car = car_list[k].value;
                if (car == 0) continue;
                // A car the statistics have not seen: its loads as the server keeps them.
                if (!industry.knows(car)) {
                    const auto kept = kept_loads(t, id, static_cast<std::uint32_t>(k));
                    industry.know_loads(car, kept);
                }
                ids.push_back(car);
            }
            industry.ran(ids, std::abs(speed) * seconds, who);
        }
    }
    // A train's number for the session, never given twice (docs/net-
    // protocol-v2.md item 1; the lowest free before v0.72.0: a late couple,
    // position or uncouple hit the new train of that number). Below 2^32
    // while RTS-format packages carry it as a u32.
    // free_train_id() the next number; a train put in the map with it
    // (add_train, cut_train) moves next_train_id past it, so a train that
    // was refused leaves its number to the next.
    std::uint32_t next_train_id = 1;
    [[nodiscard]] std::uint32_t free_train_id() const {
        auto id = next_train_id;
        while (trains.contains(id)) ++id;
        return id;
    }
    void train_id_taken(const std::uint32_t id) { next_train_id = std::max(next_train_id, id + 1); }
    // Into the journal file at once (a crash loses nothing noted before it),
    // to the window's and the console's log at their next look.
    void note(std::string line) {
        server_log(line);
        log.push_back(std::move(line));
    }
    // A train's driver's cab told (0x45EE, as he sits down in it; or the
    // engine its DLLs are driven from here): turned from a cab known, the
    // head is the new cab's (2026-12-20). The head and the way the
    // dispatcher set go, and the consoles get one line; the routes laid keep
    // their own way.
    void set_cab(GameServer::Train& t, const std::uint32_t id, const std::uint8_t rear, Transport& transport) {
        if (rear == 0xFF || rear == t.rear_cab) return;
        const bool turned = t.rear_cab != 0xFF;
        t.rear_cab = rear;
        if (!turned) return;
        t.head_set.reset();
        t.backing_set.reset();
        const auto text = trf("train %s: its head changed, the driver went to another cab", train_label(id).c_str());
        note(text);
        for (auto& [_, user] : users)
            if (user.console && user.connection)
                transport.send(user.connection, package(P(Package::console_reply), [&](net::WireWriter& w) { w.text_u32(net::from_utf8(text)); }));
    }

    // The train's server copy put where its record says.
    void place_sim(Train& t) {
        if (!t.run.train || !t.record.pos) return;
        std::string why;
        const auto front = net::train_front(network, t.record, &why);
        if (!front) {
            t.run.train->vacate();
            return;
        }
        if (!t.run.train->place(network, front->node, front->offset, front->forward, &why)) return;
        t.run.train->add_velocity(t.record.pos->speed - static_cast<float>(t.run.train->speed()));
    }

    // Whether a train of `pusher`'s (his own or one he co-owns) has an end
    // within push_reach of the pushed train's end, by the server's copies;
    // true when nothing tells (no copy placed).
    [[nodiscard]] bool pusher_near(const Train& pushed, const bool front, const std::uint32_t pusher) const {
        if (!pushed.run.train || !pushed.run.train->placed()) return true;
        const auto end = front ? pushed.run.train->front_end() : pushed.run.train->rear_end();
        if (!end) return true;
        const auto p = end->pose();
        const auto at = flat(p.tile_x, p.tile_z, p.x, p.z);
        bool judged = false;
        for (const auto& [_, t] : trains) {
            if (&t == &pushed || !t.run.train || !t.run.train->placed()) continue;
            if (t.owner != pusher && !t.owner_entry(pusher)) continue;
            for (const auto& e : {t.run.train->front_end(), t.run.train->rear_end()}) {
                if (!e) continue;
                judged = true;
                const auto q = e->pose();
                const auto o = flat(q.tile_x, q.tile_z, q.x, q.z);
                if (std::hypot(o.x - at.x, o.z - at.z) <= push_reach) return true;
            }
        }
        return !judged;
    }

    // Whether `a` covers an end of `b` (their spans share track).
    [[nodiscard]] bool covers(const simulation::Train& a, const simulation::Train& b) {
        const auto rear = a.rear_end();
        const auto b_front = b.front_end();
        const auto b_rear = b.rear_end();
        if (!rear || !b_front || !b_rear) return false;
        const double length = a.length();
        const simulation::TrackLocation from{rear->node(), rear->offset(), rear->forward()}; // facing a's front
        for (const auto& end : {*b_front, *b_rear}) {
            for (const bool same : {true, false}) {
                const simulation::TrackLocation to{end.node(), end.offset(), same ? end.forward() : !end.forward()};
                if (const auto d = net::track_distance(network, from, to, length + 1.0); d && *d >= -0.5 && *d <= length + 0.5) return true;
            }
        }
        return false;
    }

    // Where a train is, for the players near it.
    [[nodiscard]] std::optional<Flat> where(const Train& t) const {
        if (!t.record.pos) return std::nullopt;
        const auto point = network.point(t.record.pos->node, t.record.pos->offset);
        if (!point) return std::nullopt;
        return flat(point->tile_x, point->tile_z, point->x, point->z);
    }

    [[nodiscard]] std::vector<net::JunctionState> junction_states() const {
        std::vector<net::JunctionState> out;
        for (std::uint32_t node = 1; node < network.node_count(); ++node) {
            const auto* n = network.node(node);
            const auto* state = network.junction(node);
            if (!n || n->kind != formats::TrackNodeKind::junction || !state) continue;
            out.push_back({.index = node - 1, .branch = state->selected, .lock = static_cast<std::uint8_t>(locked.contains(node) ? 1 : 0)});
        }
        return out;
    }

    [[nodiscard]] Shown shown_of(const simulation::SignalHead& head) const {
        // The field +96 is the head's `enabled`, which rts_server.exe sets to
        // its object's mode before each run: 0 manual, 1 open, 2 automatic
        // block (live capture 2026-11-05).
        const float mode = signals && signals->dispatched() ? head.enabled : manual.contains(head.track_item) ? 0.0f : 1.0f;
        const auto now = simulation::reading_of(head);
        return {.state = now.state, .draw_state = now.draw_state, .speed = now.speed, .mode = mode};
    }

    [[nodiscard]] std::vector<net::SignalHeadState> head_states() const {
        std::vector<net::SignalHeadState> out;
        if (!signals) return out;
        for (const auto& head : signals->heads()) {
            const auto s = shown_of(head);
            out.push_back({.item = head.track_item, .semaphore = 0, .state = s.state, .draw_state = s.draw_state, .value_92 = 0.0f,
                           .mode = s.mode, .speed = s.speed});
        }
        return out;
    }
};

GameServer::GameServer(Transport& transport, ServerOptions options, simulation::TrackNetwork& network, simulation::SignalSystem* signals)
    : impl_(std::make_unique<Impl>(network, signals)), transport_(transport), options_(std::move(options)), time_(options_.time_of_day) {
    // The weather it starts with (the start form's, --weather; openrts_weather).
    weather_.weather = options_.storm ? 3 : options_.weather;
    // The switches stay where the dispatcher, a route or a player set them:
    // not back to MainRoute behind each train (TrackNetwork::set_switches_stay).
    network.set_switches_stay(true);
    weather_.dynamic = options_.weather_dynamic ? 1 : 0;
    weather_.seed = options_.weather_seed ? options_.weather_seed : static_cast<std::uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count()) | 1u;
    if (options_.voice) impl_->recorder.start(options_.voice_records);
    impl_->release_delay = options_.release_delay;

    if (signals) {
        // The players' trains run the heads ahead of both ends (RTS train kinds 1 and 4).
        signals->set_player([this](const simulation::Train& train) {
            for (const auto& [_, t] : impl_->trains) {
                // A train the server runs too (2026-11-30: its DLLs got no
                // signal ahead, the КЛУБ white, the САУТ dead).
                if (t.run.train.get() == &train) return t.record.kind == kind_player || t.by_server;
            }
            return false;
        });
        signals->update({}, simulation::train_step);
        for (const auto& head : signals->heads()) impl_->shown.push_back(impl_->shown_of(head));
    }
}

GameServer::~GameServer() = default;

// ---- sending -----------------------------------------------------------------

namespace {

net::Bytes assign_package(const std::uint32_t train, const bool mine, const std::uint32_t number, const std::uint16_t subtype,
                          const std::uint16_t kind) {
    return package(P(Package::train_assign), [&](net::WireWriter& w) {
        w.u32(train);
        w.u8(mine ? 1 : 0);
        w.u32(number);
        w.u16(subtype);
        w.u16(kind);
    });
}

net::Bytes info_package(const net::SnapshotTrain& t, const std::uint32_t number) {
    return package(P(Package::train_info), [&](net::WireWriter& w) {
        w.u32(t.id);
        w.u16(t.kind);
        w.u16(t.subtype);
        w.u32(number);
        w.u8(t.state);
        w.u32(0); // no path
    });
}

// The speed limits a train of a category obeys (the server's runs, as a
// player's openRTS takes it from 0x4607: NetSession's category_of).
simulation::TrainCategory speed_category_of(const std::uint16_t subtype) {
    return subtype == 1 ? simulation::TrainCategory::passenger : subtype == 2 ? simulation::TrainCategory::freight : simulation::TrainCategory::other;
}

const char* category_name(const std::uint16_t subtype) {
    return subtype == 1 ? tr("passenger") : subtype == 2 ? tr("freight") : tr("other");
}

net::Bytes junction_package(const net::JunctionState& j) {
    return package(P(Package::junction), [&](net::WireWriter& w) {
        w.u32(j.index);
        w.u32(j.branch);
        w.u8(j.lock);
    });
}

net::Bytes head_package(const net::SignalHeadState& h) {
    return package(P(Package::signal_head), [&](net::WireWriter& w) {
        w.u32(h.item);
        w.u16(h.semaphore);
        w.f32(h.state);
        w.f32(h.draw_state);
        w.f32(h.value_92);
        w.f32(h.mode);
        w.f32(h.speed);
    });
}

net::Bytes time_package(const double seconds) {
    return package(P(Package::time), [&](net::WireWriter& w) { w.f32(static_cast<float>(seconds)); });
}

// A train as it goes to players joining it in play: 0x4607, 0x4603, the
// names, 0x4606 (the snapshot's order).
net::Bytes train_packages(const net::SnapshotTrain& record) {
    net::Snapshot one;
    one.trains.push_back(record);
    one.trains.back().assign.reset();
    return net::write_snapshot(one);
}

net::Bytes pos_package(const net::SnapshotTrain& t) {
    return framed(P(Package::train_pos), net::encode_train_pos(t.id, *t.pos));
}

// A standing train's place the one last sent: the same node and way, its
// end and each car within 5 mm (its cars settle by less than they are drawn).
bool same_place(const net::TrainPos& a, const net::TrainPos& b) {
    if (a.node != b.node || a.direction != b.direction || a.cars.size() != b.cars.size() || std::abs(a.offset - b.offset) > 0.005f) return false;
    for (std::size_t i = 0; i < a.cars.size(); ++i) {
        if (std::abs(a.cars[i].offset - b.cars[i].offset) > 0.005) return false;
    }
    return true;
}

} // namespace

// ---- the transport's events ------------------------------------------------------

void GameServer::connected(const ConnectionId connection, std::string address) { impl_->fresh[connection] = std::move(address); }

void GameServer::closed(const ConnectionId connection) {
    auto& impl = *impl_;
    impl.fresh.erase(connection);
    impl.dropped.erase(connection);
    auto* user = impl.user_of(connection);
    impl.by_connection.erase(connection);
    if (!user || user->connection != connection) return;
    impl.note(trf("user %s left", utf8(user->nick).c_str()));
    std::erase_if(impl.shown_ways, [&](const auto& shown) { return shown.first.first == user->id; });
    const bool console = user->console;
    user->radio_zone = {};
    user->station_zone = {};
    user->connection = 0;
    // The consoles' list of the dispatchers' radio zones without his.
    if (console) send_radio_zones();
    user->playing = false;
    user->position.reset();
    user->udp_token = 0;
    // A helper's help ends with him (an owner stays one, away); an
    // engineer's helpers stop with him, his train's other owners wait for
    // him (owner_away: it stands).
    end_helping(*user, net::HelperState::ended, user->owners());
    user->away_told = 0;
    for (auto& [_, other] : impl.users) {
        if (!other.helping && !other.asking) continue;
        auto t = impl.trains.find(other.helping ? other.helping : other.asking);
        if (t == impl.trains.end() || t->second.owner != user->id) continue;
        const bool owner = other.owners() && t->second.owner_entry(other.id) != nullptr;
        end_helping(other, owner ? net::HelperState::owner_away : net::HelperState::ended, owner);
        if (owner) other.away_told = t->first;
    }
    // Its trains stand where they are for the others (nobody drives them now).
    for (auto& [id, t] : impl.trains) {
        if (t.owner != user->id || t.record.stands || !t.record.pos) continue;
        t.left_speed = t.record.pos->speed;
        t.left_at = impl.now;
        t.record.stands = true;
        t.record.pos->speed = 0.0f;
        t.record.pos->acceleration = 0.0f;
        t.stood_at = impl.now;
        for (auto& [_, other] : impl.users) {
            if (!other.playing || !other.connection) continue;
            transport_.send(other.connection, framed(P(Package::train_stands), net::encode_train_id(id)));
        }
    }
}

void GameServer::login(const ConnectionId connection, const std::string& address, const LoginAsk& ask) {
    auto& impl = *impl_;
    using net::v2::RefuseReason;
    // RTS's code to an RTS login, v2's refusal with its reason to a hello.
    const auto refuse = [&](const std::uint16_t code, const RefuseReason reason, const std::string& why) {
        if (ask.v2) {
            transport_.send_message(connection, static_cast<std::uint32_t>(net::v2::MessageType::refuse),
                                    net::v2::encode(net::v2::Refuse{.reason = reason, .text = why, .oldest = net::v2::oldest_revision,
                                                                    .newest = net::v2::revision}));
        } else {
            transport_.send(connection, code_only(code));
        }
        transport_.close(connection);
        impl.note(trf("%s: refused (%s)", address.c_str(), why.c_str()));
    };
    if (ask.nick.empty() || ask.nick.size() > 15) {
        // RTS's server closes without a word.
        if (!ask.v2) {
            transport_.close(connection);
            impl.note(trf("%s: refused (a nickname of %zu characters)", address.c_str(), static_cast<std::size_t>(ask.nick.size())));
            return;
        }
        return refuse(0, RefuseReason::bad_nick, trf("a nickname of %zu characters", static_cast<std::size_t>(ask.nick.size())));
    }
    // A console: openRTS's (rts_server_DSP.exe expects 0x4501.. replies
    // that are not read yet). From this computer any; from another with
    // the dispatcher password (and a nick allowed, when nicks are given).
    if (ask.console && !options_.consoles) return refuse(P(Package::not_admitted), RefuseReason::consoles_off, tr("a dispatcher console: not taken"));
    // The host of a user-hosted room: a player with its own token, no
    // console login (which the room's server does not take at all).
    const bool host_login = !ask.console && !options_.host_nick.empty() && ask.nick == net::from_utf8(options_.host_nick);
    if (host_login && utf8(ask.password) != options_.host_token) {
        return refuse(P(Package::not_admitted), RefuseReason::not_admitted, tr("the host's token is wrong"));
    }
    if (ask.console) {
        const bool local = address.rfind("127.", 0) == 0 || address.rfind("::1", 0) == 0 || address.rfind("::ffff:127.", 0) == 0;
        if (!local) {
            if (options_.dispatcher_password.empty()) {
                return refuse(P(Package::not_admitted), RefuseReason::consoles_off,
                              tr("a dispatcher console from another computer: the server has no dispatcher password"));
            }
            if (utf8(ask.password) != options_.dispatcher_password)
                return refuse(P(Package::wrong_password), RefuseReason::wrong_password, tr("a dispatcher console: a wrong password"));
            bool allowed = options_.dispatchers.empty();
            for (const auto& name : options_.dispatchers) allowed = allowed || name == utf8(ask.nick);
            if (!allowed) return refuse(P(Package::not_admitted), RefuseReason::not_a_dispatcher, tr("a console that is not a dispatcher (--dispatcher)"));
        }
    }
    auto* user = impl.user_named(ask.nick);
    if (user && user->console != ask.console && user->connection) return refuse(P(Package::nick_busy), RefuseReason::nick_busy, tr("the nick is taken"));
    if (!user && !options_.admit && !ask.console) return refuse(P(Package::not_admitted), RefuseReason::not_admitted, tr("no new players"));
    if (!user && !ask.console && options_.max_players > 0 && players_connected() >= options_.max_players) {
        return refuse(P(Package::not_admitted), RefuseReason::full, trf("all %u places taken", static_cast<unsigned>(options_.max_players)));
    }
    if (!user) {
        const auto uid = impl.next_user++;
        user = &impl.users[uid];
        user->id = uid;
        user->nick = ask.nick;
    } else if (user->connection) {
        // The same name again: the new connection takes the user over
        // (rts_server.exe "User N reconnected"), the old one is closed.
        // Dropped at once, its queue with it: the old one is often the
        // stuck one its openRTS gave up (it logs in again by itself).
        impl.by_connection.erase(user->connection);
        let_go(user->connection, user->v2, net::v2::ByeReason::taken_over, tr("logged in again elsewhere"));
    }
    user->connection = connection;
    user->address = address;
    user->playing = false;
    user->away_told = 0;
    user->console = ask.console;
    user->host = host_login;
    user->radio_zone = {};
    user->station_zone = {};
    user->radio_heard = net::radio_channel_bit(net::RadioChannel::train);
    user->v2 = ask.v2;
    user->revision = ask.v2 ? ask.revision : 0;
    user->program = ask.program;
    user->heard = impl.now;
    user->tcp_heard = impl.now;
    user->udp_heard = -1.0e9;
    // Another token for another connection (the old one may not be gone yet).
    user->udp_token = 0;
    // His openRTS counts its talks afresh.
    user->voice_in = {};
    user->voice_said.clear();
    user->bucket_all = -1.0;
    user->window_start = impl.now;
    user->window_all = user->window_sound = 0;
    user->ping_at = impl.now;
    user->round_trip_ms = -1.0;
    // Another program may log in under the name: it says hello again.
    user->openrts = false;
    user->names_told.clear();
    impl.by_connection[connection] = user->id;

    if (ask.v2) {
        const net::v2::Welcome welcome{.revision = ask.revision,
                                       .program = "openRTS " + std::string(core::version_text()),
                                       .user = user->id,
                                       .route = options_.route_id,
                                       .description = utf8(options_.description),
                                       .season = options_.season,
                                       .weather = options_.weather,
                                       .counts = {options_.counts.nodes, options_.counts.items, options_.counts.substations, options_.counts.sections},
                                       .largest_frame = client_frame_limit,
                                       .silence_ms = static_cast<std::uint32_t>(options_.silence_limit * 1000.0)};
        transport_.send_message(connection, static_cast<std::uint32_t>(net::v2::MessageType::welcome), net::v2::encode(welcome));
    } else {
        net::WireWriter reply;
        reply.u16(P(Package::login));
        reply.u16(protocol_version);
        reply.text_u16(options_.description);
        reply.u8(options_.season);
        reply.u8(options_.weather);
        reply.text_u16(net::from_utf8(options_.route_id));
        reply.u32(options_.counts.nodes);
        reply.u32(options_.counts.items);
        reply.u32(options_.counts.substations);
        reply.u32(options_.counts.sections);
        transport_.send(connection, reply.take());
    }
    const std::string how = ask.v2 ? trf("protocol 2 rev. %u, %s", static_cast<unsigned>(ask.revision), ask.program.empty() ? "?" : ask.program.c_str())
                                   : std::string(tr("RTS's protocol"));
    impl.note(ask.console ? trf("dispatcher %s (%u) logged in from %s (%s)", utf8(ask.nick).c_str(), static_cast<unsigned>(user->id), address.c_str(), how.c_str())
                          : trf("user %s (%u) logged in from %s (%s)", utf8(ask.nick).c_str(), static_cast<unsigned>(user->id), address.c_str(), how.c_str()));
    if (ask.console) {
        // The chat's last lines (net/voice.hpp); it asks for the world at once.
        for (const auto& line : impl.chat_history) transport_.send(connection, line);
        if (options_.voice && impl.recorder.on()) transport_.send(connection, recording_notice());
        // The dispatchers' radio zones (its own comes from it next).
        send_radio_zones(user);
        offer_udp(*user);
        return;
    }

    // A placement's trains put back for this nick (the server started
    // again): his again, as before (2026-11-21).
    for (auto& [tid, t] : impl.trains) {
        if (t.waiting_owner.empty() || t.waiting_owner != ask.nick || t.owner != 0) continue;
        t.waiting_owner.clear();
        t.owner = user->id;
        if (t.record.kind != kind_player) {
            t.record.kind = kind_player;
            const auto info = info_package(t.record, t.number);
            for (auto& [uid, other] : impl.users)
                if (uid != user->id && other.playing && other.connection) transport_.send(other.connection, info);
        }
        impl.note(trf("train %u is %s's again (a placement)", static_cast<unsigned>(tid), utf8(ask.nick).c_str()));
    }
    // The menu waits for the dispatcher's assignment; a player coming
    // back gets its trains again.
    for (const auto& [tid, t] : impl.trains) {
        if (t.owner == user->id) transport_.send(connection, assign_package(tid, true, t.number, t.record.subtype, t.record.kind));
    }
}

void GameServer::received_message(const ConnectionId connection, const std::uint32_t type, const net::ByteView body) {
    auto& impl = *impl_;
    using net::v2::MessageType;
    // A v2 connection's first message is its hello.
    if (const auto fresh = impl.fresh.find(connection); fresh != impl.fresh.end()) {
        const auto address = fresh->second;
        impl.fresh.erase(fresh);
        const auto refuse = [&](const net::v2::RefuseReason reason, const std::string& why, const std::string& needs = {}) {
            transport_.send_message(connection, static_cast<std::uint32_t>(MessageType::refuse),
                                    net::v2::encode(net::v2::Refuse{.reason = reason, .text = why, .oldest = net::v2::oldest_revision,
                                                                    .newest = net::v2::revision, .needs = needs}));
            transport_.close(connection);
            impl.note(trf("%s: refused (%s)", address.c_str(), why.c_str()));
        };
        if (type != static_cast<std::uint32_t>(MessageType::hello)) {
            return refuse(net::v2::RefuseReason::not_a_hello, trf("the first message was %s, not a hello", std::string(net::v2::message_name(type)).c_str()));
        }
        const auto hello = net::v2::decode_hello(body);
        if (!hello) return refuse(net::v2::RefuseReason::broken, tr("a hello that does not read"));
        if (net::v2::older_program(hello->program, options_.oldest_program)) {
            return refuse(net::v2::RefuseReason::revision,
                          trf("%s: older than openRTS %s, which the server asks for", hello->program.c_str(), options_.oldest_program.c_str()),
                          options_.oldest_program);
        }
        const auto revision = net::v2::common_revision(hello->oldest, hello->newest, net::v2::oldest_revision, newest_revision());
        if (revision == 0) {
            return refuse(net::v2::RefuseReason::revision,
                          trf("protocol 2 revisions %u to %u; the server speaks %u to %u", static_cast<unsigned>(hello->oldest),
                              static_cast<unsigned>(hello->newest), static_cast<unsigned>(net::v2::oldest_revision), static_cast<unsigned>(newest_revision())));
        }
        LoginAsk ask{.nick = net::from_utf8(hello->nick),
                     .console = hello->role == net::v2::Role::console,
                     .password = net::from_utf8(hello->password),
                     .v2 = true,
                     .revision = revision,
                     .program = hello->program};
        login(connection, address, ask);
        return;
    }
    if (impl.dropped.contains(connection)) return;
    auto* user = impl.user_of(connection);
    if (!user) return;
    user->heard = impl.now;
    user->tcp_heard = impl.now;
    if (user->flooding(impl.now, type == static_cast<std::uint32_t>(MessageType::train_sound), body.size())) {
        let_go(connection, user->v2, net::v2::ByeReason::flooding, tr("too many packages"), P(Package::flooding));
        impl.note(trf("user %s flooded: dropped", utf8(user->nick).c_str()));
        return;
    }
    switch (static_cast<MessageType>(type)) {
    case MessageType::ping:
        // The TCP alive (TcpServer answered it): heard above.
        return;
    case MessageType::train_sound:
        if (user->revision >= net::v2::train_sound_revision) {
            if (const auto sound = net::v2::decode_train_sound(body); sound && !sound->cars.empty()) train_sound(*user, *sound, body);
        }
        return;
    case MessageType::pong:
        if (const auto pong = net::v2::decode_pong(body); pong && pong->sequence == user->ping_sequence) {
            user->round_trip_ms = static_cast<double>(steady_us() - pong->sent_us) / 1000.0;
        }
        return;
    case MessageType::bye:
        if (const auto bye = net::v2::decode_bye(body)) {
            impl.note(trf("user %s said goodbye%s%s", utf8(user->nick).c_str(), bye->text.empty() ? "" : ": ", bye->text.c_str()));
        }
        transport_.close(connection);
        return;
    case MessageType::structure_ask:
        if (const auto ask = net::v2::decode_structure_ask(body)) {
            for (const auto train : ask->trains) send_structure(*user, train);
        }
        return;
    case MessageType::radio_call:
        relay_radio_call(*user, body);
        return;
    case MessageType::radio_channels:
        if (const auto channels = net::v2::decode_radio_channels(body); channels && user->revision >= net::v2::station_channel_revision)
            user->radio_heard = channels->heard;
        return;
    case MessageType::player_place:
        // Revision 4: a player's place in the car he rides in, relayed with
        // his id to the other players of revision 4; they draw him on their
        // copy of the car (testers 2026-12-21: players in trains jumped).
        // Older ones have his player_pos alone, as before. A train the
        // server lacks, a car past its end: dropped.
        if (auto place = net::v2::decode_player_place(body); place && user->playing && user->revision >= net::v2::player_place_revision) {
            if (place->train != 0) {
                const auto* t = impl.train(place->train);
                if (!t || place->car >= t->record.cars.size()) return;
            }
            place->user = user->id;
            const auto message = net::v2::encode(*place);
            for (const auto& [uid, other] : impl.users) {
                if (uid != user->id && other.playing && other.connection && other.v2 && other.revision >= net::v2::player_place_revision)
                    transport_.send_message(other.connection, static_cast<std::uint32_t>(MessageType::player_place), message);
            }
        }
        return;
    case MessageType::player_body:
        // Revision 8: how a player's figure stands and where, with their id
        // to the players of revision 8 near by; its end to all of them (who
        // was near may be far by now). In a train the server lacks, in a car
        // past its end: dropped.
        if (auto figure = net::v2::decode_player_body(body); figure && user->playing && user->revision >= net::v2::player_body_revision) {
            if (figure->train != 0) {
                const auto* t = impl.train(figure->train);
                if (!t || figure->car >= t->record.cars.size()) return;
            }
            figure->user = user->id;
            const bool gone = figure->stance == net::v2::PlayerBody::Stance::none;
            const auto from = user->where();
            const auto message = net::v2::encode(*figure);
            for (const auto& [uid, other] : impl.users) {
                if (uid == user->id || !other.playing || !other.connection || !other.v2 || other.revision < net::v2::player_body_revision) continue;
                if (!gone) {
                    const auto to = other.where();
                    if (from && to && std::hypot(from->x - to->x, from->z - to->z) > net::v2::player_body_reach) continue;
                }
                transport_.send_message(other.connection, static_cast<std::uint32_t>(MessageType::player_body), message);
            }
        }
        return;
    case MessageType::coupling_ask:
        if (const auto ask = net::v2::decode_coupling_ask(body); ask && user->revision >= net::v2::structure_by_server_revision)
            coupling_asked(*user, *ask);
        return;
    case MessageType::cut_ask:
        if (const auto ask = net::v2::decode_cut_ask(body); ask && user->revision >= net::v2::structure_by_server_revision) cut_asked(*user, *ask);
        return;
    default:
        // The dispatchers' consoles' own (net/v2/signalling.hpp): the signalling host's.
        if (net::v2::is_signalling(type)) {
            if (user->console && signalling_handler_) signalling_handler_(user->id, type, body);
            return;
        }
        // The mods' messages (revision 3): the session's. A message this
        // server does not know (a newer client's): left.
        if (type >= static_cast<std::uint32_t>(MessageType::mod_event) && type <= static_cast<std::uint32_t>(MessageType::form_closed) &&
            user->revision >= net::v2::mods_revision && mods_handler_)
            mods_handler_(user->id, type, body);
        // A wrong signal a player has seen: the interlocking's host writes it down.
        if (type == static_cast<std::uint32_t>(MessageType::signal_report) && user->revision >= net::v2::signal_reports_revision && user->playing && signal_reports_) {
            if (const auto report = net::v2::decode_signal_report(body)) signal_reports_(user->id, *report);
            return;
        }
        // A tape handed in: the session's too (tape_desk.hpp).
        if (type == static_cast<std::uint32_t>(MessageType::tape_part) && user->revision >= net::v2::tapes_revision && user->playing && mods_handler_)
            mods_handler_(user->id, type, body);
        return;
    }
}

std::string GameServer::writer_refusal(const User& user, const std::uint16_t id, const net::ByteView body) const {
    const auto& impl = *impl_;
    const auto drives = [&](const Train& t, const std::uint32_t train) {
        return t.owner == user.id || t.owner_entry(user.id) != nullptr || user.helping == train;
    };
    switch (id) {
    // A train's motion and visible state: its driver's (its owner, one of
    // its owners, a helper on it); a train the server runs, the server's.
    case P(Package::train_pos):
    case P(Package::train_pos_forced):
    case P(Package::train_stands):
    case P(Package::openrts_train_motion):
    case P(Package::car_light):
    case P(Package::sound_trigger):
    case P(Package::sound_state):
    case P(Package::car_state):
    case P(Package::sound_values):
    case P(Package::openrts_car_view):
    case P(Package::openrts_signal_passed): {
        net::WireReader r(body);
        const auto train = r.u32();
        const auto* t = r.ok() ? impl.train(train) : nullptr;
        if (!t) return {}; // the handler leaves a train it does not know
        const bool motion = id == P(Package::train_pos) || id == P(Package::train_pos_forced) || id == P(Package::train_stands) ||
                            id == P(Package::openrts_train_motion);
        if (motion && t->by_server) return trf("train %u is run by the server", static_cast<unsigned>(train));
        if (!drives(*t, train)) return trf("train %u is not his", static_cast<unsigned>(train));
        return {};
    }
    // A car's cargo (step 3, 2026-12-14; open to all before): its crew's
    // (its owner, one of its owners, a helper on it: the engineer of a
    // train the server runs loads it at the industries), anyone's for
    // nobody's cars, a console's; not a player's for the server's traffic.
    // The stamp (per-car packages) keeps it to the cars it was meant for.
    case P(Package::car_cargo): {
        if (user.console) return {};
        net::WireReader r(body);
        const auto train = r.u32();
        const auto* t = r.ok() ? impl.train(train) : nullptr;
        if (!t || drives(*t, train) || (t->owner == 0 && !t->by_server && t->record.kind != kind_traffic)) return {};
        return trf("train %u is not his", static_cast<unsigned>(train));
    }
    // Set moving, derailed: its driver, or a console; nobody's cars, the
    // server (it steps them since 2026-12-14).
    case P(Package::train_wake):
    case P(Package::derail): {
        if (user.console) return {};
        net::WireReader r(body);
        const auto train = r.u32();
        const auto* t = r.ok() ? impl.train(train) : nullptr;
        // Nobody's cars the server steps (2026-12-14): its physics wakes
        // and derails them, no player's.
        if (t && t->loose_here) return trf("train %u is moved by the server", static_cast<unsigned>(train));
        if (!t || t->owner == 0 || drives(*t, train)) return {};
        return trf("train %u is not his", static_cast<unsigned>(train));
    }
    // A coupling: one of the two trains his; a cut: the train his (another's
    // is asked of its owner by the car menu, openrts_car_action).
    case P(Package::couple): {
        const auto c = net::decode_couple(body);
        if (!c) return {};
        const auto* a = impl.train(c->a);
        const auto* b = impl.train(c->b);
        if (!a || !b) return {};
        if (drives(*a, c->a) || drives(*b, c->b) || (a->owner == 0 && b->owner == 0)) return {};
        return trf("neither train %u nor %u is his", static_cast<unsigned>(c->a), static_cast<unsigned>(c->b));
    }
    case P(Package::uncouple): {
        const auto u = net::decode_uncouple(body);
        const auto* t = u ? impl.train(u->train) : nullptr;
        if (!t || t->owner == 0 || drives(*t, u->train)) return {};
        return trf("train %u is not his", static_cast<unsigned>(u->train));
    }
    default:
        return {};
    }
}

void GameServer::send_structure(const User& user, const net::v2::TrainId train) {
    if (!user.v2 || !user.connection) return;
    const auto& impl = *impl_;
    const auto tid = static_cast<std::uint32_t>(net::v2::value(train));
    const auto* t = net::v2::value(train) <= 0xFFFFFFFFu ? impl.train(tid) : nullptr;
    if (!t || t->version == 0) {
        const auto gone = impl.published.find(tid);
        transport_.send_message(user.connection, static_cast<std::uint32_t>(net::v2::MessageType::train_gone),
                                net::v2::encode(net::v2::TrainGone{.train = train, .version = gone == impl.published.end() ? 0 : gone->second}));
        return;
    }
    net::v2::TrainStructure s{.train = train, .version = t->version};
    s.cars.reserve(t->record.cars.size());
    for (const auto& car : t->record.cars) s.cars.push_back({static_cast<net::v2::CarId>(car.lasting), car.uid, car.flipped()});
    transport_.send_message(user.connection, static_cast<std::uint32_t>(net::v2::MessageType::train_structure), net::v2::encode(s));
}

void GameServer::send_all_structures(const User& user) {
    for (const auto& [tid, version] : impl_->published) send_structure(user, static_cast<net::v2::TrainId>(tid));
}

void GameServer::keep_look(Train& t, const std::uint16_t id, const net::ByteView body) {
    auto& kept = impl_->car_kept;
    if (id == P(Package::openrts_doors)) {
        // The train's doors, a byte a car: each car's own.
        if (const auto doors = net::decode_openrts_doors(body)) {
            for (std::size_t car = 0; car < doors->groups.size() && car < t.record.cars.size(); ++car) {
                if (const auto lasting = t.record.cars[car].lasting; lasting != 0) kept[lasting].doors = doors->groups[car];
            }
        }
        return;
    }
    net::WireReader r(body);
    r.u32();
    const auto car = r.u32();
    if (!r.ok() || car >= t.record.cars.size()) return;
    // A car without its number yet (given at the next publish_structures):
    // kept from then on.
    const auto lasting = t.record.cars[car].lasting;
    if (lasting == 0) return;
    const net::Bytes bytes(body.begin(), body.end());
    switch (id) {
    case P(Package::openrts_car_view): {
        auto& k = kept[lasting];
        k.view = bytes;
        k.view_turned = t.record.cars[car].flipped();
        break;
    }
    case P(Package::car_state): kept[lasting].state = bytes; break;
    // The exterior's sound (slot 3), the one another player hears.
    case P(Package::sound_values):
    case P(Package::sound_state):
        if (r.u16() == 3 && r.ok()) (id == P(Package::sound_values) ? kept[lasting].values : kept[lasting].sound) = bytes;
        break;
    case P(Package::car_light):
        if (const auto light = r.u32(); r.ok()) kept[lasting].lights[light] = bytes;
        break;
    default: break;
    }
}

bool GameServer::looks_whole(const Train& t) const {
    // A train the server runs makes its looks here; nobody's sends none.
    if (t.by_server || t.owner == 0) return true;
    // An owner's openRTS sends each car's whole view every 5 s; an RTS
    // owner none (its lights come one by one, never the ones off). Kept by
    // the cars: a train that took cars in, or was cut, has them still.
    if (t.record.cars.empty()) return false;
    for (const auto& car : t.record.cars) {
        const auto k = impl_->car_kept.find(car.lasting);
        if (k == impl_->car_kept.end() || k->second.view.empty()) return false;
    }
    return true;
}

std::vector<std::pair<std::uint16_t, net::Bytes>> GameServer::kept_looks(const Train& t, const User& to) const {
    std::vector<std::pair<std::uint16_t, net::Bytes>> out;
    const auto& cars = t.record.cars;
    // Each car's, as kept by the car; a package as it last went names the
    // train and the car's place in it as they were then: as they are now.
    std::vector<const Impl::CarKept*> kept(cars.size(), nullptr);
    bool views = false, doors = false;
    for (std::size_t car = 0; car < cars.size(); ++car) {
        const auto k = impl_->car_kept.find(cars[car].lasting);
        if (k == impl_->car_kept.end()) continue;
        kept[car] = &k->second;
        views = views || !k->second.view.empty();
        doors = doors || k->second.doors.has_value();
    }
    const auto as_now = [&](net::Bytes body, const std::size_t car) {
        if (body.size() < 8) return body;
        for (std::size_t i = 0; i < 4; ++i) {
            body[i] = static_cast<std::uint8_t>(t.record.id >> (8 * i));
            body[4 + i] = static_cast<std::uint8_t>(static_cast<std::uint32_t>(car) >> (8 * i));
        }
        return body;
    };
    // As its owner's openRTS answers the ask: pantographs and engine, the
    // view whole, the sound (its state, then the values as they last went).
    for (std::size_t car = 0; car < cars.size(); ++car)
        if (kept[car] && !kept[car]->state.empty()) out.emplace_back(P(Package::car_state), as_now(kept[car]->state, car));
    if (to.views()) {
        for (std::size_t car = 0; car < cars.size(); ++car) {
            if (!kept[car] || kept[car]->view.empty()) continue;
            // Turned in its train since (taken in the other way round): its
            // pipe ends by the train's front as it is now.
            auto whole = as_now(kept[car]->view_turned != cars[car].flipped() ? net::openrts_car_view_turned(kept[car]->view) : kept[car]->view, car);
            if (whole.size() > 8) whole[8] |= 1u; // the periodic whole's flag: all of it, as it is
            out.emplace_back(P(Package::openrts_car_view), std::move(whole));
        }
    }
    // The lights one by one (an RTS owner's), to whom they are the lights.
    if (!to.views() || !views) {
        for (std::size_t car = 0; car < cars.size(); ++car) {
            if (!kept[car]) continue;
            for (const auto& [light, body] : kept[car]->lights) out.emplace_back(P(Package::car_light), as_now(body, car));
        }
    }
    for (std::size_t car = 0; car < cars.size(); ++car)
        if (kept[car] && !kept[car]->sound.empty()) out.emplace_back(P(Package::sound_state), as_now(kept[car]->sound, car));
    for (std::size_t car = 0; car < cars.size(); ++car)
        if (kept[car] && !kept[car]->values.empty()) out.emplace_back(P(Package::sound_values), as_now(kept[car]->values, car));
    // Its passenger doors, a byte a car (a car whose doors nobody told: shut).
    if (doors && (to.openrts || to.console)) {
        net::OpenrtsDoors all{.train = t.record.id};
        all.groups.reserve(cars.size());
        for (const auto* k : kept) all.groups.push_back(k && k->doors ? *k->doors : std::uint8_t{0});
        out.emplace_back(P(Package::openrts_doors), net::encode_openrts_doors(all));
    }
    return out;
}

void GameServer::send_world(User& user_ref) {
    auto& impl = *impl_;
    auto* user = &user_ref;
    // Every train's structure as it is now (one given a moment ago too):
    // the world and the structures of one moment.
    publish_structures();
    // The world's parts as RTS's server sends them, in order.
    std::vector<net::Bytes> parts;
    net::Snapshot s;
    s.root = true;
    s.complete = true;
    s.time = static_cast<float>(time_);
    s.junctions = impl.junction_states();
    s.signals = impl.head_states();
    // The line as the dispatcher set it (the rest as the route's files).
    for (const auto& [sid, told] : impl.substation_told) {
        const auto* sub = impl.electro ? impl.electro->substation(sid) : nullptr;
        s.substations.push_back(
            {.id = sid, .flags = told.first ? 1u : 0u, .voltage = told.second > 0.0f ? told.second : sub ? sub->voltage : 0.0f});
    }
    for (const auto& [section, source] : impl.section_told) s.sections.push_back({.section = section, .source = source});
    for (const auto& [key, source] : impl.piece_told)
        s.pieces.push_back({.node = static_cast<std::uint32_t>(key >> 32), .piece = static_cast<std::uint32_t>(key & 0xFFFFFFFFu), .source = source, .keep = 1});
    // The retarders set (0x464B after the trains, as RTS's server).
    for (const auto& [key, value] : impl.retarder_told)
        s.other.push_back({P(Package::track_object_value), net::encode_track_object_value({.object = key.first, .index = key.second, .value = value})});
    for (const auto& [tid, t] : impl.trains) {
        auto record = t.record;
        record.assign.reset();
        if (t.owner == user->id) record.assign = net::TrainAssign{.mine = 1, .number = t.number, .subtype = record.subtype, .kind = record.kind};
        // His train stopped when his connection was lost, he back soon: its
        // speed then, his game puts it running (the others see it stand
        // till its positions come).
        if (t.owner == user->id && t.left_at >= 0.0 && impl.now - t.left_at <= owner_back_reach && record.pos && record.stands)
            record.pos->speed = t.left_speed;
        s.trains.push_back(std::move(record));
    }
    for (const auto& [uid, other] : impl.users) {
        if (uid == user->id || !other.playing || !other.position || other.position->size() < 44) continue;
        // The record: the user's id, its place from the train on, its name (32 bytes).
        net::WireWriter w;
        w.u32(uid);
        w.bytes(net::ByteView(*other.position).subspan(4, 40));
        const auto name = other.nick.substr(0, 15);
        for (std::size_t i = 0; i < 16; ++i) w.u16(i < name.size() ? static_cast<std::uint16_t>(name[i]) : 0);
        net::WireReader r(w.data());
        net::PlayerRecord p;
        p.user = r.u32();
        p.train = r.u32();
        p.value_8 = r.u32();
        p.value_12 = r.u32();
        for (auto& v : p.position) v = r.f32();
        p.value_28 = r.u32();
        for (auto& v : p.direction) v = r.f32();
        const auto bytes = r.bytes(p.name.size());
        std::copy(bytes.begin(), bytes.end(), p.name.begin());
        s.players.push_back(p);
    }
    if (paused_) s.pause = 1;
    parts.push_back(net::write_snapshot(s));
    if (user->openrts || user->console) {
        parts.push_back(framed(P(Package::openrts_weather), net::encode_openrts_weather(weather_)));
        parts.push_back(framed(P(Package::openrts_clock), net::encode_openrts_clock({.speed = speed_, .season = options_.season})));
        parts.push_back(framed(P(Package::openrts_weather_effects), net::encode_openrts_weather_effects(options_.weather_effects)));
    }
    if (user->openrts) {
        parts.push_back(framed(P(Package::openrts_host_rights),
                               net::encode_openrts_host_rights({.host = user->host, .assistant = user->assistant})));
    }
    // A console gets every signal unit's 0x4618 and every segment's
    // 0x450B (rts_server.exe 0x41733C).
    if (user->console && impl.signals && impl.signals->dispatched()) {
        for (std::uint32_t u = 0; u < impl.signals->unit_count(); ++u) {
            parts.push_back(framed(P(Package::signal_control), net::encode_signal_control(impl.control_of(u))));
        }
    }
    if (user->console) {
        for (std::size_t i = 0; i < impl.segments.size(); ++i) {
            parts.push_back(framed(P(Package::route_segment), net::encode_route_segment(segment_record(i))));
        }
    }
    user->playing = true;
    user->played = true;
    bool owns = false;
    for (const auto& [_, t] : impl.trains) owns = owns || t.owner == user->id;
    // The host of a user-hosted room is welcomed in the chat when he enters
    // the world; the first locomotive is his to create and assign.
    if (user->host) {
        const auto welcome = framed(P(Package::openrts_chat),
                                    net::encode_chat({.kind = net::ChatKind::server,
                                                      .text = net::from_utf8(tr("Welcome to the server! Create the first locomotive and assign a player or yourself to it."))}));
        if (user->chats() && user->connection) transport_.send(user->connection, welcome);
        else impl.host_notices.push_back(welcome);
    }
    // A guest of a user-hosted room walks in without a train: the host
    // hears in the chat that he connected and waits for an assignment.
    if (!user->host && !user->console && !owns && !options_.host_nick.empty()) {
        const auto notice_text = trf("Player %s connected and is waiting for assignment", utf8(user->nick).c_str());
        const auto notice = framed(P(Package::openrts_chat),
                                   net::encode_chat({.kind = net::ChatKind::server, .text = net::from_utf8(notice_text)}));
        bool host_ready = false;
        for (auto& [_, other] : impl.users) {
            if (!other.host || !other.connection) continue;
            if (other.chats()) {
                transport_.send(other.connection, notice);
                host_ready = true;
            }
        }
        if (!host_ready) impl.host_notices.push_back(notice);
    }
    if (!user->v2 || user->revision < net::v2::world_revision) {
        for (auto& part : parts) {
            if (user->connection) transport_.send(user->connection, std::move(part));
        }
        // Protocol v2: every train's structure after the world it came in.
        if (user->v2) send_all_structures(*user);
        impl.note(trf("user %s got the world: %zu trains", utf8(user->nick).c_str(), s.trains.size()));
        return;
    }
    // Revision 3 (step 2, item 4): one message cut at this moment, the
    // structures and the looks the server keeps with it.
    net::Bytes packages;
    for (const auto& part : parts) packages.insert(packages.end(), part.begin(), part.end());
    const auto frames = net::split_frames(packages);
    net::v2::World world{.server_us = steady_us()};
    world.packages.reserve(frames.frames.size());
    for (const auto& f : frames.frames) world.packages.push_back({.id = f.id, .body = f.body});
    for (const auto& [tid, version] : impl.published) {
        const auto* t = impl.train(tid);
        if (!t || t->version == 0) continue;
        net::v2::TrainStructure st{.train = static_cast<net::v2::TrainId>(tid), .version = t->version};
        st.cars.reserve(t->record.cars.size());
        for (const auto& car : t->record.cars) st.cars.push_back({static_cast<net::v2::CarId>(car.lasting), car.uid, car.flipped()});
        world.structures.push_back(std::move(st));
    }
    std::vector<std::pair<std::uint16_t, net::Bytes>> looks;
    // His asks after it are answered from the server's keeping as any
    // other's (the user, 2026-12-18: no 30 s of silence after the world; a
    // client that needs them again gets them).
    user->looks_given.clear();
    for (const auto& [tid, t] : impl.trains) {
        auto kept = kept_looks(t, *user);
        if (kept.empty()) continue;
        for (auto& look : kept) looks.push_back(std::move(look));
    }
    world.looks.reserve(looks.size());
    for (const auto& [id, body] : looks) world.looks.push_back({.id = id, .body = body});
    auto body = net::v2::encode(world);
    const auto size = body.size();
    if (user->connection) transport_.send_message(user->connection, static_cast<std::uint32_t>(net::v2::MessageType::world), std::move(body));
    // Where the cars go, after the world they are in.
    if (user->connection && has_destinations() && user->revision >= net::v2::car_destinations_revision)
        transport_.send_message(user->connection, static_cast<std::uint32_t>(net::v2::MessageType::car_destinations),
                                net::v2::encode(impl.destinations->whole()));
    if (user->connection && !impl.level_crossings.empty() && user->revision >= net::v2::level_crossings_revision)
        transport_.send_message(user->connection, static_cast<std::uint32_t>(net::v2::MessageType::level_crossings),
                                net::v2::encode(net::v2::LevelCrossings{.whole = true, .crossings = impl.level_crossings}));
    if (user->connection && !impl.rails.empty() && user->revision >= net::v2::rail_codes_revision) {
        net::v2::RailCodes all{.whole = true};
        for (const auto& [_, rails] : impl.rails) all.trains.push_back(rails.told);
        transport_.send_message(user->connection, static_cast<std::uint32_t>(net::v2::MessageType::rail_codes), net::v2::encode(all));
    }
    if (user->connection && !impl.stores.empty() && user->revision >= net::v2::stores_revision) {
        net::v2::Stores all{.whole = true};
        for (std::size_t i = 0; i < impl.stores.stores().size(); ++i) all.stores.push_back(impl.store_now(i));
        transport_.send_message(user->connection, static_cast<std::uint32_t>(net::v2::MessageType::stores), net::v2::encode(all));
    }
    if (user->connection && !impl.works.empty() && user->revision >= net::v2::works_revision)
        transport_.send_message(user->connection, static_cast<std::uint32_t>(net::v2::MessageType::works),
                                net::v2::encode(net::v2::Works{.whole = impl.works.whole()}));
    if (user->connection && signal_reports_ && user->revision >= net::v2::signal_reports_revision)
        transport_.send_message(user->connection, static_cast<std::uint32_t>(net::v2::MessageType::signal_answer), net::v2::encode(net::v2::SignalAnswer{}));
    impl.note(trf("user %s got the world as one message: %zu trains, %zu packages, %zu looks, %zu KB", utf8(user->nick).c_str(), s.trains.size(),
                  world.packages.size(), world.looks.size(), (size + 1023) / 1024));
}

namespace {

// A train's structure as a number (FNV-1a over each car's lasting number,
// uid and turn): another number, another structure.
std::uint64_t structure_hash(const std::vector<net::TrainCar>& cars) {
    std::uint64_t hash = 0xCBF29CE484222325ull;
    const auto mix = [&](std::uint64_t v) {
        for (int i = 0; i < 8; ++i, v >>= 8) hash = (hash ^ (v & 0xFF)) * 0x100000001B3ull;
    };
    for (const auto& car : cars) {
        mix(car.lasting);
        mix((static_cast<std::uint64_t>(car.uid) << 1) | (car.flipped() ? 1u : 0u));
    }
    mix(cars.size());
    return hash;
}

} // namespace

void GameServer::publish_structures() {
    auto& impl = *impl_;
    const auto to_v2 = [&](const net::v2::MessageType type, const net::Bytes& body) {
        for (const auto& [uid, user] : impl.users) {
            if (user.v2 && user.connection && (user.playing || user.dispatches())) transport_.send_message(user.connection, static_cast<std::uint32_t>(type), body);
        }
    };
    bool changed = false;
    for (auto& [tid, t] : impl.trains) {
        // A car made where no number was given (none should be): one now.
        for (auto& car : t.record.cars) {
            if (car.lasting == 0) car.lasting = net::v2::value(impl.car_numbers.take());
        }
        const auto hash = structure_hash(t.record.cars);
        if (t.version != 0 && hash == t.structure_hash) continue;
        ++t.version;
        t.structure_hash = hash;
        impl.published[tid] = t.version;
        changed = true;
        // Its cars' looks stay with the cars (Impl::car_kept, by their
        // lasting numbers; until 2026-12-25 they were kept by the car's place
        // in the train and forgotten here).
        // A train the server runs: each car's whole look again at once (its
        // players lay its cars out anew; own_whole_every is long to wait),
        // its doors' ids read again (other cars at those places).
        t.next_view_whole = t.next_looks_whole = 0.0;
        t.looks_changed_at = impl.now;
        t.door_ids.clear();
        net::v2::TrainStructure s{.train = static_cast<net::v2::TrainId>(tid), .version = t.version};
        s.cars.reserve(t.record.cars.size());
        for (const auto& car : t.record.cars) s.cars.push_back({static_cast<net::v2::CarId>(car.lasting), car.uid, car.flipped()});
        to_v2(net::v2::MessageType::train_structure, net::v2::encode(s));
    }
    for (auto it = impl.published.begin(); it != impl.published.end();) {
        if (impl.trains.contains(it->first)) {
            ++it;
            continue;
        }
        to_v2(net::v2::MessageType::train_gone,
              net::v2::encode(net::v2::TrainGone{.train = static_cast<net::v2::TrainId>(it->first), .version = it->second}));
        // Nobody's asks for its looks are kept any longer: a session of
        // hours with trains put and taken off would only gather them.
        for (auto& [uid, user] : impl.users) {
            user.looks_given.erase(it->first);
            user.looks_owed.erase(it->first);
        }
        it = impl.published.erase(it);
        changed = true;
    }
    // The looks kept of cars no train has any more: forgotten.
    if (changed && !impl.car_kept.empty()) {
        std::set<std::uint64_t> cars;
        for (const auto& [tid, t] : impl.trains)
            for (const auto& car : t.record.cars) cars.insert(car.lasting);
        std::erase_if(impl.car_kept, [&](const auto& entry) { return !cars.contains(entry.first); });
    }
    if (changed && !impl.laden.empty()) {
        std::set<std::uint64_t> cars;
        for (const auto& [tid, t] : impl.trains)
            for (const auto& car : t.record.cars) cars.insert(car.lasting);
        std::erase_if(impl.laden, [&](const auto& entry) { return !cars.contains(entry.first); });
    }
}

void GameServer::received(const ConnectionId connection, const std::uint16_t id, const net::ByteView body, const net::v2::Stamp stamp,
                          const std::uint64_t arrived_us, const bool datagram) {
    handle_package(connection, id, body, stamp, arrived_us != 0 ? arrived_us : steady_us(), datagram);
    // What it changed in the trains' cars, to the v2 users right after the
    // packages it caused (couplings, cuts).
    publish_structures();
}

void GameServer::handle_package(const ConnectionId connection, const std::uint16_t id, const net::ByteView body, const net::v2::Stamp stamp,
                                const std::uint64_t arrived_us, const bool datagram) {
    auto& impl = *impl_;
    const auto send_to = [&](const User& user, net::Bytes bytes) {
        if (user.connection) transport_.send(user.connection, std::move(bytes));
    };
    const auto to_playing = [&](const net::Bytes& bytes, const std::uint32_t except) {
        for (auto& [uid, user] : impl.users) {
            if (uid != except && user.playing && user.connection) transport_.send(user.connection, bytes);
        }
    };

    // The login (rts_server.exe 0x4436C8): the first package fixes the kind.
    if (const auto fresh = impl.fresh.find(connection); fresh != impl.fresh.end()) {
        const auto address = fresh->second;
        impl.fresh.erase(fresh);
        const bool console = id == P(Package::console_login);
        const auto refuse = [&](const std::uint16_t code, const std::string& why) {
            transport_.send(connection, code_only(code));
            transport_.close(connection);
            impl.note(trf("%s: refused (%s)", address.c_str(), why.c_str()));
        };
        // Protocol v2's preamble to a server in protocol 1: the client logs
        // in again by RTS's protocol on a new connection.
        if (id == 0x526F && body.size() + 6 == net::v2::preamble.size() &&
            std::equal(net::v2::preamble.begin() + 6, net::v2::preamble.end(), body.begin())) {
            transport_.send(connection, code_only(P(Package::not_a_login)));
            transport_.close(connection);
            impl.note(trf("%s: an openRTS client of protocol 2; the server speaks RTS's protocol: it logs in again by that", address.c_str()));
            return;
        }
        if (!console && id != P(Package::login)) return refuse(P(Package::not_a_login), tr("not a login"));
        // A server in protocol 2 takes openRTS players by v2's hello alone
        // (one game never mixes the two: docs/net-protocol-v2.md).
        if (options_.protocol == 2) return refuse(P(Package::bad_version), tr("an RTS login on a server in protocol 2"));
        net::WireReader r(body);
        const auto version = r.u16();
        const auto length = r.u16();
        LoginAsk ask{.console = console};
        for (std::uint16_t i = 0; i < length && r.ok(); ++i) ask.nick.push_back(static_cast<char16_t>(r.u16()));
        if (!r.ok()) return refuse(P(Package::drop_bad), tr("a short login"));
        // openRTS's console: its password after the nick's zero.
        if (console && r.remaining() >= 2) {
            r.u16();
            if (r.remaining() >= 2) ask.password = r.text_u16();
        }
        if (version != protocol_version) return refuse(P(Package::bad_version), trf("protocol %u", static_cast<unsigned>(version)));
        login(connection, address, ask);
        return;
    }

    // Let go (a flood, the silence, a kick): what still comes is not read.
    if (impl.dropped.contains(connection)) return;
    auto* user = impl.user_of(connection);
    if (!user) return;
    user->heard = impl.now;
    (datagram ? user->udp_heard : user->tcp_heard) = impl.now;

    // Flood control (rts_server.exe's 5-s windows; a v2 client's buckets).
    const bool sound = id == P(Package::sound_trigger) || id == P(Package::sound_state) || id == P(Package::sound_values);
    if (user->flooding(impl.now, sound, body.size() + 6)) {
        let_go(connection, user->v2, net::v2::ByeReason::flooding, tr("too many packages"), P(Package::flooding));
        impl.note(trf("user %s flooded: dropped", utf8(user->nick).c_str()));
        return;
    }

    // One writer per field (docs/net-protocol-v2.md item 2): a package
    // about a train from one who does not drive it is dropped, the journal
    // told once a minute per player and package.
    if (const auto why = writer_refusal(*user, id, body); !why.empty()) {
        ++impl.refused[user->id];
        auto& told = impl.refusals_told[{user->id, id}];
        if (told == 0.0 || impl.now - told >= 60.0) {
            told = impl.now;
            impl.note(trf("%s: 0x%04X %s refused: %s", utf8(user->nick).c_str(), static_cast<unsigned>(id), std::string(net::package_name(id)).c_str(),
                          why.c_str()));
        }
        return;
    }

    // A per-car package written for cars its train no longer has (protocol
    // v2's stamp: the structure version its sender's cars matched; a
    // coupling or a cut since, published or not yet): dropped, its cars'
    // places in the train now others' (net.md, "Stamped per-car packages").
    // The journal told once a minute per player and package.
    if (stamp.version != 0) {
        if (const auto* t = impl.train(stamp.train);
            t && t->version != 0 && (stamp.version != t->version || structure_hash(t->record.cars) != t->structure_hash)) {
            ++impl.stale[user->id];
            auto& told = impl.stale_told[{user->id, id}];
            if (told == 0.0 || impl.now - told >= 60.0) {
                told = impl.now;
                impl.note(trf("%s: 0x%04X %s for train %u as of version %llu dropped: its cars changed since (version %llu)",
                              utf8(user->nick).c_str(), static_cast<unsigned>(id), std::string(net::package_name(id)).c_str(),
                              static_cast<unsigned>(stamp.train), static_cast<unsigned long long>(stamp.version),
                              static_cast<unsigned long long>(t->version)));
            }
            return;
        }
    }

    const auto relay = [&](const std::uint32_t except) { to_playing(framed(id, body), except); };

    // The chat (net/voice.hpp, 2026-12-06): an openRTS player's or a
    // dispatcher's line to everyone or to one player, his nick put on it.
    if (id == P(Package::openrts_chat)) {
        auto message = net::decode_chat(body);
        if (!message || !user->chats() || message->kind == net::ChatKind::server) return;
        if (impl.now - user->chat_start >= chat_window) {
            user->chat_start = impl.now;
            user->chat_count = 0;
        }
        if (++user->chat_count > chat_most) return;
        // No control characters; nothing but spaces is nothing.
        std::u16string text;
        for (const auto c : message->text) text.push_back(c < u' ' ? u' ' : c);
        const auto first = text.find_first_not_of(u' ');
        if (first == std::u16string::npos) return;
        message->text = text.substr(first, text.find_last_not_of(u' ') - first + 1);
        message->from = user->nick;
        message->dispatcher = user->console;
        if (message->kind == net::ChatKind::personal) {
            User* to = nullptr;
            for (auto& [_, other] : impl.users) {
                if (other.connection && other.chats() && other.nick == message->to) to = &other;
            }
            if (!to) {
                const auto none = trf("no player %s connected", utf8(message->to).c_str());
                send_to(*user, framed(P(Package::openrts_chat), net::encode_chat({.kind = net::ChatKind::server, .text = net::from_utf8(none)})));
                return;
            }
            const auto bytes = framed(P(Package::openrts_chat), net::encode_chat(*message));
            send_to(*to, bytes);
            if (to != user) send_to(*user, bytes);
            // Not its text: the log is the organisers' to show.
            impl.note(trf("chat: %s to %s (personal)", utf8(user->nick).c_str(), utf8(to->nick).c_str()));
            return;
        }
        message->to.clear();
        chat_to_all(*message);
        return;
    }
    // The voice (net/voice.hpp): a frame of a talk, to those who hear it.
    if (id == P(Package::openrts_voice)) {
        auto frame = net::decode_voice(body);
        if (!frame || !options_.voice || !(user->console || (user->playing && user->hears()))) return;
        // A player has no selector.
        if (frame->selector && !user->console) return;
        // An older openRTS has the train radio's channel alone.
        if (user->revision < net::v2::station_channel_revision) frame->channel = net::RadioChannel::train;
        voice_came(*user, std::move(*frame));
        return;
    }
    // A dispatcher's radio zone (net/voice.hpp), from his console: kept,
    // and every console told.
    if (id == P(Package::openrts_radio_zone)) {
        net::RadioZone station;
        auto zone = net::decode_radio_zone(body, &station);
        if (!zone || !user->console) return;
        const bool changed = user->radio_zone != *zone, station_changed = user->station_zone != station;
        if (!changed && !station_changed) return;
        user->radio_zone = std::move(*zone);
        user->station_zone = std::move(station);
        const auto nick = utf8(user->nick);
        // Rectangles too (2026-12-21); an older console's: circles alone.
        if (changed)
            impl.note(user->radio_zone.empty() ? trf("radio zone of dispatcher %s: the whole route", nick.c_str())
                      : user->radio_zone.rectangles.empty()
                          ? trf("radio zone of dispatcher %s: %zu circles", nick.c_str(), user->radio_zone.circles.size())
                          : trf("radio zone of dispatcher %s: %zu circles, %zu rectangles", nick.c_str(), user->radio_zone.circles.size(),
                                user->radio_zone.rectangles.size()));
        if (station_changed)
            impl.note(user->station_zone.empty() ? trf("station radio zone of dispatcher %s: as the train radio's", nick.c_str())
                                                 : trf("station radio zone of dispatcher %s: %zu circles, %zu rectangles", nick.c_str(),
                                                       user->station_zone.circles.size(), user->station_zone.rectangles.size()));
        send_radio_zones();
        return;
    }

    // An openRTS player (right after its login, in the menu): the answer
    // tells it the server is openRTS's too.
    if (id == P(Package::openrts_hello)) {
        const auto features = net::decode_openrts_hello(body);
        if (!features || user->console) return;
        if (!user->openrts) impl.note(trf("user %s plays openRTS", utf8(user->nick).c_str()));
        user->openrts = true;
        user->features = *features;
        send_to(*user, hello_answer());
        send_host_rights(*user);
        offer_udp(*user);
        if (user->chats() && !user->chat_told) {
            user->chat_told = true;
            for (const auto& line : impl.chat_history) send_to(*user, line);
            if (options_.voice && impl.recorder.on()) send_to(*user, recording_notice());
        }
        if (user->host) {
            for (const auto& line : std::exchange(impl.host_notices, {})) send_to(*user, line);
        }
        // Its trains' own states, for its openRTS to put back (0x45FB).
        for (const auto& [tid, t] : impl.trains) {
            if (t.owner != user->id || t.own_state.empty()) continue;
            for (const auto& part : net::encode_train_state(tid, t.own_state)) send_to(*user, framed(P(Package::openrts_train_state), part));
        }
        if (user->playing) {
            send_to(*user, framed(P(Package::openrts_weather), net::encode_openrts_weather(weather_)));
            send_to(*user, framed(P(Package::openrts_clock), net::encode_openrts_clock({.speed = speed_, .season = options_.season})));
            send_to(*user, framed(P(Package::openrts_weather_effects), net::encode_openrts_weather_effects(options_.weather_effects)));
        }
        return;
    }

    // A player's train pushing another (the pusher, 2026-12-07): the force
    // to the pushed train's owner, or on the train the server runs.
    if (id == P(Package::openrts_push)) {
        net::WireReader r(body);
        const auto train = r.u32();
        const auto car = r.u32();
        const float force = r.f32();
        auto* t = r.ok() && std::isfinite(force) && force > 0.0f ? impl.train(train) : nullptr;
        if (!t || t->owner == user->id || t->record.cars.empty()) return;
        const auto& cars = t->record.cars;
        if (cars.front().uid != car && cars.back().uid != car) return;
        // Only from a train at that end (2026-12-12): a pusher whose game
        // drew the other train where it was not (its cars out of step after
        // a coupling) pushed it from afar on and on, and it flew off at its
        // owner's at kilometres a second, through the trains on the line.
        if (!impl.pusher_near(*t, cars.front().uid == car, user->id)) {
            if (!impl.push_refused.contains({user->id, train})) {
                impl.push_refused.insert({user->id, train});
                impl.note(trf("train %u: a push from %s, whose trains are not at its end: refused", static_cast<unsigned>(train),
                              utf8(user->nick).c_str()));
            }
            return;
        }
        // A train it steps (its own, nobody's since 2026-12-14): the force
        // on its copy here.
        if (t->by_server || t->loose_here) {
            if (t->run.train && t->run.train->placed() && t->run.train->cars().size() == cars.size())
                t->run.train->set_push(cars.front().uid == car, (std::min)(force, 5.0e6f), 0.3);
            return;
        }
        const auto owner = impl.users.find(t->owner);
        if (owner != impl.users.end() && owner->second.playing && owner->second.connection && owner->second.openrts)
            transport_.send(owner->second.connection, framed(P(Package::openrts_push), body));
        return;
    }

    // A player's train passed a signal at danger (openRTS players): the
    // journal and every console.
    if (id == P(Package::openrts_signal_passed)) {
        net::WireReader r(body);
        const auto train = r.u32();
        const auto item = r.u32();
        const auto aspect = r.u8();
        const auto* t = r.ok() ? impl.train(train) : nullptr;
        if (!t || t->owner != user->id) return;
        std::string name = impl.signal_namer ? impl.signal_namer(item) : std::string{};
        if (name.empty()) name = trf("item %u", static_cast<unsigned>(item));
        const auto text = aspect == 0 ? trf("!!! train %u (No. %u, %s) passed signal %s at STOP", static_cast<unsigned>(train),
                                            static_cast<unsigned>(t->number), utf8(user->nick).c_str(), name.c_str())
                                      : trf("!!! train %u (No. %u, %s) passed signal %s at STOP_AND_PROCEED", static_cast<unsigned>(train),
                                            static_cast<unsigned>(t->number), utf8(user->nick).c_str(), name.c_str());
        impl.note(text);
        for (auto& [_, other] : impl.users)
            if (other.dispatches() && other.connection)
                transport_.send(other.connection, package(P(Package::console_reply), [&](net::WireWriter& w) { w.text_u32(net::from_utf8(text)); }));
        return;
    }

    // A train's motion 10 times a second (0x45EE, the fast positions): to
    // the other openRTS players, for a PLAYER train the server knows; off,
    // dropped (the players are told not to send it).
    if (id == P(Package::openrts_train_motion)) {
        if (!options_.fast_positions) return;
        const auto m = net::decode_openrts_motion(body);
        auto* t = m ? impl.train(m->train) : nullptr;
        if (!t || t->record.kind != kind_player) return;
        // Its driver's cab end and the way it moves (the console's routes).
        if (t->owner == user->id) {
            if (m->rear_cab != 0xFF && m->rear_cab != t->rear_cab) {
                impl.note(m->rear_cab ? trf("train %u driven from its rear cab", static_cast<unsigned>(m->train))
                                      : trf("train %u driven from its front cab", static_cast<unsigned>(m->train)));
                impl.set_cab(*t, m->train, m->rear_cab, transport_);
            }
            if (m->cab_car != 0xFFFF) t->cab_car = m->cab_car;
            // Its speed now, for a coupling's "who came up" (the position's
            // comes every 1.5 s).
            t->motion_speed = m->speed;
            t->motion_at = impl.now;
            if (std::abs(m->speed) > 0.01f) {
                t->last_sign = m->speed < 0.0f ? -1 : 1;
                t->backing_set.reset(); // moving, its way is what it does
            }
        }
        // On the server's clock (protocol v2 step 2, the one clock): the
        // sender's times kept as they are among themselves, put where the
        // earliest arrivals say (SenderClock); the clients draw every train
        // on that one time line.
        auto stamped = *m;
        stamped.server_us = t->motion_clock.place(m->sent_ms, arrived_us);
        const auto bytes = framed(id, net::encode_openrts_motion(stamped));
        for (auto& [uid, other] : impl.users) {
            if (uid == user->id || !other.playing || !other.connection || !other.openrts) continue;
            // By UDP while that player's hellos come (experimental), else TCP.
            if (options_.udp_positions && other.udp_token != 0 && transport_.send_datagram(other.connection, bytes)) continue;
            transport_.send(other.connection, bytes);
        }
        return;
    }
    // A car menu item done (0x45FE): to the other openRTS players. An
    // uncoupling (the coupling's item 1) of another's train is asked of the
    // train's own openRTS, which cuts it as its own cut; a train the server
    // runs the server cuts here (as the console's cut), a player at its
    // joint at its controls or not (testers 2026-12-04: a second driver's
    // uncoupling went nowhere).
    if (id == P(Package::openrts_car_action)) {
        if (const auto a = net::decode_openrts_car_action(body); a && a->coupling && a->item == 1) {
            if (auto* t = impl.train(a->train); t && t->by_server) {
                const std::uint32_t behind = a->front ? a->car : a->car + 1;
                if (behind > 0 && behind < t->record.cars.size() && !t->moving()) {
                    impl.note(trf("%s uncouples train %u before car %u", utf8(user->nick).c_str(), static_cast<unsigned>(a->train),
                                  static_cast<unsigned>(behind + 1)));
                    (void)cut_train(a->train, behind, 0, 0, 0);
                }
                return;
            }
        }
        // A bogie's chocks and handbrake (items 1-6, TrainView::
        // do_car_menu_item) kept in the train's record too, and in its run
        // when the server runs it: one who joins later, comes back or gets
        // it from a placement, and the consoles, see them as they are
        // (testers 2026-12-12: chocks its owner had taken away still stood
        // on another player's screen; the console could not tell).
        if (const auto a = net::decode_openrts_car_action(body); a && !a->coupling && a->item >= 1 && a->item <= 6) {
            if (auto* t = impl.train(a->train); t && a->car < t->record.cars.size()) {
                auto& car = t->record.cars[a->car];
                using Flags = simulation::Train::CarFlags;
                auto* run = t->by_server && t->run.train && a->car < t->run.train->cars().size() ? t->run.train.get() : nullptr;
                if (a->item <= 4) {
                    const bool on = a->item == 2 || a->item == 4;
                    const std::uint8_t end = a->item <= 2 ? simulation::chock_front : simulation::chock_rear;
                    const std::uint32_t bit = end == simulation::chock_front ? 0x100u : 0x200u;
                    car.flags = on ? (car.flags | bit) : (car.flags & ~bit);
                    if (run) run->set_car_flags(a->car, Flags::chocks, end, on);
                } else {
                    const float value = a->item == 6 ? 1.0f : 0.0f;
                    car.handbrake = value;
                    if (run) run->set_handbrake(a->car, value);
                }
            }
        }
        // A coupling's items (the hoses, the EP cable, the end cocks, the
        // cables, the coupler's lock; simulation::apply_joint_item) on a
        // train the server runs, as the player's menu did them at his
        // (testers 2026-12-23: in a network game the hoses and the EP cable
        // joined came apart again within a second or two, the menu's labels
        // at a coupling did not change: the server's car views carried its
        // own run's ends, which nothing changed). The test and the repair
        // take their time here too.
        if (const auto a = net::decode_openrts_car_action(body); a && a->coupling) {
            auto* t = impl.train(a->train);
            auto* run = t && t->by_server && t->run.train && a->car < t->run.train->cars().size() ? t->run.train.get() : nullptr;
            const auto item = static_cast<int>(a->item);
            namespace ji = simulation::joint_item;
            const bool free_end = run && (a->front ? a->car == 0 : a->car + 1 == run->cars().size());
            if (run && item == ji::cock_test && free_end) {
                (void)simulation::apply_joint_item(*run, a->car, a->front, ji::cocks_open);
                std::erase_if(t->joint_timers, [&](const auto& j) { return j.car == a->car && j.front == a->front && j.item == ji::cocks_shut; });
                t->joint_timers.push_back({.car = a->car, .front = a->front, .item = ji::cocks_shut, .at = impl.now + simulation::end_cock_test_seconds});
            } else if (run && item == ji::repair && free_end) {
                if (std::none_of(t->joint_timers.begin(), t->joint_timers.end(), [&](const auto& j) { return j.item == ji::repair; }))
                    t->joint_timers.push_back({.car = a->car, .front = a->front, .item = ji::repair, .at = impl.now + simulation::coupling_repair_seconds});
            } else if (run) {
                (void)simulation::apply_joint_item(*run, a->car, a->front, item);
            }
        }
        const auto bytes = framed(id, body);
        for (auto& [uid, other] : impl.users)
            if (uid != user->id && other.playing && other.connection && (other.openrts || other.console)) transport_.send(other.connection, bytes);
        return;
    }
    // A cab's doors from the engineer or a helper (0x45FD): to the others at
    // that train, only from one at it (its owner, one of its owners, a
    // helper). To every openRTS player before 2026-12-05: a train's number
    // given anew (the lowest free) left another player's game on its old
    // train of that number, and the two cabs told each other their doors,
    // which flapped two to five times a second (testers).
    if (id == P(Package::openrts_cab_doors)) {
        const auto doors = net::decode_openrts_cab_doors(body);
        const auto* t = doors ? impl.train(doors->train) : nullptr;
        const auto at_train = [&](const User& u) { return t && (t->owner == u.id || t->owner_entry(u.id) || u.helping == doors->train); };
        if (!t || !at_train(*user)) return;
        const auto bytes = framed(id, body);
        for (auto& [uid, other] : impl.users)
            if (uid != user->id && other.playing && other.connection && other.openrts && at_train(other)) transport_.send(other.connection, bytes);
        return;
    }
    // A train's passenger doors from its owner's openRTS (0x45FC): to the
    // other openRTS players and the consoles (not to rts1.exe).
    if (id == P(Package::openrts_doors)) {
        net::WireReader r(body);
        auto* t = impl.train(r.u32());
        if (!r.ok() || !t || t->owner != user->id) return;
        keep_look(*t, id, body);
        const auto bytes = framed(id, body);
        for (auto& [uid, other] : impl.users)
            if (uid != user->id && other.playing && other.connection && (other.openrts || other.console)) transport_.send(other.connection, bytes);
        return;
    }
    // A train's own state from its owner's openRTS, in parts (0x45FB).
    if (id == P(Package::openrts_train_state)) {
        const auto part = net::decode_train_state(body);
        if (!part || part->parts > 64) return;
        auto* t = impl.train(part->train);
        if (!t || t->owner != user->id) return;
        auto& parts = impl.state_parts[part->train];
        if (part->part == 0) parts.assign(part->parts, {});
        if (parts.size() != part->parts) return;
        parts[part->part] = part->bytes;
        if (part->part + 1u != part->parts) return;
        net::Bytes whole;
        for (const auto& p : parts) whole.insert(whole.end(), p.begin(), p.end());
        impl.state_parts.erase(part->train);
        t->own_state = std::move(whole);
        ++t->own_states;
        return;
    }

    // The startup data: only for a player with a train, or one coming back;
    // an openRTS player walks in without one (to look round, to help another:
    // docs/server.md, "Helpers").
    if (id == P(Package::snapshot)) {
        bool owns = false;
        for (const auto& [_, t] : impl.trains) owns = owns || t.owner == user->id;
        if (user->playing || (!owns && !user->played && !user->console && !user->openrts)) {
            send_to(*user, code_only(P(Package::snapshot_again)));
            return;
        }
        send_world(*user);
        return;
    }
    if (!user->playing) return;

    if (id == P(Package::console_command)) {
        if (!user->dispatches()) return;
        net::WireReader r(body);
        const auto line = utf8(r.text_u32());
        if (!r.ok()) return;
        impl.note(utf8(user->nick) + "> " + line);
        command_by_ = utf8(user->nick);
        auto answer = console_commands_ ? console_commands_(line) : std::string(tr("this server takes no commands"));
        command_by_.clear();
        send_to(*user, package(P(Package::console_reply), [&](net::WireWriter& w) { w.text_u32(net::from_utf8(answer)); }));
        impl.next_console = 0.0; // the state at once
        return;
    }

    // A console's train form: the train's name and notes (0x461A; RTS's
    // console sends them so, the server to everyone).
    if (user->dispatches() && id == P(Package::train_names)) {
        net::WireReader r(body);
        const auto train = r.u32();
        auto name = r.text_u32();
        auto notes = r.text_u32();
        if (!r.ok()) return;
        std::string result;
        if (!set_names(train, std::move(name), std::move(notes), result)) impl.note(utf8(user->nick) + ": " + result);
        return;
    }
    // RTS's console's menu for a TRAFFIC train (train, u8: the flag's new
    // state): "Начать движение" / "Остановить" (0x4505), "Изменить
    // направление" (0x4506), "Разрешить прицепку" (0x4509); and "Задать
    // скорость" (0x4508: train, f32 speed, top speed, acceleration,
    // deceleration; the first is not a target, rts_server.exe's capture).
    if (user->dispatches() && (id == P(Package::train_go) || id == P(Package::train_reverse) || id == P(Package::train_allow_coupling))) {
        net::WireReader r(body);
        const auto train = r.u32();
        const auto value = r.u8();
        if (!r.ok()) return;
        std::string error;
        bool done = true;
        if (id == P(Package::train_go)) done = traffic_go(train, value != 0, error);
        if (id == P(Package::train_allow_coupling)) done = traffic_couple(train, value != 0, error);
        if (id == P(Package::train_reverse)) {
            const auto* t = impl.train(train);
            if (t && ((t->traffic_flags & 0x04u) != 0) != (value != 0)) done = traffic_turn(train, error);
        }
        if (!done) impl.note(utf8(user->nick) + ": " + error);
        return;
    }
    if (user->dispatches() && id == P(Package::train_speed)) {
        net::WireReader r(body);
        const auto train = r.u32();
        (void)r.f32();
        const auto top = r.f32();
        const auto acceleration = r.f32();
        const auto deceleration = r.f32();
        if (!r.ok()) return;
        std::string error;
        if (!traffic_speed(train, top, acceleration, deceleration, error)) impl.note(utf8(user->nick) + ": " + error);
        return;
    }
    // A console's hand on the line (RTS's console's own packages).
    if (user->dispatches() && id == P(Package::substation)) {
        if (const auto s = net::decode_substation(body)) {
            std::string result;
            if (!set_substation(s->id, (s->flags & 1u) != 0, s->voltage, result)) impl.note(utf8(user->nick) + ": " + result);
        }
        return;
    }
    if (user->dispatches() && id == P(Package::section_source)) {
        if (const auto s = net::decode_section_source(body)) {
            std::string result;
            if (!set_section_source(s->section, s->source, result)) impl.note(utf8(user->nick) + ": " + result);
        }
        return;
    }
    // A console's hand on a track retarder (RTS: from dispatchers only).
    if (id == P(Package::track_object_value)) {
        if (!user->dispatches()) return;
        if (const auto v = net::decode_track_object_value(body)) {
            std::string result;
            if (!set_retarder(v->object, static_cast<int>(v->index), v->value, result)) impl.note(utf8(user->nick) + ": " + result);
        }
        return;
    }
    // A console's RTS packages (Legacy): its hand route and its junctions.
    if (user->dispatches() && id == P(Package::route_left)) {
        net::WireReader r(body);
        const auto train = r.u32();
        const auto length = r.f32();
        const auto flag = r.u8();
        if (!r.ok()) return;
        std::string result;
        const RouteOrigin origin(*this, trf("player %s from the map", utf8(user->nick).c_str()));
        if (length < 0.0f) {
            if (!cancel_route(train, result)) impl.note(utf8(user->nick) + ": " + result);
        } else if (!lay_route(train, length, (flag & 1) != 0, result)) {
            impl.note(utf8(user->nick) + ": " + result);
            send_to(*user, package(P(Package::console_reply), [&](net::WireWriter& w) { w.text_u32(net::from_utf8(std::string(tr("error: ")) + result)); }));
        }
        impl.next_console = 0.0;
        return;
    }
    // A console's signal control (0x4618, rts_server.exe 0x40FB90): the unit
    // takes the mode; manual holds the aspect given, the dispatcher's when
    // the flag is set. The change goes to everyone with the next step.
    if (user->dispatches() && id == P(Package::signal_control)) {
        const auto control = net::decode_signal_control(body);
        if (!control) return;
        std::string error;
        if (!control_signal_unit(*control, error)) {
            impl.note(utf8(user->nick) + ": " + error);
            send_to(*user, package(P(Package::console_reply), [&](net::WireWriter& w) { w.text_u32(net::from_utf8(std::string(tr("error: ")) + error)); }));
        }
        return;
    }
    // A console's segment (0x450B, rts_server.exe 0x454194 / 0x469804): its
    // station route by ID, checked against the route database by its
    // station and its start point's tile; the answer is 0x450C.
    if (user->dispatches() && id == P(Package::route_segment)) {
        const auto segment = net::decode_route_segment(body);
        if (!segment) return;
        std::string error;
        std::optional<std::uint32_t> made;
        const auto* route = impl.station_routes ? impl.station_routes->route(segment->route) : nullptr;
        bool same = route != nullptr && net::from_utf8(route->data->station) == segment->station;
        if (same && route->start) {
            const auto& position = impl.station_routes->points()[*route->start].data->point1.position;
            same = static_cast<std::int16_t>(position.tile_x) == segment->tile_x && static_cast<std::int16_t>(position.tile_z) == segment->tile_z;
        }
        if (!same) {
            error = trf("station route %u of %s is not this route database's", static_cast<unsigned>(segment->route), utf8(segment->station).c_str());
        } else {
            made = add_segment({.train = segment->train,
                                .route = segment->route,
                                .reverse = segment->reverse != 0,
                                .hold = segment->hold != 0,
                                .reversed = segment->reversed != 0,
                                .priority = segment->priority},
                               error);
        }
        if (!made) impl.note(utf8(user->nick) + ": " + error);
        send_to(*user, framed(P(Package::route_segment_reply),
                              net::encode_route_segment_reply({.request = segment->id,
                                                               .id = made.value_or(0),
                                                               .ok = static_cast<std::uint8_t>(made ? 1 : 0),
                                                               .text = made ? std::u16string{} : net::from_utf8(error)})));
        return;
    }
    // openRTS's console asks what a train can take next (the window's
    // "Станционные маршруты"): the answer is console_next_reply.
    if (user->dispatches() && id == P(Package::console_next)) {
        const auto ask = net::decode_console_next_ask(body);
        if (!ask) return;
        const auto next = next_routes(ask->train, ask->back);
        // What of it stands set already, just before the answer (an older console leaves the package).
        if (const auto standing = net::encode_console_standing(next); !standing.empty()) send_to(*user, framed(P(Package::openrts_console_standing), standing));
        send_to(*user, framed(P(Package::console_next_reply), net::encode_console_next(next)));
        return;
    }
    // openRTS's console sets a route on its map as the server's own map does
    // (preview, set, fetch the request to edit): console_route_reply.
    if (user->dispatches() && id == P(Package::console_route)) {
        const auto ask = net::decode_console_route_ask(body);
        if (!ask) return;
        const auto spot = [](const net::ConsoleRouteSpot& s) { return simulation::TrackLocation{.node = s.node, .offset = s.offset}; };
        RouteRequest request;
        request.rear_first = ask->rear_first;
        request.shunting = ask->shunting;
        request.invitation = ask->invitation && !ask->shunting;
        if (ask->from) request.from = simulation::TrackLocation{ask->from->node, ask->from->offset, ask->from->forward};
        const std::uint32_t route_train = ask->from ? 0u : ask->train; // a route without a train: preview_route's 0
        if (ask->end) request.end = spot(*ask->end);
        for (const auto& v : ask->via) request.via.push_back(spot(v));
        for (const auto& [node, branch] : ask->branches) request.branches[node] = branch;
        net::ConsoleRouteAnswer answer{.kind = ask->kind, .train = ask->train};
        if (ask->kind == net::ConsoleRouteAsk::Kind::fetch) {
            if (const auto kept = route_request(ask->train)) {
                request = *kept;
                net::ConsoleRouteAsk echo{.kind = net::ConsoleRouteAsk::Kind::fetch, .train = ask->train,
                                          .rear_first = kept->rear_first, .shunting = kept->shunting, .invitation = kept->invitation};
                if (kept->end) echo.end = net::ConsoleRouteSpot{kept->end->node, kept->end->offset};
                for (const auto& v : kept->via) echo.via.push_back({v.node, v.offset});
                for (const auto& [node, branch] : kept->branches) echo.branches.emplace_back(node, branch);
                answer.request = std::move(echo);
            }
        }
        const auto key = std::pair{user->id, ask->train};
        if (ask->kind == net::ConsoleRouteAsk::Kind::set) {
            // Compared with the way this console was last shown for the
            // same request (the end, points, branches, direction).
            const simulation::RouteLeg* shown = nullptr;
            if (const auto it = impl.shown_ways.find(key); it != impl.shown_ways.end() && same_request(it->second.request, request))
                shown = &it->second.leg;
            std::string result;
            const RouteOrigin origin(*this, trf("player %s from the map", utf8(user->nick).c_str()));
            answer.ok = route_train == 0 ? set_free_route(request, result, shown).has_value() : set_requested_route(ask->train, request, result, shown);
            answer.message = net::from_utf8(result);
            if (!answer.ok) answer.block = preview_route(route_train, request).block;
            impl.note(utf8(user->nick) + ": " + result);
            impl.shown_ways.erase(key);
        }
        if (ask->kind != net::ConsoleRouteAsk::Kind::set || answer.ok) {
            const auto preview = preview_route(route_train, request);
            if (ask->kind != net::ConsoleRouteAsk::Kind::set) {
                answer.ok = preview.ok;
                // A way: what would stop it being set now (an older console
                // shows no message with a way).
                answer.message = net::from_utf8(preview.ok ? preview.warning : preview.error);
                answer.block = preview.block;
                if (preview.ok) impl.shown_ways[key] = {.request = request, .leg = preview.leg};
                else impl.shown_ways.erase(key);
            }
            if (preview.ok) {
                for (const auto& s : preview.leg.spans) answer.spans.push_back({.node = s.node, .forward = s.forward, .from = s.from, .to = s.to});
                answer.junctions = static_cast<std::uint32_t>(preview.leg.junctions.size());
            }
        }
        send_to(*user, framed(P(Package::console_route_reply), net::encode_console_route_answer(answer)));
        return;
    }
    // Its cancel (0x450D, 0x469C68): the answer is 0x450C.
    if (user->dispatches() && id == P(Package::route_segment_cancel)) {
        net::WireReader r(body);
        const auto segment = r.u32();
        if (!r.ok()) return;
        std::string error;
        const bool ok = cancel_segment(segment, error);
        send_to(*user, framed(P(Package::route_segment_reply),
                              net::encode_route_segment_reply({.request = segment,
                                                               .id = 0,
                                                               .ok = static_cast<std::uint8_t>(ok ? 1 : 0),
                                                               .text = ok ? std::u16string{} : net::from_utf8(error)})));
        return;
    }
    if (user->dispatches() && id == P(Package::junction)) {
        net::WireReader r(body);
        const auto index = r.u32();
        const auto branch = r.u32();
        if (!r.ok()) return;
        std::string error;
        if (!set_junction(index + 1, branch, std::nullopt, error)) {
            send_to(*user, package(P(Package::console_reply), [&](net::WireWriter& w) { w.text_u32(net::from_utf8(std::string(tr("error: ")) + error)); }));
        } else if (const auto it = impl.thrown.find(index + 1); it != impl.thrown.end() && it->second.at == impl.now) {
            it->second.by = trf("the dispatcher %s", utf8(user->nick).c_str());
        }
        return;
    }

    if (id == P(Package::console_place)) {
        if (!user->dispatches()) return;
        const auto place = net::decode_console_place(body);
        if (!place) return;
        impl.note(trf("%s> place %s (%zu cars)", utf8(user->nick).c_str(), utf8(place->consist).c_str(), place->cars.size()));
        auto answer = console_place_ ? console_place_(*place) : std::string(tr("this server takes no consists"));
        send_to(*user, package(P(Package::console_reply), [&](net::WireWriter& w) { w.text_u32(net::from_utf8(answer)); }));
        impl.next_console = 0.0;
        return;
    }

    switch (id) {
    // Relayed to everyone else, unread.
    case P(Package::joint_action):
    case P(Package::object_state):
    case P(Package::object_sound):
    case P(Package::car_action):
        relay(user->id);
        return;
    // Relayed and kept.
    case P(Package::car_cargo): {
        net::WireReader r(body);
        const auto tid = r.u32();
        const auto car = r.u32();
        // An openRTS from before 2026-12-27 says nothing of the loaded file's
        // own cargo: what is kept of it goes on with his word of the rest.
        net::Bytes told(body.begin(), body.end());
        if (auto* t = impl.train(tid); t && r.ok()) {
            for (const auto& kept : t->record.cargo) {
                net::WireReader k(kept);
                if (k.u32() == tid && k.u32() == car) told = net::with_own_cargo(body, kept);
            }
            // The industry's statistics: what this player's openRTS loaded or
            // unloaded (its loads against the car's last; openRTS's body only).
            if (const auto now = net::decode_openrts_car_cargo(told); now && t->run.train && !user->console) {
                const auto ids = t->run.train->car_ids();
                if (car < ids.size() && ids[car].value != 0) {
                    const auto before = impl.kept_loads(*t, tid, car);
                    auto loads = impl.industry_loads(*now);
                    // His old openRTS and nothing kept: whole for it, as before.
                    if (!now->own && !before.empty() && before.front().own) loads.insert(loads.begin(), before.front());
                    impl.industry.set_loads(ids[car].value, loads, utf8(user->nick), before);
                    impl.work_stores(*t, car, before, loads);
                    impl.work_works(*t, car, now->pickup, user->revision >= net::v2::works_revision, before, loads);
                }
            }
            std::erase_if(t->record.cargo, [&](const net::Bytes& b) {
                net::WireReader k(b);
                return k.u32() == tid && k.u32() == car;
            });
            t->record.cargo.push_back(told);
            impl.weigh_car(*t, car);
        }
        to_playing(framed(id, told), user->id);
        return;
    }
    case P(Package::derail): {
        net::WireReader r(body);
        if (auto* t = impl.train(r.u32()); t && r.ok()) t->record.derail = net::Bytes(body.begin(), body.end());
        relay(user->id);
        return;
    }
    case P(Package::train_wake): {
        // A STATIC train set moving becomes LOOSE (0x4605 to everyone).
        net::WireReader r(body);
        if (auto* t = impl.train(r.u32()); t && r.ok() && t->record.kind == kind_static) {
            t->record.kind = kind_loose;
            to_playing(info_package(t->record, t->number), 0);
        }
        relay(user->id);
        return;
    }
    // The looks, lights and sounds: to the players within 3 km of the train.
    // A car's whole view (openrts_car_view) only to players who take it;
    // they have its lights from it alone, not light by light (car_light)
    // when its owner sends it (2026-11-29).
    case P(Package::car_light):
    case P(Package::sound_trigger):
    case P(Package::sound_state):
    case P(Package::car_state):
    case P(Package::sound_values):
    case P(Package::openrts_car_view): {
        net::WireReader r(body);
        auto* t = impl.train(r.u32());
        if (!t || !r.ok()) return; // RTS sends nothing for a train it does not know
        keep_look(*t, id, body);
        const auto at = impl.where(*t);
        const auto bytes = framed(id, body);
        const bool view = id == P(Package::openrts_car_view);
        const bool light = id == P(Package::car_light);
        for (auto& [uid, other] : impl.users) {
            if (uid == user->id || !other.playing || !other.connection) continue;
            if (view && !other.views()) continue;
            if (light && user->views() && other.views()) continue;
            const auto there = other.where();
            const auto asked = impl.asked.find({t->record.id, uid});
            const bool answer = asked != impl.asked.end() && asked->second >= impl.now;
            if (!answer && at && there && std::hypot(at->x - there->x, at->z - there->z) > look_range) continue;
            transport_.send(other.connection, bytes);
        }
        return;
    }
    case P(Package::helper): {
        const auto note = net::decode_helper_note(body);
        if (!note || !user->openrts) return;
        using net::HelperKind;
        using net::HelperState;
        if (note->kind == HelperKind::ask) {
            // 0: he helps no more, an owner gives his share of it up.
            if (note->train == 0 && user->helping)
                if (auto* left = impl.train(user->helping)) std::erase_if(left->owners, [&](const Train::Owner& o) { return o.user == user->id; });
            // Coming aboard (a door): an owner stays one of the train he
            // was on (testers 2026-12-02: out on foot and back through a
            // door, the second engineer of a double heading was a guest,
            // and lost his engine at the cut).
            end_helping(*user, HelperState::ended, note->train != 0);
            if (note->train == 0) return;
            auto* t = impl.train(note->train);
            // One of its owners comes aboard as one, whatever its doors, in
            // the car he came in by.
            if (user->owners() && t)
                if (auto* entry = t->owner_entry(user->id)) {
                    if (note->seat != 0) entry->seat = note->seat;
                    start_helping(*user, note->train);
                    return;
                }
            // A server with owners (stage 2): anyone may come aboard, through
            // a door an owner's "doors" right opens, or a multiple unit's
            // passenger doors standing open; nobody asks the engineer.
            if (user->owners() && t && (t->owner || t->by_server) && t->owner != user->id) {
                const auto rights = rights_on(*t, *user);
                const bool open = (note->value & 1) != 0;
                if (!(rights & net::rights_doors) && !open) {
                    send_helper(*user, {.kind = HelperKind::helping, .train = note->train, .value = static_cast<std::uint8_t>(HelperState::refused)});
                    impl.note(trf("user %s may not come aboard train %u: its doors are shut", utf8(user->nick).c_str(), static_cast<unsigned>(note->train)));
                    return;
                }
                user->guest_rights = rights;
                user->guest_seat = note->seat;
                start_helping(*user, note->train);
                return;
            }
            // A train the server runs: at its controls at once (the
            // server's helper, as its engineer is).
            if (t && t->by_server) {
                start_helping(*user, note->train);
                return;
            }
            const auto engineer = t && t->owner ? impl.users.find(t->owner) : impl.users.end();
            if (!t || engineer == impl.users.end() || engineer->second.id == user->id || !engineer->second.playing
                || !engineer->second.connection || !engineer->second.openrts) {
                send_helper(*user, {.kind = HelperKind::helping, .train = note->train, .value = static_cast<std::uint8_t>(HelperState::cannot)});
                impl.note(trf("user %s cannot help on train %u", utf8(user->nick).c_str(), static_cast<unsigned>(note->train)));
                return;
            }
            user->asking = note->train;
            send_helper(engineer->second, {.kind = HelperKind::asked, .train = note->train, .user = user->id, .nick = user->nick});
            send_helper(*user, {.kind = HelperKind::helping, .train = note->train, .user = engineer->second.id,
                                .value = static_cast<std::uint8_t>(HelperState::waiting), .nick = engineer->second.nick});
            impl.note(trf("user %s asks to help %s on train %u", utf8(user->nick).c_str(), utf8(engineer->second.nick).c_str(),
                          static_cast<unsigned>(note->train)));
            return;
        }
        if (note->kind == HelperKind::rights) {
            if (note->nick.empty() || note->nick == user->nick) return;
            const auto bits = static_cast<std::uint8_t>(note->value & (net::rights_doors | net::rights_controls));
            if (bits) user->grants[note->nick] = bits;
            else user->grants.erase(note->nick);
            // A guest aboard his trains: his rights as they are now.
            for (auto& [uid, other] : impl.users) {
                if (other.nick != note->nick || !other.helping) continue;
                const auto* on = impl.train(other.helping);
                if (!on || on->owner_entry(uid) || !(on->owner == user->id || on->owner_entry(user->id))) continue;
                other.guest_rights = rights_on(*on, other);
                start_helping(other, other.helping);
            }
            return;
        }
        if (note->kind == HelperKind::answer || note->kind == HelperKind::drop) {
            const auto helper = impl.users.find(note->user);
            if (helper == impl.users.end()) return;
            const auto on = helper->second.helping ? helper->second.helping : helper->second.asking;
            const auto* t = impl.train(on);
            if (!t || t->owner != user->id || on != note->train) return;
            if (note->kind == HelperKind::answer && note->value != 0 && helper->second.asking == on) {
                start_helping(helper->second, on);
            } else {
                end_helping(helper->second, note->kind == HelperKind::answer && helper->second.asking ? HelperState::refused : HelperState::ended);
            }
        }
        return;
    }
    case P(Package::openrts_helper_cars):
    case P(Package::helper_cab): {
        // The engineer's cab, and his train's cars (0x45E5), to his helpers
        // on that train.
        net::WireReader r(body);
        const auto train = r.u32();
        const auto* t = r.ok() ? impl.train(train) : nullptr;
        if (!t || t->owner != user->id) return;
        const auto bytes = framed(id, body);
        for (const auto& [_, other] : impl.users) {
            if (other.helping == train && other.playing && other.connection) transport_.send(other.connection, bytes);
        }
        return;
    }
    case P(Package::openrts_handover): {
        // Cars handed over (openrts_handover_ask), in parts: on to their new
        // owner once all came. Taken in, the sender goes on as his helper,
        // in the cab he drove from.
        const auto part = net::decode_handover(body);
        if (!part || part->parts > 64) return;
        const auto h = impl.handovers.find(part->into);
        if (h == impl.handovers.end() || h->second.from != user->id) return;
        auto& parts = h->second.parts;
        if (part->part == 0) parts.assign(part->parts, {});
        if (parts.size() != part->parts) return;
        parts[part->part] = framed(id, body);
        if (std::any_of(parts.begin(), parts.end(), [](const net::Bytes& p) { return p.empty(); })) return;
        auto handover = std::move(h->second);
        impl.handovers.erase(h);
        std::size_t bytes = 0;
        for (const auto& p : handover.parts) bytes += p.size();
        const auto to = impl.users.find(handover.to);
        if (to != impl.users.end() && to->second.connection)
            for (const auto& p : handover.parts) transport_.send(to->second.connection, p);
        impl.note(trf("user %s handed train %u's cars over (%zu bytes)", utf8(user->nick).c_str(), static_cast<unsigned>(part->into), bytes));
        if (handover.why == 1 && part->seat != 0) {
            auto* t = impl.train(part->into);
            if (t && t->owner == handover.to && to != impl.users.end() && to->second.openrts) {
                end_helping(*user, net::HelperState::ended);
                std::erase_if(t->owners, [&](const Train::Owner& c) { return c.user == user->id; });
                t->owners.push_back({.user = user->id, .seat = part->seat, .number = handover.number, .subtype = handover.subtype});
                start_helping(*user, part->into);
            }
        }
        return;
    }
    case P(Package::helper_input): {
        // A helper's hand to his engineer.
        const auto input = net::decode_helper_input(body);
        if (!input || !user->helping || input->train != user->helping) return;
        auto* t = impl.train(input->train);
        // A guest without the "controls" right: where he is, not his hand.
        if (t && user->owners() && !t->owner_entry(user->id) && !(user->guest_rights & net::rights_controls) &&
            input->kind != net::HelperInputKind::watch)
            return;
        // An owner's seat: the cab he is in now (a cut takes him with it).
        if (t && input->kind == net::HelperInputKind::watch && input->car < t->record.cars.size())
            if (auto* o = t->owner_entry(user->id)) o->seat = t->record.cars[input->car].uid;
        // A train the server runs: the hand on its DLLs here, as an
        // engineer's openRTS does a helper's.
        if (t && t->by_server) {
            if (!t->dlls || !t->run.train) return;
            const auto cars = t->run.train->cars().size();
            auto& consist = t->dlls->consist();
            if (input->car < cars) {
                if (input->kind == net::HelperInputKind::watch) {
                    t->watched[input->car] = impl.now + 3.0;
                    user->watch_car = input->car;
                } else if (input->kind == net::HelperInputKind::operate) {
                    (void)consist.operate(input->car, input->id, input->state);
                } else if (input->kind == net::HelperInputKind::drag) {
                    (void)consist.drag(input->car, input->id, input->delta, input->release);
                }
            }
            for (auto& line : t->dlls->take_log()) impl.note(trf("train %u DLLs: %s", static_cast<unsigned>(input->train), line.c_str()));
            return;
        }
        if (!t || !t->owner) return;
        if (const auto engineer = impl.users.find(t->owner); engineer != impl.users.end() && engineer->second.playing) {
            send_to(engineer->second, framed(id, body));
        }
        return;
    }
    case P(Package::player_pos): {
        if (body.size() < 44) return;
        user->position = net::Bytes(body.begin(), body.begin() + 44);
        // Relayed with the sender's id in front and its name after (84 bytes in play).
        net::WireWriter w;
        w.begin(P(Package::player_pos));
        w.u32(user->id);
        w.bytes(body.subspan(4, 40));
        for (std::size_t i = 0; i < 42; ++i) w.u16(i < user->nick.size() ? static_cast<std::uint16_t>(user->nick[i]) : 0);
        w.end();
        const auto whole = w.take();
        // Revision 5: one who had his place with the name once gets it
        // without (v2::PlayerAt; the event of 2026-12-19: a quarter of the
        // server's sending was these places, 84 of their 134 bytes the name).
        net::v2::PlayerAt at{.user = user->id};
        std::copy_n(body.begin() + 4, at.place.size(), at.place.begin());
        const auto bare = net::v2::encode(at);
        for (auto& [uid, other] : impl.users) {
            if (uid == user->id || !other.playing || !other.connection) continue;
            if (options_.lean_sending && other.v2 && other.revision >= net::v2::compact_revision && !other.names_told.insert(user->id).second) {
                transport_.send_message(other.connection, static_cast<std::uint32_t>(net::v2::MessageType::player_at), bare);
            } else {
                transport_.send(other.connection, whole);
            }
        }
        return;
    }
    case P(Package::state_request): {
        // Forwarded to the train's owner (rts_server.exe 0x40FB90 takes mode 2).
        net::WireReader r(body);
        const auto mode = r.u32();
        const auto* t = impl.train(r.u32());
        if (!t || !r.ok()) return;
        // Protocol v2 step 2 (item 4): its look from the server, never by
        // asking its owner, when the server keeps it whole (a train it runs,
        // nobody's, or one whose owner's openRTS sent every car's view since
        // its cars last changed). Always answered (the user, 2026-12-18: a
        // client resyncing gets them from the server's keeping): at most once
        // in look_ask_every a train to him, as its owner is asked; one asked
        // within that is answered once it is up (the step's pass). Else its
        // owner is asked, as before.
        if (mode == 2 && (looks_whole(*t) || !t->owner)) {
            if (const auto given = user->looks_given.find(t->record.id);
                given != user->looks_given.end() && impl.now - given->second < look_ask_every) {
                user->looks_owed.insert(t->record.id);
                return;
            }
            for (auto& [look, look_body] : kept_looks(*t, *user)) send_to(*user, framed(look, look_body));
            user->looks_given[t->record.id] = impl.now;
            user->looks_owed.erase(t->record.id);
            return;
        }
        if (!t->owner) return;
        if (const auto owner = impl.users.find(t->owner); owner != impl.users.end() && owner->second.playing) {
            std::erase_if(impl.asked, [&](const auto& entry) { return entry.second < impl.now; });
            impl.asked[{t->record.id, user->id}] = impl.now + 15.0;
            auto& ask = impl.look_asks[t->record.id];
            if (impl.now - ask.sent < look_ask_every) {
                ask.again = true;
                return;
            }
            ask = {.sent = impl.now, .again = false};
            send_to(owner->second, framed(id, body));
        }
        return;
    }
    case P(Package::train_pos): {
        const auto update = net::decode_train_pos(body);
        if (!update) return;
        auto* t = impl.train(update->train);
        // Taken for a PLAYER train from any sender, as rts_server.exe does.
        if (!t || t->record.kind != kind_player) return;
        // A position with another car count is dropped (rts_server.exe
        // 0x40FB90: the speed is kept, the place and the relay are not), and
        // the train stands still on every map: say so once.
        if (update->pos.cars.size() != t->record.cars.size()) {
            if (!t->count_warned) {
                t->count_warned = true;
                impl.note(trf("train %u: a position with %zu cars from %s, the server has %zu: dropped", static_cast<unsigned>(update->train),
                              update->pos.cars.size(), utf8(user->nick).c_str(), t->record.cars.size()));
            }
            return;
        }
        t->count_warned = false;
        t->record.pos = update->pos;
        t->record.forced = false;
        if (std::abs(update->pos.speed) > 0.01f) {
            t->last_sign = update->pos.speed < 0.0f ? -1 : 1;
            t->backing_set.reset();
        }
        if (std::abs(update->pos.speed) > 0.01f) {
            t->record.stands = false;
            t->record.state = 2;
            t->stood_at = -1.0;
        }
        t->left_at = -1.0;
        t->placed_at = impl.now;
        impl.place_sim(*t);
        relay(user->id);
        return;
    }
    case P(Package::train_stands): {
        const auto tid = net::decode_train_id(body);
        auto* t = tid ? impl.train(*tid) : nullptr;
        if (!t) return;
        t->record.stands = true;
        if (t->record.pos) {
            t->record.pos->speed = 0.0f;
            t->record.pos->acceleration = 0.0f;
        }
        t->stood_at = impl.now;
        t->left_at = -1.0;
        if (t->run.train) t->run.train->add_velocity(-static_cast<float>(t->run.train->speed()));
        to_playing(framed(id, body), user->id);
        if (t->record.pos) to_playing(pos_package(t->record), user->id);
        return;
    }
    case P(Package::junction): {
        // A player's train ran through it, or left it behind (rts1.exe
        // 0x4CBFC4): taken as sent, as rts_server.exe does (0x40C52C), but
        // a junction the dispatcher locked; told to the others.
        net::WireReader r(body);
        const auto index = r.u32();
        const auto branch = r.u32();
        if (!r.ok()) return;
        const auto node = index + 1;
        const auto* n = impl.network.node(node);
        auto* state = impl.network.junction(node);
        if (!n || n->kind != formats::TrackNodeKind::junction || !state || branch >= n->branch_count()) return;
        // Not one the dispatcher locked, nor one a laid route holds (the
        // dispatcher's routes hold till the train's tail is past them), nor
        // one under another train or just in front of it (a switch set back
        // behind the sender's tail ran a train standing on it down the
        // wrong track; testers 2026-11-21).
        bool under_other = false;
        for (const auto& [_, t] : impl.trains) {
            if (!t.run.train || !t.run.train->placed() || t.owner == user->id) continue;
            const auto under = net::junctions_under(impl.network, *t.run.train);
            if (std::find(under.begin(), under.end(), node) != under.end()) {
                under_other = true;
                break;
            }
        }
        if (!impl.locked.contains(node) && !impl.holder(node) && !impl.release_lock(node, 0, std::nullopt) && !under_other
            && state->selected != branch) {
            state->selected = branch;
            impl.note_thrown(node, utf8(user->nick));
        }
        const auto now_state = net::JunctionState{.index = index, .branch = state->selected,
                                                  .lock = static_cast<std::uint8_t>(impl.locked.contains(node) ? 1 : 0)};
        impl.told_branch[node] = state->selected;
        // The sender is answered too: an openRTS client under a route asks
        // without throwing the switch itself (0.52.0), and takes the next
        // package for the junction as the answer (review of 2026-11-29).
        if (state->selected == branch) to_playing(junction_package(now_state), user->id);
        send_to(*user, junction_package(now_state));
        return;
    }
    case P(Package::junction_request): {
        net::WireReader r(body);
        const auto index = r.u32();
        const auto branch = r.u32();
        if (!r.ok()) return;
        const auto node = index + 1;
        const auto* n = impl.network.node(node);
        const auto* state = impl.network.junction(node);
        if (!n || n->kind != formats::TrackNodeKind::junction || !state || branch >= n->branch_count()) return;
        // A locked junction, or one a train stands on, stays: the sender
        // gets its state back.
        const auto* releasing = impl.release_lock(node, 0, std::nullopt);
        const auto holder = impl.holder(node) ? impl.holder(node) : releasing ? std::optional<std::uint32_t>{releasing->train} : std::nullopt;
        const bool held = holder.has_value() && state->selected != branch;
        // Nor under any train (testers 2026-12-21: the occupancy missed one nobody drives).
        const auto under = state->selected != branch ? impl.train_on_junction(node) : 0;
        const bool moves = state->selected != branch;
        const bool done = !impl.locked.contains(node) && !held && under == 0 && (state->selected == branch || impl.network.throw_junction(node, branch));
        if (done && moves) impl.note_thrown(node, utf8(user->nick));
        const auto now_state = net::JunctionState{.index = index, .branch = impl.network.junction(node)->selected,
                                                  .lock = static_cast<std::uint8_t>(impl.locked.contains(node) ? 1 : 0)};
        if (done) {
            to_playing(junction_package(now_state), 0);
        } else {
            send_to(*user, junction_package(now_state));
            const auto nick = utf8(user->nick);
            impl.note(impl.locked.contains(node) ? trf("junction %u refused to %s (locked)", static_cast<unsigned>(node), nick.c_str())
                      : under != 0 && !held
                          ? trf("junction %u refused to %s (under train %s)", static_cast<unsigned>(node), nick.c_str(), impl.train_label(under).c_str())
                      : held && is_free_route(*holder)
                          ? trf("junction %u refused to %s (on route %s, no train)", static_cast<unsigned>(node), nick.c_str(),
                                impl.train_label(*holder).c_str())
                      : held ? trf("junction %u refused to %s (on train %s's route)", static_cast<unsigned>(node), nick.c_str(),
                                   impl.train_label(*holder).c_str())
                             : trf("junction %u refused to %s (occupied)", static_cast<unsigned>(node), nick.c_str()));
        }
        return;
    }
    case P(Package::junctions): {
        // A list of changes, each a nested 0x460A.
        net::WireReader r(body);
        while (r.remaining() >= 6 && r.ok()) {
            const auto frame = r.frame();
            if (!r.ok()) break;
            if (frame.id == P(Package::junction)) received(connection, frame.id, frame.body);
        }
        return;
    }
    case P(Package::couple): {
        const auto c = net::decode_couple(body);
        if (!c) return;
        // The second of two clients' couplings names a train gone.
        couple_trains(c->a, c->b, c->end_a, c->end_b, user->id);
        return;
    }
    case P(Package::uncouple): {
        const auto u = net::decode_uncouple(body);
        if (!u) return;
        cut_train(u->train, u->car, u->side, u->part, user->id);
        return;
    }
    // What a player's trains drew from a substation phase over about 2 s
    // (0x4649, rts1.exe 0x5B6030): kept for the dispatcher's view, and to
    // the consoles as RTS's server gives them its dispatchers.
    case P(Package::substation_load): {
        const auto load = net::decode_substation_load(body);
        if (!load || load->window <= 0.0f) return;
        impl.loads[(std::uint64_t{load->substation} << 32) | load->phase][user->id] = {.power = load->energy / load->window, .at = impl.now};
        const auto bytes = framed(id, body);
        for (auto& [uid, other] : impl.users)
            if (other.dispatches() && other.connection) transport_.send(other.connection, bytes);
        return;
    }
    // A player's train changes the server keeps for its consoles alone
    // (rts_server.exe drops them from players).
    default:
        return;
    }
}

// ---- the line --------------------------------------------------------------------------

void GameServer::set_electrification(simulation::Electrification* electrification) noexcept { impl_->electro = electrification; }

const simulation::Electrification* GameServer::electrification() const noexcept { return impl_->electro; }

std::vector<GameServer::PowerSubstation> GameServer::power_substations() const {
    const auto& impl = *impl_;
    std::vector<PowerSubstation> out;
    if (!impl.electro) return out;
    const auto& data = impl.electro->data();
    for (const auto& sub : data.types.substations) {
        PowerSubstation p{.id = sub.id, .name = sub.name, .voltage = sub.voltage, .file_voltage = sub.voltage, .rating = sub.power, .phases = sub.phases};
        for (const auto& t : data.types.supply_types)
            if (t.id == sub.electro_type) {
                p.type = t.name;
                p.ac = t.frequency > 0.0f;
            }
        if (const auto told = impl.substation_told.find(sub.id); told != impl.substation_told.end()) {
            p.off = told->second.first;
            if (told->second.second > 0.0f) p.voltage = told->second.second;
        }
        for (const auto& [key, by_user] : impl.loads) {
            if (static_cast<std::uint32_t>(key >> 32) != sub.id) continue;
            float w = 0.0f;
            for (const auto& [_, told] : by_user)
                if (impl.now - told.at <= 5.0) w += told.power;
            p.load.emplace_back(static_cast<std::uint32_t>(key & 0xFFFFFFFFu), w);
        }
        out.push_back(std::move(p));
    }
    return out;
}

std::vector<GameServer::PowerSection> GameServer::power_sections() const {
    const auto& impl = *impl_;
    std::vector<PowerSection> out;
    if (!impl.electro) return out;
    const auto& data = impl.electro->data();
    const auto type_name = [&](const std::uint32_t substation) -> std::string {
        const auto* sub = impl.electro->substation(substation);
        if (!sub) return {};
        for (const auto& t : data.types.supply_types)
            if (t.id == sub->electro_type) return t.name;
        return {};
    };
    for (std::size_t i = 0; i < data.database.sections.size(); ++i) {
        const auto& section = data.database.sections[i];
        PowerSection p{.id = section.id, .name = section.name, .current = impl.electro->current_source(i)};
        if (const auto told = impl.section_told.find(section.id); told != impl.section_told.end()) p.told = told->second;
        if (const auto* type = impl.electro->supply_type(i); type && p.told != -2) p.type = type->name;
        for (const auto& source : section.sources) {
            const auto* sub = impl.electro->substation(source.substation);
            p.sources.push_back({.substation = source.substation, .phase = source.phase, .name = sub ? sub->name : "#" + std::to_string(source.substation),
                                 .type = type_name(source.substation)});
        }
        out.push_back(std::move(p));
    }
    return out;
}

bool GameServer::set_substation(const std::uint32_t id, const bool off, const float voltage, std::string& error) {
    auto& impl = *impl_;
    const auto* sub = impl.electro ? impl.electro->substation(id) : nullptr;
    if (!sub) {
        error = impl.electro ? trf("no substation %u", id) : std::string(tr("the route has no electrosections"));
        return false;
    }
    const float v = voltage > 0.0f ? voltage : -1.0f;
    impl.substation_told[id] = {off, v};
    impl.electro->set_substation(id, off, v);
    const auto bytes = framed(P(Package::substation), net::encode_substation({.id = id, .flags = off ? 1u : 0u, .voltage = v > 0.0f ? v : sub->voltage}));
    for (auto& [_, user] : impl.users)
        if ((user.playing || user.dispatches()) && user.connection) transport_.send(user.connection, bytes);
    const int volts = static_cast<int>(v > 0.0f ? v : sub->voltage);
    impl.note(off ? trf("substation %u %s: off, %d V", id, sub->name.c_str(), volts) : trf("substation %u %s: on, %d V", id, sub->name.c_str(), volts));
    return true;
}

bool GameServer::set_section_source(const std::uint32_t section_id, const int source, std::string& error) {
    auto& impl = *impl_;
    if (!impl.electro) {
        error = tr("the route has no electrosections");
        return false;
    }
    const auto& sections = impl.electro->data().database.sections;
    const auto it = std::find_if(sections.begin(), sections.end(), [&](const auto& s) { return s.id == section_id; });
    if (it == sections.end()) {
        error = trf("no electrosection %u", section_id);
        return false;
    }
    if (source < -2 || source >= static_cast<int>(it->sources.size())) {
        error = trf("electrosection %u has %zu sources (0..%d), -1 its own, -2 off", section_id, it->sources.size(),
                    static_cast<int>(it->sources.size()) - 1);
        return false;
    }
    impl.section_told[section_id] = static_cast<std::int16_t>(source);
    impl.electro->set_section_source(section_id, source);
    const auto bytes = framed(P(Package::section_source), net::encode_section_source({.section = section_id, .source = static_cast<std::int16_t>(source)}));
    for (auto& [_, user] : impl.users)
        if ((user.playing || user.dispatches()) && user.connection) transport_.send(user.connection, bytes);
    // The section switched by hand wins over what the routes gave its pieces
    // of track (testers 2026-12-21: at Междуреченск the dispatcher's switch
    // of the docking section did not reach track 3, kept on the current an
    // earlier route had given it): they take the section's source again,
    // told to everyone (0x4645, -1: the section's choice) and out of the
    // snapshot. The next route laid over them gives them its train's
    // current again.
    const auto back = impl.electro->pieces_to_section(static_cast<std::size_t>(it - sections.begin()));
    for (const auto& c : back) {
        impl.piece_told.erase(static_cast<std::uint64_t>(c.node) << 32 | c.piece);
        const auto piece = framed(P(Package::piece_supply), net::encode_piece_supply({.node = c.node, .piece = c.piece, .source = -1, .keep = 1}));
        for (auto& [_, user] : impl.users)
            if ((user.playing || user.dispatches()) && user.connection) transport_.send(user.connection, piece);
    }
    impl.note(source >= 0    ? trf("electrosection %u %s: source %d", section_id, it->name.c_str(), source)
              : source == -1 ? trf("electrosection %u %s: its own source", section_id, it->name.c_str())
                             : trf("electrosection %u %s: off", section_id, it->name.c_str()));
    if (!back.empty())
        impl.note(trf("electrosection %u %s: %zu pieces of track a route had switched take the section's source again", section_id, it->name.c_str(),
                      back.size()));
    return true;
}

bool GameServer::set_retarder(const std::uint32_t retarder, const int point, const float setting, std::string& error) {
    auto& impl = *impl_;
    auto* retarders = impl.network.retarders();
    const auto* r = retarders ? retarders->retarder(retarder) : nullptr;
    if (!r) {
        error = retarders ? trf("no track retarder %u", retarder) : std::string(tr("the route has no track retarders"));
        return false;
    }
    if (point < -1 || point >= static_cast<int>(r->count)) {
        error = trf("track retarder %u has %zu points (0..%d)", retarder, r->count, static_cast<int>(r->count) - 1);
        return false;
    }
    if (!std::isfinite(setting)) {
        error = tr("the setting is not a number");
        return false;
    }
    const float value = std::clamp(setting, 0.0f, 100.0f);
    for (std::uint32_t k = 0; k < r->count; ++k) {
        if (point >= 0 && k != static_cast<std::uint32_t>(point)) continue;
        retarders->set(retarder, k, value);
        impl.retarder_told[{retarder, k}] = value;
        impl.retarder_changed[{retarder, k}] = impl.now;
        const auto bytes = framed(P(Package::track_object_value), net::encode_track_object_value({.object = retarder, .index = k, .value = value}));
        for (auto& [_, user] : impl.users)
            if ((user.playing || user.dispatches()) && user.connection) transport_.send(user.connection, bytes);
    }
    return true;
}

// ---- the world's step ------------------------------------------------------------------

void GameServer::tick(const double now) {
    auto& impl = *impl_;
    const double dt = impl.last_tick < 0.0 ? 0.0 : std::clamp(now - impl.last_tick, 0.0, 0.5);
    impl.last_tick = now;
    impl.now = now;
    // Protocol v2, paused or not: pings, the silent closed, the trains'
    // structure (the dispatcher's changes since the last tick) and its digest.
    {
        using net::v2::MessageType;
        for (auto& [uid, user] : impl.users) {
            if (!user.v2 || !user.connection || impl.dropped.contains(user.connection)) continue;
            if (now - user.heard > options_.silence_limit) {
                impl.note(trf("user %s: nothing heard for %.0f s, the connection closed", utf8(user.nick).c_str(), now - user.heard));
                let_go(user.connection, true, net::v2::ByeReason::timed_out, trf("nothing heard for %.0f s", options_.silence_limit));
                continue;
            }
            // TCP silent while his UDP comes: stuck in its retries (the
            // event of 2026-12-19: 119 s of it); a new connection is quicker.
            // Not a console: its voice alone goes by UDP, and the АРМ does
            // not log in again by itself.
            if (!user.console && now - user.tcp_heard > options_.tcp_stall_limit && now - user.udp_heard < udp_alive) {
                impl.note(trf("user %s: TCP stuck for %.0f s while UDP comes: the connection closed, his openRTS logs in again",
                              utf8(user.nick).c_str(), now - user.tcp_heard));
                let_go(user.connection, true, net::v2::ByeReason::timed_out, tr("TCP stuck while UDP came: log in again"));
                continue;
            }
            if (now - user.ping_at >= ping_period) {
                user.ping_at = now;
                transport_.send_message(user.connection, static_cast<std::uint32_t>(MessageType::ping),
                                        net::v2::encode(net::v2::Ping{.sequence = ++user.ping_sequence, .sent_us = steady_us()}));
            }
        }
        publish_structures();
        if (impl.destinations && now - impl.destinations_at >= 1.0) {
            impl.destinations_at = now;
            tend_destinations();
        }
        if ((!impl.works.empty() || !impl.works_whole_told) && now - impl.works_at >= 1.0) {
            tend_works(impl.works_at < 0.0 ? 0.0 : now - impl.works_at);
            impl.works_at = now;
        }
        if (!impl.stores.empty() && now - impl.stores_at >= 1.0) {
            tend_stores(impl.stores_at < 0.0 ? 0.0 : now - impl.stores_at);
            impl.stores_at = now;
        }
        if (now - impl.digest_at >= digest_period) {
            impl.digest_at = now;
            net::v2::StructureDigest digest;
            for (const auto& [tid, version] : impl.published) {
                digest.trains.push_back(static_cast<net::v2::TrainId>(tid));
                digest.versions.push_back(version);
            }
            const auto body = net::v2::encode(digest);
            for (const auto& [uid, user] : impl.users) {
                if (user.v2 && user.connection && (user.playing || user.dispatches()))
                    transport_.send_message(user.connection, static_cast<std::uint32_t>(MessageType::structure_digest), body);
            }
        }
    }
    // A retarder's setting in the log once its drag settles (a second still).
    for (auto it = impl.retarder_changed.begin(); it != impl.retarder_changed.end();) {
        if (now - it->second < 1.0) {
            ++it;
            continue;
        }
        const auto* retarders = impl.network.retarders();
        const auto* r = retarders ? retarders->retarder(it->first.first) : nullptr;
        const auto* p = retarders ? retarders->point(it->first.first, it->first.second) : nullptr;
        if (r && p)
            impl.note(trf("track retarder %u \"%s\", point %u: %.0f %% (%.1f kN)", r->id, r->name.c_str(), it->first.second,
                          static_cast<double>(p->setting), static_cast<double>(p->force) / 1000.0));
        it = impl.retarder_changed.erase(it);
    }
    // Talks recorded whose end frame was lost.
    impl.recorder.tick(now);
    // Parts cut off without their host's cab: STATIC once placed and still.
    {
        std::vector<std::uint32_t> bare;
        for (const auto& [tid, t] : impl.trains)
            if (t.release_by >= 0.0 && t.record.pos &&
                (now >= t.release_by || (!t.moving() && t.placed_at >= t.release_from && t.placed_at >= 0.0)))
                bare.push_back(tid);
        for (const auto tid : bare) {
            auto* t = impl.train(tid);
            if (!t) continue;
            t->release_by = -1.0;
            t->release_from = -1.0;
            std::string error;
            if (t->owner != 0 && unassign(tid, error))
                impl.note(trf("train %u, cut off without its driver's cab: STATIC now", static_cast<unsigned>(tid)));
        }
    }
    // The trains the server runs itself, at the game's pace.
    if (!paused_) step_own_trains(dt * speed_);
    // The industry's statistics: the loaded cars' runs.
    if (!paused_ && dt > 0.0) impl.count_runs(dt, speed_);
    // The dynamic weather's clock runs with the game's (not while paused),
    // told again every 30 s so the players' cycles stay with it.
    if (weather_.dynamic && !paused_) weather_.clock += dt * speed_;
    if (weather_.dynamic && now - weather_sent_ >= 30.0) set_weather(weather_);
    // Discord's party: the openRTS players told again when their number
    // changes (their profiles show it).
    if (options_.discord_join) {
        const auto count = players_connected();
        if (impl.discord_players != count) {
            impl.discord_players = count;
            const auto bytes = hello_answer();
            for (const auto& [_, user] : impl.users) {
                if (user.openrts && user.connection && !user.console) transport_.send(user.connection, bytes);
            }
        }
    }
    // The consoles' view of the game, every second (even while paused).
    if (now >= impl.next_console) {
        impl.next_console = now + 1.0;
        net::ConsoleState state;
        state.time = static_cast<float>(time_);
        state.paused = paused_;
        state.admits = options_.admit;
        bool any = false;
        // A train the server runs has no owner of its own: the console is
        // told the player at its controls (the server's helper; one of its
        // owners first), else the train looked driverless and the dispatcher
        // gave it again and again (2026-12-12, the organiser's game).
        const auto driver = [&](const std::uint32_t tid, const Train& t) -> std::uint32_t {
            if (t.owner != 0 || !t.by_server) return t.owner;
            std::uint32_t first = 0;
            for (const auto& [uid, user] : impl.users) {
                if (user.helping != tid || user.helping_owner != 0 || !user.playing) continue;
                if (t.owner_entry(uid)) return uid;
                if (first == 0) first = uid;
            }
            return first;
        };
        for (const auto& [uid, user] : impl.users) {
            any = any || (user.dispatches() && user.playing && user.connection);
            net::ConsoleUser u{.id = uid,
                               .nick = user.nick,
                               .connected = user.connection != 0,
                               .playing = user.playing,
                               .console = user.console,
                               .host = user.host,
                               .assistant = user.assistant};
            for (const auto& [tid, t] : impl.trains) {
                if (driver(tid, t) == uid) u.trains.push_back(tid);
            }
            if (const auto at = user.where()) {
                u.camera_x = static_cast<float>(at->x);
                u.camera_z = static_cast<float>(at->z);
                u.placed = true;
            }
            state.users.push_back(std::move(u));
        }
        if (any) {
            for (const auto& [tid, t] : impl.trains) {
                net::ConsoleTrain c{.id = tid, .number = t.number, .kind = t.record.kind, .subtype = t.record.subtype, .state = t.record.state,
                                    .owner = driver(tid, t), .speed = t.record.pos ? t.record.pos->speed : 0.0f, .stands = t.record.stands,
                                    .rear_first = t.rear_first(),
                                    .cars = static_cast<std::uint32_t>(t.record.cars.size())};
                if (const auto route = impl.routes.find(tid); route != impl.routes.end()) c.route_junctions = static_cast<std::uint32_t>(route->second.junctions.size());
                if (!t.record.cars.empty()) c.first_car = t.record.cars.front().file;
                state.trains.push_back(std::move(c));
            }
            if (impl.station_routes) {
                for (const auto& g : segments()) {
                    state.segments.push_back({.id = g.id,
                                              .train = g.train,
                                              .route = g.route,
                                              .station = net::from_utf8(g.station),
                                              .name = net::from_utf8(g.name),
                                              .reverse = g.reverse,
                                              .hold = g.hold,
                                              .reversed = g.reversed,
                                              .priority = g.priority,
                                              .state = g.state,
                                              .thrown = g.thrown,
                                              .junctions = static_cast<std::uint32_t>(g.junctions)});
                }
            }
            const auto bytes = framed(P(Package::console_state), net::encode_console_state(state));
            // Each train's head and way, apart (consoles before 0.53 leave it).
            std::vector<net::ConsoleHead> heads;
            for (const auto& [tid, t] : impl.trains) {
                const auto head = t.head_at_rear();
                heads.push_back({.train = tid,
                                 .head = static_cast<std::uint8_t>(head ? (*head ? 2 : 1) : 0),
                                 .head_by_dispatcher = t.head_set.has_value(),
                                 .cab_car = t.cab_car,
                                 .way_set = static_cast<std::uint8_t>(t.backing_set ? (*t.backing_set ? 2 : 1) : 0),
                                 .motion = t.motion()});
            }
            // The TRAFFIC trains, how the server drives them (after the
            // heads: consoles before 0.67 stop before it).
            std::vector<net::ConsoleTraffic> traffic;
            for (const auto& [tid, t] : impl.trains) {
                if (t.record.kind != kind_traffic) continue;
                const auto s = traffic_of(tid);
                if (!s) continue;
                traffic.push_back({.train = tid, .going = s->going, .couples = s->couples, .driven = s->driven, .own_speeds = s->own_speeds,
                                   .top_speed = s->top_speed, .acceleration = s->acceleration, .deceleration = s->deceleration});
            }
            const auto head_bytes = framed(P(Package::openrts_console_heads), net::encode_console_heads(heads, traffic));
            // The routes by signals that wait, with their way (an empty list
            // clears them).
            std::vector<net::ConsoleWaitingRoute> waiting;
            for (const auto& w : waiting_routes()) {
                net::ConsoleWaitingRoute out{.train = w.train, .why = net::from_utf8(w.why), .waited = static_cast<std::uint32_t>(w.waited)};
                for (const auto& span : w.leg.spans) out.spans.push_back({.node = span.node, .forward = span.forward, .from = span.from, .to = span.to});
                waiting.push_back(std::move(out));
            }
            const auto waiting_bytes = framed(P(Package::openrts_console_waiting), net::encode_console_waiting(waiting));
            // The routes given up with their train approaching: the junctions
            // held, the seconds left, the stretch still held.
            std::vector<net::ConsoleWaitingRoute> releasing;
            for (const auto& r : releasing_routes()) {
                std::string junctions;
                for (const auto j : r.junctions) junctions += (junctions.empty() ? "" : ", ") + std::to_string(j);
                releasing.push_back({.train = r.train,
                                     .why = net::from_utf8(junctions),
                                     .waited = static_cast<std::uint32_t>(std::ceil(r.left)),
                                     .spans = route_spans(r.leg, r.from, r.to)});
            }
            const auto releasing_bytes = framed(P(Package::openrts_console_releasing), net::encode_console_waiting(releasing));
            // The routes without a train: the stretch each still holds.
            std::vector<net::ConsoleFreeRoute> free;
            for (const auto& f : free_routes()) {
                free.push_back({.number = f.number,
                                .label = net::from_utf8(f.label),
                                .train = f.train,
                                .kind = static_cast<std::uint8_t>(f.kind),
                                .spans = route_spans(f.leg, f.from, f.leg.length())});
            }
            const auto free_bytes = framed(P(Package::openrts_console_free_routes), net::encode_console_free_routes(free));
            // Why the queue's segments wait (2026-12-05: they waited without
            // a word, and the dispatchers took it for the signalling broken).
            std::vector<net::ConsoleSegmentWait> segment_waits;
            if (impl.station_routes) {
                for (const auto& g : impl.segments) {
                    if (g.waits_kind != 0 && !g.waits.empty())
                        segment_waits.push_back({.segment = g.id, .kind = g.waits_kind, .why = net::from_utf8(g.waits)});
                }
            }
            const auto waits_bytes = framed(P(Package::openrts_console_segment_waits), net::encode_console_segment_waits(segment_waits));
            for (const auto& [_, user] : impl.users) {
                if (!user.dispatches() || !user.playing || !user.connection) continue;
                transport_.send(user.connection, bytes);
                transport_.send(user.connection, head_bytes);
                transport_.send(user.connection, waiting_bytes);
                transport_.send(user.connection, releasing_bytes);
                transport_.send(user.connection, free_bytes);
                transport_.send(user.connection, waits_bytes);
            }
        }
    }
    check_helpers();
    for (const auto train : std::exchange(impl.fresh_asks, {})) ask_fresh_state(train);
    // The looks asked for again while their owners were asked a moment ago.
    for (auto it = impl.look_asks.begin(); it != impl.look_asks.end();) {
        const auto* t = impl.train(it->first);
        if (!t || !t->owner || impl.now - it->second.sent > 30.0) {
            it = impl.look_asks.erase(it);
            continue;
        }
        if (it->second.again && impl.now - it->second.sent >= look_ask_every) {
            if (const auto owner = impl.users.find(t->owner); owner != impl.users.end() && owner->second.playing && owner->second.connection)
                transport_.send(owner->second.connection, framed(P(Package::state_request), net::encode_state_request(2, it->first)));
            it->second = {.sent = impl.now, .again = false};
        }
        ++it;
    }
    // The looks a player asked for again within look_ask_every of the
    // server's last answer: from its keeping once that is up (still kept
    // whole: else the next ask goes to the owner).
    for (auto& [_, user] : impl.users) {
        for (auto owed = user.looks_owed.begin(); owed != user.looks_owed.end();) {
            const auto given = user.looks_given.find(*owed);
            if (given != user.looks_given.end() && impl.now - given->second < look_ask_every) {
                ++owed;
                continue;
            }
            if (const auto* t = impl.train(*owed); t && (looks_whole(*t) || !t->owner) && user.connection) {
                for (auto& [look, look_body] : kept_looks(*t, user)) transport_.send(user.connection, framed(look, look_body));
                user.looks_given[*owed] = impl.now;
            }
            owed = user.looks_owed.erase(owed);
        }
    }
    if (paused_) return; // nothing at all goes out while paused (live capture)
    const auto to_playing = [&](const net::Bytes& bytes) {
        for (auto& [_, user] : impl.users) {
            if (user.playing && user.connection) transport_.send(user.connection, bytes);
        }
    };

    // The switches as the server has them, whoever set them: its own trains
    // set a switch back to MainRoute behind their tails and on a cancelled
    // reservation, and nobody heard of it (testers 2026-11-21: the
    // dispatcher's console showed it to the siding, the players and the
    // server straight; a console logging in again saw it straight).
    // The switches the server's own trains set as they run (no player's:
    // theirs come from their owners, 0x460A).
    for (const auto& w : impl.network.take_wanted_switches()) {
        bool own = false;
        std::uint32_t server_train = 0;
        for (const auto& [tid, t] : impl.trains) {
            if (t.run.train && t.run.train->id() == w.owner) {
                own = t.owner == 0;
                server_train = tid;
                break;
            }
        }
        // Not one the dispatcher locked, nor one another train's laid route
        // holds (2026-11-28: every other way respects the hold; the
        // server's own trains threw them, the route's way and its signals
        // changing under it).
        if (!own || impl.locked.contains(w.node)) continue;
        if (const auto holder = impl.holder(w.node); holder && *holder != server_train) continue;
        if (impl.release_lock(w.node, 0, std::nullopt)) continue;
        if (auto* state = impl.network.junction(w.node)) state->selected = w.branch;
    }
    if (now >= impl.next_junction_check) {
        impl.next_junction_check = now + 0.25;
        const bool first = impl.told_branch.empty();
        for (const auto& j : impl.junction_states()) {
            auto [it, added] = impl.told_branch.try_emplace(j.index + 1, j.branch);
            if (added || it->second == j.branch) continue;
            it->second = j.branch;
            if (!first) to_playing(junction_package(j));
        }
        // Every junction told again, a few at a time, round and round: a
        // client that missed one, or moved one itself, has it back within
        // seconds, not only when it logs in again (testers 2026-11-21: the
        // dispatcher's map ran a train down the wrong track till he logged
        // in again). 40 every 0.25 s: 3000 junctions in under 20 s.
        // Revision 5: the 40 in one message (v2::Junctions), not a package
        // each (the event of 2026-12-19: 6 200 of them a second to 42
        // players, 8 % of the server's sending). A route with fewer than 40:
        // each once a round (until 2026-12-25 the same ones again to make 40).
        if (!first) {
            const auto all = impl.junction_states();
            net::v2::Junctions told;
            std::vector<net::Bytes> packages;
            const bool lean = options_.lean_sending;
            for (std::size_t k = 0; k < 40 && (lean ? k < all.size() : !all.empty()); ++k) {
                if (impl.junction_resync >= all.size()) impl.junction_resync = 0;
                const auto& j = all[impl.junction_resync++];
                told.junctions.push_back({.index = j.index, .branch = j.branch, .lock = j.lock});
                packages.push_back(junction_package(j));
            }
            const auto message = net::v2::encode(told);
            for (auto& [_, user] : impl.users) {
                if (!user.playing || !user.connection || packages.empty()) continue;
                if (lean && user.v2 && user.revision >= net::v2::compact_revision) {
                    transport_.send_message(user.connection, static_cast<std::uint32_t>(net::v2::MessageType::junctions), message);
                } else {
                    for (const auto& one : packages) transport_.send(user.connection, one);
                }
            }
        }
    }

    time_ = std::fmod(time_ + dt * speed_, 86400.0);
    if (now >= impl.next_time) {
        if (impl.next_time > 0.0) to_playing(time_package(time_));
        impl.next_time = now + options_.time_period;
    }

    // The trains between their places: on at the speed they last had, for
    // at most 5 s (rts1.exe's extrapolation). Not the ones the server steps
    // itself (its own, TRAFFIC): their places are its own physics'. Until
    // 2026-12-14 those were moved here too, twice as far as their speed.
    for (auto& [id, t] : impl.trains) {
        if (t.by_server || t.traffic_driven() || t.loose_here) continue;
        if (!t.run.train || !t.run.train->placed() || !t.record.pos || t.record.stands) continue;
        const double age = now - t.placed_at;
        if (t.placed_at < 0.0 || age > place_timeout) continue;
        const double speed = t.record.pos->speed + t.record.pos->acceleration * age;
        if (speed * t.record.pos->speed <= 0.0) continue;
        t.run.train->shift(speed * dt);
        t.run.train->add_velocity(static_cast<float>(speed) - static_cast<float>(t.run.train->speed()));
    }

    step_segments();

    // The routes that wait for their junctions: tried again once a second.
    if (!impl.waiting_routes.empty() && now >= impl.next_route_retry) {
        impl.next_route_retry = now + 1.0;
        std::vector<std::uint32_t> trains;
        for (const auto& [train, _] : impl.waiting_routes) trains.push_back(train);
        for (const auto train : trains) {
            const auto it = impl.waiting_routes.find(train);
            if (it == impl.waiting_routes.end()) continue;
            const auto* waiting_train = impl.train(train);
            if (!waiting_train) {
                impl.waiting_routes.erase(it);
                continue;
            }
            if (waiting_train->owner != it->second.owner) {
                impl.drop_waiting_route(train, tr("the train changed hands"));
                continue;
            }
            if (now - it->second.since > waiting_route_limit) {
                impl.drop_waiting_route(train, trf("it waited 10 minutes (%s)", it->second.why.c_str()));
                continue;
            }
            const auto stops = it->second.stops;
            const auto kind = it->second.kind;
            std::string result;
            impl.retrying_route = true;
            const bool set = set_route(train, stops, result, kind);
            impl.retrying_route = false;
            if (set) {
                impl.waiting_routes.erase(train);
                impl.note(trf("train %s's waiting route set", impl.train_label(train).c_str()));
            } else if (!impl.route_busy) {
                impl.drop_waiting_route(train, result);
            } else if (const auto again = impl.waiting_routes.find(train); again != impl.waiting_routes.end()) {
                again->second.why = result;
                if (impl.retry_leg) again->second.leg = std::move(*impl.retry_leg);
            }
            impl.retry_leg.reset();
        }
    }

    // A route's junctions are freed once the train's trailing end has
    // passed them (and their clearance, 30 m); the distance its head has
    // left goes to everyone (0x4619, every 0.5 s while it changes, as
    // rts_server.exe); it ends once the head is past its end and the
    // junctions are free (-1).
    for (auto it = impl.routes.begin(); it != impl.routes.end();) {
        // A route without a train: held as set till a train's cars come
        // onto its way; that train takes it, and it runs as its route.
        const bool free = is_free_route(it->first);
        if (free && it->second.bound == 0) {
            if (const auto met = impl.first_met(0, it->second.leg)) impl.bind_free_route(it->second, met->train);
            if (it->second.bound == 0) {
                ++it;
                continue;
            }
            route_supply(it->second.bound, it->second.leg); // the train that took it: its current
        }
        const auto* t = impl.train(free ? it->second.bound : it->first);
        if (!t) {
            if (free) impl.note(trf("route %s (no train): the train that took it is gone, its junctions free", it->second.label.c_str()));
            if (impl.route_system) impl.route_system->cancel_way(it->first);
            impl.close_signals(it->second);
            impl.requests.erase(it->first);
            it = impl.routes.erase(it);
            continue;
        }
        auto& route = it->second;
        if (t->run.train && t->run.train->placed()) {
            const auto trailing = route.rear_first ? t->run.train->front_end() : t->run.train->rear_end();
            const auto leading = route.rear_first ? t->run.train->rear_end() : t->run.train->front_end();
            if (trailing) {
                if (const auto at = route.leg.locate(trailing->node(), trailing->offset())) {
                    std::erase_if(route.junctions, [&](const auto& j) { return j.second + 30.0 < *at; });
                }
            }
            float left = 0.0f;
            if (const auto at = leading ? route.leg.locate(leading->node(), leading->offset()) : std::nullopt) {
                left = static_cast<float>((std::max)(0.0, route.leg.length() - *at));
            } else if (leading && before_leg(route.leg, leading->node(), leading->offset())) {
                // Rolled back from where the route was laid, or its cars run in: the whole of it is ahead still.
                left = static_cast<float>(route.leg.length());
            } else {
                route.ended = true;
            }
            if (left <= 0.5f) route.ended = true;
            // A shunting order's signals (an invitation's) close as the head passes each.
            if ((route.shunting || route.invitation) && leading) {
                if (const auto at = route.leg.locate(leading->node(), leading->offset())) {
                    std::erase_if(route.shunt_units, [&](const auto& u) {
                        if (u.second + 2.0 >= *at) return false;
                        impl.close_shunt(u.first);
                        return true;
                    });
                }
            }
            if (now >= route.send_at && std::abs(left - route.sent) >= 0.5f) {
                send_route_left(it->first, left, route.rear_first);
                route.sent = left;
                route.send_at = now + 0.5;
            }
        }
        if (route.ended && route.junctions.empty()) {
            send_route_left(it->first, -1.0f, route.rear_first);
            if (free) {
                impl.note(trf("route %s (no train): train %s has run through it", route.label.c_str(), impl.train_label(route.bound).c_str()));
                impl.requests.erase(it->first);
            }
            if (impl.route_system) impl.route_system->end_way(it->first);
            impl.close_signals(route);
            it = impl.routes.erase(it);
            continue;
        }
        ++it;
    }
    // The routes given up with their train approaching: their junctions
    // freed behind the train's rear as a route's, ahead of it once it can
    // stop short of them (2026-12-06: slowed, standing), all of them once
    // their time is up (counted while the game runs); their train gone, at
    // once.
    for (auto it = impl.releasing.begin(); it != impl.releasing.end();) {
        const auto* t = impl.train(it->train);
        it->left -= dt;
        bool done = !t || it->left <= 0.0;
        if (!done && it->firm) {
            // Held their whole time; freed behind the train's rear only.
            if (t->run.train && t->run.train->placed()) {
                const auto trailing = it->route.rear_first ? t->run.train->front_end() : t->run.train->rear_end();
                const auto tail = trailing ? it->route.leg.locate(trailing->node(), trailing->offset()) : std::nullopt;
                if (tail) std::erase_if(it->route.junctions, [&](const auto& j) { return j.second + 30.0 < *tail; });
            }
            done = it->route.junctions.empty();
        } else if (!done && t->run.train && t->run.train->placed()) {
            auto& route = it->route;
            const double reach = stop_reach(t->run.train->speed());
            const auto trailing = route.rear_first ? t->run.train->front_end() : t->run.train->rear_end();
            const auto tail = trailing ? route.leg.locate(trailing->node(), trailing->offset()) : std::nullopt;
            if (tail) std::erase_if(route.junctions, [&](const auto& j) { return j.second + 30.0 < *tail; });
            if (const auto head = impl.train_along(it->train, route)) {
                std::erase_if(route.junctions, [&](const auto& j) {
                    return j.second > *head && j.second - *head > reach && (j.second >= it->section_end || impl.section_free(reach));
                });
                if (!it->had_junctions) {
                    for (const auto at : it->stops) done = done || (at >= *head && at - *head > reach);
                }
            } else if (it->before_start) {
                // Not on its way yet: still coming to its start signal?
                if (now >= it->next_check) {
                    it->next_check = now + 1.0;
                    const auto approach = impl.approaching_free(route);
                    done = !approach || approach->train != it->train;
                }
            } else if (reach < 0.0) {
                // Off its way and standing: it runs onto none of them.
                done = true;
            }
            if (it->had_junctions) done = done || route.junctions.empty();
            else if (tail) done = done || *tail >= route.leg.length() - 1.0;
        }
        if (done) {
            if (t) impl.note(trf("train %s's route given up: its junctions free", impl.train_label(it->train).c_str()));
            it = impl.releasing.erase(it);
            continue;
        }
        ++it;
    }

    // Standing trains grow cold (rts_server.exe's timers).
    for (auto& [id, t] : impl.trains) {
        if (!t.record.stands || t.stood_at < 0.0) continue;
        const double stood = now - t.stood_at;
        const std::uint8_t state = stood >= cold_after ? 0 : stood >= warm_after ? 1 : t.record.state;
        if (state < t.record.state) {
            t.record.state = state;
            to_playing(info_package(t.record, t.number));
        }
    }

    // The signals on the server's 0.05-s step, with every train on it.
    if (impl.signals) {
        impl.signal_step += dt;
        if (impl.signal_step >= simulation::train_step) {
            std::vector<const simulation::Train*> placed;
            for (const auto& [_, t] : impl.trains) {
                if (t.run.train && t.run.train->placed()) placed.push_back(t.run.train.get());
            }
            int steps = 0;
            while (impl.signal_step >= simulation::train_step && steps++ < 4) {
                impl.signals->update(placed, simulation::train_step);
                impl.signal_step -= simulation::train_step;
            }
            impl.signal_step = std::min(impl.signal_step, simulation::train_step);
            // Units a train closed (its head past them) are no route's any
            // more: else its route's end closed them again later, open for
            // the train behind by then. One the route of a train behind
            // runs through opens again for it (Impl::take_over).
            for (const auto unit : impl.signals->take_closed()) {
                for (auto& [_, route] : impl.routes) std::erase(route.opened, unit);
                if (impl.signals->unit_mode(unit) == simulation::UnitMode::manual && !impl.signals->unit_pinned(unit) &&
                    impl.take_over(unit, nullptr))
                    impl.signals->set_unit_mode(unit, simulation::UnitMode::open);
            }
            // The consoles get each unit whose aspect, mode or flag changed
            // (0x4618, rts_server.exe 0x451F3C).
            if (impl.signals->dispatched()) {
                const auto units = impl.signals->unit_count();
                if (impl.units_sent.size() != units) {
                    impl.units_sent.clear();
                    for (std::uint32_t u = 0; u < units; ++u) impl.units_sent.push_back(impl.control_of(u));
                }
                for (std::uint32_t u = 0; u < units; ++u) {
                    const auto now_control = impl.control_of(u);
                    auto& sent = impl.units_sent[u];
                    if (now_control.aspect == sent.aspect && now_control.mode == sent.mode && now_control.pinned == sent.pinned) continue;
                    sent = now_control;
                    const auto bytes = framed(P(Package::signal_control), net::encode_signal_control(now_control));
                    for (const auto& [_, user] : impl.users) {
                        if (user.dispatches() && user.connection) transport_.send(user.connection, bytes);
                    }
                }
            }
            const auto& heads = impl.signals->heads();
            impl.shown.resize(heads.size());
            for (std::size_t h = 0; h < heads.size(); ++h) {
                const auto s = impl.shown_of(heads[h]);
                if (s == impl.shown[h]) continue;
                impl.shown[h] = s;
                to_playing(head_package({.item = heads[h].track_item, .semaphore = 0, .state = s.state, .draw_state = s.draw_state,
                                         .value_92 = 0.0f, .mode = s.mode, .speed = s.speed}));
            }
            ring_approaches();
        }
    }
}

// ---- the trains the server runs (docs/car-architecture.md step 5 part 6) ----------------

void GameServer::set_content(const core::Vfs* vfs, core::VirtualPath route, const formats::RouteDatabase* database) {
    impl_->vfs = vfs;
    impl_->route = std::move(route);
    impl_->route_database = database;
    impl_->route_hash.reset();
    // openRTS's own cargo kinds (their codes from 1000 as the players' openRTS numbers them).
    impl_->cargo_kinds = vfs ? formats::load_cargo_kinds(*vfs) : formats::CargoKinds{};
    if (vfs) {
        std::string error;
        if (const auto manifest = assets::read_route_manifest(*vfs, impl_->route, &error)) {
            impl_->route_hash = manifest->hash;
            impl_->note(trf("the route is built from an openRTS project (build %u)", manifest->build));
        } else if (!error.empty()) {
            impl_->note(trf("the route's manifest: %s", error.c_str()));
        }
    }
}

// The cars of a train the server runs into its DLL host: anew (`fresh`: its
// air as RTS's for a train just taken), or regrouped after a coupling or a
// cut (the cars it lost leave the host, new ones start there); then the
// DLLs' states by car key (`states`: the ones they had in another train's
// host) put back. Run as a player's openRTS runs it by default
// (TrainView::load_brake_choices): the realistic air, openRTS's valve over
// the DLL's, its cab brake devices and КЛУБ, no Brakes.dll for them.
bool GameServer::regroup_dlls(Train& t, const DllStates& states, const bool fresh) {
    auto& impl = *impl_;
    if (!impl.vfs || !t.run.train) return false;
    std::vector<trainplugin::LegacyCarRef> cars;
    bool any = false;
    const auto& now = t.run.train->cars();
    for (std::size_t i = 0; i < now.size(); ++i) {
        trainplugin::LegacyCarRef ref;
        ref.definition = now[i].definition;
        if (i < t.record.cars.size()) {
            ref.definition = impl.file_definition(t.record.cars[i].lasting, ref.definition);
            const auto file = utf8(t.record.cars[i].file);
            const auto slash = file.find_first_of("\\/");
            ref.folder = slash == std::string::npos ? std::string() : file.substr(0, slash);
            ref.uid = t.record.cars[i].uid;
        }
        ref.key = now[i].id.value;
        any = any || (ref.definition && ref.definition->engine && !ref.definition->engine->library_module.empty());
        cars.push_back(std::move(ref));
    }
    const auto id = std::to_string(t.record.id);
    if (!any) {
        t.dlls.reset();
        return true;
    }
    if (t.dlls) {
        if (!t.dlls->reconsist(*impl.vfs, {cars}, {t.run.train.get()})) {
            for (auto& line : t.dlls->take_log()) impl.note(trf("train %s DLLs: %s", id.c_str(), line.c_str()));
            impl.note(trf("train %s: its DLLs could not regroup", id.c_str()));
            return false;
        }
    } else {
        t.run.train->set_brake_model(simulation::BrakeModel::realistic);
        t.run.train->set_physical_air(options_.physical_air);
        trainplugin::LegacyConsist::set_without_brakes_dll(true);
        // A train just taken starts as its record says (0 cold, 1 on, else
        // running), as a player's openRTS starts it (NetSession, TrainView):
        // started running, its brakes came off and one put down on a grade
        // rolled away (2026-12-04). Cold: its main reservoirs empty, as there.
        const int start = !fresh ? -1 : t.record.state == 0 ? 0 : t.record.state == 1 ? 1 : -1;
        if (start == 0) {
            auto& train = *t.run.train;
            for (std::size_t i = 0; i < train.cars().size(); ++i) {
                const auto& c = train.cars()[i];
                train.set_air(i, {.pipe = c.pipe, .charging_pipe = c.charging_pipe, .cylinder = c.cylinder, .auxiliary = c.auxiliary,
                                  .control = c.control, .main_reservoir = 0.0f});
            }
        }
        std::string status;
        t.dlls = trainplugin::LegacyDriver::attach(*impl.vfs, cars, *t.run.train, status, start, &impl.route, fresh);
        if (!t.dlls) {
            impl.note(trf("train %s: its DLLs: %s", id.c_str(), status.c_str()));
            return false;
        }
        auto& consist = t.dlls->consist();
        consist.set_air(trainplugin::DllAir::own_valve);
        // The books' numbers, the players' default (2026-12-05; testers:
        // with Brakes.dll's the УР charged in II in 20 s, the real valve's
        // 30-40).
        consist.set_own_brakes(true, true);
        consist.set_own_klub(true);
    }
    if (!states.empty()) {
        if (t.dlls->consist().restore_state(states)) impl.note(trf("train %s: its DLLs' states put back", id.c_str()));
    }
    for (auto& line : t.dlls->take_log()) impl.note(trf("train %s DLLs: %s", id.c_str(), line.c_str()));
    return true;
}

void GameServer::restart_dlls(Train& t) {
    auto& impl = *impl_;
    if (!t.dlls) return;
    const auto id = static_cast<unsigned>(t.record.id);
    const auto why = t.dlls->consist().error();
    for (auto& line : t.dlls->take_log()) impl.note(trf("train %u DLLs: %s", id, line.c_str()));
    while (!t.dll_restarts.empty() && impl.now - t.dll_restarts.front() > 60.0) t.dll_restarts.pop_front();
    // The dead host goes; its controllers read nothing valid meanwhile.
    t.dlls.reset();
    if (t.dll_restarts.size() >= dll_restarts_a_minute) {
        t.dlls_given_up = true;
        impl.note(trf("train %u: its DLL host stopped again (%s): %zu times within a minute, not started again; the train goes on without its "
                      "locomotives' DLLs",
                      id, why.c_str(), t.dll_restarts.size() + 1));
        return;
    }
    t.dll_restarts.push_back(impl.now);
    // Anew on the train as it runs (not `fresh`: its air stays), their Init
    // as on a running train: what they kept inside is lost, the cab's
    // switches as Init leaves them till the driver's hands move them.
    if (regroup_dlls(t, {}, false) && t.dlls) {
        impl.note(trf("train %u: its DLL host stopped (%s); started again, its DLLs anew (their state before it is lost)", id, why.c_str()));
    } else {
        impl.note(trf("train %u: its DLL host stopped (%s) and could not start again; the train goes on without its locomotives' DLLs", id,
                      why.c_str()));
    }
}

namespace {

// A train's state text as openRTS sends it (openrts_train_state,
// openrts_handover): its size (u32), then the text through zlib.
std::optional<net::Bytes> pack_state_text(const std::string& text) {
    net::Bytes packed(4 + compressBound(static_cast<uLong>(text.size())));
    const auto size = static_cast<std::uint32_t>(text.size());
    std::memcpy(packed.data(), &size, 4);
    uLongf length = static_cast<uLongf>(packed.size() - 4);
    if (compress2(packed.data() + 4, &length, reinterpret_cast<const Bytef*>(text.data()), size, Z_BEST_SPEED) != Z_OK) return std::nullopt;
    packed.resize(4 + length);
    return packed;
}

// pack_state_text's back: the text, none for bytes that do not unpack.
std::optional<std::string> unpack_state_text(const net::Bytes& packed) {
    if (packed.size() < 4) return std::nullopt;
    std::uint32_t size = 0;
    std::memcpy(&size, packed.data(), 4);
    if (size > (64u << 20)) return std::nullopt;
    std::string text(size, '\0');
    uLongf length = size;
    if (uncompress(reinterpret_cast<Bytef*>(text.data()), &length, packed.data() + 4, static_cast<uLong>(packed.size() - 4)) != Z_OK ||
        length != size)
        return std::nullopt;
    return text;
}

std::vector<std::uint8_t> base64_decode(const std::string_view text) {
    const auto value = [](const char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    std::vector<std::uint8_t> out;
    std::uint32_t bits = 0;
    int count = 0;
    for (const char c : text) {
        const int v = value(c);
        if (v < 0) continue;
        bits = (bits << 6) | static_cast<std::uint32_t>(v);
        count += 6;
        if (count >= 8) {
            count -= 8;
            out.push_back(static_cast<std::uint8_t>((bits >> count) & 0xFF));
        }
    }
    return out;
}

} // namespace

// A train's own state kept (own_state: its owner's openRTS's, or the
// server's own_state_text) put into the server's run of it: its cars'
// systems, air and cab (not where it stands: the copy has that), and its
// DLLs' states by car key into `dlls` for regroup_dlls. False (nothing
// put back) when there is none, it does not read, or it is of other cars.
bool GameServer::own_state_into(Train& t, DllStates& dlls) {
    if (t.own_state.empty() || !t.run.train) return false;
    const auto text = unpack_state_text(t.own_state);
    if (!text) return false;
    std::string state;
    std::vector<std::uint32_t> uids;
    std::istringstream lines(*text);
    std::vector<std::pair<std::size_t, std::vector<std::uint8_t>>> by_index;
    for (std::string line; std::getline(lines, line);) {
        if (line.rfind("cars=", 0) == 0) {
            std::istringstream list(line.substr(5));
            for (std::uint32_t uid = 0; list >> uid;) uids.push_back(uid);
        } else if (line.rfind("state=", 0) == 0) {
            state += line.substr(6) + '\n';
        } else if (line.rfind("dll=", 0) == 0) {
            const auto space = line.find(' ', 4);
            if (space == std::string::npos) continue;
            by_index.emplace_back(static_cast<std::size_t>(std::strtoul(line.substr(4, space - 4).c_str(), nullptr, 10)),
                                  base64_decode(std::string_view(line).substr(space + 1)));
        }
    }
    // Another consist's (kept before a coupling or a cut): not these cars'.
    // By their uids (the server's text, a handover's), else by their count
    // (a player's openRTS's every 30 s, 0x45FB: stamped, of the cars then).
    const auto& cars = t.run.train->cars();
    const simulation::StateReader reader(state);
    if (!uids.empty()) {
        if (uids.size() != t.record.cars.size() || cars.size() != uids.size()) return false;
        for (std::size_t i = 0; i < uids.size(); ++i)
            if (uids[i] != t.record.cars[i].uid) return false;
    } else {
        std::size_t saved = 0;
        while (reader.has("c" + std::to_string(saved) + ".motion")) ++saved;
        if (saved == 0 || saved != cars.size()) return false;
    }
    for (auto& [index, bytes] : by_index)
        if (index < cars.size()) dlls.emplace_back(cars[index].id.value, std::move(bytes));
    if (state.empty()) return !dlls.empty();
    t.run.train->restore_state(reader, false);
    return true;
}

// A train the server runs as a player's openRTS hands its own over
// (TrainView::own_state: its simulation's state lines, every DLL's saved
// state by car), its cars named by uid: what goes to the player whose train
// took it in (openrts_handover), his DLLs going on as these were.
std::string GameServer::own_state_text(Train& t) {
    std::string text = "cars=";
    for (const auto& car : t.record.cars) text += std::to_string(car.uid) + ' ';
    text += '\n';
    if (!t.run.train) return text;
    simulation::StateWriter state;
    t.run.train->save_state(state);
    std::istringstream lines(state.text());
    for (std::string line; std::getline(lines, line);) text += "state=" + line + '\n';
    if (t.dlls) {
        DllStates dlls;
        if (t.dlls->consist().save_state(dlls)) {
            const auto& cars = t.run.train->cars();
            for (const auto& [key, bytes] : dlls)
                for (std::size_t i = 0; i < cars.size(); ++i)
                    if (cars[i].id.value == key) text += "dll=" + std::to_string(i) + ' ' + base64_encode(bytes) + '\n';
        }
    }
    return text;
}

// The route database's signal units by TDB item (the DLLs' RTSSignalData)
// and openRTS's КЛУБ's electronic map from its station tracks and the
// train signals (as TrainView::electronic_map), once.
void GameServer::make_route_data() {
    auto& impl = *impl_;
    if (impl.route_data_made) return;
    impl.route_data_made = true;
    if (!impl.route_database) return;
    impl.item_unit = simulation::signal_units_by_item(impl.network, *impl.route_database);
    if (!impl.signals) return;
    auto signals = simulation::map_signals(*impl.signals, impl.item_unit, *impl.route_database);
    // The station routes as the session laid them (the same database).
    impl.electronic_map =
        std::make_unique<simulation::ElectronicMap>(impl.network, *impl.route_database, std::move(signals), impl.station_routes);
    // The route's ЭК corrections (GLOBAL/OPENRTS/EK/<route>.json5).
    if (impl.vfs)
        for (const auto& line : simulation::load_ek_corrections(*impl.electronic_map, *impl.vfs, impl.route.str()))
            impl.note(trf("KLUB electronic map: %s", line.c_str()));
    impl.note(trf("KLUB electronic map for the trains the server runs: %zu station tracks, %zu station route ways (the table's %zu routes)",
                  impl.electronic_map->tracks().size(), impl.electronic_map->routes().size(), impl.electronic_map->table_routes()));
}

bool GameServer::run_by_server(const std::uint32_t id, const bool server, std::string& error, const bool chosen) {
    auto& impl = *impl_;
    auto* t = impl.train(id);
    if (!t) {
        error = trf("no train %u", static_cast<unsigned>(id));
        return false;
    }
    if (chosen) t->run_choice = server;
    if (!server) {
        if (!t->by_server) return true;
        // The dispatcher's choice: its engineer drives it on his openRTS now,
        // going on from the server's state (testers 2026-12-13: it stood
        // nobody's until taken away from him and given again). The first of
        // its owners at its controls, else anyone at them.
        const auto at_controls = [&](const User& u) { return u.helping == id && u.helping_owner == 0 && u.openrts && u.connection; };
        std::uint32_t driver = 0;
        if (chosen) {
            for (const auto& o : t->owners)
                if (const auto u = impl.users.find(o.user); !driver && u != impl.users.end() && at_controls(u->second)) driver = o.user;
            for (const auto& [uid, user] : impl.users)
                if (!driver && at_controls(user)) driver = uid;
        }
        const std::string state = driver ? own_state_text(*t) : std::string();
        // The others at its controls (its engineer too) leave them; with an
        // engineer given it, its other owners stay its owners, back at its
        // controls once it is his.
        std::vector<std::uint32_t> others;
        for (auto& [uid, user] : impl.users) {
            if (user.helping != id || user.helping_owner != 0) continue;
            if (uid != driver) others.push_back(uid);
            end_helping(user, net::HelperState::ended, driver != 0 && uid != driver);
        }
        t->by_server = false;
        t->dlls.reset();
        if (t->run.train)
            for (std::size_t i = 0; i < t->run.train->cars().size(); ++i) t->run.train->set_module(i, nullptr);
        t->run.role = simulation::TrainRole::standing;
        impl.note(trf("train %u: run by its player's client again", static_cast<unsigned>(id)));
        if (driver) {
            // run_choice is set: given, it stays his openRTS's.
            if (auto packed = pack_state_text(state)) t->own_state = std::move(*packed);
            const auto nick = utf8(impl.users.at(driver).nick);
            std::string why;
            if (assign(id, nick, why)) {
                for (const auto uid : others)
                    if (const auto u = impl.users.find(uid); u != impl.users.end() && u->second.connection) start_helping(u->second, id);
            } else {
                impl.note(trf("train %u: not given to %s (%s)", static_cast<unsigned>(id), nick.c_str(), why.c_str()));
            }
        }
        return true;
    }
    if (t->by_server) return true;
    if (!t->run.train || !t->run.train->placed()) {
        error = trf("train %u is not placed", static_cast<unsigned>(id));
        return false;
    }
    // A player's train goes on his computer (his engineer's hand to the
    // server comes later): a train nobody plays.
    if (t->owner != 0) {
        error = trf("train %u is a player's", static_cast<unsigned>(id));
        return false;
    }
    if (!impl.vfs) {
        error = tr("the server has no content to run trains with");
        return false;
    }
    // Its DLLs into the host, its air as RTS's for a train just taken
    // (`fresh`): the server's copy only ever had places, no air (an empty
    // pipe: its brakes on). With its own state kept (a placement's, its
    // last player's openRTS's: 2026-12-14) it goes on from that: its air,
    // its cab, its DLLs' states.
    DllStates kept;
    const bool restored = own_state_into(*t, kept);
    if (restored) impl.note(trf("train %u: its kept state put back for the server's run", static_cast<unsigned>(id)));
    if (!regroup_dlls(*t, kept, !restored)) {
        error = tr("its DLLs could not be run here (the server's log says why)");
        return false;
    }
    impl.make_run_world();
    if (!impl.electro && !impl.own_line) impl.own_line = simulation::Electrification::load(*impl.vfs, impl.route, impl.network);
    make_route_data();
    t->run.role = simulation::TrainRole::driven;
    t->run.train->set_kinematic(false);
    t->run.train->set_asleep(false);
    t->by_server = true;
    t->next_pos = impl.now;
    // The others have it as its player's openRTS last told it; what an
    // earlier run here sent of it says nothing now: its place, its cars'
    // looks and doors told anew at once.
    t->place_sent.reset();
    t->next_view_whole = t->next_looks_whole = 0.0;
    t->looks_changed_at = impl.now;
    t->doors_sent.clear();
    impl.note(t->dlls ? trf("train %u: run by the server, its DLLs in the host here", static_cast<unsigned>(id))
                      : trf("train %u: run by the server, no DLLs", static_cast<unsigned>(id)));
    return true;
}

bool GameServer::server_runs(const std::uint32_t train) const {
    const auto* t = impl_->train(train);
    return t && t->by_server;
}

bool GameServer::server_hand(const std::uint32_t id, const std::uint32_t control, const std::uint32_t state, std::string& error) {
    auto& impl = *impl_;
    auto* t = impl.train(id);
    if (!t || !t->by_server) {
        error = trf("train %u is not run by the server", static_cast<unsigned>(id));
        return false;
    }
    if (!t->dlls) {
        error = trf("train %u has no DLLs", static_cast<unsigned>(id));
        return false;
    }
    auto& consist = t->dlls->consist();
    const bool done = consist.operate(consist.player(), control, state);
    for (auto& line : t->dlls->take_log()) impl.note(trf("train %u DLLs: %s", static_cast<unsigned>(id), line.c_str()));
    if (!done) error = trf("the DLL refused switch %d to %d", static_cast<int>(control), static_cast<int>(state));
    return done;
}

// The approach bell (testers 2026-12-09/10: "a bell of 0.5 s for the
// dispatcher at the console, as the train takes the two block sections
// right before the station, first at the signal in front of the home
// signal, then at the home signal, whatever the home signal shows"). A
// train's leading end passing a signal shows in its chain: its first
// NORMAL object ahead is now the one that was second. The section it took
// ends at that object: at a home signal (1), or at an automatic block
// signal with a home signal next (2).
void GameServer::ring_approaches() {
    auto& impl = *impl_;
    if (!impl.signals || !impl.route_database) return;
    const auto& objects = impl.signals->objects();
    const auto& heads = impl.signals->heads();
    if (!impl.object_kind_made) {
        impl.object_kind_made = true;
        if (impl.item_unit.empty()) impl.item_unit = simulation::signal_units_by_item(impl.network, *impl.route_database);
        const auto& units = impl.route_database->signal_units;
        impl.object_kind.assign(objects.size(), 0);
        std::size_t homes = 0;
        for (std::size_t o = 0; o < objects.size(); ++o) {
            for (const auto h : objects[o].heads) {
                const auto item = heads[h].track_item;
                if (item >= impl.item_unit.size()) continue;
                const auto u = impl.item_unit[item];
                if (u < 0 || static_cast<std::size_t>(u) >= units.size()) continue;
                const auto flags = units[static_cast<std::size_t>(u)].flags;
                if (flags & 1u) impl.object_kind[o] |= 1u;
                if (flags & 4u) impl.object_kind[o] |= 2u;
            }
            if (impl.object_kind[o] & 1u) ++homes;
        }
        impl.note(trf("approach bell: %zu home signals in the route database", homes));
    }
    const auto kind = [&](const std::uint32_t o) -> std::uint8_t { return o < impl.object_kind.size() ? impl.object_kind[o] : 0; };
    constexpr std::uint32_t none = 0xFFFFFFFFu;
    std::set<std::uint32_t> alive;
    for (const auto& [id, t] : impl.trains) {
        if (!t.run.train || !t.run.train->placed()) continue;
        alive.insert(id);
        std::array<std::uint32_t, 2> ahead{none, none};
        std::size_t found = 0;
        for (const auto& p : impl.signals->positions_ahead(*t.run.train)) {
            if (!(p.flags & 1u)) continue;
            ahead[found++] = p.object;
            if (found == ahead.size()) break;
        }
        auto [it, fresh] = impl.approach_seen.try_emplace(id);
        auto& seen = it->second;
        const auto before = seen.ahead;
        seen.ahead = ahead;
        if (fresh || ahead[0] == none || ahead[0] == before[0] || ahead[0] != before[1]) continue;
        std::uint8_t section = 0;
        std::uint32_t home = none;
        if (kind(ahead[0]) & 1u) {
            section = 1;
            home = ahead[0];
        } else if (ahead[1] != none && (kind(ahead[1]) & 1u) && (kind(ahead[0]) & 2u)) {
            section = 2;
            home = ahead[1];
        }
        if (section == 0) continue;
        if (seen.home == home && seen.section == section && impl.now - seen.rung_at < 120.0) continue;
        seen.home = home;
        seen.section = section;
        seen.rung_at = impl.now;
        // The home signal's name and its station: the route point first
        // met beyond it (the station's track).
        std::string signal, station;
        std::uint32_t item = 0;
        if (home < objects.size() && !objects[home].heads.empty()) item = heads[objects[home].heads.front()].track_item;
        if (home < objects.size()) {
            for (const auto h : objects[home].heads) {
                const auto& head = heads[h];
                if (signal.empty() && impl.signal_namer) signal = impl.signal_namer(head.track_item);
                if (station.empty() && head.placed && impl.station_routes) {
                    const simulation::TrackLocation at{.node = head.node, .offset = head.offset, .forward = head.forward};
                    if (const auto point = impl.station_routes->point_beyond(impl.network, at, 5000.0, std::nullopt)) {
                        if (const auto* data = impl.station_routes->points()[*point].data) station = data->station;
                    }
                }
            }
        }
        const auto label = impl.train_label(id);
        const auto where = station.empty() ? signal : station + ", " + signal;
        impl.note(section == 1 ? trf("train %s took the block section before home signal %s", label.c_str(), where.c_str())
                               : trf("train %s took the block section before the signal in front of home signal %s", label.c_str(), where.c_str()));
        const auto bytes = framed(P(Package::openrts_console_approach),
                                  net::encode_console_approach({.train = id,
                                                                .number = t.number,
                                                                .section = section,
                                                                .signal = net::from_utf8(signal),
                                                                .station = net::from_utf8(station),
                                                                .item = item}));
        for (const auto& [_, user] : impl.users) {
            if (user.dispatches() && user.connection) transport_.send(user.connection, bytes);
        }
    }
    std::erase_if(impl.approach_seen, [&](const auto& entry) { return !alive.contains(entry.first); });
}

void GameServer::step_own_trains(const double dt) {
    auto& impl = *impl_;
    drive_traffic();
    std::vector<Train*> own;
    for (auto& [_, t] : impl.trains)
        if (t.by_server && t.run.train && t.run.train->placed()) own.push_back(&t);
    // The TRAFFIC trains it drives (drive_traffic): one body each, its
    // controller's step, as a scenario's traffic (docs/traffic.md).
    std::vector<Train*> traffic;
    for (auto& [_, t] : impl.trains)
        if (t.traffic_driven()) traffic.push_back(&t);
    // The trains nobody runs (no player's, not the server's, not TRAFFIC:
    // standing, left, STATIC, LOOSE): its own bodies since 2026-12-14 (step
    // 3, every motion on the server). They stand asleep at no cost (a
    // standing run sleeps after 30 s still, step_sleep); a train running
    // into them or a player's push (openrts_push) wakes and moves them, and
    // their places go to everyone as its own trains' do. Until then they
    // were walls here, moved by nobody.
    std::vector<Train*> loose;
    // The players' trains (moved by their clients) meet its trains as
    // another computer's (TrainWorld::others): its traffic stops behind
    // them, its trains are held at them.
    std::vector<simulation::Train*> players;
    bool loose_awake = false;
    for (auto& [_, t] : impl.trains) {
        const bool here = t.by_server || t.traffic_driven();
        const bool nobodys = !here && t.owner == 0;
        if (nobodys != t.loose_here) {
            t.loose_here = nobodys;
            // It stops where it is, as it did when nobody moved it: a
            // player's train left moving (its player gone) has no air on
            // the server's copy, so it would roll on without brakes. A push
            // or a train running in wakes it.
            if (t.run.train && nobodys) {
                t.run.role = simulation::TrainRole::standing;
                t.run.still = 0.0f;
                t.run.train->set_kinematic(false);
                t.run.train->set_asleep(true);
            }
        }
        t.run.remote = !here && !nobodys;
        if (!t.run.train || !t.run.train->placed()) continue;
        // Derailment as the server has it (ServerOptions::derailment): each
        // train every tick, whatever made it (put down, cut, restored).
        t.run.train->set_derailment(options_.derailment);
        if (nobodys) {
            loose.push_back(&t);
            loose_awake = loose_awake || !t.run.train->asleep() || t.run.train->pushed();
        } else if (t.run.remote) {
            players.push_back(t.run.train.get());
        }
    }
    if (own.empty() && traffic.empty() && !loose_awake) {
        impl.run_due = 0.0;
        return;
    }
    impl.make_run_world();
    // The threads its trains step on (ServerOptions::tick_threads): the
    // pool made, or made anew, when the number asked changed.
    if (const unsigned wanted = tick_threads(); (impl.jobs ? impl.jobs->workers() : 1u) != wanted)
        impl.jobs = wanted > 1 ? std::make_unique<simulation::JobPool>(wanted) : nullptr;
    if (dt > 0.15) ++impl.step_times.late;
    // A step that came late (the server busy): said, at most every 10 s.
    if (dt > 0.15 && impl.now - impl.late_noted > 10.0) {
        impl.late_noted = impl.now;
        impl.note(trf("the trains the server runs stepped %d ms after the last time: the server is busy (its window drawing?)",
                      static_cast<int>(dt * 1000.0)));
    }
    impl.run_due = (std::min)(impl.run_due + dt, 0.5); // no catching up after a stall
    // A train put down since the signals last ran known to them before it
    // steps: its DLLs' first step has its signal ahead
    // (SignalSystem::take_new), every placed train given, as their step has.
    if (impl.signals) {
        std::vector<const simulation::Train*> placed;
        for (const auto& [_, t] : impl.trains) {
            if (t.run.train && t.run.train->placed()) placed.push_back(t.run.train.get());
        }
        (void)impl.signals->take_new(placed);
    }
    while (impl.run_due >= simulation::train_step) {
        impl.run_due -= simulation::train_step;
        impl.run_clock += simulation::train_step;
        if (impl.own_line) impl.own_line->advance_loads(simulation::train_step);
        // Their DLLs first (the route's data from the server's signals and
        // limits), then the world's step (step_world): the meetings among
        // its own and with the players' trains (held at them, the pushes
        // to their owners), their physics; the players' trains are theirs.
        // The DLLs in three parts (step 4): what each train's DLLs are told
        // (the line, the route: read from the world, the line's loads
        // written, so here, one train after another); each train's exchange
        // with its host, the only wait, a train a job (it touches that
        // train's driver alone); what they answered (sounds, the journal, a
        // dead host started again), one train after another again, in the
        // trains' order whatever order the hosts answered in.
        const auto step_started = std::chrono::steady_clock::now();
        struct DllStep {
            Train* train = nullptr;
            std::vector<trainplugin::LegacyDriver::Triggers> posted;
            bool stepped = false;
        };
        std::vector<DllStep> dll_steps;
        for (auto* t : own) {
            if (!t->dlls) continue;
            // The line at its pantographs (the DLLs' wish as they left it),
            // as a client's openRTS gives its own train (TrainView::feed_line).
            if (auto* line = impl.electro ? impl.electro : impl.own_line.get()) {
                const auto& states = t->run.train->cars();
                std::vector<std::uint8_t> raised(states.size(), 0);
                for (std::size_t i = 0; i < states.size(); ++i) {
                    const auto* engine = states[i].definition && states[i].definition->engine ? &*states[i].definition->engine : nullptr;
                    if (!engine || engine->kind != formats::EngineKind::electric) continue;
                    if (const auto* out = t->dlls->consist().output(i); out && out->has_engine) raised[i] = out->engine.panto;
                }
                (void)line->apply(*t->run.train, raised, simulation::train_step);
            }
            auto& world = t->dlls->world();
            world.day_time = time_;
            world.keyboard = false;
            const auto limit = impl.limits->evaluate(*t->run.train, t->run.speed_category());
            const bool units = impl.route_database && !impl.item_unit.empty();
            t->dlls->feed_route({.signals = impl.signals,
                                 .limits = impl.limits.get(),
                                 .route_database = units ? impl.route_database : nullptr,
                                 .item_unit = units ? &impl.item_unit : nullptr,
                                 .electronic_map = t->dlls->consist().own_klub() ? impl.electronic_map.get() : nullptr},
                                {.train = t->run.train.get(), .limit = limit, .category = t->run.speed_category(),
                                 .rails = rail_codes(t->record.id),
                                 .items_wanted = t->dlls->consist().items_wanted()});
            dll_steps.push_back({.train = t});
        }
        const auto fed = std::chrono::steady_clock::now();
        {
            const auto exchange = [&](const std::size_t k) {
                auto& s = dll_steps[k];
                s.stepped = s.train->dlls->step({s.train->run.train.get()}, s.posted);
            };
            if (impl.jobs && impl.jobs->workers() > 1) {
                impl.jobs->run(dll_steps.size(), exchange);
            } else {
                for (std::size_t k = 0; k < dll_steps.size(); ++k) exchange(k);
            }
        }
        const auto exchanged = std::chrono::steady_clock::now();
        for (auto& dll_step : dll_steps) {
            auto* t = dll_step.train;
            auto& posted = dll_step.posted;
            // False also while its host is busy with a late call (it goes on
            // with their last outputs); dead, it is started again (before,
            // "its DLL host stopped" came every step and the train went on
            // without its DLLs for good).
            if (!dll_step.stepped && !t->dlls->consist().alive()) {
                restart_dlls(*t);
                continue;
            }
            // The cab's and the libraries' triggers of the cabs its helpers
            // are in, for the next cab sent (TrainView::helper_output's).
            if (!posted.empty()) {
                const auto& p = posted.front();
                // The exterior's, every car's, for everyone (send_own_looks).
                if (t->ext_triggers.size() < p.exterior.size()) t->ext_triggers.resize(p.exterior.size());
                for (std::size_t car = 0; car < p.exterior.size(); ++car) {
                    auto& sent = t->ext_triggers[car];
                    sent.insert(sent.end(), p.exterior[car].begin(), p.exterior[car].end());
                    if (sent.size() > 256) sent.erase(sent.begin(), sent.end() - 256);
                }
                // The cabs watched now, and the one each player at its
                // controls was last in (he looks from outside, F3): its
                // triggers kept for his return, a loop's end with them
                // (2026-11-30: the ЭПТ's release sound, started in the cab,
                // played for ever when he came back from F3).
                std::set<std::size_t> kept;
                for (const auto& [car, until] : t->watched) kept.insert(car);
                for (const auto& [_, user] : impl.users)
                    if (user.helping == t->record.id && user.watch_car != 0xFFFFFFFFu) kept.insert(user.watch_car);
                for (const auto car : kept) {
                    if (car < p.cab.size()) {
                        auto& sent = t->cab_triggers[car];
                        for (const auto code : p.cab[car]) sent.push_back(static_cast<std::uint16_t>(code));
                        if (sent.size() > 256) sent.erase(sent.begin(), sent.end() - 256);
                    }
                    if (car < p.aux.size()) {
                        auto& sent = t->aux_triggers[car];
                        if (sent.size() < p.aux[car].size()) sent.resize(p.aux[car].size());
                        for (std::size_t k = 0; k < p.aux[car].size(); ++k) {
                            for (const auto code : p.aux[car][k]) sent[k].push_back(static_cast<std::uint16_t>(code));
                            if (sent[k].size() > 256) sent[k].erase(sent[k].begin(), sent[k].end() - 256);
                        }
                    }
                }
            }
            for (auto& line : t->dlls->take_log()) impl.note(trf("train %u DLLs: %s", static_cast<unsigned>(t->record.id), line.c_str()));
        }
        const auto dlls_done = std::chrono::steady_clock::now();
        simulation::WorldHooks hooks;
        // Two trains the server runs met and coupled (their simulations
        // joined already): the records and the players as any coupling
        // (couple_trains), the absorbed one's DLLs given up and the cars
        // regrouped in the survivor's (its new cars' DLLs start anew: their
        // state stayed in the other's host).
        hooks.met = [&](const simulation::ContactResult& result) {
            // One of its trains held at a player's (step_world's `others`):
            // the force it puts into it, for that train's owner, as a
            // player's openRTS sends its pushes. A coupling with it is the
            // player's to ask (couple_asked: nothing made here).
            if (result.push > 0.0f && result.absorbed) {
                for (const auto& [tid, t] : impl.trains) {
                    if (t.run.train.get() != result.absorbed) continue;
                    if (t.owner != 0 && !t.by_server && !t.traffic_driven())
                        impl.pushes_out[{tid, result.push_front}] += static_cast<double>(result.push) * simulation::train_step;
                    break;
                }
            }
            if (result.outcome != simulation::ContactOutcome::coupled) return false;
            Train* a = nullptr;
            Train* b = nullptr;
            std::uint32_t a_id = 0, b_id = 0;
            for (auto& [tid, t] : impl.trains) {
                if (t.run.train.get() == result.survivor) {
                    a = &t;
                    a_id = tid;
                } else if (t.run.train.get() == result.absorbed) {
                    b = &t;
                    b_id = tid;
                }
            }
            if (!a || !b) return false;
            const std::uint8_t end_a = result.absorbed_ahead ? 1 : 0;
            const std::uint8_t end_b = result.absorbed_turned ? end_a : static_cast<std::uint8_t>(1 - end_a);
            std::erase(own, b);
            std::erase(traffic, b);
            std::erase(loose, b);
            // Its DLLs' states by car key, for the survivor's host.
            DllStates states;
            if (b->dlls) (void)b->dlls->consist().save_state(states);
            b->dlls.reset();
            if (!couple_trains(a_id, b_id, end_a, end_b, 0, true)) return true;
            impl.note(trf("trains %u and %u coupled (the server runs %u): %zu cars", static_cast<unsigned>(a_id), static_cast<unsigned>(b_id),
                          static_cast<unsigned>(a_id), a->record.cars.size()));
            if (a->by_server) (void)regroup_dlls(*a, states, false);
            return true;
        };
        // The trains in the step's order (its runs).
        const auto stepped = [&] {
            std::vector<Train*> out(own);
            out.insert(out.end(), traffic.begin(), traffic.end());
            out.insert(out.end(), loose.begin(), loose.end());
            return out;
        };
        // Its derailments, a line a train after the step with why (Impl::derail_note).
        std::vector<std::pair<std::uint32_t, simulation::TrainEvent>> derails;
        hooks.event = [&](const std::size_t r, const simulation::TrainEvent& event) {
            if (event.kind != simulation::TrainEventKind::derailment) return;
            if (const auto list = stepped(); r < list.size()) derails.emplace_back(list[r]->record.id, event);
        };
        // A coupler of a train it steps broke (2026-12-14: the train went on
        // whole, the break only counted): cut there after the step, the
        // hoses torn (cut_train's `broke`), as a player's openRTS cuts its
        // own (TrainView's coupler_broke).
        std::vector<std::pair<std::uint32_t, std::uint32_t>> broken;
        hooks.coupler_broke = [&](const std::size_t r, const std::uint32_t cars_before) {
            if (const auto list = stepped(); r < list.size()) broken.emplace_back(list[r]->record.id, cars_before);
        };
        // A TRAFFIC train that may couple ("Разрешить прицепку") up against
        // cars standing on its way: they are its now, as RTS's server
        // couples (0x460F to everyone).
        hooks.traffic_couple = [&](const std::size_t r, const bool front) {
            const auto list = stepped();
            if (r >= list.size()) return;
            Train* a = list[r];
            std::vector<simulation::Train*> others;
            for (auto* t : list)
                if (t != a && t->run.train && t->run.train->placed()) others.push_back(t->run.train.get());
            const auto contact = simulation::end_contact(*a->run.train, front, others, 2.0);
            if (!contact) return;
            Train* b = nullptr;
            for (auto* t : list)
                if (t->run.train.get() == contact->other) b = t;
            if (!b || b->by_server) return;
            const auto a_id = a->record.id, b_id = b->record.id;
            std::erase(own, b);
            std::erase(traffic, b);
            std::erase(loose, b);
            if (couple_trains(a_id, b_id, front ? 1 : 0, contact->other_front ? 1 : 0, 0, false))
                impl.note(trf("train %u (TRAFFIC) coupled to train %u: %zu cars", static_cast<unsigned>(a_id), static_cast<unsigned>(b_id),
                              a->record.cars.size()));
        };
        const auto runs = [&] {
            std::vector<simulation::TrainRun*> out;
            for (auto* t : stepped()) out.push_back(&t->run);
            return out;
        };
        // Each train's island by its cars' lowest lasting number (WagonId):
        // the order what the trains queued in their step is applied in
        // (TrainRun::island), whatever thread stepped which.
        for (auto* t : stepped()) {
            std::uint64_t lowest = 0;
            for (const auto& car : t->record.cars)
                if (car.lasting != 0 && (lowest == 0 || car.lasting < lowest)) lowest = car.lasting;
            t->run.island = lowest;
        }
        simulation::step_world(runs,
                               {.dispatcher = *impl.dispatcher, .signals = impl.signals, .limits = *impl.limits, .others = players,
                                .jobs = impl.jobs.get()},
                               hooks);
        {
            const auto step_done = std::chrono::steady_clock::now();
            const auto seconds = [](const auto from, const auto to) { return std::chrono::duration<double>(to - from).count(); };
            auto& times = impl.step_times;
            const double whole = seconds(step_started, step_done);
            ++times.steps;
            times.total += whole;
            times.worst = (std::max)(times.worst, whole);
            times.dlls += seconds(step_started, dlls_done);
            times.world += seconds(dlls_done, step_done);
            times.feed += seconds(step_started, fed);
            times.exchange += seconds(fed, exchanged);
            times.trains = stepped().size();
        }
        for (std::size_t i = 0; i < derails.size();) {
            std::vector<simulation::TrainEvent> events;
            const auto tid = derails[i].first;
            for (; i < derails.size() && derails[i].first == tid; ++i) events.push_back(derails[i].second);
            if (const auto* t = impl.train(tid)) impl.note(impl.derail_note(*t, events));
        }
        // The broken couplers' cuts; each part steps on in its list (its
        // own, TRAFFIC or nobody's) from the next step of this tick. By the
        // trains' islands (their lowest WagonId), as the rest the trains
        // queued in the step.
        std::stable_sort(broken.begin(), broken.end(), [&](const auto& a, const auto& b) {
            const auto* ta = impl.train(a.first);
            const auto* tb = impl.train(b.first);
            return (ta ? ta->run.island : 0) < (tb ? tb->run.island : 0);
        });
        for (const auto& [tid, cars_before] : broken) {
            auto* t = impl.train(tid);
            if (!t) continue;
            const auto part = cut_train(tid, cars_before, 0, 0, 0, false, true);
            if (!part) continue;
            impl.note(trf("train %u: the coupler behind car %u broke; the cars from %u on are train %u", static_cast<unsigned>(tid),
                          static_cast<unsigned>(cars_before), static_cast<unsigned>(cars_before + 1), static_cast<unsigned>(*part)));
            auto* p = impl.train(*part);
            if (!p || !p->run.train) continue;
            if (p->by_server) {
                own.push_back(p);
            } else if (p->traffic_driven()) {
                traffic.push_back(p);
            } else if (p->owner == 0) {
                p->loose_here = true;
                p->run.remote = false;
                p->run.role = simulation::TrainRole::standing;
                p->run.train->set_kinematic(false);
                p->run.train->set_asleep(false);
                loose.push_back(p);
            }
        }
        // The pushes into players' trains to their owners, 10 times a
        // second (the force over that time).
        if (impl.pushes_since < 0.0) impl.pushes_since = impl.run_clock;
        if (impl.run_clock - impl.pushes_since >= 0.1 - 1e-9) {
            const double span = impl.run_clock - impl.pushes_since;
            impl.pushes_since = impl.run_clock;
            for (const auto& [key, impulse] : std::exchange(impl.pushes_out, {})) {
                const auto* t = impl.train(key.first);
                if (!t || t->record.cars.empty() || impulse <= 0.0) continue;
                const auto owner = impl.users.find(t->owner);
                if (owner == impl.users.end() || !owner->second.playing || !owner->second.connection || !owner->second.openrts) continue;
                net::WireWriter w;
                w.u32(key.first);
                w.u32(key.second ? t->record.cars.front().uid : t->record.cars.back().uid);
                w.f32(static_cast<float>(impulse / span));
                transport_.send(owner->second.connection, framed(P(Package::openrts_push), w.data()));
            }
        }
    }
    // OPENRTS_SERVER_TICK_TRACE=<seconds>: so often, how long the steps took
    // since the last line (tick_times), for measuring the threaded tick.
    if (static const double every = [] {
            const char* text = std::getenv("OPENRTS_SERVER_TICK_TRACE");
            return text ? (std::max)(std::atof(text), 1.0) : 0.0;
        }();
        every > 0.0) {
        if (impl.step_times_said < 0.0) impl.step_times_said = impl.run_clock;
        if (impl.run_clock - impl.step_times_said >= every) {
            impl.step_times_said = impl.run_clock;
            const auto t = tick_times(true);
            impl.note("tick trace: " + std::to_string(t.steps) + " steps, " + std::to_string(t.trains) + " trains, " +
                      std::to_string(t.threads) + " threads: mean " + std::to_string(t.mean_ms) + " ms, worst " +
                      std::to_string(t.worst_ms) + " ms (DLLs " + std::to_string(t.dlls_ms) + ": told " + std::to_string(t.feed_ms) +
                      ", exchanges " + std::to_string(t.exchange_ms) + "; world " + std::to_string(t.world_ms) + "), late ticks " +
                      std::to_string(t.late));
        }
    }
    // OPENRTS_SERVER_RUN_TRACE: once a second, how each runs (its speed, the
    // forces, the air, the line, its DLL's handles).
    if (static const bool trace = std::getenv("OPENRTS_SERVER_RUN_TRACE") != nullptr; trace) {
        static double next = 0.0;
        if (impl.run_clock >= next) {
            next = impl.run_clock + 1.0;
            for (auto* t : own) {
                const auto& cars = t->run.train->cars();
                float force = 0.0f, brake = 0.0f, cylinder = 0.0f;
                for (const auto& c : cars) {
                    force += c.force;
                    brake += c.brake_force;
                    cylinder = (std::max)(cylinder, c.cylinder);
                }
                std::string line = "server run: train " + std::to_string(t->record.id) + " v " + std::to_string(t->run.train->speed()) +
                                   " force " + std::to_string(force) + " brake " + std::to_string(brake) +
                                   " pipe " + std::to_string(cars.empty() ? 0.0f : cars.front().pipe) + " cylinder " + std::to_string(cylinder) +
                                   " line " + std::to_string(cars.empty() ? 0.0f : cars.front().line_voltage);
                if (t->dlls) {
                    const auto& consist = t->dlls->consist();
                    if (const auto* out = consist.output(consist.player()); out && out->has_engine)
                        line += " dll throttle " + std::to_string(out->engine.throttle) + " reverse " + std::to_string(out->engine.reverse) +
                                " panto " + std::to_string(out->engine.panto) + " main " + std::to_string(out->engine.main_switch);
                }
                impl.note(line);
            }
        }
    }
    // Their places to everyone, as an owner's openRTS sends them: the
    // motion 10 times a second while moving (and once standing), the RTS
    // position every 1.5 s; a TRAFFIC train's every 0.5 s, as RTS's server
    // sends the ones it drives.
    std::vector<Train*> placed_here(own);
    placed_here.insert(placed_here.end(), traffic.begin(), traffic.end());
    // Nobody's ones it steps while awake, just stopped, or moved asleep (a
    // train running in slower than the locks catch shifts them by the
    // buffers, giving them no speed); else they stand where everyone has
    // them.
    for (auto* t : loose) {
        const auto pos = net::position_of(*t->run.train);
        const bool shifted = pos && (!t->record.pos || pos->node != t->record.pos->node || std::abs(pos->offset - t->record.pos->offset) > 0.005);
        if (!t->run.train->asleep() || t->moving() || shifted) placed_here.push_back(t);
    }
    // Their derailed cars to everyone (0x4636, as a player's openRTS sends
    // its train's: when one more comes off), kept for those who join; the
    // openRTS players let them fall from the flags and rolls. Until
    // 2026-12-14 a derailment of a train it steps was only in its journal.
    for (const auto* list : {&own, &traffic, &loose}) {
        for (auto* t : *list) {
            const auto& cars = t->run.train->cars();
            const auto off = static_cast<std::size_t>(std::count_if(cars.begin(), cars.end(), [](const auto& c) { return c.derailed; }));
            if (off == 0) {
                t->derailed_sent = 0;
                continue;
            }
            if (off <= t->derailed_sent) continue;
            t->derailed_sent = off;
            net::Derail d;
            d.train = t->record.id;
            d.derailed.assign(cars.size(), 0);
            for (std::size_t i = 0; i < cars.size(); ++i) {
                if (!cars[i].derailed) continue;
                d.derailed[i] = 1;
                net::DerailedCar c;
                c.car = static_cast<std::uint32_t>(i);
                c.tip = cars[i].tilt;
                c.tip_rest = cars[i].tilt_target;
                c.tip_third = cars[i].tilt_target * 0.7f;
                c.weight = (cars[i].definition ? cars[i].definition->mass : 0.0f) * 9.81f;
                c.state = cars[i].tilt != 0.0f ? 4u : 0u;
                d.cars.push_back(c);
            }
            auto body = net::encode_derail(d);
            const auto bytes = framed(P(Package::derail), body);
            t->record.derail = std::move(body);
            for (auto& [uid, user] : impl.users)
                if (user.playing && user.connection) transport_.send(user.connection, bytes);
        }
    }
    // The trains it runs keep their own state as a player's openRTS sends
    // its own (every 30 s, 0x45FB): in the placements it saves, and given
    // on with the train (2026-12-14: they had none, a placement put them
    // back with their air reset).
    for (auto* t : own) {
        if (impl.now < t->next_own_state) continue;
        t->next_own_state = impl.now + 30.0;
        if (auto packed = pack_state_text(own_state_text(*t))) t->own_state = std::move(*packed);
    }
    for (auto* t : placed_here) {
        const auto pos = net::position_of(*t->run.train);
        if (!pos) continue;
        const bool moving = std::abs(t->run.train->speed()) > 0.01;
        const bool was_moving = t->moving();
        // Its cab for the consoles' heads: the engine its DLLs are driven
        // from, its cab facing the train's rear when that car is turned in
        // the train or its cab in its shape (CabinParam 1), as a player's
        // openRTS tells it (TrainView::driven_from_rear); 2026-12-20:
        // standing too, not only in its motion.
        if (t->dlls) {
            const auto player = t->dlls->consist().player();
            if (player < t->run.train->cars().size()) {
                const auto& car = t->run.train->cars()[player];
                const bool cab_turned = car.definition && car.definition->engine && !car.definition->engine->cabin.empty() &&
                                        car.definition->engine->cabin_param == 1;
                t->cab_car = static_cast<std::uint16_t>(player);
                impl.set_cab(*t, t->record.id, car.flipped != cab_turned ? 1 : 0, transport_);
            }
        }
        t->record.pos = *pos;
        t->placed_at = impl.now;
        if (moving) {
            t->record.stands = false;
            t->record.state = 2;
            t->last_sign = pos->speed < 0.0f ? -1 : 1;
        } else if (was_moving) {
            t->record.stands = true;
            t->stood_at = impl.now;
        }
        // At most motion_every apart while it moves (this runs at the
        // server's tick, some 60-90 times a second in its window: until
        // 2026-12-12 every tick, the same place again and again to every
        // player, the most of its traffic), and at once when it stops.
        if ((moving || was_moving) && options_.fast_positions && (!moving || impl.now >= t->next_motion)) {
            t->next_motion = impl.now + motion_every;
            net::OpenrtsMotion m;
            m.train = t->record.id;
            // Rounded: the clock is a sum of 0.05 s steps, 0.35 is 0.34999..., cut
            // it was 349 ms, the speed drawn from the places 2 % off at each.
            m.sent_ms = static_cast<std::uint32_t>(static_cast<std::uint64_t>(std::llround(impl.run_clock * 1000.0)) & 0xFFFFFFFFull);
            m.node = pos->node;
            m.offset = pos->offset;
            m.direction = pos->direction;
            m.speed = moving ? pos->speed : 0.0f;
            m.acceleration = moving ? pos->acceleration : 0.0f;
            // The server's clock at this place (the one clock): now less
            // what is due and not yet stepped, so the stamps are as far
            // apart as the steps.
            const double lag = speed_ > 0.0f ? impl.run_due / speed_ : 0.0;
            m.server_us = steady_us() - static_cast<std::uint64_t>(std::llround(std::clamp(lag, 0.0, 1.0) * 1e6));
            // Its head: the engine its DLLs are driven from, facing the
            // train's rear when that car is turned (kept above).
            if (t->cab_car != 0xFFFF) {
                m.cab_car = t->cab_car;
                m.rear_cab = t->rear_cab;
            }
            const auto bytes = framed(P(Package::openrts_train_motion), net::encode_openrts_motion(m));
            for (auto& [uid, other] : impl.users)
                if (other.playing && other.connection && other.openrts) transport_.send(other.connection, bytes);
        }
        if (impl.now >= t->next_pos || (was_moving && !moving)) {
            t->next_pos = impl.now + (t->traffic_driven() && moving ? 0.5 : 1.5);
            const auto bytes = pos_package(t->record);
            // A standing train's place that is where openRTS's players have
            // it goes to them only every standing_place_every (until
            // 2026-12-25 every 1.5 s, the same bytes again: most of what the
            // server sent with its trains standing). A moving train's, one
            // that changed and the one it stopped at go as before, and for
            // told_as_before_for after; so do all of them to RTS's players,
            // and to everyone without the fast positions.
            const bool stopped = was_moving && !moving;
            const bool changed = moving || !t->place_sent || !same_place(*pos, *t->place_sent);
            if (stopped || changed) t->place_changed_at = impl.now;
            const bool open = !options_.lean_sending || impl.now < t->place_changed_at + told_as_before_for ||
                              impl.now >= t->place_sent_at + standing_place_every;
            if (open) {
                t->place_sent_at = impl.now;
                t->place_sent = *pos;
            }
            for (auto& [uid, user] : impl.users) {
                if (!user.playing || !user.connection) continue;
                if (!open && user.openrts && options_.fast_positions) continue;
                transport_.send(user.connection, bytes);
            }
        }
    }
    // A coupling's items that took their time (JointTimer): the end cock
    // shut again unless shut by hand meanwhile, the coupling fixed.
    for (auto& [id, t] : impl.trains) {
        std::erase_if(t.joint_timers, [&](const auto& j) {
            if (impl.now < j.at) return false;
            auto* run = t.by_server && t.run.train && j.car < t.run.train->cars().size() ? t.run.train.get() : nullptr;
            if (run && j.item == simulation::joint_item::cocks_shut &&
                !(run->cars()[j.car].pipe_ends & (j.front ? simulation::pipe_cock_front : simulation::pipe_cock_rear)))
                (void)simulation::apply_joint_item(*run, j.car, j.front, j.item);
            if (run && j.item == simulation::joint_item::repair)
                run->set_car_flags(j.car, simulation::Train::CarFlags::coupler_open,
                                   simulation::coupler_broken_front | simulation::coupler_broken_rear, false);
            return true;
        });
    }
    send_own_cabs();
    send_own_looks();
}

// The cabs of the trains the server runs, to their helpers (its engineer
// one of them): what its DLLs show in each car a helper is in, as an
// engineer's openRTS sends it (NetSession: zlib over the host's CarOutput,
// the exterior's sounds, lights and doors left to the trains' own packages).
void GameServer::send_own_cabs() {
    auto& impl = *impl_;
    static std::vector<std::uint8_t> buffer(4u << 20);
    for (auto& [id, t] : impl.trains) {
        if (!t.by_server || !t.dlls) continue;
        std::erase_if(t.watched, [&](const auto& w) { return w.second < impl.now; });
        if (t.watched.empty()) continue;
        std::vector<const User*> helpers;
        for (const auto& [_, user] : impl.users)
            if (user.helping == id && user.playing && user.connection) helpers.push_back(&user);
        if (helpers.empty()) continue;
        for (const auto& [car, until] : t.watched) {
            const auto* out = t.dlls->consist().output(car);
            if (!out) continue;
            auto& sent = t.cab_sent[car];
            bool pending = false;
            if (const auto it = t.cab_triggers.find(car); it != t.cab_triggers.end() && !it->second.empty()) pending = true;
            if (!pending)
                if (const auto it = t.aux_triggers.find(car); it != t.aux_triggers.end())
                    for (const auto& v : it->second)
                        if (!v.empty()) {
                            pending = true;
                            break;
                        }
            // At most ten cab packages a second (the DLLs step twenty times
            // a second; the changed gauges every step were a heavy stream to
            // each driver over the relay): sound triggers still go at once.
            if (!pending && sent.at >= 0.0 && impl.now - sent.at < 0.1) continue;
            dllhost::CarOutput copy = *out;
            // openRTS's cab brake devices: its gauges and lamps show theirs
            // (TrainView::cab_state does so for a player's own train); its
            // helpers' openRTS shows these, not its copy of the air, which
            // comes twice a second without the УР (2026-11-30: "манометры
            // не синхронизируются").
            if (car < t.run.train->cars().size()) {
                const auto* definition = t.run.train->cars()[car].definition;
                const auto* asked = t.run.train->demands_of(car);
                if (definition && definition->engine && asked && asked->cab_brakes) {
                    const auto parameters = trainplugin::brakes_parameters(*definition->engine);
                    trainplugin::show_cab_brakes(parameters, trainplugin::working_cab(definition->engine->brakes_library, copy.switches),
                                                 *asked->cab_brakes, copy.displays);
                }
            }
            copy.sound_ext.clear();
            copy.messages.clear();
            copy.exhausts.clear();
            copy.doors.clear();
            copy.light_flags.clear();
            copy.sound_cab = std::exchange(t.cab_triggers[car], {});
            auto& aux = t.aux_triggers[car];
            bool aux_any = false;
            for (std::size_t k = 0; k < copy.aux_sound.size(); ++k) {
                copy.aux_sound[k].triggers = k < aux.size() ? std::exchange(aux[k], {}) : std::vector<std::uint16_t>{};
                aux_any = aux_any || !copy.aux_sound[k].triggers.empty();
            }
            // Not sent (too large, not packed): its triggers wait for the
            // next package, or a loop they would stop sounded on for good
            // (testers 2026-12-01: the ЭД4М's release now and then went on).
            const auto keep_triggers = [&] {
                auto& cab = t.cab_triggers[car];
                cab.insert(cab.begin(), copy.sound_cab.begin(), copy.sound_cab.end());
                if (aux.size() < copy.aux_sound.size()) aux.resize(copy.aux_sound.size());
                for (std::size_t k = 0; k < copy.aux_sound.size(); ++k)
                    aux[k].insert(aux[k].begin(), copy.aux_sound[k].triggers.begin(), copy.aux_sound[k].triggers.end());
            };
            dllhost::Writer w(buffer.data(), static_cast<std::uint32_t>(buffer.size()));
            dllhost::write(w, copy);
            if (w.overflow()) {
                keep_triggers();
                continue;
            }
            net::Bytes packed(4 + compressBound(w.size()));
            const std::uint32_t size = w.size();
            std::memcpy(packed.data(), &size, 4);
            uLongf length = static_cast<uLongf>(packed.size() - 4);
            if (compress2(packed.data() + 4, &length, buffer.data(), size, Z_BEST_SPEED) != Z_OK) {
                keep_triggers();
                continue;
            }
            packed.resize(4 + length);
            const bool cab_triggers = !copy.sound_cab.empty() || aux_any;
            if (sent.packed == packed && impl.now - sent.at < 1.0 && !cab_triggers) continue;
            // The server takes packages up to 0x3C00 bytes.
            if (packed.size() > 0x3B00) {
                keep_triggers();
                continue;
            }
            sent = {packed, impl.now};
            const auto bytes = framed(P(Package::helper_cab), net::encode_helper_cab({.train = id, .car = static_cast<std::uint32_t>(car), .packed = std::move(packed)}));
            for (const auto* user : helpers) transport_.send(user->connection, bytes);
        }
    }
}

// What the others see and hear of the trains the server runs, as an owner's
// openRTS sends it (NetSession's send_sound, send_view, the helpers' F5):
// every exterior trigger (sound_trigger, slot 3), the sounds' values every
// 0.2 s when they changed, each car's lights and pipe ends on a change (at
// most 4 times a second) and whole every own_whole_every (an owner's openRTS
// every 5 s: the server keeps his cars' looks by them) and at once when its
// cars change, and to its helpers its cars' air and forces every 0.5 s
// (openrts_helper_cars).
void GameServer::send_own_looks() {
    auto& impl = *impl_;
    const auto to_playing = [&](const net::Bytes& bytes, const bool views_only) {
        for (const auto& [_, user] : impl.users)
            if (user.playing && user.connection && (!views_only || user.views())) transport_.send(user.connection, bytes);
    };
    // Until its cars' whole looks go again.
    const auto whole_every = [&](const std::uint32_t id, const Train& t) {
        if (!options_.lean_sending || impl.now < t.looks_changed_at + told_as_before_for) return 5.0;
        return own_whole_every + static_cast<double>(id % 8);
    };
    // The lights' world: the night by the clock (RTS's is_night by its sun;
    // 6:00 to 20:00 the day here), the weather.
    const double hour = std::fmod(std::fmod(time_ / 3600.0, 24.0) + 24.0, 24.0);
    const simulation::LightWorld light_world{.night = hour < 6.0 || hour >= 20.0, .world_lit = 1.0f, .weather = weather_.weather};
    for (auto& [id, t] : impl.trains) {
        if (!t.by_server || !t.run.train || !t.run.train->placed()) continue;
        const auto& train = *t.run.train;
        const auto& states = train.cars();
        const auto n = states.size();
        const auto* consist = t.dlls ? &t.dlls->consist() : nullptr;
        // 1. The exterior's triggers.
        t.ext_triggers.resize(n);
        for (std::size_t car = 0; car < n; ++car) {
            for (const auto code : t.ext_triggers[car])
                to_playing(framed(P(Package::sound_trigger), net::encode_sound_trigger({.train = id, .car = static_cast<std::uint32_t>(car), .code = code})), false);
            t.ext_triggers[car].clear();
        }
        // 1b. Its passenger doors, as an owner's openRTS sends them (0x45FC,
        // NetSession): the groups its DLLs open in each car (GM_DOOR_OPEN,
        // a door's GlobalID by its .sd index), when they change
        // (2026-11-30: a train the server ran never opened them).
        if (consist && impl.vfs) {
            if (t.door_ids.size() != n) {
                t.door_ids.assign(n, {});
                for (std::size_t car = 0; car < n && car < t.record.cars.size(); ++car) {
                    const auto* definition = states[car].definition;
                    if (!definition || definition->shape.empty()) continue;
                    const auto file = utf8(t.record.cars[car].file);
                    const auto slash = file.find_first_of("\\/");
                    const auto folder = slash == std::string::npos ? std::string() : file.substr(0, slash);
                    const auto shape = core::VirtualPath::parse("TRAINS/TRAINSET/" + folder + "/" + definition->shape);
                    if (!shape) continue;
                    const auto exterior = formats::load_exterior_details(*impl.vfs, formats::shape_description(*impl.vfs, *shape));
                    for (const auto& door : exterior.door_details) t.door_ids[car].push_back(door.global_id);
                }
                t.doors_sent.clear();
            }
            std::vector<std::uint8_t> groups(n, 0);
            for (std::size_t car = 0; car < n; ++car) {
                const auto* out = consist->output(car);
                if (!out) continue;
                const auto& ids = t.door_ids[car];
                for (std::size_t k = 0; k < ids.size() && k < out->doors.size(); ++k)
                    if (ids[k] >= 1 && ids[k] <= 8 && out->doors[k].set_state != 0) groups[car] |= static_cast<std::uint8_t>(1u << (ids[k] - 1));
            }
            if (groups != t.doors_sent) {
                std::string shown;
                for (std::size_t car = 0; car < n; ++car) {
                    const auto* out = consist->output(car);
                    shown += std::to_string(groups[car]) + " (" + std::to_string(t.door_ids[car].size()) + "/" +
                             std::to_string(out ? out->doors.size() : 0) + ") ";
                }
                impl.note(trf("train %u's passenger doors by car: %s", static_cast<unsigned>(id), shown.c_str()));
                t.doors_sent = groups;
                const auto doors = net::encode_openrts_doors({.train = id, .groups = std::move(groups)});
                keep_look(t, P(Package::openrts_doors), doors);
                to_playing(framed(P(Package::openrts_doors), doors), false);
            }
        }
        // 1c. Each car's pantographs as its DLL raises them and a diesel's
        // engine running, as an owner's openRTS sends them (car_state, on a
        // change and whole every own_whole_every; 2026-11-30: they stood down).
        if (consist) {
            const bool whole = impl.now >= t.next_looks_whole;
            if (whole) t.next_looks_whole = impl.now + whole_every(id, t);
            t.looks_sent.resize(n, {0xFF, false});
            for (std::size_t car = 0; car < n; ++car) {
                const auto* out = consist->output(car);
                const auto* definition = states[car].definition;
                if (!out || !definition || !definition->engine) continue;
                const auto kind = definition->engine->kind == formats::EngineKind::electric ? 1 : definition->engine->kind == formats::EngineKind::diesel ? 2 : 0;
                const std::pair<std::uint8_t, bool> look{out->panto_raised, t.record.state != 0};
                if (!whole && t.looks_sent[car] == look) continue;
                t.looks_sent[car] = look;
                net::CarLook l;
                l.train = id;
                l.car = static_cast<std::uint32_t>(car);
                l.kind = static_cast<std::uint8_t>(kind);
                l.pantographs = look.first;
                l.running = look.second;
                const auto state = net::encode_car_state(l);
                keep_look(t, P(Package::car_state), state);
                to_playing(framed(P(Package::car_state), state), false);
            }
        }
        // 2. The sounds' values (Var1..Var8 its DLLs set, the distance run).
        // The train's changed cars in one (revision 4's TrainSound), a
        // package a car to an older client.
        if (impl.now >= t.next_values) {
            t.next_values = impl.now + 0.2;
            t.values_sent.resize(n);
            net::v2::TrainSound batch{.train = id};
            net::Bytes packages;
            for (std::size_t car = 0; car < n; ++car) {
                const auto* out = consist ? consist->output(car) : nullptr;
                if (!out || !out->has_engine) continue;
                std::array<float, 9> values{};
                std::copy(out->sms_ext.begin(), out->sms_ext.end(), values.begin());
                values[8] = static_cast<float>(states[car].travelled);
                if (values == t.values_sent[car]) continue;
                t.values_sent[car] = values;
                net::SoundValues v{.train = id, .car = static_cast<std::uint32_t>(car), .vars = out->sms_ext, .travelled = values[8]};
                const auto sound = net::encode_sound_values(v);
                keep_look(t, P(Package::sound_values), sound);
                const auto one = framed(P(Package::sound_values), sound);
                packages.insert(packages.end(), one.begin(), one.end());
                batch.cars.push_back({.car = v.car, .vars = v.vars, .travelled = v.travelled});
            }
            if (!batch.cars.empty()) send_train_sound(t, net::v2::encode(batch), packages, 0, false);
        }
        // 3. Each car's lights (its DLL's flags, else its conditions as a
        // PLAYER train's) and its pipe ends.
        bool whole = false;
        if (impl.now >= t.next_view_whole) {
            whole = true;
            // Each train's in its own turn (not every train's cars at one tick).
            t.next_view_whole = impl.now + whole_every(id, t);
        }
        if (whole || impl.now >= t.next_view) {
            t.next_view = impl.now + 0.25;
            bool reversed = false;
            if (const auto lead = train.leading_end(), front = train.front_end(); lead && front)
                reversed = lead->node() != front->node() || std::abs(lead->offset() - front->offset()) > 1e-3;
            t.lights_sent.resize(n);
            t.ends_sent.resize(n, -1);
            for (std::size_t car = 0; car < n; ++car) {
                if (!states[car].definition) continue;
                const auto& definition = *states[car].definition;
                net::OpenrtsCarView view{.train = id, .car = static_cast<std::uint32_t>(car), .whole = whole};
                const auto* out = consist ? consist->output(car) : nullptr;
                const bool dll = out && out->has_engine;
                std::vector<bool> wanted;
                if (!dll) wanted = simulation::car_lights(definition, car, n, simulation::TrainKind::player, reversed, false, light_world);
                for (std::size_t k = 0; k < definition.lights.size(); ++k) {
                    const bool on = dll ? (k < out->light_flags.size() && (out->light_flags[k] & 9u) != 0) : (k < wanted.size() && wanted[k]);
                    view.lights.push_back(on ? 1 : 0);
                }
                view.pipe_ends = states[car].pipe_ends;
                const int ends = states[car].pipe_ends;
                if (!whole && t.lights_sent[car] == view.lights && t.ends_sent[car] == ends) continue;
                t.lights_sent[car] = view.lights;
                t.ends_sent[car] = ends;
                const auto shown = net::encode_openrts_car_view(view);
                keep_look(t, P(Package::openrts_car_view), shown);
                to_playing(framed(P(Package::openrts_car_view), shown), true);
            }
        }
        // 4. Its cars for its helpers' F5.
        if (impl.now >= t.next_cars) {
            t.next_cars = impl.now + 0.5;
            std::vector<const User*> helpers;
            for (const auto& [_, user] : impl.users)
                if (user.helping == id && user.playing && user.connection) helpers.push_back(&user);
            if (!helpers.empty()) {
                const auto player = consist ? consist->player() : SIZE_MAX;
                net::OpenrtsHelperCars out{.train = id, .driven = player < n ? static_cast<std::uint32_t>(player) : 0xFFFFFFFFu};
                if (const auto* o = player < n && consist ? consist->output(player) : nullptr; o && o->has_engine && o->engine.equalising > 0.0f)
                    out.equalising = o->engine.equalising;
                const auto joints = train.joint_forces();
                out.cars.reserve(n);
                for (std::size_t i = 0; i < n; ++i) {
                    const auto& s = states[i];
                    out.cars.push_back({.pipe_ends = s.pipe_ends,
                                        .chocks = s.chocks,
                                        .valves = s.valves,
                                        .handbrake = static_cast<std::uint8_t>(std::lround(std::clamp(s.handbrake, 0.0f, 1.0f) * 100.0f)),
                                        .pipe = s.pipe,
                                        .auxiliary = s.auxiliary,
                                        .control = s.control,
                                        .cylinder = s.cylinder,
                                        .independent = s.independent,
                                        .main_reservoir = s.main_reservoir,
                                        .force = s.force,
                                        .brake_force = s.brake_force,
                                        .joint = i < joints.size() ? joints[i] : 0.0f});
                }
                const auto bytes = framed(P(Package::openrts_helper_cars), net::encode_openrts_helper_cars(out));
                for (const auto* user : helpers) transport_.send(user->connection, bytes);
            }
        }
    }
}

void GameServer::set_server_runs_trains(const bool on) {
    if (options_.server_runs_trains == on) return;
    options_.server_runs_trains = on;
    impl_->note(on ? tr("the server runs the trains it gives out: on") : tr("the server runs the trains it gives out: off"));
}

void GameServer::set_physical_air(const bool on) {
    if (options_.physical_air == on) return;
    options_.physical_air = on;
    // The trains it runs now take it at their next step (their air as it stands).
    for (auto& [id, t] : impl_->trains)
        if (t.dlls && t.run.train) t.run.train->set_physical_air(on);
    impl_->note(on ? tr("the pneumatics of parts in the server's trains: on") : tr("the pneumatics of parts in the server's trains: off"));
}

namespace {

// The diagnostic traces of the trains' step that keep a clock of the
// process (OPENRTS_*_TRACE in the trains' DLLs' part and here): not made
// for several threads, so with one of them set the trains step on one.
[[nodiscard]] bool step_trace_set() {
    static const bool set = [] {
        for (const char* name : {"OPENRTS_AIR_TRACE", "OPENRTS_OWN_BRAKES_TRACE", "OPENRTS_KLUB_TRACE", "OPENRTS_RECORDER_TRACE",
                                 "OPENRTS_ALSN_TRACE", "OPENRTS_SERVER_RUN_TRACE"})
            if (std::getenv(name)) return true;
        return false;
    }();
    return set;
}

} // namespace

void GameServer::set_tick_threads(const unsigned threads) {
    if (options_.tick_threads == threads) return;
    options_.tick_threads = threads;
    const unsigned now = tick_threads();
    impl_->note(now > 1 ? trf("the trains the server runs step on %u threads", now) : tr("the trains the server runs step on one thread"));
}

unsigned GameServer::tick_threads() const noexcept {
    if (step_trace_set()) return 1;
    // No more than 64: past the cores they only wait for each other.
    return std::clamp(options_.tick_threads == 0 ? simulation::JobPool::default_workers() : options_.tick_threads, 1u, 64u);
}

GameServer::TickTimes GameServer::tick_times(const bool reset) {
    auto& times = impl_->step_times;
    TickTimes out{.steps = times.steps, .late = times.late, .trains = times.trains, .threads = tick_threads()};
    if (times.steps > 0) {
        const double steps = static_cast<double>(times.steps);
        out.mean_ms = times.total / steps * 1000.0;
        out.worst_ms = times.worst * 1000.0;
        out.dlls_ms = times.dlls / steps * 1000.0;
        out.world_ms = times.world / steps * 1000.0;
        out.feed_ms = times.feed / steps * 1000.0;
        out.exchange_ms = times.exchange / steps * 1000.0;
    }
    if (reset) times = {};
    return out;
}

void GameServer::set_derailment(const bool on) {
    if (options_.derailment == on) return;
    options_.derailment = on;
    // Its trains take it at their next step (step_own_trains); a car off the rails stays off.
    impl_->note(on ? tr("derailment in the server's trains: on") : tr("derailment in the server's trains: off"));
}

// ---- the dispatcher ---------------------------------------------------------------------

std::optional<std::uint32_t> GameServer::add_train(NewTrain made, std::string& error) {
    auto& impl = *impl_;
    if (made.cars.empty() || made.cars.size() != made.records.size()) {
        error = tr("no cars");
        return std::nullopt;
    }
    Train t;
    t.record.id = impl.free_train_id();
    t.record.kind = made.kind;
    t.record.subtype = made.subtype;
    t.record.top_speed = made.top_speed;
    t.record.state = made.state;
    // A TRAFFIC train put down "На ходу" goes at once (drive_traffic).
    if (made.kind == kind_traffic && made.state == 2) t.traffic_flags |= 0x02u;
    t.record.cars = std::move(made.records);
    t.record.value_84 = 1.0f; // acceleration and deceleration (PROBABLE), as the console's default
    t.record.value_88 = 2.0f;
    if (!made.name.empty()) t.record.names = std::array<std::u16string, 2>{made.name, u""};
    t.number = made.number;
    // Its cars' uids none of another train's (2026-12-12): number << 18 |
    // index, the index moved on by blocks of 1024 (the low 10 bits, which
    // the clients show as the car's UiD, stay). Numbers repeat (placements'
    // own, numbers given again), and the clients know a car by its uid at
    // couplings, cuts, seats and the pusher's ends: two trains with one
    // number lost cars at a coupling and drew a train a length off. Only
    // here are trains made; couplings and cuts keep the uids.
    if (!t.record.cars.empty()) {
        std::set<std::uint32_t> held;
        for (const auto& [_, other] : impl.trains)
            for (const auto& car : other.record.cars) held.insert(car.uid);
        const auto free_at = [&](const std::uint32_t shift) {
            return std::none_of(t.record.cars.begin(), t.record.cars.end(), [&](const net::TrainCar& c) { return held.contains(c.uid + shift); });
        };
        std::uint32_t top = 0;
        for (const auto& car : t.record.cars) top = (std::max)(top, (car.uid & 0x3FFFFu) + 1u);
        for (std::uint32_t shift = 0; top + shift <= 0x40000u; shift += 1024u) {
            if (!free_at(shift)) continue;
            if (shift != 0) {
                for (auto& car : t.record.cars) car.uid += shift;
            }
            break;
        }
    }
    // Each car's lasting number (protocol v2, net/v2/ids.hpp): its own from
    // a saved placement when no car here has it, else a new one.
    {
        std::set<std::uint64_t> held;
        for (const auto& [_, other] : impl.trains)
            for (const auto& car : other.record.cars) held.insert(car.lasting);
        for (auto& car : t.record.cars) {
            if (car.lasting != 0 && !held.contains(car.lasting)) {
                impl.car_numbers.seen(static_cast<net::v2::CarId>(car.lasting));
            } else {
                car.lasting = net::v2::value(impl.car_numbers.take());
            }
            held.insert(car.lasting);
        }
    }
    // The cars' data before the train is built (mods/train_spawn.hpp, the
    // same steps as single player's): a car made is its file's, then what
    // its placement kept for it; then the mods' say (trains.Spawning: they
    // read and change the cars' data, Spawn fields too, each value checked
    // as it is set); then the train is built from what stands. One that
    // does not build as the mods changed it is built without their changes.
    static constexpr const char* kinds[] = {"static", "player", "traffic", "loose"};
    mods::SpawnTrain draft{.number = made.number, .name = net::to_utf8(made.name), .kind = kinds[made.kind < 4 ? made.kind : 0]};
    for (std::size_t i = 0; i < made.cars.size(); ++i)
        draft.cars.push_back({.number = t.record.cars[i].lasting,
                              .file = made.cars[i].definition,
                              .name = net::to_utf8(t.record.cars[i].file),
                              .flipped = made.cars[i].flipped,
                              .kept = i < made.data.size() ? made.data[i] : std::string()});
    // The records as the files have the cars, and the setups: a build takes its own.
    const auto file_records = t.record.cars;
    const auto build = [&](const std::vector<const formats::WagonDefinition*>& cars, std::string& why) {
        // The cars' records say what the cars are now (the players' stand-ins
        // for cars whose files they lack, the consoles' lists).
        t.record.cars = file_records;
        auto setups = made.cars;
        for (std::size_t i = 0; i < setups.size(); ++i) {
            if (cars[i] != setups[i].definition && cars[i]) {
                t.record.cars[i].mass = cars[i]->mass;
                t.record.cars[i].length = cars[i]->length;
                t.record.cars[i].width = cars[i]->width;
                t.record.cars[i].height = cars[i]->height;
            }
            setups[i].definition = cars[i];
            // Each car's identity in the server's world: a new one (the server is
            // where the cars are made; the uids above are the network's names).
            setups[i].id = impl.cars.create();
        }
        t.run.train = std::make_unique<simulation::Train>(std::move(setups));
        t.run.train->scatter_ep_fill(std::random_device{}()); // its ЭПТ's own pace (the server's for everyone)
        t.run.train->set_derailment(options_.derailment);
        // The records' chocks (0x100 / 0x200, RTS's PlaceDrag) hold it here too.
        for (std::size_t i = 0; i < t.record.cars.size(); ++i) {
            if (const auto chocks = static_cast<std::uint8_t>((t.record.cars[i].flags >> 8) & 3u); chocks != 0) {
                t.run.train->set_car_flags(i, simulation::Train::CarFlags::chocks, chocks, true);
            }
        }
        // Not added: its cars never were.
        const auto unmade = [&] {
            for (const auto id : t.run.train->car_ids()) impl.cars.release(id);
            return false;
        };
        if (!t.run.train->place(impl.network, made.node, made.offset, made.forward, &why)) return unmade();
        for (const auto& [other_id, other] : impl.trains) {
            if (!other.run.train || !other.run.train->placed()) continue;
            if (impl.covers(*t.run.train, *other.run.train) || impl.covers(*other.run.train, *t.run.train)) {
                t.run.train->vacate();
                why = trf("occupied by train %u", static_cast<unsigned>(other_id));
                return unmade();
            }
        }
        const auto pos = net::position_of(*t.run.train);
        if (!pos) {
            t.run.train->vacate();
            why = tr("the train could not be placed");
            return unmade();
        }
        t.record.pos = *pos;
        return true;
    };
    const auto outcome = mods::spawn_train(impl.car_data, draft, impl.spawning, build);
    for (const auto& line : outcome.notes) impl.note(line);
    for (const auto car : outcome.touched) impl.car_data_changes.push_back(car);
    if (outcome.without_mods)
        impl.note(trf("a train does not build as the mods changed it before it was made (%s): it is built without their changes", outcome.refused.c_str()));
    if (!outcome.built) {
        error = outcome.error;
        return std::nullopt;
    }
    t.record.stands = true;
    t.stood_at = impl.now;
    t.placed_at = impl.now;
    // The speed limits of its category in the server's own run of it too
    // (testers 2026-12-21; before, every train it ran obeyed freight ones).
    t.run.category = speed_category_of(t.record.subtype);
    const auto id = t.record.id;
    // Its cars' loads from the start, in the record the players get.
    for (std::uint32_t car = 0; car < made.cargo.size() && car < t.record.cars.size(); ++car) {
        if (made.cargo[car].empty()) continue;
        net::WireWriter w;
        w.u32(id);
        w.u32(car);
        w.bytes(made.cargo[car]);
        t.record.cargo.push_back(w.take());
    }
    impl.weigh_cars(t);
    // And where a placement kept them going.
    for (std::size_t car = 0; impl.destinations && car < made.destinations.size() && car < t.record.cars.size(); ++car)
        impl.destinations->restore(t.record.cars[car].lasting, made.destinations[car]);
    const auto bytes = train_packages(t.record);
    impl.train_id_taken(id);
    impl.trains.emplace(id, std::move(t));
    for (auto& [_, user] : impl.users) {
        if (user.playing && user.connection) transport_.send(user.connection, bytes);
    }
    impl.note(trf("train %u placed", static_cast<unsigned>(id)));
    return id;
}

GameServer::PlaceCheck GameServer::check_place(const std::uint32_t node, const double offset, const bool forward, const double length) const {
    using Why = PlaceCheck::Why;
    constexpr double by_junction = 50.0;      // m from its ends: a junction there is in its way, or it in the junction's
    constexpr double standing_apart = 50.0;   // m to a standing train
    constexpr double running_apart = 300.0;   // m to a running one, and the way it makes in a minute
    constexpr double look = 3000.0;           // m
    const auto& impl = *impl_;
    const auto* start = impl.network.node(node);
    if (!start || start->kind != formats::TrackNodeKind::vector || offset < 0.0 || offset > start->length) return {.why = Why::no_track};
    // Along the junctions as they lie, as Impl::extent.
    struct Step {
        Impl::Covered covered;
        double from{}; // m of the walk
        bool forward = true;
    };
    struct Walk {
        std::vector<Step> steps;
        std::vector<std::pair<simulation::JunctionPass, double>> junctions; // with their distance; the last may lie for another track: the walk ends there
        double length{};
        bool against = false; // it does
    };
    const auto walk = [&](std::uint32_t at, double from, bool on, const double distance) {
        Walk out;
        for (int guard = 0; guard < 1000 && out.length < distance - 1e-6; ++guard) {
            const auto* info = impl.network.node(at);
            if (!info) break;
            const double take = (std::min)(on ? info->length - from : from, distance - out.length);
            out.steps.push_back({on ? Impl::Covered{at, from, from + take} : Impl::Covered{at, from - take, from}, out.length, on});
            out.length += take;
            if (out.length >= distance - 1e-6) break;
            simulation::MoveStop stop = simulation::MoveStop::completed;
            simulation::NodeStep next;
            const bool goes_on = simulation::next_vector_node(impl.network, at, on, stop, nullptr, next);
            for (const auto& pass : next.junctions) out.junctions.emplace_back(pass, out.length);
            out.against = stop == simulation::MoveStop::junction_obstructed && !out.junctions.empty();
            if (!goes_on) break;
            at = next.node;
            on = next.forward;
            const auto* info2 = impl.network.node(at);
            from = on || !info2 ? 0.0 : info2->length;
        }
        return out;
    };
    const auto body = walk(node, offset, !forward, length);
    if (body.against) return {.why = Why::junction, .by = body.junctions.back().first.junction};
    if (body.length < length - 1e-3 || body.steps.empty()) return {.why = Why::no_track};
    const auto& tail = body.steps.back();
    const auto ahead = walk(node, offset, forward, look);
    const auto behind = walk(tail.covered.node, tail.forward ? tail.covered.high : tail.covered.low, tail.forward, look);

    // Junctions: under it and by its ends each lies for its track (else it
    // stands in the way of the track the junction lies for) and nobody has it.
    std::vector<std::uint32_t> near;
    for (const auto& [pass, _] : body.junctions) near.push_back(pass.junction);
    for (const auto* side : {&ahead, &behind})
        if (side->against && side->junctions.back().second <= by_junction) return {.why = Why::junction, .by = side->junctions.back().first.junction};
    for (const auto* side : {&ahead, &behind})
        for (const auto& [pass, at] : side->junctions)
            if (at <= by_junction) near.push_back(pass.junction);
    for (const auto junction : near) {
        const auto* state = impl.network.junction(junction);
        if (const auto held = impl.holder(junction)) return {.why = Why::route, .by = Impl::route_train(*held, impl.routes.at(*held))};
        if (const auto* releasing = impl.release_lock(junction, 0, std::nullopt)) return {.why = Why::route, .by = releasing->train};
        if (impl.locked.contains(junction) || (state && (state->occupied || !state->reservations.empty()))) return {.why = Why::junction, .by = junction};
    }

    // The other trains: on its track, near it, running at it or after it.
    std::vector<Impl::Covered> covered;
    for (const auto& s : body.steps) covered.push_back(s.covered);
    const auto shared = [](const std::vector<Impl::Covered>& a, const Impl::Covered& b) {
        return std::any_of(a.begin(), a.end(), [&](const Impl::Covered& c) { return c.node == b.node && c.high >= b.low && c.low <= b.high; });
    };
    for (const auto& [id, t] : impl.trains) {
        if (!t.run.train || !t.run.train->placed()) continue;
        const auto extent = impl.extent(*t.run.train);
        if (std::any_of(extent.begin(), extent.end(), [&](const Impl::Covered& c) { return shared(covered, c); })) return {.why = Why::train, .by = id};
        const bool here = t.by_server || t.traffic_driven() || t.loose_here;
        const double speed = here ? std::abs(t.run.train->speed()) : t.record.pos ? std::abs(static_cast<double>(t.record.pos->speed)) : 0.0;
        const double apart = speed < 0.5 ? standing_apart : running_apart + speed * 60.0;
        for (const auto* side : {&ahead, &behind}) {
            for (const auto& s : side->steps) {
                if (s.from > apart) break;
                for (const auto& c : extent) {
                    if (c.node != s.covered.node || c.high < s.covered.low || c.low > s.covered.high) continue;
                    const double at = s.from + (std::max)(0.0, s.forward ? c.low - s.covered.low : s.covered.high - c.high);
                    if (at <= apart) return {.why = Why::train, .by = id};
                }
            }
        }
    }

    // The routes: what of each is still ahead of its train's tail.
    const auto on_way = [&](const std::uint32_t tid, const Impl::HeldRoute& route, const double until) {
        double from = 0.0;
        if (const auto* t = impl.train(Impl::route_train(tid, route)); t && t->run.train && t->run.train->placed()) {
            const auto end = route.rear_first ? t->run.train->front_end() : t->run.train->rear_end();
            if (end)
                if (const auto at = route.leg.locate(end->node(), end->offset())) from = *at;
        }
        return impl.covers(covered, route.leg, from, until);
    };
    for (const auto& [tid, route] : impl.routes)
        if (on_way(tid, route, route.leg.length())) return {.why = Why::route, .by = Impl::route_train(tid, route)};
    for (const auto& r : impl.releasing)
        if (on_way(r.train, r.route, Impl::releasing_end(r))) return {.why = Why::route, .by = r.train};
    if (impl.route_system) {
        std::vector<RouteSystem::Stretch> stretches;
        for (const auto& s : body.steps) stretches.push_back({s.covered.node, s.covered.low, s.covered.high, !s.forward});
        if (impl.route_system->track_taken(stretches)) return {.why = Why::route};
    }
    return {};
}

void GameServer::set_spawning(std::function<void(TrainDraft&)> ask) {
    impl_->spawning = std::move(ask);
}

bool GameServer::assign(const std::uint32_t train, const std::string_view nick, std::string& error) {
    auto& impl = *impl_;
    auto* t = impl.train(train);
    if (!t) {
        error = trf("no train %u", static_cast<unsigned>(train));
        return false;
    }
    auto* user = impl.user_named(net::from_utf8(nick));
    if (!user) {
        error = trf("no player %s (they get a train once they have logged in)", std::string(nick).c_str());
        return false;
    }
    // The server runs the trains it gives out (ServerOptions::
    // server_runs_trains), or runs this one: an openRTS player is its
    // engineer, at its controls (its physics and DLLs stay here).
    if (!t->by_server && options_.server_runs_trains && !t->run_choice && !t->owner && user->openrts) {
        std::string why;
        if (!run_by_server(train, true, why, false)) impl.note(trf("train %u: run by the player's client (%s)", static_cast<unsigned>(train), why.c_str()));
    }
    if (t->by_server) {
        if (!user->openrts) {
            error = tr("a train the server runs is driven from openRTS");
            return false;
        }
        // Already at its controls: nothing to do (given again, he was taken
        // out of the cab and put back each time).
        if (user->helping == train && user->helping_owner == 0) {
            impl.note(trf("train %u (run by the server): %s is at its controls already", static_cast<unsigned>(train), std::string(nick).c_str()));
            return true;
        }
        give_shares_up(*user);
        end_helping(*user, net::HelperState::ended);
        // An owner of it (openrts_feature_owners), in its first engine's cab.
        if (user->owners() && !t->owner_entry(user->id)) t->owners.push_back({.user = user->id});
        // Driven now: a PLAYER train, as one its player's openRTS runs
        // (2026-12-12: taken away and given again, it stayed STATIC on
        // every screen while its player drove it).
        if (t->record.kind != kind_player) {
            t->record.kind = kind_player;
            t->release_by = -1.0;
            const auto info = info_package(t->record, t->number);
            for (auto& [_, other] : impl.users)
                if (other.playing && other.connection) transport_.send(other.connection, info);
        }
        start_helping(*user, train);
        impl.note(trf("train %u (run by the server) given to %s", static_cast<unsigned>(train), std::string(nick).c_str()));
        return true;
    }
    // He runs it now: no more one of its other owners, nor of another's.
    give_shares_up(*user);
    end_helping(*user, net::HelperState::ended);
    if (t->owner && t->owner != user->id) {
        if (const auto old = impl.users.find(t->owner); old != impl.users.end() && old->second.connection) {
            transport_.send(old->second.connection, assign_package(train, false, t->number, t->record.subtype, t->record.kind));
        }
    }
    t->owner = user->id;
    t->release_by = -1.0;
    const bool kind_changed = t->record.kind != kind_player;
    t->record.kind = kind_player;
    if (user->connection) transport_.send(user->connection, assign_package(train, true, t->number, t->record.subtype, kind_player));
    if (user->connection && user->openrts && !t->own_state.empty()) {
        for (const auto& part : net::encode_train_state(train, t->own_state))
            transport_.send(user->connection, framed(P(Package::openrts_train_state), part));
    }
    if (kind_changed) {
        const auto info = info_package(t->record, t->number);
        for (auto& [uid, other] : impl.users) {
            if (uid != user->id && other.playing && other.connection) transport_.send(other.connection, info);
        }
    }
    impl.note(trf("train %u assigned to %s", static_cast<unsigned>(train), std::string(nick).c_str()));
    return true;
}

void GameServer::give_when_back(const std::uint32_t train, std::u16string nick) {
    auto& impl = *impl_;
    auto* t = impl.train(train);
    if (!t || nick.empty()) return;
    // Logged in now: his at once.
    if (const auto* user = impl.user_named(nick)) {
        std::string error;
        if (assign(train, utf8(nick), error)) return;
    }
    t->waiting_owner = std::move(nick);
}

void GameServer::set_train_state(const std::uint32_t train, net::Bytes state) {
    if (auto* t = impl_->train(train)) t->own_state = std::move(state);
}

std::vector<net::Bytes> GameServer::train_cargo(const std::uint32_t train) const {
    std::vector<net::Bytes> out;
    const auto* t = impl_->train(train);
    if (!t) return out;
    out.resize(t->record.cars.size());
    for (const auto& body : t->record.cargo) {
        net::WireReader r(body);
        const auto tid = r.u32();
        const auto car = r.u32();
        if (!r.ok() || tid != train || car >= out.size() || body.size() <= 8) continue;
        out[car].assign(body.begin() + 8, body.end());
    }
    return out;
}

void GameServer::set_train_cargo(const std::uint32_t train, const std::vector<net::Bytes>& cargo) {
    auto& impl = *impl_;
    auto* t = impl.train(train);
    if (!t) return;
    for (std::uint32_t car = 0; car < cargo.size() && car < t->record.cars.size(); ++car) {
        if (cargo[car].empty()) continue;
        net::WireWriter w;
        w.u32(train);
        w.u32(car);
        w.bytes(cargo[car]);
        auto body = w.take();
        std::erase_if(t->record.cargo, [&](const net::Bytes& b) {
            net::WireReader k(b);
            return k.u32() == train && k.u32() == car;
        });
        const auto bytes = framed(P(Package::car_cargo), body);
        t->record.cargo.push_back(std::move(body));
        impl.weigh_car(*t, car);
        for (auto& [_, user] : impl.users) {
            if (user.playing && user.connection) transport_.send(user.connection, bytes);
        }
    }
}

void GameServer::ask_fresh_state(const std::uint32_t train) {
    auto& impl = *impl_;
    const auto* t = impl.train(train);
    if (!t || !t->owner || t->by_server) return;
    const auto u = impl.users.find(t->owner);
    if (u == impl.users.end() || !u->second.connection || !u->second.openrts) return;
    transport_.send(u->second.connection, package(P(Package::openrts_state_ask), [&](net::WireWriter& w) { w.u32(train); }));
}

bool GameServer::ask_train_state(const std::uint32_t train, std::string note) {
    auto& impl = *impl_;
    auto* t = impl.train(train);
    if (!t || !t->owner || t->by_server) return false;
    const auto u = impl.users.find(t->owner);
    if (u == impl.users.end() || !u->second.connection || !u->second.openrts) return false;
    const auto bytes = package(P(Package::openrts_state_ask), [&](net::WireWriter& w) { w.u32(train); });
    transport_.send(u->second.connection, bytes);
    impl.state_asks[train] = {.at = impl.now, .states = t->own_states, .note = std::move(note)};
    return true;
}

std::vector<std::pair<std::uint32_t, std::string>> GameServer::take_state_answers(const double seconds) {
    auto& impl = *impl_;
    std::vector<std::pair<std::uint32_t, std::string>> out;
    for (auto it = impl.state_asks.begin(); it != impl.state_asks.end();) {
        const auto* t = impl.train(it->first);
        if (!t || t->own_states != it->second.states || impl.now - it->second.at >= seconds) {
            out.emplace_back(it->first, std::move(it->second.note));
            it = impl.state_asks.erase(it);
        } else {
            ++it;
        }
    }
    return out;
}

bool GameServer::state_asked(const std::uint32_t train) const { return impl_->state_asks.contains(train); }

void GameServer::tell_consoles(const std::string& text) {
    const auto bytes = package(P(Package::console_reply), [&](net::WireWriter& w) { w.text_u32(net::from_utf8(text)); });
    for (auto& [_, user] : impl_->users) {
        if (user.dispatches() && user.connection) transport_.send(user.connection, bytes);
    }
}

bool GameServer::unassign(const std::uint32_t train, std::string& error) {
    auto& impl = *impl_;
    auto* t = impl.train(train);
    if (!t) {
        error = trf("no train %u", static_cast<unsigned>(train));
        return false;
    }
    if (t->owner) {
        if (const auto old = impl.users.find(t->owner); old != impl.users.end() && old->second.connection) {
            transport_.send(old->second.connection, assign_package(train, false, t->number, t->record.subtype, t->record.kind));
        }
    }
    t->owner = 0;
    // Nobody drives it: it stands as a STATIC train.
    t->record.kind = kind_static;
    t->record.stands = true;
    if (t->stood_at < 0.0) t->stood_at = impl.now;
    const auto info = info_package(t->record, t->number);
    for (auto& [_, user] : impl.users) {
        if (user.playing && user.connection) transport_.send(user.connection, info);
    }
    return true;
}

void GameServer::set_signal_namer(std::function<std::string(std::uint32_t)> namer) { impl_->signal_namer = std::move(namer); }

bool GameServer::set_head(const std::uint32_t train, const std::optional<bool> head_at_rear, std::string& error) {
    auto* t = impl_->train(train);
    if (!t) {
        error = trf("no train %u", static_cast<unsigned>(train));
        return false;
    }
    t->head_set = head_at_rear;
    impl_->note(!head_at_rear  ? trf("train %u's head: as its driver's cab says", static_cast<unsigned>(train))
                : *head_at_rear ? trf("train %u's head: at its last car (the dispatcher's)", static_cast<unsigned>(train))
                                : trf("train %u's head: at its first car (the dispatcher's)", static_cast<unsigned>(train)));
    return true;
}

bool GameServer::set_way(const std::uint32_t train, const std::optional<bool> backing, std::string& error) {
    auto* t = impl_->train(train);
    if (!t) {
        error = trf("no train %u", static_cast<unsigned>(train));
        return false;
    }
    t->backing_set = backing;
    impl_->note(!backing  ? trf("train %u's way standing: head first", static_cast<unsigned>(train))
                : *backing ? trf("train %u's way standing: backing, away from its head (the dispatcher's)", static_cast<unsigned>(train))
                           : trf("train %u's way standing: head first (the dispatcher's)", static_cast<unsigned>(train)));
    return true;
}

// ---- TRAFFIC trains the server drives (docs/server.md, "Traffic") ----------------------

namespace {

// Its speeds: as the consoles set them, else its own (its engines' lowest
// MaxVelocity, openRTS's rates; default_traffic_settings).
simulation::TrafficSettings traffic_settings_of(const simulation::Train& train, const float route_limit, const float top, const float acceleration,
                                                const float deceleration) {
    auto settings = simulation::default_traffic_settings(train, route_limit);
    if (top > 0.0f) settings.max_speed = top;
    if (acceleration > 0.0f) settings.acceleration = acceleration;
    if (deceleration > 0.0f) settings.deceleration = deceleration;
    return settings;
}

} // namespace

void GameServer::drive_traffic() {
    auto& impl = *impl_;
    for (auto& [id, t] : impl.trains) {
        const bool wanted = t.record.kind == kind_traffic && t.owner == 0 && !t.by_server && t.run.train && t.run.train->placed();
        if (!wanted) {
            if (!t.traffic_driven()) continue;
            // Another kind, a player's, the server's to run, or off the
            // track: it stands where it is, one body no more.
            t.run.line.reset();
            t.run.traffic.reset();
            t.run.role = simulation::TrainRole::standing;
            if (t.run.train) {
                t.run.train->set_kinematic(false);
                const bool was_moving = std::abs(t.run.train->speed()) > 0.01;
                t.run.train->add_velocity(-static_cast<float>(t.run.train->speed()));
                if (was_moving && t.run.train->placed()) {
                    if (const auto pos = net::position_of(*t.run.train)) t.record.pos = *pos;
                    t.record.stands = true;
                    t.stood_at = impl.now;
                    // As every stop, its motion's last word first
                    // (2026-12-26): openRTS draws the train on by the
                    // motion for 2 s and leaves the place below, and nobody
                    // tells a standing train's place again when it is
                    // nobody's now.
                    if (options_.fast_positions && t.record.pos) {
                        net::OpenrtsMotion m;
                        m.train = id;
                        // A millisecond after what it may have sent in this
                        // step of the game's clock: the same time again
                        // would be left as a repeat.
                        m.sent_ms = static_cast<std::uint32_t>(static_cast<std::uint64_t>(std::llround(impl.run_clock * 1000.0) + 1) & 0xFFFFFFFFull);
                        m.node = t.record.pos->node;
                        m.offset = t.record.pos->offset;
                        m.direction = t.record.pos->direction;
                        m.server_us = steady_us();
                        const auto stop = framed(P(Package::openrts_train_motion), net::encode_openrts_motion(m));
                        for (auto& [_, user] : impl.users)
                            if (user.playing && user.connection && user.openrts) transport_.send(user.connection, stop);
                    }
                    const auto bytes = pos_package(t.record);
                    for (auto& [_, user] : impl.users)
                        if (user.playing && user.connection) transport_.send(user.connection, bytes);
                }
            }
            impl.note(trf("train %u: not driven by the server any more", static_cast<unsigned>(id)));
            continue;
        }
        if (!t.traffic_driven()) {
            impl.make_run_world();
            t.run.train->set_asleep(false);
            t.run.train->set_kinematic(true);
            t.run.role = simulation::TrainRole::ai;
            t.run.traffic = std::make_unique<simulation::TrafficDriver>(traffic_settings_of(
                *t.run.train, impl.limits->route_limit(), t.traffic_top, t.traffic_acceleration, t.traffic_deceleration));
            t.run.line.emplace();
            impl.note(trf("train %u (TRAFFIC): driven by the server, %s", static_cast<unsigned>(id),
                          t.traffic_going() ? tr("going") : tr("standing till it is told to go")));
        }
        auto& line = *t.run.line;
        line.go = t.traffic_going();
        line.rear_first = t.next_rear_first();
        line.end = impl.route_end_ahead(id, t, line.rear_first);
        line.exits = impl.exits;
        line.pushes = t.hump_even;
        line.most = t.hump_most && (*t.hump_most <= 0.0f || t.traffic_top <= 0.0f) ? t.hump_most : std::nullopt;
        line.gently = t.hump_most && *t.hump_most > 0.0f && t.traffic_acceleration <= 0.0f && t.traffic_deceleration <= 0.0f;
        t.run.tuning.couple = t.traffic_couples();
    }
}

void GameServer::tell_traffic_flag(const std::uint32_t train, const std::uint16_t package_id, const std::uint8_t value, const std::uint32_t except) {
    auto& impl = *impl_;
    const auto bytes = package(package_id, [&](net::WireWriter& w) {
        w.u32(train);
        w.u8(value);
    });
    for (auto& [uid, user] : impl.users)
        if (uid != except && user.dispatches() && user.connection) transport_.send(user.connection, bytes);
}

bool GameServer::traffic_go(const std::uint32_t train, const bool go, std::string& error) {
    auto& impl = *impl_;
    auto* t = impl.train(train);
    if (!t) {
        error = trf("no train %u", static_cast<unsigned>(train));
        return false;
    }
    if (t->record.kind != kind_traffic) {
        error = trf("train %u is not TRAFFIC", static_cast<unsigned>(train));
        return false;
    }
    if (go) t->traffic_flags |= 0x02u;
    else t->traffic_flags &= static_cast<std::uint8_t>(~0x02u);
    tell_traffic_flag(train, P(Package::train_go), go ? 1 : 0, 0);
    impl.note(go ? trf("train %u (TRAFFIC): goes", static_cast<unsigned>(train)) : trf("train %u (TRAFFIC): stops", static_cast<unsigned>(train)));
    return true;
}

bool GameServer::traffic_turn(const std::uint32_t train, std::string& error) {
    auto& impl = *impl_;
    auto* t = impl.train(train);
    if (!t) {
        error = trf("no train %u", static_cast<unsigned>(train));
        return false;
    }
    if (t->record.kind != kind_traffic) {
        error = trf("train %u is not TRAFFIC", static_cast<unsigned>(train));
        return false;
    }
    // The other way next: its way set so (with its head known, away from
    // it or towards it).
    const bool rear = !t->next_rear_first();
    const auto head = t->head_at_rear();
    t->backing_set = head ? rear != *head : rear;
    t->traffic_flags ^= 0x04u;
    tell_traffic_flag(train, P(Package::train_reverse), static_cast<std::uint8_t>((t->traffic_flags & 0x04u) ? 1 : 0), 0);
    impl.note(rear ? trf("train %u (TRAFFIC): goes rear first now", static_cast<unsigned>(train))
                   : trf("train %u (TRAFFIC): goes front first now", static_cast<unsigned>(train)));
    return true;
}

bool GameServer::traffic_speed(const std::uint32_t train, const float top_speed, const float acceleration, const float deceleration,
                               std::string& error) {
    auto& impl = *impl_;
    auto* t = impl.train(train);
    if (!t) {
        error = trf("no train %u", static_cast<unsigned>(train));
        return false;
    }
    if (!(top_speed >= 0.0f) || !(acceleration >= 0.0f) || !(deceleration >= 0.0f) || top_speed > 150.0f || acceleration > 5.0f || deceleration > 5.0f) {
        error = tr("the speed is 0..540 km/h, the rates 0..5 m/s2 (0: its own)");
        return false;
    }
    t->traffic_top = top_speed;
    t->traffic_acceleration = acceleration;
    t->traffic_deceleration = deceleration;
    if (top_speed > 0.0f) t->record.top_speed = top_speed;
    if (acceleration > 0.0f) t->record.value_84 = acceleration;
    if (deceleration > 0.0f) t->record.value_88 = deceleration;
    if (t->run.traffic && t->run.train) {
        impl.make_run_world();
        t->run.traffic->settings() = traffic_settings_of(*t->run.train, impl.limits->route_limit(), top_speed, acceleration, deceleration);
    }
    // To the players and the consoles, as RTS's server sends the console's.
    const auto bytes = package(P(Package::train_speed), [&](net::WireWriter& w) {
        w.u32(train);
        w.f32(0.0f);
        w.f32(t->record.top_speed);
        w.f32(t->record.value_84);
        w.f32(t->record.value_88);
    });
    for (auto& [_, user] : impl.users)
        if ((user.playing || user.dispatches()) && user.connection) transport_.send(user.connection, bytes);
    impl.note(top_speed > 0.0f ? trf("train %u: top speed %.0f km/h, speeding up %.2f, slowing down %.2f m/s2 (0: its own)",
                                     static_cast<unsigned>(train), top_speed * 3.6, acceleration, deceleration)
                               : trf("train %u: its own top speed, speeding up %.2f, slowing down %.2f m/s2 (0: its own)",
                                     static_cast<unsigned>(train), acceleration, deceleration));
    return true;
}

void GameServer::hump_speed(const std::uint32_t train, const std::optional<float> most, const bool even) {
    auto* t = impl_->train(train);
    if (!t) return;
    t->hump_most = most;
    t->hump_even = even;
}

bool GameServer::traffic_couple(const std::uint32_t train, const bool allowed, std::string& error) {
    auto& impl = *impl_;
    auto* t = impl.train(train);
    if (!t) {
        error = trf("no train %u", static_cast<unsigned>(train));
        return false;
    }
    if (t->record.kind != kind_traffic) {
        error = trf("train %u is not TRAFFIC", static_cast<unsigned>(train));
        return false;
    }
    if (allowed) t->traffic_flags |= 0x40u;
    else t->traffic_flags &= static_cast<std::uint8_t>(~0x40u);
    tell_traffic_flag(train, P(Package::train_allow_coupling), allowed ? 1 : 0, 0);
    impl.note(allowed ? trf("train %u (TRAFFIC): couples to cars standing on its way", static_cast<unsigned>(train))
                      : trf("train %u (TRAFFIC): stops short of cars on its way", static_cast<unsigned>(train)));
    return true;
}

std::optional<GameServer::TrafficSummary> GameServer::traffic_of(const std::uint32_t train) const {
    const auto& impl = *impl_;
    const auto* t = impl.train(train);
    if (!t) return std::nullopt;
    TrafficSummary s{.going = t->traffic_going(), .couples = t->traffic_couples(), .driven = t->traffic_driven(), .rear_first = t->next_rear_first()};
    if (t->run.traffic) {
        const auto& settings = t->run.traffic->settings();
        s.top_speed = settings.max_speed;
        s.acceleration = settings.acceleration;
        s.deceleration = settings.deceleration;
        s.target_speed = t->run.traffic->target_speed();
    } else {
        s.top_speed = t->traffic_top;
        s.acceleration = t->traffic_acceleration;
        s.deceleration = t->traffic_deceleration;
    }
    s.own_speeds = t->traffic_top <= 0.0f && t->traffic_acceleration <= 0.0f && t->traffic_deceleration <= 0.0f;
    return s;
}

std::vector<GameServer::WaitingSummary> GameServer::waiting_routes() const {
    std::vector<WaitingSummary> out;
    for (const auto& [train, w] : impl_->waiting_routes)
        out.push_back({.train = train, .why = w.why, .leg = w.leg, .waited = (std::max)(0.0, impl_->now - w.since)});
    return out;
}

std::vector<GameServer::ReleasingSummary> GameServer::releasing_routes() const {
    std::vector<ReleasingSummary> out;
    for (const auto& r : impl_->releasing) {
        if (!impl_->train(r.train)) continue;
        ReleasingSummary s{.train = r.train, .leg = r.route.leg, .to = r.route.leg.length(), .left = (std::max)(0.0, r.left), .shunting = r.route.shunting, .quick = r.quick};
        for (const auto& [junction, _] : r.route.junctions) s.junctions.push_back(junction);
        // From the train's rear on the way (its start before it is on it).
        if (const auto* t = impl_->train(r.train); t && t->run.train && t->run.train->placed()) {
            const auto trailing = r.route.rear_first ? t->run.train->front_end() : t->run.train->rear_end();
            if (const auto at = trailing ? r.route.leg.locate(trailing->node(), trailing->offset()) : std::nullopt) s.from = *at;
        }
        // To past its last junction held (the junction's clearance); the
        // whole way when it held none (a way kept against oncoming routes).
        s.to = Impl::releasing_end(r);
        s.from = (std::min)(s.from, s.to);
        out.push_back(std::move(s));
    }
    return out;
}

std::optional<GameServer::HeadSummary> GameServer::head_of(const std::uint32_t train) const {
    const auto* t = impl_->train(train);
    if (!t) return std::nullopt;
    return HeadSummary{.train = train,
                       .head_at_rear = t->head_at_rear(),
                       .head_by_dispatcher = t->head_set.has_value(),
                       .cab_car = t->cab_car,
                       .backing_set = t->backing_set,
                       .motion = t->motion(),
                       .rear_first = t->rear_first()};
}

bool GameServer::set_kind(const std::uint32_t train, const std::uint16_t kind, std::string& error) {
    auto& impl = *impl_;
    auto* t = impl.train(train);
    if (!t) {
        error = trf("no train %u", static_cast<unsigned>(train));
        return false;
    }
    if (kind != kind_static && kind != kind_player && kind != kind_traffic && kind != kind_loose) {
        error = tr("the kind is STATIC, PLAYER, TRAFFIC or LOOSE");
        return false;
    }
    // A TRAFFIC train made another kind, or one made TRAFFIC, stands till
    // it is told to go (RTS's "Начать движение").
    if (kind != t->record.kind && t->traffic_going()) {
        t->traffic_flags &= static_cast<std::uint8_t>(~0x02u);
        tell_traffic_flag(train, P(Package::train_go), 0, 0);
    }
    if (kind == kind_static) return unassign(train, error);
    if ((kind == kind_loose || kind == kind_traffic) && t->owner && !unassign(train, error)) return false;
    // The server's run of it (its DLLs, its physics) ends: TRAFFIC is one
    // body the server drives (drive_traffic).
    if (kind == kind_traffic && t->by_server && !run_by_server(train, false, error, false)) return false;
    t->record.kind = kind;
    if (kind == kind_loose) t->record.stands = false;
    if (t->owner) {
        if (const auto owner = impl.users.find(t->owner); owner != impl.users.end() && owner->second.connection)
            transport_.send(owner->second.connection, assign_package(train, true, t->number, t->record.subtype, t->record.kind));
    }
    const auto info = info_package(t->record, t->number);
    for (auto& [_, user] : impl.users) {
        if (user.playing && user.connection) transport_.send(user.connection, info);
    }
    impl.note(trf("train %u is %s now", static_cast<unsigned>(train), kind == kind_player ? "PLAYER" : kind == kind_traffic ? "TRAFFIC" : "LOOSE"));
    return true;
}

std::optional<std::uint16_t> category_by_number(const std::uint32_t number) noexcept {
    if (number >= 2001 && number <= 2998) return std::uint16_t{2};
    if ((number >= 301 && number <= 698) || (number >= 6001 && number <= 6998)) return std::uint16_t{1};
    return std::nullopt;
}

bool GameServer::set_category(const std::uint32_t train, const std::optional<std::uint16_t> subtype, std::string& error) {
    auto& impl = *impl_;
    auto* t = impl.train(train);
    if (!t) {
        error = trf("no train %u", static_cast<unsigned>(train));
        return false;
    }
    if (subtype && *subtype > 2) {
        error = tr("the category is passenger, freight or other");
        return false;
    }
    if (!subtype) {
        t->category_by_hand = false;
        recategorise(train);
        impl.note(trf("train %u: category by its number and cars: %s", static_cast<unsigned>(train), category_name(t->record.subtype)));
        impl.next_console = 0.0;
        return true;
    }
    t->category_by_hand = true;
    t->record.subtype = *subtype;
    t->run.category = speed_category_of(*subtype);
    // Its owner's record and everyone's (as set_kind): the clients' speed
    // limits take it from 0x4607 as from the train's making.
    if (t->owner) {
        if (const auto owner = impl.users.find(t->owner); owner != impl.users.end() && owner->second.connection)
            transport_.send(owner->second.connection, assign_package(train, true, t->number, t->record.subtype, t->record.kind));
    }
    const auto info = info_package(t->record, t->number);
    for (auto& [_, user] : impl.users)
        if (user.playing && user.connection) transport_.send(user.connection, info);
    impl.note(trf("train %u: category %s (set by hand)", static_cast<unsigned>(train), category_name(*subtype)));
    impl.next_console = 0.0;
    return true;
}

void GameServer::recategorise(const std::uint32_t train, const bool tell) {
    auto& impl = *impl_;
    auto* t = impl.train(train);
    if (!t || t->category_by_hand) return;
    auto subtype = t->record.subtype;
    if (const auto by_number = category_by_number(t->number)) {
        subtype = *by_number;
    } else if (t->run.train && t->run.train->cars().size() == t->record.cars.size()) {
        // By its cars as the server's copy has them (a copy of other cars:
        // the category stays).
        bool passenger = false, freight = false;
        for (const auto& car : t->run.train->cars()) {
            if (!car.definition) continue;
            passenger = passenger || formats::carries_passengers(*car.definition);
            freight = freight || car.definition->kind == formats::WagonKind::freight;
        }
        subtype = category_by_cars(passenger, freight);
    }
    t->run.category = speed_category_of(subtype);
    if (subtype == t->record.subtype) return;
    t->record.subtype = subtype;
    if (tell) {
        const auto info = info_package(t->record, t->number);
        for (auto& [_, user] : impl.users)
            if (user.playing && user.connection) transport_.send(user.connection, info);
    }
    impl.note(trf("train %u: category %s now (by its number and cars)", static_cast<unsigned>(train), category_name(subtype)));
    impl.next_console = 0.0;
}

bool GameServer::reset_state(const std::uint32_t train, const std::uint8_t state, std::string& error) {
    auto& impl = *impl_;
    auto* t = impl.train(train);
    if (!t) {
        error = trf("no train %u", static_cast<unsigned>(train));
        return false;
    }
    if (state > 2) {
        error = tr("the state is cold, on or running");
        return false;
    }
    if (t->owner) {
        const auto owner = impl.users.find(t->owner);
        error = trf("train %u is %s's: take it back first", static_cast<unsigned>(train),
                    owner != impl.users.end() ? utf8(owner->second.nick).c_str() : "?");
        return false;
    }
    // What was kept of it goes: its next driver's openRTS (or the server's
    // run) starts it anew in the state chosen, as a train just put down.
    t->own_state.clear();
    impl.state_parts.erase(train);
    t->record.state = state;
    t->stood_at = impl.now; // it grows cold again from now (rts_server.exe's timers)
    const auto info = info_package(t->record, t->number);
    for (auto& [_, user] : impl.users)
        if (user.playing && user.connection) transport_.send(user.connection, info);
    static constexpr const char* states[] = {"cold, everything off", "switched on, standing", "running"};
    impl.note(trf("train %u: its kept state dropped; its next driver gets it %s", static_cast<unsigned>(train), tr(states[state])));
    impl.next_console = 0.0;
    return true;
}

std::vector<simulation::CarId> GameServer::car_ids(const std::uint32_t train) const {
    const auto it = impl_->trains.find(train);
    if (it == impl_->trains.end() || !it->second.run.train) return {};
    return it->second.run.train->car_ids();
}

std::vector<std::uint64_t> GameServer::car_numbers(const std::uint32_t train) const {
    std::vector<std::uint64_t> out;
    const auto it = impl_->trains.find(train);
    if (it == impl_->trains.end() || !it->second.run.train || it->second.run.train->cars().size() != it->second.record.cars.size()) return out;
    for (const auto& car : it->second.record.cars) out.push_back(car.lasting);
    return out;
}

void GameServer::keep_car_numbers(const std::uint64_t highest) { impl_->car_numbers.seen(static_cast<net::v2::CarId>(highest)); }

std::vector<const formats::WagonDefinition*> GameServer::car_definitions(const std::uint32_t train) const {
    std::vector<const formats::WagonDefinition*> out;
    const auto it = impl_->trains.find(train);
    if (it == impl_->trains.end() || !it->second.run.train) return out;
    // The files', whatever lies on the cars (Impl::laden).
    const auto& cars = it->second.run.train->cars();
    for (std::size_t i = 0; i < cars.size(); ++i)
        out.push_back(i < it->second.record.cars.size() ? impl_->file_definition(it->second.record.cars[i].lasting, cars[i].definition) : cars[i].definition);
    return out;
}

namespace {

// Why a car's value was not read or set, for the journal and the mods.
using mods::car_data_refusal; // the same words as single player's (mods/train_spawn.hpp)

} // namespace

std::optional<core::json5::Value> GameServer::car_data(const std::uint32_t train, const std::uint64_t car, const std::string_view path,
                                                       std::string& error) const {
    const auto* t = impl_->train(train);
    if (!t || !t->run.train) return std::nullopt;
    const auto& cars = t->run.train->cars();
    for (std::size_t i = 0; i < cars.size() && i < t->record.cars.size(); ++i) {
        if (t->record.cars[i].lasting != car || !cars[i].definition) continue;
        simulation::CarDataResult result;
        auto value = simulation::CarDataStore::get(*impl_->file_definition(car, cars[i].definition), path, result);
        if (!value) error = car_data_refusal(result, path);
        return value;
    }
    return std::nullopt;
}

bool GameServer::set_car_data(const std::uint32_t train, const std::uint64_t car, const std::string_view path, const core::json5::Value& value,
                              std::string& error, const std::string_view by) {
    auto& impl = *impl_;
    auto* t = impl.train(train);
    if (!t || !t->run.train) {
        error = trf("train %u is gone", static_cast<unsigned>(train));
        return false;
    }
    const auto& cars = t->run.train->cars();
    for (std::size_t i = 0; i < cars.size() && i < t->record.cars.size(); ++i) {
        if (t->record.cars[i].lasting != car) continue;
        if (!cars[i].definition) break;
        const auto result = impl.car_data.set(car, *impl.file_definition(car, cars[i].definition), path, value, by);
        if (!result.ok()) {
            error = car_data_refusal(result, path);
            return false;
        }
        // The car reads its own copy from its next step on.
        t->run.train->set_car_definition(i, impl.car_data.definition(car));
        impl.weigh_car(*t, i, true);
        impl.car_data_changes.push_back(car);
        return true;
    }
    error = trf("car %llu is not in train %u", static_cast<unsigned long long>(car), static_cast<unsigned>(train));
    return false;
}

bool GameServer::reset_car_data(const std::uint32_t train, const std::uint64_t car, const std::string_view path, std::string& error) {
    auto& impl = *impl_;
    auto* t = impl.train(train);
    if (!t || !t->run.train) {
        error = trf("train %u is gone", static_cast<unsigned>(train));
        return false;
    }
    if (!impl.car_data.reset(car, path)) return false;
    for (std::size_t i = 0; i < t->record.cars.size(); ++i)
        if (t->record.cars[i].lasting == car) impl.weigh_car(*t, i, true);
    impl.car_data_changes.push_back(car);
    return true;
}

std::string GameServer::car_data_set(const std::uint64_t car) const {
    return core::json5::write(impl_->car_data.fields(car));
}

std::string GameServer::car_data_by(const std::uint64_t car) const {
    return core::json5::write(impl_->car_data.sources(car));
}

std::vector<std::uint64_t> GameServer::take_car_data_changes() {
    auto out = std::move(impl_->car_data_changes);
    impl_->car_data_changes.clear();
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

std::optional<GameServer::CarLooks> GameServer::car_looks(const std::uint32_t train, const std::uint64_t car) const {
    const auto it = impl_->trains.find(train);
    if (it == impl_->trains.end()) return std::nullopt;
    const auto& t = it->second;
    std::size_t k = 0;
    while (k < t.record.cars.size() && t.record.cars[k].lasting != car) ++k;
    if (k == t.record.cars.size()) return std::nullopt;
    CarLooks out;
    const auto kept = impl_->car_kept.find(car);
    if (kept == impl_->car_kept.end()) return out;
    if (kept->second.doors) {
        out.doors_known = true;
        out.sides_open = *kept->second.doors;
    }
    if (!kept->second.state.empty()) {
        if (const auto look = net::decode_car_state(kept->second.state)) {
            out.pantographs_known = true;
            out.pantographs = look->pantographs;
        }
    }
    for (const auto& [number, bytes] : kept->second.lights) {
        if (const auto light = net::decode_car_light(bytes)) out.lights.emplace_back(light->light, light->lit);
    }
    return out;
}

const simulation::CarRegistry& GameServer::car_registry() const noexcept {
    return impl_->cars;
}

const IndustryStats& GameServer::industry() const noexcept { return impl_->industry; }

IndustryStats& GameServer::industry() noexcept { return impl_->industry; }

std::vector<std::vector<IndustryStats::Load>> GameServer::car_loads(const std::uint32_t train) const {
    std::vector<std::vector<IndustryStats::Load>> out;
    const auto* t = impl_->train(train);
    if (!t) return out;
    out.reserve(t->record.cars.size());
    for (std::uint32_t car = 0; car < t->record.cars.size(); ++car) out.push_back(impl_->kept_loads(*t, train, car));
    return out;
}

void GameServer::set_industries(std::shared_ptr<const industry::RouteIndustries> route) {
    impl_->industries = std::move(route);
    impl_->destinations.reset();
    if (impl_->industries && !impl_->industries->industries.empty()) impl_->make_destinations();
}

bool GameServer::has_industries() const noexcept { return impl_->destinations && !impl_->destinations->cars().industries().empty(); }

bool GameServer::has_destinations() const noexcept { return impl_->destinations && !impl_->destinations->cars().industries().all().empty(); }

void GameServer::set_exits(const std::vector<industry::Exit>& exits, std::vector<simulation::TrafficExit> ways,
                           const std::optional<std::pair<std::string, std::string>>& renamed) {
    auto& impl = *impl_;
    impl.exits = std::move(ways);
    if (!impl.destinations && exits.empty()) return;
    if (!impl.destinations) impl.make_destinations();
    impl.destinations->set_exits(impl.network, exits, renamed);
}

std::vector<std::pair<std::uint32_t, std::size_t>> GameServer::trains_at_exits() const {
    std::vector<std::pair<std::uint32_t, std::size_t>> out;
    const auto& impl = *impl_;
    if (impl.exits.empty()) return out;
    constexpr double at_the_end = 1.5; // m short of it: the track may end there
    for (const auto& [id, t] : impl.trains) {
        if (!t.traffic_driven() || !t.traffic_going() || !t.run.train || !t.run.train->placed()) continue;
        const bool rear_first = t.next_rear_first();
        const auto lead = rear_first ? t.run.train->rear_end() : t.run.train->front_end();
        if (!lead) continue;
        // From just ahead of its leading end back along the train.
        auto node = lead->node();
        bool out_forward = rear_first ? !lead->forward() : lead->forward(); // the way it goes along the node
        double from = lead->offset() + (out_forward ? at_the_end : -at_the_end);
        double left = at_the_end + t.run.train->length();
        std::optional<std::size_t> found;
        for (int nodes = 0; left > 0.0 && nodes < 64 && !found; ++nodes) {
            const auto* info = impl.network.node(node);
            if (!info) break;
            for (std::size_t i = 0; i < impl.exits.size() && !found; ++i) {
                const auto& exit = impl.exits[i];
                if (exit.node != node || exit.forward != out_forward) continue;
                const double behind = out_forward ? from - exit.offset : exit.offset - from;
                if (behind >= 0.0 && behind <= left) found = i;
            }
            left -= (std::max)(0.0, out_forward ? from : info->length - from);
            simulation::MoveStop stop = simulation::MoveStop::completed;
            const auto next = simulation::next_vector_node(impl.network, node, !out_forward, stop);
            if (!next) break;
            node = next->node;
            out_forward = !next->forward;
            const auto* arrived = impl.network.node(node);
            from = out_forward && arrived ? arrived->length : 0.0;
        }
        if (found) out.emplace_back(id, *found);
    }
    return out;
}

void GameServer::set_random_destinations(const bool on) {
    impl_->random_destinations = on;
    impl_->choose_at_random();
}

bool GameServer::random_destinations() const noexcept { return impl_->random_destinations; }

void GameServer::tend_destinations() {
    auto& impl = *impl_;
    if (!impl.destinations) return;
    std::vector<CarDestinations::Train> trains;
    trains.reserve(impl.trains.size());
    for (const auto& [tid, t] : impl.trains) trains.push_back(Impl::destination_train(tid, t));
    impl.destinations->look(trains);
    auto changes = impl.destinations->changes();
    if (impl.destinations->take_places_changed()) changes = impl.destinations->whole();
    if (!changes) return;
    const auto body = net::v2::encode(*changes);
    for (const auto& [_, user] : impl.users) {
        if (user.v2 && user.connection && user.playing && user.revision >= net::v2::car_destinations_revision)
            transport_.send_message(user.connection, static_cast<std::uint32_t>(net::v2::MessageType::car_destinations), body);
    }
}

void GameServer::set_stores(std::shared_ptr<const std::vector<industry::Store>> stores) {
    impl_->stores = industry::StoreStocks(std::move(stores));
    impl_->stores_told.assign(impl_->stores.stores().size(), 0xFFFFFFFFu);
    impl_->works_stores.clear();
}

const industry::StoreStocks& GameServer::stores() const noexcept { return impl_->stores; }

bool GameServer::read_stores(const std::string_view text, std::string& error) { return impl_->stores.read(text, error); }

void GameServer::set_store(const std::size_t store, const double share) { impl_->stores.set(store, share); }

void GameServer::tend_stores(const double seconds) {
    auto& impl = *impl_;
    impl.stores.run(seconds);
    impl.works_stores = impl.works.fill(impl.stores);
    // What is seen of it: half a hundredth, or its very end.
    net::v2::Stores changed;
    for (std::size_t i = 0; i < impl.stores_told.size(); ++i) {
        const auto now = impl.store_now(i);
        const auto told = impl.stores_told[i];
        const auto difference = now.share > told ? now.share - told : told - now.share;
        if (difference < 5 && (difference == 0 || (now.share != 0 && now.share != 1000))) continue;
        impl.stores_told[i] = now.share;
        changed.stores.push_back(now);
    }
    if (changed.stores.empty()) return;
    const auto body = net::v2::encode(changed);
    for (const auto& [_, user] : impl.users) {
        if (user.v2 && user.connection && user.playing && user.revision >= net::v2::stores_revision)
            transport_.send_message(user.connection, static_cast<std::uint32_t>(net::v2::MessageType::stores), body);
    }
}

bool GameServer::store_of_works(const std::size_t store) const noexcept { return store < impl_->works_stores.size() && impl_->works_stores[store]; }

void GameServer::set_works(industry::WorksStocks works) {
    auto& impl = *impl_;
    if (works.empty() && impl.works.empty()) return;
    std::string error;
    if (!impl.works.empty()) (void)works.read(impl.works.text(), error);
    impl.works = std::move(works);
    if (impl.destinations) impl.destinations->set_works(impl.works.works());
    impl.works_told.clear();
    impl.works_whole_told = false;
}

const industry::WorksStocks& GameServer::works() const noexcept { return impl_->works; }

bool GameServer::read_works(const std::string_view text, std::string& error) { return impl_->works.read(text, error); }

void GameServer::set_works_stock(const std::size_t works, const std::size_t cargo, const double mass) { impl_->works.set(works, cargo, mass); }

void GameServer::tend_works(const double seconds) {
    auto& impl = *impl_;
    impl.works.run(seconds);
    net::v2::Works changed;
    const auto& all = impl.works.works();
    const bool whole = !std::exchange(impl.works_whole_told, true);
    if (whole) changed.whole = impl.works.whole();
    impl.works_told.resize(all.size());
    for (std::size_t w = 0; w < all.size(); ++w) {
        auto& told = impl.works_told[w];
        const bool fresh = told.size() != all[w].cargoes.size();
        told.resize(all[w].cargoes.size());
        for (std::size_t c = 0; c < told.size(); ++c) {
            // A hundred kilograms, or its very end.
            const auto now = static_cast<std::uint64_t>(std::llround(all[w].cargoes[c].mass));
            const auto difference = now > told[c] ? now - told[c] : told[c] - now;
            if (!fresh && (difference == 0 || (difference < 100 && now != 0))) continue;
            told[c] = now;
            if (!whole) changed.stocks.push_back({.works = static_cast<std::uint32_t>(w), .cargo = static_cast<std::uint32_t>(c), .mass = now});
        }
    }
    if (!changed.whole && changed.stocks.empty()) return;
    const auto body = net::v2::encode(changed);
    for (const auto& [_, user] : impl.users) {
        if (user.v2 && user.connection && user.playing && user.revision >= net::v2::works_revision)
            transport_.send_message(user.connection, static_cast<std::uint32_t>(net::v2::MessageType::works), body);
    }
}

std::vector<CarsGoing> GameServer::cars_going(const std::uint32_t train, const std::optional<std::uint32_t> car) const {
    const auto* t = impl_->train(train);
    if (!t || !impl_->destinations) return {};
    return impl_->destinations->going(Impl::destination_train(train, *t), car);
}

std::vector<PlaceForCars> GameServer::places_for_cars(const std::uint32_t train, const std::optional<std::uint32_t> car) const {
    const auto* t = impl_->train(train);
    if (!t || !impl_->destinations) return {};
    return impl_->destinations->places(Impl::destination_train(train, *t), car);
}

std::vector<RoutePlace> GameServer::work_places() const {
    return impl_->destinations ? impl_->destinations->route_places() : std::vector<RoutePlace>{};
}

std::uint32_t GameServer::order_destination(const std::uint32_t train, const DestinationOrder& order, const std::string& who, std::string& error) {
    auto& impl = *impl_;
    const auto* t = impl.train(train);
    if (!t) {
        error = trf("no train %u", static_cast<unsigned>(train));
        return 0;
    }
    if (!impl.destinations) {
        error = tr("the route has no places where cars are loaded or unloaded");
        return 0;
    }
    if (order.car && *order.car >= t->record.cars.size()) {
        error = trf("train %u has no car %u", static_cast<unsigned>(train), static_cast<unsigned>(*order.car + 1));
        return 0;
    }
    const auto its = Impl::destination_train(train, *t);
    std::uint32_t done = 0;
    std::string what;
    using What = DestinationOrder::What;
    if (order.what == What::place) {
        const auto place = impl.destinations->cars().industries().find(order.place);
        if (!place) {
            error = trf("no place \"%s\" on the route", order.place.c_str());
            return 0;
        }
        done = impl.destinations->send(its, order.car, order.place, order.action);
        const auto& it = impl.destinations->cars().industries().all()[*place];
        what = ui::cars_destination_text(static_cast<int>(order.action), it.name, it.tracks);
        if (done == 0) error = tr("no car of it can be worked there now");
    } else {
        done = order.what == What::nowhere ? impl.destinations->leave_out(its, order.car) : impl.destinations->give_back(its, order.car);
        what = order.what == What::nowhere ? tr("no destination") : tr("the destination is the server's choice again");
        if (done == 0) error = tr("its cars carry no cargo");
    }
    if (done == 0) return 0;
    impl.note(trf("%s: train %u, cars %u: %s", who.c_str(), static_cast<unsigned>(train), static_cast<unsigned>(done), what.c_str()));
    tend_destinations();
    return done;
}

std::vector<std::uint64_t> GameServer::name_own_cargo(const std::uint32_t train, const std::vector<std::uint64_t>& cars, const std::string_view cargo) {
    auto& impl = *impl_;
    std::vector<std::uint64_t> named;
    auto* t = impl.train(train);
    if (!t || !t->run.train || !impl.destinations || cargo.empty()) return named;
    const auto wanted = core::fold_case(cargo);
    const auto is = [&](const std::string& name) { return core::fold_case(name) == wanted; };
    const formats::CargoKind* kind = nullptr;
    for (const auto& k : impl.cargo_kinds.all())
        if (!kind && (is(k.id) || is(k.name) || is(cargo_name(k.id)))) kind = &k;
    if (!kind && !is(tr("not named")) && !is(tr("cargo not named"))) return named;
    const auto& types = impl.destinations->cars().route().descriptions;
    const auto definitions = car_definitions(train);
    const auto kept = train_cargo(train);
    std::vector<net::Bytes> told(t->record.cars.size());
    for (std::size_t i = 0; i < t->record.cars.size() && i < definitions.size(); ++i) {
        const auto& record = t->record.cars[i];
        if (!definitions[i] || definitions[i]->own_load <= 0.0f || std::find(cars.begin(), cars.end(), record.lasting) == cars.end()) continue;
        const auto file = net::to_utf8(record.file);
        auto car = simulation::CarCargo::of(types, std::string_view(file).substr(file.find_last_of("\\/") + 1), *definitions[i],
                                            std::array<float, 3>{record.width, record.height, record.length});
        if (i < kept.size())
            if (auto loads = net::placement_loads(kept[i])) car.restore(std::move(*loads));
        if (!car.name_own_load(kind)) continue;
        // With its own word of it, though it be as the file has it.
        const auto body = net::encode_openrts_car_cargo(net::car_cargo_of(train, static_cast<std::uint32_t>(i), car.kept()));
        told[i].assign(body.begin() + 8, body.end());
        named.push_back(record.lasting);
    }
    if (!named.empty()) set_train_cargo(train, told);
    return named;
}

std::string GameServer::cargo_name(const std::string& cargo) const {
    if (cargo == IndustryStats::unnamed_cargo) return tr("cargo not named");
    const auto* kind = impl_->cargo_kinds.find(std::string_view(cargo));
    if (!kind) return cargo;
    if (kind->own) return ui::ui_language() == ui::UiLanguage::russian && !kind->russian_name.empty() ? kind->russian_name : kind->name;
    return tr(kind->name.c_str());
}

bool GameServer::remove_train(const std::uint32_t train, std::string& error) {
    auto& impl = *impl_;
    auto* t = impl.train(train);
    if (!t) {
        error = trf("no train %u", static_cast<unsigned>(train));
        return false;
    }
    // The owner is told first: rts1.exe crashed when its own train was taken
    // off the track under it (live capture 2026-11-05).
    if (t->owner) unassign(train, error);
    if (t->run.train) {
        t->run.train->vacate();
        // Deleted: its cars are gone for good.
        for (const auto id : t->run.train->car_ids()) impl.cars.release(id);
    }
    if (const auto route = impl.routes.find(train); route != impl.routes.end()) {
        if (impl.route_system) impl.route_system->cancel_way(train);
        impl.close_signals(route->second);
        impl.routes.erase(route);
    }
    std::erase_if(impl.releasing, [&](const auto& r) { return r.train == train; });
    for (std::size_t i = impl.segments.size(); i-- > 0;) {
        if (impl.segments[i].train != train) continue;
        send_segment(i, P(Package::route_segment_cancel));
        impl.segments.erase(impl.segments.begin() + static_cast<std::ptrdiff_t>(i));
    }
    impl.trains.erase(train);
    const auto bytes = package(P(Package::train_remove), [&](net::WireWriter& w) {
        w.u32(train);
        w.u8(1);
    });
    for (auto& [_, user] : impl.users) {
        if (user.playing && user.connection) transport_.send(user.connection, bytes);
    }
    return true;
}

bool GameServer::couple_trains(const std::uint32_t a_id, const std::uint32_t b_id, const std::uint8_t end_a, const std::uint8_t end_b,
                               const std::uint32_t sender, const bool sims_coupled, const bool asked) {
    auto& impl = *impl_;
    auto* a = impl.train(a_id);
    auto* b = impl.train(b_id);
    if (!a || !b || a == b) return false;
    // Two players' trains: the one that came up is taken in by the other,
    // whoever's client told the coupling first (both clients send it, each
    // naming its own train A); the other's driver goes on driving (testers
    // 2026-12-02: the engine that came up from behind took the front one's
    // driver's train). Who came up: who closed on the coupling faster, each
    // train's speed towards its coupled end, the freshest known (its
    // owner's motion, else its position's): a pusher catching a moving
    // train up came up too, though both move (testers 2026-12-04: a
    // coupling at walking pace, or on the move, kept the 0.3 m/s rule's
    // order of the messages). The sender then hears of it too, as when the
    // other client was first. Only between openRTS players with the
    // handover: an RTS client took the other train in itself and knows no
    // way back (rts_server.exe: A takes B).
    const auto handover_player = [&](const std::uint32_t uid) {
        const auto u = impl.users.find(uid);
        return u != impl.users.end() && u->second.openrts && u->second.connection && (u->second.features & net::openrts_feature_handover) != 0;
    };
    const auto closing = [&](const Train& t, const std::uint8_t end) {
        float speed = t.record.pos ? t.record.pos->speed : 0.0f;
        if (t.motion_at >= 0.0 && t.motion_at >= t.placed_at) speed = t.motion_speed;
        return end == 1 ? speed : -speed;
    };
    // A player's locomotive and cars with no engine (a train cut off and
    // left, another's or nobody's): the locomotive's driver keeps his train
    // and takes the cars in, whichever came up (2026-12-12: an ЧМЭ3 that
    // came up to another player's cars was taken into his train, its DLLs
    // started again there). Both with engines (or neither): who came up is
    // taken in.
    const auto pulls = [](const Train& t) {
        return std::any_of(t.record.cars.begin(), t.record.cars.end(), [](const net::TrainCar& c) { return c.kind != 0; });
    };
    const bool a_pulls = pulls(*a), b_pulls = pulls(*b);
    if (!a_pulls && b_pulls && b->record.kind == kind_player && b->owner && handover_player(b->owner) && !a->by_server && !b->by_server) {
        impl.note(trf("train %u, a locomotive, takes the cars of train %u in", static_cast<unsigned>(b_id), static_cast<unsigned>(a_id)));
        return couple_trains(b_id, a_id, end_b, end_a, 0, sims_coupled, asked);
    }
    if (a_pulls == b_pulls && a->record.kind == kind_player && b->record.kind == kind_player && a->owner && b->owner && a->owner != b->owner &&
        handover_player(a->owner) && handover_player(b->owner) && closing(*a, end_a) > closing(*b, end_b) + 0.02f) {
        impl.note(trf("train %u came up to train %u: it is taken in", static_cast<unsigned>(a_id), static_cast<unsigned>(b_id)));
        return couple_trains(b_id, a_id, end_b, end_a, 0, sims_coupled, asked);
    }
    const auto to_playing = [&](const net::Bytes& bytes, const std::uint32_t except) {
        for (auto& [uid, user] : impl.users) {
            if (uid != except && user.playing && user.connection) transport_.send(user.connection, bytes);
        }
    };
    const auto b_owner = b->owner;
    // A train the server runs taken into a player's: its state goes to him
    // (as a player's openRTS hands its own over, openrts_handover), saved
    // before its cars leave it; its helpers go on at his train's controls.
    std::string server_handover;
    std::uint32_t server_seat = 0;
    if (b->by_server && a->owner) {
        server_handover = own_state_text(*b);
        if (!b->owners.empty()) server_seat = b->owners.front().seat;
    }
    // Its owners own A now, each in the cab he sat in (an older openRTS's
    // helpers of it help on A).
    std::vector<std::uint32_t> server_helpers;
    if (b->by_server) {
        for (const auto& o : b->owners)
            if (o.user != a->owner && !a->owner_entry(o.user)) a->owners.push_back(o);
        for (const auto& [uid, user] : impl.users)
            if (user.helping == b_id && user.helping_owner == 0 && !a->owner_entry(uid)) server_helpers.push_back(uid);
    }
    // Two openRTS players with the handover: B hands his cars over first,
    // while they are still his (his DLLs run till he hears he lost them), and
    // goes on as A's helper once they came (openrts_handover).
    const auto a_user = a->owner ? impl.users.find(a->owner) : impl.users.end();
    const auto b_user = b_owner ? impl.users.find(b_owner) : impl.users.end();
    const auto hands_over = [&](const auto& u) {
        return u != impl.users.end() && u->second.openrts && u->second.playing && u->second.connection &&
               (u->second.features & net::openrts_feature_handover) != 0;
    };
    if (b->record.kind == kind_player && b_owner && a->owner && b_owner != a->owner && hands_over(a_user) && hands_over(b_user)) {
        impl.handovers[a_id] = {.from = b_owner, .to = a->owner, .why = 1, .number = b->number, .subtype = b->record.subtype, .asked = impl.now};
        transport_.send(b_user->second.connection,
                        framed(P(Package::openrts_handover_ask), net::encode_handover_ask({.train = b_id, .into = a_id, .why = 1})));
        // Helpers seated in B (B had taken others in) go on in A.
        for (const auto& c : b->owners) a->owners.push_back(c);
    }
    // The taken-in player is told first that the train is no longer theirs.
    if (b->record.kind == kind_player && b_owner && b_owner != a->owner) {
        if (const auto it = impl.users.find(b_owner); it != impl.users.end() && it->second.connection) {
            transport_.send(it->second.connection, assign_package(b_id, false, b->number, b->record.subtype, b->record.kind));
        }
    }
    a->record.cargo = net::coupled_cargo(a->record.cargo, a_id, a->record.cars.size(), b->record.cargo, b->record.cars.size(), end_a, end_b);
    a->record.cars = net::coupled_cars(a->record.cars, b->record.cars, end_a, end_b);
    // Its own state kept is of the train before (2026-12-12: put back over
    // the longer one at a player's coming back, its DLLs' by car index went
    // to other cars): gone, and its owner's openRTS asked for the new one.
    a->own_state.clear();
    impl.fresh_asks.insert(a_id);
    // Another car list: its head and way as set, and its driver's cab car,
    // are told again (Train::head_set).
    a->head_set.reset();
    a->backing_set.reset();
    a->cab_car = 0xFFFF;
    if (sims_coupled) {
        if (a->run.train)
            if (const auto pos = net::position_of(*a->run.train)) a->record.pos = *pos;
    } else if (a->run.train && b->run.train && a->run.train->placed() && b->run.train->placed()) {
        const bool at_front = end_a == 1;
        const bool other_front = end_b == 1;
        double gap = 0.0;
        const auto ea = at_front ? a->run.train->front_end() : a->run.train->rear_end();
        const auto eb = other_front ? b->run.train->front_end() : b->run.train->rear_end();
        if (ea && eb) {
            const simulation::TrackLocation from{ea->node(), ea->offset(), at_front ? ea->forward() : !ea->forward()};
            const simulation::TrackLocation to{eb->node(), eb->offset(), other_front ? !eb->forward() : eb->forward()};
            if (const auto d = net::track_distance(impl.network, from, to, 50.0)) gap = std::max(0.0, *d);
        }
        a->run.train->couple(*b->run.train, at_front, other_front, gap);
        if (const auto pos = net::position_of(*a->run.train)) a->record.pos = *pos;
    }
    // B's cars went into A with their ids; any left in B (not coupled on the
    // track) go with it.
    if (b->run.train)
        for (const auto id : b->run.train->car_ids()) impl.cars.release(id);
    a->count_warned = false;
    a->release_by = -1.0;
    impl.trains.erase(b_id);
    b = nullptr;
    if (!server_handover.empty()) {
        const auto to = impl.users.find(a->owner);
        if (to != impl.users.end() && to->second.connection && to->second.openrts && (to->second.features & net::openrts_feature_handover) != 0) {
            if (const auto packed = pack_state_text(server_handover)) {
                for (const auto& part : net::encode_handover(a_id, server_seat, *packed))
                    transport_.send(to->second.connection, framed(P(Package::openrts_handover), part));
                impl.note(trf("train %u (run by the server) handed over to %s into train %u (%zu bytes)", static_cast<unsigned>(b_id),
                              utf8(to->second.nick).c_str(), static_cast<unsigned>(a_id), packed->size()));
            }
        }
    }
    net::WireWriter merged;
    merged.u32(a_id);
    merged.u32(b_id);
    merged.u8(end_a);
    merged.u8(end_b);
    // To everyone but the player who coupled; the server's own coupling
    // (sender 0) to everyone, the owner of A too (rts_server.exe 0x4501E0);
    // one asked of the server to its asker too (he coupled nothing).
    to_playing(framed(P(Package::couple), merged.data()), asked ? 0 : sender);
    if (b_owner && b_owner != a->owner) {
        if (const auto it = impl.users.find(b_owner); it != impl.users.end() && it->second.connection) {
            transport_.send(it->second.connection, package(P(Package::train_id), [&](net::WireWriter& w) {
                                w.u32(b_id);
                                w.u32(a_id);
                            }));
        }
    }
    if (a->record.pos && a->record.pos->cars.size() == a->record.cars.size()) to_playing(pos_package(a->record), sender);
    // Its helpers and owners at A's controls once they know A's cars (an
    // owner's seat is one of them; told before, his openRTS sat him in its
    // first cab).
    for (const auto uid : server_helpers) {
        if (const auto u = impl.users.find(uid); u != impl.users.end()) {
            end_helping(u->second, net::HelperState::ended);
            if ((a->owner && a->owner != uid) || a->by_server) start_helping(u->second, a_id);
        }
    }
    // Owners seated in B's cars (moved to A above) at A's controls now.
    for (const auto& c : a->owners)
        if (const auto u = impl.users.find(c.user); u != impl.users.end() && u->second.helping && u->second.helping != a_id)
            start_helping(u->second, a_id);
    const auto who = sender ? impl.users.find(sender) : impl.users.end();
    impl.note(trf("train %u took in train %u (%s)", static_cast<unsigned>(a_id), static_cast<unsigned>(b_id),
                  (who != impl.users.end() ? utf8(who->second.nick) : std::string(tr("the server"))).c_str()));
    // Its category by its cars now (testers 2026-12-21: a locomotive coupled
    // to passenger cars kept a freight train's speed limits), after the
    // coupling went out: the clients' merged train takes it.
    recategorise(a_id);
    return true;
}

std::optional<std::uint32_t> GameServer::cut_train(const std::uint32_t train, const std::uint32_t car, const std::uint8_t side,
                                                   const std::uint32_t local_part, const std::uint32_t sender, const bool asked,
                                                   const bool broke) {
    auto& impl = *impl_;
    auto* t = impl.train(train);
    if (!t || car == 0 || car >= t->record.cars.size()) return std::nullopt;
    const auto to_playing = [&](const net::Bytes& bytes, const std::uint32_t except) {
        for (auto& [uid, user] : impl.users) {
            if (uid != except && user.playing && user.connection) transport_.send(user.connection, bytes);
        }
    };
    auto [stay, part_cars] = net::cut_cars(t->record.cars, car, side);
    // The part keeps the kind, the owner, the number and the state of its
    // train (rts_server.exe 0x44FE34 -> 0x456958).
    Train part;
    part.record = t->record;
    part.record.id = impl.free_train_id();
    part.record.cars = std::move(part_cars);
    part.record.names.reset();
    // Each part keeps its cars' cargo (2026-12-12: the part's was dropped,
    // the stay's left at the old indices: a loaded part came up empty).
    {
        auto [stay_cargo, part_cargo] = net::cut_cargo(t->record.cargo, train, car, side, part.record.id);
        part.record.cargo = std::move(part_cargo);
        t->record.cargo = std::move(stay_cargo);
    }
    part.record.derail.reset();
    part.owner = t->owner;
    part.number = t->number;
    part.category_by_hand = t->category_by_hand; // a category set by hand stays with both parts
    part.placed_at = impl.now;
    t->record.cars = std::move(stay);
    t->count_warned = false;
    // Its own state kept is of the whole train (as at a coupling).
    t->own_state.clear();
    impl.fresh_asks.insert(train);
    impl.fresh_asks.insert(part.record.id);
    t->head_set.reset();
    t->backing_set.reset();
    // The car its owner drives from, in the part cut off (his motion's;
    // unknown without fast positions).
    const bool owner_in_part = t->cab_car != 0xFFFF && (side == 0 ? t->cab_car >= car : t->cab_car < car);
    const bool cab_known = t->cab_car != 0xFFFF;
    t->cab_car = 0xFFFF;
    t->release_by = -1.0;
    // A train the server runs: its DLLs' states by car key, for its part.
    DllStates cut_states;
    const bool cut_by_server = t->by_server;
    const auto at_controls = [&](const std::uint32_t id) {
        return std::any_of(impl.users.begin(), impl.users.end(),
                           [&](const auto& u) { return u.second.helping == id && u.second.helping_owner == 0; });
    };
    const bool manned = cut_by_server && (!t->owners.empty() || at_controls(train));
    if (cut_by_server && t->dlls) (void)t->dlls->consist().save_state(cut_states);
    if (t->run.train && t->run.train->placed()) {
        auto rear = t->run.train->uncouple(car, !broke, !broke);
        // Side 0: the part is the cars from `car` on, the rear ones.
        if (side == 0) {
            part.run.train = std::move(rear);
        } else {
            part.run.train = std::move(t->run.train);
            t->run.train = std::move(rear);
            // The rest of a TRAFFIC train is driven on as one body.
            if (t->run.train && t->traffic_driven()) {
                t->run.train->set_asleep(false);
                t->run.train->set_kinematic(true);
            }
        }
        if (t->run.train) {
            if (const auto pos = net::position_of(*t->run.train)) t->record.pos = *pos;
        }
        if (part.run.train) {
            if (const auto pos = net::position_of(*part.run.train)) part.record.pos = *pos;
        }
    } else {
        // Not on the server's track (players' trains it does not run): the
        // whole train's last position fits neither; each part's comes from
        // its client. Sent on, it put the part back where the train had
        // been placed (testers 2026-12-02).
        // The rear part keeps the train's rear end (positions count from
        // it): its cars' share of the last position; the front part's is
        // not known here.
        const auto rear_share = [&](std::optional<net::TrainPos>& pos, const std::size_t first, const std::size_t count) {
            if (!pos || pos->cars.size() < first + count) {
                pos.reset();
                return;
            }
            pos->cars = std::vector<net::CarPos>(pos->cars.begin() + static_cast<std::ptrdiff_t>(first),
                                                 pos->cars.begin() + static_cast<std::ptrdiff_t>(first + count));
        };
        // Side 0: the part is the cars from `car` on, the rear ones.
        if (side == 0) {
            rear_share(part.record.pos, car, part.record.cars.size());
            t->record.pos.reset();
        } else {
            rear_share(t->record.pos, car, t->record.cars.size());
            part.record.pos.reset();
        }
    }
    const auto new_id = part.record.id;
    impl.train_id_taken(new_id);
    impl.trains.emplace(new_id, std::move(part));
    // A train the server runs: it keeps its DLLs for the cars it kept, the
    // part runs on here with its own (as RTS's part runs on, 0x4EEC50),
    // their states as they were; who is at the controls of a cab in the
    // part goes with it.
    if (cut_by_server) {
        t = impl.train(train);
        auto* p = impl.train(new_id);
        if (t && p) {
            (void)regroup_dlls(*t, {}, false);
            p->by_server = true;
            p->dlls.reset();
            p->run.role = simulation::TrainRole::standing;
            p->next_pos = impl.now;
            // Not started: its controllers go. They read what the train's DLLs
            // gave, and beside it, on another thread, wrote there too.
            if (!regroup_dlls(*p, cut_states, false))
                for (std::size_t i = 0; i < p->run.train->cars().size(); ++i) p->run.train->set_module(i, nullptr);
            // Its owners seated in the part own the part now.
            const auto in_part = [&](const std::uint32_t uid) {
                return std::any_of(p->record.cars.begin(), p->record.cars.end(), [&](const net::TrainCar& c) { return c.uid == uid; });
            };
            for (const auto& o : t->owners)
                if (in_part(o.seat)) p->owners.push_back(o);
            std::erase_if(t->owners, [&](const Train::Owner& o) { return in_part(o.seat); });
            for (auto& [uid, user] : impl.users) {
                if (user.helping != train || user.helping_owner != 0) continue;
                const bool owner = p->owner_entry(uid) != nullptr;
                // An older openRTS's helper: by the cab he watched.
                const bool helper_in_part = !t->owner_entry(uid) && user.watch_car != 0xFFFFFFFFu &&
                                            (side == 0 ? user.watch_car >= car : user.watch_car < car);
                if (!owner && !helper_in_part) continue;
                start_helping(user, new_id);
            }
        }
    }
    // A train the server runs: a part left with nobody at its controls and
    // no owner in it is STATIC, nobody's (2026-12-12; the server goes on
    // holding it, its brakes as they are).
    if (manned) {
        for (const auto id : {train, new_id}) {
            auto* x = impl.train(id);
            if (!x || !x->owners.empty() || x->record.kind != kind_player || at_controls(id)) continue;
            std::string error;
            if (unassign(id, error)) impl.note(trf("train %u, cut off without its driver's cab: STATIC now", static_cast<unsigned>(id)));
        }
    }
    const auto who = sender ? impl.users.find(sender) : impl.users.end();
    if (who != impl.users.end() && who->second.connection && !asked) {
        transport_.send(who->second.connection, package(P(Package::train_id), [&](net::WireWriter& w) {
                            w.u32(local_part);
                            w.u32(new_id);
                        }));
    }
    // A cut asked of the server: its asker cuts when he hears of it, as
    // everyone does.
    to_playing(framed(P(Package::uncouple), net::encode_uncouple({.train = train, .car = car, .part = new_id, .side = side})),
               asked ? 0 : sender);
    // Both parts' places: the players drop their view of the train at the
    // cut and wait for them (a part given back to a player is placed by its
    // place; until 2026-12-07 only the part's was sent, and the cars left,
    // given back to the player taken in, never showed up at his).
    if (const auto* p = impl.train(new_id); p && p->record.pos) to_playing(pos_package(p->record), sender);
    if (t = impl.train(train); t && t->record.pos) to_playing(pos_package(t->record), sender);
    // A player taken in whose cab is in the part gets it back: its owner
    // hands its cars over first, then it is his and he drives it again. The
    // other way round too: the part with the owner's own cab (the car his
    // motion says he drives from) cut off, a player taken in seated in the
    // cars left gets those. Until 2026-12-07 only the first: a double
    // traction cut there left both parts the owner's, the other player
    // helping in a locomotive nobody drove (testers).
    if (auto* p = impl.train(new_id); p && !t->owners.empty()) {
        const auto seated = [](const Train& x, const std::uint32_t uid) {
            return std::any_of(x.record.cars.begin(), x.record.cars.end(), [&](const net::TrainCar& c) { return c.uid == uid; });
        };
        bool left_back = false; // the cars left go back, the part stays the owner's
        auto goes = std::find_if(t->owners.begin(), t->owners.end(), [&](const Train::Owner& c) { return seated(*p, c.seat); });
        if (goes == t->owners.end() && owner_in_part) {
            goes = std::find_if(t->owners.begin(), t->owners.end(), [&](const Train::Owner& c) { return seated(*t, c.seat); });
            left_back = goes != t->owners.end();
        }
        if (goes != t->owners.end()) {
            const auto back = *goes;
            t->owners.erase(goes);
            Train& gone = left_back ? *t : *p; // his again
            Train& kept = left_back ? *p : *t; // the owner's
            const auto gone_id = left_back ? train : new_id;
            const auto kept_id = left_back ? new_id : train;
            // Others seated in the cars that go own them with him (an older
            // openRTS's helpers there help no more: their train left); the
            // rest stay with the owner's part.
            std::vector<Train::Owner> along, rest;
            for (const auto& c : t->owners) (seated(gone, c.seat) ? along : rest).push_back(c);
            t->owners.clear();
            kept.owners.insert(kept.owners.end(), rest.begin(), rest.end());
            std::vector<std::uint32_t> left;
            for (const auto& c : along) {
                const auto u = impl.users.find(c.user);
                if (u != impl.users.end() && u->second.owners()) gone.owners.push_back(c);
                else left.push_back(c.user);
            }
            const auto owner = impl.users.find(gone.owner);
            const auto taker = impl.users.find(back.user);
            if (taker != impl.users.end() && taker->second.playing && taker->second.connection) {
                if (owner != impl.users.end() && owner->second.connection) {
                    impl.handovers[gone_id] = {.from = gone.owner, .to = back.user, .why = 2, .asked = impl.now};
                    transport_.send(owner->second.connection, framed(P(Package::openrts_handover_ask),
                                                                     net::encode_handover_ask({.train = gone_id, .into = gone_id, .why = 2})));
                    transport_.send(owner->second.connection, assign_package(gone_id, false, gone.number, gone.record.subtype, gone.record.kind));
                }
                end_helping(taker->second, net::HelperState::ended);
                gone.owner = back.user;
                gone.record.kind = kind_player;
                if (back.number != 0) {
                    gone.number = back.number;
                    gone.record.subtype = back.subtype;
                }
                transport_.send(taker->second.connection, assign_package(gone_id, true, gone.number, gone.record.subtype, gone.record.kind));
                impl.note(left_back ? trf("train %u: the cars left with %s's cab are that player's again", static_cast<unsigned>(gone_id),
                                          utf8(taker->second.nick).c_str())
                                    : trf("train %u cut off with %s's cab: that player's again", static_cast<unsigned>(gone_id),
                                          utf8(taker->second.nick).c_str()));
            }
            // Its owners along: at the controls of the cars they sit in
            // (their openRTS now his; the ones left in the owner's part, his).
            for (const auto& c : gone.owners)
                if (const auto u = impl.users.find(c.user); u != impl.users.end() && u->second.helping == train) start_helping(u->second, gone_id);
            if (kept_id != train)
                for (const auto& c : kept.owners)
                    if (const auto u = impl.users.find(c.user); u != impl.users.end() && u->second.helping == train) start_helping(u->second, kept_id);
            for (const auto user_id : left)
                if (const auto u = impl.users.find(user_id); u != impl.users.end()) end_helping(u->second, net::HelperState::ended);
        }
    }
    // The part with nobody's cab (2026-12-12, the user): STATIC, nobody's,
    // once its host's openRTS sent its place and it stands (till then only
    // he could place it), not his any more (until then both stayed his, as
    // in RTS: a locomotive coupling to the cars left was taken into his
    // train). His is the part with his cab: the car he drives from, else
    // the only part with engines; neither known, both stay his. A part
    // given back to an owner seated in it went to him above.
    if (auto* p = impl.train(new_id); p && (t = impl.train(train)) != nullptr && !cut_by_server && t->owner != 0 && p->owner == t->owner &&
                                       t->record.kind == kind_player) {
        const auto host = impl.users.find(t->owner);
        const auto pulls = [](const Train& x) {
            return std::any_of(x.record.cars.begin(), x.record.cars.end(), [](const net::TrainCar& c) { return c.kind != 0; });
        };
        Train* bare = nullptr;
        Train* kept = nullptr;
        if (cab_known) {
            bare = owner_in_part ? t : p;
            kept = owner_in_part ? p : t;
        } else if (pulls(*t) != pulls(*p)) {
            bare = pulls(*t) ? p : t;
            kept = pulls(*t) ? t : p;
        }
        if (bare && host != impl.users.end() && host->second.openrts) {
            // Its other owners (none seated in it: those took it above) stay
            // with his part.
            const auto bare_id = bare == t ? train : new_id;
            const auto kept_id = bare == t ? new_id : train;
            for (const auto& o : bare->owners)
                if (!kept->owner_entry(o.user)) kept->owners.push_back(o);
            bare->owners.clear();
            for (auto& [uid, user] : impl.users)
                if (user.helping == bare_id && kept->owner_entry(uid)) start_helping(user, kept_id);
            bare->release_from = impl.now;
            bare->release_by = impl.now + 60.0;
            impl.note(trf("train %u, cut off without its driver's cab: STATIC once it stands", static_cast<unsigned>(bare_id)));
        }
    }
    impl.note(trf("train %u cut at car %u: part %u (%s)", static_cast<unsigned>(train), static_cast<unsigned>(car), static_cast<unsigned>(new_id),
                  (who != impl.users.end() ? utf8(who->second.nick) : std::string(tr("the server"))).c_str()));
    // Each part's category by its own cars (testers 2026-12-21), after the
    // cut went out.
    recategorise(train);
    recategorise(new_id);
    return new_id;
}

void GameServer::refuse_structure(const User& user, const net::v2::MessageType asked, const net::v2::TrainId train,
                                  const net::v2::StructureRefusal reason, const std::string& text) {
    impl_->note(trf("%s: %s refused, %s", utf8(user.nick).c_str(),
                    asked == net::v2::MessageType::cut_ask ? tr("a cut") : tr("a coupling"), text.c_str()));
    if (!user.connection) return;
    transport_.send_message(user.connection, static_cast<std::uint32_t>(net::v2::MessageType::structure_refused),
                            net::v2::encode(net::v2::StructureRefused{.asked = asked, .train = train, .reason = reason, .text = text}));
}

namespace {

// How far apart (m along the track) the ends a player asks to couple may be
// on the server's copies of the trains: their places come 10 or 1.5 times
// a second, the server pushes them on in between.
constexpr double coupling_reach = 30.0;
// The speed (m/s) above which a cut is refused: a train its owner's last
// motion (under 1 s old) gives as moving.
constexpr float cut_speed = 1.0f;

} // namespace

void GameServer::coupling_asked(User& user, const net::v2::CouplingAsk& ask) {
    auto& impl = *impl_;
    using net::v2::StructureRefusal;
    const auto refuse = [&](const StructureRefusal reason, const std::string& text) {
        refuse_structure(user, net::v2::MessageType::coupling_ask, ask.train, reason, text);
    };
    const auto number = [](const net::v2::TrainId id) {
        const auto v = net::v2::value(id);
        return v <= 0xFFFFFFFFu ? static_cast<std::uint32_t>(v) : 0u;
    };
    const auto a_id = number(ask.train);
    const auto b_id = number(ask.other);
    auto* a = a_id ? impl.train(a_id) : nullptr;
    auto* b = b_id ? impl.train(b_id) : nullptr;
    if (!a || !b) return refuse(StructureRefusal::no_train, trf("no train %u", static_cast<unsigned>(!a ? a_id : b_id)));
    if (a == b) return refuse(StructureRefusal::same, tr("a train with itself"));
    // The crew of the train asks: its owner, one of its owners, who is at
    // its controls (docs/net-protocol-v2.md, "State ownership" 2).
    if (a->owner != user.id && !a->owner_entry(user.id) && user.helping != a_id)
        return refuse(StructureRefusal::not_yours, trf("train %u is not yours", static_cast<unsigned>(a_id)));
    // As the asker saw them: another coupling or cut came first (both
    // drivers ask at the same meeting: the second finds it made).
    if ((ask.version != 0 && ask.version != a->version) || (ask.other_version != 0 && ask.other_version != b->version))
        return refuse(StructureRefusal::changed, trf("train %u or %u changed since", static_cast<unsigned>(a_id), static_cast<unsigned>(b_id)));
    const std::uint8_t end_a = ask.front ? 1 : 0;
    const std::uint8_t end_b = ask.other_front ? 1 : 0;
    // The ends close on the server's copies (where it has them on its track).
    if (a->run.train && b->run.train && a->run.train->placed() && b->run.train->placed()) {
        const auto ea = ask.front ? a->run.train->front_end() : a->run.train->rear_end();
        const auto eb = ask.other_front ? b->run.train->front_end() : b->run.train->rear_end();
        std::optional<double> d;
        if (ea && eb) {
            const simulation::TrackLocation from{ea->node(), ea->offset(), ask.front ? ea->forward() : !ea->forward()};
            const simulation::TrackLocation to{eb->node(), eb->offset(), ask.other_front ? !eb->forward() : eb->forward()};
            d = net::track_distance(impl.network, from, to, coupling_reach + 20.0);
        }
        if (!d || std::abs(*d) > coupling_reach)
            return refuse(StructureRefusal::too_far, d ? trf("the ends are %.0f m apart on the server", std::abs(*d))
                                                       : std::string(tr("the ends do not face each other on the server's track")));
    }
    if (!couple_trains(a_id, b_id, end_a, end_b, user.id, false, true)) return refuse(StructureRefusal::other, tr("the trains did not couple"));
    publish_structures();
}

void GameServer::cut_asked(User& user, const net::v2::CutAsk& ask) {
    auto& impl = *impl_;
    using net::v2::StructureRefusal;
    const auto refuse = [&](const StructureRefusal reason, const std::string& text) {
        refuse_structure(user, net::v2::MessageType::cut_ask, ask.train, reason, text);
    };
    const auto v = net::v2::value(ask.train);
    const auto id = v <= 0xFFFFFFFFu ? static_cast<std::uint32_t>(v) : 0u;
    const auto* t = id ? impl.train(id) : nullptr;
    if (!t) return refuse(StructureRefusal::no_train, trf("no train %u", static_cast<unsigned>(id)));
    if (t->owner != user.id && !t->owner_entry(user.id) && user.helping != id)
        return refuse(StructureRefusal::not_yours, trf("train %u is not yours", static_cast<unsigned>(id)));
    if (ask.version != 0 && ask.version != t->version)
        return refuse(StructureRefusal::changed, trf("train %u changed since", static_cast<unsigned>(id)));
    if (ask.car == 0 || ask.car >= t->record.cars.size())
        return refuse(StructureRefusal::no_cut, trf("train %u has no coupling before car %u (1..%zu)", static_cast<unsigned>(id),
                                                    static_cast<unsigned>(ask.car), t->record.cars.size() - 1));
    // Moving by its owner's fresh motion (a place 1.5 s old says too little).
    if (t->motion_at >= 0.0 && impl.now - t->motion_at < 1.0 && std::abs(t->motion_speed) > cut_speed)
        return refuse(StructureRefusal::moving, tr("stop the train to uncouple"));
    impl.note(trf("%s uncouples train %u before car %u", utf8(user.nick).c_str(), static_cast<unsigned>(id), static_cast<unsigned>(ask.car)));
    if (!cut_train(id, ask.car, ask.front_part ? 1 : 0, 0, user.id, true)) return refuse(StructureRefusal::other, tr("the train was not cut"));
    publish_structures();
}

bool GameServer::couple(const std::uint32_t a_id, const std::uint32_t b_id, std::string& error) {
    auto& impl = *impl_;
    auto* a = impl.train(a_id);
    auto* b = impl.train(b_id);
    if (!a || !b || a == b) {
        error = !a ? trf("no train %u", static_cast<unsigned>(a_id)) : !b ? trf("no train %u", static_cast<unsigned>(b_id)) : std::string(tr("a train with itself"));
        return false;
    }
    if (!a->run.train || !b->run.train || !a->run.train->placed() || !b->run.train->placed()) {
        error = tr("both trains must be on the track");
        return false;
    }
    // The ends that face each other, the nearest within 50 m (as the
    // server's own coupling of a LOOSE train, rts_server.exe 0x40DCDC).
    std::optional<std::pair<double, std::pair<std::uint8_t, std::uint8_t>>> best;
    for (const bool at_front : {true, false}) {
        for (const bool other_front : {true, false}) {
            const auto ea = at_front ? a->run.train->front_end() : a->run.train->rear_end();
            const auto eb = other_front ? b->run.train->front_end() : b->run.train->rear_end();
            if (!ea || !eb) continue;
            const simulation::TrackLocation from{ea->node(), ea->offset(), at_front ? ea->forward() : !ea->forward()};
            const simulation::TrackLocation to{eb->node(), eb->offset(), other_front ? !eb->forward() : eb->forward()};
            const auto d = net::track_distance(impl.network, from, to, 50.0);
            if (d && *d >= -1.0 && (!best || std::abs(*d) < best->first))
                best = std::pair{std::abs(*d), std::pair{static_cast<std::uint8_t>(at_front ? 1 : 0), static_cast<std::uint8_t>(other_front ? 1 : 0)}};
        }
    }
    if (!best) {
        error = tr("the trains do not stand end to end within 50 m");
        return false;
    }
    return couple_trains(a_id, b_id, best->second.first, best->second.second, 0);
}

bool GameServer::cut(const std::uint32_t train, const std::uint32_t car, std::string& error, const bool front) {
    const auto* t = impl_->train(train);
    if (!t) {
        error = trf("no train %u", static_cast<unsigned>(train));
        return false;
    }
    if (car == 0 || car >= t->record.cars.size()) {
        error = trf("train %u has no coupling before car %u (1..%zu)", static_cast<unsigned>(train), static_cast<unsigned>(car),
                    t->record.cars.size() - 1);
        return false;
    }
    return cut_train(train, car, front ? 1 : 0, 0, 0).has_value();
}

void GameServer::let_roll(const std::uint32_t train) {
    auto* t = impl_->train(train);
    if (!t || t->by_server || t->owner != 0 || !t->run.train || !t->run.train->placed()) return;
    if (t->record.kind == kind_traffic) {
        const auto& cars = t->run.train->cars();
        std::string error;
        if (std::any_of(cars.begin(), cars.end(), [](const auto& car) { return car.definition && car.definition->engine; }) || !set_kind(train, kind_loose, error)) return;
        t->run.line.reset();
    }
    t->loose_here = true;
    t->run.remote = false;
    t->run.role = simulation::TrainRole::standing;
    t->run.still = 0.0f;
    t->run.train->set_kinematic(false);
    t->run.train->set_asleep(false);
}

bool GameServer::message(const std::string_view nick, const std::u16string_view text, std::string& error) {
    auto& impl = *impl_;
    const auto bytes = package(P(Package::message), [&](net::WireWriter& w) { w.text_u32(text); });
    bool sent = false;
    for (auto& [_, user] : impl.users) {
        if (!user.connection) continue;
        if (nick != "*" && utf8(user.nick) != nick) continue;
        transport_.send(user.connection, bytes);
        sent = true;
    }
    if (!sent) error = nick == "*" ? std::string(tr("nobody is connected")) : trf("no player %s connected", std::string(nick).c_str());
    return sent;
}

void GameServer::set_paused(const bool paused) {
    if (paused == paused_) return;
    paused_ = paused;
    const auto bytes = package(P(Package::pause), [&](net::WireWriter& w) { w.u8(paused ? 1 : 0); });
    for (auto& [_, user] : impl_->users) {
        if (user.playing && user.connection) transport_.send(user.connection, bytes);
    }
}

void GameServer::set_clock(const float speed, const std::uint8_t season) {
    auto& impl = *impl_;
    const float pace = std::clamp(speed, 1.0f, 3600.0f);
    const std::uint8_t chosen = (std::min)(season, std::uint8_t{3});
    if (pace == speed_ && chosen == options_.season) return;
    static constexpr const char* seasons[] = {"spring", "summer", "autumn", "winter"};
    if (pace != speed_) impl.note(trf("clock: x%d", static_cast<int>(pace)));
    if (chosen != options_.season) impl.note(trf("season: %s", tr(seasons[chosen])));
    speed_ = pace;
    options_.season = chosen;
    const auto clock = framed(P(Package::openrts_clock), net::encode_openrts_clock({.speed = speed_, .season = options_.season}));
    const auto time = time_package(time_);
    for (auto& [_, user] : impl.users) {
        if (!user.playing || !user.connection) continue;
        if (user.openrts || user.console) transport_.send(user.connection, clock);
        transport_.send(user.connection, time);
    }
}

void GameServer::set_time(const double seconds) {
    time_ = std::fmod(std::fmod(seconds, 86400.0) + 86400.0, 86400.0);
    const auto bytes = time_package(time_);
    for (auto& [_, user] : impl_->users) {
        if (user.playing && user.connection) transport_.send(user.connection, bytes);
    }
}

bool GameServer::set_junction(const std::uint32_t node, const std::optional<std::uint32_t> branch, const std::optional<bool> lock,
                              std::string& error, const bool between_cuts) {
    auto& impl = *impl_;
    const auto* n = impl.network.node(node);
    auto* state = impl.network.junction(node);
    if (!n || n->kind != formats::TrackNodeKind::junction || !state) {
        error = trf("node %u is no junction", static_cast<unsigned>(node));
        return false;
    }
    if (branch) {
        if (*branch >= n->branch_count()) {
            error = trf("junction %u has %zu branches", static_cast<unsigned>(node), n->branch_count());
            return false;
        }
        // Never under a train standing or running on it, whoever drives it:
        // the track's occupancy alone let a switch be thrown under a train
        // nobody drives (a STATIC part left by a cut, the server keeping it;
        // testers 2026-12-21), as it never let one under a player's.
        if (state->selected != *branch) {
            if (const auto on = impl.train_on_junction(node, 0, !between_cuts)) {
                error = trf("junction %u is under train %s: a switch is not thrown under a train", static_cast<unsigned>(node),
                            impl.train_label(on).c_str());
                return false;
            }
        }
        // One route system: the interlocking's switch is asked of it; the
        // junction follows when the switch has arrived.
        bool asked = false;
        if (impl.route_system && state->selected != *branch) {
            if (const auto answer = impl.route_system->throw_junction(node, *branch)) {
                if (!answer->empty()) {
                    error = *answer;
                    return false;
                }
                asked = true;
            }
        }
        // Not out from under a train's route laid over it (the console's too;
        // testers 2026-11-21): cancel that route first. Not one a route given
        // up still holds, its train approaching (approach locking).
        if (asked) {
        } else if (const auto* r = impl.release_lock(node, 0, std::nullopt); r && state->selected != *branch) {
            error = trf("junction %u is held %.0f s more: train %s approaches its route given up", static_cast<unsigned>(node), r->left,
                        impl.train_label(r->train).c_str());
            return false;
        }
        if (const auto held = asked ? std::nullopt : impl.holder(node); held && state->selected != *branch) {
            for (const auto& [junction, wanted] : impl.routes.at(*held).junctions) {
                if (junction == node && wanted != *branch) {
                    error = is_free_route(*held)
                                ? trf("junction %u is on route %s (no train): cancel it first", static_cast<unsigned>(node), impl.train_label(*held).c_str())
                                : trf("junction %u is on train %s's route: cancel it first", static_cast<unsigned>(node), impl.train_label(*held).c_str());
                    return false;
                }
            }
        }
        const bool moves = state->selected != *branch;
        if (!asked && moves && !impl.network.throw_junction(node, *branch)) {
            error = trf("junction %u is occupied or reserved", static_cast<unsigned>(node));
            return false;
        }
        if (moves) impl.note_thrown(node, tr("the dispatcher"));
    }
    if (lock) {
        if (*lock) impl.locked.insert(node);
        else impl.locked.erase(node);
    }
    const auto bytes = junction_package({.index = node - 1, .branch = impl.network.junction(node)->selected,
                                         .lock = static_cast<std::uint8_t>(impl.locked.contains(node) ? 1 : 0)});
    for (auto& [_, user] : impl.users) {
        if (user.playing && user.connection) transport_.send(user.connection, bytes);
    }
    return true;
}

bool GameServer::junction_locked(const std::uint32_t node) const {
    return impl_->locked.contains(node);
}

// A zone's signals show what the interlocking has (signalling_lights.hpp): an aspect picked by hand would be another
// thing than what it goes by.
static bool lit_by_zone(const simulation::SignalSystem& signals, const std::uint32_t unit, std::string& error) {
    if (!signals.unit_lit(unit)) return false;
    error = tr("this signal is lit by openRTS's signalling (a zone of the map): it opens with its route");
    return true;
}

bool GameServer::set_signal(const std::uint32_t item, const std::optional<formats::SignalAspect> aspect, std::string& error) {
    auto& impl = *impl_;
    if (!impl.signals) {
        error = tr("the route's signals did not load");
        return false;
    }
    if (impl.signals->dispatched()) {
        const auto unit = impl.signals->unit_of_item(item);
        if (!unit) {
            error = trf("no signal on item %u", static_cast<unsigned>(item));
            return false;
        }
        if (lit_by_zone(*impl.signals, *unit, error)) return false;
        if (aspect) {
            impl.signals->hold_aspect(*unit, *aspect, true);
        } else {
            impl.signals->set_unit_mode(*unit, simulation::UnitMode::automatic);
        }
        return true;
    }
    bool found = false;
    const auto& heads = impl.signals->heads();
    for (std::uint32_t h = 0; h < heads.size(); ++h) {
        if (heads[h].track_item != item) continue;
        found = true;
        if (aspect) {
            simulation::SignalOverride value;
            value.aspect = *aspect;
            value.draw_state = -2; // the type's draw state for the aspect
            impl.signals->set_override(h, value);
        } else {
            impl.signals->clear_override(h);
        }
    }
    if (!found) {
        error = trf("no signal head on item %u", static_cast<unsigned>(item));
        return false;
    }
    if (aspect) impl.manual.insert(item);
    else impl.manual.erase(item);
    return true;
}

namespace {

[[nodiscard]] const char* mode_name(const simulation::UnitMode mode) {
    switch (mode) {
    case simulation::UnitMode::open: return tr("open");
    case simulation::UnitMode::automatic: return tr("automatic block");
    default: return tr("manual");
    }
}

[[nodiscard]] std::string lower_text(std::string_view text) {
    std::string out(text);
    std::transform(out.begin(), out.end(), out.begin(), [](const unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

} // namespace

bool GameServer::control_signal(const std::uint32_t item, const SignalAction action, std::string& error) {
    auto* signals = impl_->signals;
    if (!signals || !signals->dispatched()) {
        error = signals ? std::string(tr("the signals are not run as rts_server.exe runs them")) : std::string(tr("the route's signals did not load"));
        return false;
    }
    const auto unit = signals->unit_of_item(item);
    if (!unit) {
        error = trf("no signal on item %u", static_cast<unsigned>(item));
        return false;
    }
    if (lit_by_zone(*signals, *unit, error)) return false;
    switch (action) {
    case SignalAction::open: signals->set_unit_mode(*unit, simulation::UnitMode::open); break;
    case SignalAction::automatic: signals->set_unit_mode(*unit, simulation::UnitMode::automatic); break;
    case SignalAction::close: signals->hold_aspect(*unit, formats::SignalAspect::stop_and_proceed, false); break;
    case SignalAction::defaults:
        if (!signals->defaults(*unit)) {
            error = trf("signal %u has no defaults (no SignalUnit in the route database)", static_cast<unsigned>(item));
            return false;
        }
        signals->restore_defaults(*unit);
        break;
    }
    return true;
}

bool GameServer::set_signal_type_mode(const std::string_view type, const simulation::UnitMode mode, std::size_t& count, std::string& error) {
    auto* signals = impl_->signals;
    count = 0;
    if (!signals || !signals->dispatched()) {
        error = signals ? std::string(tr("the signals are not run as rts_server.exe runs them")) : std::string(tr("the route's signals did not load"));
        return false;
    }
    const auto wanted = lower_text(type);
    std::set<std::uint32_t> units;
    for (const auto& head : signals->heads()) {
        if (!head.type || lower_text(head.type->name) != wanted) continue;
        if (const auto unit = signals->unit_of_item(head.track_item)) units.insert(*unit);
    }
    if (units.empty()) {
        error = trf("no signal of type %s", std::string(type).c_str());
        return false;
    }
    count = 0;
    for (const auto unit : units) {
        if (signals->unit_lit(unit)) continue; // a zone's (lit_by_zone)
        signals->set_unit_mode(unit, mode);
        ++count;
    }
    return true;
}

bool GameServer::set_signal_defaults(std::string& error) {
    auto* signals = impl_->signals;
    if (!signals || !signals->dispatched()) {
        error = signals ? std::string(tr("the signals are not run as rts_server.exe runs them")) : std::string(tr("the route's signals did not load"));
        return false;
    }
    signals->set_defaults_from_state();
    return true;
}

bool GameServer::set_signal_type_shown(const std::string_view type, const bool on, std::size_t& count, std::string& error) {
    auto* signals = impl_->signals;
    count = 0;
    if (!signals || !signals->dispatched()) {
        error = signals ? std::string(tr("the signals are not run as rts_server.exe runs them")) : std::string(tr("the route's signals did not load"));
        return false;
    }
    const auto wanted = lower_text(type);
    std::set<std::uint32_t> units;
    for (const auto& head : signals->heads()) {
        if (!head.type || lower_text(head.type->name) != wanted) continue;
        if (const auto unit = signals->unit_of_item(head.track_item)) units.insert(*unit);
    }
    if (units.empty()) {
        error = trf("no signal of type %s", std::string(type).c_str());
        return false;
    }
    signals->set_shown_as_normal(type, on);
    count = units.size();
    return true;
}

bool GameServer::control_signal_unit(const net::SignalControl& control, std::string& error) {
    auto* signals = impl_->signals;
    if (!signals || !signals->dispatched()) {
        error = signals ? std::string(tr("the signals are not run as rts_server.exe runs them")) : std::string(tr("the route's signals did not load"));
        return false;
    }
    if (control.unit >= signals->unit_count()) {
        error = trf("no signal unit %u", static_cast<unsigned>(control.unit));
        return false;
    }
    if (lit_by_zone(*signals, control.unit, error)) return false;
    const auto mode = static_cast<int>(control.mode);
    if (mode == 1 || mode == 2) {
        signals->set_unit_mode(control.unit, mode == 1 ? simulation::UnitMode::open : simulation::UnitMode::automatic);
    } else if (control.aspect <= static_cast<std::uint16_t>(formats::SignalAspect::failed)) {
        signals->hold_aspect(control.unit, static_cast<formats::SignalAspect>(control.aspect), control.pinned != 0);
    } else {
        error = trf("no aspect %u", static_cast<unsigned>(control.aspect));
        return false;
    }
    return true;
}

bool GameServer::restore_signal_defaults(std::string& error) {
    auto* signals = impl_->signals;
    if (!signals || !signals->dispatched()) {
        error = signals ? std::string(tr("the signals are not run as rts_server.exe runs them")) : std::string(tr("the route's signals did not load"));
        return false;
    }
    for (std::uint32_t unit = 0; unit < signals->unit_count(); ++unit)
        if (!signals->unit_lit(unit)) signals->restore_defaults(unit);
    return true;
}

bool GameServer::invitation_light(const std::uint32_t item) const {
    const auto* signals = impl_->signals;
    if (!signals || !signals->dispatched()) return true;
    const auto unit = signals->unit_of_item(item);
    return !unit || !simulation::invitation_lamps(signals->heads(), signals->unit_heads(*unit), signals->config()).missing();
}

std::string GameServer::signal_report(const std::uint32_t item) const {
    const auto* signals = impl_->signals;
    if (!signals) return tr("the route's signals did not load");
    std::string text = trf("signal %u: ", static_cast<unsigned>(item));
    if (!signals->dispatched()) {
        for (const auto& head : signals->heads()) {
            if (head.track_item != item) continue;
            text += formats::to_string(head.aspect());
            text += ' ';
        }
        return text;
    }
    const auto unit = signals->unit_of_item(item);
    if (!unit) return trf("no signal on item %u", static_cast<unsigned>(item));
    text += trf("unit %u, ", static_cast<unsigned>(*unit));
    text += mode_name(signals->unit_mode(*unit));
    text += ", ";
    text += formats::to_string(signals->unit_aspect(*unit));
    if (signals->unit_pinned(*unit)) text += tr(" (the dispatcher's)");
    if (const auto value = signals->defaults(*unit)) {
        text += tr("; default ");
        text += mode_name(value->mode);
        if (value->mode == simulation::UnitMode::manual) text += trf(" at %s", formats::to_string(value->aspect));
    } else {
        text += tr("; no defaults");
    }
    std::string types;
    for (const auto h : signals->unit_heads(*unit)) {
        if (const auto* type = signals->heads()[h].type) types += (types.empty() ? "" : ", ") + type->name;
    }
    if (!types.empty()) text += "; " + types;
    return text;
}

std::size_t GameServer::farewell() {
    std::size_t told = 0;
    for (auto& [uid, user] : impl_->users) {
        if (!user.v2 || !user.connection) continue;
        transport_.send_message(user.connection, static_cast<std::uint32_t>(net::v2::MessageType::bye),
                                net::v2::encode(net::v2::Bye{.reason = net::v2::ByeReason::server_stops, .text = tr("the server stops")}));
        transport_.close(user.connection);
        ++told;
    }
    return told;
}

bool GameServer::kick(const std::string_view nick, std::string& error) {
    auto* user = impl_->user_named(net::from_utf8(nick));
    if (!user || !user->connection) {
        error = trf("no player %s connected", std::string(nick).c_str());
        return false;
    }
    let_go(user->connection, user->v2, net::v2::ByeReason::kicked, tr("kicked by the server"));
    return true;
}

void GameServer::let_go(const ConnectionId connection, const bool v2, const net::v2::ByeReason reason, const std::string& text,
                        const std::uint16_t rts_code) {
    if (connection == 0 || !impl_->dropped.insert(connection).second) return;
    if (v2) {
        transport_.drop(connection, net::v2::encode(net::v2::Bye{.reason = reason, .text = text}),
                        static_cast<std::uint32_t>(net::v2::MessageType::bye));
    } else {
        transport_.drop(connection, rts_code != 0 ? code_only(rts_code) : net::Bytes{});
    }
}

std::uint32_t GameServer::newest_revision() const noexcept {
    return options_.newest_revision != 0 ? std::min(options_.newest_revision, net::v2::revision) : net::v2::revision;
}

void GameServer::train_sound(User& user, const net::v2::TrainSound& sound, const net::ByteView body) {
    auto& impl = *impl_;
    const auto id = P(Package::sound_values);
    // Its cars' packages, as one of them would come.
    net::Bytes packages;
    std::vector<net::Bytes> bodies;
    for (const auto& c : sound.cars) {
        bodies.push_back(net::encode_sound_values(
            {.train = sound.train, .car = c.car, .slot = c.slot, .vars = c.vars, .travelled = c.travelled, .volume = c.volume}));
        const auto one = framed(id, bodies.back());
        packages.insert(packages.end(), one.begin(), one.end());
    }
    if (const auto why = writer_refusal(user, id, bodies.front()); !why.empty()) {
        ++impl.refused[user.id];
        auto& told = impl.refusals_told[{user.id, id}];
        if (told == 0.0 || impl.now - told >= 60.0) {
            told = impl.now;
            impl.note(trf("%s: 0x%04X %s refused: %s", utf8(user.nick).c_str(), static_cast<unsigned>(id), std::string(net::package_name(id)).c_str(),
                          why.c_str()));
        }
        return;
    }
    auto* t = impl.train(sound.train);
    if (!t) return;
    if (sound.version != 0 && t->version != 0 && (sound.version != t->version || structure_hash(t->record.cars) != t->structure_hash)) {
        ++impl.stale[user.id];
        auto& told = impl.stale_told[{user.id, id}];
        if (told == 0.0 || impl.now - told >= 60.0) {
            told = impl.now;
            impl.note(trf("%s: 0x%04X %s for train %u as of version %llu dropped: its cars changed since (version %llu)", utf8(user.nick).c_str(),
                          static_cast<unsigned>(id), std::string(net::package_name(id)).c_str(), static_cast<unsigned>(sound.train),
                          static_cast<unsigned long long>(sound.version), static_cast<unsigned long long>(t->version)));
        }
        return;
    }
    for (const auto& b : bodies) keep_look(*t, id, b);
    send_train_sound(*t, net::Bytes(body.begin(), body.end()), packages, user.id, true);
}

void GameServer::send_train_sound(const Train& t, const net::Bytes& message, const net::Bytes& packages, const std::uint32_t except,
                                  const bool ranged) {
    auto& impl = *impl_;
    const auto at = ranged ? impl.where(t) : std::nullopt;
    for (auto& [uid, other] : impl.users) {
        if (uid == except || !other.playing || !other.connection) continue;
        if (at) {
            const auto there = other.where();
            const auto asked = impl.asked.find({t.record.id, uid});
            const bool answer = asked != impl.asked.end() && asked->second >= impl.now;
            if (!answer && there && std::hypot(at->x - there->x, at->z - there->z) > look_range) continue;
        }
        if (other.v2 && other.revision >= net::v2::train_sound_revision) {
            transport_.send_message(other.connection, static_cast<std::uint32_t>(net::v2::MessageType::train_sound), message);
        } else {
            transport_.send(other.connection, packages);
        }
    }
}

bool GameServer::set_route(const std::uint32_t train, const std::vector<std::vector<std::uint32_t>>& stops, std::string& result,
                           const RouteKind kind) {
    auto& impl = *impl_;
    impl.route_busy = false;
    auto* t = impl.train(train);
    if (!t || !t->run.train || !t->run.train->placed()) {
        result = t ? trf("train %u is not on the server's track", train) : trf("no train %u", train);
        return false;
    }
    if (!impl.signals) {
        result = tr("the route's signals did not load");
        return false;
    }
    if (stops.empty()) {
        result = tr("no signal to run to");
        return false;
    }
    // Where each candidate head stands (the direction it protects).
    const auto& heads = impl.signals->heads();
    const auto places = [&](const std::vector<std::uint32_t>& items) {
        std::vector<simulation::TrackLocation> out;
        for (const auto& head : heads) {
            if (!head.placed) continue;
            if (std::find(items.begin(), items.end(), head.track_item) != items.end()) out.push_back({head.node, head.offset, head.forward});
        }
        return out;
    };
    // From the end it runs from (its driver's cab end, standing), else the
    // other one.
    std::vector<std::pair<simulation::TrackLocation, bool>> starts; // where, from the rear
    for (const bool rear : {t->rear_first(), !t->rear_first()})
        if (const auto end = t->end_facing(rear)) starts.emplace_back(*end, rear);
    std::optional<simulation::TrainRoute> best;
    bool from_rear = false;
    for (std::size_t which = 0; which < starts.size(); ++which) {
        const auto& start = starts[which].first;
        simulation::PathPlan plan;
        plan.name = "route";
        plan.start = start;
        bool reached = true;
        for (std::size_t i = 0; i < stops.size() && reached; ++i) {
            // The nearest of the stop's heads from where the plan has got to.
            std::optional<simulation::TrackLocation> chosen;
            double shortest = 0.0;
            for (const auto& place : places(stops[i])) {
                auto trial = plan;
                trial.points.push_back({.kind = simulation::PlanPointKind::end, .node = place.node, .offset = place.offset,
                                        .avoid = impl.occupied_by_others(train)});
                const auto route = simulation::build_route(impl.network, trial);
                if (!route.ok() || route.legs.size() != 1) continue;
                const double length = route.legs[0].length();
                if (!chosen || length < shortest) {
                    chosen = place;
                    shortest = length;
                }
            }
            if (!chosen) {
                reached = false;
                break;
            }
            if (!plan.points.empty()) plan.points.back().kind = simulation::PlanPointKind::via;
            plan.points.push_back({.kind = simulation::PlanPointKind::end, .node = chosen->node, .offset = chosen->offset,
                                   .avoid = impl.occupied_by_others(train)});
        }
        if (!reached) continue;
        auto route = simulation::build_route(impl.network, plan);
        if (route.ok() && route.legs.size() == 1) {
            best = std::move(route);
            from_rear = starts[which].second;
            break;
        }
    }
    if (!best) {
        result = trf("no free way from train %s to the signal", impl.train_label(train).c_str());
        return false;
    }
    // The other trains on it, by its kind (Impl::fit_to_occupancy): a
    // train standing on it passes by itself, the route waits for it.
    auto leg = best->legs[0];
    // By the invitation signal: each train signal of the way needs the light for it (no wait for that).
    if (kind == RouteKind::invitation)
        if (const auto without = impl.no_invitation_light(leg)) {
            result = trf("signal %s has no invitation light", without->c_str());
            return false;
        }
    if (const auto why = impl.fit_to_occupancy(train, leg, kind)) {
        result = *why;
        impl.route_busy = true;
    } else if (hold_leg(train, leg, from_rear, result, kind == RouteKind::shunting, kind == RouteKind::invitation)) {
        impl.waiting_routes.erase(train);
        if (kind == RouteKind::shunting) result += tr(" (shunting order)");
        else if (kind == RouteKind::invitation) result += tr(" (by the invitation signal)");
        return true;
    }
    // Its junctions on another train's route or under a train: it waits for
    // them (set when they are free), as RTS's queued routes do.
    if (!impl.route_busy) return false;
    if (impl.retrying_route) impl.retry_leg = leg;
    if (!impl.retrying_route) {
        impl.waiting_routes[train] = {.stops = stops, .kind = kind, .why = result, .since = impl.now, .owner = t->owner, .leg = leg};
        result = trf("train %s's route waits (%s): it is set when the way is free", impl.train_label(train).c_str(), result.c_str());
        impl.note(result);
        return true;
    }
    return false;
}

bool GameServer::hold_leg(const std::uint32_t train, const simulation::RouteLeg& leg, const bool from_rear, std::string& result,
                          const bool shunting, const bool invitation) {
    auto& impl = *impl_;
    impl.way_as_shunting = false;
    impl.requests.erase(train); // set_requested_route keeps its own after
    // By the invitation signal: no signal of the way without the light for it, whoever asks.
    if (invitation)
        if (const auto without = impl.no_invitation_light(leg)) {
            result = trf("signal %s has no invitation light", without->c_str());
            impl.route_busy = false;
            return false;
        }
    // Its junctions and the routes coming the other way (Impl::leg_blocked).
    bool busy = false;
    if (const auto why = impl.leg_blocked(train, leg, busy)) {
        result = *why;
        impl.route_busy = busy;
        return false;
    }
    // One route system: the interlocking is asked for the way; what it has
    // of it is not thrown, held or opened here.
    std::string interlocking;
    if (impl.route_system) {
        const auto kind = shunting ? RouteKind::shunting : invitation ? RouteKind::invitation : RouteKind::train;
        const auto asked = impl.route_system->set_way(train, leg, kind, is_free_route(train));
        impl.way_as_shunting = !asked.ok && asked.as_shunting;
        if (!asked.ok) {
            result = asked.text;
            impl.route_busy = false;
            return false;
        }
        interlocking = asked.text;
        impl.way_text = asked.text;
    }
    std::size_t thrown = 0;
    Impl::HeldRoute held{.leg = leg, .rear_first = from_rear, .shunting = shunting, .invitation = invitation};
    // A shunting order: the train's signal mode SHUNT (as an activity's
    // SetSignalMode), its shunting heads obeyed, till the route ends.
    if (shunting && impl.signals) {
        if (const auto* t = impl.train(train); t && t->run.train) {
            held.sim_train = t->run.train->id();
            impl.signals->set_train_settings(held.sim_train,
                                            simulation::TrainSignalSettings{.mode = simulation::SignalMode::shunt, .obey_shunting = true});
        }
    }
    for (const auto& j : leg.junctions) {
        const auto* state = impl.network.junction(j.junction);
        if (!state) continue;
        if (impl.interlocked(j.junction)) continue;
        if (state->selected != j.branch) {
            if (!impl.network.throw_junction(j.junction, j.branch)) {
                result = trf("junction %u could not be thrown", j.junction);
                if (impl.route_system) impl.route_system->cancel_way(train);
                return false;
            }
            ++thrown;
            const auto bytes = junction_package({.index = j.junction - 1, .branch = j.branch,
                                                 .lock = static_cast<std::uint8_t>(impl.locked.contains(j.junction) ? 1 : 0)});
            for (auto& [_, user] : impl.users) {
                if (user.playing && user.connection) transport_.send(user.connection, bytes);
            }
        }
        held.junctions.emplace_back(j.junction, j.distance);
    }
    const auto count = held.junctions.size();
    held.sent = static_cast<float>(leg.length());
    // The old route's junctions this one does not run over stay held a
    // while when its train could still run onto them; those it does are
    // its own.
    if (const auto old = impl.routes.find(train); old != impl.routes.end()) {
        impl.release_route(train, old->second, &held);
        impl.replace_route(held, old->second);
    } else {
        impl.open_signals(held);
    }
    impl.trim_releasing(train, held);
    impl.tell_new_releasing();
    const auto opened = held.opened.size();
    impl.routes[train] = std::move(held);
    if (is_free_route(train)) return true; // hold_free_leg names and tells it
    route_supply(train, leg);
    send_route_left(train, static_cast<float>(leg.length()), from_rear);
    result = trf("train %s's route: %.0f m, %zu junctions (%zu thrown), held until its rear has passed them, %zu signals opened",
                 impl.train_label(train).c_str(), leg.length(), count, thrown, opened);
    if (impl.route_system) result = trf("train %s's route: %.0f m; %s", impl.train_label(train).c_str(), leg.length(), interlocking.c_str());
    impl.note(result);
    return true;
}

// «Ток по маршруту» (testers 2026-12-18, as RTS's dispatcher): a train's
// route over a station of two kinds of current gives the pieces of track it
// runs over its engines' current (Electrification::supply_route); each
// change goes to everyone as 0x4645 and into the snapshot of those who join
// later. The pieces keep it till a route of a train on the other current.
void GameServer::route_supply(const std::uint32_t train, const simulation::RouteLeg& leg) {
    auto& impl = *impl_;
    const auto* t = impl.train(train);
    if (!impl.electro || !t || !t->run.train) return;
    const auto changed = impl.electro->supply_route(leg, 0.0, leg.length(), *t->run.train);
    if (changed.empty()) return;
    for (const auto& c : changed) {
        const auto source = static_cast<std::int16_t>(c.source);
        impl.piece_told[static_cast<std::uint64_t>(c.node) << 32 | c.piece] = source;
        const auto bytes = framed(P(Package::piece_supply), net::encode_piece_supply({.node = c.node, .piece = c.piece, .source = source, .keep = 1}));
        for (auto& [_, user] : impl.users)
            if ((user.playing || user.console) && user.connection) transport_.send(user.connection, bytes);
    }
    impl.note(trf("train %s's route: %zu pieces of track at a station of two kinds of current switched to its engines' current",
                  impl.train_label(train).c_str(), changed.size()));
}

std::vector<simulation::CarPlacement> GameServer::train_cars(const std::uint32_t train) const {
    const auto it = impl_->trains.find(train);
    if (it == impl_->trains.end() || !it->second.run.train || !it->second.run.train->placed()) return {};
    return it->second.run.train->car_ends();
}

std::optional<simulation::TrackLocation> GameServer::train_end(const std::uint32_t train, const bool rear) const {
    const auto it = impl_->trains.find(train);
    if (it == impl_->trains.end() || !it->second.run.train || !it->second.run.train->placed()) return std::nullopt;
    const auto end = rear ? it->second.run.train->rear_end() : it->second.run.train->front_end();
    if (!end) return std::nullopt;
    return simulation::TrackLocation{end->node(), end->offset(), rear ? !end->forward() : end->forward()};
}

std::optional<simulation::RouteLeg> GameServer::route_leg(const std::uint32_t train) const {
    const auto it = impl_->routes.find(train);
    if (it == impl_->routes.end()) return std::nullopt;
    return it->second.leg;
}

std::vector<std::uint32_t> GameServer::route_junctions(const std::uint32_t train) const {
    std::vector<std::uint32_t> out;
    if (const auto it = impl_->routes.find(train); it != impl_->routes.end()) {
        for (const auto& [node, _] : it->second.junctions) out.push_back(node);
    }
    return out;
}

GameServer::RoutePreview GameServer::preview_route(const std::uint32_t train, const RouteRequest& request) const {
    const auto& impl = *impl_;
    RoutePreview out;
    // A route without a train (train 0): from its start signal.
    const bool free = train == 0;
    const simulation::Train* sim = nullptr;
    if (free) {
        if (!request.from) {
            out.error = tr("no start signal set");
            return out;
        }
        if (!impl.signal_at(*request.from, 1.0)) {
            out.error = tr("no signal stands at the start facing that way");
            return out;
        }
    } else {
        const auto it = impl.trains.find(train);
        if (it == impl.trains.end() || !it->second.run.train || !it->second.run.train->placed()) {
            out.error = trf("train %u is not on the server's track", train);
            return out;
        }
        sim = it->second.run.train.get();
    }
    if (!request.end) {
        out.error = tr("no end set");
        return out;
    }
    const auto avoid = impl.occupied_by_others(train);
    // The start: the train's head (its rear, `rear`), or the signal.
    const auto start = [&](const bool rear) -> std::optional<simulation::TrackLocation> {
        if (free) return request.from;
        const auto end = rear ? sim->rear_end() : sim->front_end();
        if (!end) return std::nullopt;
        return simulation::TrackLocation{end->node(), end->offset(), rear ? !end->forward() : end->forward()};
    };
    // The junctions the train's own route (or one it gave up) holds ahead of
    // it as they stand (not passed, the routes given up): a new way runs
    // over them so where it can (testers 2026-12-10, Ильичевск-1: the
    // shortest way went through another track, a junction just ahead of the
    // train thrown). The dispatcher's chosen branches first.
    std::map<std::uint32_t, std::uint32_t> held;
    if (!free) {
        const auto keep = [&](const std::uint32_t node) {
            if (const auto* state = impl.network.junction(node)) held.emplace(node, state->selected);
        };
        if (const auto own = impl.routes.find(train); own != impl.routes.end()) {
            for (const auto& [node, at] : own->second.junctions)
                if (impl.not_passed(train, own->second, at)) keep(node);
        }
        for (const auto& r : impl.releasing) {
            if (r.train != train) continue;
            for (const auto& [node, _] : r.route.junctions) keep(node);
        }
        for (const auto& [node, branch] : request.branches) held[node] = branch;
    }
    // The way from there, with the other trains' tracks avoided or not and
    // the chosen branches or not (and the held ones or not).
    const auto attempt = [&](const bool rear, const bool keep_avoid, const bool keep_branches, const bool keep_held = false,
                             const std::vector<simulation::TrackLocation>* points = nullptr) -> std::optional<simulation::TrainRoute> {
        const auto from = start(rear);
        if (!from) return std::nullopt;
        simulation::PathPlan plan;
        plan.name = "route";
        plan.start = *from;
        const std::map<std::uint32_t, std::uint32_t> branches = keep_held       ? held
                                                                : keep_branches ? request.branches
                                                                                : std::map<std::uint32_t, std::uint32_t>{};
        const std::set<std::uint32_t> away = keep_avoid ? avoid : std::set<std::uint32_t>{};
        for (const auto& v : points ? *points : request.via)
            plan.points.push_back({.kind = simulation::PlanPointKind::via, .node = v.node, .offset = v.offset, .branches = branches, .avoid = away});
        plan.points.push_back(
            {.kind = simulation::PlanPointKind::end, .node = request.end->node, .offset = request.end->offset, .branches = branches, .avoid = away});
        // The points in the order the way runs, whatever order they were marked in.
        return simulation::build_route(impl.network, simulation::order_points(impl.network, std::move(plan)));
    };
    const auto found = [](const std::optional<simulation::TrainRoute>& route) {
        return route && route->ok() && route->legs.size() == 1 && route->legs[0].length() > 0.5;
    };
    auto built = held.size() > request.branches.size() ? attempt(request.rear_first, true, true, true) : std::nullopt;
    if (!found(built)) built = attempt(request.rear_first, true, true);
    if (!found(built)) {
        // Why not, as plainly as it can be told (a second, looser way for it;
        // 2026-12-03: "no free way" said nothing of what
        // was in the way).
        if (!start(request.rear_first)) {
            out.error = trf("train %s has no end on the track", impl.train_label(train).c_str());
        } else if (built && built->ok() && built->legs.size() == 1) {
            out.error = free ? tr("the end is at the start signal: set it farther") : tr("the end is where the train stands: set it farther");
        } else if (const auto loose = attempt(request.rear_first, false, true); found(loose)) {
            std::set<std::uint32_t> nodes;
            for (const auto& span : loose->legs[0].spans) nodes.insert(span.node);
            std::string names;
            for (const auto& [id, t] : impl.trains) {
                if (id == train || !t.run.train || !t.run.train->placed()) continue;
                const auto covered = impl.extent(*t.run.train);
                if (std::none_of(covered.begin(), covered.end(), [&](const auto& c) { return nodes.contains(c.node); })) continue;
                names += (names.empty() ? "" : ", ") + impl.train_label(id);
            }
            out.error = names.empty() ? std::string(tr("other trains stand on the way")) : trf("other trains stand on the way: %s", names.c_str());
            out.block = 2;
        } else if (!free && found(attempt(!request.rear_first, true, true))) {
            out.error = tr("the end is behind the train: turn the direction");
        } else if (!free && found(attempt(!request.rear_first, false, true))) {
            out.error = tr("the end is behind the train, and other trains stand on the way");
        } else if (!request.branches.empty() && found(attempt(request.rear_first, true, false))) {
            out.error = tr("the branches chosen at the junctions do not lead there");
        } else if (const std::vector<simulation::TrackLocation> straight; !request.via.empty() && found(attempt(request.rear_first, true, true, false, &straight))) {
            out.error = free ? tr("no track leads there from the signal through these points") : tr("no track leads there from the train through these points");
            // Those no way there passes even one at a time (a dead end, a track off to the side), by the
            // numbers they have on the map without a way: as they were marked.
            std::string off;
            for (std::size_t i = 0; request.via.size() > 1 && i < request.via.size(); ++i) {
                const std::vector single{request.via[i]};
                if (!found(attempt(request.rear_first, true, true, false, &single))) off += (off.empty() ? "" : ", ") + std::to_string(i + 1);
            }
            if (!off.empty()) out.error += trf(" (not on the way: %s)", off.c_str());
        } else {
            out.error = free ? tr("no track leads there from the signal (the way it faces)") : tr("no track leads there from the train");
        }
        return out;
    }
    // The other trains on it, by its kind: a train route refused onto an
    // occupied track, a shunting order or an invitation cut short of the cars.
    auto leg = built->legs[0];
    const auto kind = request.invitation ? RouteKind::invitation : request.shunting ? RouteKind::shunting : RouteKind::train;
    const double whole = leg.length();
    // By the invitation signal (as hold_leg takes the request: not a shunting order with the flag too):
    // each train signal of the way needs the light for it.
    if (request.invitation && !request.shunting)
        if (const auto without = impl.no_invitation_light(leg)) {
            out.error = trf("signal %s has no invitation light", without->c_str());
            return out;
        }
    if (const auto why = impl.fit_to_occupancy(train, leg, kind)) {
        out.error = *why;
        out.block = 2;
        return out;
    }
    // A shunting order or an invitation cut short of the cars on its track:
    // set so, and said (testers 2026-12-12: a route went onto the cars on
    // the track without a word that it was occupied).
    std::string occupied;
    if (kind != RouteKind::train && leg.length() < whole - 0.5)
        if (const auto met = impl.first_met(train, built->legs[0], free ? free_route_start : 0.0))
            occupied = trf("the track is occupied: the way stops %.0f m short of train %s's cars", stop_short, impl.train_label(met->train).c_str());
    out.ok = true;
    out.leg = std::move(leg);
    // A way that setting it would refuse now: said with it.
    bool busy = false;
    if (const auto why = impl.leg_blocked(train, out.leg, busy, &out.block)) out.warning = trf("cannot be set now: %s", why->c_str());
    else if (const auto own = free ? std::nullopt : impl.own_route_thrown(train, out.leg)) out.warning = trf("cannot be set now: %s", own->c_str());
    else if (impl.route_system) {
        const auto looked = impl.route_system->look_way(train, out.leg, kind, free);
        if (!looked.ok) {
            out.warning = trf("cannot be set now: %s", looked.text.c_str());
            out.block = looked.block;
        } else if (looked.waits) {
            out.warning = looked.text;
        }
    }
    if (!occupied.empty()) {
        out.warning = out.warning.empty() ? occupied : out.warning + "; " + occupied;
        if (out.block == 0) out.block = 2;
    }
    return out;
}

namespace {

// Whether two ways run over the same vector nodes the same way and pass
// their junctions by the same branches.
bool same_way(const simulation::RouteLeg& a, const simulation::RouteLeg& b) {
    if (a.spans.size() != b.spans.size() || a.junctions.size() != b.junctions.size()) return false;
    for (std::size_t i = 0; i < a.spans.size(); ++i) {
        if (a.spans[i].node != b.spans[i].node || a.spans[i].forward != b.spans[i].forward) return false;
    }
    for (std::size_t i = 0; i < a.junctions.size(); ++i) {
        if (a.junctions[i].junction != b.junctions[i].junction || a.junctions[i].branch != b.junctions[i].branch) return false;
    }
    return true;
}

} // namespace

bool GameServer::set_requested_route(const std::uint32_t train, const RouteRequest& request, std::string& result,
                                     const simulation::RouteLeg* shown) {
    auto preview = preview_route(train, request);
    if (!preview.ok) {
        result = preview.error;
        return false;
    }
    // The way the dispatcher saw is the way set, or nothing (a train moved
    // between the look and the click and the shortest way went elsewhere).
    if (shown && !same_way(*shown, preview.leg)) {
        result = tr("the way changed since it was shown: look at it again and confirm");
        return false;
    }
    if (const auto why = impl_->own_route_thrown(train, preview.leg)) {
        result = *why;
        return false;
    }
    // The old route freed first (an edit), kept if the new one cannot be set.
    // Its train approaching it, its junctions stay held as it was given up
    // (approach locking): the new one may run over them as they stand.
    std::optional<Impl::HeldRoute> old;
    const auto releasing_before = impl_->releasing.size();
    if (const auto it = impl_->routes.find(train); it != impl_->routes.end()) {
        old = std::move(it->second);
        impl_->release_route(train, *old, nullptr);
        impl_->close_signals(*old);
        old->opened.clear();
        old->shunt_units.clear();
        impl_->routes.erase(it);
    }
    if (!hold_leg(train, preview.leg, request.rear_first, result, request.shunting, request.invitation && !request.shunting)) {
        impl_->releasing.erase(impl_->releasing.begin() + static_cast<std::ptrdiff_t>((std::min)(releasing_before, impl_->releasing.size())),
                               impl_->releasing.end());
        if (old) {
            impl_->open_signals(*old);
            impl_->routes[train] = std::move(*old);
        }
        return false;
    }
    impl_->requests[train] = request;
    if (request.shunting) result += tr(" (shunting order)");
    else if (request.invitation) result += tr(" (by the invitation signal)");
    impl_->drop_waiting_route(train, tr("a route set on the map"));
    return true;
}

std::optional<std::uint32_t> GameServer::set_free_route(const RouteRequest& request, std::string& result, const simulation::RouteLeg* shown) {
    auto preview = preview_route(0, request);
    if (!preview.ok) {
        result = preview.error;
        return std::nullopt;
    }
    if (shown && !same_way(*shown, preview.leg)) {
        result = tr("the way changed since it was shown: look at it again and confirm");
        return std::nullopt;
    }
    const auto kind = request.shunting ? RouteKind::shunting : request.invitation ? RouteKind::invitation : RouteKind::train;
    const auto number = hold_free_leg(preview.leg, kind, result);
    if (number) impl_->requests[free_route_base + *number] = request;
    return number;
}

std::optional<std::uint32_t> GameServer::set_free_route(const std::vector<std::uint32_t>& start, const std::vector<std::vector<std::uint32_t>>& stops,
                                                        const RouteKind kind, std::string& result) {
    auto& impl = *impl_;
    if (!impl.signals) {
        result = tr("the route's signals did not load");
        return std::nullopt;
    }
    if (stops.empty()) {
        result = tr("no signal to run to");
        return std::nullopt;
    }
    // Where each candidate head stands (the direction it protects).
    const auto places = [&](const std::vector<std::uint32_t>& items) {
        std::vector<simulation::TrackLocation> out;
        for (const auto& head : impl.signals->heads()) {
            if (!head.placed) continue;
            if (std::find(items.begin(), items.end(), head.track_item) != items.end()) out.push_back({head.node, head.offset, head.forward});
        }
        return out;
    };
    const auto avoid = impl.occupied_by_others(0);
    // From each place the start's name has, to the nearest of each stop's in
    // turn; the shortest of those found.
    std::optional<simulation::RouteLeg> best;
    for (const auto& from : places(start)) {
        simulation::PathPlan plan;
        plan.name = "route";
        plan.start = from;
        bool reached = true;
        for (std::size_t i = 0; i < stops.size() && reached; ++i) {
            std::optional<simulation::TrackLocation> chosen;
            double shortest = 0.0;
            for (const auto& place : places(stops[i])) {
                auto trial = plan;
                trial.points.push_back({.kind = simulation::PlanPointKind::end, .node = place.node, .offset = place.offset, .avoid = avoid});
                const auto route = simulation::build_route(impl.network, trial);
                if (!route.ok() || route.legs.size() != 1 || route.legs[0].length() <= 0.5) continue;
                if (!chosen || route.legs[0].length() < shortest) {
                    chosen = place;
                    shortest = route.legs[0].length();
                }
            }
            if (!chosen) {
                reached = false;
                break;
            }
            if (!plan.points.empty()) plan.points.back().kind = simulation::PlanPointKind::via;
            plan.points.push_back({.kind = simulation::PlanPointKind::end, .node = chosen->node, .offset = chosen->offset, .avoid = avoid});
        }
        if (!reached) continue;
        const auto route = simulation::build_route(impl.network, plan);
        if (!route.ok() || route.legs.size() != 1) continue;
        if (!best || route.legs[0].length() < best->length()) best = route.legs[0];
    }
    if (places(start).empty()) {
        result = tr("no such start signal on the track");
        return std::nullopt;
    }
    if (!best) {
        result = tr("no free way from the start signal to the signal");
        return std::nullopt;
    }
    if (kind == RouteKind::invitation)
        if (const auto without = impl.no_invitation_light(*best)) {
            result = trf("signal %s has no invitation light", without->c_str());
            return std::nullopt;
        }
    if (const auto why = impl.fit_to_occupancy(0, *best, kind)) {
        result = *why;
        return std::nullopt;
    }
    return hold_free_leg(*best, kind, result);
}

std::optional<std::uint32_t> GameServer::hold_free_leg(const simulation::RouteLeg& leg, const RouteKind kind, std::string& result) {
    auto& impl = *impl_;
    if (leg.spans.empty()) {
        result = tr("no way");
        return std::nullopt;
    }
    const auto number = impl.next_free_route;
    const auto id = free_route_base + number;
    if (!hold_leg(id, leg, false, result, kind == RouteKind::shunting, kind == RouteKind::invitation)) return std::nullopt;
    ++impl.next_free_route;
    // Named by its start signal and the signal at its end (else its length).
    const auto& first = leg.spans.front();
    const auto& last = leg.spans.back();
    const auto from = impl.signal_at({first.node, first.from, first.forward}, 1.0).value_or("?");
    const auto to = impl.signal_at({last.node, last.to, last.forward}, 3.0);
    auto& held = impl.routes[id];
    held.label = to ? trf("No. %u (%s → %s)", number, from.c_str(), to->c_str()) : trf("No. %u (%s, %.0f m)", number, from.c_str(), leg.length());
    result = trf("route %s (no train): %.0f m, %zu junctions held, %zu signals opened; the first train onto it takes it", held.label.c_str(),
                 leg.length(), held.junctions.size(), held.opened.size() + held.shunt_units.size());
    if (impl.route_system)
        result = trf("route %s (no train): %.0f m; %s; the first train onto it takes it", held.label.c_str(), leg.length(), impl.way_text.c_str());
    if (kind == RouteKind::shunting) result += tr(" (shunting order)");
    else if (kind == RouteKind::invitation) result += tr(" (by the invitation signal)");
    impl.note(result);
    return number;
}

std::vector<GameServer::FreeRouteSummary> GameServer::free_routes() const {
    const auto& impl = *impl_;
    std::vector<FreeRouteSummary> out;
    for (const auto& [id, route] : impl.routes) {
        if (!is_free_route(id)) continue;
        FreeRouteSummary f{.number = id - free_route_base,
                           .label = route.label,
                           .train = route.bound ? route.bound : impl.taker(route),
                           .kind = route.shunting ? RouteKind::shunting : route.invitation ? RouteKind::invitation : RouteKind::train,
                           .leg = route.leg};
        if (const auto* t = impl.train(route.bound); t && t->run.train && t->run.train->placed()) {
            const auto trailing = route.rear_first ? t->run.train->front_end() : t->run.train->rear_end();
            if (const auto at = trailing ? route.leg.locate(trailing->node(), trailing->offset()) : std::nullopt) f.from = *at;
        }
        out.push_back(std::move(f));
    }
    if (impl.route_system)
        for (auto& s : impl.route_system->standing_routes())
            out.push_back({.number = net::console_standing_route_base + s.id, .label = std::move(s.label), .train = s.train, .kind = s.kind, .leg = std::move(s.leg)});
    return out;
}

bool GameServer::cancel_free_route(const std::uint32_t number, std::string& result) {
    auto& impl = *impl_;
    if (number > net::console_standing_route_base && impl.route_system) return impl.route_system->cancel_standing(number - net::console_standing_route_base, result);
    const auto id = free_route_base + number;
    const auto it = number == 0 ? impl.routes.end() : impl.routes.find(id);
    if (it == impl.routes.end()) {
        result = trf("no route No. %u without a train", number);
        return false;
    }
    auto& route = it->second;
    // Its train approaching it (the one that took it, else the first met
    // going back from its start signal), unable to stop short of it: its
    // junctions held a while.
    Impl::Releasing* held = nullptr;
    bool quick_held = false; // junctions held the few seconds of a cancel only
    if (route.bound != 0) {
        held = impl.release_route(route.bound, route, nullptr);
    } else if (const auto approach = impl.train_at_start(route); approach && !route.junctions.empty()) {
        // A train at its start signal (ЭЦ, testers 2026-12-10): the route
        // from it, and the ones after whose approach reaches back to it,
        // held their whole time; the rest release_quick (all of it without the delay).
        Impl::Releasing r{.train = approach->train, .route = route, .left = route.shunting ? release_shunting : release_train};
        r.route.rear_first = approach->rear_leads;
        r.route.opened.clear();
        r.route.shunt_units.clear();
        r.route.sim_train = 0;
        r.had_junctions = true;
        r.firm = true;
        const double limit = impl.release_delay ? impl.approached_end_from(route, 0.0) : 0.0;
        auto quick = r;
        quick.quick = true;
        quick.told = true;
        quick.left = release_quick;
        std::erase_if(r.route.junctions, [&](const auto& j) { return j.second >= limit; });
        std::erase_if(quick.route.junctions, [&](const auto& j) { return j.second < limit; });
        if (!quick.route.junctions.empty()) {
            impl.releasing.push_back(std::move(quick));
            quick_held = true;
        }
        if (!r.route.junctions.empty()) {
            impl.releasing.push_back(std::move(r));
            held = &impl.releasing.back();
        }
    }
    if (held) held->told = true; // said here
    const auto label = route.label;
    if (impl.route_system) impl.route_system->cancel_way(id);
    impl.close_signals(route);
    impl.requests.erase(id);
    impl.routes.erase(it);
    result = held ? trf("route %s (no train) cancelled, its signals closed; train %s approaches: junctions %s held %.0f s more", label.c_str(),
                        impl.train_label(held->train).c_str(), Impl::junction_list(held->route).c_str(), held->left)
                  : quick_held ? trf("route %s (no train) cancelled: its junctions free in %.0f s", label.c_str(), release_quick)
                               : trf("route %s (no train) cancelled: its junctions free", label.c_str());
    impl.note(result);
    return true;
}

std::optional<std::uint64_t> GameServer::train_sim_id(const std::uint32_t train) const {
    const auto it = impl_->trains.find(train);
    if (it == impl_->trains.end() || !it->second.run.train) return std::nullopt;
    return it->second.run.train->id();
}

std::optional<GameServer::RouteRequest> GameServer::route_request(const std::uint32_t train) const {
    if (!impl_->routes.contains(train)) return std::nullopt;
    const auto it = impl_->requests.find(train);
    if (it == impl_->requests.end()) return std::nullopt;
    return it->second;
}

bool GameServer::cancel_route(const std::uint32_t train, std::string& error) {
    if (is_free_route(train)) {
        std::string result;
        const bool ok = cancel_free_route(train - free_route_base, result);
        if (!ok) error = result;
        return ok;
    }
    if (impl_->waiting_routes.erase(train) && !impl_->routes.contains(train)) return true;
    const auto it = impl_->routes.find(train);
    if (it == impl_->routes.end()) {
        error = trf("train %u has no route", static_cast<unsigned>(train));
        return false;
    }
    const bool rear_first = it->second.rear_first;
    impl_->release_route(train, it->second, nullptr);
    impl_->tell_new_releasing();
    if (impl_->route_system) impl_->route_system->cancel_way(train);
    impl_->close_signals(it->second);
    impl_->routes.erase(it);
    send_route_left(train, -1.0f, rear_first);
    return true;
}

void GameServer::send_route_left(const std::uint32_t train, const float left, const bool rear_first) {
    auto& impl = *impl_;
    if (is_free_route(train)) return; // 0x4619 is a train's (a route without one: openrts_console_free_routes)
    if (auto* t = impl.train(train)) {
        if (left < 0.0f) t->record.route_left.reset();
        else t->record.route_left = std::pair<float, std::uint8_t>{left, static_cast<std::uint8_t>(rear_first ? 1 : 0)};
    }
    const auto bytes = package(P(Package::route_left), [&](net::WireWriter& w) {
        w.u32(train);
        w.f32(left);
        w.u8(rear_first ? 1 : 0);
    });
    for (auto& [_, user] : impl.users) {
        if (user.playing && user.connection) transport_.send(user.connection, bytes);
    }
}

bool GameServer::lay_route(const std::uint32_t train, const double length, const bool rear_first, std::string& result) {
    auto& impl = *impl_;
    auto* t = impl.train(train);
    if (!t || !t->run.train || !t->run.train->placed()) {
        result = t ? trf("train %u is not on the server's track", static_cast<unsigned>(train)) : trf("no train %u", static_cast<unsigned>(train));
        return false;
    }
    if (length <= 0.0) {
        result = tr("a route of no length");
        return false;
    }
    // From the head (the rear, running rear first), along the junctions as
    // they stand.
    const auto end = rear_first ? t->run.train->rear_end() : t->run.train->front_end();
    if (!end) {
        result = trf("train %s has no end on the track", impl.train_label(train).c_str());
        return false;
    }
    const simulation::TrackLocation start{end->node(), end->offset(), rear_first ? !end->forward() : end->forward()};
    simulation::TrackTraveller walk(impl.network, start.node, start.offset, start.forward);
    const auto moved = walk.move(length);
    if (moved.moved <= 0.0) {
        result = trf("no track ahead of train %u", static_cast<unsigned>(train));
        return false;
    }
    simulation::PathPlan plan;
    plan.name = "route";
    plan.start = start;
    simulation::PlanPoint point{.kind = simulation::PlanPointKind::end, .node = walk.node(), .offset = walk.offset()};
    for (const auto& pass : moved.junctions) point.through.push_back(pass.junction);
    plan.points.push_back(std::move(point));
    const auto built = simulation::build_route(impl.network, plan);
    if (!built.ok() || built.legs.size() != 1) {
        result = trf("the route could not be laid: %s", built.error.c_str());
        return false;
    }
    // One route system: held as every other way, the interlocking asked for it.
    if (impl.route_system) {
        if (!hold_leg(train, built.legs[0], rear_first, result)) return false;
        if (!impl.retrying_route) impl.drop_waiting_route(train, tr("another route laid"));
        return true;
    }
    Impl::HeldRoute held{.leg = built.legs[0], .rear_first = rear_first};
    for (const auto& j : held.leg.junctions) held.junctions.emplace_back(j.junction, j.distance);
    const auto count = held.junctions.size();
    held.sent = static_cast<float>(held.leg.length());
    held.send_at = impl.now + 0.5;
    if (const auto old = impl.routes.find(train); old != impl.routes.end()) {
        impl.release_route(train, old->second, &held);
        impl.replace_route(held, old->second);
    } else {
        impl.open_signals(held);
    }
    impl.trim_releasing(train, held);
    impl.tell_new_releasing();
    const auto opened = held.opened.size();
    impl.routes[train] = std::move(held);
    // «Ток по маршруту» for these routes too (testers 2026-12-21: a station
    // route's segment and the console's route by length are laid here, and
    // gave the pieces of track at a station of two kinds of current nothing;
    // only routes by signals did, hold_leg).
    route_supply(train, impl.routes[train].leg);
    send_route_left(train, static_cast<float>(impl.routes[train].leg.length()), rear_first);
    result = trf("train %s's route: %.0f m along the junctions as they stand%s, %zu junctions held, %zu signals opened",
                 impl.train_label(train).c_str(), impl.routes[train].leg.length(), moved.ok() ? "" : tr(" (to the end of the track)"), count, opened);
    impl.note(result);
    if (!impl.retrying_route) impl.drop_waiting_route(train, tr("another route laid"));
    return true;
}

void GameServer::set_weather(net::OpenrtsWeather weather) {
    auto& impl = *impl_;
    if (weather.weather > 3) weather.weather = 0;
    const bool changed = weather.dynamic != weather_.dynamic || weather.weather != weather_.weather || weather.seed != weather_.seed;
    weather_ = weather;
    weather_sent_ = impl.now;
    const auto bytes = framed(P(Package::openrts_weather), net::encode_openrts_weather(weather_));
    for (auto& [_, user] : impl.users) {
        if ((user.openrts || user.console) && user.playing && user.connection) transport_.send(user.connection, bytes);
    }
    if (changed) {
        static constexpr const char* names[] = {"clear", "snow", "rain", "thunderstorm"};
        impl.note(weather_.dynamic ? trf("weather: dynamic, seed %u", static_cast<unsigned>(weather_.seed)) : trf("weather: %s", tr(names[weather_.weather])));
    }
}

void GameServer::set_weather_effects(net::OpenrtsWeatherEffects effects) {
    auto& impl = *impl_;
    // Kept as a player takes them (decode_openrts_weather_effects).
    if (effects.strength > 5) effects.strength = 0;
    if (effects.wind > 1) effects.wind = 0;
    effects.amount = std::isfinite(effects.amount) ? std::clamp(effects.amount, 0.1f, 3.0f) : 1.0f;
    effects.wind_speed = std::isfinite(effects.wind_speed) ? std::clamp(effects.wind_speed, 0.0f, 40.0f) : 0.0f;
    effects.wind_from = std::isfinite(effects.wind_from) ? std::fmod(std::fmod(effects.wind_from, 360.0f) + 360.0f, 360.0f) : 270.0f;
    if (effects == options_.weather_effects) return;
    const auto before = options_.weather_effects;
    options_.weather_effects = effects;
    const auto bytes = framed(P(Package::openrts_weather_effects), net::encode_openrts_weather_effects(effects));
    for (auto& [_, user] : impl.users) {
        if ((user.openrts || user.console) && user.playing && user.connection) transport_.send(user.connection, bytes);
    }
    if (effects.strength != before.strength || (effects.strength == 4 && effects.amount != before.amount))
        impl.note(trf("rain and snow strength: %s", weather_strength_text(effects).c_str()));
    if (effects.wind != before.wind || (effects.wind && (effects.wind_speed != before.wind_speed || effects.wind_from != before.wind_from)))
        impl.note(trf("wind: %s", wind_text(effects).c_str()));
}

std::vector<StandingTrain> GameServer::standing_trains() const {
    std::vector<StandingTrain> out;
    for (const auto& [id, t] : impl_->trains) {
        if (!t.run.train || !t.run.train->placed()) continue;
        const auto front = t.run.train->front_end();
        if (!front) continue;
        StandingTrain s{.id = id, .number = t.number, .kind = t.record.kind, .subtype = t.record.subtype, .state = t.record.state,
                        .top_speed = t.record.top_speed, .node = front->node(), .offset = front->offset(), .forward = front->forward(),
                        .cars = t.record.cars};
        if (t.record.names) {
            s.name = (*t.record.names)[0];
            s.notes = (*t.record.names)[1];
        }
        if (t.owner) {
            if (const auto u = impl_->users.find(t.owner); u != impl_->users.end()) s.owner = u->second.nick;
        } else {
            s.owner = t.waiting_owner;
        }
        s.own_state = t.own_state;
        s.cargo = train_cargo(id);
        // Where its cars go, kept with them.
        for (std::size_t i = 0; impl_->destinations && i < t.record.cars.size(); ++i) {
            auto line = impl_->destinations->line_of(t.record.cars[i].lasting);
            if (line.empty()) continue;
            s.destinations.resize(t.record.cars.size());
            s.destinations[i] = std::move(line);
        }
        // What is set for its cars alone, kept with them.
        for (std::size_t i = 0; i < t.record.cars.size(); ++i) {
            auto fields = impl_->car_data.fields(t.record.cars[i].lasting);
            if (fields.members.empty()) continue;
            s.data.resize(t.record.cars.size());
            s.data[i] = core::json5::write(fields);
        }
        out.push_back(std::move(s));
    }
    return out;
}

std::vector<std::string> GameServer::car_names(const std::uint32_t train) const {
    std::vector<std::string> out;
    const auto* t = impl_->train(train);
    if (!t) return out;
    out.reserve(t->record.cars.size());
    for (const auto& car : t->record.cars) {
        auto name = utf8(car.file);
        if (const auto slash = name.find_last_of("\\/"); slash != std::string::npos) name.erase(0, slash + 1);
        if (const auto dot = name.rfind('.'); dot != std::string::npos && dot > 0) name.erase(dot);
        out.push_back(std::move(name));
    }
    return out;
}

const simulation::Train* GameServer::train_body(const std::uint32_t train) const {
    const auto* t = impl_->train(train);
    return t && t->run.train && t->run.train->placed() ? t->run.train.get() : nullptr;
}

std::vector<GameServer::TrainPlace> GameServer::train_places() const {
    std::vector<TrainPlace> out;
    const auto& impl = *impl_;
    for (const auto& [id, t] : impl.trains) {
        if (!t.run.train || !t.run.train->placed()) continue;
        const auto rear = t.run.train->rear_end();
        if (!rear) continue;
        TrainPlace p{.id = id, .number = t.number, .kind = t.record.kind, .subtype = t.record.subtype};
        const bool stepped_here = t.by_server || t.traffic_driven() || t.loose_here;
        p.stands = stepped_here ? std::abs(t.run.train->speed()) < 0.05 : t.record.stands || !t.moving();
        p.rear_first = t.rear_first();
        p.by_server = t.by_server || t.traffic_driven();
        p.speed = stepped_here ? std::abs(t.run.train->speed()) : t.record.pos ? std::abs(static_cast<double>(t.record.pos->speed)) : 0.0;
        if (t.owner != 0)
            if (const auto it = impl.users.find(t.owner); it != impl.users.end()) p.driver = utf8(it->second.nick);
        p.silent = !stepped_here && t.owner != 0 && !p.stands && (t.placed_at < 0.0 || impl.now - t.placed_at > place_timeout) &&
                   (t.motion_at < 0.0 || impl.now - t.motion_at > place_timeout);
        // What it is made of. The axles as the brakes count them (auto_mode.cpp: NumWheels / 2 from 8
        // wheels, NumWheels below that, 4 without it); the locomotive is the first vehicle with
        // traction from the end the train runs with (its cars lie from its front).
        p.length = t.run.train->length();
        p.mass = t.run.train->mass();
        const auto& cars = t.run.train->cars();
        p.cars = static_cast<std::uint32_t>(cars.size());
        bool all_known = !cars.empty();
        for (const auto& car : cars) {
            const auto* def = car.definition;
            if (!def) {
                all_known = false;
                continue;
            }
            p.axles += def->wheels >= 8 ? def->wheels / 2u : def->wheels > 0 ? def->wheels : 4u;
            if (def->engine) ++p.engines;
        }
        if (!all_known) p.axles = 0;
        for (std::size_t k = 0; k < cars.size() && p.loco.empty(); ++k) {
            const auto* def = cars[p.rear_first ? cars.size() - 1 - k : k].definition;
            if (def && def->engine) p.loco = def->display_name.empty() ? def->name : def->display_name;
        }
        // As Impl::extent walks it, with the way each node is run.
        auto node = rear->node();
        auto offset = rear->offset();
        bool forward = rear->forward();
        double remaining = t.run.train->length();
        for (int guard = 0; guard < 200 && remaining > 1e-6; ++guard) {
            const auto* info = impl.network.node(node);
            if (!info) break;
            const double available = forward ? info->length - offset : offset;
            const double take = (std::min)(available, remaining);
            p.spans.push_back(forward ? TrainPlace::Span{node, offset, offset + take, true} : TrainPlace::Span{node, offset - take, offset, false});
            remaining -= take;
            if (remaining <= 1e-6) break;
            simulation::MoveStop stop = simulation::MoveStop::completed;
            const auto step = simulation::next_vector_node(impl.network, node, forward, stop);
            if (!step) break;
            node = step->node;
            forward = step->forward;
            const auto* next = impl.network.node(node);
            offset = forward ? 0.0 : (next ? next->length : 0.0);
        }
        out.push_back(std::move(p));
    }
    return out;
}

std::vector<TrainSummary> GameServer::trains() const {
    std::vector<TrainSummary> out;
    for (const auto& [id, t] : impl_->trains) {
        TrainSummary s{.id = id, .number = t.number, .kind = t.record.kind, .cars = t.record.cars.size()};
        if (const auto route = impl_->routes.find(id); route != impl_->routes.end()) s.route_junctions = route->second.junctions.size();
        if (t.owner) {
            if (const auto it = impl_->users.find(t.owner); it != impl_->users.end()) s.owner = utf8(it->second.nick);
        }
        for (const auto& o : t.owners)
            if (const auto it = impl_->users.find(o.user); it != impl_->users.end()) s.owners.push_back(utf8(it->second.nick));
        s.by_server = t.by_server;
        s.engines.reserve(t.record.cars.size());
        for (const auto& car : t.record.cars) s.engines.push_back(car.kind != 0);
        s.placed = t.run.train && t.run.train->placed();
        s.stands = t.record.stands;
        s.rear_first = t.rear_first();
        s.subtype = t.record.subtype;
        s.category_by_hand = t.category_by_hand;
        s.state = t.record.state;
        if (t.record.pos) {
            s.speed = t.record.pos->speed;
            char text[64];
            std::snprintf(text, sizeof text, "node %u at %.1f m", t.record.pos->node, t.record.pos->offset);
            s.where = text;
        }
        out.push_back(std::move(s));
    }
    return out;
}

std::vector<UserSummary> GameServer::users() const {
    std::vector<UserSummary> out;
    for (const auto& [id, user] : impl_->users) {
        UserSummary s{.id = id, .nick = utf8(user.nick), .address = user.address, .connected = user.connection != 0, .playing = user.playing,
                      .console = user.console};
        s.openrts = user.openrts;
        s.helping = user.helping;
        s.asking = user.asking;
        s.v2 = user.v2;
        s.program = user.program;
        s.revision = user.revision;
        s.round_trip_ms = user.round_trip_ms;
        s.connection = user.connection;
        if (const auto r = impl_->refused.find(id); r != impl_->refused.end()) s.refused = r->second;
        if (const auto r = impl_->stale.find(id); r != impl_->stale.end()) s.stale = r->second;
        for (const auto& [tid, t] : impl_->trains) {
            if (t.owner == id) s.trains.push_back(tid);
            if (std::any_of(t.owners.begin(), t.owners.end(), [&](const Train::Owner& o) { return o.user == id; })) s.owns.push_back(tid);
        }
        // The camera's place as the route has it: its tile and the place in
        // it (x east, y up, z north, from the tile's middle).
        if (user.position && user.position->size() >= 28) {
            net::WireReader r(*user.position);
            r.skip(12);
            const auto tile_x = r.i16();
            const auto tile_z = r.i16();
            const auto x = r.f32();
            const auto y = r.f32();
            const auto z = r.f32();
            s.where = trf("camera at tile %d, %d (x %.0f, y %.0f, z %.0f)", static_cast<int>(tile_x), static_cast<int>(tile_z), static_cast<double>(x),
                          static_cast<double>(y), static_cast<double>(z));
            // How far it is from the user's trains.
            const auto at = user.where();
            for (const auto tid : s.trains) {
                const auto t = impl_->trains.find(tid);
                const auto there = t != impl_->trains.end() ? impl_->where(t->second) : std::nullopt;
                if (!at || !there) continue;
                s.where += trf(", %.0f m from train %u", std::hypot(at->x - there->x, at->z - there->z), tid);
            }
        }
        out.push_back(std::move(s));
    }
    return out;
}

bool GameServer::set_number(const std::uint32_t train, const std::uint32_t number, std::string& error) {
    auto& impl = *impl_;
    auto* t = impl.train(train);
    if (!t) {
        error = trf("no train %u", static_cast<unsigned>(train));
        return false;
    }
    if (number == 0) {
        error = tr("a train number is 1 or more");
        return false;
    }
    for (const auto& [id, other] : impl.trains) {
        if (id != train && other.number == number) {
            error = trf("train %u has number %u", static_cast<unsigned>(id), static_cast<unsigned>(number));
            return false;
        }
    }
    t->number = number;
    // A number of a passenger or freight range gives its category (testers
    // 2026-12-21): in the same 0x4605 as the number.
    recategorise(train, false);
    const auto info = info_package(t->record, t->number);
    for (auto& [_, user] : impl.users) {
        if (user.playing && user.connection) transport_.send(user.connection, info);
    }
    impl.note(trf("train %u is No. %u", static_cast<unsigned>(train), static_cast<unsigned>(number)));
    impl.next_console = 0.0;
    return true;
}

bool GameServer::set_names(const std::uint32_t train, std::u16string name, std::u16string notes, std::string& error) {
    auto& impl = *impl_;
    auto* t = impl.train(train);
    if (!t) {
        error = trf("no train %u", static_cast<unsigned>(train));
        return false;
    }
    if (name.empty() && notes.empty()) t->record.names.reset();
    else t->record.names = std::array<std::u16string, 2>{name, notes};
    const auto bytes = package(P(Package::train_names), [&](net::WireWriter& w) {
        w.u32(train);
        w.text_u32(name);
        w.text_u32(notes);
    });
    for (auto& [_, user] : impl.users) {
        if (user.playing && user.connection) transport_.send(user.connection, bytes);
    }
    impl.note(trf("train %u: name \"%s\", notes %zu characters", static_cast<unsigned>(train), utf8(name).c_str(), static_cast<std::size_t>(notes.size())));
    return true;
}

std::pair<std::u16string, std::u16string> GameServer::names(const std::uint32_t train) const {
    const auto it = impl_->trains.find(train);
    if (it == impl_->trains.end() || !it->second.record.names) return {};
    return {(*it->second.record.names)[0], (*it->second.record.names)[1]};
}

std::uint32_t GameServer::free_number() const {
    std::set<std::uint32_t> used;
    for (const auto& [_, t] : impl_->trains) used.insert(t.number);
    std::uint32_t number = 101;
    while (used.contains(number)) ++number;
    return number;
}

std::vector<std::string> GameServer::take_log() { return std::exchange(impl_->log, {}); }

void GameServer::log_line(std::string line) { impl_->note(std::move(line)); }

void GameServer::send_helper(const User& user, const net::HelperNote& note) {
    if (user.connection && user.openrts) transport_.send(user.connection, framed(P(Package::helper), net::encode_helper_note(note)));
}

void GameServer::send_host_rights(const User& user) {
    if (!user.connection || !user.openrts) return;
    transport_.send(user.connection, framed(P(Package::openrts_host_rights),
                                            net::encode_openrts_host_rights({.host = user.host, .assistant = user.assistant})));
}

void GameServer::end_helping(User& helper, const net::HelperState why, const bool keep_owner) {
    auto& impl = *impl_;
    const auto train = helper.helping ? helper.helping : helper.asking;
    if (!train) return;
    const bool was_helping = helper.helping != 0;
    const auto owner = was_helping ? helper.helping_owner : [&] {
        const auto* t = impl.train(train);
        return t ? t->owner : 0u;
    }();
    helper.helping = helper.asking = helper.helping_owner = 0;
    // A helper who helps no more has no seat in that train; an owner keeps
    // his (away, or his train's openRTS away).
    if (!keep_owner)
        if (auto* t = impl.train(train)) std::erase_if(t->owners, [&](const Train::Owner& c) { return c.user == helper.id; });
    const auto engineer = impl.users.find(owner);
    send_helper(helper, {.kind = net::HelperKind::helping, .train = train, .user = owner, .value = static_cast<std::uint8_t>(why),
                         .nick = engineer != impl.users.end() ? engineer->second.nick : std::u16string{}});
    if (engineer != impl.users.end()) {
        send_helper(engineer->second, {.kind = net::HelperKind::helper, .train = train, .user = helper.id, .value = 0, .nick = helper.nick});
    }
    const char* refused = why == net::HelperState::refused ? tr(" (refused)") : "";
    impl.note(was_helping ? trf("user %s helps no more on train %u%s", utf8(helper.nick).c_str(), static_cast<unsigned>(train), refused)
                          : trf("user %s does not help on train %u%s", utf8(helper.nick).c_str(), static_cast<unsigned>(train), refused));
}

void GameServer::start_helping(User& helper, const std::uint32_t train) {
    auto& impl = *impl_;
    const auto* t = impl.train(train);
    // A train the server runs: the server is its engineer (user 0); its
    // cab comes from here (send_own_cabs), the hand goes to its DLLs here.
    // An owner (openrts_feature_owners): told so, with the cab he sits in.
    const auto* entry = t && helper.owners() ? impl.train(train)->owner_entry(helper.id) : nullptr;
    const bool guest = !entry && helper.owners();
    const auto state = static_cast<std::uint8_t>(entry ? net::HelperState::owner
                                                 : guest ? ((helper.guest_rights & net::rights_controls) ? net::HelperState::guest_controls
                                                                                                         : net::HelperState::guest)
                                                         : net::HelperState::helping);
    const auto seat = entry ? entry->seat : guest ? helper.guest_seat : 0u;
    // A train the server runs: an owner given its controls before his watch
    // came has no seat yet; the car his openRTS last watched is his cab
    // (a coupling must not put him into another cab).
    auto by_server_seat = seat;
    if (t && t->by_server && by_server_seat == 0 && helper.watch_car != 0xFFFFFFFFu && helper.watch_car < t->record.cars.size())
        by_server_seat = t->record.cars[helper.watch_car].uid;
    if (t && t->by_server) {
        helper.asking = 0;
        helper.helping = train;
        helper.helping_owner = 0;
        helper.away_told = 0;
        send_helper(helper, {.kind = net::HelperKind::helping, .train = train, .user = 0, .value = state, .nick = u"сервер", .seat = by_server_seat});
        impl.note(trf("user %s at the controls of train %u, run by the server%s", utf8(helper.nick).c_str(), static_cast<unsigned>(train),
                      entry ? tr(" (an owner)") : ""));
        return;
    }
    if (!t || !t->owner) return;
    helper.asking = 0;
    helper.helping = train;
    helper.helping_owner = t->owner;
    helper.away_told = 0;
    const auto engineer = impl.users.find(t->owner);
    if (engineer == impl.users.end()) return;
    send_helper(helper, {.kind = net::HelperKind::helping, .train = train, .user = t->owner, .value = state, .nick = engineer->second.nick,
                         .seat = seat});
    send_helper(engineer->second, {.kind = net::HelperKind::helper, .train = train, .user = helper.id,
                                   .value = static_cast<std::uint8_t>(entry ? 2 : 1), .nick = helper.nick});
    impl.note(entry ? trf("user %s at the controls of %s's train %u (an owner)", utf8(helper.nick).c_str(), utf8(engineer->second.nick).c_str(),
                          static_cast<unsigned>(train))
                    : trf("user %s helps %s on train %u", utf8(helper.nick).c_str(), utf8(engineer->second.nick).c_str(), static_cast<unsigned>(train)));
}

std::uint8_t GameServer::rights_on(const Train& t, const User& user) const {
    const auto& impl = *impl_;
    if (t.owner == user.id) return net::rights_doors | net::rights_controls;
    for (const auto& o : t.owners)
        if (o.user == user.id) return net::rights_doors | net::rights_controls;
    std::uint8_t rights = 0;
    const auto of = [&](const std::uint32_t uid) {
        if (const auto u = impl.users.find(uid); u != impl.users.end())
            if (const auto g = u->second.grants.find(user.nick); g != u->second.grants.end()) rights |= g->second;
    };
    if (t.owner) of(t.owner);
    for (const auto& o : t.owners) of(o.user);
    return rights;
}

void GameServer::give_shares_up(User& user) {
    auto& impl = *impl_;
    user.away_told = 0;
    for (auto& [tid, t] : impl.trains) {
        if (!t.owner_entry(user.id)) continue;
        std::erase_if(t.owners, [&](const Train::Owner& o) { return o.user == user.id; });
        impl.note(trf("user %s owns train %u no more", utf8(user.nick).c_str(), static_cast<unsigned>(tid)));
    }
}

bool GameServer::add_owner(const std::uint32_t train, const std::string_view nick, const bool add, std::string& error) {
    auto& impl = *impl_;
    auto* t = impl.train(train);
    if (!t) {
        error = trf("no train %u", static_cast<unsigned>(train));
        return false;
    }
    auto* user = impl.user_named(net::from_utf8(nick));
    if (!user) {
        error = trf("no player %s", std::string(nick).c_str());
        return false;
    }
    if (!add) {
        if (!t->owner_entry(user->id)) {
            error = trf("%s is not one of its owners", std::string(nick).c_str());
            return false;
        }
        std::erase_if(t->owners, [&](const Train::Owner& o) { return o.user == user->id; });
        if (user->helping == train) end_helping(*user, net::HelperState::ended);
        if (user->away_told == train) user->away_told = 0;
        impl.note(trf("user %s owns train %u no more (the dispatcher)", std::string(nick).c_str(), static_cast<unsigned>(train)));
        return true;
    }
    if (!user->owners()) {
        error = trf("%s: an owner plays openRTS 0.53.8 or newer (else: helper)", std::string(nick).c_str());
        return false;
    }
    if (!t->by_server && !t->owner) {
        error = trf("nobody runs train %u: give it to a player first (assign)", static_cast<unsigned>(train));
        return false;
    }
    if (t->owner == user->id) {
        error = trf("%s runs it already", std::string(nick).c_str());
        return false;
    }
    if (t->owner_entry(user->id)) return true;
    give_shares_up(*user);
    end_helping(*user, net::HelperState::ended);
    t->owners.push_back({.user = user->id});
    impl.note(trf("user %s is an owner of train %u (the dispatcher)", std::string(nick).c_str(), static_cast<unsigned>(train)));
    check_helpers();
    return true;
}

void GameServer::check_helpers() {
    auto& impl = *impl_;
    // A handover that did not come in a minute (the player left, an old
    // openRTS): the cars stay as they are.
    std::erase_if(impl.handovers, [&](const auto& h) { return impl.now - h.second.asked > 60.0; });
    for (auto& [uid, user] : impl.users) {
        if (!user.helping && !user.asking) continue;
        auto* t = impl.train(user.helping ? user.helping : user.asking);
        const bool owner = t && user.owners() && t->owner_entry(uid) != nullptr;
        if (!t || (!t->owner && !t->by_server)) {
            end_helping(user, owner ? net::HelperState::owner_away : net::HelperState::ended, owner);
            if (owner) user.away_told = t->record.id;
        } else if (user.helping && !t->by_server && t->owner != user.helping_owner) {
            // Another runs it now: an owner at its controls again.
            const auto train = t->record.id;
            end_helping(user, net::HelperState::ended, owner);
            if (owner) start_helping(user, train);
        }
    }
    // Owners (openrts_feature_owners) in the game with nothing of their own
    // to drive, their train's openRTS (or the server) running it: at its
    // controls, in their cab; else told it stands (owner_away) once.
    std::set<std::uint32_t> hosts;
    for (const auto& [_, t] : impl.trains)
        if (t.owner) hosts.insert(t.owner);
    for (auto& [tid, t] : impl.trains) {
        if (t.owners.empty()) continue;
        const auto host = t.owner ? impl.users.find(t.owner) : impl.users.end();
        const bool runs = t.by_server || (host != impl.users.end() && host->second.connection && host->second.playing && host->second.openrts);
        for (const auto& o : t.owners) {
            const auto u = impl.users.find(o.user);
            if (u == impl.users.end()) continue;
            auto& user = u->second;
            if (!user.connection || !user.owners() || user.helping || user.asking || hosts.contains(user.id)) continue;
            if (runs) {
                start_helping(user, tid);
            } else if (user.away_told != tid) {
                user.away_told = tid;
                send_helper(user, {.kind = net::HelperKind::helping, .train = tid, .user = t.owner,
                                   .value = static_cast<std::uint8_t>(net::HelperState::owner_away),
                                   .nick = host != impl.users.end() ? host->second.nick : std::u16string{}, .seat = o.seat});
            }
        }
    }
}

bool GameServer::set_assistant(const std::string_view nick, const bool on, std::string& error) {
    auto& impl = *impl_;
    auto* user = impl.user_named(net::from_utf8(nick));
    if (!user) {
        error = trf("no player %s", std::string(nick).c_str());
        return false;
    }
    if (user->console) {
        error = trf("%s is a dispatcher console", std::string(nick).c_str());
        return false;
    }
    if (user->host) {
        error = trf("%s is the host", std::string(nick).c_str());
        return false;
    }
    if (user->assistant == on) return true;
    user->assistant = on;
    impl.note(on ? trf("user %s is an assistant host", utf8(user->nick).c_str())
                 : trf("user %s is no longer an assistant host", utf8(user->nick).c_str()));
    send_host_rights(*user);
    impl.next_console = 0.0;
    return true;
}

bool GameServer::set_helper(const std::string_view nick, const std::optional<std::uint32_t> train, std::string& error) {
    auto& impl = *impl_;
    auto* user = impl.user_named(net::from_utf8(nick));
    if (!user) {
        error = trf("no player %s", std::string(nick).c_str());
        return false;
    }
    if (!train) {
        if (!user->helping && !user->asking) {
            error = trf("%s helps nobody", std::string(nick).c_str());
            return false;
        }
        end_helping(*user, net::HelperState::ended);
        return true;
    }
    const auto* t = impl.train(*train);
    if (!t) {
        error = trf("no train %u", static_cast<unsigned>(*train));
        return false;
    }
    const auto engineer = t->owner ? impl.users.find(t->owner) : impl.users.end();
    if (engineer == impl.users.end()) {
        error = trf("nobody drives train %u", static_cast<unsigned>(*train));
        return false;
    }
    if (engineer->second.id == user->id) {
        error = trf("%s drives it", std::string(nick).c_str());
        return false;
    }
    if (!user->openrts || !engineer->second.openrts) {
        error = tr("helpers are openRTS's: both play openRTS (rts1.exe's helper link is not relayed yet)");
        return false;
    }
    // A newer openRTS: an owner of it, not a helper.
    if (user->owners()) return add_owner(*train, nick, true, error);
    end_helping(*user, net::HelperState::ended);
    start_helping(*user, *train);
    return true;
}

// ---- the dispatcher's segments: station routes (rts_server.exe 0x450B) -------------

std::string GameServer::Impl::derail_note(const Train& t, const std::vector<simulation::TrainEvent>& events) const {
    using simulation::DerailCause;
    if (events.empty() || !t.run.train) return {};
    const auto& train = *t.run.train;
    const auto& cars = train.cars();
    // The cars, as "3-10" or "3, 5" (counted from 1).
    std::vector<std::uint32_t> off;
    for (const auto& e : events) off.push_back(e.car + 1);
    std::sort(off.begin(), off.end());
    off.erase(std::unique(off.begin(), off.end()), off.end());
    std::string list;
    for (std::size_t i = 0; i < off.size();) {
        std::size_t j = i;
        while (j + 1 < off.size() && off[j + 1] == off[j] + 1) ++j;
        list += (list.empty() ? "" : ", ") + std::to_string(off[i]) + (j > i ? "-" + std::to_string(off[j]) : std::string());
        i = j + 1;
    }
    const auto nick = [&](const std::uint32_t user) {
        const auto it = users.find(user);
        return it != users.end() ? utf8(it->second.nick) : std::to_string(user);
    };
    const std::string whose = t.by_server ? (t.owner != 0 ? trf("the server runs it, %s drives", nick(t.owner).c_str()) : std::string(tr("the server runs it")))
                              : t.traffic_driven() ? std::string(tr("TRAFFIC"))
                              : t.owner == 0       ? std::string(tr("nobody's, the server keeps it"))
                                                   : trf("%s's", nick(t.owner).c_str());
    std::string line = trf("train %s (%s) derailed: cars %s", train_label(t.record.id).c_str(), whose.c_str(), list.c_str());
    // Why: what the first car went through; the rest followed it.
    const auto& first = events.front();
    const double kmh = std::abs(first.speed) * 3.6;
    const auto* car = first.car < cars.size() ? &cars[first.car] : nullptr;
    const auto* wagon = car ? car->definition : nullptr;
    const unsigned number = first.car + 1;
    switch (first.cause) {
    case DerailCause::hit:
        line += "; " + trf("car %u: a blow at its end of %.0f kN (it stands %.0f kN) at %.0f km/h", number, first.amount / 1000.0,
                           wagon ? wagon->derail_buffer_force / 1000.0 : 0.0, kmh);
        break;
    case DerailCause::curve: {
        // The speed the curve takes: the side force grows with v².
        const double takes = first.amount > 0.0f && wagon ? kmh * std::sqrt(wagon->derail_rail_force / first.amount) : 0.0;
        line += "; " + trf("car %u overturned in a curve of %.0f m at %.0f km/h (the curve takes %.0f km/h)", number, std::abs(first.radius), kmh, takes);
        if (limits) {
            const auto limit = limits->evaluate(train, t.run.speed_category());
            if (limit.current > 0.0f) line += "; " + trf("the limit there %.0f km/h", limit.current * 3.6);
        }
        break;
    }
    case DerailCause::neighbour:
        line += "; " + trf("car %u was pulled over by the car next to it at %.0f km/h", number, kmh);
        break;
    case DerailCause::track_end:
        line += "; " + trf("car %u ran off the track's end (an end of the line or no link on) at %.0f km/h", number, kmh);
        break;
    case DerailCause::pushed:
        line += "; " + trf("car %u was run into by the cars behind (%.0f kN) at %.0f km/h", number, first.amount / 1000.0, kmh);
        break;
    default:
        line += "; " + trf("car %u: the cause not known, at %.0f km/h", number, kmh);
        break;
    }
    bool followed = false;
    for (std::size_t i = 1; i < events.size(); ++i) followed = followed || events[i].car != first.car;
    if (followed) line += "; " + std::string(tr("the others followed it (run into by the cars behind, pulled over)"));
    // The junctions under it: their branch; one thrown by hand lately.
    std::string junctions;
    for (const auto node : net::junctions_under(network, train)) {
        const auto* state = network.junction(node);
        if (!state) continue;
        auto text = trf("%u on branch %u", node, state->selected);
        if (const auto it = thrown.find(node); it != thrown.end() && now - it->second.at < 120.0)
            text += " " + trf("(thrown %.0f s ago by %s)", now - it->second.at, it->second.by.c_str());
        junctions += (junctions.empty() ? "" : ", ") + text;
    }
    line += "; " + (junctions.empty() ? std::string(tr("no junction under it")) : trf("junctions under it: %s", junctions.c_str()));
    // The trains near: the nearest car end of each to the first car.
    const auto here = train.placements();
    if (first.car < here.size()) {
        const auto& p = here[first.car];
        const double cx = p.front.tile_x * 2048.0 + (p.front.x + p.rear.x + (p.rear.tile_x - p.front.tile_x) * 2048.0) * 0.5;
        const double cz = p.front.tile_z * 2048.0 + (p.front.z + p.rear.z + (p.rear.tile_z - p.front.tile_z) * 2048.0) * 0.5;
        std::vector<std::pair<double, std::uint32_t>> near;
        for (const auto& [tid, other] : trains) {
            if (&other == &t || !other.run.train || !other.run.train->placed()) continue;
            double best = 1.0e30;
            for (const auto& e : other.run.train->car_ends()) {
                for (const auto* point : {&e.front, &e.rear}) {
                    const double dx = point->tile_x * 2048.0 + point->x - cx, dz = point->tile_z * 2048.0 + point->z - cz;
                    best = (std::min)(best, dx * dx + dz * dz);
                }
            }
            if (best < 200.0 * 200.0) near.emplace_back(std::sqrt(best), tid);
        }
        std::sort(near.begin(), near.end());
        std::string text;
        for (std::size_t i = 0; i < near.size() && i < 4; ++i) {
            const auto* other = this->train(near[i].second);
            const double speed = other && other->run.train ? std::abs(other->run.train->speed()) * 3.6 : 0.0;
            text += (text.empty() ? "" : ", ") + trf("%s %.0f m off at %.0f km/h", train_label(near[i].second).c_str(), near[i].first, speed);
        }
        line += "; " + (text.empty() ? std::string(tr("no train within 200 m")) : trf("trains near: %s", text.c_str()));
    }
    return line;
}

std::set<std::uint32_t> GameServer::Impl::occupied_by_others(const std::uint32_t train) const {
    std::set<std::uint32_t> out;
    for (const auto& [id, t] : trains) {
        if (id == train || !t.run.train || !t.run.train->placed()) continue;
        for (const auto& c : extent(*t.run.train)) out.insert(c.node);
    }
    return out;
}

void GameServer::set_station_routes(const StationRoutes* routes) noexcept {
    impl_->station_routes = routes;
}

namespace {

constexpr double stretch_reach = 50000.0; // m: as far as rts_server.exe looks (0x40D1D8, 0x436510)

} // namespace

std::optional<std::uint32_t> GameServer::add_segment(const SegmentRequest& request, std::string& error) {
    auto& impl = *impl_;
    if (!impl.station_routes || impl.station_routes->routes().empty()) {
        error = tr("the route database has no station routes");
        return std::nullopt;
    }
    const auto route = impl.station_routes->route_index(request.route);
    if (!route) {
        error = trf("no station route %u", static_cast<unsigned>(request.route));
        return std::nullopt;
    }
    // 0x469804: the train.
    const auto* t = impl.train(request.train);
    if (!t) {
        error = trf("no train %u", static_cast<unsigned>(request.train));
        return std::nullopt;
    }
    if (!t->run.train || !t->run.train->placed()) {
        error = trf("train %u is not on the server's track", static_cast<unsigned>(request.train));
        return std::nullopt;
    }
    Impl::Segment s{.train = request.train,
                    .route = *route,
                    .reverse = request.reverse,
                    .hold = request.hold,
                    .reversed = request.reversed,
                    .priority = request.priority};
    const auto* path = impl.station_routes->path_of(impl.route_of(s), s.reverse);
    const auto* leg = Impl::leg_of(path, s.reverse);
    if (!leg) {
        error = s.reverse ? trf("station route %u has no way laid from its end", static_cast<unsigned>(request.route))
                          : trf("station route %u has no way laid from its start", static_cast<unsigned>(request.route));
        return std::nullopt;
    }
    s.length = static_cast<float>(leg->length());
    // A stretch beyond its end: no route for an oncoming train there.
    const auto end = impl.end_point(s);
    if (end && (impl.station_routes->points()[*end].data->flags & 2u)) {
        if (const auto at = leg->at(leg->length())) {
            if (const auto far = impl.station_routes->point_beyond(impl.network, *at, stretch_reach, end)) {
                for (const auto& other : impl.segments) {
                    if (other.train != s.train && impl.end_point(other) == far) {
                        error = tr("a route for an oncoming train is set on the stretch");
                        return std::nullopt;
                    }
                }
            }
        }
    }
    // A way from the train's previous segment's end to this one's start.
    std::optional<std::size_t> previous;
    for (std::size_t i = impl.segments.size(); i-- > 0;) {
        if (impl.segments[i].train == s.train) {
            previous = i;
            break;
        }
    }
    if (previous) {
        const auto& p = impl.segments[*previous];
        const auto* p_leg = Impl::leg_of(impl.station_routes->path_of(impl.route_of(p), p.reverse), p.reverse);
        const auto from = p_leg ? p_leg->at(p_leg->length()) : std::nullopt;
        const auto to = leg->at(0.0);
        // On from that end the way the train goes (0x435278 from the
        // previous route's end; PROBABLE that it looks only ahead).
        bool way = false;
        // A route the console's list offers from there (next_routes, the
        // way chosen with "Направление") is taken as it is: the list and
        // this check agree (testers 2026-11-21: "Ч4 => Ч Рогожская" after
        // "Ч => 4 путь" was offered and refused, the previous route ending
        // at the track's far point, past Ч4).
        for (const bool back : {false, true}) {
            if (way) break;
            const auto offered = next_routes(s.train, back, false);
            for (const auto& choice : offered.routes) {
                if (choice.route == request.route && choice.reverse == request.reverse) {
                    way = true;
                    break;
                }
            }
        }
        if (!way && from && to) {
            // The way the train goes on there (the list's "Направление"
            // turns it: the same as next_from offers).
            auto start = *from;
            if (s.reversed != p.reversed) start.forward = !start.forward;
            // The new route starts where the previous one ended (its own
            // signal, a few metres either side): it follows on (testers
            // 2026-11-21: a route the list offered was refused).
            const auto a_point = impl.network.point(start.node, start.offset);
            const auto b_point = impl.network.point(to->node, to->offset);
            if (a_point && b_point) {
                const double dx = (b_point->tile_x - a_point->tile_x) * 2048.0 + (b_point->x - a_point->x);
                const double dz = (b_point->tile_z - a_point->tile_z) * 2048.0 + (b_point->z - a_point->z);
                way = dx * dx + dz * dz < 60.0 * 60.0;
            }
            simulation::PathPlan plan;
            plan.name = "segments";
            plan.start = start;
            plan.points = {{.kind = simulation::PlanPointKind::end, .node = to->node, .offset = to->offset}};
            if (!way) {
                const auto built = simulation::build_route(impl.network, plan);
                way = built.ok() && built.legs.size() == 1 && built.legs[0].length() < stretch_reach;
            }
        }
        if (!way) {
            error = tr("no way from the previous segment's end to the new route");
            return std::nullopt;
        }
    }
    // Queued (0x41F520): a new id; after the last segment, moved before
    // other trains' segments of a larger priority number.
    std::uint32_t id = 1;
    for (const auto& other : impl.segments) id = (std::max)(id, other.id + 1);
    s.id = id;
    std::size_t at = impl.segments.size();
    while (at > 0 && impl.segments[at - 1].train != s.train && s.priority < impl.segments[at - 1].priority) --at;
    impl.segments.insert(impl.segments.begin() + static_cast<std::ptrdiff_t>(at), s);
    send_segment(at, P(Package::route_segment));
    impl.note(trf("segment %u: train %u, station route %u (%s)%s", static_cast<unsigned>(id), static_cast<unsigned>(s.train),
                  static_cast<unsigned>(request.route), impl.route_of(s).data->name.c_str(), s.reverse ? tr(" from its end") : ""));
    impl.drop_waiting_route(s.train, tr("a station route queued for it"));
    return id;
}

std::optional<std::uint32_t> GameServer::add_segments(const std::vector<SegmentRequest>& requests, std::string& error) {
    std::optional<std::uint32_t> last;
    for (const auto& request : requests) {
        const auto made = add_segment(request, error);
        if (!made) return std::nullopt;
        last = made;
    }
    return last;
}

std::optional<GameServer::NextFrom> GameServer::next_from(const std::uint32_t train, const bool back) const {
    const auto& impl = *impl_;
    std::optional<std::size_t> last;
    for (std::size_t i = 0; i < impl.segments.size(); ++i) {
        if (impl.segments[i].train == train) last = i;
    }
    if (last && impl.station_routes) {
        const auto& s = impl.segments[*last];
        const auto* leg = Impl::leg_of(impl.station_routes->path_of(impl.route_of(s), s.reverse), s.reverse);
        const auto at = leg ? leg->at(leg->length()) : std::nullopt;
        if (!at) return std::nullopt;
        NextFrom out{.at = *at, .rear_first = s.reversed, .after = s.id};
        if (back) {
            out.at.forward = !out.at.forward;
            out.rear_first = !out.rear_first;
        }
        return out;
    }
    const auto end = train_end(train, back);
    if (!end) return std::nullopt;
    // A train standing past its track's point (its head beyond the point by
    // the signal) still takes its routes.
    return NextFrom{.at = *end, .rear_first = back, .behind = 300.0};
}

bool GameServer::cancel_segment(const std::uint32_t id, std::string& error) {
    auto& impl = *impl_;
    std::optional<std::size_t> index;
    for (std::size_t i = 0; i < impl.segments.size(); ++i) {
        if (impl.segments[i].id == id) index = i;
    }
    if (!index) {
        error = trf("no segment %u", static_cast<unsigned>(id));
        return false;
    }
    const auto s = impl.segments[*index];
    // Set: the train's route goes; to the end of its previous segment when
    // that one is set (0x469C68).
    if (s.state >= 1) {
        if (const auto route = impl.routes.find(s.train); route != impl.routes.end()) {
            const bool rear_first = route->second.rear_first;
            impl.release_route(s.train, route->second, nullptr);
            impl.close_signals(route->second);
            impl.routes.erase(route);
            send_route_left(s.train, -1.0f, rear_first);
        }
        // One route system: laid again to the previous segment's end, the
        // interlocking keeps that part's routes and cancels the rest; no
        // previous segment, the whole way is cancelled.
        bool laid_again = false;
        if (const auto previous = impl.previous_segment(*index)) {
            const auto& p = impl.segments[*previous];
            const auto* leg = Impl::leg_of(p.path, p.reverse);
            if (leg && (p.state == 1 || p.state == 3)) {
                if (const auto to = leg->at(leg->length())) {
                    std::string result;
                    // Onto a stretch whose signals only a route opens: on
                    // over it, as the segment was set (Impl::stretch_end).
                    if (!impl.route_system)
                        if (const auto far = impl.stretch_end(p, *leg, stretch_reach)) laid_again = lay_route_to(p.train, *far, p.reversed, result);
                    if (!laid_again) laid_again = lay_route_to(p.train, *to, p.reversed, result);
                }
            }
        }
        if (impl.route_system && !laid_again) impl.route_system->cancel_way(s.train);
        impl.tell_new_releasing(); // what the route laid again holds not said
    }
    send_segment(*index, P(Package::route_segment_cancel));
    impl.segments.erase(impl.segments.begin() + static_cast<std::ptrdiff_t>(*index));
    impl.note(trf("segment %u cancelled", static_cast<unsigned>(id)));
    return true;
}

std::uint32_t GameServer::players_connected() const {
    std::uint32_t count = 0;
    for (const auto& [_, user] : impl_->users) count += user.connection && !user.console ? 1u : 0u;
    return count;
}

net::Bytes GameServer::hello_answer() const {
    std::optional<net::OpenrtsDiscord> discord;
    if (options_.discord_join) {
        discord = net::OpenrtsDiscord{.address = net::from_utf8(options_.public_address),
                                      .players = static_cast<std::uint16_t>((std::min)(players_connected(), 65535u)),
                                      .places = static_cast<std::uint16_t>((std::min)(options_.max_players, 65535u))};
    }
    const auto features = static_cast<std::uint16_t>(net::openrts_features | net::openrts_feature_car_view | net::openrts_feature_handover |
                                                     net::openrts_feature_owners | net::openrts_feature_free_routes |
                                                     (options_.fast_positions ? net::openrts_feature_fast_positions : 0) |
                                                     net::openrts_feature_chat | (options_.voice ? net::openrts_feature_voice : 0) |
                                                     (options_.voice && impl_->recorder.on() ? net::openrts_feature_voice_recorded : 0));
    return framed(P(Package::openrts_hello), net::encode_openrts_hello(features, options_.storm, discord, impl_->route_hash));
}

void GameServer::offer_udp(User& user) {
    if (!options_.udp_positions || !user.connection) return;
    // A dispatcher's console, for its voice alone, once it knows how (an
    // older one leaves the offer).
    if (user.console ? user.revision < net::v2::voice_repeats_revision : !user.openrts) return;
    const auto port = transport_.datagram_port();
    if (port == 0) return;
    if (user.udp_token == 0) {
        static std::mt19937_64 random{std::random_device{}()};
        while (user.udp_token == 0) user.udp_token = random();
    }
    transport_.offer_datagrams(user.connection, user.udp_token);
    transport_.send(user.connection, framed(P(Package::openrts_udp_offer), net::encode_openrts_udp_offer({.token = user.udp_token, .port = port})));
}

void GameServer::chat(const std::u16string_view text) {
    chat_to_all({.kind = net::ChatKind::server, .text = std::u16string(text.substr(0, net::chat_longest))});
}

void GameServer::chat_to_all(const net::ChatMessage& message) {
    auto& impl = *impl_;
    const auto bytes = framed(P(Package::openrts_chat), net::encode_chat(message));
    for (auto& [_, user] : impl.users) {
        if (user.connection && user.chats()) transport_.send(user.connection, bytes);
    }
    impl.chat_history.push_back(bytes);
    while (impl.chat_history.size() > chat_kept) impl.chat_history.pop_front();
    const auto text = utf8(message.text);
    if (message.kind == net::ChatKind::server) impl.note(trf("chat: the server: %s", text.c_str()));
    else impl.note(trf("chat: %s: %s", utf8(message.from).c_str(), text.c_str()));
}

void GameServer::voice_came(User& speaker, net::VoiceFrame frame) {
    auto& impl = *impl_;
    speaker.voice_left = (std::min)(voice_burst, speaker.voice_left + (std::max)(0.0, impl.now - speaker.voice_at) * voice_most);
    speaker.voice_at = impl.now;
    for (auto& one : speaker.voice_in.take(std::move(frame), impl.now)) {
        if (speaker.voice_left < 1.0) return;
        speaker.voice_left -= 1.0;
        if (one.begins) {
            ++speaker.voice_talk;
            speaker.voice_said.clear();
            speaker.talk_frames = speaker.talk_heard = 0;
        }
        one.talk = speaker.voice_talk;
        if (one.selector) relay_selector_voice(speaker, one);
        else relay_voice(speaker, one);
        speaker.voice_said.keep(one.sequence, one.opus);
    }
}

void GameServer::send_voice(const User& to, const net::VoiceFrame& frame, std::vector<net::VoiceRepeat> before) {
    const bool datagrams = options_.udp_positions && to.udp_token != 0;
    // The channel's mark only to those who know it (what an older openRTS
    // gets of the station radio's is heard directly, voice_near).
    auto sent = frame;
    if (to.revision < net::v2::station_channel_revision) sent.channel = net::RadioChannel::train;
    net::send_voice(
        std::move(sent), to.revision >= net::v2::voice_repeats_revision, std::move(before),
        [&](const net::Bytes& body) { return datagrams && transport_.send_datagram(to.connection, framed(P(Package::openrts_voice), body)); },
        [&](const net::Bytes& body) { transport_.send(to.connection, framed(P(Package::openrts_voice), body)); });
}

void GameServer::relay_voice(User& speaker, net::VoiceFrame frame) {
    auto& impl = *impl_;
    frame.speaker = speaker.id;
    frame.dispatcher = speaker.console;
    frame.nick = speaker.nick;
    frame.distance = net::voice_no_distance; // the server's, per listener
    frame.place.reset();
    // A dispatcher is nowhere in the world: he talks by radio alone.
    frame.aloud = frame.aloud && !speaker.console;
    if (frame.aloud) frame.channel = net::RadioChannel::train;
    const bool station = frame.channel == net::RadioChannel::station;
    const auto before = speaker.voice_said.before(frame.sequence);
    std::uint32_t heard = 0;
    for (auto& [uid, other] : impl.users) {
        if (uid == speaker.id || !other.connection || !other.hears() || !(other.console || other.playing)) continue;
        // Who hears him and how (how_heard: the radio zone, the distance,
        // near ones directly).
        std::optional<net::VoiceLevel> level;
        std::uint32_t distance = net::voice_no_distance;
        std::optional<net::VoicePlace> place;
        if (const auto how = how_heard(speaker, other, frame.aloud, frame.channel)) {
            level = how->level;
            distance = how->distance;
            place = how->place;
        }
        auto& hearing = other.hearing;
        std::erase_if(hearing, [&](const auto& h) { return impl.now - h.second > voice_quiet; });
        const auto it = hearing.find(speaker.id);
        auto sent = frame;
        const bool begins = it == hearing.end(); // the talk, for him: nothing before it was his
        if (!level) {
            // Gone out of reach while he talked: the talk ends for this one.
            if (it == hearing.end()) continue;
            hearing.erase(it);
            sent.last = true;
            sent.opus.clear();
        } else {
            // A listener mixes at most net::voice_channels talks: a new one
            // beyond them is not sent him.
            if (begins && (frame.last || hearing.size() >= net::voice_channels)) continue;
            if (frame.last) hearing.erase(speaker.id);
            else hearing[speaker.id] = impl.now;
            sent.gain = level->gain;
            sent.signal = level->signal;
            sent.distance = distance;
            sent.place = place;
            ++heard;
        }
        send_voice(other, sent, begins ? std::vector<net::VoiceRepeat>{} : before);
    }
    // Recorded as it came (ServerOptions::voice_records).
    if (impl.recorder.on()) {
        if (const auto failed = impl.recorder.frame(speaker.id, speaker.nick, speaker.console, frame.aloud, frame.sequence, frame.last,
                                                    frame.opus, impl.now, time_, heard, speaker.voice_talk, frame.restored, station);
            !failed.empty())
            impl.note(failed);
    }
    // The log: each talk once, when it ends (counted from voice_came).
    ++speaker.talk_frames;
    speaker.talk_heard = (std::max)(speaker.talk_heard, heard);
    if (frame.last) {
        impl.note(trf("voice: %s talked %.1f s, heard by %u", utf8(speaker.nick).c_str(), speaker.talk_frames * 0.02,
                      static_cast<unsigned>(speaker.talk_heard)) + (station ? tr(", the station channel") : ""));
        speaker.talk_frames = speaker.talk_heard = 0;
    }
}

void GameServer::relay_selector_voice(User& speaker, net::VoiceFrame frame) {
    auto& impl = *impl_;
    frame.speaker = speaker.id;
    frame.dispatcher = true;
    frame.selector = true;
    frame.aloud = false;
    frame.nick = speaker.nick;
    frame.gain = 1.0f;
    frame.signal = 1.0f;
    frame.distance = net::voice_no_distance;
    frame.place.reset();
    // Who hears him is the selector's model's to say (the button he holds:
    // the channel, a neighbour's line). The last words of a talk and the
    // frame that ends it come when the button is already up (the console
    // sends on for a moment): to those who heard the talk, for voice_quiet s.
    auto listeners = selector_hears_ ? selector_hears_(speaker.id) : std::vector<std::uint32_t>{};
    const auto heard_before = speaker.selector_heard;
    const auto before = speaker.voice_said.before(frame.sequence);
    if (!listeners.empty()) {
        speaker.selector_heard = listeners;
        speaker.selector_at = impl.now;
    } else if (impl.now - speaker.selector_at < voice_quiet) {
        listeners = speaker.selector_heard;
    }
    if (frame.last) speaker.selector_heard.clear();
    if (listeners.empty()) return;
    std::uint32_t heard = 0;
    for (const auto id : listeners) {
        const auto it = impl.users.find(id);
        if (it == impl.users.end() || id == speaker.id || !it->second.connection || !it->second.console) continue;
        ++heard;
        // One who came into the talk with this frame: nothing said before it.
        const bool begins = std::find(heard_before.begin(), heard_before.end(), id) == heard_before.end();
        send_voice(it->second, frame, begins ? std::vector<net::VoiceRepeat>{} : before);
    }
    // The log: each talk once, when it ends. Not its words: the selector is not recorded.
    ++speaker.talk_frames;
    speaker.talk_heard = (std::max)(speaker.talk_heard, heard);
    if (frame.last) {
        impl.note(trf("selector: %s talked %.1f s, heard by %u", utf8(speaker.nick).c_str(), speaker.talk_frames * 0.02,
                      static_cast<unsigned>(speaker.talk_heard)));
        speaker.talk_frames = speaker.talk_heard = 0;
    }
}

std::optional<GameServer::HowHeard> GameServer::how_heard(const User& speaker, const User& listener, const bool aloud,
                                                          const net::RadioChannel channel) const {
    // The dispatcher hears and is heard everywhere alike (by radio; a talk
    // aloud does not reach him), within his radio zone alone (his
    // console's, none: everywhere; the station radio's its own); two
    // dispatchers hear each other everywhere, on the station radio's
    // channel where their zones of it meet.
    if (speaker.console || listener.console) {
        if (aloud || !listener.on(channel)) return std::nullopt;
        if (speaker.console && listener.console) {
            if (channel == net::RadioChannel::station && !net::radio_zones_touch(speaker.zone_of(channel), listener.zone_of(channel))) return std::nullopt;
        } else {
            const auto& zone = (speaker.console ? speaker : listener).zone_of(channel);
            const auto& player = speaker.console ? listener : speaker;
            if (!zone.empty()) {
                const auto at = player.place();
                if (!at || !net::in_radio_zone(zone, at->tile_x, at->tile_z, at->x, at->z)) return std::nullopt;
            }
        }
        return HowHeard{.level = net::dispatcher_voice_level()};
    }
    // Two players by the distance between their places (player_pos): near
    // (aloud: within its reach) directly, from the speaker's place, whatever
    // channel each is on, else by radio on the speaker's.
    const auto from = speaker.where();
    const auto to = listener.where();
    if (!from || !to) return std::nullopt;
    const double d = std::hypot(from->x - to->x, from->z - to->z);
    HowHeard how;
    how.distance = static_cast<std::uint32_t>(std::lround((std::min)(d, 4.0e9)));
    if (d <= (aloud ? net::voice_aloud_reach : net::voice_near)) {
        if (const auto place = speaker.place()) {
            how.level = net::VoiceLevel{.gain = 1.0f, .signal = 1.0f};
            how.place = place;
            return how;
        }
    }
    if (aloud || !listener.on(channel)) return std::nullopt;
    const auto level = net::voice_level(d, net::radio_reach(channel));
    if (!level) return std::nullopt;
    how.level = *level;
    return how;
}

void GameServer::relay_radio_call(User& caller, const net::ByteView body) {
    auto& impl = *impl_;
    using net::v2::MessageType;
    const auto call = net::v2::decode_radio_call(body);
    // A player in the game or a dispatcher; the train radio's channel or the
    // station radio's. Not by the voice's setting: a call is no voice (a
    // server whose players talk elsewhere still shows them who calls).
    if (!call || !caller.connection || !(caller.console || (caller.playing && caller.hears()))) return;
    const bool station = call->channel == net::RadioChannel::station;
    if (call->channel != net::RadioChannel::train && !(station && caller.revision >= net::v2::station_channel_revision)) return;
    // Not a beeper: one call in radio_call_interval s a caller, the rest dropped.
    if (impl.now - caller.call_at < net::v2::radio_call_interval) return;
    caller.call_at = impl.now;
    net::v2::RadioCall out{.caller = caller.id, .nick = utf8(caller.nick), .dispatcher = caller.console, .channel = call->channel, .to = call->to};
    // The train he is in (his player_pos: u32 0, u32 the train), its number
    // and name as the players know them.
    if (!caller.console && caller.position && caller.position->size() >= 8) {
        net::WireReader r(*caller.position);
        r.skip(4);
        const auto train = r.u32();
        const auto* t = r.ok() && train != 0 ? impl.train(train) : nullptr;
        if (t) {
            out.train = train;
            out.number = t->number;
            if (t->record.names && !(*t->record.names)[0].empty()) out.train_name = utf8((*t->record.names)[0]);
        }
    }
    // To those who would hear his voice by radio now (a v2 connection's:
    // the message is v2's), each with how they hear it: on that channel, next
    // to the caller too (a call is the radio's own sound, not heard through the cab).
    std::uint32_t heard = 0;
    for (auto& [uid, other] : impl.users) {
        if (uid == caller.id || !other.connection || !other.v2 || !other.hears() || !(other.console || other.playing)) continue;
        if (!out.to.empty() && utf8(other.nick) != out.to) continue;
        if (!other.on(call->channel)) continue;
        const auto how = how_heard(caller, other, false, call->channel);
        if (!how) continue;
        auto sent = out;
        sent.gain = how->level.gain;
        sent.signal = how->level.signal;
        sent.distance = how->distance;
        transport_.send_message(other.connection, static_cast<std::uint32_t>(MessageType::radio_call), net::v2::encode(sent));
        ++heard;
    }
    auto echo = out;
    echo.echo = true;
    echo.heard = heard;
    transport_.send_message(caller.connection, static_cast<std::uint32_t>(MessageType::radio_call), net::v2::encode(echo));
    const auto nick = utf8(caller.nick);
    const std::string on = station ? tr(", the station channel") : "";
    if (caller.console) impl.note(trf("radio call: dispatcher %s, heard by %u", nick.c_str(), static_cast<unsigned>(heard)) + on);
    else if (out.train != 0)
        impl.note(trf("radio call: %s from train %s, heard by %u", nick.c_str(), impl.train_label(out.train).c_str(), static_cast<unsigned>(heard)) + on);
    else impl.note(trf("radio call: %s, heard by %u", nick.c_str(), static_cast<unsigned>(heard)) + on);
}

void GameServer::send_radio_zones(const User* to) {
    auto& impl = *impl_;
    std::vector<net::DispatcherZone> zones;
    for (const auto& [_, user] : impl.users)
        if (user.console && user.connection) zones.push_back({.nick = user.nick, .zone = user.radio_zone, .station = user.station_zone});
    const auto bytes = framed(P(Package::openrts_radio_zones), net::encode_radio_zones(zones));
    if (to) {
        if (to->connection) transport_.send(to->connection, bytes);
        return;
    }
    for (const auto& [_, user] : impl.users)
        if (user.console && user.connection) transport_.send(user.connection, bytes);
}

// The server's line in the chat to one who comes: the voice is recorded.
net::Bytes GameServer::recording_notice() const {
    return framed(P(Package::openrts_chat),
                  net::encode_chat({.kind = net::ChatKind::server, .text = net::from_utf8(tr("This server records the voice of the game."))}));
}

void GameServer::set_voice(const bool on) {
    if (options_.voice == on) return;
    options_.voice = on;
    impl_->note(on ? tr("voice on: openRTS players and dispatchers hear each other") : tr("voice off: the text chat alone"));
    for (auto& [_, user] : impl_->users) {
        user.hearing.clear();
        if (user.connection && user.openrts && !user.console) transport_.send(user.connection, hello_answer());
    }
}

void GameServer::set_udp_positions(const bool on) {
    if (options_.udp_positions == on) return;
    options_.udp_positions = on;
    impl_->note(on ? tr("UDP positions on (experimental): openRTS players' fast positions by UDP where it gets through")
                   : tr("UDP positions off: the fast positions by TCP"));
    for (auto& [_, user] : impl_->users) {
        if (!user.connection) continue;
        if (on) {
            offer_udp(user);
        } else if (user.udp_token != 0) {
            transport_.offer_datagrams(user.connection, 0);
            user.udp_token = 0;
        }
    }
}

void GameServer::set_fast_positions(const bool on) {
    if (options_.fast_positions == on) return;
    options_.fast_positions = on;
    impl_->note(on ? tr("fast positions on: openRTS players send their trains' motion 10 times a second")
                   : tr("fast positions off: positions as RTS's, every 1.5 s"));
    const auto answer = hello_answer();
    for (auto& [_, user] : impl_->users)
        if (user.openrts && user.connection && !user.console) transport_.send(user.connection, answer);
}

GameServer::StandsBy GameServer::route_stands(const std::uint32_t train, const simulation::RouteLeg& leg) const {
    const auto& impl = *impl_;
    // Whose a server's own route is: another train's, or one without a train that another one took, is not
    // this one's to go on from.
    const auto owner = [&](const std::uint32_t id) {
        if (id == train) return StandsBy::train;
        const auto it = impl.routes.find(id);
        if (!is_free_route(id) || it == impl.routes.end()) return StandsBy::nobody;
        const auto by = it->second.bound ? it->second.bound : impl.taker(it->second);
        return by == 0 ? StandsBy::map : by == train ? StandsBy::train : StandsBy::nobody;
    };
    if (impl.route_system) {
        const auto stands = impl.route_system->stands_over(leg);
        if (stands.on_line) {
            if (!stands.whole) return StandsBy::nobody;
            auto by = stands.consoles ? StandsBy::console : StandsBy::train;
            for (const auto way : stands.ways) {
                const auto whose = owner(way);
                if (whose == StandsBy::nobody) return whose;
                if (whose == StandsBy::map && by == StandsBy::train) by = whose;
            }
            return by;
        }
    }
    // The server's own routes, the train's first.
    if (impl.own_over(train, leg)) return StandsBy::train;
    for (const auto& [id, route] : impl.routes) {
        if (!is_free_route(id) || route.bound != 0 || route.shunting || route.invitation || !Impl::runs_over(route.leg, leg)) continue;
        if (const auto by = owner(id); by != StandsBy::nobody) return by;
    }
    return StandsBy::nobody;
}

GameServer::StandingChain GameServer::standing_chain(const std::uint32_t train, const NextFrom& from) const {
    const auto& impl = *impl_;
    StandingChain out{.routes = {}, .end = from};
    if (!impl.station_routes) return out;
    const auto& routes = *impl.station_routes;
    // A driven train between a place and a route's start: the route is for that one (step_segments
    // makes a segment wait for the same).
    const auto train_before = [&](const simulation::TrackLocation& start, const simulation::TrackLocation& to) {
        simulation::PathPlan plan;
        plan.name = "approach";
        plan.start = start;
        plan.points = {{.kind = simulation::PlanPointKind::end, .node = to.node, .offset = to.offset}};
        const auto way = simulation::build_route(impl.network, plan);
        if (!way.ok() || way.legs.size() != 1) return false;
        return std::any_of(impl.trains.begin(), impl.trains.end(), [&](const auto& t) {
            const auto& [id, other] = t;
            return id != train && other.run.train && other.run.train->placed() && (other.record.kind == kind_player || other.record.kind == kind_traffic) &&
                   impl.covers(impl.extent(*other.run.train), way.legs[0], 0.0, way.legs[0].length());
        });
    };
    std::set<std::pair<std::size_t, bool>> taken; // a ring line's routes come round
    constexpr std::size_t longest_chain = 32;
    while (out.routes.size() < longest_chain) {
        // The nearest that stands; of those from one place the longest (one route of the database may be
        // two of the table's).
        std::optional<StandingRoute> best;
        const simulation::RouteLeg* best_leg = nullptr;
        for (const auto& c : routes.available(impl.network, out.end.at, 60000.0, out.end.behind)) {
            if (best && c.distance > best->distance + 1.0) break; // the nearest first
            const auto* leg = routes.leg_of(routes.routes()[c.route], c.reverse);
            if (!leg || taken.contains({c.route, c.reverse}) || (best_leg && leg->length() < best_leg->length() + 1.0)) continue;
            if (const auto by = route_stands(train, *leg); by != StandsBy::nobody) {
                best = StandingRoute{.route = c.route, .reverse = c.reverse, .distance = c.distance, .by = by};
                best_leg = leg;
            }
        }
        const auto start = best ? best_leg->at(0.0) : std::nullopt;
        const auto end = best ? best_leg->at(best_leg->length()) : std::nullopt;
        if (!start || !end || (best->distance > 0.0 && train_before(out.end.at, *start))) break;
        taken.insert({best->route, best->reverse});
        out.routes.push_back(*best);
        out.end.at = *end;
        out.end.behind = 0.0;
    }
    return out;
}

net::ConsoleNext GameServer::next_routes(const std::uint32_t train, const bool back, const bool standing) const {
    const auto& impl = *impl_;
    net::ConsoleNext out{.train = train, .back = back};
    if (!impl.station_routes) return out;
    const auto from = next_from(train, back);
    if (!from) return out;
    out.found = true;
    out.rear_first = from->rear_first;
    if (from->after) {
        out.after = *from->after;
        for (const auto& s : impl.segments) {
            if (s.id == *from->after) out.after_name = net::from_utf8(impl.route_of(s).data->name);
        }
    }
    const auto& routes = *impl.station_routes;
    const auto last_of = [&](const StationRoutes::Choice& c) {
        const auto& r = routes.routes()[c.route];
        return c.reverse ? r.start : r.end;
    };
    // Main tracks first, onto a wrong track last (rts_server.exe's list:
    // green, lilac), the nearest first between, as the window's.
    const auto rank = [&](const StationRoutes::Choice& c) {
        const auto last = last_of(c);
        if (last && (routes.points()[*last].data->flags & point_flag::wrong_way)) return 2;
        return (routes.routes()[c.route].data->flags & route_flag::main_track) ? 0 : 1;
    };
    const auto record = [&](const StationRoutes::Choice& c, const StandsBy by) {
        const auto& r = routes.routes()[c.route];
        net::ConsoleRouteChoice choice{.route = r.data->id,
                                       .reverse = c.reverse,
                                       .main_track = (r.data->flags & route_flag::main_track) != 0,
                                       .distance = static_cast<float>(c.distance),
                                       .station = net::from_utf8(r.data->station),
                                       .name = net::from_utf8(r.data->name)};
        if (const auto last = last_of(c)) {
            const auto& point = routes.points()[*last];
            choice.wrong_way = (point.data->flags & point_flag::wrong_way) != 0;
            choice.platform = (point.data->flags & point_flag::platform) != 0;
            choice.track_length = static_cast<float>(point.length);
        }
        choice.standing = static_cast<std::uint8_t>(by);
        return choice;
    };
    const auto list = [&](const NextFrom& place, std::vector<net::ConsoleRouteChoice>& into) {
        auto choices = routes.available(impl.network, place.at, 60000.0, place.behind);
        std::stable_sort(choices.begin(), choices.end(), [&](const auto& a, const auto& b) { return rank(a) < rank(b); });
        for (const auto& c : choices) {
            const auto* leg = standing ? routes.leg_of(routes.routes()[c.route], c.reverse) : nullptr;
            into.push_back(record(c, leg ? route_stands(train, *leg) : StandsBy::nobody));
        }
    };
    list(*from, out.routes);
    if (!standing) return out;
    const auto chain = standing_chain(train, *from);
    for (const auto& c : chain.routes) out.chain.push_back(record({c.route, c.reverse, c.distance}, c.by));
    if (!chain.routes.empty()) list(chain.end, out.onward);
    return out;
}

std::vector<GameServer::SegmentSummary> GameServer::segments() const {
    std::vector<SegmentSummary> out;
    const auto& impl = *impl_;
    for (const auto& s : impl.segments) {
        const auto& route = impl.route_of(s);
        const auto* path = s.path ? s.path : impl.station_routes->path_of(route, s.reverse);
        out.push_back({.id = s.id,
                       .train = s.train,
                       .route = route.data->id,
                       .name = route.data->name,
                       .station = route.data->station,
                       .reverse = s.reverse,
                       .hold = s.hold,
                       .reversed = s.reversed,
                       .priority = s.priority,
                       .state = s.state,
                       .thrown = s.thrown,
                       .junctions = path ? path->junctions.size() : 0,
                       .length = s.length,
                       .waits_kind = s.waits_kind,
                       .waits = s.waits});
    }
    return out;
}

bool GameServer::lay_route_to(const std::uint32_t train, const simulation::TrackLocation& to, const bool rear_first, std::string& result) {
    auto& impl = *impl_;
    const auto* t = impl.train(train);
    if (!t || !t->run.train || !t->run.train->placed()) {
        result = trf("train %u is not on the server's track", static_cast<unsigned>(train));
        return false;
    }
    const auto end = rear_first ? t->run.train->rear_end() : t->run.train->front_end();
    if (!end) {
        result = trf("train %s has no end on the track", impl.train_label(train).c_str());
        return false;
    }
    simulation::TrackLocation from{end->node(), end->offset(), rear_first ? !end->forward() : end->forward()};
    auto distance = net::track_distance(impl.network, from, to, stretch_reach);
    if (!distance || *distance <= 0.5) {
        // The other way along the node the head stands on.
        from.forward = !from.forward;
        const auto back = net::track_distance(impl.network, from, to, stretch_reach);
        if (!back || *back <= 0.5) {
            // Ahead but further than 50 km told the same (2026-12-05: a
            // dispatcher's through routes ran 50 km ahead and the station's
            // entry after them was "not ahead"; laid once the train came
            // nearer): what is looked along and how far.
            result = trf("the place is not ahead of train %u within 50 km along the switches as they stand", static_cast<unsigned>(train));
            return false;
        }
        result = trf("the place is behind train %u", static_cast<unsigned>(train));
        return false;
    }
    return lay_route(train, *distance, rear_first, result);
}

void GameServer::set_route_system(RouteSystem* system) noexcept {
    impl_->route_system = system;
}

void GameServer::set_level_crossings(std::vector<std::vector<std::uint32_t>> items) {
    auto& impl = *impl_;
    impl.level_crossings.clear();
    for (std::size_t i = 0; i < items.size(); ++i)
        if (!items[i].empty()) impl.level_crossings.push_back({.id = static_cast<std::uint32_t>(i), .items = std::move(items[i])});
    const auto body = net::v2::encode(net::v2::LevelCrossings{.whole = true, .crossings = impl.level_crossings});
    for (const auto& [_, user] : impl.users)
        if (user.v2 && user.connection && user.playing && user.revision >= net::v2::level_crossings_revision)
            transport_.send_message(user.connection, static_cast<std::uint32_t>(net::v2::MessageType::level_crossings), body);
}

void GameServer::level_crossings_now(const std::span<const std::uint8_t> states) {
    auto& impl = *impl_;
    net::v2::LevelCrossings changed;
    for (auto& crossing : impl.level_crossings) {
        if (crossing.id >= states.size() || states[crossing.id] == crossing.state) continue;
        crossing.state = states[crossing.id];
        changed.crossings.push_back({.id = crossing.id, .state = crossing.state});
    }
    if (changed.crossings.empty()) return;
    const auto body = net::v2::encode(changed);
    for (const auto& [_, user] : impl.users)
        if (user.v2 && user.connection && user.playing && user.revision >= net::v2::level_crossings_revision)
            transport_.send_message(user.connection, static_cast<std::uint32_t>(net::v2::MessageType::level_crossings), body);
}

void GameServer::rail_codes_now(const std::vector<TrainRails>& trains) {
    auto& impl = *impl_;
    if (trains.empty() && impl.rails.empty()) return;
    // The metres to a border without a mast go down by the train's own run at the player's: told again now and then.
    constexpr double again_s = 5.0;
    const auto told = [](const simulation::RailCode& c) {
        return net::v2::RailCodeAt{.given = c.given, .code = static_cast<std::uint8_t>(c.code), .border = c.border >= 0.0f ? static_cast<std::int32_t>(std::lround(c.border)) : -1};
    };
    // The same border as before: nearer to it than it was, or as far.
    const auto other_code = [](const net::v2::RailCodeAt& was, const net::v2::RailCodeAt& now) {
        return was.given != now.given || was.code != now.code || (was.border < 0) != (now.border < 0) || now.border > was.border + 5;
    };
    net::v2::RailCodes changed;
    for (auto& [_, rails] : impl.rails) rails.there = false;
    for (const auto& one : trains) {
        auto& rails = impl.rails[one.train];
        rails.there = true;
        rails.now = one.codes;
        const net::v2::TrainRailCodes now{.train = net::v2::TrainId{one.train}, .front = told(one.codes.front), .rear = told(one.codes.rear)};
        const bool moved = now.front.border != rails.told.front.border || now.rear.border != rails.told.rear.border;
        if (!other_code(rails.told.front, now.front) && !other_code(rails.told.rear, now.rear) && !(moved && std::abs(time_ - rails.told_at) >= again_s)) continue;
        rails.told = now;
        rails.told_at = time_;
        changed.trains.push_back(now);
    }
    for (auto it = impl.rails.begin(); it != impl.rails.end();) {
        if (it->second.there) {
            ++it;
            continue;
        }
        changed.trains.push_back({.train = net::v2::TrainId{it->first}});
        it = impl.rails.erase(it);
    }
    if (changed.trains.empty()) return;
    const auto body = net::v2::encode(changed);
    for (const auto& [_, user] : impl.users)
        if (user.v2 && user.connection && user.playing && user.revision >= net::v2::rail_codes_revision)
            transport_.send_message(user.connection, static_cast<std::uint32_t>(net::v2::MessageType::rail_codes), body);
}

simulation::RailCodes GameServer::rail_codes(const std::uint32_t train) const {
    const auto it = impl_->rails.find(train);
    return it == impl_->rails.end() ? simulation::RailCodes{} : it->second.now;
}

GameServer::RouteSystem* GameServer::route_system() const noexcept {
    return impl_->route_system;
}

bool GameServer::lay_route_along(const std::uint32_t train, const simulation::TrackLocation& to, const bool rear_first,
                                 const std::vector<std::pair<std::uint32_t, std::uint32_t>>& branches, std::string& result) {
    auto& impl = *impl_;
    const auto* t = impl.train(train);
    if (!t || !t->run.train || !t->run.train->placed()) {
        result = trf("train %u is not on the server's track", static_cast<unsigned>(train));
        return false;
    }
    const auto end = rear_first ? t->run.train->rear_end() : t->run.train->front_end();
    if (!end) {
        result = trf("train %s has no end on the track", impl.train_label(train).c_str());
        return false;
    }
    simulation::PathPlan plan;
    plan.name = "route";
    plan.start = {end->node(), end->offset(), rear_first ? !end->forward() : end->forward()};
    simulation::PlanPoint point{.kind = simulation::PlanPointKind::end, .node = to.node, .offset = to.offset};
    for (const auto& [node, branch] : branches) point.branches[node] = branch;
    plan.points.push_back(std::move(point));
    const auto built = simulation::build_route(impl.network, plan);
    if (!built.ok() || built.legs.size() != 1 || built.legs[0].length() <= 0.5) {
        result = trf("the route could not be laid: %s", built.error.c_str());
        return false;
    }
    // Refused where a route stands ahead of the train already, by another way through the station (the
    // shortest one is not the one set): along the routes that stand, if that passes the segment's
    // own junctions the same way.
    const auto along_standing = [&] {
        if (!impl.route_system) return false;
        auto kept = plan;
        for (const auto& [node, branch] : impl.route_system->standing_ahead(plan.start)) kept.points[0].branches.try_emplace(node, branch);
        if (kept.points[0].branches.size() == plan.points[0].branches.size()) return false;
        const auto other = simulation::build_route(impl.network, kept);
        if (!other.ok() || other.legs.size() != 1 || other.legs[0].length() <= 0.5) return false;
        const auto passes = [](const simulation::RouteLeg& leg, const std::uint32_t node, const std::uint32_t branch) {
            return std::any_of(leg.junctions.begin(), leg.junctions.end(),
                               [&](const simulation::RouteJunction& j) { return j.junction == node && j.branch == branch; });
        };
        for (const auto& [node, branch] : branches)
            if (passes(built.legs[0], node, branch) && !passes(other.legs[0], node, branch)) return false;
        std::string why;
        if (!hold_leg(train, other.legs[0], rear_first, why)) return false;
        result = why;
        return true;
    };
    bool laid = hold_leg(train, built.legs[0], rear_first, result);
    if (!laid) {
        const bool as_shunting = impl.way_as_shunting, busy = impl.route_busy;
        laid = along_standing();
        if (!laid) {
            impl.way_as_shunting = as_shunting;
            impl.route_busy = busy;
        }
    }
    if (!laid) {
        // A segment names no kind: a way the table has as shunting routes only is a shunting order.
        if (!impl.way_as_shunting) return false;
        if (!hold_leg(train, built.legs[0], rear_first, result, true)) return false;
        result += tr(" (shunting order)");
    }
    if (!impl.retrying_route) impl.drop_waiting_route(train, tr("another route laid"));
    return true;
}

bool GameServer::lay_free_route_to(const std::uint32_t train, const simulation::TrackLocation& to, const bool rear_first, std::string& result) {
    auto& impl = *impl_;
    const auto* t = impl.train(train);
    if (!t || !t->run.train || !t->run.train->placed()) {
        result = trf("train %u is not on the server's track", static_cast<unsigned>(train));
        return false;
    }
    const auto end = rear_first ? t->run.train->rear_end() : t->run.train->front_end();
    if (!end) {
        result = trf("train %s has no end on the track", impl.train_label(train).c_str());
        return false;
    }
    simulation::TrackLocation from{end->node(), end->offset(), rear_first ? !end->forward() : end->forward()};
    // The shortest free way (other trains' track gone round), its
    // junctions thrown as it needs (testers 2026-11-26: a route laid along
    // the junctions as they stood ran onto standing cars).
    simulation::PathPlan plan;
    plan.name = "route";
    plan.start = from;
    plan.points.push_back({.kind = simulation::PlanPointKind::end, .node = to.node, .offset = to.offset, .avoid = impl.occupied_by_others(train)});
    const auto built = simulation::build_route(impl.network, plan);
    if (built.ok() && built.legs.size() == 1 && built.legs[0].length() > 0.5) return hold_leg(train, built.legs[0], rear_first, result);
    result = trf("no free way from train %u to the place (other trains stand on it)", static_cast<unsigned>(train));
    return false;
}

net::RouteSegment GameServer::segment_record(const std::size_t index) const {
    const auto& impl = *impl_;
    const auto& s = impl.segments[index];
    const auto& route = impl.route_of(s);
    net::RouteSegment record{.id = s.id,
                             .train = s.train,
                             .route = route.data->id,
                             .station = net::from_utf8(route.data->station),
                             .reverse = static_cast<std::uint8_t>(s.reverse ? 1 : 0),
                             .hold = static_cast<std::uint8_t>(s.hold ? 1 : 0),
                             .reversed = static_cast<std::uint8_t>(s.reversed ? 1 : 0),
                             .length = s.length,
                             .priority = s.priority,
                             .state = s.state,
                             .path = static_cast<std::uint16_t>(s.path ? s.path->index + 1 : 0),
                             .thrown = s.thrown};
    if (route.start) {
        const auto& position = impl.station_routes->points()[*route.start].data->point1.position;
        record.tile_x = static_cast<std::int16_t>(position.tile_x);
        record.tile_z = static_cast<std::int16_t>(position.tile_z);
    }
    return record;
}

void GameServer::send_segment(const std::size_t index, const std::uint16_t package_id) {
    auto& impl = *impl_;
    if (index >= impl.segments.size()) return;
    const auto record = segment_record(index);
    net::Bytes body;
    if (package_id == P(Package::route_segment)) {
        body = net::encode_route_segment(record);
    } else if (package_id == P(Package::route_segment_state)) {
        body = net::encode_route_segment_state(record);
    } else {
        net::WireWriter w;
        w.u32(record.id);
        body = w.take();
    }
    const auto bytes = framed(package_id, body);
    for (const auto& [_, user] : impl.users) {
        if (user.dispatches() && user.connection) transport_.send(user.connection, bytes);
    }
}

// rts_server.exe 0x46A348, every step: each segment in the queue's order.
void GameServer::step_segments() {
    auto& impl = *impl_;
    if (impl.segments.empty() || !impl.station_routes) return;
    // Left ones go (announced with state 4 the step before).
    for (std::size_t i = impl.segments.size(); i-- > 0;) {
        if (!impl.segments[i].left) continue;
        send_segment(i, P(Package::route_segment_cancel));
        impl.segments.erase(impl.segments.begin() + static_cast<std::ptrdiff_t>(i));
    }
    // Where every train stands.
    std::map<std::uint32_t, std::vector<Impl::Covered>> covered;
    for (const auto& [id, t] : impl.trains) {
        if (t.run.train && t.run.train->placed()) covered[id] = impl.extent(*t.run.train);
    }
    const auto others_on = [&](const std::uint32_t train, const simulation::RouteLeg& leg, const double from, const double to,
                               const bool movers) -> std::optional<std::uint32_t> {
        for (const auto& [id, c] : covered) {
            if (id == train) continue;
            if (movers) {
                const auto* t = impl.train(id);
                if (!t || (t->record.kind != kind_player && t->record.kind != kind_traffic)) continue;
            }
            if (impl.covers(c, leg, from, to)) return id;
        }
        return std::nullopt;
    };
    // Why segment `s` waits (Segment::waits): something in its way noted
    // once per key.
    const auto waits = [&](Impl::Segment& s, const std::uint8_t kind, std::string text, std::string key = {}) {
        if (key.empty()) key = text;
        if (kind == 3 && key != s.waits_key)
            impl.note(trf("segment %u (train %s) waits: %s", static_cast<unsigned>(s.id), impl.train_label(s.train).c_str(), text.c_str()));
        s.waits_kind = kind;
        s.waits = std::move(text);
        s.waits_key = std::move(key);
    };
    for (std::size_t i = 0; i < impl.segments.size(); ++i) {
        auto& s = impl.segments[i];
        const auto before = std::pair{s.state, s.thrown};
        const auto& route = impl.route_of(s);
        const auto* t = impl.train(s.train);
        if (!t || !t->run.train || !t->run.train->placed()) {
            waits(s, 3, tr("the train is not on the track"));
            continue;
        }
        if (s.state == 1 || s.state == 3) {
            waits(s, 0, {});
            const auto* leg = Impl::leg_of(s.path, s.reverse);
            // A junction its train's route holds thrown elsewhere: back to waiting.
            bool broken = false;
            if (s.path) {
                for (const auto& [node, branch] : s.path->junctions) {
                    const auto* state = impl.network.junction(node);
                    if (state && impl.holder(node) == s.train && state->selected != branch) broken = true;
                }
            }
            if (broken || !leg) {
                s.state = 0;
                if (broken) impl.note(trf("segment %u (train %s): a junction of it thrown elsewhere, it waits again", static_cast<unsigned>(s.id),
                                          impl.train_label(s.train).c_str()));
            } else {
                const bool on = impl.covers(covered[s.train], *leg, 0.0, leg->length());
                if (on && s.state != 3) {
                    s.state = 3;
                } else if (!on && s.state == 3) {
                    s.state = 4;
                    s.left = true;
                }
            }
        } else if (s.state == 0 || s.state == 2) {
            // Its turn: the train's previous segment set and not holding it.
            if (const auto previous = impl.previous_segment(i)) {
                const auto& p = impl.segments[*previous];
                if (p.state != 1 && p.state != 3) {
                    waits(s, 1, trf("its turn after segment %u", static_cast<unsigned>(p.id)));
                    continue;
                }
                if (p.hold) {
                    waits(s, 2, trf("segment %u before it holds it", static_cast<unsigned>(p.id)));
                    continue;
                }
            }
            const auto* path = impl.station_routes->path_of(route, s.reverse);
            const auto* leg = Impl::leg_of(path, s.reverse);
            if (!leg) {
                waits(s, 3, tr("the station route has no way laid"));
                continue;
            }
            // The train's own route runs over the whole of it already (set on a map before the segment was
            // queued: a dispatcher goes on from what another one set): the segment is a part of that route,
            // nothing is laid again (laid to this one's end, the rest of the route was given up).
            const bool lies = std::all_of(path->junctions.begin(), path->junctions.end(), [&](const auto& j) {
                const auto* state = impl.network.junction(j.first);
                return impl.interlocked(j.first) || (state && state->selected == j.second);
            });
            if (s.state == 0 && lies && impl.own_over(s.train, *leg) && impl.routes.at(s.train).rear_first == s.reversed) {
                s.path = path;
                s.state = 1;
                s.thrown = static_cast<std::uint16_t>(path->junctions.size());
                s.laid_to = -1.0;
                waits(s, 0, {});
                send_segment(i, P(Package::route_segment_state));
                continue;
            }
            const auto start = impl.start_point(s);
            const auto end = impl.end_point(s);
            const auto& points = impl.station_routes->points();
            bool go = true;
            // A stretch beyond its end: no oncoming route waiting for it, no
            // train on it coming this way.
            if (s.state == 0 && end && (points[*end].data->flags & 2u)) {
                if (const auto at = leg->at(leg->length())) {
                    const auto far = impl.station_routes->point_beyond(impl.network, *at, stretch_reach, end);
                    if (far) {
                        for (const auto& other : impl.segments) {
                            if (go && other.train != s.train && impl.end_point(other) == far) {
                                go = false;
                                waits(s, 3, trf("an oncoming train's segment %u (train %s) goes onto the stretch beyond its end",
                                                static_cast<unsigned>(other.id), impl.train_label(other.train).c_str()));
                            }
                        }
                        const auto& place = points[*far].place1 ? points[*far].place1 : points[*far].place2;
                        if (go && place) {
                            simulation::PathPlan plan;
                            plan.name = "stretch";
                            plan.start = *at;
                            plan.points = {{.kind = simulation::PlanPointKind::end, .node = place->node, .offset = place->offset}};
                            const auto stretch = simulation::build_route(impl.network, plan);
                            if (stretch.ok() && stretch.legs.size() == 1) {
                                const auto& way = stretch.legs[0];
                                for (const auto& [id, c] : covered) {
                                    if (id == s.train || !impl.covers(c, way, 0.0, way.length())) continue;
                                    // Coming this way: its leading end (the way it
                                    // runs, not its first car's) facing against the
                                    // stretch.
                                    const auto* other = impl.train(id);
                                    const auto head = other ? other->leading_end() : std::nullopt;
                                    if (!head) continue;
                                    for (const auto& span : way.spans) {
                                        if (go && span.node == head->node && span.forward != head->forward) {
                                            go = false;
                                            waits(s, 3, trf("train %s comes this way on the stretch beyond its end", impl.train_label(id).c_str()));
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
            // A point to start from: no other driven train between the
            // train (or its previous segment's end) and it.
            if (go && s.state == 0 && start && points[*start].data->type == 1 && !(route.data->flags & 4u)) {
                std::optional<simulation::TrackLocation> from;
                if (const auto previous = impl.previous_segment(i)) {
                    const auto& p = impl.segments[*previous];
                    if (const auto* p_leg = Impl::leg_of(p.path, p.reverse)) from = p_leg->at(p_leg->length());
                } else if (const auto head = s.reversed ? t->run.train->rear_end() : t->run.train->front_end()) {
                    from = simulation::TrackLocation{head->node(), head->offset(), s.reversed ? !head->forward() : head->forward()};
                }
                const auto to = leg->at(0.0);
                if (from && to) {
                    simulation::PathPlan plan;
                    plan.name = "approach";
                    plan.start = *from;
                    plan.points = {{.kind = simulation::PlanPointKind::end, .node = to->node, .offset = to->offset}};
                    const auto approach = simulation::build_route(impl.network, plan);
                    if (approach.ok() && approach.legs.size() == 1) {
                        if (const auto other = others_on(s.train, approach.legs[0], 0.0, approach.legs[0].length(), true)) {
                            go = false;
                            waits(s, 3, trf("train %s is between the train and the route's start", impl.train_label(*other).c_str()));
                        }
                    }
                }
            }
            if (!go) continue;
            // Its junctions (0x46A10C): none locked or held for another
            // train's route; with the checks on, no other train on the track
            // between them.
            const bool check = !(end && (points[*end].data->flags & 4u)) && !(route.data->flags & 4u);
            const bool partial = (route.data->flags & 8u) != 0;
            std::vector<std::pair<std::uint32_t, std::uint32_t>> junctions = path->junctions;
            if (s.reverse) std::reverse(junctions.begin(), junctions.end());
            std::size_t free = 0;
            std::string blocked, blocked_key; // the first junction not free: why
            for (std::size_t k = 0; k < junctions.size(); ++k) {
                const auto node = junctions[k].first;
                // The interlocking's own: it answers for it when the way is asked.
                if (impl.interlocked(node)) {
                    ++free;
                    continue;
                }
                const auto holder = impl.holder(node);
                if (impl.locked.contains(node)) {
                    blocked = trf("junction %u is locked by the dispatcher", static_cast<unsigned>(node));
                    break;
                }
                if (holder && *holder != s.train && !impl.waits_for(*holder, s.train, node, *leg)) {
                    blocked = is_free_route(*holder)
                                  ? trf("junction %u is on route %s (no train)", static_cast<unsigned>(node), impl.train_label(*holder).c_str())
                                  : trf("junction %u is on train %s's route", static_cast<unsigned>(node), impl.train_label(*holder).c_str());
                    break;
                }
                if (const auto* r = impl.release_lock(node, s.train, junctions[k].second)) {
                    blocked = trf("junction %u is held %.0f s more: train %s approaches its route given up", static_cast<unsigned>(node),
                                  (std::max)(0.0, r->left), impl.train_label(r->train).c_str());
                    blocked_key = "held " + std::to_string(node) + " " + std::to_string(r->train);
                    break;
                }
                if (check && k + 1 < junctions.size()) {
                    double a = -1.0, b = -1.0;
                    for (const auto& j : leg->junctions) {
                        if (j.junction == node && a < 0.0) a = j.distance;
                        if (j.junction == junctions[k + 1].first && b < 0.0) b = j.distance;
                    }
                    if (a >= 0.0 && b > a)
                        if (const auto other = others_on(s.train, *leg, a + 1.0, b - 1.0, false)) {
                            blocked = trf("train %s is between junctions %u and %u", impl.train_label(*other).c_str(), static_cast<unsigned>(node),
                                          static_cast<unsigned>(junctions[k + 1].first));
                            break;
                        }
                }
                ++free;
            }
            const bool whole = free == junctions.size();
            if (!whole && !partial) {
                waits(s, 3, blocked, blocked_key);
                continue;
            }
            // Thrown to their branches (to everyone, 0x460A).
            std::size_t thrown = 0;
            for (std::size_t k = 0; k < free; ++k) {
                const auto [node, branch] = junctions[k];
                const auto* state = impl.network.junction(node);
                if (!state) break;
                if (state->selected != branch && !impl.interlocked(node)) {
                    if (!impl.network.throw_junction(node, branch)) break;
                    const auto bytes = junction_package({.index = node - 1, .branch = branch,
                                                         .lock = static_cast<std::uint8_t>(impl.locked.contains(node) ? 1 : 0)});
                    for (const auto& [_, user] : impl.users) {
                        if (user.playing && user.connection) transport_.send(user.connection, bytes);
                    }
                }
                ++thrown;
            }
            s.thrown = static_cast<std::uint16_t>(thrown);
            // The train's route to its end (0x40918C), or, set part of the
            // way, to the last route point before the first junction not set.
            std::optional<simulation::TrackLocation> to;
            double target = -1.0; // how far along its leg
            if (thrown == junctions.size()) {
                to = leg->at(leg->length());
                target = leg->length();
            } else {
                double limit = leg->length();
                for (const auto& j : leg->junctions) {
                    if (j.junction == junctions[thrown].first) {
                        limit = j.distance;
                        break;
                    }
                }
                double best = -1.0;
                for (const auto& point : points) {
                    for (const auto& place : {point.place1, point.place2}) {
                        if (!place) continue;
                        if (const auto d = leg->locate(place->node, place->offset); d && *d > best && *d < limit - 1.0) best = *d;
                    }
                }
                if (best > 1.0) {
                    to = leg->at(best);
                    target = best;
                }
            }
            // Set part of the way (state 2), the train's route is laid
            // again only when it gets further, or when the train has none
            // now: laid every step, it shrank when a junction was briefly
            // held, closing signals ahead of the train, and 0x4619 went to
            // everyone up to 72 times a second (review of 2026-11-29; RTS
            // goes further on later steps).
            const bool again = s.state != 2 || target > s.laid_to + 0.5 || !impl.routes.contains(s.train);
            std::string result;
            bool laid = false;
            if (to && again) {
                // Set the whole way onto a stretch whose signals that way only
                // a route opens (a wrong-track run): the train's route goes on
                // over the stretch to its far end (Impl::stretch_end, testers
                // 2026-12-21); not laid so far (the switches on the stretch
                // set elsewhere, over 50 km ahead), to the segment's end as
                // before. The interlocking (one route system) receives such a
                // train itself (its rules 13).
                bool on = false;
                if (!impl.route_system && thrown == junctions.size())
                    if (const auto far = impl.stretch_end(s, *leg, stretch_reach)) on = lay_route_to(s.train, *far, s.reversed, result);
                // One route system: the way by the segment's own branches, the interlocking throws them.
                if (on || (impl.route_system ? lay_route_along(s.train, *to, s.reversed, junctions, result) : lay_route_to(s.train, *to, s.reversed, result))) {
                    s.path = path;
                    s.state = thrown == junctions.size() ? 1 : 2;
                    s.laid_to = s.state == 2 ? target : -1.0;
                    laid = true;
                } else {
                    // Once per reason: it waits with its switches set and its
                    // signals shut, and nothing said why (2026-11-28, an
                    // entry signal red over a set route).
                    waits(s, 3, trf("the train's route cannot be laid: %s", result.c_str()));
                }
            }
            // Set the whole way: it does not wait; else, why not further (a
            // junction not thrown, a junction not reached).
            if (s.state == 1) {
                waits(s, 0, {});
            } else if (laid || !to || !again) {
                if (thrown < free)
                    waits(s, 3, trf("junction %u could not be thrown", static_cast<unsigned>(junctions[thrown].first)));
                else if (!blocked.empty())
                    waits(s, 3, blocked, blocked_key);
            }
        }
        if (std::pair{s.state, s.thrown} != before) send_segment(i, P(Package::route_segment_state));
    }
}

// --- the mods' messages (protocol v2 revision 3) ------------------------------------

bool GameServer::send_mods_message(const std::uint32_t user, const std::uint32_t type, const net::Bytes& body) {
    const auto it = impl_->users.find(user);
    if (it == impl_->users.end() || !it->second.connection || !it->second.v2 || it->second.revision < net::v2::mods_revision) return false;
    transport_.send_message(it->second.connection, type, body);
    return true;
}

void GameServer::set_mods_handler(std::function<void(std::uint32_t, std::uint32_t, net::ByteView)> handler) {
    mods_handler_ = std::move(handler);
}

// --- the dispatchers' consoles' messages (protocol v2, 48 to 79) --------------------

bool GameServer::send_signalling_message(const std::uint32_t user, const std::uint32_t type, const net::Bytes& body) {
    const auto it = impl_->users.find(user);
    if (it == impl_->users.end() || !it->second.connection || !it->second.v2 || !it->second.console) return false;
    transport_.send_message(it->second.connection, type, body);
    return true;
}

void GameServer::set_signalling_handler(std::function<void(std::uint32_t, std::uint32_t, net::ByteView)> handler) {
    signalling_handler_ = std::move(handler);
}

void GameServer::set_signal_reports(std::function<void(std::uint32_t, const net::v2::SignalReport&)> handler) {
    signal_reports_ = std::move(handler);
}

bool GameServer::answer_signal_report(const std::uint32_t user, const net::v2::SignalAnswer& answer) {
    const auto it = impl_->users.find(user);
    if (it == impl_->users.end() || !it->second.connection || !it->second.v2 || it->second.revision < net::v2::signal_reports_revision) return false;
    transport_.send_message(it->second.connection, static_cast<std::uint32_t>(net::v2::MessageType::signal_answer), net::v2::encode(answer));
    return true;
}

void GameServer::set_selector_hears(std::function<std::vector<std::uint32_t>(std::uint32_t)> hears) {
    selector_hears_ = std::move(hears);
}

} // namespace openrts::server

// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <openrts/net/wire.hpp>

// Text chat and voice between openRTS players and dispatchers through an
// openRTS server (openRTS's own, 2026-12-06; docs/net.md, "Chat and voice").
// A player says it takes them in its hello, the server in its answer
// (net::openrts_feature_chat, net::openrts_feature_voice, play.hpp); a
// dispatcher's console takes them from any openRTS server.
namespace openrts::net {

// 0x45DF openrts_chat, both ways: u8 kind, u8 flags (bit 0: from a
// dispatcher's console), text_u16 from (the sender's nick: the server
// fills it in, a player's own is ignored), text_u16 to (a private
// message's addressee, else empty), text_u16 text.
enum class ChatKind : std::uint8_t {
    all = 0,      // to everyone in the game
    personal = 1, // to `to` alone (and back to its sender)
    server = 2,   // the server's own word (its console's `chat`)
};
struct ChatMessage {
    ChatKind kind = ChatKind::all;
    bool dispatcher = false;
    std::u16string from;
    std::u16string to;
    std::u16string text;
    bool operator==(const ChatMessage&) const = default;
};
// Longer text is cut to this many UTF-16 units, by the sender and the server.
inline constexpr std::size_t chat_longest = 400;
[[nodiscard]] Bytes encode_chat(const ChatMessage& message);
[[nodiscard]] std::optional<ChatMessage> decode_chat(ByteView body);

// The radio's channels (2026-12-31, testers: a shunting locomotive waited
// for its turn on the air behind every train's report): the train radio's,
// the only one before and everyone's at first, and the station radio's, for
// shunting: a short reach, the dispatchers' zones of its own. A talk and a
// radio call go on the one its speaker chose. Who hears which each client
// says itself (v2::RadioChannels); one that has not said it, the train
// radio's alone. From protocol v2's revision 8
// (v2::station_channel_revision): an older openRTS, and RTS's protocol,
// have the train radio's alone, and to them and from them goes nothing of
// the other but what is heard directly (voice_near).
enum class RadioChannel : std::uint32_t {
    train = 0,
    station = 1,
};
// A set of channels, a bit each.
[[nodiscard]] constexpr std::uint32_t radio_channel_bit(const RadioChannel channel) noexcept {
    return std::uint32_t{1} << static_cast<std::uint32_t>(channel);
}
inline constexpr std::uint32_t radio_channel_all = 3;

// 0x45DE openrts_voice, both ways: one 20 ms Opus frame of a talk (48 kHz,
// mono). u32 the speaker (the server's user id; 0 from a player), u16 its
// sequence (by talk, wrapping), u8 flags (bit 0: the talk ends with it, the
// key let go; bit 1: the speaker is a dispatcher; bit 2: he talks aloud,
// not on the radio; bit 3: heard directly, the place follows; bit 4: on the
// dispatchers' selector, not on the radio; bit 5: on the station radio's
// channel, only between peers of revision 8), text_u16 the
// speaker's nick (the server's; none from a player), u8 gain and u8 signal
// (0..255 for 0..1, the server's for this listener: how loud, and how clear
// the radio is), u32 the distance (m), with bit 3 the speaker's place (i16
// tile x, i16 tile z, f32 x, y, z as player_pos has it), u16 length and the
// Opus bytes (none with the end alone). By UDP when the player's datagrams
// are live (net/datagram.hpp), else TCP.
//
// To a peer of protocol v2's revision 6 (2026-12-27, voice at a poor link)
// after the Opus bytes: u8 the talk's number (the speaker's talks counted,
// wrapping: a talk whose end was lost is not taken for the next one), u8
// how many repeats follow (0 by TCP, at most voice_repeats by UDP), each u8
// how many frames before this one it is, u16 length and its Opus bytes. The
// losses seen were nearly all of one or two frames in a row (the event of
// 2026-12-26), so the two frames before in every datagram bring them back.
// Older peers get and send the form above alone; they read no further than
// the Opus bytes.
//
// Heard directly (2026-12-06): a talk aloud reaches those within
// voice_aloud_reach, and a radio talk those within voice_near (the same cab
// or section: the helper hears his engineer, not his radio), as a voice in
// the world at the speaker's place, not through the radio.
struct VoicePlace {
    std::int16_t tile_x{}, tile_z{};
    float x{}, y{}, z{};
    bool operator==(const VoicePlace&) const = default;
};
// One of the frames before, said again (revision 6).
struct VoiceRepeat {
    std::uint8_t back = 1; // so many frames before the frame it comes with
    Bytes opus;
    bool operator==(const VoiceRepeat&) const = default;
};
struct VoiceFrame {
    std::uint32_t speaker{};
    std::uint16_t sequence{};
    bool last = false;
    bool dispatcher = false;
    std::u16string nick;
    float gain = 1.0f;
    float signal = 1.0f;
    // The speaker's distance from this listener, m (the server's, between
    // two players' places); voice_no_distance: none (a dispatcher, unknown).
    std::uint32_t distance = 0xFFFFFFFFu;
    // The speaker talks aloud (his "aloud" key), not on the radio.
    bool aloud = false;
    // A dispatcher's console on the selector (signalling/session.hpp), not
    // on the radio (bit 4, 2026-12-18): the server relays it to the consoles
    // in the same talk by the selector's rules (the DNC's channel, a line of
    // two neighbouring stations) and to nobody else: no radio zone, no
    // distance. A server without it takes the bit for nothing and the talk
    // for the radio's, so a console sends it only where the server said it
    // carries the selector's voice (wire::Seated::voice).
    bool selector = false;
    // The radio's channel of the talk (bit 5, 2026-12-31); of one aloud or
    // on the selector nothing.
    RadioChannel channel = RadioChannel::train;
    // Heard directly, from there (the server's, for this listener).
    std::optional<VoicePlace> place;
    Bytes opus;
    // Revision 6: the talk's number, the frames before it again; none: the
    // older form.
    std::optional<std::uint8_t> talk;
    std::vector<VoiceRepeat> repeats;
    // Not on the wire, VoiceCollector's: the first of a talk; out of a repeat.
    bool begins = false;
    bool restored = false;
    bool operator==(const VoiceFrame&) const = default;
};
inline constexpr std::uint32_t voice_no_distance = 0xFFFFFFFFu;
// An Opus frame longer than this is refused (24 kbit/s gives about 60 bytes).
inline constexpr std::size_t voice_largest = 400;
// The frames before that a datagram has again.
inline constexpr std::uint16_t voice_repeats = 2;
// A talk's end by UDP is said so many times: no frame after it has it again.
inline constexpr int voice_end_copies = 3;
// `largest`: the repeats that would make the body longer are left out, the
// oldest first (a datagram's bound; 24 kbit/s is far from it).
[[nodiscard]] Bytes encode_voice(const VoiceFrame& frame, std::size_t largest = ~std::size_t{0});
[[nodiscard]] std::optional<VoiceFrame> decode_voice(ByteView body);

// The last frames of a talk, for the datagrams after them: the talker's own
// and the server's of each speaker it relays.
class VoiceHistory {
public:
    // The frames before this one, at most voice_repeats, the oldest first.
    [[nodiscard]] std::vector<VoiceRepeat> before(std::uint16_t sequence) const;
    void keep(std::uint16_t sequence, const Bytes& opus);
    void clear() { kept_.clear(); }

private:
    std::vector<std::pair<std::uint16_t, Bytes>> kept_;
};

// One frame to one peer: by UDP through `datagram` (false: it does not get
// through), with the frames `before` it when the peer takes them
// (`repeats`: revision 6), a talk's end voice_end_copies times; else through
// `stream`, TCP, which loses nothing. An older peer gets the older form.
void send_voice(VoiceFrame frame, bool repeats, std::vector<VoiceRepeat> before, const std::function<bool(const Bytes&)>& datagram,
                const std::function<void(const Bytes&)>& stream);

// The talker's side: his talks counted, their last frames kept.
class VoiceSender {
public:
    void send(VoiceFrame frame, bool repeats, const std::function<bool(const Bytes&)>& datagram, const std::function<void(const Bytes&)>& stream);

private:
    VoiceHistory said_;
    std::uint8_t talk_ = 0;
    bool over_ = false; // the last frame ended its talk
};

// One speaker's talks put together where they come (the server, a
// listener): each frame once, whether it came by itself, in a repeat or
// both, by UDP or TCP.
class VoiceCollector {
public:
    // What `frame` brings that has not come before, in the talk's order:
    // the frames it repeats (VoiceFrame::restored), then itself; the first
    // of a talk marked (VoiceFrame::begins). Nothing: all of it came
    // before, or it is a talk's that has ended. `now`: s, any clock.
    [[nodiscard]] std::vector<VoiceFrame> take(VoiceFrame frame, double now);

private:
    [[nodiscard]] bool came(std::uint16_t sequence) const noexcept;
    void mark(std::uint16_t sequence) noexcept;
    bool any_ = false, ended_ = false;
    std::optional<std::uint8_t> talk_;
    std::uint16_t newest_ = 0;
    std::uint64_t came_ = 0; // bit k: newest_ - k
    double at_ = 0.0;
};

// The voice's reach between two players (the server's; the dispatcher has
// none, voice.cpp): from full at their places to `voice_far_gain` at
// `voice_reach` m, nothing farther. The dispatcher is heard everywhere at
// `voice_dispatcher_gain`, and hears so. The listener mixes at most
// `voice_channels` talks at once; the server sends him no more.
inline constexpr double voice_reach = 10000.0;
// The station radio's between two players: a station and its approaches.
inline constexpr double voice_station_reach = 4000.0;
[[nodiscard]] constexpr double radio_reach(const RadioChannel channel) noexcept {
    return channel == RadioChannel::station ? voice_station_reach : voice_reach;
}
inline constexpr float voice_far_gain = 0.2f;
inline constexpr float voice_dispatcher_gain = 0.7f;
inline constexpr std::size_t voice_channels = 5;
// A talk aloud is heard within 50 m; a radio talk within 15 m directly.
inline constexpr double voice_aloud_reach = 50.0;
inline constexpr double voice_near = 15.0;
// A voice heard directly, by the frame's distance (the server's, between the
// two players' places, both as old): full within voice_near (the same cab or
// section), then down to voice_direct_far_gain at voice_aloud_reach; full
// with none. Not by the listener's own place against the speaker's: that
// one lags a moving train by up to a quarter of a second and the way here,
// metres at speed (testers 2026-12-07: the helper all but unheard).
inline constexpr float voice_direct_far_gain = 0.3f;
[[nodiscard]] float direct_voice_gain(std::uint32_t distance);
struct VoiceLevel {
    float gain{};
    float signal{};
};
// Between two players `distance` m apart (below 0: either's place unknown,
// not heard); nothing beyond the reach.
[[nodiscard]] std::optional<VoiceLevel> voice_level(double distance, double reach = voice_reach);
[[nodiscard]] VoiceLevel dispatcher_voice_level();

// A dispatcher's radio zone (2026-12-12, testers: dispatchers of their own
// stations heard all over the route): circles on the route's map, set at
// his console. A player outside every circle neither hears him nor is
// heard by him; no circles: the whole route, as before. Dispatchers hear
// each other everywhere, but a console hears the others only with its
// "Hear the other dispatchers" (off at first, 2026-12-12; the console drops
// their frames). The console keeps it and sends it when it comes.
//
// 0x45DB openrts_radio_zone, console -> server: u8 the count (at most
// radio_zone_circles) and so many circles: i16 tile x, i16 tile z, f32 x,
// f32 z (the centre, as player_pos has places), f32 the radius (m).
// 0x45DA openrts_radio_zones, server -> consoles: every dispatcher's: u16
// the count, then each: text_u16 his nick and his zone as above.
//
// Rectangles (2026-12-21, testers: a varied route took many overlapping
// circles of different sizes): a zone has circles and turned rectangles,
// at most radio_zone_shapes together; a place is in it when it is in any
// of them. They go after the old form, which older servers and consoles
// read alone and whose trailing bytes they leave (every one since v0.69.0):
// the old form's circles are the zone's own, then for each rectangle
// circles round it (radio_rectangle_circles: they cover it, a little more
// than it), so an older server filters by about the rectangle, never by
// "no circles: the whole route". Then u8 1 (the extension's version), and
// in 0x45DB: u8 how many of the circles are the zone's own (the first
// ones; the rest stand for the rectangles), u8 the rectangles, each i16
// tile x, i16 tile z, f32 x, f32 z (the centre), f32 its length, f32 its
// width (m, as a circle's radius is kept), f32 its angle (degrees
// anticlockwise from the route's x, east, to its z, north: its length's
// way; kept within 0..360); in 0x45DA: per dispatcher, in the list's
// order, u8 its own circles, u8 its rectangles and the rectangles. A
// reader of the extension drops the standing-in circles; a zone without
// it is its circles alone, as before.
//
// The station radio's zone (2026-12-31, testers: a zone of its own for the
// shunting): a second set of shapes; none drawn, it is as the train radio's.
// It goes after the extension, whose readers up to v0.81.0 leave what
// follows it: u8 1 (this part's version), then in 0x45DB that zone's
// circles in the old form (its own alone, none standing for a rectangle)
// and its extension's part without the version; in 0x45DA the same per
// dispatcher, in the list's order. With none drawn there is no such part.
struct RadioCircle {
    std::int16_t tile_x{}, tile_z{};
    float x{}, z{};
    float radius{}; // m
    bool operator==(const RadioCircle&) const = default;
};
struct RadioRectangle {
    std::int16_t tile_x{}, tile_z{};
    float x{}, z{};      // the centre
    float length{};      // m, along `angle`
    float width{};       // m, across
    float angle{};       // degrees, 0..360
    bool operator==(const RadioRectangle&) const = default;
};
struct RadioZone {
    std::vector<RadioCircle> circles;       // none of either: the whole route
    std::vector<RadioRectangle> rectangles;
    [[nodiscard]] bool empty() const noexcept { return circles.empty() && rectangles.empty(); }
    [[nodiscard]] std::size_t shapes() const noexcept { return circles.size() + rectangles.size(); }
    bool operator==(const RadioZone&) const = default;
};
struct DispatcherZone {
    std::u16string nick;
    RadioZone zone;
    RadioZone station; // the station radio's; none: as `zone`
    bool operator==(const DispatcherZone&) const = default;
};
// The old form's limit (an older reader refuses more circles), and so the
// circles and rectangles together.
inline constexpr std::size_t radio_zone_circles = 16;
inline constexpr std::size_t radio_zone_shapes = 16;
// A circle's radius, a rectangle's length and width are kept within these (m).
inline constexpr float radio_zone_smallest = 100.0f;
inline constexpr float radio_zone_largest = 100000.0f;
[[nodiscard]] Bytes encode_radio_zone(const RadioZone& zone, const RadioZone& station = {});
// `station`, when given: the station radio's zone, none when it has none.
[[nodiscard]] std::optional<RadioZone> decode_radio_zone(ByteView body, RadioZone* station = nullptr);
[[nodiscard]] Bytes encode_radio_zones(const std::vector<DispatcherZone>& zones);
// `rectangles`, when given: whether the sender wrote the extension (a server
// that takes rectangles).
[[nodiscard]] std::optional<std::vector<DispatcherZone>> decode_radio_zones(ByteView body, bool* rectangles = nullptr);
// Whether a place (tile and its x, z) is in the zone; true with no shapes.
[[nodiscard]] bool in_radio_zone(const RadioZone& zone, std::int32_t tile_x, std::int32_t tile_z, double x, double z);
[[nodiscard]] bool in_radio_circle(const RadioCircle& circle, std::int32_t tile_x, std::int32_t tile_z, double x, double z);
[[nodiscard]] bool in_radio_rectangle(const RadioRectangle& rectangle, std::int32_t tile_x, std::int32_t tile_z, double x, double z);
// Whether two zones have a place in common (their edges touching too); one
// with no shapes is the whole route.
[[nodiscard]] bool radio_zones_touch(const RadioZone& a, const RadioZone& b);
// An angle in degrees within 0..360.
[[nodiscard]] float radio_angle(float degrees);
// The zone within radio_zone_shapes (its circles first), its sizes within
// their bounds and its angles within 0..360, as it goes on the wire.
void trim_radio_zone(RadioZone& zone);
// The old form's circles: the zone's own, then for each rectangle circles
// along it that cover it, at most radio_zone_circles in all (the spare ones
// to the rectangles whose circles are widest).
[[nodiscard]] std::vector<RadioCircle> radio_rectangle_circles(const RadioZone& zone);
// The zone as the console keeps it for a route (viewer_state.ini's
// "console_radio_zone" after the route and a tab): "tile_x tile_z x z
// radius" a circle, "R tile_x tile_z x z length width angle" a rectangle,
// ';' between them. An older game skips the rectangles (a field not a
// number) and keeps the circles. The station radio's zone is kept the same
// way under a key of its own ("console_station_zone").
[[nodiscard]] std::string radio_zone_text(const RadioZone& zone);
[[nodiscard]] RadioZone radio_zone_from_text(std::string_view text);

} // namespace openrts::net

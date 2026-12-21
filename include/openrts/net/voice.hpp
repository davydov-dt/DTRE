#pragma once

#include <cstdint>
#include <optional>
#include <string>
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

// 0x45DE openrts_voice, both ways: one 20 ms Opus frame of a talk (48 kHz,
// mono). u32 the speaker (the server's user id; 0 from a player), u16 its
// sequence (by talk, wrapping), u8 flags (bit 0: the talk ends with it, the
// key let go; bit 1: the speaker is a dispatcher; bit 2: he talks aloud,
// not on the radio; bit 3: heard directly, the place follows; bit 4: on the
// dispatchers' selector, not on the radio), text_u16 the
// speaker's nick (the server's; none from a player), u8 gain and u8 signal
// (0..255 for 0..1, the server's for this listener: how loud, and how clear
// the radio is), u32 the distance (m), with bit 3 the speaker's place (i16
// tile x, i16 tile z, f32 x, y, z as player_pos has it), u16 length and the
// Opus bytes (none with the end alone). By UDP when the player's datagrams
// are live (net/datagram.hpp), else TCP.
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
    // Heard directly, from there (the server's, for this listener).
    std::optional<VoicePlace> place;
    Bytes opus;
    bool operator==(const VoiceFrame&) const = default;
};
inline constexpr std::uint32_t voice_no_distance = 0xFFFFFFFFu;
// An Opus frame longer than this is refused (24 kbit/s gives about 60 bytes).
inline constexpr std::size_t voice_largest = 400;
[[nodiscard]] Bytes encode_voice(const VoiceFrame& frame);
[[nodiscard]] std::optional<VoiceFrame> decode_voice(ByteView body);

// The voice's reach between two players (the server's; the dispatcher has
// none, voice.cpp): from full at their places to `voice_far_gain` at
// `voice_reach` m, nothing farther. The dispatcher is heard everywhere at
// `voice_dispatcher_gain`, and hears so. The listener mixes at most
// `voice_channels` talks at once; the server sends him no more.
inline constexpr double voice_reach = 10000.0;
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
[[nodiscard]] std::optional<VoiceLevel> voice_level(double distance);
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
struct RadioCircle {
    std::int16_t tile_x{}, tile_z{};
    float x{}, z{};
    float radius{}; // m
    bool operator==(const RadioCircle&) const = default;
};
struct RadioZone {
    std::vector<RadioCircle> circles; // none: the whole route
    bool operator==(const RadioZone&) const = default;
};
struct DispatcherZone {
    std::u16string nick;
    RadioZone zone;
    bool operator==(const DispatcherZone&) const = default;
};
inline constexpr std::size_t radio_zone_circles = 16;
// A circle's radius is kept within these (m).
inline constexpr float radio_zone_smallest = 100.0f;
inline constexpr float radio_zone_largest = 100000.0f;
[[nodiscard]] Bytes encode_radio_zone(const RadioZone& zone);
[[nodiscard]] std::optional<RadioZone> decode_radio_zone(ByteView body);
[[nodiscard]] Bytes encode_radio_zones(const std::vector<DispatcherZone>& zones);
[[nodiscard]] std::optional<std::vector<DispatcherZone>> decode_radio_zones(ByteView body);
// Whether a place (tile and its x, z) is in the zone; true with no circles.
[[nodiscard]] bool in_radio_zone(const RadioZone& zone, std::int32_t tile_x, std::int32_t tile_z, double x, double z);

} // namespace openrts::net

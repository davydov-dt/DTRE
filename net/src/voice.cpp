#include <openrts/net/voice.hpp>

#include <algorithm>
#include <cmath>

namespace openrts::net {

namespace {

std::uint8_t level_byte(const float value) {
    return static_cast<std::uint8_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
}

std::u16string cut(std::u16string text, const std::size_t longest) {
    if (text.size() > longest) text.resize(longest);
    return text;
}

} // namespace

Bytes encode_chat(const ChatMessage& message) {
    WireWriter w;
    w.u8(static_cast<std::uint8_t>(message.kind));
    w.u8(message.dispatcher ? 1 : 0);
    w.text_u16(cut(message.from, 64));
    w.text_u16(cut(message.to, 64));
    w.text_u16(cut(message.text, chat_longest));
    return w.take();
}

std::optional<ChatMessage> decode_chat(const ByteView body) {
    WireReader r(body);
    ChatMessage m;
    const auto kind = r.u8();
    const auto flags = r.u8();
    m.from = r.text_u16();
    m.to = r.text_u16();
    m.text = r.text_u16();
    if (!r.ok() || kind > static_cast<std::uint8_t>(ChatKind::server)) return std::nullopt;
    m.kind = static_cast<ChatKind>(kind);
    m.dispatcher = (flags & 1) != 0;
    m.text = cut(std::move(m.text), chat_longest);
    return m;
}

Bytes encode_voice(const VoiceFrame& frame) {
    WireWriter w;
    w.u32(frame.speaker);
    w.u16(frame.sequence);
    w.u8(static_cast<std::uint8_t>((frame.last ? 1 : 0) | (frame.dispatcher ? 2 : 0) | (frame.aloud ? 4 : 0) | (frame.place ? 8 : 0)));
    w.text_u16(cut(frame.nick, 64));
    w.u8(level_byte(frame.gain));
    w.u8(level_byte(frame.signal));
    w.u32(frame.distance);
    if (frame.place) {
        w.i16(frame.place->tile_x);
        w.i16(frame.place->tile_z);
        w.f32(frame.place->x);
        w.f32(frame.place->y);
        w.f32(frame.place->z);
    }
    const auto size = (std::min)(frame.opus.size(), voice_largest);
    w.u16(static_cast<std::uint16_t>(size));
    w.bytes(ByteView(frame.opus.data(), size));
    return w.take();
}

std::optional<VoiceFrame> decode_voice(const ByteView body) {
    WireReader r(body);
    VoiceFrame f;
    f.speaker = r.u32();
    f.sequence = r.u16();
    const auto flags = r.u8();
    f.nick = r.text_u16();
    f.gain = r.u8() / 255.0f;
    f.signal = r.u8() / 255.0f;
    f.distance = r.u32();
    if ((flags & 8) != 0) {
        VoicePlace p;
        p.tile_x = r.i16();
        p.tile_z = r.i16();
        p.x = r.f32();
        p.y = r.f32();
        p.z = r.f32();
        f.place = p;
    }
    const auto size = r.u16();
    if (!r.ok() || size > voice_largest) return std::nullopt;
    const auto opus = r.bytes(size);
    if (!r.ok()) return std::nullopt;
    f.opus.assign(opus.begin(), opus.end());
    f.last = (flags & 1) != 0;
    f.dispatcher = (flags & 2) != 0;
    f.aloud = (flags & 4) != 0;
    return f;
}

std::optional<VoiceLevel> voice_level(const double distance) {
    if (distance < 0.0 || distance > voice_reach) return std::nullopt;
    const auto closeness = static_cast<float>(1.0 - distance / voice_reach);
    return VoiceLevel{.gain = voice_far_gain + (1.0f - voice_far_gain) * closeness, .signal = closeness};
}

float direct_voice_gain(const std::uint32_t distance) {
    if (distance == voice_no_distance || distance <= voice_near) return 1.0f;
    const double share = std::clamp((static_cast<double>(distance) - voice_near) / (voice_aloud_reach - voice_near), 0.0, 1.0);
    return static_cast<float>(1.0 - (1.0 - voice_direct_far_gain) * share);
}

VoiceLevel dispatcher_voice_level() {
    return {.gain = voice_dispatcher_gain, .signal = 1.0f};
}

} // namespace openrts::net

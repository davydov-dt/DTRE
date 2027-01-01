// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/net/voice.hpp>

#include <openrts/net/datagram.hpp>

#include <algorithm>
#include <cmath>
#include <locale>
#include <sstream>
#include <utility>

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

Bytes encode_voice(const VoiceFrame& frame, const std::size_t largest) {
    WireWriter w;
    w.u32(frame.speaker);
    w.u16(frame.sequence);
    w.u8(static_cast<std::uint8_t>((frame.last ? 1 : 0) | (frame.dispatcher ? 2 : 0) | (frame.aloud ? 4 : 0) | (frame.place ? 8 : 0) |
                                      (frame.selector ? 16 : 0) |
                                      (frame.channel == RadioChannel::station && !frame.aloud && !frame.selector ? 32 : 0)));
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
    if (!frame.talk) return w.take();
    w.u8(*frame.talk);
    // The repeats that fit, the newest first to be kept; written the oldest
    // first, as the talk had them.
    std::vector<const VoiceRepeat*> kept;
    std::size_t length = w.data().size() + 1;
    for (auto it = frame.repeats.rbegin(); it != frame.repeats.rend() && kept.size() < 255; ++it) {
        if (it->back == 0 || it->opus.empty() || it->opus.size() > voice_largest) continue;
        if (length + 3 + it->opus.size() > largest) break;
        length += 3 + it->opus.size();
        kept.push_back(&*it);
    }
    w.u8(static_cast<std::uint8_t>(kept.size()));
    for (auto it = kept.rbegin(); it != kept.rend(); ++it) {
        w.u8((*it)->back);
        w.u16(static_cast<std::uint16_t>((*it)->opus.size()));
        w.bytes(ByteView((*it)->opus.data(), (*it)->opus.size()));
    }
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
    f.selector = (flags & 16) != 0;
    if ((flags & 32) != 0 && !f.aloud && !f.selector) f.channel = RadioChannel::station;
    if (r.at_end()) return f; // an older openRTS's
    f.talk = r.u8();
    const auto count = r.u8();
    for (std::uint8_t i = 0; i < count && r.ok(); ++i) {
        VoiceRepeat repeat;
        repeat.back = r.u8();
        const auto length = r.u16();
        if (!r.ok() || length > voice_largest) return std::nullopt;
        const auto bytes = r.bytes(length);
        if (!r.ok()) return std::nullopt;
        repeat.opus.assign(bytes.begin(), bytes.end());
        if (repeat.back != 0 && !repeat.opus.empty()) f.repeats.push_back(std::move(repeat));
    }
    if (!r.ok()) return std::nullopt;
    return f;
}

std::vector<VoiceRepeat> VoiceHistory::before(const std::uint16_t sequence) const {
    std::vector<VoiceRepeat> out;
    for (std::uint16_t back = voice_repeats; back > 0; --back) {
        const auto it = std::find_if(kept_.begin(), kept_.end(), [&](const auto& k) { return k.first == static_cast<std::uint16_t>(sequence - back); });
        if (it != kept_.end()) out.push_back({.back = static_cast<std::uint8_t>(back), .opus = it->second});
    }
    return out;
}

void VoiceHistory::keep(const std::uint16_t sequence, const Bytes& opus) {
    if (opus.empty()) return;
    kept_.emplace_back(sequence, opus);
    // A few more than the repeats: one that came late takes no newer one's place.
    if (kept_.size() > 2u * voice_repeats) kept_.erase(kept_.begin());
}

void send_voice(VoiceFrame frame, const bool repeats, std::vector<VoiceRepeat> before, const std::function<bool(const Bytes&)>& datagram,
                const std::function<void(const Bytes&)>& stream) {
    if (!repeats) frame.talk.reset();
    frame.repeats = std::move(before);
    const auto body = encode_voice(frame, datagram_body_largest);
    if (datagram(body)) {
        if (repeats && frame.last)
            for (int i = 1; i < voice_end_copies; ++i) (void)datagram(body);
        return;
    }
    frame.repeats.clear();
    stream(encode_voice(frame));
}

void VoiceSender::send(VoiceFrame frame, const bool repeats, const std::function<bool(const Bytes&)>& datagram,
                       const std::function<void(const Bytes&)>& stream) {
    if (over_ || frame.sequence == 0) {
        ++talk_;
        said_.clear();
    }
    over_ = frame.last;
    frame.talk = talk_;
    auto before = said_.before(frame.sequence);
    said_.keep(frame.sequence, frame.opus);
    send_voice(std::move(frame), repeats, std::move(before), datagram, stream);
}

namespace {

// A talk's number other than the last one's for so long: whatever it is, a
// new talk (the speaker came back and counts afresh).
constexpr double talk_forgotten = 2.0;
// Without the talks' numbers (an older openRTS): a frame so many back, back
// at all after so long a silence, or the first one over again is a new
// talk's, the end of the one before lost.
constexpr int talk_restarted = 50;
constexpr double talk_paused = 0.5;

} // namespace

bool VoiceCollector::came(const std::uint16_t sequence) const noexcept {
    const auto back = static_cast<std::int16_t>(newest_ - sequence);
    return back >= 0 && (back >= 64 || (came_ >> back & 1u) != 0);
}

void VoiceCollector::mark(const std::uint16_t sequence) noexcept {
    const auto back = static_cast<std::int16_t>(newest_ - sequence);
    if (back >= 0) {
        if (back < 64) came_ |= std::uint64_t{1} << back;
        return;
    }
    came_ = -back >= 64 ? 0 : came_ << -back;
    came_ |= 1;
    newest_ = sequence;
}

std::vector<VoiceFrame> VoiceCollector::take(VoiceFrame frame, const double now) {
    std::vector<VoiceFrame> out;
    const int ahead = static_cast<std::int16_t>(frame.sequence - newest_);
    bool begins = !any_, again = false;
    if (any_ && frame.talk && talk_) {
        if (const auto later = static_cast<std::int8_t>(*frame.talk - *talk_); later != 0) {
            if (later < 0 && now - at_ < talk_forgotten) return out; // a late one of the talk before
            begins = true;
        } else if (ended_) {
            // Ended for this listener alone (out of the speaker's reach), it
            // goes on when he is back in it; else its end said again.
            if (ahead <= 0) return out;
            begins = again = true;
        }
    } else if (any_) {
        begins = ended_ || frame.talk.has_value() != talk_.has_value() || ahead <= -talk_restarted ||
                 (ahead < 0 && now - at_ > talk_paused) || (frame.sequence == 0 && came(0));
    }
    // The end alone, of a talk of which nothing came.
    if (begins && frame.opus.empty() && frame.repeats.empty()) return out;
    if (begins) {
        any_ = true;
        ended_ = false;
        talk_ = frame.talk;
        if (!again) {
            newest_ = static_cast<std::uint16_t>(frame.sequence - voice_repeats - 1);
            came_ = 0;
        }
    }
    auto repeats = std::exchange(frame.repeats, {});
    std::sort(repeats.begin(), repeats.end(), [](const VoiceRepeat& a, const VoiceRepeat& b) { return a.back > b.back; });
    for (auto& repeat : repeats) {
        const auto sequence = static_cast<std::uint16_t>(frame.sequence - repeat.back);
        if (repeat.opus.empty() || came(sequence)) continue;
        mark(sequence);
        auto& one = out.emplace_back(frame);
        one.sequence = sequence;
        one.last = false;
        one.restored = true;
        one.opus = std::move(repeat.opus);
    }
    if ((frame.last || !frame.opus.empty()) && !came(frame.sequence)) {
        mark(frame.sequence);
        if (frame.last) ended_ = true;
        out.push_back(std::move(frame));
    }
    if (out.empty()) return out;
    at_ = now;
    out.front().begins = begins;
    return out;
}

std::optional<VoiceLevel> voice_level(const double distance, const double reach) {
    if (distance < 0.0 || distance > reach) return std::nullopt;
    const auto closeness = static_cast<float>(1.0 - distance / reach);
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

namespace {

constexpr double degrees = 3.14159265358979323846 / 180.0;
constexpr std::uint8_t radio_shapes_version = 1;
constexpr std::uint8_t radio_station_version = 1; // of the station radio's part

float zone_size(const float metres) {
    return std::clamp(metres, radio_zone_smallest, radio_zone_largest);
}

// The old form (every reader's): the count and the circles.
void write_circles(WireWriter& w, const std::vector<RadioCircle>& circles) {
    const auto count = (std::min)(circles.size(), radio_zone_circles);
    w.u8(static_cast<std::uint8_t>(count));
    for (std::size_t i = 0; i < count; ++i) {
        const auto& c = circles[i];
        w.i16(c.tile_x);
        w.i16(c.tile_z);
        w.f32(c.x);
        w.f32(c.z);
        w.f32(c.radius);
    }
}

std::optional<std::vector<RadioCircle>> read_circles(WireReader& r) {
    std::vector<RadioCircle> circles;
    const auto count = r.u8();
    if (!r.ok() || count > radio_zone_circles) return std::nullopt;
    for (std::uint8_t i = 0; i < count; ++i) {
        RadioCircle c;
        c.tile_x = r.i16();
        c.tile_z = r.i16();
        c.x = r.f32();
        c.z = r.f32();
        c.radius = r.f32();
        if (!r.ok() || !std::isfinite(c.x) || !std::isfinite(c.z) || !std::isfinite(c.radius)) return std::nullopt;
        c.radius = zone_size(c.radius);
        circles.push_back(c);
    }
    return circles;
}

// The extension's part of one zone (trimmed): its own circles' count, its
// rectangles.
void write_shapes(WireWriter& w, const RadioZone& zone) {
    w.u8(static_cast<std::uint8_t>(zone.circles.size()));
    w.u8(static_cast<std::uint8_t>(zone.rectangles.size()));
    for (const auto& b : zone.rectangles) {
        w.i16(b.tile_x);
        w.i16(b.tile_z);
        w.f32(b.x);
        w.f32(b.z);
        w.f32(b.length);
        w.f32(b.width);
        w.f32(b.angle);
    }
}

// The extension's part of one zone onto its old form's circles: the own
// ones kept, the standing-in ones dropped.
bool read_shapes(WireReader& r, RadioZone& zone) {
    const auto own = r.u8();
    const auto count = r.u8();
    if (!r.ok() || own > zone.circles.size() || own + count > radio_zone_shapes) return false;
    zone.circles.resize(own);
    for (std::uint8_t i = 0; i < count; ++i) {
        RadioRectangle b;
        b.tile_x = r.i16();
        b.tile_z = r.i16();
        b.x = r.f32();
        b.z = r.f32();
        b.length = r.f32();
        b.width = r.f32();
        b.angle = r.f32();
        if (!r.ok() || !std::isfinite(b.x) || !std::isfinite(b.z) || !std::isfinite(b.length) || !std::isfinite(b.width) ||
            !std::isfinite(b.angle))
            return false;
        b.length = zone_size(b.length);
        b.width = zone_size(b.width);
        b.angle = radio_angle(b.angle);
        zone.rectangles.push_back(b);
    }
    return true;
}

RadioZone trimmed(RadioZone zone) {
    trim_radio_zone(zone);
    return zone;
}

// The station radio's zone (trimmed) in its part, and out of it.
void write_station(WireWriter& w, const RadioZone& zone) {
    write_circles(w, zone.circles);
    write_shapes(w, zone);
}

std::optional<RadioZone> read_station(WireReader& r) {
    auto circles = read_circles(r);
    if (!circles) return std::nullopt;
    RadioZone zone{.circles = std::move(*circles)};
    if (!read_shapes(r, zone)) return std::nullopt;
    return zone;
}

} // namespace

float radio_angle(const float degrees_in) {
    if (!std::isfinite(degrees_in)) return 0.0f;
    float a = std::fmod(degrees_in, 360.0f);
    if (a < 0.0f) a += 360.0f;
    return a >= 360.0f ? 0.0f : a;
}

void trim_radio_zone(RadioZone& zone) {
    if (zone.circles.size() > radio_zone_shapes) zone.circles.resize(radio_zone_shapes);
    if (zone.shapes() > radio_zone_shapes) zone.rectangles.resize(radio_zone_shapes - zone.circles.size());
    for (auto& c : zone.circles) c.radius = zone_size(c.radius);
    for (auto& b : zone.rectangles) {
        b.length = zone_size(b.length);
        b.width = zone_size(b.width);
        b.angle = radio_angle(b.angle);
    }
}

std::vector<RadioCircle> radio_rectangle_circles(const RadioZone& zone) {
    std::vector<RadioCircle> out(zone.circles.begin(), zone.circles.begin() + static_cast<std::ptrdiff_t>((std::min)(zone.circles.size(), radio_zone_circles)));
    const std::size_t budget = radio_zone_circles - out.size();
    const std::size_t count = (std::min)(zone.rectangles.size(), budget);
    if (count == 0) return out;
    // Each rectangle cut along its length into k equal pieces, a circle
    // round each piece: its radius half the piece's diagonal. One each,
    // then the spare ones one by one to the widest circles while their
    // pieces are longer than half their width (more would gain little).
    std::vector<std::size_t> pieces(count, 1);
    const auto radius = [&](const std::size_t i) {
        const auto& b = zone.rectangles[i];
        return std::hypot(static_cast<double>(b.length) / (2.0 * static_cast<double>(pieces[i])), b.width * 0.5);
    };
    for (std::size_t spare = budget - count; spare > 0; --spare) {
        std::optional<std::size_t> widest;
        for (std::size_t i = 0; i < count; ++i) {
            const auto& b = zone.rectangles[i];
            if (b.length / static_cast<double>(pieces[i]) <= b.width * 0.5) continue;
            if (!widest || radius(i) > radius(*widest)) widest = i;
        }
        if (!widest) break;
        ++pieces[*widest];
    }
    for (std::size_t i = 0; i < count; ++i) {
        const auto& b = zone.rectangles[i];
        const double along_x = std::cos(b.angle * degrees), along_z = std::sin(b.angle * degrees);
        const double piece = static_cast<double>(b.length) / static_cast<double>(pieces[i]);
        // A metre more: the corners within it whatever the floats' rounding.
        const auto r = static_cast<float>(radius(i) + 1.0);
        for (std::size_t k = 0; k < pieces[i]; ++k) {
            const double s = -b.length * 0.5 + piece * (static_cast<double>(k) + 0.5);
            out.push_back({.tile_x = b.tile_x,
                           .tile_z = b.tile_z,
                           .x = static_cast<float>(b.x + along_x * s),
                           .z = static_cast<float>(b.z + along_z * s),
                           .radius = zone_size(r)});
        }
    }
    return out;
}

Bytes encode_radio_zone(const RadioZone& zone_in, const RadioZone& station) {
    const auto zone = trimmed(zone_in);
    WireWriter w;
    write_circles(w, radio_rectangle_circles(zone));
    w.u8(radio_shapes_version);
    write_shapes(w, zone);
    if (!station.empty()) {
        w.u8(radio_station_version);
        write_station(w, trimmed(station));
    }
    return w.take();
}

std::optional<RadioZone> decode_radio_zone(const ByteView body, RadioZone* const station) {
    if (station) *station = {};
    WireReader r(body);
    auto circles = read_circles(r);
    if (!circles) return std::nullopt;
    RadioZone zone{.circles = std::move(*circles)};
    // An older console's: the circles alone. A later version of the
    // extension: its circles too (they stand for whatever it has).
    if (r.at_end()) return zone;
    if (r.u8() != radio_shapes_version) return zone;
    if (!read_shapes(r, zone)) return std::nullopt;
    if (r.at_end() || r.u8() != radio_station_version) return zone;
    auto own = read_station(r);
    if (!own) return std::nullopt;
    if (station) *station = std::move(*own);
    return zone;
}

Bytes encode_radio_zones(const std::vector<DispatcherZone>& zones) {
    WireWriter w;
    const auto count = (std::min)(zones.size(), std::size_t{256});
    std::vector<RadioZone> each;
    each.reserve(count);
    for (std::size_t i = 0; i < count; ++i) each.push_back(trimmed(zones[i].zone));
    w.u16(static_cast<std::uint16_t>(count));
    for (std::size_t i = 0; i < count; ++i) {
        w.text_u16(cut(zones[i].nick, 64));
        write_circles(w, radio_rectangle_circles(each[i]));
    }
    w.u8(radio_shapes_version);
    for (const auto& zone : each) write_shapes(w, zone);
    if (std::any_of(zones.begin(), zones.begin() + static_cast<std::ptrdiff_t>(count), [](const DispatcherZone& d) { return !d.station.empty(); })) {
        w.u8(radio_station_version);
        for (std::size_t i = 0; i < count; ++i) write_station(w, trimmed(zones[i].station));
    }
    return w.take();
}

std::optional<std::vector<DispatcherZone>> decode_radio_zones(const ByteView body, bool* const rectangles) {
    if (rectangles) *rectangles = false;
    WireReader r(body);
    const auto count = r.u16();
    if (!r.ok() || count > 256) return std::nullopt;
    std::vector<DispatcherZone> zones;
    for (std::uint16_t i = 0; i < count; ++i) {
        DispatcherZone d;
        d.nick = r.text_u16();
        auto circles = read_circles(r);
        if (!r.ok() || !circles) return std::nullopt;
        d.zone.circles = std::move(*circles);
        zones.push_back(std::move(d));
    }
    if (r.at_end() || r.u8() != radio_shapes_version) return zones;
    for (auto& d : zones)
        if (!read_shapes(r, d.zone)) return std::nullopt;
    if (rectangles) *rectangles = true;
    if (r.at_end() || r.u8() != radio_station_version) return zones;
    for (auto& d : zones) {
        auto station = read_station(r);
        if (!station) return std::nullopt;
        d.station = std::move(*station);
    }
    return zones;
}

bool in_radio_circle(const RadioCircle& c, const std::int32_t tile_x, const std::int32_t tile_z, const double x, const double z) {
    const double dx = (tile_x - c.tile_x) * 2048.0 + x - c.x;
    const double dz = (tile_z - c.tile_z) * 2048.0 + z - c.z;
    return dx * dx + dz * dz <= static_cast<double>(c.radius) * c.radius;
}

bool in_radio_rectangle(const RadioRectangle& b, const std::int32_t tile_x, const std::int32_t tile_z, const double x, const double z) {
    const double dx = (tile_x - b.tile_x) * 2048.0 + x - b.x;
    const double dz = (tile_z - b.tile_z) * 2048.0 + z - b.z;
    const double c = std::cos(b.angle * degrees), s = std::sin(b.angle * degrees);
    // Along its length and across it.
    const double along = dx * c + dz * s;
    const double across = -dx * s + dz * c;
    return std::abs(along) <= b.length * 0.5 && std::abs(across) <= b.width * 0.5;
}

bool in_radio_zone(const RadioZone& zone, const std::int32_t tile_x, const std::int32_t tile_z, const double x, const double z) {
    if (zone.empty()) return true;
    for (const auto& c : zone.circles)
        if (in_radio_circle(c, tile_x, tile_z, x, z)) return true;
    for (const auto& b : zone.rectangles)
        if (in_radio_rectangle(b, tile_x, tile_z, x, z)) return true;
    return false;
}

namespace {

// A shape against the route: its centre (m from the route's origin), its
// length's half and way, its width's half; a circle has a radius alone.
struct Placed {
    double x{}, z{};
    double half_length{}, half_width{};
    double along_x = 1.0, along_z = 0.0;
    double radius{};
};

std::vector<Placed> placed(const RadioZone& zone) {
    std::vector<Placed> out;
    for (const auto& c : zone.circles) out.push_back({.x = c.tile_x * 2048.0 + c.x, .z = c.tile_z * 2048.0 + c.z, .radius = c.radius});
    for (const auto& b : zone.rectangles)
        out.push_back({.x = b.tile_x * 2048.0 + b.x,
                       .z = b.tile_z * 2048.0 + b.z,
                       .half_length = b.length * 0.5,
                       .half_width = b.width * 0.5,
                       .along_x = std::cos(b.angle * degrees),
                       .along_z = std::sin(b.angle * degrees)});
    return out;
}

// A circle against a circle or a rectangle by the rectangle's point nearest
// its centre; two rectangles apart along one of their four edges' ways.
bool shapes_touch(const Placed& a, const Placed& b) {
    if (a.radius <= 0.0 && b.radius > 0.0) return shapes_touch(b, a);
    const double dx = a.x - b.x, dz = a.z - b.z;
    if (a.radius > 0.0) {
        const double along = std::abs(dx * b.along_x + dz * b.along_z), across = std::abs(-dx * b.along_z + dz * b.along_x);
        return std::hypot((std::max)(along - b.half_length, 0.0), (std::max)(across - b.half_width, 0.0)) <= a.radius + b.radius;
    }
    const auto reach = [](const Placed& p, const double x, const double z) {
        return p.half_length * std::abs(p.along_x * x + p.along_z * z) + p.half_width * std::abs(-p.along_z * x + p.along_x * z);
    };
    for (const auto* p : {&a, &b}) {
        for (const auto& [x, z] : {std::pair{p->along_x, p->along_z}, std::pair{-p->along_z, p->along_x}})
            if (std::abs(dx * x + dz * z) > reach(a, x, z) + reach(b, x, z)) return false;
    }
    return true;
}

} // namespace

bool radio_zones_touch(const RadioZone& a, const RadioZone& b) {
    if (a.empty() || b.empty()) return true;
    const auto theirs = placed(b);
    for (const auto& one : placed(a))
        for (const auto& other : theirs)
            if (shapes_touch(one, other)) return true;
    return false;
}

std::string radio_zone_text(const RadioZone& zone) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    const char* between = "";
    for (const auto& c : zone.circles) {
        out << between << c.tile_x << ' ' << c.tile_z << ' ' << c.x << ' ' << c.z << ' ' << c.radius;
        between = ";";
    }
    for (const auto& b : zone.rectangles) {
        out << between << "R " << b.tile_x << ' ' << b.tile_z << ' ' << b.x << ' ' << b.z << ' ' << b.length << ' ' << b.width << ' ' << b.angle;
        between = ";";
    }
    return out.str();
}

RadioZone radio_zone_from_text(const std::string_view text) {
    RadioZone zone;
    std::istringstream shapes{std::string(text)};
    shapes.imbue(std::locale::classic());
    std::string one;
    while (std::getline(shapes, one, ';') && zone.shapes() < radio_zone_shapes) {
        std::istringstream in(one);
        in.imbue(std::locale::classic());
        int tile_x = 0, tile_z = 0;
        float x = 0.0f, z = 0.0f;
        if (const auto first = one.find_first_not_of(' '); first != std::string::npos && one[first] == 'R') {
            std::string mark;
            float length = 0.0f, width = 0.0f, angle = 0.0f;
            if (!(in >> mark >> tile_x >> tile_z >> x >> z >> length >> width >> angle) || !std::isfinite(x) || !std::isfinite(z)) continue;
            zone.rectangles.push_back({.tile_x = static_cast<std::int16_t>(tile_x),
                                       .tile_z = static_cast<std::int16_t>(tile_z),
                                       .x = x,
                                       .z = z,
                                       .length = zone_size(length),
                                       .width = zone_size(width),
                                       .angle = radio_angle(angle)});
            continue;
        }
        float radius = 0.0f;
        if (!(in >> tile_x >> tile_z >> x >> z >> radius) || !std::isfinite(x) || !std::isfinite(z)) continue;
        zone.circles.push_back({.tile_x = static_cast<std::int16_t>(tile_x),
                                .tile_z = static_cast<std::int16_t>(tile_z),
                                .x = x,
                                .z = z,
                                .radius = zone_size(radius)});
    }
    return zone;
}

} // namespace openrts::net

#include <openrts/net/v2/messages.hpp>

namespace openrts::net::v2 {

std::string_view message_name(const std::uint32_t type) noexcept {
    switch (static_cast<MessageType>(type)) {
    case MessageType::hello: return "hello";
    case MessageType::welcome: return "welcome";
    case MessageType::refuse: return "refuse";
    case MessageType::bye: return "bye";
    case MessageType::ping: return "ping";
    case MessageType::pong: return "pong";
    case MessageType::legacy: return "legacy";
    case MessageType::train_structure: return "train_structure";
    case MessageType::train_gone: return "train_gone";
    case MessageType::structure_digest: return "structure_digest";
    case MessageType::structure_ask: return "structure_ask";
    case MessageType::radio_call: return "radio_call";
    case MessageType::coupling_ask: return "coupling_ask";
    case MessageType::cut_ask: return "cut_ask";
    case MessageType::structure_refused: return "structure_refused";
    }
    return {};
}

namespace {

template <class T>
std::optional<T> done(const Reader& r, T value) {
    if (!r.ok()) return std::nullopt;
    return value;
}

std::vector<std::uint64_t> ids_of(const std::vector<TrainId>& trains) {
    std::vector<std::uint64_t> out;
    out.reserve(trains.size());
    for (const auto t : trains) out.push_back(value(t));
    return out;
}

std::vector<TrainId> trains_of(const std::vector<std::uint64_t>& values) {
    std::vector<TrainId> out;
    out.reserve(values.size());
    for (const auto v : values) out.push_back(static_cast<TrainId>(v));
    return out;
}

} // namespace

// Hello: 1 oldest, 2 newest, 3 program, 4 nick, 5 role, 6 password, 7 features (each its own field).
Bytes encode(const Hello& m) {
    Writer w;
    w.uint(1, m.oldest);
    w.uint(2, m.newest);
    w.text_if(3, m.program);
    w.text(4, m.nick);
    w.uint_if(5, static_cast<std::uint64_t>(m.role));
    w.text_if(6, m.password);
    for (const auto& f : m.features) w.text(7, f);
    return w.take();
}

std::optional<Hello> decode_hello(const ByteView body) {
    Hello m;
    m.oldest = m.newest = 0;
    Reader r(body);
    while (r.next()) {
        switch (r.field()) {
        case 1: m.oldest = static_cast<std::uint32_t>(r.uint()); break;
        case 2: m.newest = static_cast<std::uint32_t>(r.uint()); break;
        case 3: m.program = r.text(); break;
        case 4: m.nick = r.text(); break;
        case 5: m.role = r.uint() == 1 ? Role::console : Role::player; break;
        case 6: m.password = r.text(); break;
        case 7: m.features.push_back(r.text()); break;
        default: break;
        }
    }
    if (m.newest == 0) return std::nullopt;
    return done(r, std::move(m));
}

// Welcome: 1 revision, 2 program, 3 user, 4 route, 5 description, 6 season,
// 7 weather, 8 counts (packed), 9 largest frame.
Bytes encode(const Welcome& m) {
    Writer w;
    w.uint(1, m.revision);
    w.text_if(2, m.program);
    w.uint_if(3, m.user);
    w.text_if(4, m.route);
    w.text_if(5, m.description);
    w.uint_if(6, m.season);
    w.uint_if(7, m.weather);
    const std::uint64_t counts[4] = {m.counts[0], m.counts[1], m.counts[2], m.counts[3]};
    w.uints(8, counts);
    w.uint_if(9, m.largest_frame);
    return w.take();
}

std::optional<Welcome> decode_welcome(const ByteView body) {
    Welcome m;
    m.revision = 0;
    Reader r(body);
    while (r.next()) {
        switch (r.field()) {
        case 1: m.revision = static_cast<std::uint32_t>(r.uint()); break;
        case 2: m.program = r.text(); break;
        case 3: m.user = r.uint(); break;
        case 4: m.route = r.text(); break;
        case 5: m.description = r.text(); break;
        case 6: m.season = static_cast<std::uint8_t>(r.uint()); break;
        case 7: m.weather = static_cast<std::uint8_t>(r.uint()); break;
        case 8: {
            const auto counts = r.uints();
            for (std::size_t i = 0; i < counts.size() && i < m.counts.size(); ++i) m.counts[i] = static_cast<std::uint32_t>(counts[i]);
            break;
        }
        case 9: m.largest_frame = r.uint(); break;
        default: break;
        }
    }
    if (m.revision == 0) return std::nullopt;
    return done(r, std::move(m));
}

// Refuse: 1 reason, 2 text, 3 oldest, 4 newest.
Bytes encode(const Refuse& m) {
    Writer w;
    w.uint_if(1, static_cast<std::uint64_t>(m.reason));
    w.text_if(2, m.text);
    w.uint_if(3, m.oldest);
    w.uint_if(4, m.newest);
    return w.take();
}

std::optional<Refuse> decode_refuse(const ByteView body) {
    Refuse m;
    Reader r(body);
    while (r.next()) {
        switch (r.field()) {
        case 1: m.reason = static_cast<RefuseReason>(r.uint()); break;
        case 2: m.text = r.text(); break;
        case 3: m.oldest = static_cast<std::uint32_t>(r.uint()); break;
        case 4: m.newest = static_cast<std::uint32_t>(r.uint()); break;
        default: break;
        }
    }
    return done(r, std::move(m));
}

// Bye: 1 reason, 2 text.
Bytes encode(const Bye& m) {
    Writer w;
    w.uint_if(1, static_cast<std::uint64_t>(m.reason));
    w.text_if(2, m.text);
    return w.take();
}

std::optional<Bye> decode_bye(const ByteView body) {
    Bye m;
    Reader r(body);
    while (r.next()) {
        switch (r.field()) {
        case 1: m.reason = static_cast<ByeReason>(r.uint()); break;
        case 2: m.text = r.text(); break;
        default: break;
        }
    }
    return done(r, std::move(m));
}

// Ping: 1 sequence, 2 sent.
Bytes encode(const Ping& m) {
    Writer w;
    w.uint(1, m.sequence);
    w.uint(2, m.sent_us);
    return w.take();
}

std::optional<Ping> decode_ping(const ByteView body) {
    Ping m;
    Reader r(body);
    while (r.next()) {
        switch (r.field()) {
        case 1: m.sequence = r.uint(); break;
        case 2: m.sent_us = r.uint(); break;
        default: break;
        }
    }
    return done(r, m);
}

// Pong: 1 sequence, 2 the ping's sent, 3 answered.
Bytes encode(const Pong& m) {
    Writer w;
    w.uint(1, m.sequence);
    w.uint(2, m.sent_us);
    w.uint(3, m.answered_us);
    return w.take();
}

std::optional<Pong> decode_pong(const ByteView body) {
    Pong m;
    Reader r(body);
    while (r.next()) {
        switch (r.field()) {
        case 1: m.sequence = r.uint(); break;
        case 2: m.sent_us = r.uint(); break;
        case 3: m.answered_us = r.uint(); break;
        default: break;
        }
    }
    return done(r, m);
}

// Legacy: 1 the package id, 2 its body, 3 the stamp's train, 4 its version.
Bytes encode(const Legacy& m) {
    Writer w;
    w.uint(1, m.id);
    if (!m.body.empty()) w.bytes(2, m.body);
    if (m.stamp.version != 0) {
        w.uint(3, m.stamp.train);
        w.uint(4, m.stamp.version);
    }
    return w.take();
}

std::optional<Legacy> decode_legacy(const ByteView body) {
    Legacy m;
    bool has_id = false;
    Reader r(body);
    while (r.next()) {
        switch (r.field()) {
        case 1: {
            const auto id = r.uint();
            if (id == 0 || id > 0xFFFF) return std::nullopt;
            m.id = static_cast<std::uint16_t>(id);
            has_id = true;
            break;
        }
        case 2: m.body = r.bytes(); break;
        case 3: {
            const auto train = r.uint();
            if (train > 0xFFFFFFFFu) return std::nullopt;
            m.stamp.train = static_cast<std::uint32_t>(train);
            break;
        }
        case 4: m.stamp.version = r.uint(); break;
        default: break;
        }
    }
    if (!has_id) return std::nullopt;
    return done(r, m);
}

// TrainStructure: 1 train, 2 version, 3 car ids (packed), 4 car uids
// (packed), 5 the indices of the cars turned (packed).
Bytes encode(const TrainStructure& m) {
    Writer w;
    w.uint(1, value(m.train));
    w.uint(2, m.version);
    std::vector<std::uint64_t> ids, uids, flipped;
    ids.reserve(m.cars.size());
    uids.reserve(m.cars.size());
    for (std::size_t i = 0; i < m.cars.size(); ++i) {
        ids.push_back(value(m.cars[i].id));
        uids.push_back(m.cars[i].uid);
        if (m.cars[i].flipped) flipped.push_back(i);
    }
    if (!ids.empty()) w.uints(3, ids);
    if (!uids.empty()) w.uints(4, uids);
    if (!flipped.empty()) w.uints(5, flipped);
    return w.take();
}

std::optional<TrainStructure> decode_train_structure(const ByteView body) {
    TrainStructure m;
    std::vector<std::uint64_t> ids, uids, flipped;
    Reader r(body);
    while (r.next()) {
        switch (r.field()) {
        case 1: m.train = static_cast<TrainId>(r.uint()); break;
        case 2: m.version = r.uint(); break;
        case 3: ids = r.uints(); break;
        case 4: uids = r.uints(); break;
        case 5: flipped = r.uints(); break;
        default: break;
        }
    }
    if (!r.ok() || m.train == TrainId::none || (!uids.empty() && uids.size() != ids.size())) return std::nullopt;
    m.cars.resize(ids.size());
    for (std::size_t i = 0; i < ids.size(); ++i) {
        m.cars[i].id = static_cast<CarId>(ids[i]);
        if (!uids.empty()) m.cars[i].uid = static_cast<std::uint32_t>(uids[i]);
    }
    for (const auto f : flipped) {
        if (f >= m.cars.size()) return std::nullopt;
        m.cars[static_cast<std::size_t>(f)].flipped = true;
    }
    return m;
}

// TrainGone: 1 train, 2 version.
Bytes encode(const TrainGone& m) {
    Writer w;
    w.uint(1, value(m.train));
    w.uint_if(2, m.version);
    return w.take();
}

std::optional<TrainGone> decode_train_gone(const ByteView body) {
    TrainGone m;
    Reader r(body);
    while (r.next()) {
        switch (r.field()) {
        case 1: m.train = static_cast<TrainId>(r.uint()); break;
        case 2: m.version = r.uint(); break;
        default: break;
        }
    }
    if (m.train == TrainId::none) return std::nullopt;
    return done(r, m);
}

// StructureDigest: 1 trains (packed), 2 their versions (packed).
Bytes encode(const StructureDigest& m) {
    Writer w;
    if (!m.trains.empty()) w.uints(1, ids_of(m.trains));
    if (!m.versions.empty()) w.uints(2, m.versions);
    return w.take();
}

std::optional<StructureDigest> decode_structure_digest(const ByteView body) {
    StructureDigest m;
    Reader r(body);
    while (r.next()) {
        switch (r.field()) {
        case 1: m.trains = trains_of(r.uints()); break;
        case 2: m.versions = r.uints(); break;
        default: break;
        }
    }
    if (!r.ok() || m.trains.size() != m.versions.size()) return std::nullopt;
    return m;
}

// StructureAsk: 1 trains (packed).
Bytes encode(const StructureAsk& m) {
    Writer w;
    if (!m.trains.empty()) w.uints(1, ids_of(m.trains));
    return w.take();
}

std::optional<StructureAsk> decode_structure_ask(const ByteView body) {
    StructureAsk m;
    Reader r(body);
    while (r.next()) {
        if (r.field() == 1) m.trains = trains_of(r.uints());
    }
    return done(r, std::move(m));
}

// RadioCall: 1 caller, 2 nick, 3 dispatcher, 4 train, 5 its number, 6 its
// name, 7 channel, 8 to, 9 gain and 10 signal (absent: 1), 11 distance
// (absent: none), 12 echo, 13 heard.
Bytes encode(const RadioCall& m) {
    Writer w;
    w.uint_if(1, m.caller);
    w.text_if(2, m.nick);
    if (m.dispatcher) w.boolean(3, true);
    w.uint_if(4, m.train);
    w.uint_if(5, m.number);
    w.text_if(6, m.train_name);
    w.uint_if(7, static_cast<std::uint64_t>(m.channel));
    w.text_if(8, m.to);
    if (m.gain != 1.0f) w.f32(9, m.gain);
    if (m.signal != 1.0f) w.f32(10, m.signal);
    if (m.distance != 0xFFFFFFFFu) w.uint(11, m.distance);
    if (m.echo) w.boolean(12, true);
    w.uint_if(13, m.heard);
    return w.take();
}

std::optional<RadioCall> decode_radio_call(const ByteView body) {
    RadioCall m;
    Reader r(body);
    while (r.next()) {
        switch (r.field()) {
        case 1: m.caller = r.uint(); break;
        case 2: m.nick = r.text(); break;
        case 3: m.dispatcher = r.boolean(); break;
        case 4: m.train = static_cast<std::uint32_t>(r.uint()); break;
        case 5: m.number = static_cast<std::uint32_t>(r.uint()); break;
        case 6: m.train_name = r.text(); break;
        case 7: m.channel = static_cast<RadioChannel>(static_cast<std::uint32_t>(r.uint())); break;
        case 8: m.to = r.text(); break;
        case 9: m.gain = r.f32(); break;
        case 10: m.signal = r.f32(); break;
        case 11: m.distance = static_cast<std::uint32_t>(r.uint()); break;
        case 12: m.echo = r.boolean(); break;
        case 13: m.heard = static_cast<std::uint32_t>(r.uint()); break;
        default: break;
        }
    }
    return done(r, std::move(m));
}

// CouplingAsk: 1 train, 2 other, 3 front, 4 other's front, 5 version,
// 6 other's version.
Bytes encode(const CouplingAsk& m) {
    Writer w;
    w.uint_if(1, value(m.train));
    w.uint_if(2, value(m.other));
    if (m.front) w.boolean(3, true);
    if (m.other_front) w.boolean(4, true);
    w.uint_if(5, m.version);
    w.uint_if(6, m.other_version);
    return w.take();
}

std::optional<CouplingAsk> decode_coupling_ask(const ByteView body) {
    CouplingAsk m;
    Reader r(body);
    while (r.next()) {
        switch (r.field()) {
        case 1: m.train = static_cast<TrainId>(r.uint()); break;
        case 2: m.other = static_cast<TrainId>(r.uint()); break;
        case 3: m.front = r.boolean(); break;
        case 4: m.other_front = r.boolean(); break;
        case 5: m.version = r.uint(); break;
        case 6: m.other_version = r.uint(); break;
        default: break;
        }
    }
    return done(r, std::move(m));
}

// CutAsk: 1 train, 2 car, 3 front part, 4 close cocks, 5 keep open,
// 6 version.
Bytes encode(const CutAsk& m) {
    Writer w;
    w.uint_if(1, value(m.train));
    w.uint_if(2, m.car);
    if (m.front_part) w.boolean(3, true);
    if (m.close_cocks) w.boolean(4, true);
    if (m.keep_open) w.boolean(5, true);
    w.uint_if(6, m.version);
    return w.take();
}

std::optional<CutAsk> decode_cut_ask(const ByteView body) {
    CutAsk m;
    Reader r(body);
    while (r.next()) {
        switch (r.field()) {
        case 1: m.train = static_cast<TrainId>(r.uint()); break;
        case 2: m.car = static_cast<std::uint32_t>(r.uint()); break;
        case 3: m.front_part = r.boolean(); break;
        case 4: m.close_cocks = r.boolean(); break;
        case 5: m.keep_open = r.boolean(); break;
        case 6: m.version = r.uint(); break;
        default: break;
        }
    }
    return done(r, std::move(m));
}

// StructureRefused: 1 the ask's message type, 2 train, 3 reason, 4 text.
Bytes encode(const StructureRefused& m) {
    Writer w;
    w.uint(1, static_cast<std::uint64_t>(m.asked));
    w.uint_if(2, value(m.train));
    w.uint_if(3, static_cast<std::uint64_t>(m.reason));
    w.text_if(4, m.text);
    return w.take();
}

std::optional<StructureRefused> decode_structure_refused(const ByteView body) {
    StructureRefused m;
    Reader r(body);
    while (r.next()) {
        switch (r.field()) {
        case 1: m.asked = static_cast<MessageType>(static_cast<std::uint32_t>(r.uint())); break;
        case 2: m.train = static_cast<TrainId>(r.uint()); break;
        case 3: m.reason = static_cast<StructureRefusal>(static_cast<std::uint32_t>(r.uint())); break;
        case 4: m.text = r.text(); break;
        default: break;
        }
    }
    return done(r, std::move(m));
}

} // namespace openrts::net::v2

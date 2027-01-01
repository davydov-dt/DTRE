// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/net/v2/messages.hpp>

#include <array>
#include <charconv>
#include <cmath>
#include <cstring>
#include <optional>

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
    case MessageType::world: return "world";
    case MessageType::mod_event: return "mod_event";
    case MessageType::mod_event_latest: return "mod_event_latest";
    case MessageType::mod_list: return "mod_list";
    case MessageType::mod_ask: return "mod_ask";
    case MessageType::mod_part: return "mod_part";
    case MessageType::form_open: return "form_open";
    case MessageType::form_model: return "form_model";
    case MessageType::form_close: return "form_close";
    case MessageType::form_event: return "form_event";
    case MessageType::form_closed: return "form_closed";
    case MessageType::world_objects: return "world_objects";
    case MessageType::train_sound: return "train_sound";
    case MessageType::player_place: return "player_place";
    case MessageType::junctions: return "junctions";
    case MessageType::player_at: return "player_at";
    case MessageType::car_destinations: return "car_destinations";
    case MessageType::level_crossings: return "level_crossings";
    case MessageType::stores: return "stores";
    case MessageType::works: return "works";
    case MessageType::signal_report: return "signal_report";
    case MessageType::signal_answer: return "signal_answer";
    case MessageType::rail_codes: return "rail_codes";
    case MessageType::player_body: return "player_body";
    case MessageType::radio_channels: return "radio_channels";
    case MessageType::tape_part: return "tape_part";
    case MessageType::tape_answer: return "tape_answer";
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
// 7 weather, 8 counts (packed), 9 largest frame, 10 the server's silence
// limit (ms).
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
    w.uint_if(10, m.silence_ms);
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
        case 10: m.silence_ms = static_cast<std::uint32_t>(r.uint()); break;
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
    w.text_if(5, m.needs);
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
        case 5: m.needs = r.text(); break;
        default: break;
        }
    }
    return done(r, std::move(m));
}

namespace {

// The first "1.2" or "1.2.3" of a text.
std::optional<std::array<int, 3>> version_in(const std::string_view text) {
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] < '0' || text[i] > '9' || (i > 0 && text[i - 1] != ' ' && text[i - 1] != 'v')) continue;
        std::array<int, 3> version{};
        const char* at = text.data() + i;
        const char* const end = text.data() + text.size();
        int read = 0;
        while (read < 3) {
            const auto [next, failure] = std::from_chars(at, end, version[static_cast<std::size_t>(read)]);
            if (failure != std::errc{}) break;
            ++read;
            at = next;
            if (at == end || *at != '.') break;
            ++at;
        }
        if (read >= 2) return version;
    }
    return std::nullopt;
}

} // namespace

bool older_program(const std::string_view program, const std::string_view version) {
    constexpr std::string_view ours = "openrts";
    if (program.size() < ours.size()) return false;
    for (std::size_t i = 0; i < ours.size(); ++i) {
        const char c = program[i] >= 'A' && program[i] <= 'Z' ? static_cast<char>(program[i] - 'A' + 'a') : program[i];
        if (c != ours[i]) return false;
    }
    const auto asked = version_in(version);
    if (!asked) return false;
    return version_in(program).value_or(std::array{0, 79, 0}) < *asked;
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

// RadioChannels: 1 those heard, a bit each (0: none).
Bytes encode(const RadioChannels& m) {
    Writer w;
    w.uint(1, m.heard);
    return w.take();
}

std::optional<RadioChannels> decode_radio_channels(const ByteView body) {
    RadioChannels m;
    Reader r(body);
    while (r.next()) {
        // The channels this openRTS does not know: left.
        if (r.field() == 1) m.heard = static_cast<std::uint32_t>(r.uint() & radio_channel_all);
    }
    return done(r, m);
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

// World: 1 the server's clock, 2 a package (a Legacy each, in order), 3 a
// train's structure each, 4 a look (a Legacy each).
Bytes encode(const World& m) {
    Writer w;
    w.uint_if(1, m.server_us);
    for (const auto& p : m.packages) w.bytes(2, encode(p));
    for (const auto& s : m.structures) w.bytes(3, encode(s));
    for (const auto& l : m.looks) w.bytes(4, encode(l));
    return w.take();
}

std::optional<World> decode_world(const ByteView body) {
    World m;
    Reader r(body);
    while (r.next()) {
        switch (r.field()) {
        case 1: m.server_us = r.uint(); break;
        case 2:
        case 4: {
            const auto field = r.field();
            auto legacy = decode_legacy(r.bytes());
            if (!legacy) return std::nullopt;
            (field == 2 ? m.packages : m.looks).push_back(*legacy);
            break;
        }
        case 3: {
            auto s = decode_train_structure(r.bytes());
            if (!s) return std::nullopt;
            m.structures.push_back(std::move(*s));
            break;
        }
        default: break;
        }
    }
    return done(r, std::move(m));
}

// ModEvent: 1 name, 2 body.
Bytes encode(const ModEvent& m) {
    Writer w;
    w.text(1, m.name);
    if (!m.body.empty()) w.bytes(2, ByteView(reinterpret_cast<const std::uint8_t*>(m.body.data()), m.body.size()));
    return w.take();
}

std::optional<ModEvent> decode_mod_event(const ByteView body) {
    ModEvent m;
    Reader r(body);
    while (r.next()) {
        switch (r.field()) {
        case 1: m.name = r.text(); break;
        case 2: {
            const auto b = r.bytes();
            m.body.assign(reinterpret_cast<const char*>(b.data()), b.size());
            break;
        }
        default: break;
        }
    }
    if (m.name.empty()) return std::nullopt;
    return done(r, std::move(m));
}

// ModList: 1 a mod each (1 id, 2 version, 3 name, 4 hash, 5 size).
Bytes encode(const ModList& m) {
    Writer w;
    for (const auto& e : m.mods) {
        Writer one;
        one.text(1, e.id);
        one.text_if(2, e.version);
        one.text_if(3, e.name);
        one.text(4, e.hash);
        one.uint_if(5, e.size);
        w.message(1, one);
    }
    return w.take();
}

std::optional<ModList> decode_mod_list(const ByteView body) {
    ModList m;
    Reader r(body);
    while (r.next()) {
        if (r.field() != 1) continue;
        ModListEntry e;
        Reader one = r.message();
        while (one.next()) {
            switch (one.field()) {
            case 1: e.id = one.text(); break;
            case 2: e.version = one.text(); break;
            case 3: e.name = one.text(); break;
            case 4: e.hash = one.text(); break;
            case 5: e.size = one.uint(); break;
            default: break;
            }
        }
        if (!one.ok() || e.id.empty()) return std::nullopt;
        m.mods.push_back(std::move(e));
    }
    return done(r, std::move(m));
}

// ModAsk: 1 id, 2 hash, 3 offset.
Bytes encode(const ModAsk& m) {
    Writer w;
    w.text(1, m.id);
    w.text(2, m.hash);
    w.uint_if(3, m.offset);
    return w.take();
}

std::optional<ModAsk> decode_mod_ask(const ByteView body) {
    ModAsk m;
    Reader r(body);
    while (r.next()) {
        switch (r.field()) {
        case 1: m.id = r.text(); break;
        case 2: m.hash = r.text(); break;
        case 3: m.offset = r.uint(); break;
        default: break;
        }
    }
    if (m.id.empty()) return std::nullopt;
    return done(r, std::move(m));
}

// ModPart: 1 id, 2 hash, 3 offset, 4 total, 5 data, 6 error.
Bytes encode(const ModPart& m) {
    Writer w;
    w.text(1, m.id);
    w.text(2, m.hash);
    w.uint_if(3, m.offset);
    w.uint_if(4, m.total);
    if (!m.data.empty()) w.bytes(5, ByteView(reinterpret_cast<const std::uint8_t*>(m.data.data()), m.data.size()));
    w.text_if(6, m.error);
    return w.take();
}

std::optional<ModPart> decode_mod_part(const ByteView body) {
    ModPart m;
    Reader r(body);
    while (r.next()) {
        switch (r.field()) {
        case 1: m.id = r.text(); break;
        case 2: m.hash = r.text(); break;
        case 3: m.offset = r.uint(); break;
        case 4: m.total = r.uint(); break;
        case 5: {
            const auto b = r.bytes();
            m.data.assign(reinterpret_cast<const char*>(b.data()), b.size());
            break;
        }
        case 6: m.error = r.text(); break;
        default: break;
        }
    }
    if (m.id.empty()) return std::nullopt;
    return done(r, std::move(m));
}

// TapePart: 1 tape, 2 total, 3 offset, 4 data.
Bytes encode(const TapePart& m) {
    Writer w;
    w.uint(1, m.tape);
    w.uint(2, m.total);
    w.uint_if(3, m.offset);
    w.bytes(4, ByteView(reinterpret_cast<const std::uint8_t*>(m.data.data()), m.data.size()));
    return w.take();
}

std::optional<TapePart> decode_tape_part(const ByteView body) {
    TapePart m;
    Reader r(body);
    while (r.next()) {
        switch (r.field()) {
        case 1: m.tape = static_cast<std::uint32_t>(r.uint()); break;
        case 2: m.total = r.uint(); break;
        case 3: m.offset = r.uint(); break;
        case 4: {
            const auto b = r.bytes();
            if (b.size() > tape_part_most) return std::nullopt;
            m.data.assign(reinterpret_cast<const char*>(b.data()), b.size());
            break;
        }
        default: break;
        }
    }
    if (m.tape == 0 || m.offset > m.total || m.data.size() > m.total - m.offset) return std::nullopt;
    return done(r, std::move(m));
}

// TapeAnswer: 1 tape, 2 state, 3 next, 4 text.
Bytes encode(const TapeAnswer& m) {
    Writer w;
    w.uint(1, m.tape);
    w.uint_if(2, static_cast<std::uint64_t>(m.state));
    w.uint_if(3, m.next);
    w.text_if(4, m.text);
    return w.take();
}

std::optional<TapeAnswer> decode_tape_answer(const ByteView body) {
    TapeAnswer m;
    Reader r(body);
    while (r.next()) {
        switch (r.field()) {
        case 1: m.tape = static_cast<std::uint32_t>(r.uint()); break;
        case 2: {
            const auto state = r.uint();
            if (state > static_cast<std::uint64_t>(TapeAnswer::State::refused)) return std::nullopt;
            m.state = static_cast<TapeAnswer::State>(state);
            break;
        }
        case 3: m.next = r.uint(); break;
        case 4: m.text = r.text(); break;
        default: break;
        }
    }
    if (m.tape == 0) return std::nullopt;
    return done(r, std::move(m));
}

// FormOpen: 1 form, 2 mod, 3 source, 4 title, 5 document, 6 model, 7 not closable, 8 width, 9 height.
Bytes encode(const FormOpen& m) {
    Writer w;
    w.uint(1, m.form);
    w.text_if(2, m.mod);
    w.text_if(3, m.source);
    w.text_if(4, m.title);
    w.text(5, m.document);
    w.text_if(6, m.model);
    if (!m.closable) w.boolean(7, true);
    w.uint_if(8, m.width);
    w.uint_if(9, m.height);
    return w.take();
}

std::optional<FormOpen> decode_form_open(const ByteView body) {
    FormOpen m;
    Reader r(body);
    while (r.next()) {
        switch (r.field()) {
        case 1: m.form = r.uint(); break;
        case 2: m.mod = r.text(); break;
        case 3: m.source = r.text(); break;
        case 4: m.title = r.text(); break;
        case 5: m.document = r.text(); break;
        case 6: m.model = r.text(); break;
        case 7: m.closable = r.uint() == 0; break;
        case 8: m.width = static_cast<std::uint32_t>(r.uint()); break;
        case 9: m.height = static_cast<std::uint32_t>(r.uint()); break;
        default: break;
        }
    }
    if (m.form == 0) return std::nullopt;
    return done(r, std::move(m));
}

// FormModel: 1 form, 2 model.
Bytes encode(const FormModel& m) {
    Writer w;
    w.uint(1, m.form);
    w.text_if(2, m.model);
    return w.take();
}

std::optional<FormModel> decode_form_model(const ByteView body) {
    FormModel m;
    Reader r(body);
    while (r.next()) {
        switch (r.field()) {
        case 1: m.form = r.uint(); break;
        case 2: m.model = r.text(); break;
        default: break;
        }
    }
    if (m.form == 0) return std::nullopt;
    return done(r, std::move(m));
}

// FormClose, FormClosed: 1 form.
Bytes encode(const FormClose& m) {
    Writer w;
    w.uint(1, m.form);
    return w.take();
}

Bytes encode(const FormClosed& m) {
    Writer w;
    w.uint(1, m.form);
    return w.take();
}

namespace {

std::optional<std::uint64_t> form_only(const ByteView body) {
    std::uint64_t form = 0;
    Reader r(body);
    while (r.next()) {
        if (r.field() == 1) form = r.uint();
    }
    if (!r.ok() || form == 0) return std::nullopt;
    return form;
}

} // namespace

std::optional<FormClose> decode_form_close(const ByteView body) {
    const auto form = form_only(body);
    if (!form) return std::nullopt;
    return FormClose{.form = *form};
}

std::optional<FormClosed> decode_form_closed(const ByteView body) {
    const auto form = form_only(body);
    if (!form) return std::nullopt;
    return FormClosed{.form = *form};
}

// FormEvent: 1 form, 2 name, 3 value, 4 a field each (1 name, 2 value).
Bytes encode(const FormEvent& m) {
    Writer w;
    w.uint(1, m.form);
    w.text(2, m.name);
    w.text_if(3, m.value);
    for (const auto& [name, value] : m.values) {
        Writer one;
        one.text(1, name);
        one.text_if(2, value);
        w.message(4, one);
    }
    return w.take();
}

std::optional<FormEvent> decode_form_event(const ByteView body) {
    FormEvent m;
    Reader r(body);
    while (r.next()) {
        switch (r.field()) {
        case 1: m.form = r.uint(); break;
        case 2: m.name = r.text(); break;
        case 3: m.value = r.text(); break;
        case 4: {
            std::pair<std::string, std::string> field;
            Reader one = r.message();
            while (one.next()) {
                if (one.field() == 1) field.first = one.text();
                else if (one.field() == 2) field.second = one.text();
            }
            if (!one.ok()) return std::nullopt;
            m.values.push_back(std::move(field));
            break;
        }
        default: break;
        }
    }
    if (m.form == 0 || m.name.empty()) return std::nullopt;
    return done(r, std::move(m));
}

// TrainSound: 1 train, 2 version, 3 a car each (1 car, 2 slot (absent: 3),
// 3 Var1..8 as eight little-endian f32 in one bytes field, 4 travelled,
// 5 volume (absent: 1)).
Bytes encode(const TrainSound& m) {
    Writer w;
    w.uint_if(1, m.train);
    w.uint_if(2, m.version);
    for (const auto& c : m.cars) {
        Writer one;
        one.uint_if(1, c.car);
        if (c.slot != 3) one.uint(2, c.slot);
        std::uint8_t vars[8 * 4];
        for (std::size_t i = 0; i < 8; ++i) {
            std::uint32_t bits = 0;
            std::memcpy(&bits, &c.vars[i], 4);
            for (std::size_t b = 0; b < 4; ++b) vars[i * 4 + b] = static_cast<std::uint8_t>(bits >> (8 * b));
        }
        one.bytes(3, ByteView(vars, sizeof vars));
        one.f32(4, c.travelled);
        if (c.volume != 1.0f) one.f32(5, c.volume);
        w.message(3, one);
    }
    return w.take();
}

std::optional<TrainSound> decode_train_sound(const ByteView body) {
    TrainSound m;
    Reader r(body);
    while (r.next()) {
        switch (r.field()) {
        case 1: m.train = static_cast<std::uint32_t>(r.uint()); break;
        case 2: m.version = r.uint(); break;
        case 3: {
            CarSound c;
            Reader one = r.message();
            while (one.next()) {
                switch (one.field()) {
                case 1: c.car = static_cast<std::uint32_t>(one.uint()); break;
                case 2: c.slot = static_cast<std::uint16_t>(one.uint()); break;
                case 3: {
                    const auto vars = one.bytes();
                    for (std::size_t i = 0; i < 8 && (i + 1) * 4 <= vars.size(); ++i) {
                        std::uint32_t bits = 0;
                        for (std::size_t b = 0; b < 4; ++b) bits |= static_cast<std::uint32_t>(vars[i * 4 + b]) << (8 * b);
                        std::memcpy(&c.vars[i], &bits, 4);
                    }
                    break;
                }
                case 4: c.travelled = one.f32(); break;
                case 5: c.volume = one.f32(); break;
                default: break;
                }
            }
            if (!one.ok()) return std::nullopt;
            m.cars.push_back(c);
            break;
        }
        default: break;
        }
    }
    if (m.train == 0) return std::nullopt;
    return done(r, std::move(m));
}

// PlayerPlace: 1 user, 2 train, 3 car, 4 x, 5 y, 6 z, 7 heading (f32).
Bytes encode(const PlayerPlace& m) {
    Writer w;
    w.uint_if(1, m.user);
    w.uint_if(2, m.train);
    w.uint_if(3, m.car);
    if (m.train != 0) {
        w.f32(4, m.x);
        w.f32(5, m.y);
        w.f32(6, m.z);
        w.f32(7, m.heading);
    }
    return w.take();
}

std::optional<PlayerPlace> decode_player_place(const ByteView body) {
    PlayerPlace m;
    Reader r(body);
    while (r.next()) {
        switch (r.field()) {
        case 1: m.user = static_cast<std::uint32_t>(r.uint()); break;
        case 2: m.train = static_cast<std::uint32_t>(r.uint()); break;
        case 3: m.car = static_cast<std::uint32_t>(r.uint()); break;
        case 4: m.x = r.f32(); break;
        case 5: m.y = r.f32(); break;
        case 6: m.z = r.f32(); break;
        case 7: m.heading = r.f32(); break;
        default: break;
        }
    }
    for (const float v : {m.x, m.y, m.z, m.heading})
        if (!std::isfinite(v)) return std::nullopt;
    return done(r, std::move(m));
}

// PlayerBody: 1 user, 2 stance, 3 train, 4 car, 5 tile x, 6 tile z, 7 x,
// 8 y, 9 z, 10 heading (f32). No figure: the stance left out, nothing after it.
Bytes encode(const PlayerBody& m) {
    Writer w;
    w.uint_if(1, m.user);
    if (m.stance == PlayerBody::Stance::none) return w.take();
    w.uint(2, static_cast<std::uint64_t>(m.stance));
    if (m.train != 0) {
        w.uint(3, m.train);
        w.uint_if(4, m.car);
    } else {
        w.sint(5, m.tile_x);
        w.sint(6, m.tile_z);
    }
    w.f32(7, m.x);
    w.f32(8, m.y);
    w.f32(9, m.z);
    w.f32(10, m.heading);
    return w.take();
}

std::optional<PlayerBody> decode_player_body(const ByteView body) {
    PlayerBody m;
    std::uint64_t stance = 0;
    Reader r(body);
    while (r.next()) {
        switch (r.field()) {
        case 1: m.user = static_cast<std::uint32_t>(r.uint()); break;
        case 2: stance = r.uint(); break;
        case 3: m.train = static_cast<std::uint32_t>(r.uint()); break;
        case 4: m.car = static_cast<std::uint32_t>(r.uint()); break;
        case 5: m.tile_x = static_cast<std::int32_t>(r.sint()); break;
        case 6: m.tile_z = static_cast<std::int32_t>(r.sint()); break;
        case 7: m.x = r.f32(); break;
        case 8: m.y = r.f32(); break;
        case 9: m.z = r.f32(); break;
        case 10: m.heading = r.f32(); break;
        default: break;
        }
    }
    for (const float v : {m.x, m.y, m.z, m.heading})
        if (!std::isfinite(v)) return std::nullopt;
    if (stance > static_cast<std::uint64_t>(PlayerBody::Stance::seated)) return std::nullopt;
    m.stance = static_cast<PlayerBody::Stance>(stance);
    return done(r, std::move(m));
}

// CarDestinations: 1 whole, 2 a place (repeated) { 1 id, 2 name, 3 tracks,
// 4 purpose }, 3 a car (repeated) { 1 its number, 2 action, 3 by hand,
// 4 place }.
Bytes encode(const CarDestinations& m) {
    Writer w;
    if (m.whole) w.boolean(1, true);
    for (const auto& place : m.places) {
        Writer p;
        p.uint(1, place.id);
        p.text_if(2, place.name);
        p.text_if(3, place.tracks);
        p.text_if(4, place.purpose);
        w.message(2, p);
    }
    for (const auto& car : m.cars) {
        Writer c;
        c.uint(1, value(car.car));
        c.uint_if(2, car.action);
        if (car.by_hand) c.boolean(3, true);
        c.uint_if(4, car.place);
        w.message(3, c);
    }
    return w.take();
}

std::optional<CarDestinations> decode_car_destinations(const ByteView body) {
    CarDestinations m;
    Reader r(body);
    while (r.next()) {
        switch (r.field()) {
        case 1: m.whole = r.boolean(); break;
        case 2: {
            WorkPlace place;
            Reader p = r.message();
            while (p.next()) {
                switch (p.field()) {
                case 1: place.id = static_cast<std::uint32_t>(p.uint()); break;
                case 2: place.name = p.text(); break;
                case 3: place.tracks = p.text(); break;
                case 4: place.purpose = p.text(); break;
                default: break;
                }
            }
            if (!p.ok()) return std::nullopt;
            m.places.push_back(std::move(place));
            break;
        }
        case 3: {
            CarDestination car;
            Reader c = r.message();
            while (c.next()) {
                switch (c.field()) {
                case 1: car.car = static_cast<CarId>(c.uint()); break;
                // Work this openRTS does not know: as none.
                case 2: car.action = [&] { const auto a = c.uint(); return static_cast<std::uint8_t>(a <= 3 ? a : 0); }(); break;
                case 3: car.by_hand = c.boolean(); break;
                case 4: car.place = static_cast<std::uint32_t>(c.uint()); break;
                default: break;
                }
            }
            if (!c.ok()) return std::nullopt;
            m.cars.push_back(car);
            break;
        }
        default: break;
        }
    }
    return done(r, std::move(m));
}

// LevelCrossings: 1 whole, 2 a crossing (repeated) { 1 id, 2 state, 3 its
// items (packed) }.
Bytes encode(const LevelCrossings& m) {
    Writer w;
    if (m.whole) w.boolean(1, true);
    for (const auto& crossing : m.crossings) {
        Writer c;
        c.uint(1, crossing.id);
        c.uint_if(2, crossing.state);
        if (!crossing.items.empty()) c.uints(3, std::vector<std::uint64_t>(crossing.items.begin(), crossing.items.end()));
        w.message(2, c);
    }
    return w.take();
}

std::optional<LevelCrossings> decode_level_crossings(const ByteView body) {
    LevelCrossings m;
    Reader r(body);
    while (r.next()) {
        switch (r.field()) {
        case 1: m.whole = r.boolean(); break;
        case 2: {
            LevelCrossingAt crossing;
            Reader c = r.message();
            while (c.next()) {
                switch (c.field()) {
                case 1: crossing.id = static_cast<std::uint32_t>(c.uint()); break;
                // A state this openRTS does not know: as closed.
                case 2: crossing.state = static_cast<std::uint8_t>((std::min)(c.uint(), std::uint64_t{2})); break;
                case 3:
                    for (const auto item : c.uints()) crossing.items.push_back(static_cast<std::uint32_t>(item));
                    break;
                default: break;
                }
            }
            if (!c.ok()) return std::nullopt;
            m.crossings.push_back(std::move(crossing));
            break;
        }
        default: break;
        }
    }
    return done(r, std::move(m));
}

// RailCodes: 1 whole, 2 a train (repeated) { 1 its id, 2 its front end, 3 its
// rear one, each { 1 the code, 2 metres to a border without a mast }; an end
// left out: not given }.
Bytes encode(const RailCodes& m) {
    Writer w;
    if (m.whole) w.boolean(1, true);
    for (const auto& train : m.trains) {
        Writer t;
        t.uint(1, value(train.train));
        const auto end = [&](const std::uint32_t field, const RailCodeAt& at) {
            if (!at.given) return;
            Writer e;
            e.uint(1, at.code);
            if (at.border >= 0) e.uint(2, static_cast<std::uint64_t>(at.border));
            t.message(field, e);
        };
        end(2, train.front);
        end(3, train.rear);
        w.message(2, t);
    }
    return w.take();
}

std::optional<RailCodes> decode_rail_codes(const ByteView body) {
    RailCodes m;
    Reader r(body);
    while (r.next()) {
        switch (r.field()) {
        case 1: m.whole = r.boolean(); break;
        case 2: {
            TrainRailCodes train;
            Reader t = r.message();
            while (t.next()) {
                switch (t.field()) {
                case 1: train.train = static_cast<TrainId>(t.uint()); break;
                case 2:
                case 3: {
                    auto& at = t.field() == 2 ? train.front : train.rear;
                    at.given = true;
                    Reader e = t.message();
                    while (e.next()) {
                        switch (e.field()) {
                        // A code this openRTS does not know: no code.
                        case 1: {
                            const auto code = e.uint();
                            at.code = static_cast<std::uint8_t>(code <= 3 ? code : 0);
                            break;
                        }
                        case 2: at.border = static_cast<std::int32_t>((std::min)(e.uint(), std::uint64_t{1000000})); break;
                        default: break;
                        }
                    }
                    if (!e.ok()) return std::nullopt;
                    break;
                }
                default: break;
                }
            }
            if (!t.ok()) return std::nullopt;
            m.trains.push_back(train);
            break;
        }
        default: break;
        }
    }
    return done(r, std::move(m));
}

// SignalReport: 1 item, 2 words, 3 expected.
Bytes encode(const SignalReport& m) {
    Writer w;
    w.uint(1, m.item);
    w.text_if(2, m.words);
    w.text_if(3, m.expected);
    return w.take();
}

std::optional<SignalReport> decode_signal_report(const ByteView body) {
    SignalReport m;
    Reader r(body);
    while (r.next()) {
        switch (r.field()) {
        case 1: m.item = static_cast<std::uint32_t>(r.uint()); break;
        case 2: m.words = r.text(); break;
        case 3: m.expected = r.text(); break;
        default: break;
        }
    }
    return done(r, std::move(m));
}

// SignalAnswer: 1 state, 2 text.
Bytes encode(const SignalAnswer& m) {
    Writer w;
    w.uint(1, static_cast<std::uint64_t>(m.state));
    w.text_if(2, m.text);
    return w.take();
}

std::optional<SignalAnswer> decode_signal_answer(const ByteView body) {
    SignalAnswer m;
    Reader r(body);
    while (r.next()) {
        switch (r.field()) {
        case 1: {
            const auto state = r.uint();
            if (state > static_cast<std::uint64_t>(SignalAnswer::State::refused)) return std::nullopt;
            m.state = static_cast<SignalAnswer::State>(state);
            break;
        }
        case 2: m.text = r.text(); break;
        default: break;
        }
    }
    return done(r, std::move(m));
}

// Stores: 1 whole, 2 a store (repeated) { 1 tile x, 2 tile z (signed), 3 its
// UiD, 4 how full, thousandths }.
Bytes encode(const Stores& m) {
    Writer w;
    if (m.whole) w.boolean(1, true);
    for (const auto& store : m.stores) {
        Writer s;
        s.sint(1, store.tile_x);
        s.sint(2, store.tile_z);
        s.uint(3, store.uid);
        s.uint_if(4, store.share);
        w.message(2, s);
    }
    return w.take();
}

std::optional<Stores> decode_stores(const ByteView body) {
    Stores m;
    Reader r(body);
    while (r.next()) {
        switch (r.field()) {
        case 1: m.whole = r.boolean(); break;
        case 2: {
            StoreAt store;
            Reader s = r.message();
            while (s.next()) {
                switch (s.field()) {
                case 1: store.tile_x = static_cast<std::int32_t>(s.sint()); break;
                case 2: store.tile_z = static_cast<std::int32_t>(s.sint()); break;
                case 3: store.uid = static_cast<std::uint32_t>(s.uint()); break;
                case 4: store.share = static_cast<std::uint32_t>((std::min)(s.uint(), std::uint64_t{1000})); break;
                default: break;
                }
            }
            if (!s.ok()) return std::nullopt;
            m.stores.push_back(store);
            break;
        }
        default: break;
        }
    }
    return done(r, std::move(m));
}

// Works: 1 all of them (text, industry::WorksStocks::whole), 2 a stock
// (repeated) { 1 the works, 2 its cargo, 3 kg }.
Bytes encode(const Works& m) {
    Writer w;
    if (m.whole) w.text(1, *m.whole);
    for (const auto& stock : m.stocks) {
        Writer s;
        s.uint_if(1, stock.works);
        s.uint_if(2, stock.cargo);
        s.uint_if(3, stock.mass);
        w.message(2, s);
    }
    return w.take();
}

std::optional<Works> decode_works(const ByteView body) {
    Works m;
    Reader r(body);
    while (r.next()) {
        switch (r.field()) {
        case 1: m.whole = r.text(); break;
        case 2: {
            WorksStock stock;
            Reader s = r.message();
            while (s.next()) {
                switch (s.field()) {
                case 1: stock.works = static_cast<std::uint32_t>(s.uint()); break;
                case 2: stock.cargo = static_cast<std::uint32_t>(s.uint()); break;
                case 3: stock.mass = s.uint(); break;
                default: break;
                }
            }
            if (!s.ok()) return std::nullopt;
            m.stocks.push_back(stock);
            break;
        }
        default: break;
        }
    }
    return done(r, std::move(m));
}

// Junctions: 1 their indexes (packed), 2 their branches (packed), 3 their
// locks (packed; absent: none locked).
Bytes encode(const Junctions& m) {
    Writer w;
    std::vector<std::uint64_t> indexes, branches, locks;
    indexes.reserve(m.junctions.size());
    branches.reserve(m.junctions.size());
    bool locked = false;
    for (const auto& j : m.junctions) {
        indexes.push_back(j.index);
        branches.push_back(j.branch);
        locks.push_back(j.lock);
        locked = locked || j.lock != 0;
    }
    if (!indexes.empty()) {
        w.uints(1, indexes);
        w.uints(2, branches);
        if (locked) w.uints(3, locks);
    }
    return w.take();
}

std::optional<Junctions> decode_junctions(const ByteView body) {
    std::vector<std::uint64_t> indexes, branches, locks;
    Reader r(body);
    while (r.next()) {
        switch (r.field()) {
        case 1: indexes = r.uints(); break;
        case 2: branches = r.uints(); break;
        case 3: locks = r.uints(); break;
        default: break;
        }
    }
    if (!r.ok() || indexes.size() != branches.size() || (!locks.empty() && locks.size() != indexes.size())) return std::nullopt;
    Junctions m;
    m.junctions.reserve(indexes.size());
    for (std::size_t i = 0; i < indexes.size(); ++i) {
        if (indexes[i] > 0xFFFFFFFFull || branches[i] > 0xFFFFFFFFull || (!locks.empty() && locks[i] > 0xFFull)) return std::nullopt;
        m.junctions.push_back({.index = static_cast<std::uint32_t>(indexes[i]),
                               .branch = static_cast<std::uint32_t>(branches[i]),
                               .lock = static_cast<std::uint8_t>(locks.empty() ? 0 : locks[i])});
    }
    return m;
}

// PlayerAt: 1 user, 2 his place (player_at_bytes bytes, as in player_pos).
Bytes encode(const PlayerAt& m) {
    Writer w;
    w.uint_if(1, m.user);
    w.bytes(2, ByteView(m.place.data(), m.place.size()));
    return w.take();
}

std::optional<PlayerAt> decode_player_at(const ByteView body) {
    PlayerAt m;
    bool placed = false;
    Reader r(body);
    while (r.next()) {
        switch (r.field()) {
        case 1: m.user = static_cast<std::uint32_t>(r.uint()); break;
        case 2: {
            const auto place = r.bytes();
            if (place.size() != m.place.size()) return std::nullopt;
            std::copy(place.begin(), place.end(), m.place.begin());
            placed = true;
            break;
        }
        default: break;
        }
    }
    if (!placed) return std::nullopt;
    return done(r, std::move(m));
}

} // namespace openrts::net::v2

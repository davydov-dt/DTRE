// Protocol v2's message format, frames and messages (docs/net.md, "Protocol
// v2"): varints, tagged fields read in any order with unknown ones skipped,
// frames cut from a stream fed byte by byte, every message there and back,
// and the revision both sides speak; revision 3's world in one message and
// the one clock (the server's as a client sees it by the pongs, a sender's
// put on the server's).
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <string>

#include <openrts/net/play.hpp>
#include <openrts/net/v2/clock.hpp>
#include <openrts/net/v2/codec.hpp>
#include <openrts/net/v2/frames.hpp>
#include <openrts/net/v2/messages.hpp>

namespace {

using namespace openrts::net;
using namespace openrts::net::v2;

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

void varints() {
    const std::uint64_t values[] = {0, 1, 127, 128, 300, 16383, 16384, 0xFFFFFFFFull, 0x1'0000'0000ull, std::numeric_limits<std::uint64_t>::max()};
    for (const auto v : values) {
        Bytes b;
        put_varint(b, v);
        std::size_t at = 0;
        std::uint64_t back = 0;
        check(get_varint(b, at, back) && back == v && at == b.size(), "varint " + std::to_string(v));
    }
    Bytes small;
    put_varint(small, 127);
    check(small.size() == 1, "127 is one byte");
    Bytes big;
    put_varint(big, std::numeric_limits<std::uint64_t>::max());
    check(big.size() == 10, "the largest is ten bytes");
    // Cut short, and an eleventh byte.
    std::size_t at = 0;
    std::uint64_t v = 0;
    const Bytes cut = {0x80, 0x80};
    check(!get_varint(cut, at, v), "a cut varint");
    at = 0;
    const Bytes eleven = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x7F};
    check(!get_varint(eleven, at, v), "a tenth byte past 64 bits");
    for (const std::int64_t s : {0LL, -1LL, 1LL, -64LL, 63LL, std::numeric_limits<std::int64_t>::min(), std::numeric_limits<std::int64_t>::max()})
        check(unzigzag(zigzag(s)) == s, "zigzag " + std::to_string(s));
    check(zigzag(-1) == 1 && zigzag(1) == 2, "zigzag order");
}

void fields() {
    Writer w;
    w.uint(1, 150);
    w.sint(2, -3);
    w.f32(3, 41.25f);
    w.f64(4, -166.9);
    w.text(5, "Краснодар-2");
    w.boolean(6, true);
    const std::uint64_t list[] = {1, 300, 70000};
    w.uints(7, list);
    Writer inner;
    inner.uint(1, 42);
    w.message(8, inner);
    // Protocol Buffers' own example: field 1 = 150 is 08 96 01.
    check(w.data().size() > 3 && w.data()[0] == 0x08 && w.data()[1] == 0x96 && w.data()[2] == 0x01, "the bytes of field 1 = 150");

    Reader r(w.data());
    int seen = 0;
    while (r.next()) {
        switch (r.field()) {
        case 1: check(r.uint() == 150, "uint"); ++seen; break;
        case 2: check(r.sint() == -3, "sint"); ++seen; break;
        case 3: check(r.f32() == 41.25f, "f32"); ++seen; break;
        case 4: check(r.f64() == -166.9, "f64"); ++seen; break;
        case 5: check(r.text() == "Краснодар-2", "text"); ++seen; break;
        case 6: check(r.boolean(), "boolean"); ++seen; break;
        case 7: {
            const auto got = r.uints();
            check(got.size() == 3 && got[0] == 1 && got[1] == 300 && got[2] == 70000, "packed");
            ++seen;
            break;
        }
        case 8: {
            auto m = r.message();
            check(m.next() && m.field() == 1 && m.uint() == 42 && !m.next() && m.ok(), "nested");
            ++seen;
            break;
        }
        default: check(false, "an unexpected field"); break;
        }
    }
    check(r.ok() && seen == 8, "all fields read");

    // Fields left unread are skipped; a field read as another type reads as
    // zero and is skipped.
    Reader skipping(w.data());
    std::uint64_t one = 0;
    std::string five;
    std::uint64_t wrong = 99;
    while (skipping.next()) {
        if (skipping.field() == 1) one = skipping.uint();
        if (skipping.field() == 5) five = skipping.text();
        if (skipping.field() == 3) wrong = skipping.uint(); // a fixed32
    }
    check(skipping.ok() && one == 150 && five == "Краснодар-2", "unread fields skipped");
    check(wrong == 0 && skipping.mismatches() == 1, "a type mismatch reads as zero");

    // A newer writer's field an older reader does not know.
    Writer newer;
    newer.uint(1, 7);
    newer.text(99, "a field from the future");
    newer.uint(2, 8);
    Reader older(newer.data());
    std::uint64_t a = 0, b = 0;
    while (older.next()) {
        if (older.field() == 1) a = older.uint();
        if (older.field() == 2) b = older.uint();
    }
    check(older.ok() && a == 7 && b == 8, "an unknown field skipped");

    // Broken: a length past the end, a wire type 3.
    const Bytes past = {0x2A, 0x05, 'a', 'b'};
    Reader p(past);
    while (p.next()) (void)p.text();
    check(!p.ok(), "a length past the end");
    const Bytes group = {0x0B, 0x00};
    Reader g(group);
    check(!g.next() && !g.ok(), "wire type 3 refused");
}

void frames() {
    Bytes stream;
    append_frame(stream, 1, Bytes{1, 2, 3});
    append_frame(stream, 300, Bytes{});
    Bytes big(100000, 0xAB);
    append_frame(stream, 7, big);
    FrameReader reader;
    std::vector<Message> got;
    // Fed a byte at a time: frames come out whole and in order.
    for (const auto byte : stream) {
        reader.feed(ByteView(&byte, 1));
        while (auto f = reader.next()) got.push_back(std::move(*f));
    }
    check(reader.error().empty(), "no error: " + reader.error());
    check(got.size() == 3, "three frames");
    if (got.size() == 3) {
        check(got[0].type == 1 && got[0].body == Bytes({1, 2, 3}), "frame 1");
        check(got[1].type == 300 && got[1].body.empty(), "frame 2 (a type of two bytes, no body)");
        check(got[2].type == 7 && got[2].body.size() == 100000, "frame 3 (100 KB, past RTS's 15 KB)");
    }
    check(reader.buffered() == 0, "nothing left");

    FrameReader small(16);
    small.feed(make_frame(1, Bytes(64, 0)));
    check(!small.next() && !small.error().empty(), "a frame over the limit");
    FrameReader empty;
    const Bytes zero = {0x00};
    empty.feed(zero);
    check(!empty.next() && !empty.error().empty(), "an empty frame");

    check(preamble.size() == 14 && preamble[0] == 0x6F && preamble[1] == 0x52 && preamble[2] == 14, "the preamble reads as an RTS package of 14 bytes");
}

void messages() {
    Hello hello{.program = "openRTS 0.72.0", .nick = "Тестер", .role = Role::console, .password = "секрет", .features = {"chat", "voice"}};
    const auto h = decode_hello(encode(hello));
    check(h && h->oldest == oldest_revision && h->newest == revision && h->program == hello.program && h->nick == hello.nick &&
              h->role == Role::console && h->password == hello.password && h->features == hello.features,
          "hello");
    check(!decode_hello(Bytes{}), "an empty hello");

    Welcome welcome{.program = "openRTS 0.72.0", .user = 5, .route = "kuban_rts", .description = "Маршрут: Кубань", .season = 2, .weather = 1,
                    .counts = {10, 20, 3, 4}, .largest_frame = default_largest_frame};
    const auto w = decode_welcome(encode(welcome));
    check(w && w->revision == revision && w->user == 5 && w->route == "kuban_rts" && w->description == welcome.description && w->season == 2 &&
              w->weather == 1 && w->counts == welcome.counts && w->largest_frame == default_largest_frame,
          "welcome");

    const auto r = decode_refuse(encode(Refuse{.reason = RefuseReason::nick_busy, .text = "the nick is taken", .oldest = 1, .newest = 3}));
    check(r && r->reason == RefuseReason::nick_busy && r->text == "the nick is taken" && r->oldest == 1 && r->newest == 3 && r->needs.empty(), "refuse");
    const auto old = decode_refuse(encode(Refuse{.reason = RefuseReason::revision, .needs = "0.80.0"}));
    check(old && old->reason == RefuseReason::revision && old->needs == "0.80.0", "refuse: the version the server asks for");
    // Which programs are an openRTS older than the server's.
    for (const char* program : {"openRTS 0.79.0", "openRTS 0.79.9 (nightly f1a6b90)", "openRTS 0.9.0", "openrts-arm", "openrts-arm 0.79.0", "openRTS", "openRTS bots"})
        check(older_program(program, "0.80.0"), std::string("older than 0.80.0: ") + program);
    for (const char* program : {"openRTS 0.80.0", "openRTS 0.80.0 (nightly f1a6b90)", "openRTS 0.80.1", "openRTS 1.0.0", "openrts-arm 0.100.0", "test", "", "another 0.1.0"})
        check(!older_program(program, "0.80.0"), std::string("not older than 0.80.0: ") + program);
    check(!older_program("openRTS 0.1.0", ""), "no version asked for: none is older");
    check(!older_program("openrts-arm", "0.79.0"), "an openRTS that names no version is taken for 0.79.0");
    const auto b = decode_bye(encode(Bye{.reason = ByeReason::kicked, .text = "kicked"}));
    check(b && b->reason == ByeReason::kicked && b->text == "kicked", "bye");
    const auto pi = decode_ping(encode(Ping{.sequence = 9, .sent_us = 123456789012ull}));
    check(pi && pi->sequence == 9 && pi->sent_us == 123456789012ull, "ping");
    const auto po = decode_pong(encode(Pong{.sequence = 9, .sent_us = 1, .answered_us = 2}));
    check(po && po->sequence == 9 && po->sent_us == 1 && po->answered_us == 2, "pong");

    const Bytes body = {0x01, 0x00, 0x00, 0x00, 0x05};
    const auto le = decode_legacy(encode(Legacy{.id = 0x4603, .body = body}));
    check(le && le->id == 0x4603 && Bytes(le->body.begin(), le->body.end()) == body, "legacy");
    const auto le_empty = decode_legacy(encode(Legacy{.id = 0x4612}));
    check(le_empty && le_empty->id == 0x4612 && le_empty->body.empty(), "legacy without a body");
    check(!decode_legacy(Bytes{}), "legacy without an id");
    // A per-car package's stamp (step 3): read back; none when unstamped;
    // a reader that knows no stamp skips its fields.
    const auto stamped = encode(Legacy{.id = 0x461C, .body = body, .stamp = {.train = 7, .version = 0x1'0000'0003ull}});
    const auto ls = decode_legacy(stamped);
    check(ls && ls->id == 0x461C && ls->stamp.train == 7 && ls->stamp.version == 0x1'0000'0003ull &&
              Bytes(ls->body.begin(), ls->body.end()) == body,
          "legacy with a stamp");
    check(le && le->stamp.train == 0 && le->stamp.version == 0, "legacy without a stamp");
    check(encode(Legacy{.id = 0x4603, .body = body, .stamp = {.train = 7}}) == encode(Legacy{.id = 0x4603, .body = body}),
          "a stamp of version 0 is none on the wire");

    // Numbers past 32 bits survive (refinement 7).
    TrainStructure s{.train = static_cast<TrainId>(0x1'0000'0005ull), .version = 12};
    s.cars = {{static_cast<CarId>(1), 0x40001, false}, {static_cast<CarId>(0x7'0000'0000ull), 0x40002, true}, {static_cast<CarId>(3), 0x40003, false}};
    const auto st = decode_train_structure(encode(s));
    check(st && st->train == s.train && st->version == 12 && st->cars.size() == 3, "structure");
    if (st && st->cars.size() == 3) {
        check(st->cars[1].id == s.cars[1].id && st->cars[1].uid == 0x40002 && st->cars[1].flipped && !st->cars[0].flipped && !st->cars[2].flipped,
              "structure cars");
    }
    // 15 000 cars in one train's message: no count capped by a field.
    TrainStructure long_train{.train = static_cast<TrainId>(1), .version = 1};
    for (std::uint64_t i = 0; i < 15000; ++i) long_train.cars.push_back({static_cast<CarId>(i + 1), static_cast<std::uint32_t>(i), i % 7 == 0});
    const auto lt = decode_train_structure(encode(long_train));
    check(lt && lt->cars.size() == 15000 && lt->cars[14999].id == static_cast<CarId>(15000) && lt->cars[7].flipped, "15 000 cars");

    const auto g = decode_train_gone(encode(TrainGone{.train = static_cast<TrainId>(4), .version = 3}));
    check(g && g->train == static_cast<TrainId>(4) && g->version == 3, "train gone");
    StructureDigest d{.trains = {static_cast<TrainId>(1), static_cast<TrainId>(9)}, .versions = {4, 1}};
    const auto dd = decode_structure_digest(encode(d));
    check(dd && dd->trains == d.trains && dd->versions == d.versions, "digest");
    const auto a = decode_structure_ask(encode(StructureAsk{.trains = {static_cast<TrainId>(9)}}));
    check(a && a->trains.size() == 1 && a->trains[0] == static_cast<TrainId>(9), "ask");

    // The radio call: bare from a client (an empty body), filled in by the
    // server; gain and signal 1 and no distance when absent.
    const auto bare = encode(RadioCall{});
    const auto bc = decode_radio_call(bare);
    check(bare.empty() && bc && bc->caller == 0 && bc->nick.empty() && !bc->dispatcher && bc->channel == RadioChannel::train && bc->gain == 1.0f &&
              bc->signal == 1.0f && bc->distance == 0xFFFFFFFFu && !bc->echo && bc->to.empty(),
          "a bare radio call");
    RadioCall call{.caller = 0x1'0000'0007ull, .nick = "Машинист", .train = 12, .number = 2104, .train_name = "Ласточка", .to = "ДСП Кавказская",
                   .gain = 0.67f, .signal = 0.59f, .distance = 4096};
    const auto rc = decode_radio_call(encode(call));
    check(rc && rc->caller == call.caller && rc->nick == call.nick && !rc->dispatcher && rc->train == 12 && rc->number == 2104 &&
              rc->train_name == call.train_name && rc->to == call.to && rc->gain == 0.67f && rc->signal == 0.59f && rc->distance == 4096 &&
              !rc->echo && rc->heard == 0,
          "a radio call");
    const auto echo = decode_radio_call(encode(RadioCall{.dispatcher = true, .distance = 0, .echo = true, .heard = 3}));
    check(echo && echo->dispatcher && echo->distance == 0 && echo->echo && echo->heard == 3, "a radio call's echo (0 m is a distance)");
    check(message_name(static_cast<std::uint32_t>(MessageType::radio_call)) == "radio_call", "the radio call's name");

    check(message_name(static_cast<std::uint32_t>(MessageType::train_structure)) == "train_structure", "names");
    check(message_name(9999).empty(), "an unknown name");
}

void revisions() {
    check(common_revision(1, 1, 1, 1) == 1, "the same");
    check(common_revision(1, 3, 2, 5) == 3, "the newest in common");
    check(common_revision(1, 2, 3, 4) == 0, "none in common");
    check(common_revision(3, 4, 1, 2) == 0, "none in common the other way");
}

void counter() {
    IdCounter<CarId> cars;
    const auto a = cars.take();
    const auto b = cars.take();
    check(a == static_cast<CarId>(1) && b == static_cast<CarId>(2), "from 1 up");
    cars.seen(static_cast<CarId>(100));
    check(cars.take() == static_cast<CarId>(101), "past a number seen in a save");
    IdCounter<TrainId> loaded(50);
    check(loaded.take() == static_cast<TrainId>(50) && loaded.next() == 51, "going on from a save");
}

// Revision 3 (step 2): the world for a joiner as one message, there and
// back, its parts in order; a broken part breaks it all.
void world() {
    check(revision >= 3 && world_revision == 3 && message_name(static_cast<std::uint32_t>(MessageType::world)) == "world", "revision 3, the world");
    const Bytes empty_login;
    const Bytes snapshot = {0x01, 0x02, 0x03};
    const Bytes view = {0x07, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01};
    World w{.server_us = 0x1234'5678'9ABCull};
    w.packages = {{.id = 0x4600, .body = empty_login}, {.id = 0x4608, .body = snapshot}};
    w.structures.push_back({.train = static_cast<TrainId>(7), .version = 3, .cars = {{static_cast<CarId>(11), 0x40001, false}, {static_cast<CarId>(12), 0x40002, true}}});
    w.looks = {{.id = 0x45E8, .body = view}};
    const auto bytes = encode(w);
    const auto back = decode_world(bytes);
    check(back && back->server_us == w.server_us && back->packages.size() == 2 && back->structures.size() == 1 && back->looks.size() == 1, "the world there and back");
    if (back && back->packages.size() == 2 && back->structures.size() == 1 && back->looks.size() == 1) {
        check(back->packages[0].id == 0x4600 && back->packages[0].body.empty() && back->packages[1].id == 0x4608 &&
                  Bytes(back->packages[1].body.begin(), back->packages[1].body.end()) == snapshot,
              "the world's packages in order");
        check(back->structures[0].train == static_cast<TrainId>(7) && back->structures[0].version == 3 && back->structures[0].cars.size() == 2 &&
                  back->structures[0].cars[1].flipped,
              "the world's structures with their versions");
        check(back->looks[0].id == 0x45E8 && Bytes(back->looks[0].body.begin(), back->looks[0].body.end()) == view, "the world's looks");
    }
    // A field a newer server adds is skipped; a package without its id breaks it.
    auto newer = bytes;
    {
        Writer extra;
        extra.text(99, "later");
        newer.insert(newer.end(), extra.data().begin(), extra.data().end());
    }
    check(decode_world(newer).has_value(), "a world with a field not known yet reads");
    Writer broken;
    broken.bytes(2, Bytes{});
    check(!decode_world(broken.data()), "a world with a package without its id does not read");
    check(decode_world(Bytes{}).has_value(), "an empty world reads (nothing in it)");
}

// The one clock (item 5): the server's clock as the pongs give it, within
// half the best round trip, eased; a player's motion put on the server's
// clock by its earliest arrivals, its spacing kept.
void clocks() {
    constexpr std::int64_t truth = 5'000'000'000ll; // the server's clock ahead of ours by 5000 s
    const auto server_at = [&](const std::uint64_t ours) { return static_cast<std::uint64_t>(static_cast<std::int64_t>(ours) + truth); };
    ServerClock clock;
    check(!clock.ready() && !clock.reading().ready, "no pong yet: not ready");
    std::uint64_t t = 1'000'000'000ull;
    // The first pong held up on its way back (200 ms behind the world):
    // the offset 90 ms off, within its own half round trip.
    check(clock.sample(t, server_at(t + 20'000), t + 220'000), "the first pong");
    check(clock.ready() && clock.offset_us() == truth - 90'000 && clock.error_us() == 110'000, "the first pong's offset at once, its error half its round trip");
    // Then quick ones, 20 ms each way: into what they allow at once (20 ms
    // either side of the truth), then 0.5 ms a second towards it.
    t += 2'000'000;
    check(clock.sample(t, server_at(t + 20'000), t + 40'000), "a quick pong");
    // 20 ms off at once, then 1.82 s since the last at 0.5 ms a second.
    check(clock.offset_us() == truth - 19'090 && clock.error_us() == 20'000, "into the best pong's bounds at once, then eased");
    for (int i = 0; i < 8; ++i) {
        t += 2'000'000;
        (void)clock.sample(t, server_at(t + 20'000), t + 40'000);
    }
    check(clock.offset_us() == truth - 11'090, "eased 1 ms each 2 s, no jump");
    check(clock.samples() == ServerClock::window, "the last few kept");
    // Uneven ways (2 to 30 ms, sometimes 400 ms held up) a minute long:
    // always within the bound it says, and eased to within a few ms.
    std::uint32_t seed = 12345;
    const auto jitter = [&](const std::uint32_t most) {
        seed = seed * 1664525u + 1013904223u;
        return static_cast<std::uint64_t>((seed >> 8) % most);
    };
    bool within = true;
    for (int i = 0; i < 300; ++i) {
        t += 2'000'000;
        const auto up = 2'000 + jitter(28'000);
        const auto down = 2'000 + jitter(28'000) + (i % 7 == 3 ? 400'000 : 0);
        (void)clock.sample(t, server_at(t + up), t + up + down);
        within = within && std::llabs(clock.offset_us() - truth) <= 2 * static_cast<long long>(clock.error_us());
    }
    check(within, "the offset always within the best round trip of the truth");
    check(std::llabs(clock.offset_us() - truth) < 5'000 && clock.error_us() < 15'000, "uneven ways: the truth within 5 ms");
    // The whole session (the user, 2026-12-18): pings every 2 s for three
    // hours while the two clocks drift apart 100 µs a second (a PC's crystal
    // can be that far off); the estimate follows within its bound all along.
    {
        ServerClock long_run;
        std::uint64_t at = 1'000'000'000ull;
        double drift = 0.0;
        bool kept = true;
        for (int i = 0; i < 3 * 3600 / 2; ++i) {
            at += 2'000'000;
            drift += 200.0; // 100 µs/s over 2 s
            const auto up = 2'000 + jitter(18'000), down = 2'000 + jitter(18'000);
            const auto server_now = static_cast<std::uint64_t>(static_cast<std::int64_t>(at + up) + truth + static_cast<std::int64_t>(drift));
            (void)long_run.sample(at, server_now, at + up + down);
            const auto true_offset = truth + static_cast<std::int64_t>(drift);
            if (i > 10) kept = kept && std::llabs(long_run.offset_us() - true_offset) <= 2 * static_cast<long long>(long_run.error_us()) + 1'000;
        }
        check(kept && long_run.ready(), "a three-hour session with the clocks drifting 100 µs/s: followed within its bound all along");
    }
    check(!clock.sample(t + 10, server_at(t), t), "a pong back before its ping left: no sample");
    check(!clock.sample(t, server_at(t), t + 11'000'000), "a pong 11 s late: no sample");
    const auto back = clock.to_ours(clock.to_server(t));
    check(back == t, "ours to the server's and back");

    // A sender's clock (its ms, wrapping past 2^32) put on the server's: the
    // first sample's arrival, then the earliest arrivals (the least delay of
    // the way, 30 ms here), the spacing always the sender's within 0.2 ms.
    SenderClock sender;
    const std::uint32_t first_ms = 0xFFFFFFFFu - 2'000u; // wraps after 2 s
    const std::uint64_t true0 = 7'000'000'000ull;     // the sender's first sample on the server's clock
    std::uint64_t last = 0;
    bool spaced = true;
    for (int i = 0; i < 300; ++i) {
        const auto sent_ms = static_cast<std::uint32_t>(first_ms + static_cast<std::uint32_t>(i) * 100u);
        const auto truth_us = true0 + static_cast<std::uint64_t>(i) * 100'000ull;
        const auto placed = sender.place(sent_ms, truth_us + 30'000 + (i == 0 ? 25'000 : jitter(20'000)));
        if (i > 0) spaced = spaced && std::llabs(static_cast<long long>(placed - last) - 100'000) <= 200;
        last = placed;
    }
    const auto truth_last = true0 + 299ull * 100'000ull;
    check(spaced, "a sender's samples as far apart as it sent them (past its clock's wrap)");
    check(last >= truth_last + 29'000 && last <= truth_last + 36'000, "a sender's samples at their earliest arrival's delay");
    // By UDP an older one after the last: put before it, the estimate kept.
    const auto base = sender.base_us();
    const auto older = sender.place(static_cast<std::uint32_t>(first_ms + 298u * 100u), truth_last + 80'000);
    check(older + 100'000 == last && sender.base_us() == base, "an older one put before the last, nothing moved");
    // After a pause its clock is taken anew.
    const auto again = sender.place(12345u, truth_last + 30'000'000);
    check(again == truth_last + 30'000'000, "after a pause: from its first arrival again");

    // The motion's server time: absent from a client's, told by the server's.
    OpenrtsMotion m{.train = 1, .sent_ms = 5, .node = 2, .offset = 3.0f, .speed = 1.0f};
    check(encode_openrts_motion(m).size() == 28, "a client's motion: 28 bytes, no server time");
    m.server_us = 0x0123'4567'89AB'CDEFull;
    const auto stamped = encode_openrts_motion(m);
    const auto read = decode_openrts_motion(stamped);
    check(stamped.size() == 36 && read && read->server_us == m.server_us && read->cab_car == 0xFFFF, "the server's motion: its time read back");
}

} // namespace

// Revision 3's script mods: their events, the client parts' bundles and forms.
void mods_messages() {
    const std::string packed("\x01\x00\xff\x7f", 4);
    const auto e = decode_mod_event(encode(ModEvent{.name = "station_stats/update", .body = packed}));
    check(e && e->name == "station_stats/update" && e->body == packed, "a mod's event, its binary body whole");
    check(!decode_mod_event(encode(ModEvent{})), "a mod's event without a name");
    const auto l = decode_mod_list(encode(ModList{.mods = {{.id = "a", .version = "1.0.0", .name = "Мод", .hash = "00ff", .size = 10},
                                                           {.id = "b", .hash = "11"}}}));
    check(l && l->mods.size() == 2 && l->mods[0].name == "Мод" && l->mods[0].size == 10 && l->mods[1].id == "b" && l->mods[1].version.empty(),
          "the server's mods' list");
    const auto a = decode_mod_ask(encode(ModAsk{.id = "a", .hash = "00ff", .offset = 65536}));
    check(a && a->id == "a" && a->hash == "00ff" && a->offset == 65536, "an ask for a piece");
    std::string data(1000, '\0');
    for (std::size_t i = 0; i < data.size(); ++i) data[i] = static_cast<char>(i * 7);
    const auto p = decode_mod_part(encode(ModPart{.id = "a", .hash = "00ff", .offset = 0, .total = 1000, .data = data}));
    check(p && p->data == data && p->total == 1000 && p->error.empty(), "a piece, its bytes whole");
    const auto pe = decode_mod_part(encode(ModPart{.id = "a", .hash = "00ff", .error = "changed"}));
    check(pe && pe->error == "changed" && pe->data.empty(), "a piece refused, why");
    const auto o = decode_form_open(encode(FormOpen{.form = 7, .mod = "station_auto", .source = "client/ui/panel.rml", .title = "Пульт",
                                                    .document = "<rml><body/></rml>", .model = "{Enabled: true}", .closable = false,
                                                    .width = 400, .height = 300}));
    check(o && o->form == 7 && o->mod == "station_auto" && o->source == "client/ui/panel.rml" && o->title == "Пульт" &&
              o->document == "<rml><body/></rml>" && o->model == "{Enabled: true}" && !o->closable && o->width == 400 && o->height == 300,
          "a form opened");
    const auto o2 = decode_form_open(encode(FormOpen{.form = 8, .document = "<rml/>"}));
    check(o2 && o2->closable && o2->mod.empty(), "a form the player may close, the server's own");
    check(!decode_form_open(encode(FormOpen{})), "a form without its number");
    const auto m = decode_form_model(encode(FormModel{.form = 7, .model = "{Last: 'x'}"}));
    check(m && m->form == 7 && m->model == "{Last: 'x'}", "a form's model changed");
    const auto c = decode_form_close(encode(FormClose{.form = 7}));
    const auto cd = decode_form_closed(encode(FormClosed{.form = 9}));
    check(c && c->form == 7 && cd && cd->form == 9, "a form closed, either way");
    const auto ev = decode_form_event(encode(FormEvent{.form = 7, .name = "received", .value = "1", .values = {{"note", "принял"}, {"empty", ""}}}));
    check(ev && ev->form == 7 && ev->name == "received" && ev->value == "1" && ev->values.size() == 2 && ev->values[0].second == "принял" &&
              ev->values[1].first == "empty" && ev->values[1].second.empty(),
          "a form's button with its fields");
    check(!decode_form_event(encode(FormEvent{.form = 7})), "a form's event without a name");
    check(message_name(static_cast<std::uint32_t>(MessageType::form_closed)) == "form_closed" && mods_revision == 3, "their names, their revision");
}

// Revision 4 (2026-12-20): a train's sound values in one message, there
// and back; the welcome's silence limit; an older peer's welcome without it.
void train_sound() {
    check(revision >= 4 && train_sound_revision == 4 && message_name(static_cast<std::uint32_t>(MessageType::train_sound)) == "train_sound",
          "revision 4, train_sound");
    // Revision 5 (2026-12-25): console_place's loads (net/play.hpp); a peer
    // of revision 4 and one of 5 agree on 4, and the loads stay at home.
    check(place_loads_revision == 5 && common_revision(1, 4, oldest_revision, revision) == 4u &&
              common_revision(1, 5, oldest_revision, revision) == 5u,
          "revision 5, console_place's loads");
    // The voice at a poor link (net/voice.hpp): with a v0.79.0 on 5, as before.
    check(revision == 6 && voice_repeats_revision == 6 && common_revision(1, 6, oldest_revision, revision) == 6u, "revision 6, the voice's repeats");
    TrainSound m{.train = 12, .version = 3};
    m.cars.push_back({.car = 0, .vars = {1.0f, -2.5f, 3.0f, 4.0f, 5.0f, 6.0f, 7.0f, 8.0f}, .travelled = 1234.5f});
    m.cars.push_back({.car = 12, .slot = 4, .vars = {}, .travelled = 0.0f, .volume = 0.5f});
    const auto bytes = encode(m);
    const auto back = decode_train_sound(bytes);
    check(back && back->train == 12 && back->version == 3 && back->cars.size() == 2 && back->cars[0].vars == m.cars[0].vars &&
              back->cars[0].travelled == 1234.5f && back->cars[0].slot == 3 && back->cars[0].volume == 1.0f && back->cars[1].car == 12 &&
              back->cars[1].slot == 4 && back->cars[1].volume == 0.5f,
          "train_sound: there and back");
    // 13 cars: well under what 13 packages took (50 bytes and a frame each).
    TrainSound thirteen{.train = 5, .version = 9};
    for (std::uint32_t c = 0; c < 13; ++c) thirteen.cars.push_back({.car = c, .vars = {1.0f, 2.0f}, .travelled = 100.0f});
    check(encode(thirteen).size() < 13 * 50, "train_sound: 13 cars in " + std::to_string(encode(thirteen).size()) + " bytes");
    check(!decode_train_sound(encode(TrainSound{})), "train_sound: no train: not read");
    const auto welcome = decode_welcome(encode(Welcome{.revision = 4, .silence_ms = 45000}));
    check(welcome && welcome->silence_ms == 45000, "welcome: the server's silence limit");
    const auto older = decode_welcome(encode(Welcome{.revision = 3}));
    check(older && older->silence_ms == 0, "welcome: an older server's says none");
}

// Revision 4 (2026-12-21): a player's place in the car he rides in, there
// and back; off a train (train 0) a few bytes; a place not finite not read.
// Where the cars go to be worked (revision 5): there and back, small, what
// a newer server adds left.
void car_destinations() {
    check(car_destinations_revision == 5 && message_name(static_cast<std::uint32_t>(MessageType::car_destinations)) == "car_destinations",
          "revision 5, car_destinations");
    const CarDestinations m{.whole = true,
                            .places = {{.id = 1, .name = "Карьер", .tracks = "3", .purpose = "погр. щебня"}, {.id = 2, .name = "Порт"}},
                            .cars = {{.car = static_cast<CarId>(7001), .action = 1, .place = 1},
                                     {.car = static_cast<CarId>(7002), .by_hand = true},
                                     {.car = static_cast<CarId>(7003), .action = 2, .by_hand = true, .place = 2},
                                     {.car = static_cast<CarId>(7004)}}};
    const auto back = decode_car_destinations(encode(m));
    check(back && back->whole && back->places.size() == 2 && back->places[0].name == "Карьер" && back->places[0].tracks == "3" &&
              back->places[0].purpose == "погр. щебня" && back->places[1].id == 2 && back->places[1].tracks.empty() && back->cars.size() == 4 &&
              back->cars[0].car == static_cast<CarId>(7001) && back->cars[0].action == 1 && !back->cars[0].by_hand && back->cars[0].place == 1 &&
              back->cars[1].action == 0 && back->cars[1].by_hand && back->cars[2].action == 2 && back->cars[2].place == 2 && !back->cars[3].by_hand,
          "car_destinations: there and back");
    const CarDestinations one{.cars = {{.car = static_cast<CarId>(7001), .action = 2, .place = 14}}};
    check(encode(one).size() <= 10, "car_destinations: a car changed in " + std::to_string(encode(one).size()) + " bytes");
    // A work of a later openRTS, a field of one.
    Writer car;
    car.uint(1, 7005);
    car.uint(2, 3);
    car.uint(9, 77);
    Writer later;
    later.message(3, car);
    later.uint(12, 5);
    const auto read = decode_car_destinations(later.data());
    check(read && read->cars.size() == 1 && read->cars[0].car == static_cast<CarId>(7005) && read->cars[0].action == 0, "car_destinations: what is not known left");
    const Bytes broken{0x1A, 0x7F, 0x08};
    check(!decode_car_destinations(broken), "car_destinations: a cut one is not read");
}

void player_place() {
    check(player_place_revision == 4 && message_name(static_cast<std::uint32_t>(MessageType::player_place)) == "player_place",
          "revision 4, player_place");
    const PlayerPlace m{.user = 3, .train = 41, .car = 7, .x = -0.75f, .y = 3.1f, .z = 6.25f, .heading = -2.0f};
    const auto back = decode_player_place(encode(m));
    check(back && back->user == 3 && back->train == 41 && back->car == 7 && back->x == -0.75f && back->y == 3.1f && back->z == 6.25f &&
              back->heading == -2.0f,
          "player_place: there and back");
    check(encode(m).size() < 40, "player_place: in " + std::to_string(encode(m).size()) + " bytes");
    const auto off = decode_player_place(encode(PlayerPlace{.user = 3}));
    check(off && off->train == 0 && encode(PlayerPlace{.user = 3}).size() <= 2, "player_place: off a train, in 2 bytes");
    const PlayerPlace broken{.train = 1, .x = std::numeric_limits<float>::quiet_NaN()};
    check(!decode_player_place(encode(broken)), "player_place: a place not finite: not read");
}

// Revision 5 (2026-12-25): the switches told again several in one, another
// player's place without his name; there and back, and how small.
void compact() {
    check(compact_revision == 5 && message_name(static_cast<std::uint32_t>(MessageType::junctions)) == "junctions" &&
              message_name(static_cast<std::uint32_t>(MessageType::player_at)) == "player_at",
          "revision 5, junctions and player_at");
    Junctions told;
    for (std::uint32_t k = 0; k < 40; ++k) told.junctions.push_back({.index = 2900 + k, .branch = k % 3});
    const auto bytes = encode(told);
    const auto back = decode_junctions(bytes);
    check(back && back->junctions == told.junctions, "junctions: there and back");
    // 40 packages took 15 bytes each (17 in an envelope).
    check(bytes.size() < 40 * 15 / 4, "junctions: 40 in " + std::to_string(bytes.size()) + " bytes");
    told.junctions[7].lock = 1;
    const auto locked = decode_junctions(encode(told));
    check(locked && locked->junctions == told.junctions && locked->junctions[7].lock == 1 && locked->junctions[8].lock == 0,
          "junctions: a locked one among them");
    const auto none = decode_junctions(encode(Junctions{}));
    check(none && none->junctions.empty(), "junctions: none");
    // Lists not as long as each other: not read.
    Writer uneven;
    uneven.uints(1, std::vector<std::uint64_t>{1, 2, 3});
    uneven.uints(2, std::vector<std::uint64_t>{0, 1});
    check(!decode_junctions(uneven.take()), "junctions: three switches, two branches: not read");
    PlayerAt at{.user = 9};
    for (std::size_t i = 0; i < at.place.size(); ++i) at.place[i] = static_cast<std::uint8_t>(200 + i);
    const auto place = encode(at);
    const auto there = decode_player_at(place);
    check(there && there->user == 9 && there->place == at.place, "player_at: there and back");
    check(place.size() <= 44, "player_at: in " + std::to_string(place.size()) + " bytes (134 with the name)");
    Writer cut;
    cut.uint(1, 9);
    cut.bytes(2, ByteView(at.place.data(), 39));
    check(!decode_player_at(cut.take()) && !decode_player_at(Bytes{}), "player_at: a short place, or none: not read");
}

int main() {
    varints();
    fields();
    frames();
    messages();
    revisions();
    counter();
    world();
    clocks();
    mods_messages();
    train_sound();
    player_place();
    car_destinations();
    compact();
    if (failures == 0) std::cout << "net v2 tests passed\n";
    return failures == 0 ? 0 : 1;
}

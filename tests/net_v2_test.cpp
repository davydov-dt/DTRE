// Protocol v2's message format, frames and messages (docs/net.md, "Protocol
// v2"): varints, tagged fields read in any order with unknown ones skipped,
// frames cut from a stream fed byte by byte, every message there and back,
// and the revision both sides speak.
#include <cmath>
#include <iostream>
#include <limits>
#include <string>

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
    check(r && r->reason == RefuseReason::nick_busy && r->text == "the nick is taken" && r->oldest == 1 && r->newest == 3, "refuse");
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

} // namespace

int main() {
    varints();
    fields();
    frames();
    messages();
    revisions();
    counter();
    if (failures == 0) std::cout << "net v2 tests passed\n";
    return failures == 0 ? 0 : 1;
}

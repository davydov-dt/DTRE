// The voice at a poor link (docs/net.md, "Voice at a poor link", 2026-12-27):
// the server between a talker and two who hear him, their UDP spoiled as
// drawn here (frames lost singly and by two, datagrams out of order, no way
// back from the server), no network and no clock of the computer's. The
// clients' side is the game's and the АРМ's own (net::VoiceSender,
// VoiceCollector, audio::VoicePlayout) at the protocol's revision 6; at
// revision 5 the form and the listener of v0.79.0: the figures "before".

#include <openrts/audio/voice.hpp>
#include <openrts/audio/voice_playout.hpp>
#include <openrts/formats/track_database.hpp>
#include <openrts/formats/track_sections.hpp>
#include <openrts/net/datagram.hpp>
#include <openrts/net/packages.hpp>
#include <openrts/net/play.hpp>
#include <openrts/net/snapshot.hpp>
#include <openrts/net/v2/messages.hpp>
#include <openrts/net/voice.hpp>
#include <openrts/server/game_server.hpp>
#include <openrts/server/transport.hpp>
#include <openrts/simulation/track_network.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <deque>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <vector>

namespace {

using namespace openrts;
using net::Package;
constexpr std::uint16_t P(const Package p) { return net::id(p); }

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (condition) return;
    ++failures;
    std::fprintf(stderr, "FAIL: %s\n", what.c_str());
}

std::unique_ptr<simulation::TrackNetwork> straight_track() {
    auto sections = formats::parse_track_sections("SIMISA@@@@@@@@@@JINX0T0t______\n_INFO ( header )\nTrackSections ( 1\n"
                                                  "TrackSection ( 1 SectionSize ( 1.5 100 ) )\n)\nTrackShapes ( 0 )\n");
    auto db = formats::parse_track_database(
        "SIMISA@@@@@@@@@@JINX0T0t______\nTrackDB ( Serial ( 1 ) TrackNodes ( 20\n"
        "TrackNode ( 1 TrVectorNode ( TrVectorSections ( 1 1 0 0 0 0 1 1 00 0 0 0 0 0 0 0 0 ) ) TrPins ( 1 1 TrPin ( 10 1 ) TrPin ( 11 1 ) ) )\n"
        "TrackNode ( 10 TrEndNode ( 0 ) UiD ( 0 0 0 0 0 0 0 0 0 0 0 0 ) TrPins ( 1 0 TrPin ( 1 1 ) ) )\n"
        "TrackNode ( 11 TrEndNode ( 0 ) UiD ( 0 0 0 0 0 0 0 0 0 0 0 0 ) TrPins ( 1 0 TrPin ( 1 0 ) ) )\n) TrItemTable ( 0\n) )\n");
    check(db.ok(), "the track parses");
    return std::make_unique<simulation::TrackNetwork>(std::move(db), std::move(sections));
}

// Something like speech for the encoder: a voice's harmonics with pauses.
std::vector<net::Bytes> speech(const int frames, const unsigned seed) {
    std::mt19937 random(seed);
    std::uniform_real_distribution<float> any(0.0f, 1.0f);
    audio::VoiceEncoder encoder;
    std::vector<net::Bytes> out;
    float samples[audio::voice_frame];
    double phase = 0.0, level = 0.0, pitch = 120.0;
    int left = 20;
    bool word = true;
    for (int f = 0; f < frames; ++f) {
        if (--left <= 0) {
            word = !word;
            left = static_cast<int>(word ? 15 + any(random) * 30 : 8 + any(random) * 15);
            pitch = 95.0 + any(random) * 70.0;
        }
        for (auto& s : samples) {
            level += ((word ? 1.0 : 0.0) - level) * 0.002;
            phase += pitch / audio::voice_rate;
            double v = 0.0;
            for (int h = 1; h <= 20; ++h) v += std::sin(2.0 * 3.14159265358979 * phase * h) / h;
            s = static_cast<float>(level * 0.12 * v) + (any(random) - 0.5f) * static_cast<float>(0.004 + level * 0.03);
        }
        out.push_back(encoder.encode(samples));
    }
    return out;
}

// One way of a link's UDP.
struct Way {
    double last = 0.0;    // when the last one comes: none overtakes another but the late ones
    double loss = 0.0;    // of the datagrams, a third of them by two
    double reorder = 0.0; // of the datagrams 30 ms late
    bool open = true;
};

struct Datagram {
    double at{};
    net::Bytes bytes;
};

constexpr double way_there = 0.03; // s one way, UDP and TCP
constexpr double way_jitter = 0.004;

struct Client {
    // What he is.
    bool console = false;
    std::uint32_t revision = net::v2::revision;
    Way up, down;
    // His connection.
    std::uint64_t token = 0;
    double hello_at = 0.0;
    double heard = -1.0e9;
    bool told = false;
    bool lose_up = false, lose_down = false; // the second of two
    std::deque<Datagram> udp_up, udp_down, tcp_up, tcp_down;
    net::DatagramPath path; // the server's side of it
    net::VoiceSender sender;
    // What came to him.
    std::vector<net::VoiceFrame> inbox;
    std::set<std::uint16_t> by_udp; // the packages' ids
    std::uint32_t voice_udp = 0, voice_tcp = 0;
    std::uint32_t old_form = 0; // voice frames without the talk's number
    std::size_t largest = 0, bytes = 0;
    [[nodiscard]] bool live(const double now) const { return token != 0 && now - heard <= net::datagram_silence; }
    [[nodiscard]] bool takes_repeats() const { return revision >= net::v2::voice_repeats_revision; }
};

struct World final : server::Transport {
    std::map<server::ConnectionId, Client> clients;
    std::mt19937 random{20261227};
    double now = 0.0;
    double any() { return std::uniform_real_distribution<double>(0.0, 1.0)(random); }

    void through(Way& way, bool& second, std::deque<Datagram>& queue, net::Bytes bytes) {
        // Losses by one and by two, `loss` of the datagrams together.
        if (std::exchange(second, false)) return;
        constexpr double doubles = 0.3;
        const double begins = way.loss / (1.0 + doubles - way.loss * doubles);
        if (any() < begins) {
            second = any() < doubles;
            return;
        }
        if (!way.open) return;
        double at = way.last = (std::max)(way.last, now + way_there + any() * way_jitter);
        if (any() < way.reorder) at += 0.03;
        queue.insert(std::upper_bound(queue.begin(), queue.end(), at, [](const double t, const Datagram& d) { return t < d.at; }), Datagram{at, std::move(bytes)});
    }

    void send(const server::ConnectionId to, net::Bytes bytes) override {
        const auto it = clients.find(to);
        if (it == clients.end()) return;
        it->second.tcp_down.push_back({now + way_there, std::move(bytes)});
    }
    void close(server::ConnectionId) override {}
    void offer_datagrams(const server::ConnectionId to, const std::uint64_t token) override {
        clients[to].token = token;
        clients[to].path = {};
    }
    bool send_datagram(const server::ConnectionId to, const net::Bytes& bytes) override {
        auto& c = clients[to];
        if (c.token == 0 || !c.path.open(now)) return false;
        auto datagram = net::make_datagram(net::DatagramKind::package, c.token, bytes);
        if (datagram.size() > net::datagram_largest) return false;
        if (bytes.size() >= 2) {
            const auto id = static_cast<std::uint16_t>(bytes[0] | (bytes[1] << 8));
            c.by_udp.insert(id);
            if (id == P(Package::openrts_voice)) {
                c.largest = (std::max)(c.largest, datagram.size());
                c.bytes += datagram.size();
            }
        }
        through(c.down, c.lose_down, c.udp_down, std::move(datagram));
        return true;
    }
    [[nodiscard]] std::uint16_t datagram_port() const override { return 800; }

    server::GameServer* game = nullptr;

    void join(const server::ConnectionId id, const std::string& nick, Client client, const float z = 50.0f) {
        clients[id] = std::move(client);
        const auto& c = clients[id];
        game->connected(id, "127.0.0.1:" + std::to_string(id));
        game->received_message(id, static_cast<std::uint32_t>(net::v2::MessageType::hello),
                               net::v2::encode(net::v2::Hello{.newest = c.revision, .program = "test", .nick = nick,
                                                              .role = c.console ? net::v2::Role::console : net::v2::Role::player}));
        if (c.console) return;
        places[id] = z;
        game->received(id, P(Package::openrts_hello), net::encode_openrts_hello(net::openrts_player_features));
        game->received(id, P(Package::snapshot), {});
        stands(id);
    }
    // A player's place, by TCP once a second as a game's (silent there he is let go).
    std::map<server::ConnectionId, float> places;
    double placed = 0.0;
    void stands(const server::ConnectionId id) {
        net::PlayerPosition p;
        p.x = 10.0f;
        p.z = places[id];
        game->received(id, P(Package::player_pos), net::encode_player_pos(p));
    }

    // He says a frame, as RtsConnection::send_voice does.
    void say(const server::ConnectionId id, net::VoiceFrame frame) {
        auto& c = clients[id];
        c.sender.send(std::move(frame), c.takes_repeats(),
                      [&](const net::Bytes& body) {
                          if (!c.live(now)) return false;
                          net::WireWriter w;
                          w.frame(P(Package::openrts_voice), body);
                          auto datagram = net::make_datagram(net::DatagramKind::package, c.token, w.data());
                          check(datagram.size() <= net::datagram_largest, "a datagram within its bound");
                          through(c.up, c.lose_up, c.udp_up, std::move(datagram));
                          return true;
                      },
                      [&](const net::Bytes& body) {
                          net::WireWriter w;
                          w.frame(P(Package::openrts_voice), body);
                          c.tcp_up.push_back({now + way_there, w.data()});
                      });
    }

    // Everything due by `now`; the server steps every 20 ms.
    double stepped = -1.0;
    void step(const double to) {
        now = to;
        for (auto& [id, c] : clients) {
            if (c.token != 0) {
                const bool hears = c.live(now);
                if (now >= c.hello_at || (c.takes_repeats() && hears != c.told)) {
                    c.told = hears;
                    c.hello_at = now + (c.takes_repeats() ? net::datagram_hello_ms / 1000.0 : 1.0);
                    through(c.up, c.lose_up, c.udp_up, c.takes_repeats() ? net::make_hello(c.token, hears) : net::make_datagram(net::DatagramKind::hello, c.token));
                }
            }
            for (; !c.udp_down.empty() && c.udp_down.front().at <= now; c.udp_down.pop_front()) {
                const auto d = net::read_datagram(c.udp_down.front().bytes);
                if (!d) continue;
                c.heard = now;
                if (d->kind == net::DatagramKind::package) taken(c, d->payload, true);
            }
            for (; !c.tcp_down.empty() && c.tcp_down.front().at <= now; c.tcp_down.pop_front()) taken(c, c.tcp_down.front().bytes, false);
        }
        if (now - stepped < 0.0199) return;
        stepped = now;
        for (auto& [id, c] : clients) {
            for (; !c.udp_up.empty() && c.udp_up.front().at <= now; c.udp_up.pop_front()) {
                const auto d = net::read_datagram(c.udp_up.front().bytes);
                if (!d || d->token != c.token) continue;
                c.path.came(*d, now);
                if (d->kind == net::DatagramKind::hello) through(c.down, c.lose_down, c.udp_down, net::make_datagram(net::DatagramKind::answer, c.token));
                else for (const auto& f : net::split_frames(d->payload).frames) game->received(id, f.id, f.body, {}, 0, true);
            }
            for (; !c.tcp_up.empty() && c.tcp_up.front().at <= now; c.tcp_up.pop_front())
                for (const auto& f : net::split_frames(c.tcp_up.front().bytes).frames) game->received(id, f.id, f.body);
        }
        if (now - placed >= 1.0) {
            placed = now;
            for (const auto& [id, z] : places) stands(id);
        }
        game->tick(now);
    }

    void taken(Client& c, const net::ByteView bytes, const bool udp) {
        for (const auto& f : net::split_frames(bytes).frames) {
            if (f.id != P(Package::openrts_voice)) continue;
            auto frame = net::decode_voice(f.body);
            check(frame.has_value(), "a voice frame reads");
            if (!frame) continue;
            ++(udp ? c.voice_udp : c.voice_tcp);
            if (!frame->talk) ++c.old_form;
            check(udp || frame->repeats.empty(), "no repeats by TCP");
            c.inbox.push_back(std::move(*frame));
        }
    }
};

// A listener with the mixer's stream after him, played 10 ms at a time.
struct Listener {
    server::ConnectionId id{};
    bool as_before = false; // v0.79.0's: 60 ms, a missing frame made up at once
    std::map<std::uint32_t, net::VoiceCollector> in;
    std::shared_ptr<audio::VoicePlayout> playout = std::make_shared<audio::VoicePlayout>();
    std::deque<std::pair<int, bool>> stream; // frame, made up
    std::size_t taken = 0;
    bool playing = false, ending = false;
    int next = 0;
    std::uint32_t frames = 0, lost = 0, restored = 0, talks = 0;
    std::multiset<std::uint32_t> heard; // every frame played (a repeat twice?)
    double delay = 0.0;
    int counted = 0, dry_ms = 0;
    double said_from = 0.0; // when the frame 0 was said

    [[nodiscard]] std::size_t queued() const { return stream.size() * audio::voice_frame - taken; }
    void look(World& world, const double now) {
        auto& inbox = world.clients[id].inbox;
        for (auto& f : inbox) {
            if (as_before) {
                if (f.last || f.opus.empty()) {
                    ending = true;
                    continue;
                }
                const int gap = f.sequence - next;
                if (gap < 0) continue;
                lost += static_cast<std::uint32_t>(gap);
                for (int i = (std::min)(gap, 3); i > 0; --i) stream.emplace_back(f.sequence - i, true);
                stream.emplace_back(f.sequence, false);
                heard.insert(f.sequence);
                ++frames;
                next = f.sequence + 1;
                continue;
            }
            for (auto& one : in[f.speaker].take(std::move(f), now)) {
                if (one.begins) {
                    if (playout->going()) {
                        playout->cut();
                        play(now);
                    }
                    playout->begin(now);
                    ++talks;
                }
                playout->put(one.sequence, std::move(one.opus), one.restored, now);
                if (one.last) {
                    playout->end(one.sequence);
                    play(now);
                }
            }
        }
        inbox.clear();
        if (!as_before) play(now);
    }
    bool over = true;
    void play(const double now) {
        const bool was = playout->going();
        float samples[audio::voice_frame];
        ending = playout->quiet(now);
        while (const auto piece = playout->next({queued(), playing}, now, samples)) {
            stream.emplace_back(piece->sequence, piece->made_up);
            if (!piece->made_up) heard.insert(piece->sequence);
        }
        if (was && !playout->going()) {
            frames += playout->count().frames;
            lost += playout->count().lost;
            restored += playout->count().restored;
            ending = true;
        }
    }
    void card(const double now) {
        const std::size_t prime = as_before ? 3 * audio::voice_frame : audio::VoicePlayout::stream_prime;
        std::size_t wanted = audio::voice_rate / 100;
        if (!playing && (queued() >= prime || (ending && queued() > 0))) playing = true;
        const bool begun = counted > 0;
        while (playing && wanted > 0 && !stream.empty()) {
            if (taken == 0 && !stream.front().second) {
                delay += now - said_from - stream.front().first * 0.02;
                ++counted;
            }
            const auto part = (std::min)(wanted, audio::voice_frame - taken);
            taken += part;
            wanted -= part;
            if (taken == audio::voice_frame) {
                taken = 0;
                stream.pop_front();
            }
        }
        if (wanted > 0) {
            playing = false;
            if (begun && !ending) dry_ms += 10;
        }
    }
    [[nodiscard]] double delay_ms() const { return counted > 0 ? delay / counted * 1000.0 : 0.0; }
};

server::ServerOptions options() {
    server::ServerOptions o;
    o.route_id = "testroute";
    o.description = u"TestRoute";
    o.consoles = true;
    o.protocol = 2;
    o.udp_positions = true;
    return o;
}

struct Result {
    Listener a, b;
    Client talker, client_a, client_b;
};

// One talk of `opus` from the client 1 to the clients 2 and 3.
Result talk(const std::vector<net::Bytes>& opus, Client talker, Client a, Client b, const bool selector = false) {
    auto network = straight_track();
    World world;
    server::GameServer game(world, options(), *network, nullptr);
    world.game = &game;
    game.tick(0.0);
    const bool a_before = !a.takes_repeats(), b_before = !b.takes_repeats();
    // 25 m apart and more: by the radio, not directly.
    world.join(1, selector ? "First" : "Talker", std::move(talker), 0.0f);
    world.join(2, "Second", std::move(a), 60.0f);
    world.join(3, "Third", std::move(b), 90.0f);
    if (selector) game.set_selector_hears([](const std::uint32_t) { return std::vector<std::uint32_t>{2, 3}; });
    Result out;
    out.a.id = 2;
    out.a.as_before = a_before;
    out.b.id = 3;
    out.b.as_before = b_before;
    // 2 s for the hellos, then the talk, then 3 s for its end.
    constexpr double from = 2.0;
    out.a.said_from = out.b.said_from = from;
    const double length = from + static_cast<double>(opus.size()) * 0.02;
    std::size_t next = 0;
    bool ended = false;
    double loop = 0.0;
    for (int ms = 1; ms <= static_cast<int>((length + 3.0) * 1000.0); ++ms) {
        const double t = ms / 1000.0;
        world.step(t);
        if (next < opus.size() && t >= from + static_cast<double>(next) * 0.02) {
            net::VoiceFrame f;
            f.sequence = static_cast<std::uint16_t>(next);
            f.selector = selector;
            f.opus = opus[next++];
            world.say(1, std::move(f));
        } else if (next == opus.size() && !ended && t >= length) {
            net::VoiceFrame f;
            f.sequence = static_cast<std::uint16_t>(next);
            f.selector = selector;
            f.last = ended = true;
            world.say(1, std::move(f));
        }
        if (t >= loop) {
            loop += 1.0 / 60.0;
            out.a.look(world, t);
            out.b.look(world, t);
        }
        if (ms % 10 == 0) {
            out.a.card(t);
            out.b.card(t);
        }
    }
    game.set_selector_hears({});
    out.talker = world.clients[1];
    out.client_a = world.clients[2];
    out.client_b = world.clients[3];
    return out;
}

bool each_once(const Listener& l) {
    for (const auto frame : l.heard)
        if (l.heard.count(frame) != 1) return false;
    return true;
}

Client old_one(Client c) {
    c.revision = net::v2::voice_repeats_revision - 1;
    return c;
}

// 60 s of a talk at 5, 10, 17 %: on the talker's way to the server, and on
// one listener's from it.
void losses(const std::vector<net::Bytes>& opus) {
    const auto all = static_cast<double>(opus.size());
    std::printf("%zu frames (%.0f s); lost on the way, heard as lost; delay: mouth to ear, 60 ms of it the way itself\n", opus.size(), all * 0.02);
    for (const double loss : {0.0, 0.02, 0.05, 0.10, 0.17}) {
        for (const bool up : {true, false}) {
            if (loss == 0.0 && !up) continue;
            Client talker, a, b;
            // Third's way is good but for the talker's.
            (up ? talker.up : a.down).loss = loss;
            const auto before = talk(opus, old_one(talker), old_one(a), old_one(b));
            const auto now = talk(opus, talker, a, b);
            std::printf("  %4.0f %% %s: before %5.1f %% lost, %3.0f ms, silence %4d ms; now %5.2f %% lost (%u back), %3.0f ms, silence %d ms, reserve %d ms\n", loss * 100.0,
                        up ? "to the server  " : "to the listener", before.a.lost / all * 100.0, before.a.delay_ms(), before.a.dry_ms, now.a.lost / all * 100.0,
                        now.a.restored, now.a.delay_ms(), now.a.dry_ms, now.a.playout->reserve_ms());
            const std::string what = std::to_string(static_cast<int>(loss * 100.0)) + (up ? " % to the server: " : " % to the listener: ");
            check(before.client_a.voice_tcp == 0 && now.client_a.voice_tcp == 0 && now.client_a.voice_udp > 0, what + "all of it by UDP");
            check(before.client_a.old_form > 0 && now.client_a.old_form == 0, what + "each peer his form");
            check(each_once(now.a) && each_once(now.b), what + "no frame twice");
            check(now.a.talks == 1 && now.b.talks == 1, what + "one talk");
            check(now.a.frames + now.a.lost >= opus.size() - 2 && now.a.frames + now.a.lost <= opus.size(), what + "every frame accounted for");
            check(before.a.lost >= all * loss * 0.7, what + "before: the losses heard");
            // Three in a row alone stay lost.
            check(now.a.lost <= all * loss * loss, what + "now: next to none");
            check(now.a.delay_ms() < 230.0, what + "within 0.23 s");
            if (!up) check(now.b.lost == 0 && now.b.restored == 0 && now.b.playout->reserve() == audio::VoicePlayout::least_reserve, what + "the other listener is not touched");
        }
    }
    {
        // Both ways at 17 %, and every tenth datagram 30 ms late.
        Client talker, a, b;
        talker.up.loss = a.down.loss = 0.17;
        talker.up.reorder = a.down.reorder = 0.1;
        const auto before = talk(opus, old_one(talker), old_one(a), old_one(b));
        const auto now = talk(opus, talker, a, b);
        std::printf("  17 %% both ways, every tenth 30 ms late: before %.1f %% lost, now %.2f %%, %.0f ms (was %.0f)\n", before.a.lost / all * 100.0, now.a.lost / all * 100.0,
                    now.a.delay_ms(), before.a.delay_ms());
        check(before.a.lost > all * 0.25 && now.a.lost < all * 0.05 && each_once(now.a), "both ways spoiled: most of it back, none twice");
    }
    {
        // Out of order alone.
        Client talker, a, b;
        talker.up.reorder = a.down.reorder = 0.1;
        const auto before = talk(opus, old_one(talker), old_one(a), old_one(b));
        const auto now = talk(opus, talker, a, b);
        std::printf("  every tenth 30 ms late, both ways: before %.1f %% lost, now %.2f %%, %.0f ms (was %.0f)\n", before.a.lost / all * 100.0, now.a.lost / all * 100.0,
                    now.a.delay_ms(), before.a.delay_ms());
        check(now.a.lost == 0 && each_once(now.a), "out of order: put in order, nothing lost");
    }
}

// The server's datagrams do not come to one listener, or no longer.
void one_way(const std::vector<net::Bytes>& opus) {
    Client talker, a, b;
    a.down.open = false;
    const auto before = talk(opus, old_one(talker), old_one(a), old_one(b));
    const auto now = talk(opus, talker, a, b);
    std::printf("  no way back from the server: before %u of %zu frames heard, now %u (by TCP), %.0f ms\n", before.a.frames, opus.size(), now.a.frames, now.a.delay_ms());
    check(before.a.frames == 0 && before.client_a.voice_tcp == 0, "one way: until now nothing was heard");
    check(now.a.frames == opus.size() && now.a.lost == 0 && now.client_a.voice_udp == 0 && now.client_a.voice_tcp > 0, "one way: the voice by TCP, all of it");
    check(now.b.frames == opus.size() && now.client_b.voice_tcp == 0, "one way: the other listener by UDP as he was");
    // His own voice: TCP too (nothing answers his hellos).
    Client mute;
    mute.down.open = false;
    const auto his = talk(opus, mute, {}, {});
    check(his.a.frames == opus.size() && his.talker.udp_up.empty(), "one way: his own talk by TCP");
}

// Old and new together: each hears the other in the form he knows.
void old_and_new(const std::vector<net::Bytes>& opus) {
    Client bad;
    bad.up.loss = 0.1;
    const auto from_new = talk(opus, bad, old_one({}), {});
    check(from_new.client_a.old_form > 0 && from_new.client_b.old_form == 0, "a new talker: the old listener gets the old form, the new one the new");
    check(from_new.a.lost < opus.size() / 50 && from_new.b.lost < opus.size() / 50, "a new talker's frames brought back by the server for both");
    Client bad_down;
    bad_down.down.loss = 0.1;
    const auto from_old = talk(opus, old_one({}), bad_down, old_one({}));
    check(from_old.a.lost < opus.size() / 50 && from_old.a.restored > 0, "an old talker: the server repeats him to the new listener");
    check(from_old.b.lost == 0 && from_old.b.frames == opus.size(), "... and to the old one as before");
}

// The consoles: the selector by UDP, nothing else of theirs.
void consoles(const std::vector<net::Bytes>& opus) {
    Client first, second, third;
    first.console = second.console = third.console = true;
    first.up.loss = second.down.loss = 0.1;
    const auto now = talk(opus, first, second, old_one(third), true);
    std::printf("  the selector, 10 %% both ways: %.2f %% lost, %u back, %.0f ms\n", now.a.lost / static_cast<double>(opus.size()) * 100.0, now.a.restored, now.a.delay_ms());
    check(now.talker.token != 0 && now.client_a.token != 0, "consoles are offered UDP");
    check(now.client_b.token == 0, "a console of an older openRTS is not");
    check(now.client_a.voice_udp > 0 && now.client_a.voice_tcp == 0 && now.client_b.voice_udp == 0 && now.client_b.voice_tcp > 0, "a console's voice by UDP, the older one's by TCP");
    check(now.client_a.by_udp == std::set<std::uint16_t>{P(Package::openrts_voice)} && now.talker.by_udp.empty(), "a console: the voice alone by UDP");
    check(now.a.lost < opus.size() / 30 && now.a.restored > opus.size() / 20 && each_once(now.a), "the selector's losses back");
    check(now.b.frames + now.b.lost >= opus.size() - 1 && now.client_b.old_form == now.client_b.voice_tcp, "the older console hears it as before");
}

// The datagram's size at 24 kbit/s, a nick of the longest and a place; at
// the frames' own bound the repeats give way.
void sizes(const std::vector<net::Bytes>& opus) {
    Client talker, a, b;
    const auto now = talk(opus, talker, a, b);
    std::size_t sum = 0, most = 0;
    for (const auto& o : opus) {
        sum += o.size();
        most = (std::max)(most, o.size());
    }
    std::printf("  Opus frames %.0f bytes, at most %zu; the server's datagram %.0f bytes, at most %zu (bound %zu)\n", static_cast<double>(sum) / static_cast<double>(opus.size()), most,
                static_cast<double>(now.client_a.bytes) / now.client_a.voice_udp, now.client_a.largest, net::datagram_largest);
    check(now.client_a.largest < net::datagram_largest / 2, "a datagram at 24 kbit/s is under half its bound");
    net::VoiceFrame f;
    f.sequence = 9;
    f.nick = std::u16string(15, u'Ж');
    f.place = net::VoicePlace{};
    f.opus.assign(net::voice_largest, 1);
    f.talk = std::uint8_t{3};
    f.repeats = {{2, net::Bytes(net::voice_largest, 2)}, {1, net::Bytes(net::voice_largest, 3)}};
    const auto body = net::encode_voice(f, net::datagram_body_largest);
    const auto back = net::decode_voice(body);
    check(body.size() <= net::datagram_body_largest && back && back->opus.size() == net::voice_largest, "the largest frame fits a datagram");
    check(back && back->repeats.size() == 1 && back->repeats[0].back == 1, "... with the nearer repeat alone");
}

// A second talk right after one whose end was lost altogether.
void talks_apart() {
    net::VoiceCollector in;
    const auto frame = [](const std::uint16_t sequence, const std::optional<std::uint8_t> number, const bool last = false) {
        net::VoiceFrame f;
        f.sequence = sequence;
        f.talk = number;
        f.last = last;
        if (!last) f.opus = {1, 2, 3};
        return f;
    };
    check(in.take(frame(40, 7), 0.0).at(0).begins && !in.take(frame(41, 7), 0.02).at(0).begins, "a talk begins once");
    check(in.take(frame(41, 7), 0.03).empty(), "a frame twice: once");
    check(in.take(frame(0, 8), 0.2).at(0).begins && in.take(frame(42, 7), 0.21).empty(), "the next number: a new talk, the old one's late frame dropped");
    check(in.take(frame(1, 8, true), 0.22).at(0).last && in.take(frame(1, 8, true), 0.23).empty(), "the end, said three times, once");
    check(in.take(frame(5, 8), 0.4).at(0).begins, "the same talk after an end (back within reach) goes on");
    // Without the numbers (an older openRTS).
    net::VoiceCollector old;
    check(old.take(frame(40, {}), 0.0).size() == 1 && old.take(frame(0, {}), 0.7).at(0).begins, "an older one's: from 0 after a silence, a new talk");
    check(old.take(frame(1, {}, true), 0.72).size() == 1 && old.take(frame(0, {}), 0.74).at(0).begins, "... and right after an end");
}

} // namespace

int main() {
    const auto minute = speech(3000, 1);
    const std::vector<net::Bytes> seconds(minute.begin(), minute.begin() + 500);
    talks_apart();
    losses(minute);
    one_way(seconds);
    old_and_new(seconds);
    consoles(seconds);
    sizes(seconds);
    if (failures != 0) {
        std::fprintf(stderr, "%d failed\n", failures);
        return 1;
    }
    std::printf("voice link: ok\n");
    return 0;
}

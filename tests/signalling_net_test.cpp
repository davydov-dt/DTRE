// A server's line and its consoles over a wire (signalling/sim/room.hpp,
// remote.hpp, signalling/wire.hpp), all in one process: the room that a
// server keeps, three consoles each behind a wire of this test's own that
// can lose, repeat, swap and spoil what the server sends.
//
// What is checked: the line comes as texts and builds the same
// infrastructure; the seats (one ДСП a station, one ДНЦ a section, the
// refusals with the holder's name); a station asked of a ДНЦ who is a person
// and accepted; a route set by a console and refused to another; a neighbour's
// consent given by a person; every console's mirror equal to the server's
// state after each tick, also after the wire's faults (the gap noticed, a
// snapshot asked for); what a person who leaves gives up; the trainer's menu
// and a recording asked of the server.

#include <openrts/signalling/canonical.hpp>
#include <openrts/signalling/sim/recording.hpp>
#include <openrts/signalling/sim/remote.hpp>
#include <openrts/signalling/sim/room.hpp>
#include <openrts/signalling/variants.hpp>
#include <openrts/signalling/wire.hpp>

#include <algorithm>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace {

using namespace openrts::signalling;
namespace sim = openrts::signalling::sim;

int failures = 0;

void check(const bool ok, const std::string& what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
        ++failures;
    }
}

// What goes between the room and one console.
struct Cable {
    std::deque<std::pair<std::uint32_t, std::string>> to_console;
    std::deque<std::pair<std::uint32_t, std::string>> to_server;
    bool up = true;
    // The wire's faults, each for the next `changes` the server sends
    // (swap: it comes after the one that follows it).
    int lose = 0, twice = 0, swap = 0, spoil = 0;
    std::optional<std::pair<std::uint32_t, std::string>> held;
    std::uint64_t bytes = 0, messages = 0;
    // The texts with a word of rules 7 (an aspect a program before them does not know: there such a
    // text does not read, and the console asks for the state again).
    std::uint64_t unknown = 0;
    std::uint64_t three = 0; // ... with the word of rules 18 (level 7)

    void from_server(const std::uint32_t type, std::string text) {
        bytes += text.size();
        ++messages;
        if (text.find("\"yellow_flashing\"") != std::string::npos || text.find("_white\"") != std::string::npos) ++unknown;
        if (text.find("\"three_yellow\"") != std::string::npos) ++three;
        if (type == static_cast<std::uint32_t>(wire::Type::changes)) {
            if (lose > 0) {
                --lose;
                return;
            }
            if (spoil > 0) {
                --spoil;
                text = text.substr(0, text.size() / 2);
            }
            if (twice > 0) {
                --twice;
                to_console.emplace_back(type, text);
            }
            if (swap > 0 && !held) {
                --swap;
                held.emplace(type, std::move(text));
                return;
            }
            to_console.emplace_back(type, std::move(text));
            if (held) {
                to_console.push_back(std::move(*held));
                held.reset();
            }
            return;
        }
        to_console.emplace_back(type, std::move(text));
    }
};

class TestWire final : public sim::Wire {
public:
    // The console's level: 1 is a program before rules 7, whose `join` says nothing of what it understands.
    explicit TestWire(Cable& cable, const int level = console_level) : cable_(cable), level_(level) {}
    [[nodiscard]] bool up() const override { return cable_.up; }
    void send(const wire::Type type, std::string text) override {
        if (level_ < console_level && type == wire::Type::join) text = level_ > 1 ? wire::join_text(level_) : std::string("{}");
        cable_.to_server.emplace_back(static_cast<std::uint32_t>(type), std::move(text));
    }
    [[nodiscard]] bool receive(std::uint32_t& type, std::string& text) override {
        if (cable_.to_console.empty()) return false;
        type = cable_.to_console.front().first;
        text = std::move(cable_.to_console.front().second);
        cable_.to_console.pop_front();
        return true;
    }

private:
    Cable& cable_;
    int level_ = console_level;
};

// A console as dispatch::Client keeps it (dispatch/src/client.cpp), without its windows.
struct Console {
    std::uint32_t user = 0;
    std::string name;
    Cable cable;
    std::unique_ptr<sim::RemoteLink> link;
    std::uint64_t serial = 0;
    Mirror mirror;
    std::vector<Reply> replies;
    std::vector<JournalEntry> journal;
    std::vector<VoiceState> voice;
    Clock clock;
    int resyncs = 0;
    int snapshots = 0;
    std::size_t asked = 0; // commands sent

    Console(const std::uint32_t u, std::string n, const int level = console_level) : user(u), name(std::move(n)) {
        link = std::make_unique<sim::RemoteLink>(std::make_unique<TestWire>(cable, level));
    }

    void pump() {
        link->pump();
        auto* session = link->session();
        if (link->serial() != serial) {
            serial = link->serial();
            mirror = {};
            if (session) mirror.infra = session->hello().infra;
        }
        if (!session) return;
        std::vector<Message> messages;
        session->poll(messages);
        bool resync = false;
        for (auto& message : messages) {
            if (auto* m = std::get_if<Snapshot>(&message)) {
                mirror.apply(*m);
                resync = false;
                ++snapshots;
            } else if (auto* c = std::get_if<Changes>(&message)) {
                if (!mirror.apply(*c)) resync = true;
            } else if (auto* d = std::get_if<Digest>(&message)) {
                if (!mirror.check(*d)) resync = true;
            } else if (auto* r = std::get_if<Reply>(&message)) {
                replies.push_back(std::move(*r));
            } else if (auto* j = std::get_if<JournalEntry>(&message)) {
                journal.push_back(std::move(*j));
            } else if (auto* k = std::get_if<Clock>(&message)) {
                clock = *k;
            } else if (auto* v = std::get_if<VoiceState>(&message)) {
                voice.push_back(std::move(*v));
            }
        }
        if (resync) {
            ++resyncs;
            session->resync();
        }
    }

    [[nodiscard]] const Reply* reply_to(const std::uint64_t id) const {
        for (const auto& r : replies)
            if (r.command == id) return &r;
        return nullptr;
    }
};

struct Rig {
    std::shared_ptr<const sim::Line> line;
    sim::Room room;
    std::vector<Console*> consoles;
    std::vector<std::string> log;

    explicit Rig(std::shared_ptr<const sim::Line> l, const sim::Room::Options& options = sim::Room::Options{true}) : line(l), room(std::move(l), options) {}

    [[nodiscard]] const Infrastructure& in() const { return *line->infra; }
    [[nodiscard]] const State& st() const { return room.simulator().world().state(); }

    void add(Console& c) {
        consoles.push_back(&c);
        room.enter(c.user, c.name);
    }

    // A console closed: the server sees its user gone.
    void drop(Console& c) {
        consoles.erase(std::remove(consoles.begin(), consoles.end(), &c), consoles.end());
        room.leave(c.user);
    }

    void exchange() {
        for (auto* c : consoles) {
            while (!c->cable.to_server.empty()) {
                auto [type, text] = std::move(c->cable.to_server.front());
                c->cable.to_server.pop_front();
                room.receive(c->user, type, text);
            }
        }
    }

    void deliver() {
        for (auto& o : room.take())
            for (auto* c : consoles)
                if (c->user == o.user) c->cable.from_server(static_cast<std::uint32_t>(o.type), std::move(o.text));
        for (auto& l : room.take_log()) log.push_back(std::move(l));
        for (auto* c : consoles) c->pump();
    }

    // One tick of the line with everything said before and after it carried.
    void run(const int ticks) {
        for (int i = 0; i < ticks; ++i) {
            exchange();
            room.step();
            deliver();
        }
    }

    // No tick: what was asked is answered (a seat, the line).
    void talk() {
        for (int i = 0; i < 3; ++i) {
            exchange();
            room.advance(0.0);
            deliver();
        }
    }

    [[nodiscard]] bool same(const Console& c) const {
        if (!c.mirror.valid) return false;
        State copy = c.mirror.state;
        copy.tick = st().tick; // the mirror's moves only with changes
        return copy == st();
    }

    [[nodiscard]] bool logged(const std::string& part) const {
        for (const auto& l : log)
            if (l.find(part) != std::string::npos) return true;
        return false;
    }
};

std::uint64_t ask(Console& c, CommandBody body, const std::string& reason = {}, const std::uint64_t confirm = 0) {
    ++c.asked;
    return c.link->session()->send(std::move(body), reason, confirm);
}

wire::SeatAsk dsp_at(const StationId station) {
    wire::SeatAsk a;
    a.role = Role::dsp;
    a.station = station;
    return a;
}

wire::SeatAsk dnc_of(std::vector<std::string> sections) {
    wire::SeatAsk a;
    a.role = Role::dnc;
    a.sections = std::move(sections);
    return a;
}

void test_wire_texts(const std::shared_ptr<const sim::Line>& line) {
    const auto& in = *line->infra;
    // Every message there and back.
    sim::Simulator simulator(line, line->scenario);
    for (int i = 0; i < 400; ++i) simulator.step();
    const auto there_and_back = [&](const Message& message, const char* what) {
        wire::Type type{};
        std::string text;
        check(wire::encode(message, in, type, text), std::string(what) + " has a text");
        Message back;
        const auto error = wire::decode(type, text, in, back);
        check(error.empty(), std::string(what) + " reads: " + error);
        return back;
    };
    {
        const auto back = there_and_back(Snapshot{simulator.world().state()}, "a snapshot");
        const auto* s = std::get_if<Snapshot>(&back);
        check(s && s->state == simulator.world().state(), "a snapshot comes back the same");
    }
    {
        Changes c;
        c.epoch = 0xfedcba9876543210ull;
        c.prev = 41;
        c.seq = 42;
        const auto& st = simulator.world().state();
        c.sections.emplace_back(static_cast<SectionId>(3), st.sections[3]);
        c.switches.emplace_back(static_cast<SwitchId>(1), st.switches[1]);
        c.signals.emplace_back(static_cast<SignalId>(2), st.signals[2]);
        c.stretches.emplace_back(std::pair{static_cast<StretchId>(1), std::uint8_t{1}}, st.stretches[1][1]);
        c.stations.emplace_back(static_cast<StationId>(1), st.stations[1]);
        c.routes = st.routes;
        c.ended = {static_cast<RouteInstanceId>(7), static_cast<RouteInstanceId>(9)};
        c.trains = st.trains;
        c.responsible.emplace();
        (*c.responsible)[{1, 2}] = 5;
        c.professional = true;
        const auto back = there_and_back(c, "the changes");
        const auto* b = std::get_if<Changes>(&back);
        check(b && b->epoch == c.epoch && b->prev == 41 && b->seq == 42 && b->sections == c.sections && b->switches == c.switches && b->signals == c.signals &&
                  b->stretches == c.stretches && b->stations == c.stations && b->routes == c.routes && b->ended == c.ended && b->trains == c.trains &&
                  b->responsible == c.responsible && b->professional == c.professional,
              "the changes come back the same");
        check(!st.routes.empty() && !st.trains.empty(), "the line has routes and trains to send by then");
    }
    {
        Reply r;
        r.command = 12;
        r.actor = Actor{7, 3, Role::dnc, {static_cast<StationId>(1), static_cast<StationId>(0)}};
        r.outcome = Outcome::needs_confirmation;
        r.confirm_token = 0xffff000011112222ull;
        r.instance = static_cast<RouteInstanceId>(4);
        Reason why;
        why.code = ReasonCode::stretch_direction;
        why.subject = ref(static_cast<SectionId>(2));
        why.waits = true;
        r.reasons.push_back(why);
        const auto back = there_and_back(r, "a reply");
        const auto* b = std::get_if<Reply>(&back);
        check(b && b->command == 12 && b->actor == r.actor && b->outcome == r.outcome && b->confirm_token == r.confirm_token && b->instance == r.instance &&
                  b->reasons == r.reasons,
              "a reply comes back the same");
    }
    {
        VoiceState v;
        v.available = true;
        v.channel.exists = true;
        v.channel.dnc = VoiceParty{StationId::none, 5, "ДНЦ Петров", false};
        v.channel.members.push_back(VoiceParty{static_cast<StationId>(1), 6, "Иванов", false});
        v.channel.ringing.push_back(static_cast<StationId>(2));
        VoiceNeighbour n;
        n.station = static_cast<StationId>(2);
        n.call = CallState::ringing;
        n.incoming = true;
        v.neighbours.push_back(n);
        const auto back = there_and_back(v, "the selector's state");
        const auto* b = std::get_if<VoiceState>(&back);
        check(b && *b == v, "the selector's state comes back the same");
    }
    {
        Document d;
        d.id = 3;
        d.form = "ДУ-61";
        d.title = "Предупреждение";
        d.fields = {{"км", "12"}, {"скорость", "25"}};
        d.text = "Следовать с особой бдительностью";
        d.train_number = "301";
        d.status = DocumentStatus::delivered;
        d.sent_at = 100;
        d.delivered_at = 120;
        const auto back = there_and_back(d, "a document");
        const auto* b = std::get_if<Document>(&back);
        check(b && b->id == 3 && b->form == d.form && b->fields == d.fields && b->text == d.text && b->status == d.status && b->delivered_at == 120,
              "a document comes back the same");
    }
    {
        JournalEntry e{55, JournalKind::refusal, static_cast<StationId>(1), Role::dsp, 4, "Маршрут не задан"};
        const auto back = there_and_back(e, "a journal line");
        const auto* b = std::get_if<JournalEntry>(&back);
        check(b && b->tick == 55 && b->kind == e.kind && b->station == e.station && b->role == e.role && b->user == 4 && b->text == e.text,
              "a journal line comes back the same");
        GraphEvent g;
        g.kind = GraphEvent::Kind::arrived;
        g.tick = 900;
        g.train = static_cast<TrainId>(3);
        g.number = "302";
        g.dir = -1;
        g.station = static_cast<StationId>(1);
        g.track = "II";
        g.at_mm = 7'400'000;
        const auto gb = there_and_back(g, "a graph event");
        const auto* gp = std::get_if<GraphEvent>(&gb);
        check(gp && gp->kind == g.kind && gp->tick == 900 && gp->train == g.train && gp->dir == -1 && gp->station == g.station && gp->track == "II" &&
                  gp->at_mm == g.at_mm,
              "a graph event comes back the same");
    }
    // A console's asks.
    {
        wire::CommandAsk a;
        a.id = 77;
        SetRoute route;
        route.start = in.signal("Берёзово:Н");
        route.end.section = in.section("Берёзово:IП");
        a.body = route;
        a.reason = "проверка";
        a.confirm = 0x1234567890abcdefull;
        a.seen = 314;
        wire::Type type{};
        std::string text;
        wire::encode(wire::Ask{a}, in, type, text);
        wire::Ask back;
        const auto error = wire::decode(type, text, in, back);
        const auto* b = std::get_if<wire::CommandAsk>(&back);
        const auto* r = b ? std::get_if<SetRoute>(&b->body) : nullptr;
        check(error.empty() && b && b->id == 77 && b->reason == a.reason && b->confirm == a.confirm && b->seen == 314 && r && r->start == route.start &&
                  r->end.section == route.end.section,
              "a command asked comes back the same: " + error);
        check(type == wire::Type::command && wire::type_name(static_cast<std::uint32_t>(type)) == "sig_command", "its type is the command's");
    }
    // The clock: where it starts goes only when it is another, and an older server's says nothing of it.
    {
        const auto back = there_and_back(Clock{42, 60, false, 66600}, "the clock");
        const auto* clock = std::get_if<Clock>(&back);
        check(clock && clock->tick == 42 && clock->speed == 60 && !clock->paused && clock->start_s == 66600, "the clock comes back the same");
        wire::Type type{};
        std::string text;
        check(wire::encode(Clock{42, 1, false}, in, type, text) && text.find("start") == std::string::npos, "its start is not written while it stays: " + text);
        Message read;
        check(wire::decode(type, text, in, read).empty() && std::get<Clock>(read).start_s == -1, "and reads as told nothing of");
    }
    // A text that is not one: an error, in words.
    {
        Message m;
        check(!wire::decode(wire::Type::changes, "{epoch: \"12\", prev: 1, seq: 2, sections: {\"нет такой\": {}}}", in, m).empty(),
              "changes of an object the line has not: an error");
        check(!wire::decode(wire::Type::snapshot, "not json", in, m).empty(), "a broken text: an error");
    }
    // The line's trains: what each is made of comes after the nine values an older console reads, and
    // an older server's rows (nine values) are read with nothing known of it.
    {
        sim::LineTrain t;
        t.id = 7;
        t.number = "2402";
        t.kind = 1;
        t.who = sim::LineTrain::Who::player;
        t.driver = "Иванов";
        t.state = sim::LineTrain::State::runs;
        t.section = static_cast<SectionId>(0);
        t.dir = -1;
        t.speed_kmh = 62;
        t.length_m = 868;
        t.mass_t = 5230;
        t.axles = 236;
        t.cars = 59;
        t.engines = 2;
        t.loco = "ВЛ80С-606";
        t.works = {{.action = 1, .name = "Карьер «Южный»", .tracks = "3–4", .cars = 57}, {.action = 0, .cars = 2, .by_hand = true}};
        t.at_mm = -1250300;
        const std::string text = sim::trains_text({t}, in);
        std::vector<sim::LineTrain> back;
        check(sim::trains_from(text, in, back).empty() && back.size() == 1 && back[0] == t, "the line's trains: what a train is made of there and back");
        auto nowhere = t;
        nowhere.works.clear();
        check(sim::trains_from(sim::trains_text({nowhere, t}, in), in, back).empty() && back.size() == 2 && back[0] == nowhere && back[1] == t,
              "its place along the line comes after where its cars go, those going nowhere too");
        nowhere.at_mm.reset();
        check(sim::trains_from(sim::trains_text({nowhere}, in), in, back).empty() && back.size() == 1 && back[0] == nowhere, "no place known: none told");
        const std::string old = "{trains: [[7, \"2402\", 1, 1, \"Иванов\", 0, \"" + in.sections[0].key + "\", -1, 62]]}";
        check(sim::trains_from(old, in, back).empty() && back.size() == 1, "an older server's row is read");
        if (back.size() == 1)
            check(back[0].number == "2402" && back[0].speed_kmh == 62 && back[0].length_m == 0 && back[0].mass_t == 0 && back[0].axles == 0 && back[0].cars == 0 &&
                      back[0].loco.empty(),
                  "with nothing known of what the train is made of");
        check(back.empty() || (back[0].works.empty() && !back[0].at_mm), "nor where its cars go, nor where it is along the line");
        // Those destinations asked and ordered from a console, and the server's answer.
        sim::DestinationAsk ask{.train = 7, .what = sim::DestinationAsk::What::send, .place = "Карьер п.3 (погр. \"щебня\")", .action = 1};
        sim::DestinationAsk asked;
        check(sim::destination_ask_from(sim::destination_ask_text(ask), asked).empty() && asked.train == 7 && asked.what == ask.what && asked.place == ask.place &&
                  asked.action == 1,
              "a destination ordered: there and back");
        for (const auto what : {sim::DestinationAsk::What::places, sim::DestinationAsk::What::nowhere, sim::DestinationAsk::What::by_itself})
            check(sim::destination_ask_from(sim::destination_ask_text({.train = 9, .what = what}), asked).empty() && asked.train == 9 && asked.what == what, "asked otherwise");
        check(!sim::destination_ask_from("{train: 7, what: \"send\", place: \"x\", action: 9}", asked).empty() && !sim::destination_ask_from("{", asked).empty(),
              "what is not one: an error");
        sim::DestinationOffer offer{.train = 7, .places = {{.key = "к1", .name = "Карьер", .tracks = "3", .purpose = "погр. щебня", .action = 1, .km = 12.5, .cars = 57, .going = 4},
                                                          {.key = "к2", .name = "Завод", .action = 2, .other_cargo = true}},
                                    .error = "нет"};
        sim::DestinationOffer got;
        check(sim::destination_offer_from(sim::destination_offer_text(offer), got).empty() && got.train == 7 && got.error == "нет" && got.places.size() == 2, "the answer: there and back");
        if (got.places.size() == 2)
            check(got.places[0].key == "к1" && got.places[0].name == "Карьер" && got.places[0].tracks == "3" && got.places[0].purpose == "погр. щебня" &&
                      got.places[0].action == 1 && got.places[0].km == 12.5 && got.places[0].cars == 57 && got.places[0].going == 4 && !got.places[0].other_cargo &&
                      got.places[1].other_cargo && got.places[1].action == 2 && got.places[1].tracks.empty(),
                  "with each place's figures");
        // The trainer's: a train's length, and none from an older server.
        sim::TrainerState state = sim::trainer_state(simulator);
        check(!state.trains.empty() && state.trains[0].length_m > 0, "the trainer tells each train's length");
        sim::TrainerState read;
        check(sim::trainer_from(sim::trainer_text(state, in), in, read).empty() && read.trains == state.trains, "and it comes there and back");
    }
}

void test_room(const std::shared_ptr<const sim::Line>& line) {
    Rig rig(line);
    const auto& in = rig.in();
    const auto berezovo = in.station("Берёзово");
    const auto lipovaya = in.station("Липовая");
    Console a(11, "Иванов"), b(12, "Петров"), c(13, "Сидоров"), d(14, "Кузнецов");
    rig.add(a);
    rig.add(b);
    rig.add(c);
    rig.add(d);
    rig.talk();
    // The line as texts builds the same infrastructure.
    for (auto* console : rig.consoles) {
        check(console->link->error().empty(), console->name + ": the line is taken: " + console->link->error());
        check(console->link->line() && console->link->line()->infra->hash == in.hash, console->name + ": the same infrastructure");
        check(console->link->me() == console->user && console->link->my_name() == console->name, console->name + ": told who he is");
        check(console->link->people().size() == 4, console->name + ": sees four people on the line");
        check(console->link->trainer_open(), console->name + ": the trainer's menu is open");
    }
    check(line->sections.size() == 1 && line->sections[0].name == line->name && line->sections[0].stations.size() == in.stations.size(),
          "a line without sections is one section of its name");
    check(rig.st().stations[ix(berezovo)].control == Control::dsp && rig.st().stations[ix(berezovo)].user >= sim::dsp_bot_user,
          "the scenario's own station is a bot's on a server");

    // The seats.
    a.link->ask_seat(dsp_at(berezovo));
    rig.talk();
    check(a.link->session() != nullptr && a.link->seat_refusal().empty(), "Иванов sits as the ДСП of Берёзово");
    check(a.link->session() && a.link->session()->hello().you.user == 11 && a.link->session()->hello().station == berezovo &&
              a.link->session()->hello().your_name == "Иванов",
          "his hello names him and his station");
    b.link->ask_seat(dsp_at(berezovo));
    rig.talk();
    check(b.link->session() == nullptr && b.link->seat_refusal().find("Иванов") != std::string::npos, "Петров is refused Берёзово, with the holder's name: " + b.link->seat_refusal());
    b.link->ask_seat(dsp_at(lipovaya));
    c.link->ask_seat(dnc_of({line->name}));
    rig.talk();
    check(b.link->session() != nullptr, "Петров sits as the ДСП of Липовая");
    check(c.link->session() != nullptr && c.link->session()->hello().you.role == Role::dnc, "Сидоров sits as the ДНЦ of the section");
    d.link->ask_seat(dnc_of({line->name}));
    rig.talk();
    check(d.link->session() == nullptr && d.link->seat_refusal().find("Сидоров") != std::string::npos, "Кузнецов is refused the section, with its ДНЦ's name: " + d.link->seat_refusal());
    d.link->ask_seat(dnc_of({"нет такого"}));
    rig.talk();
    check(!d.link->seat_refusal().empty(), "a section the line has not is refused");
    rig.run(3);
    check(std::all_of(rig.st().stations.begin(), rig.st().stations.end(), [](const StationState& s) { return s.dnc; }),
          "a person is the ДНЦ: he answers for every station of the line");
    check(rig.st().stations[ix(berezovo)].control == Control::nobody, "the bot has left Берёзово to the person who sat there");
    {
        const auto& people = a.link->people();
        int seated = 0;
        for (const auto& p : people) seated += p.seated ? 1 : 0;
        bool dnc_named = false;
        for (const auto& p : people) dnc_named = dnc_named || (p.user == 13 && p.role == Role::dnc && p.sections == std::vector<std::string>{line->name});
        check(seated == 3 && dnc_named, "everyone sees who sits where");
    }
    for (auto* console : {&a, &b, &c}) check(rig.same(*console), console->name + ": the mirror is the server's state");

    // A station asked of a ДНЦ who is a person.
    auto id = ask(a, RequestControl{berezovo, true});
    rig.run(2);
    check(a.reply_to(id) && a.reply_to(id)->outcome == Outcome::done, "the request is taken, the reply carries the console's own number");
    check(rig.st().stations[ix(berezovo)].request_user == 11 && !rig.st().stations[ix(berezovo)].directive, "the request waits for the ДНЦ, no server's directive");
    check(c.mirror.state.stations[ix(berezovo)].request_user == 11, "the ДНЦ sees the request");
    id = ask(c, Handover{berezovo, 11, Role::dsp});
    rig.run(2);
    check(c.reply_to(id) && c.reply_to(id)->outcome == Outcome::done, "the ДНЦ gives the directive");
    check(a.mirror.state.stations[ix(berezovo)].directive, "the ДСП sees the directive");
    id = ask(a, AcceptControl{berezovo, true});
    rig.run(2);
    check(rig.st().stations[ix(berezovo)].control == Control::dsp && rig.st().stations[ix(berezovo)].user == 11, "«Принять»: Берёзово is Иванов's");
    // The same for Липовая.
    ask(b, RequestControl{lipovaya, true});
    rig.run(2);
    ask(c, Handover{lipovaya, 12, Role::dsp});
    rig.run(2);
    ask(b, AcceptControl{lipovaya, true});
    rig.run(2);
    check(rig.st().stations[ix(lipovaya)].control == Control::dsp && rig.st().stations[ix(lipovaya)].user == 12, "Липовая is Петров's");

    // A route by its ДСП; another's console is refused. The automation's own
    // through route from Н is taken off first (4 s: nothing on the approach).
    SetRoute route;
    route.start = in.signal("Берёзово:Н");
    route.end.section = in.section("Берёзово:3П");
    if (const auto* standing = rig.st().from_signal(in, route.start)) {
        id = ask(a, CancelRoute{standing->id});
        rig.run(60);
        check(a.reply_to(id) && a.reply_to(id)->outcome == Outcome::done && rig.st().from_signal(in, route.start) == nullptr,
              "the automation's route from Н is cancelled by the station's ДСП");
    }
    const auto foreign = ask(b, route);
    id = ask(a, route);
    rig.run(3);
    check(b.reply_to(foreign) && b.reply_to(foreign)->outcome == Outcome::refused, "Петров cannot set a route of Берёзово");
    check(a.reply_to(id) && (a.reply_to(id)->outcome == Outcome::done || a.reply_to(id)->outcome == Outcome::queued),
          "Иванов sets Н — 3П: " + (a.reply_to(id) ? describe(a.reply_to(id)->reasons, in, &rig.st()) : std::string("no reply")));
    for (auto* console : {&a, &b, &c})
        check(console->replies.size() == console->asked, console->name + ": a reply for each command asked and no other's");
    rig.run(40);
    const auto* inst = rig.st().from_signal(in, route.start);
    check(inst != nullptr, "the route stands on the server");
    check(b.mirror.state.from_signal(in, route.start) != nullptr && c.mirror.state.from_signal(in, route.start) != nullptr, "the others see it");
    for (auto* console : {&a, &b, &c}) check(rig.same(*console), console->name + ": the mirror is the server's state after the route");

    // A neighbour's consent by a person.
    const auto stretch = in.stretch("Берёзово — Липовая");
    std::uint8_t track = 0;
    for (std::size_t i = 0; i < in.at(stretch).tracks.size(); ++i)
        if (in.at(stretch).tracks[i].name == "II") track = static_cast<std::uint8_t>(i);
    id = ask(a, ChangeDirection{stretch, track});
    rig.run(20);
    check(rig.st().stretches[ix(stretch)][track].asked != 0 && rig.st().stretches[ix(stretch)][track].changing_until == 0,
          "the change waits for Липовая's consent: a person holds it");
    check(b.mirror.state.stretches[ix(stretch)][track].asked != 0, "Петров sees the ask");
    id = ask(b, GiveConsent{stretch, track, true});
    rig.run(3);
    check(b.reply_to(id) && b.reply_to(id)->outcome == Outcome::done && rig.st().stretches[ix(stretch)][track].changing_until != 0, "the consent given: the lamps flash");
    rig.run(80);
    check(rig.st().stretches[ix(stretch)][track].dir == +1, "the direction is changed");

    // The wire's faults: every time the mirror comes back to the server's state.
    const auto faulty = [&](const char* what, int Cable::* fault) {
        const int before = a.snapshots;
        a.cable.*fault = 1;
        // Something has to change for the fault to bite: a fault of the trainer's.
        sim::SimAction action;
        action.kind = sim::SimAction::Kind::false_occupancy;
        action.object = "Берёзово:4П";
        action.on = !rig.room.simulator().false_occupancy(in.section("Берёзово:4П"));
        b.link->act(action);
        rig.run(80);
        check(a.snapshots > before, std::string(what) + ": the gap is noticed, a snapshot asked for and taken");
        check(rig.same(a), std::string(what) + ": the mirror is the server's state again");
        check(rig.same(b) && rig.same(c), std::string(what) + ": the other consoles never left it");
    };
    faulty("changes lost", &Cable::lose);
    faulty("changes come twice", &Cable::twice);
    faulty("changes spoiled", &Cable::spoil);
    check(a.link->counts().broken >= 1, "a text that did not read is counted");
    {
        // Swapped: two changes are needed one after another.
        const int before = a.resyncs;
        a.cable.swap = 1;
        sim::SimAction action;
        action.kind = sim::SimAction::Kind::false_occupancy;
        action.object = "Берёзово:6П";
        action.on = true;
        b.link->act(action);
        rig.run(2);
        action.on = false;
        b.link->act(action);
        rig.run(80);
        check(a.resyncs > before && rig.same(a), "changes swapped: noticed and mended");
    }
    {
        // A state gone wrong with no gap in the numbers: the digest finds it.
        const int before = a.resyncs;
        a.mirror.state.responsible[{static_cast<std::uint16_t>(ix(berezovo)), std::uint8_t{0}}] += 7; // a counter: nothing writes it meanwhile
        check(!rig.same(a), "the mirror is spoiled by hand");
        rig.run(60);
        check(a.resyncs > before && a.mirror.mismatches >= 1 && rig.same(a), "a digest that does not match: a snapshot asked for");
    }
    check(rig.logged("Иванов"), "the room's journal names the people");

    // The trainer's menu.
    {
        check(a.link->trainer().has_false_occupancy(in.section("Берёзово:4П")) == rig.room.simulator().false_occupancy(in.section("Берёзово:4П")),
              "the consoles see the trainer's faults");
        sim::SimAction link;
        link.kind = sim::SimAction::Kind::link;
        link.on = false;
        const auto lines = rig.log.size();
        a.link->act(link);
        rig.run(2);
        check(rig.room.simulator().link_up() && rig.log.size() > lines, "the link's fault is not a server's line's: left, with a line in the journal");
        sim::SimAction take;
        take.kind = sim::SimAction::Kind::set_control;
        take.object = "Липовая";
        take.control = Control::nobody;
        a.link->act(take);
        rig.run(3);
        check(rig.st().stations[ix(lipovaya)].control == Control::dsp && rig.st().stations[ix(lipovaya)].user == 12,
              "a person's station is not taken by the trainer's menu");
        a.link->set_clock(wire::ClockAsk{5, true, 0});
        rig.talk();
        check(rig.room.paused() && rig.room.speed() == 5, "the time is set from a console");
        const auto tick = rig.st().tick;
        rig.room.advance(0.4);
        check(rig.st().tick == tick, "paused: the time stands");
        a.link->set_clock(wire::ClockAsk{5, true, 3});
        rig.talk();
        check(rig.st().tick == tick + 3, "three steps asked, three made");
        a.link->set_clock(wire::ClockAsk{2, false, 0});
        rig.talk();
        rig.room.advance(0.5);
        check(rig.st().tick == tick + 3 + 10, "×2: half a second is ten ticks");
        rig.deliver();
        check(a.clock.speed == 2 && !a.clock.paused && a.clock.tick == rig.st().tick, "the consoles are told the clock");
        a.link->set_clock(wire::ClockAsk{1, false, 0});
        rig.talk();
        check(!a.link->trainer().trains.empty(), "the trainer's trains are told");
        // The clock moved by the host (a real line's: the server's game time was set): every seat's follows,
        // the ticks run on.
        const auto start_s = rig.room.simulator().start_s();
        const auto shown = [](const Console& console) { return clock_text(console.clock.tick, console.link->session()->hello().start_s); };
        check(a.link->session()->hello().start_s == start_s, "the clock starts as the seat was told");
        rig.room.simulator().set_start_s(start_s + 7200);
        rig.run(1);
        check(a.link->session()->hello().start_s == start_s + 7200 && b.link->session()->hello().start_s == start_s + 7200 &&
                  shown(a) == clock_text(rig.st().tick, start_s + 7200) && shown(b) == shown(a),
              "the clock set two hours on: the consoles show it (" + shown(a) + ")");
        const auto bytes = b.cable.bytes;
        rig.run(1);
        check(b.cable.bytes > bytes && b.clock.start_s == -1 && b.link->session()->hello().start_s == start_s + 7200, "told once, it stays");
        rig.room.simulator().set_start_s(start_s);
        rig.run(1);
        check(a.link->session()->hello().start_s == start_s && shown(b) == clock_text(rig.st().tick, start_s), "and set back");
    }
    // A recording asked of the server reads here and plays to the same state.
    {
        a.link->save(sim::SaveAsk{false, "сеть"});
        rig.talk();
        const auto saved = a.link->take_saved();
        check(saved.has_value() && !saved->snapshot && !saved->text.empty(), "the recording has come");
        if (saved) {
            auto read = sim::read_recording(saved->text, *line);
            check(read.ok(), "it reads: " + read.error);
            if (read.ok()) {
                check(read.recording->title == "сеть" && !read.recording->inputs.empty(), "with its title and inputs");
                const auto played = sim::replay(*read.recording, line);
                check(played.ok() && played.matches, "played again it ends in the recorded state: " + played.error);
            }
        }
    }

    // A person who leaves: his station is the automation's, his seat free.
    rig.room.leave(11);
    rig.consoles.erase(rig.consoles.begin());
    rig.run(3);
    check(rig.st().stations[ix(berezovo)].control == Control::nobody, "Иванов has left: Берёзово is nobody's");
    check(b.link->people().size() == 3, "the others see that he is gone");
    d.link->ask_seat(dsp_at(berezovo));
    rig.talk();
    check(d.link->session() != nullptr, "Кузнецов takes the free seat");
    // The ДНЦ gives his seat up: no ДНЦ on the line, the server gives the directives.
    wire::SeatAsk leave;
    leave.leave = true;
    c.link->ask_seat(leave);
    rig.run(3);
    check(c.link->session() == nullptr && c.link->seat_refusal().empty(), "Сидоров has no seat now");
    check(std::none_of(rig.st().stations.begin(), rig.st().stations.end(), [](const StationState& s) { return s.dnc; }),
          "no person is the ДНЦ: the line has none");
    id = ask(d, RequestControl{berezovo, true});
    rig.run(2);
    check(rig.st().stations[ix(berezovo)].directive && rig.st().stations[ix(berezovo)].directive_by_server, "the server gives the directive itself");
    check(rig.same(b) && rig.same(d), "the mirrors are the server's state at the end");

    // The scenario anew: everyone seated again, on a new world.
    const auto epoch = rig.st().epoch;
    rig.room.restart();
    rig.run(3);
    check(rig.st().tick <= 4 && b.link->session() != nullptr && rig.same(b) && rig.same(d), "the scenario started anew: the consoles follow");
    (void)epoch;

    // What a console costs on the wire, for the record.
    const auto before = b.cable.bytes;
    rig.run(600);
    std::printf("a ДСП's console, 60 s of the line: %llu bytes of texts, %.1f kB/s\n", static_cast<unsigned long long>(b.cable.bytes - before),
                static_cast<double>(b.cable.bytes - before) / 60.0 / 1000.0);
    check(rig.same(b) && rig.same(d), "a minute later the mirrors are the server's state");
}

// A line of two sections: a ДНЦ each, or one person both.
void test_sections(const std::shared_ptr<const sim::Line>& one) {
    sim::LineFiles files = *one->files;
    for (auto& [name, text] : files.texts)
        if (name == files.main) {
            const auto at = text.rfind('}');
            text.insert(at, "  sections: [{name: \"Западный\", stations: [\"Сосновка\", \"Берёзово\"]}, {name: \"Восточный\", stations: [\"Липовая\", \"Кедровая\"]}],\n");
        }
    auto loaded = sim::load_line(std::move(files));
    check(loaded.ok(), "a line with two sections reads: " + loaded.error);
    if (!loaded.ok()) return;
    const auto& line = loaded.line;
    check(line->sections.size() == 2 && line->section_of(line->infra->station("Липовая")) == 1 && line->infra->hash == one->infra->hash,
          "two sections, the same infrastructure");
    Rig rig(line);
    Console a(21, "Первый"), b(22, "Второй"), c(23, "Третий");
    rig.add(a);
    rig.add(b);
    rig.add(c);
    rig.talk();
    a.link->ask_seat(dnc_of({"Западный"}));
    b.link->ask_seat(dnc_of({"Восточный"}));
    rig.talk();
    check(a.link->session() && b.link->session(), "a ДНЦ for each section");
    c.link->ask_seat(dnc_of({"Западный", "Восточный"}));
    rig.talk();
    check(!c.link->session() && !c.link->seat_refusal().empty(), "both are taken: the third is refused");

    // A ДНЦ's powers are his sections'.
    const auto& in = *line->infra;
    const auto sosnovka = in.station("Сосновка"), berezovo = in.station("Берёзово"); // the western section's
    const auto lipovaya = in.station("Липовая"), kedrovaya = in.station("Кедровая"); // the eastern section's
    const auto station = [&](const StationId id) -> const StationState& { return rig.st().stations[ix(id)]; };
    const auto all_answered = [&] { return std::all_of(rig.st().stations.begin(), rig.st().stations.end(), [](const StationState& s) { return s.dnc; }); };
    const auto refused_as = [&](const Console& console, const std::uint64_t id, const ReasonCode code) {
        const auto* r = console.reply_to(id);
        return r && r->outcome == Outcome::refused && !r->reasons.empty() && r->reasons.front().code == code;
    };
    Console d(24, "Четвёртый"), e(25, "Пятый"), f(26, "Шестой");
    rig.add(d);
    rig.add(e);
    rig.add(f);
    rig.talk();
    d.link->ask_seat(dsp_at(berezovo));
    e.link->ask_seat(dsp_at(lipovaya));
    rig.talk();
    rig.run(3);
    check(a.link->session()->hello().you.districts == line->sections[0].stations && b.link->session()->hello().you.districts == line->sections[1].stations,
          "a ДНЦ's seat answers for the stations of his section");
    check(d.link->session() && d.link->session()->hello().you.districts == std::vector<StationId>{berezovo}, "a ДСП's seat answers for his station");
    check(all_answered(), "each section has its ДНЦ: one answers for every station");

    ask(d, RequestControl{berezovo, true});
    ask(e, RequestControl{lipovaya, true});
    rig.run(2);
    check(station(berezovo).request_user == 24 && station(lipovaya).request_user == 25 && !station(berezovo).directive && !station(lipovaya).directive,
          "both requests wait for their sections' ДНЦ");
    auto id = ask(a, Handover{lipovaya, 25, Role::dsp});
    rig.run(2);
    check(refused_as(a, id, ReasonCode::not_your_section) && !station(lipovaya).directive,
          "the ДНЦ of one section gives no directive for a station of another");
    id = ask(a, RequestControl{lipovaya, false});
    rig.run(2);
    check(refused_as(a, id, ReasonCode::not_your_section) && station(lipovaya).request_user == 25, "nor declines a request there");
    id = ask(a, Handover{berezovo, 24, Role::dsp});
    rig.run(2);
    check(a.reply_to(id) && a.reply_to(id)->outcome == Outcome::done && station(berezovo).directive && station(berezovo).directive_user == 24,
          "he gives it for a station of his own");
    ask(d, AcceptControl{berezovo, true});
    id = ask(b, Handover{lipovaya, 25, Role::dsp});
    rig.run(2);
    ask(e, AcceptControl{lipovaya, true});
    rig.run(2);
    check(b.reply_to(id) && b.reply_to(id)->outcome == Outcome::done && station(lipovaya).control == Control::dsp && station(lipovaya).user == 25 &&
              station(berezovo).control == Control::dsp && station(berezovo).user == 24,
          "the other ДНЦ gives his own: both stations are their ДСП's");
    id = ask(a, Handover{lipovaya, 0, Role::dnc});
    rig.run(2);
    check(refused_as(a, id, ReasonCode::not_your_section) && !station(lipovaya).directive, "nor calls another section's station back to central control");
    id = ask(d, RequestControl{kedrovaya, true});
    rig.run(2);
    check(refused_as(d, id, ReasonCode::not_your_station) && station(kedrovaya).request_user == 0, "a ДСП's seat asks for his own station only");

    // Central control goes by sections too.
    id = ask(a, Handover{sosnovka, 0, Role::dnc});
    rig.run(2);
    check(station(sosnovka).control == Control::dc, "the western ДНЦ takes Сосновка under central control");
    RouteInstanceId standing = RouteInstanceId::none;
    for (const auto& r : rig.st().routes)
        if (in.at(r.route).station == sosnovka) standing = r.id;
    check(standing != RouteInstanceId::none, "the automation left a route standing at Сосновка");
    if (standing != RouteInstanceId::none) {
        const auto foreign = ask(b, CancelRoute{standing});
        id = ask(a, CancelRoute{standing});
        rig.run(2);
        check(refused_as(b, foreign, ReasonCode::not_your_section), "the eastern ДНЦ commands no station of the western section");
        check(a.reply_to(id) && a.reply_to(id)->outcome != Outcome::refused,
              "its own ДНЦ does: " + (a.reply_to(id) ? describe(a.reply_to(id)->reasons, in, &rig.st()) : std::string("no reply")));
    }
    for (auto* console : {&a, &b, &d, &e}) check(rig.same(*console), console->name + ": the mirror is the server's state");

    // A section whose ДНЦ has left: nobody answers for its stations, the server does.
    wire::SeatAsk leave;
    leave.leave = true;
    b.link->ask_seat(leave);
    rig.talk();
    rig.run(2);
    check(!station(lipovaya).dnc && !station(kedrovaya).dnc && station(sosnovka).dnc && station(berezovo).dnc,
          "the eastern ДНЦ has left: nobody answers for his stations, the western ones have theirs");
    f.link->ask_seat(dsp_at(kedrovaya));
    rig.talk();
    id = ask(f, RequestControl{kedrovaya, true});
    rig.run(2);
    check(station(kedrovaya).directive && station(kedrovaya).directive_by_server && station(kedrovaya).directive_user == 26,
          "a request in a section without a ДНЦ: the server's own directive at once, though the line has a ДНЦ");
    ask(f, AcceptControl{kedrovaya, true});
    rig.run(2);
    check(station(kedrovaya).control == Control::dsp && station(kedrovaya).user == 26, "«Принять»: Кедровая is its ДСП's");
    check(rig.same(a) && rig.same(f), "the mirrors carry who answers for which station");

    // One person on both sections may do in both.
    a.link->ask_seat(dnc_of({"Западный", "Восточный"}));
    rig.talk();
    rig.run(2);
    check(a.link->session() && a.link->seat().sections.size() == 2, "one person holds both sections");
    check(a.link->session() && a.link->session()->hello().you.districts.size() == in.stations.size() && all_answered(),
          "his seat answers for every station of both");
    a.replies.clear(); // a new seat numbers its commands anew
    id = ask(a, Handover{lipovaya, 0, Role::dnc});
    rig.run(2);
    check(a.reply_to(id) && a.reply_to(id)->outcome == Outcome::done && station(lipovaya).directive && station(lipovaya).directive_to == Control::dc,
          "he gives a directive for a station of the eastern section now");
    id = ask(a, Handover{berezovo, 0, Role::dnc});
    rig.run(2);
    check(a.reply_to(id) && a.reply_to(id)->outcome == Outcome::done && station(berezovo).directive && station(berezovo).directive_to == Control::dc,
          "and for one of the western section");
    for (auto* console : {&a, &d, &e, &f}) check(rig.same(*console), console->name + ": the mirror is the server's state at the end");
    bool told = false;
    for (const auto& p : c.link->people()) told = told || (p.user == 21 && p.sections.size() == 2);
    check(told, "and the others are told so");
}

// The selector between people: a call rings at the other person's console,
// he answers, each sees who holds the button; the ДНЦ's channel and its call.
void test_calls(const std::shared_ptr<const sim::Line>& line) {
    const auto& in = *line->infra;
    Rig rig(line);
    Console a(31, "Иванов"), b(32, "Петрова"), d(33, "Сидоров");
    rig.add(a);
    rig.add(b);
    rig.add(d);
    rig.talk();
    const auto berezovo = in.station("Берёзово"), lipovaya = in.station("Липовая");
    a.link->ask_seat(dsp_at(berezovo));
    b.link->ask_seat(dsp_at(lipovaya));
    rig.run(3);
    check(a.link->session() && !a.link->session()->hello().voice, "a host that carries no voice: the consoles are told «calls only»");
    // From here the host carries the selector's voice: a seat taken now is told so.
    rig.room.set_voice(true);
    d.link->ask_seat(dnc_of({line->sections[0].name}));
    rig.run(3);
    check(a.link->session() && b.link->session() && d.link->session(), "calls: three people are seated");
    if (!a.link->session() || !b.link->session() || !d.link->session()) return;
    check(d.link->session()->hello().voice, "a host that carries the voice says so to a console that sits");
    // Who hears whose microphone: the server relays a console's voice to them alone.
    const auto hears = [&](const Console& c) {
        auto users = rig.room.hears(c.user);
        std::sort(users.begin(), users.end());
        return users;
    };
    const std::vector<std::uint32_t> nobody;
    check(hears(a) == nobody && hears(b) == nobody && hears(d) == nobody && rig.room.hears(99) == nobody, "no button held: nobody hears anybody");
    const auto line_to = [](const Console& c, const StationId station) -> const VoiceNeighbour* {
        if (c.voice.empty()) return nullptr;
        for (const auto& n : c.voice.back().neighbours)
            if (n.station == station) return &n;
        return nullptr;
    };
    const auto say = [&](Console& c, const VoiceAction::Kind kind, const StationId station = StationId::none, const bool on = true) {
        c.link->session()->voice(VoiceAction{kind, station, on});
        rig.run(2);
    };
    using K = VoiceAction::Kind;
    check(line_to(a, lipovaya) && line_to(a, lipovaya)->who.name == "Петрова" && !line_to(a, lipovaya)->who.bot, "the neighbour's line names the person there");
    // A neighbour's line.
    say(a, K::call, lipovaya);
    check(line_to(a, lipovaya) && line_to(a, lipovaya)->call == CallState::ringing && !line_to(a, lipovaya)->incoming, "Иванов's call to Липовая rings");
    check(line_to(b, berezovo) && line_to(b, berezovo)->call == CallState::ringing && line_to(b, berezovo)->incoming, "and rings at Петрова's console");
    rig.run(40);
    check(line_to(a, lipovaya)->call == CallState::ringing, "a person is no bot: nothing answers by itself");
    say(b, K::answer, berezovo);
    check(line_to(a, lipovaya)->call == CallState::talking && line_to(b, berezovo)->call == CallState::talking, "she answers: the line is up at both ends");
    check(hears(a) == nobody && hears(b) == nobody, "a line that is up carries nothing until a button is held");
    say(a, K::talk, lipovaya, true);
    check(line_to(b, berezovo)->speaking && !line_to(a, lipovaya)->speaking, "he holds the button: she sees that he speaks");
    check(hears(a) == std::vector<std::uint32_t>{32} && hears(b) == nobody && hears(d) == nobody, "his words go to her alone: not to the ДНЦ, and hers nowhere");
    say(a, K::talk, lipovaya, false);
    check(!line_to(b, berezovo)->speaking, "the button let go");
    check(hears(a) == nobody, "... and his microphone goes nowhere");
    say(b, K::talk, berezovo, true);
    say(b, K::hang_up, berezovo);
    check(hears(b) == nobody, "she hangs up with the button held: the line carries no more");
    check(line_to(a, lipovaya)->call == CallState::none && line_to(b, berezovo)->call == CallState::none, "she hangs up: the line is free at both ends");
    // A call dropped by the caller, and one declined.
    say(a, K::call, lipovaya);
    say(a, K::talk, lipovaya, true);
    check(hears(a) == nobody, "a call that only rings carries no words");
    say(a, K::talk, lipovaya, false);
    say(a, K::cancel, lipovaya);
    check(line_to(b, berezovo)->call == CallState::none, "a call dropped by the caller stops ringing there");
    say(b, K::call, berezovo);
    say(a, K::decline, lipovaya);
    check(line_to(b, berezovo)->call == CallState::none && line_to(a, lipovaya)->call == CallState::none, "a call declined is over at both ends");
    // The ДНЦ's «Вызвать» and his channel.
    check(!a.voice.empty() && a.voice.back().channel.dnc.name == "Сидоров", "the channel is Сидоров's, a person's");
    say(d, K::call, berezovo);
    check(a.voice.back().channel.incoming && d.voice.back().channel.ringing.size() == 1, "the ДНЦ's call rings at Берёзово");
    check(!a.voice.back().channel.circular, "a call of one station is not the circular");
    say(a, K::answer);
    check(!a.voice.back().channel.incoming && d.voice.back().channel.ringing.empty(), "answered: it rings no more at either end");
    say(a, K::join_channel);
    bool member = false;
    for (const auto& m : d.voice.back().channel.members) member = member || m.user == 31;
    check(member, "Иванов has entered the channel: the ДНЦ sees him in it");
    say(d, K::talk, StationId::none, true);
    check(a.voice.back().channel.speaking.size() == 1 && a.voice.back().channel.speaking[0].name == "Сидоров", "the ДНЦ speaks: heard in the channel");
    check(b.voice.back().channel.speaking.empty(), "and not by Петрова, who is not in it");
    check(hears(d) == std::vector<std::uint32_t>{31}, "the ДНЦ's words go to the ДСП in his channel, not to the one outside it");
    say(d, K::talk, StationId::none, false);
    check(a.voice.back().channel.speaking.empty(), "the ДНЦ's button let go");
    check(hears(d) == nobody, "... and his microphone goes nowhere");
    say(a, K::talk, StationId::none, true);
    check(hears(a) == std::vector<std::uint32_t>{33}, "a ДСП in the channel answers: the ДНЦ hears him");
    say(b, K::talk, StationId::none, true);
    check(hears(b) == nobody, "a ДСП outside the channel holds its button in vain");
    say(b, K::talk, StationId::none, false);
    say(b, K::join_channel);
    check((hears(a) == std::vector<std::uint32_t>{32, 33}), "she enters the channel: now both hear him");
    say(a, K::talk, StationId::none, false);
    say(a, K::leave_channel);
    say(d, K::talk, StationId::none, true);
    check(hears(d) == std::vector<std::uint32_t>{32}, "he has left the channel: the ДНЦ's words go to her alone");
    say(d, K::talk, StationId::none, false);
    // The circular: it rings at every ДСП with its own mark.
    say(d, K::call_all);
    check(a.voice.back().channel.incoming && a.voice.back().channel.circular && b.voice.back().channel.incoming && b.voice.back().channel.circular,
          "the circular rings at every ДСП, told apart from a call of one station");
    say(a, K::answer);
    say(b, K::decline);
    check(!a.voice.back().channel.incoming && !a.voice.back().channel.circular && !b.voice.back().channel.circular && d.voice.back().channel.ringing.empty(),
          "answered and dropped: the circular rings no more");
    // Somebody leaves in the middle of a call.
    say(a, K::call, lipovaya);
    wire::SeatAsk leave;
    leave.leave = true;
    b.link->ask_seat(leave);
    rig.run(3);
    check(line_to(a, lipovaya) && line_to(a, lipovaya)->call == CallState::none, "she has left her seat: the call is over");
}

// A request or a directive does not outlive the console it is about, and a
// request is not left without an answer when the ДНЦ goes.
void test_leavers(const std::shared_ptr<const sim::Line>& line) {
    Rig rig(line);
    const auto berezovo = rig.in().station("Берёзово");
    const auto station = [&]() -> const StationState& { return rig.st().stations[ix(berezovo)]; };
    wire::SeatAsk leave;
    leave.leave = true;
    Console a(11, "Иванов"), b(12, "Петров"), c(13, "Сидоров"), d(14, "Кузнецов"), e(15, "Орлова");
    rig.add(a);
    rig.add(b);
    rig.add(c);
    rig.talk();
    a.link->ask_seat(dsp_at(berezovo));
    c.link->ask_seat(dnc_of({line->name}));
    rig.talk();
    rig.run(3);

    // He asks and closes his console before the ДНЦ answers.
    ask(a, RequestControl{berezovo, true});
    rig.run(2);
    check(station().request_user == 11 && !station().directive, "Иванов's request waits for the ДНЦ");
    rig.drop(a);
    rig.run(2);
    check(station().request_user == 0 && !station().directive, "he has left the line: his request is void");
    // The next one at the seat is not shut out by it.
    b.link->ask_seat(dsp_at(berezovo));
    rig.talk();
    auto id = ask(b, RequestControl{berezovo, true});
    rig.run(2);
    check(b.reply_to(id) && b.reply_to(id)->outcome == Outcome::done && station().request_user == 12, "the next ДСП's request is taken");

    // The ДНЦ gives, the ДСП leaves his seat before «Принять».
    ask(c, Handover{berezovo, 12, Role::dsp});
    rig.run(2);
    check(station().directive && station().directive_user == 12, "the directive waits for Петров");
    b.link->ask_seat(leave);
    rig.talk();
    rig.run(2);
    check(!station().directive && station().control != Control::dsp, "he has left the seat: the directive is void");

    // A directive given the moment its ДСП left (the ДНЦ's console had not seen it yet).
    b.link->ask_seat(dsp_at(berezovo));
    rig.talk();
    ask(b, RequestControl{berezovo, true});
    rig.run(2);
    check(station().request_user == 12, "Петров asks again");
    rig.drop(b);
    ask(c, Handover{berezovo, 12, Role::dsp});
    rig.run(3);
    check(!station().directive && station().request_user == 0, "a directive to a console that has just left is void too");

    // He asks, the ДНЦ leaves: the server answers instead.
    rig.add(d);
    rig.talk();
    d.link->ask_seat(dsp_at(berezovo));
    rig.talk();
    ask(d, RequestControl{berezovo, true});
    rig.run(2);
    check(station().request_user == 14 && !station().directive, "Кузнецов's request waits for the ДНЦ");
    rig.drop(c);
    rig.run(2);
    check(station().directive && station().directive_to == Control::dsp && station().directive_user == 14, "the ДНЦ has left: the server gives the directive");
    ask(d, AcceptControl{berezovo, true});
    rig.run(2);
    check(station().control == Control::dsp && station().user == 14, "«Принять»: Берёзово is Кузнецов's");
    check(rig.same(d), "his mirror is the server's state after all that");

    // The ДНЦ calls the station back and its ДСП leaves without an answer: it passes.
    rig.add(e);
    rig.talk();
    e.link->ask_seat(dnc_of({line->name}));
    rig.talk();
    rig.run(2);
    ask(e, Handover{berezovo, 0, Role::dnc});
    rig.run(2);
    check(station().directive && station().directive_to == Control::dc && station().directive_user == 14, "the ДНЦ calls Берёзово back: it waits for its ДСП");
    rig.drop(d);
    rig.run(3);
    check(!station().directive && station().control == Control::dc, "its ДСП has left: Берёзово is under central control");
    check(rig.same(e), "the ДНЦ's mirror is the server's state");
}

// What a console sends is not trusted: texts that do not read, names the line
// has not, numbers out of any range. The room leaves them and goes on.
// A real train's cars for the card's windows (message 79): the host is asked, it answers the one who
// asked; what is written comes only from a seat, and a trainer's line has no such cars.
void test_papers(const std::shared_ptr<const sim::Line>& line) {
    using What = PapersAsk::What;
    sim::Room::Options options{true};
    options.outside = true;
    Rig rig(line, options);
    Console a(11, "Иванов"), b(12, "Петрова");
    rig.add(a);
    rig.add(b);
    rig.talk();
    a.link->ask_seat(dsp_at(rig.in().station("Берёзово")));
    rig.talk();
    a.link->ask_papers({.train = 7, .what = What::cars, .seen = 5});
    a.link->ask_papers({.train = 7, .what = What::cars, .seen = 6});
    a.link->ask_papers({.train = 7, .what = What::locos});
    b.link->ask_papers({.train = 7, .what = What::cars});
    b.link->ask_papers({.train = 7, .what = What::write_ends, .from = "А", .to = "Б"});
    a.link->ask_papers({.train = 7, .what = What::write_cars, .ids = {3, 4}, .field = CarField::note, .text = "в голову"});
    rig.talk();
    const auto asked = rig.room.take_papers_asks();
    check(asked.size() == 4 && rig.room.take_papers_asks().empty(), "the host is given what was asked, once: " + std::to_string(asked.size()));
    if (asked.size() == 4) {
        check(asked[0].user == 11 && asked[0].ask.seen == 6 && asked[1].ask.what == What::locos && asked[3].user == 12, "the same asked again before the answer: the last one stays");
        check(asked[2].user == 11 && asked[2].name == "Иванов" && asked[2].ask.ids == std::vector<std::uint64_t>{3, 4} && asked[2].ask.text == "в голову", "and the seated one's words");
    }
    check(rig.logged("пульты: Петрова: вносить данные о вагонах может ДСП или ДНЦ"), "a console without a seat writes nothing");
    TrainPapers papers{.train = 7, .revision = 9};
    papers.cars = {{.id = 3, .number = "24000001", .kind = "boxcar", .tare_kg = 24000, .load_kg = 0}};
    rig.room.tell(11, papers);
    rig.talk();
    const auto got = a.link->take_papers();
    check(got.size() == 1 && got[0].revision == 9 && got[0].cars == papers.cars && b.link->take_papers().empty() && a.link->take_papers().empty(), "the answer comes to the one who asked");

    Rig trainer(line);
    Console c(13, "Сидоров");
    trainer.add(c);
    trainer.talk();
    c.link->ask_papers({.train = 7, .what = What::cars});
    trainer.talk();
    check(trainer.room.take_papers_asks().empty(), "a trainer's line has none to tell");
}

void test_rubbish(const std::shared_ptr<const sim::Line>& line) {
    Rig rig(line);
    const auto berezovo = rig.in().station("Берёзово");
    Console a(11, "Иванов"), b(12, "Петрова");
    rig.add(a);
    rig.add(b);
    rig.talk();
    a.link->ask_seat(dsp_at(berezovo));
    b.link->ask_seat(dnc_of({line->name}));
    rig.talk();
    rig.run(3);
    const std::vector<std::string> texts{
        "",
        "{",
        "[]",
        "null",
        "-1e999",
        std::string(70000, '['),
        "{cmd: \"set_route\"}",
        "{cmd: \"set_route\", start: \"нет такого\", end: \"нет такого\", kind: \"train\"}",
        "{cmd: \"handover\", station: \"Нигде\", to: \"dsp\", user: 99999999999999999999}",
        "{cmd: \"cancel_route\", instance: 18446744073709551615}",
        "{cmd: \"request_control\", station: 7, on: \"да\"}",
        "{role: \"dnc\", sections: [1, {}, null]}",
        "{role: \"король\", station: \"Берёзово\"}",
        "{kind: \"dnc\", who: \"player\", section: \"нет\"}",
        "{kind: \"set_control\", station: \"Берёзово\", control: \"dsp\", user: 11}",
        "{speed: 1e30, paused: 3, steps: -5}",
        "{station: \"Берёзово\", action: \"call\", on: []}",
        "{snapshot: {}}",
    };
    for (std::uint32_t type = 60; type <= 82; ++type) {
        // Seated anew for every type: a text may have taken a seat away, and what a seat may send is the point.
        a.link->ask_seat(dsp_at(berezovo));
        b.link->ask_seat(dnc_of({line->name}));
        rig.talk();
        rig.run(1);
        check(a.link->session() != nullptr && b.link->session() != nullptr, "the rubbish is sent from a ДСП's and a ДНЦ's seat");
        for (const auto& text : texts) {
            rig.room.receive(11, type, text);
            rig.room.receive(12, type, text);
            rig.room.receive(77, type, text); // nobody on the line
            rig.room.step();
        }
    }
    rig.run(3);
    // Whatever of it took a seat away or asked for the line again, the room stands and answers.
    a.link->ask_seat(dsp_at(berezovo));
    rig.talk();
    rig.run(2);
    check(a.link->session() != nullptr, "after the rubbish the room gives a seat");
    a.replies.clear();
    const auto id = ask(a, RequestControl{berezovo, true});
    rig.run(3);
    check(a.reply_to(id) != nullptr, "and answers a command");
    check(rig.same(a), "and the console's mirror is the server's state");
    const auto& s = rig.st().stations[ix(berezovo)];
    check(!(s.control == Control::dsp && s.user == 11), "a station is not taken by a trainer's action with one's own number in it");

    // Every command, naming nothing, from a ДСП's seat and from a ДНЦ's: refused in words like any other.
    const std::vector<CommandBody> nothing{SetRoute{},  CancelRoute{},     ArtificialRelease{}, ArtificialRelease{{SectionId::none}},
                                           ThrowSwitch{}, Block{},         Invitation{},        ChangeDirection{},
                                           GiveConsent{}, CloseTrack{},    SetAutoWorking{},    Handover{},
                                           RequestControl{}, AcceptControl{}, Reopen{}};
    b.link->ask_seat(dnc_of({line->name}));
    rig.talk();
    rig.run(1);
    for (auto* c : {&a, &b}) {
        check(c->link->session() != nullptr, "nothing named: the seat is there");
        if (!c->link->session()) continue;
        c->replies.clear();
        std::vector<std::uint64_t> ids;
        for (const auto& body : nothing) ids.push_back(ask(*c, body));
        c->link->session()->preview(900, SetRoute{});
        rig.run(4);
        for (std::size_t i = 0; i < ids.size(); ++i) {
            const auto* r = c->reply_to(ids[i]);
            // A stretch's track with no stretch does not read on the server at all: such a text is left unanswered.
            const bool unreadable = std::holds_alternative<ChangeDirection>(nothing[i]) || std::holds_alternative<GiveConsent>(nothing[i]);
            check(unreadable ? r == nullptr : r && r->outcome == Outcome::refused, "a command that names nothing is refused");
        }
        check(rig.same(*c), "nothing named: the mirror is the server's state");
    }
}

} // namespace

// A console that sends a thousand commands in a tick (sim/room.hpp, the flow's limit): what is over the limit is
// refused with its reason, the journal gets a line and not a thousand, the console keeps its seat, the others see the
// line as it is, and a moment later its commands are taken again.
void test_flood(const std::shared_ptr<const sim::Line>& line) {
    Rig rig(line);
    const auto berezovo = rig.in().station("Берёзово");
    const auto lipovaya = rig.in().station("Липовая");
    Console a(31, "Потоков"), b(32, "Тихонова");
    rig.add(a);
    rig.add(b);
    rig.talk();
    a.link->ask_seat(dsp_at(berezovo));
    b.link->ask_seat(dsp_at(lipovaya));
    rig.talk();
    rig.run(30); // what the line's files and the seat cost is given back
    check(a.link->session() != nullptr && b.link->session() != nullptr, "flood: both consoles are seated");
    if (!a.link->session() || !b.link->session()) return;
    const auto count = [&](const std::vector<std::uint64_t>& ids, int& taken, int& over, int& silent) {
        taken = over = silent = 0;
        for (const auto id : ids) {
            const auto* r = a.reply_to(id);
            if (!r) ++silent;
            else if (r->outcome == Outcome::refused && r->reasons.size() == 1 && r->reasons.front().code == ReasonCode::too_many_commands) ++over;
            else ++taken;
        }
    };
    const auto told = [&] {
        int lines = 0;
        for (const auto& l : rig.log)
            if (l.find("Потоков") != std::string::npos) ++lines;
        return lines;
    };
    a.replies.clear();
    rig.log.clear();
    std::vector<std::uint64_t> ids;
    for (int i = 0; i < 1000; ++i) ids.push_back(ask(a, RequestControl{berezovo, i % 2 == 0}));
    rig.run(3);
    int taken = 0, over = 0, silent = 0;
    count(ids, taken, over, silent);
    const int burst = static_cast<int>(sim::Room::flow_burst);
    check(taken == burst, "flood: of 1000 commands in a tick " + std::to_string(burst) + " are taken, got " + std::to_string(taken));
    check(over == 1000 - burst, "flood: the rest are refused as too many, got " + std::to_string(over));
    check(silent == 0, "flood: every command has its answer, " + std::to_string(silent) + " have none");
    check(told() == 1, "flood: the journal has one line about it, not one a command; got " + std::to_string(told()));
    {
        Reason why;
        why.code = ReasonCode::too_many_commands;
        check(!describe(why, rig.in()).empty(), "flood: the reason has its words");
    }
    check(a.link->session() != nullptr && rig.room.has(31), "flood: the console keeps its seat and its connection");
    check(rig.same(a) && rig.same(b), "flood: both mirrors are the server's state");
    // The other console's commands go as ever.
    b.replies.clear();
    const auto other = ask(b, RequestControl{lipovaya, true});
    rig.run(3);
    check(b.reply_to(other) != nullptr && b.reply_to(other)->outcome != Outcome::refused, "flood: another console's command is taken meanwhile");
    // The count of what was left comes in one more line, a while later; then the console is taken as before.
    rig.run(static_cast<int>(sim::Room::flow_log_seconds * ticks_per_second) + 2);
    check(told() == 2, "flood: one more line a few seconds later says how many were left; lines: " + std::to_string(told()));
    a.replies.clear();
    const auto again = ask(a, RequestControl{berezovo, true});
    rig.run(3);
    const auto* r = a.reply_to(again);
    check(r && !(r->outcome == Outcome::refused && !r->reasons.empty() && r->reasons.front().code == ReasonCode::too_many_commands),
          "flood: a moment later the console's command is taken again");
    // A steady flow under the limit is never cut: an invitation's hold at ×1 sends five commands a second.
    a.replies.clear();
    ids.clear();
    for (int tick = 0; tick < 100; ++tick) {
        ids.push_back(ask(a, RequestControl{berezovo, tick % 2 == 0}));
        if (tick % 2 == 0) ids.push_back(ask(a, RequestControl{berezovo, true}));
        rig.run(1);
    }
    rig.run(3);
    count(ids, taken, over, silent);
    check(over == 0 && silent == 0, "flood: 15 commands a second for 10 s pass whole; refused " + std::to_string(over));
    check(rig.same(a) && rig.same(b), "flood: the mirrors are the server's state at the end");
}

// --- A console of an older program on this server's line (session.hpp, console_level)

void test_old_console(const std::shared_ptr<const sim::Line>& line) {
    // The join's words.
    check(wire::join_level("{}") == 1 && wire::join_level("") == 1 && wire::join_level("rubbish") == 1 && wire::join_level("{level: \"x\"}") == 1,
          "a join that says nothing is an older console's: level 1");
    check(wire::join_level(wire::join_text()) == console_level && wire::join_level("{level: 99}") == console_level && wire::join_level("{level: 0}") == 1,
          "this program's join says its level; a level it has not is its own");
    check(for_level(1, Aspect::yellow_white) == Aspect::yellow && for_level(1, Aspect::green_white) == Aspect::green &&
              for_level(1, Aspect::two_yellow_white) == Aspect::two_yellow && for_level(1, Aspect::two_yellow_flashing_white) == Aspect::two_yellow_flashing &&
              for_level(1, Aspect::yellow_flashing) == Aspect::green,
          "the nearest aspects an older console knows");
    for (int a = 0; a <= static_cast<int>(Aspect::off); ++a)
        check(for_level(1, static_cast<Aspect>(a)) == static_cast<Aspect>(a), "an aspect it knows stays");
    for (int a = 0; a <= static_cast<int>(Aspect::three_yellow); ++a) {
        check(for_level(console_level, static_cast<Aspect>(a)) == static_cast<Aspect>(a), "this program's console gets every aspect as it is");
        check(for_level(1, static_cast<Aspect>(a)) <= Aspect::off, "an older console gets one of its nine");
        check(train_aspect(static_cast<Aspect>(a)) == train_aspect(for_level(1, static_cast<Aspect>(a))), "open stays open, closed stays closed");
    }
    {
        std::vector<Reason> reasons{Reason{ReasonCode::invitation_wrong_track, {}, {}, -1, false}, Reason{ReasonCode::no_path, {}, {}, -1, false}};
        auto same = reasons;
        for_level(console_level, same);
        check(same == reasons, "this program's console gets the reasons as they are");
        for_level(1, reasons);
        check(reasons[0].code == ReasonCode::not_built && reasons[1].code == ReasonCode::no_path, "an older console gets a reason it knows");
        // Level 2 (rules 7's console) knows the wrong track's reason and not rules 8's.
        std::vector<Reason> later{Reason{ReasonCode::invitation_wrong_track, {}, {}, -1, false}, Reason{ReasonCode::invitation_no_block, {}, {}, -1, false}};
        for_level(2, later);
        check(later[0].code == ReasonCode::invitation_wrong_track && later[1].code == ReasonCode::not_built,
              "a console of rules 7 gets rules 8's reason as one it knows");
        // Level 5 (the consoles before rules 16) has no word for a mast without the invitation's light.
        std::vector<Reason> light{Reason{ReasonCode::invitation_no_light, {}, {}, -1, false}, Reason{ReasonCode::invitation_no_block, {}, {}, -1, false}};
        auto today = light;
        for_level(5, light);
        check(light[0].code == ReasonCode::not_built && light[1].code == ReasonCode::invitation_no_block,
              "a console of level 5 gets rules 16's reason as one it knows, and keeps what it knows");
        std::vector<Reason> sends{Reason{ReasonCode::sends_already, ref(StretchId{0}, 1), ref(StationId{2}), -1, false}};
        for_level(5, sends);
        check(sends[0].code == ReasonCode::not_your_station && sends[0].subject == ref(StationId{2}), "and «not your station» for a direction asked by the station that sends");
        for_level(console_level, today);
        check(today[0].code == ReasonCode::invitation_no_light && console_level == 8, "this program's console gets it as it is");
        check(wire::join_level(wire::join_text(2)) == 2 && wire::join_level(wire::join_text()) == console_level && state_level == 7,
              "a console says its level; the state's words are whole from level 7");
        // Level 5 has no compound routes: neither the reason nor the route a reason is about.
        std::vector<Reason> compound{Reason{ReasonCode::compound_off, ref(StationId{0}), {}, -1, false}, Reason{ReasonCode::section_occupied, ref(SectionId{1}), {}, -1, true, RouteId{3}}};
        for_level(5, compound);
        check(compound[0].code == ReasonCode::not_built && compound[1].code == ReasonCode::section_occupied && compound[1].route == RouteId::none,
              "a console of level 5 gets a compound route's reasons as those of a route");
    }

    Rig rig(line);
    const auto& in = rig.in();
    const auto berezovo = in.station("Берёзово");
    Console old(21, "Старый", 1), now(22, "Новый");
    rig.add(old);
    rig.add(now);
    rig.talk();
    check(old.link->error().empty() && now.link->error().empty(), "both take the line");
    old.link->ask_seat(dsp_at(berezovo));
    now.link->ask_seat(dsp_at(in.station("Кедровая")));
    rig.talk();
    rig.run(3);
    check(old.link->session() != nullptr && now.link->session() != nullptr, "the older console sits as the ДСП of Берёзово, this program's at Кедровая");
    if (!old.link->session() || !now.link->session()) return;
    // The station is his: the server's directive (no ДНЦ on the line), «Принять».
    ask(old, RequestControl{berezovo, true});
    for (int i = 0; i < 600 && !rig.st().stations[ix(berezovo)].directive; ++i) rig.run(1);
    ask(old, AcceptControl{berezovo, true});
    rig.run(3);
    check(rig.st().stations[ix(berezovo)].control == Control::dsp && rig.st().stations[ix(berezovo)].user == 21, "Берёзово is the older console's");
    // The automation's routes of the station are taken off.
    for (int round = 0; round < 3; ++round) {
        std::vector<RouteInstanceId> standing;
        for (const auto& inst : rig.st().routes)
            if (in.at(inst.route).station == berezovo) standing.push_back(inst.id);
        for (const auto id : standing) ask(old, CancelRoute{id});
        rig.run(80);
    }
    const auto shown = [&](const State& state, const std::string& name) { return state.signals[ix(in.signal("Берёзово:" + name))].shown; };
    SignalId pre = SignalId::none;
    for (std::size_t i = 0; i < in.signals.size(); ++i)
        if (in.signals[i].kind == SignalKind::block && !in.signals[i].als_only && in.signals[i].next == in.signal("Берёзово:Н")) pre = static_cast<SignalId>(i);
    check(pre != SignalId::none, "a block signal stands before Н");
    if (pre == SignalId::none) return;
    const auto route = [&](const std::string& from, const std::string& to) {
        SetRoute r;
        r.start = in.signal("Берёзово:" + from);
        r.end.section = in.section("Берёзово:" + to);
        const auto id = ask(old, r);
        rig.run(60);
        check(old.reply_to(id) && old.reply_to(id)->outcome == Outcome::done,
              from + " → " + to + " is set by the older console: " + (old.reply_to(id) ? describe(old.reply_to(id)->reasons, in, &rig.st()) : std::string("no reply")));
    };
    // Reception on a side track: the yellow flashing before Н. The older console sees the green there.
    route("Н", "3П");
    check(shown(rig.st(), "Н") == Aspect::two_yellow && rig.st().signals[ix(pre)].shown == Aspect::yellow_flashing, "the server shows the yellow flashing before Н");
    check(now.mirror.valid && now.mirror.state.signals[ix(pre)].shown == Aspect::yellow_flashing, "this program's console sees it");
    check(old.mirror.valid && old.mirror.state.signals[ix(pre)].shown == Aspect::green && shown(old.mirror.state, "Н") == Aspect::two_yellow,
          "the older console sees the green before Н and two yellows on Н");
    // A departure onto the wrong track: the green and the lunar white; the older console sees the green.
    const auto stretch = in.stretch("Берёзово — Липовая");
    std::uint8_t track = 0;
    for (std::size_t i = 0; i < in.at(stretch).tracks.size(); ++i)
        if (in.at(stretch).tracks[i].name == "II") track = static_cast<std::uint8_t>(i);
    {
        // No invitation there: the older console gets a reason it can read.
        Invitation invite;
        invite.signal = in.signal("Берёзово:НII");
        invite.end.section = in.section("Берёзово:Пр-II-1");
        const auto id = ask(old, invite);
        rig.run(3);
        const auto* reply = old.reply_to(id);
        check(reply && reply->outcome == Outcome::refused && reply->reasons.size() == 1 && reply->reasons[0].code == ReasonCode::not_built,
              "the invitation onto the wrong track is refused to the older console in its own words");
    }
    ask(old, ChangeDirection{stretch, track});
    for (int i = 0; i < 400 && rig.st().stretches[ix(stretch)][track].dir != +1; ++i) rig.run(1);
    check(rig.st().stretches[ix(stretch)][track].dir == +1, "the direction of track II is changed");
    route("НII", "Пр-II-1");
    check(shown(rig.st(), "НII") == Aspect::green_white, "the server shows the green and the lunar white on НII");
    check(shown(now.mirror.state, "НII") == Aspect::green_white, "this program's console sees it");
    check(shown(old.mirror.state, "НII") == Aspect::green, "the older console sees the green");
    // Many digests later: the older console has never asked for the state again.
    rig.run(600);
    State known = rig.st();
    for_level(1, known);
    State copy = old.mirror.state;
    copy.tick = known.tick;
    check(old.mirror.valid && copy == known, "the older console's copy is the server's state in its words");
    check(rig.same(now), "this program's console has the server's state as it is");
    check(old.resyncs == 0 && old.snapshots == 1 && old.link->counts().broken == 0,
          "the older console never asks for the state again: " + std::to_string(old.resyncs) + " asks, " + std::to_string(old.snapshots) + " snapshots, " +
              std::to_string(old.link->counts().broken) + " texts unread");
    check(old.cable.unknown == 0, "no word of rules 7 goes to the older console (" + std::to_string(old.cable.unknown) + " texts)");
    check(now.cable.unknown > 0 && now.resyncs == 0, "they go to this program's console");
    // An older console that comes now: its first state is in its words too.
    Console late(23, "Поздний", 1);
    rig.add(late);
    rig.talk();
    late.link->ask_seat(dsp_at(in.station("Сосновка")));
    rig.talk();
    rig.run(200);
    check(late.link->session() != nullptr && late.mirror.valid && shown(late.mirror.state, "НII") == Aspect::green, "an older console that comes later sees the green on НII");
    check(late.cable.unknown == 0 && late.resyncs == 0 && late.snapshots == 1, "and it does not ask again either");
    // The same person with this program: the seat is made anew at its level.
    rig.drop(late);
    Console again(23, "Поздний");
    rig.add(again);
    rig.talk();
    again.link->ask_seat(dsp_at(in.station("Сосновка")));
    rig.talk();
    rig.run(20);
    check(again.link->session() != nullptr && again.mirror.valid && shown(again.mirror.state, "НII") == Aspect::green_white,
          "the same person with this program sees the green and the lunar white");
}

// --- Rules 18: the three yellows to a console of level 6 (0.79.0) and to this program's

void test_three_yellows(const std::shared_ptr<const sim::Line>& plain) {
    // Н → 3П of Берёзово marked as a route's database marks a reception onto a part of a track. The consoles
    // take the line's files, which know nothing of the mark: as an older program reads a server's line.
    auto infra = std::make_shared<Infrastructure>(*plain->infra);
    infra->three_yellows.push_back({infra->signal("Берёзово:Н"), infra->section("Берёзово:3П")});
    infra->finish();
    auto line = std::make_shared<sim::Line>(*plain);
    line->infra = infra;
    Rig rig(line);
    const auto& in = rig.in();
    const auto berezovo = in.station("Берёзово");
    const auto n = in.signal("Берёзово:Н");
    Console old(31, "Прежний", 6), now(32, "Новый");
    rig.add(old);
    rig.add(now);
    rig.talk();
    check(old.link->error().empty() && now.link->error().empty(), "three yellows: both take the line, its hash as before");
    old.link->ask_seat(dsp_at(berezovo));
    now.link->ask_seat(dsp_at(in.station("Кедровая")));
    rig.talk();
    rig.run(3);
    check(old.link->session() != nullptr && now.link->session() != nullptr, "three yellows: both sit");
    if (!old.link->session() || !now.link->session()) return;
    // The station is his, the automation's routes taken off (as test_old_console does).
    ask(old, RequestControl{berezovo, true});
    for (int i = 0; i < 600 && !rig.st().stations[ix(berezovo)].directive; ++i) rig.run(1);
    ask(old, AcceptControl{berezovo, true});
    rig.run(3);
    for (int round = 0; round < 3; ++round) {
        std::vector<RouteInstanceId> standing;
        for (const auto& inst : rig.st().routes)
            if (in.at(inst.route).station == berezovo) standing.push_back(inst.id);
        for (const auto id : standing) ask(old, CancelRoute{id});
        rig.run(80);
    }
    SetRoute r;
    r.start = n;
    r.end.section = in.section("Берёзово:3П");
    const auto id = ask(old, r);
    rig.run(60);
    check(old.reply_to(id) && old.reply_to(id)->outcome == Outcome::done, "three yellows: Н → 3П is set by the console of level 6");
    check(rig.st().signals[ix(n)].shown == Aspect::three_yellow, "the server shows three yellows on Н");
    check(now.mirror.valid && now.mirror.state.signals[ix(n)].shown == Aspect::three_yellow, "this program's console sees them");
    check(old.mirror.valid && old.mirror.state.signals[ix(n)].shown == Aspect::two_yellow, "the console of level 6 sees two");
    // Many digests later: it has never asked for the state again.
    rig.run(600);
    State known = rig.st();
    for_level(6, known);
    State copy = old.mirror.state;
    copy.tick = known.tick;
    check(old.mirror.valid && copy == known, "its copy is the server's state in its words");
    check(rig.same(now), "this program's console has the server's state as it is");
    check(old.resyncs == 0 && old.snapshots == 1 && old.link->counts().broken == 0,
          "it never asks for the state again: " + std::to_string(old.resyncs) + " asks, " + std::to_string(old.snapshots) + " snapshots, " +
              std::to_string(old.link->counts().broken) + " texts unread");
    check(old.cable.three == 0 && now.cable.three > 0, "the word goes to this program's console alone (" + std::to_string(old.cable.three) + ", " +
                                                           std::to_string(now.cable.three) + " texts)");
}

// --- Rules 16: a console asks for the invitation at a signal with no lunar-white lens

void test_invitation_light(const std::shared_ptr<const sim::Line>& line) {
    // The line with Берёзово's additional entry signal НД as a real one is: yellow, red, yellow. Written in the
    // station's layout: the server and its consoles read the lenses from the same text.
    sim::LineFiles files = *line->files;
    bool written = false;
    for (auto& [name, text] : files.texts) {
        if (name != "berezovo.layout.json5") continue;
        const auto at = text.find("{name: \"НД\"");
        const auto end = at == std::string::npos ? at : text.find('}', at);
        if (end == std::string::npos) continue;
        text.insert(end, ", lenses: \"ЖКЖ\"");
        written = true;
    }
    const auto loaded = sim::load_line(std::move(files));
    check(written && loaded.ok(), "the line with НД's lenses written is built: " + loaded.error);
    if (!loaded.ok()) return;
    const auto other = loaded.line;
    const auto changed = other->infra;
    const auto nd = changed->signal("Берёзово:НД");
    check(nd != SignalId::none && changed->at(nd).lenses == "ЖКЖ" && changed->hash == line->infra->hash,
          "НД is yellow, red, yellow there; the infrastructure's hash is the same");
    if (nd == SignalId::none) return;
    Invitation invite;
    invite.signal = nd;
    for (const auto id : changed->routes_from(nd))
        if (changed->at(id).kind == RouteKind::train && invite.end.section == SectionId::none) invite.end.section = changed->at(id).destination;
    check(invite.end.section != SectionId::none, "a train route starts at НД");
    // The ДСП of Берёзово at a console of this program, then at one of the programs before.
    const auto asked = [&](const bool older) {
        Rig rig(other);
        const auto& in = rig.in();
        const auto berezovo = in.station("Берёзово");
        Console c(older ? 31u : 32u, older ? "Старый" : "Новый", older ? 1 : console_level);
        rig.add(c);
        rig.talk();
        c.link->ask_seat(dsp_at(berezovo));
        rig.talk();
        rig.run(3);
        Reply out;
        check(c.link->session() != nullptr, "the console sits as the ДСП of Берёзово");
        if (!c.link->session()) return out;
        ask(c, RequestControl{berezovo, true});
        for (int i = 0; i < 600 && !rig.st().stations[ix(berezovo)].directive; ++i) rig.run(1);
        ask(c, AcceptControl{berezovo, true});
        rig.run(3);
        check(rig.st().stations[ix(berezovo)].control == Control::dsp && rig.st().stations[ix(berezovo)].user == c.user, "Берёзово is the console's");
        // The automation's routes of the station are taken off (as test_old_console does).
        for (int round = 0; round < 3; ++round) {
            std::vector<RouteInstanceId> standing;
            for (const auto& inst : rig.st().routes)
                if (in.at(inst.route).station == berezovo) standing.push_back(inst.id);
            for (const auto id : standing) ask(c, CancelRoute{id});
            rig.run(80);
        }
        // The lenses come with the line: the console knows where the light is before it asks.
        const auto infra = c.link->session()->hello().infra;
        check(infra && infra->at(nd).lenses == "ЖКЖ" && !invitation_light(infra->at(nd)) && invitation_light(infra->at(infra->signal("Берёзово:Н"))),
              "the console has the signals' lenses: no invitation's light at НД, one at Н");
        const auto id = ask(c, invite);
        rig.run(3);
        const auto* reply = c.reply_to(id);
        check(reply != nullptr, "the invitation is answered");
        if (reply) out = *reply;
        check(rig.st().from_signal(in, nd) == nullptr && rig.st().signals[ix(nd)].shown == Aspect::red, "the server locks nothing, НД stays red");
        // The entry signal with the white beside it: asked as before.
        Invitation entry;
        entry.signal = in.signal("Берёзово:Н");
        entry.end.section = in.section("Берёзово:3П");
        const auto id2 = ask(c, entry);
        rig.run(3);
        check(c.reply_to(id2) && c.reply_to(id2)->outcome == Outcome::needs_confirmation, "the invitation at Н is asked as before");
        return out;
    };
    const auto now = asked(false);
    check(now.outcome == Outcome::refused && now.reasons.size() == 1 && now.reasons[0].code == ReasonCode::invitation_no_light &&
              now.reasons[0].subject == ref(nd),
          "the server refuses the invitation at НД by itself, with the reason: " + describe(now.reasons, *changed));
    check(describe(now.reasons, *changed).find("НД") != std::string::npos, "the reason names the signal");
    const auto old = asked(true);
    check(old.outcome == Outcome::refused && old.reasons.size() == 1 && old.reasons[0].code == ReasonCode::not_built,
          "a console of the programs before gets the refusal in words it knows");
}

// A way that is not the main one, asked for at a console of another machine by its variant button
// (signalling/variants.hpp): nothing of the buttons is sent, both ends have the same; the command names the
// route by its key, as before. A train then goes by it, and with auto working the next one too.
void test_variant_way() {
    auto read = sim::load_line(std::filesystem::path(OPENRTS_SOURCE_DIR) / "tests" / "data" / "variants" / "line.json5");
    check(read.ok(), "the variants' line reads: " + read.error);
    if (!read.ok()) return;
    sim::LineFiles files = *read.line->files;
    bool written = false;
    for (auto& [name, text] : files.texts) {
        const std::string none = "trains: []";
        if (const auto at = text.find(none); at != std::string::npos) {
            text.replace(at, none.size(), "trains: [{number: \"2001\", kind: \"freight\", dir: +1, at: 60, stops: {\"Обходная\": 3600}, length: 400, speed: 60}]");
            written = true;
        }
    }
    const auto loaded = sim::load_line(std::move(files));
    check(written && loaded.ok(), "the line with a train on it is built: " + loaded.error);
    if (!loaded.ok()) return;
    Rig rig(loaded.line);
    const auto& in = rig.in();
    const auto station = in.station("Обходная");
    Console c(41, "Сосед");
    rig.add(c);
    rig.talk();
    c.link->ask_seat(dsp_at(station));
    rig.talk();
    rig.run(3);
    check(c.link->session() != nullptr, "the console sits as the ДСП of Обходная");
    if (!c.link->session()) return;
    if (rig.st().stations[ix(station)].control != Control::dsp || rig.st().stations[ix(station)].user != c.user) {
        ask(c, RequestControl{station, true});
        for (int i = 0; i < 600 && !rig.st().stations[ix(station)].directive; ++i) rig.run(1);
        ask(c, AcceptControl{station, true});
        rig.run(3);
    }
    check(rig.st().stations[ix(station)].user == c.user, "Обходная is the console's");
    for (const auto& inst : std::vector<RouteInstance>(rig.st().routes)) ask(c, CancelRoute{inst.id});
    rig.run(80);
    // The console's own table, built from the line's text: the same buttons.
    const auto theirs = c.link->session()->hello().infra;
    check(theirs && theirs.get() != &in && theirs->hash == in.hash, "the console has the line of its own, with the server's hash");
    if (!theirs) return;
    bool same = theirs->variants.size() == in.variants.size() && !in.variants.empty();
    for (std::size_t i = 0; same && i < in.variants.size(); ++i)
        same = theirs->variants[i].name == in.variants[i].name && theirs->variants[i].edge == in.variants[i].edge && theirs->variants[i].station == in.variants[i].station;
    check(same, "the console has the server's buttons");
    const auto wanted = in.route("Обходная:Н-IIП в2");
    check(wanted != RouteId::none && in.at(wanted).via.size() == 1, "the second way has its button");
    if (wanted == RouteId::none || !same) return;
    // At the console: Н, the button, track II.
    const auto* picked = find_route(*theirs, theirs->signal("Обходная:Н"), in.at(wanted).via, SignalId::none, theirs->section("Обходная:IIП"), RouteKind::train);
    check(picked && picked->key == "Обходная:Н-IIП в2", "the start, the button and the end give the second way at the console");
    if (!picked) return;
    SetRoute route;
    route.start = picked->start;
    route.end.section = picked->destination;
    route.kind = RouteKind::train;
    route.route = static_cast<RouteId>(picked - theirs->routes.data());
    const auto id = ask(c, route);
    rig.run(30);
    const auto standing = [&]() -> const RouteInstance* {
        for (const auto& inst : rig.st().routes)
            if (inst.route == wanted) return &inst;
        return nullptr;
    };
    check(c.reply_to(id) && c.reply_to(id)->outcome == Outcome::done, "the command is done");
    check(standing() && rig.st().routes.size() == 1, "the server has set that way, not the main one");
    if (!standing()) return;
    const auto first = standing()->id;
    ask(c, SetAutoWorking{first, true});
    rig.run(3);
    check(standing() && standing()->auto_working, "auto working is on for it");
    // The train: over a section only this way has, onto track II; the next instance is the same way.
    const auto& main = in.at(in.route("Обходная:Н-IIП")).sections;
    auto own = SectionId::none;
    for (const auto s : in.at(wanted).sections)
        if (own == SectionId::none && std::find(main.begin(), main.end(), s) == main.end()) own = s;
    bool over = false, again = false;
    for (int i = 0; i < 12000 && !again; ++i) {
        rig.run(1);
        over = over || (own != SectionId::none && rig.st().sections[ix(own)].occupancy == Occupancy::occupied);
        again = standing() && standing()->id != first;
    }
    check(own != SectionId::none && over, "the train goes by the second way");
    check(again, "the next route of auto working is by the same way");
    check(rig.same(c), "the console sees the server's state");
}

int main() {
    const std::filesystem::path file = std::filesystem::path(OPENRTS_SOURCE_DIR) / "arm" / "demo" / "sim-line.json5";
    auto loaded = sim::load_line(file);
    if (!loaded.ok()) {
        std::fprintf(stderr, "FAIL: the line does not read: %s\n", loaded.error.c_str());
        return 1;
    }
    check(loaded.line->infra->variants.empty(), "the trainer's own line has no two ways between the same ends: no variant buttons on it");
    test_wire_texts(loaded.line);
    test_room(loaded.line);
    test_sections(loaded.line);
    test_calls(loaded.line);
    test_leavers(loaded.line);
    test_papers(loaded.line);
    test_rubbish(loaded.line);
    test_flood(loaded.line);
    test_old_console(loaded.line);
    test_three_yellows(loaded.line);
    test_invitation_light(loaded.line);
    test_variant_way();
    if (failures != 0) {
        std::fprintf(stderr, "%d failed\n", failures);
        return 1;
    }
    std::printf("signalling net: ok\n");
    return 0;
}

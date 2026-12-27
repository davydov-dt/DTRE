// The cab for the player's other programs (viewer/src/cab_api.cpp, its
// port line_port.cpp; docs/controls-api.md): what a program is told, what it
// may ask for, what the cab refuses, who is not let in. The cab is made up
// here; the port is a real one on 127.0.0.1.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <limits>
#include <map>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <openrts/core/json5.hpp>
#include <openrts/formats/cab_description.hpp>

#include "../viewer/src/cab_api.hpp"
#include "../viewer/src/line_port.hpp"
#include "../viewer/src/ui_text.hpp"

using namespace openrts;
using namespace openrts::viewer;
namespace json5 = openrts::core::json5;

namespace {

int failures = 0;

void check(const bool ok, const std::string& what) {
    if (ok) return;
    ++failures;
    std::cerr << "FAIL: " << what << '\n';
}

CabControl control(const std::string& name, const CabRole role, const std::vector<std::string>& keys) {
    CabControl c;
    c.name = name;
    c.label = name + " label";
    c.role = role;
    for (std::size_t i = 0; i < keys.size(); ++i) c.positions.push_back({.key = keys[i], .label = "[" + keys[i] + "]", .state = static_cast<std::uint32_t>(i)});
    return c;
}

// A cab with a controller, a valve, an independent valve that stands between
// its steps, a horn; each takes a step in the next `run`, as a DLL does.
class FakeCab final : public CabHands {
public:
    FakeCab() {
        std::vector<CabControl> all{control("C_MAIN", CabRole::throttle, {"0", "1", "2", "3", "4"}),
                                    control("C_395", CabRole::train_brake, {"I", "II", "III", "IV", "Va", "V", "VI"}),
                                    control("C_254", CabRole::independent_brake, {"release", "running", "1", "2", "3", "4"}),
                                    control("C_TIF", CabRole::horn, {"0", "1"}), control("LIGHT", CabRole::none, {"off", "on"})};
        all[1].neutral = 1;
        all[2].smooth = true;
        all[3].rest = 0;
        now.resize(all.size());
        for (auto& s : now) s.known = true;
        now[1].at = now[1].asked = 1;
        now[1].exact = 1.0f;
        held.resize(all.size());
        take(std::move(all), nullptr);
    }
    CabControlState state(const std::size_t i) const override { return now[i]; }
    bool step(const std::size_t i, const int position) override {
        ++asked;
        if (locked == static_cast<int>(i)) return false;
        waiting.emplace_back(i, position);
        return true;
    }
    bool slide(const std::size_t i, const float exact) override {
        now[i].exact = exact;
        now[i].at = now[i].asked = static_cast<int>(std::lround(exact));
        return true;
    }
    void let_go(const std::size_t i) override {
        ++let;
        now[i].at = now[i].asked = 0;
    }
    void hold(const std::size_t i, const bool on) override { held[i] = on; }
    void run() {
        for (const auto& [i, position] : std::exchange(waiting, {})) {
            now[i].at = now[i].asked = position;
            now[i].exact = static_cast<float>(position);
        }
    }

    std::vector<CabControlState> now;
    std::vector<bool> held;
    std::vector<std::pair<std::size_t, int>> waiting;
    int locked = -1, asked = 0, let = 0;
};

struct Bench {
    CabApi api;
    FakeCab cab;
    CabHands* hands = &cab;
    CabReadout shown{.gauges = {0.5f, 3.0f}, .lamps = {0, 1}, .speed = 0.0f, .brake_pipe = 5.0f, .signal = "green"};
    CabPanel panel{.list = [] {
                       return CabInstruments{.locomotive = "vl-test",
                                             .gauges = {{.id = 1, .name = "DTM", .label = "ТМ", .low = 0.0f, .high = 16.0f}, {.id = 2, .name = "KV", .label = "кВ", .low = 0.0f, .high = 5000.0f}},
                                             .lamps = {{.id = 3, .name = "L_S", .label = "О"}, {.id = 4, .name = "L_T", .label = "Т"}}};
                   },
                   .read = [this](CabReadout& out) { out = shown; }};
    std::map<CabApi::Client, std::vector<json5::Value>> heard;

    void frame(const double dt = 1.0 / 60.0) {
        api.update(hands, panel, dt);
        cab.run();
        for (const auto& [client, line] : api.take_lines()) {
            check(!line.empty() && line.back() == '\n' && line.find('\n') == line.size() - 1, "one line at a time");
            auto parsed = json5::parse(line);
            check(parsed.ok(), "sound JSON: " + line);
            if (parsed.ok()) heard[client].push_back(*std::move(parsed.value));
        }
    }
    void run(const double seconds) {
        for (double t = 0.0; t < seconds; t += 1.0 / 60.0) frame();
    }
    // The messages of a type since the last clear.
    std::vector<const json5::Value*> of(const std::string& type, const CabApi::Client client = 1) {
        std::vector<const json5::Value*> out;
        for (const auto& m : heard[client])
            if (const auto* t = m.find("type"); t && t->string == type) out.push_back(&m);
        return out;
    }
    std::string error(const CabApi::Client client = 1) {
        const auto all = of("error", client);
        return all.empty() ? "" : all.back()->find("error")->string;
    }
    // Says one thing and has two seconds pass.
    void say(const std::string& line, const double seconds = 2.0) {
        heard.clear();
        api.said(1, line);
        run(seconds);
    }
};

void told() {
    Bench b;
    b.api.joined(1);
    b.frame();
    const auto& first = b.heard[1];
    check(first.size() == 3, "a hello, the cab, its state: " + std::to_string(first.size()));
    if (first.size() != 3) return;
    check(first[0].find("api")->number == 1.0, "which protocol");
    const auto& cab = first[1];
    check(cab.find("locomotive")->string == "vl-test" && cab.find("controls")->items.size() == 5 && cab.find("gauges")->items.size() == 2, "the cab whole");
    const auto& valve = cab.find("controls")->items[1];
    check(valve.find("role")->string == "train_brake" && valve.find("positions")->items[5].find("position")->string == "V", "a control with its role and positions");
    check(cab.find("controls")->items[3].find("button") && cab.find("controls")->items[2].find("smooth"), "a button, a smooth one");
    check(cab.find("gauges")->items[1].find("high")->number == 5000.0, "a gauge's scale");
    const auto& state = first[2];
    check(state.find("controls")->find("C_395")->find("position")->string == "II", "where a control is");
    check(state.find("lamps")->find("L_T")->boolean && !state.find("lamps")->find("L_S")->boolean, "the lamps");
    check(state.find("train")->find("brake_pipe")->number == 5.0 && state.find("train")->find("signal")->string == "green", "the train's values");
    check(state.find("train")->find("line_voltage")->is_null(), "what is not known is null");
    b.heard.clear();
    b.run(1.0);
    check(b.heard[1].empty(), "nothing changed, nothing said");
    // A needle on its way: a hundredth of an atmosphere goes, a ten-thousandth does not.
    b.shown.gauges[0] = 0.51f;
    b.run(0.2);
    const auto states = b.of("state");
    check(states.size() == 1 && states[0]->find("gauges")->members.size() == 1 && std::abs(states[0]->find("gauges")->find("DTM")->number - 0.51) < 1e-6 && !states[0]->find("train"),
          "only the needle that moved");
    // As short as it is exact: 5.365, not 5.3650002.
    b.heard.clear();
    for (const float v : {5.3650002f, 7.0000005f, 4.3700004f, 2.3500001f}) {
        b.shown.brake_pipe = v;
        b.api.update(b.hands, b.panel, 0.1);
        const auto lines = b.api.take_lines();
        check(lines.size() == 1 && lines[0].second.size() < 48, "a short number: " + (lines.empty() ? std::string("none") : lines[0].second));
    }
    b.shown.gauges[0] = 0.5101f;
    b.run(0.2);
    check(b.heard[1].empty(), "the last digits' trembling is not told");
}

// The controls are made for the first program that comes, a frame later: it is
// not told there is no cab meanwhile. With none it is told, on pause too.
void first_word() {
    Bench b;
    b.hands = nullptr;
    b.api.joined(1);
    b.frame();
    b.frame();
    b.hands = &b.cab;
    b.run(0.2);
    check(b.of("cab").size() == 1 && b.of("cab")[0]->find("locomotive")->is_string(), "the cab at once, no \"none\" before it");
    Bench none;
    none.hands = nullptr;
    none.api.joined(1);
    for (int i = 0; i < 10; ++i) none.frame(0.0);
    check(none.of("cab").size() == 1 && none.of("cab")[0]->find("locomotive")->is_null(), "no cab: told so, the game on pause");
}

void rates() {
    Bench b;
    b.api.joined(1);
    b.api.joined(2);
    b.api.said(2, R"({type: "rate", hz: 5})");
    b.frame();
    b.heard.clear();
    for (int i = 0; i < 600; ++i) { // 10 s of a pipe that falls all the time
        b.shown.brake_pipe -= 0.005f;
        b.frame();
    }
    const auto fast = b.of("state", 1).size(), slow = b.of("state", 2).size();
    check(fast >= 240 && fast <= 260, "25 a second: " + std::to_string(fast));
    check(slow >= 48 && slow <= 53, "5 a second asked for: " + std::to_string(slow));
}

void commands() {
    Bench b;
    b.api.joined(1);
    b.frame();
    b.say(R"({"type":"set","control":"train_brake","position":"V","id":7})");
    check(b.cab.now[1].asked == 5 && b.cab.asked == 4, "II to V, one position after another");
    const auto done = b.of("done");
    check(done.size() == 1 && done[0]->find("id")->number == 7.0, "answered once, with its id");
    check(!b.of("state").empty() && b.of("state").back()->find("controls")->find("C_395")->find("position")->string == "V", "and told where it is");
    b.say(R"({"type":"set","control":"C_MAIN","at":3})");
    check(b.cab.now[0].asked == 3, "by its name and a number");
    b.say(R"({"type":"set","control":"C_MAIN","at":2.5})");
    check(b.error() == "no_position" && b.cab.now[0].asked == 3, "a stepped one does not stand between");
    b.say(R"({"type":"set","control":"independent_brake","at":2.35})");
    check(std::abs(b.cab.now[2].exact - 2.35f) < 0.001f && b.cab.held[2] && b.of("done").size() == 1, "the 254 between two steps, held there");
    b.say(R"({"type":"set","control":"LIGHT","position":"[on]"})");
    check(b.cab.now[4].asked == 1, "a position by the cab's own word");
    b.say(R"({"type":"set","control":"train_brake","position":"X"})");
    check(b.error() == "no_position", "no such position");
    b.say(R"({"type":"set","control":"windscreen","position":"on"})");
    check(b.error() == "no_control", "no such control");
    b.say(R"({"type":"set","control":"horn","position":"1"})");
    check(b.error() == "a_button" && b.cab.now[3].asked == 0, "a button is pressed");
    b.say(R"({"type":"open_file","path":"C:/"})");
    check(b.error() == "unknown_type", "nothing but the cab");
    b.say("{ not json");
    check(b.error() == "bad_message", "not JSON");
    b.say("[1, 2]");
    check(b.error() == "bad_message", "not an object");
    // Two at once: the last counts.
    b.heard.clear();
    b.api.said(1, R"({"type":"set","control":"train_brake","position":"I","id":"a"})");
    b.api.said(1, R"({"type":"set","control":"train_brake","position":"III","id":"b"})");
    b.run(1.0);
    check(b.cab.now[1].asked == 2 && b.error() == "replaced" && b.of("done").size() == 1 && b.of("done")[0]->find("id")->string == "b", "the last word counts");
}

void refusals() {
    Bench b;
    b.api.joined(1);
    b.frame();
    b.cab.locked = 0;
    b.say(R"({"type":"set","control":"throttle","position":"2"})");
    check(b.error() == "refused" && b.cab.now[0].asked == 0, "the cab does not let it");
    check(b.cab.asked <= 6, "asked a few times, not each frame: " + std::to_string(b.cab.asked));
    b.cab.locked = -1;
    b.cab.now[1].disabled = true;
    b.say(R"({"type":"set","control":"train_brake","position":"V"})");
    check(b.error() == "refused", "switched off");
    b.cab.now[1].disabled = false;
    b.cab.now[1].in_hand = true;
    b.say(R"({"type":"set","control":"train_brake","position":"V"})", 1.0);
    check(b.cab.now[1].asked == 1 && b.of("done").empty(), "the player's hand is on it: it waits");
    b.cab.now[1].in_hand = false;
    b.run(1.0);
    check(b.cab.now[1].asked == 5, "and goes after");
    // No cab: another player's train, on foot far from it.
    b.hands = nullptr;
    b.heard.clear();
    b.run(0.2);
    check(b.of("cab").size() == 1 && b.of("cab")[0]->find("locomotive")->is_null(), "told there is no cab");
    b.say(R"({"type":"set","control":"train_brake","position":"II"})");
    check(b.error() == "no_cab" && b.cab.now[1].asked == 5, "nothing to work");
    b.hands = &b.cab;
    b.heard.clear();
    b.run(0.2);
    check(b.of("cab").size() == 1 && b.of("state").size() == 1 && b.of("state")[0]->find("controls")->members.size() == 5, "back in it: told whole again");
}

void buttons() {
    Bench b;
    b.api.joined(1);
    b.frame();
    b.say(R"({"type":"press","control":"horn"})");
    check(b.cab.now[3].asked == 1 && b.cab.held[3], "pressed and held");
    b.say(R"({"type":"release","control":"horn"})");
    check(b.cab.now[3].asked == 0 && b.cab.let == 1 && !b.cab.held[3], "let go");
    b.say(R"({"type":"press","control":"train_brake"})");
    check(b.error() == "not_a_button", "a handle is not pressed");
    // The program ends with the button down.
    b.say(R"({"type":"press","control":"horn"})");
    b.api.left(1, &b.cab);
    check(b.cab.now[3].asked == 0 && b.cab.let == 2 && b.api.clients() == 0, "let go for it");
    // The cab goes with a button down.
    b.api.joined(2);
    b.frame();
    b.api.said(2, R"({"type":"press","control":"horn"})");
    b.frame();
    b.api.leave(b.cab);
    check(b.cab.let == 3, "let go before the cab goes");
}

// A program on this computer: a socket that waits a little.
class Program {
public:
    explicit Program(const std::uint16_t port) {
        s_ = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_port = htons(port);
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        ok = ::connect(s_, reinterpret_cast<const sockaddr*>(&address), sizeof address) == 0;
#ifdef _WIN32
        u_long on = 1;
        ioctlsocket(s_, FIONBIO, &on);
#else
        fcntl(s_, F_SETFL, fcntl(s_, F_GETFL, 0) | O_NONBLOCK);
#endif
    }
    ~Program() { close(); }
    void close() {
        if (std::exchange(shut_, true)) return;
#ifdef _WIN32
        closesocket(s_);
#else
        ::close(s_);
#endif
    }
    void say(const std::string& text) const { (void)::send(s_, text.data(), static_cast<int>(text.size()), 0); }
    // What came; `ended`: the other side is gone.
    std::string hear() {
        std::string out;
        char buffer[4096];
        for (;;) {
            const auto n = ::recv(s_, buffer, sizeof buffer, 0);
            if (n > 0) out.append(buffer, static_cast<std::size_t>(n));
            else {
                ended = ended || n == 0;
                return out;
            }
        }
    }
    bool ok = false, ended = false;

private:
#ifdef _WIN32
    SOCKET s_;
#else
    int s_;
#endif
    bool shut_ = false;
};

using Events = std::vector<LinePort::Event>;

// Polls for `ms`, all that came.
Events polled(LinePort& port, const int ms = 100) {
    Events all, now;
    for (int t = 0; t < ms; t += 5) {
        port.poll(now);
        all.insert(all.end(), now.begin(), now.end());
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return all;
}

void the_port() {
    LinePort port;
    std::string error;
    check(port.start(0, error) && port.port() != 0, "listening: " + error);
    LinePort other;
    check(!other.start(port.port(), error) && !error.empty(), "one game on a port");
    Program program(port.port());
    check(program.ok, "a program connects");
    check(polled(port).empty(), "not a word to one that has not said anything");
    program.say("{\"type\":\"hello\"}\r\n{\"type\":\"ra");
    auto events = polled(port);
    check(events.size() == 2 && events[0].kind == LinePort::Event::Kind::joined && events[1].line == "{\"type\":\"hello\"}", "in, with its first line");
    program.say("te\"}\n");
    events = polled(port);
    check(events.size() == 1 && events[0].line == "{\"type\":\"rate\"}", "a line in two pieces");
    port.send(events.empty() ? 0 : events[0].client, "{\"type\":\"done\"}\n");
    (void)polled(port, 20);
    check(program.hear() == "{\"type\":\"done\"}\n", "answered");
    program.say(std::string(LinePort::line_most + 100, ' '));
    events = polled(port);
    check(events.size() == 1 && events[0].kind == LinePort::Event::Kind::left, "a line without an end: out");
    // A page in a browser, whatever its Origin: refused, nothing of it taken.
    for (const std::string request :
         {"POST / HTTP/1.1\r\nHost: 127.0.0.1\r\nOrigin: https://evil.example\r\nContent-Type: text/plain\r\nContent-Length: 58\r\n\r\n"
          "{\"type\":\"set\",\"control\":\"train_brake\",\"position\":\"VI\"}\n",
          "GET / HTTP/1.1\r\nHost: 127.0.0.1\r\nOrigin: https://evil.example\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
          "Sec-WebSocket-Version: 13\r\n\r\n",
          "GET / HTTP/1.1\r\nHost: localhost\r\n\r\n"}) {
        Program page(port.port());
        page.say(request);
        events = polled(port);
        check(events.empty(), "no command of a page's is taken");
        const auto answer = page.hear();
        check(answer.starts_with("HTTP/1.1 403") && page.ended, "a page is answered 403: " + answer);
        check(answer.find("Access-Control") == std::string::npos, "and no leave given it");
    }
    // As many as there is room for.
    {
        std::vector<std::unique_ptr<Program>> many;
        for (std::size_t i = 0; i < LinePort::clients_most + 3; ++i) {
            many.push_back(std::make_unique<Program>(port.port()));
            many.back()->say("{}\n");
        }
        const auto all = polled(port);
        const auto in = std::count_if(all.begin(), all.end(), [](const LinePort::Event& e) { return e.kind == LinePort::Event::Kind::joined; });
        check(in == static_cast<std::ptrdiff_t>(LinePort::clients_most), "eight programs: " + std::to_string(in));
    }
    (void)polled(port);
    Program last(port.port());
    last.say("{\"type\":\"hello\"}\n");
    check(polled(port).size() == 2, "room again once they have gone");
    port.stop();
    (void)last.hear();
    check(!port.running() && last.ended, "switched off: everyone out");
}

void instruments() {
    formats::CabDescription d;
    const auto add = [&](const std::uint32_t id, const std::string& name, const formats::CabDisplayType type) {
        formats::CabDisplay one;
        one.id = id;
        one.name = name;
        one.hint = "ТМ ";
        one.type = type;
        one.range = {0.0f, 10.0f, 0.0f, 0.0f};
        d.displays.push_back(one);
    };
    add(1, "ST_GM", formats::CabDisplayType::arrow);
    add(2, "ST_GM", formats::CabDisplayType::arrow);
    add(3, "L_S", formats::CabDisplayType::lamp);
    add(4, "", formats::CabDisplayType::lamp);
    add(5, "SCR", formats::CabDisplayType::screen);
    const auto i = cab_instruments(&d, " a ");
    check(i.locomotive == "a" && cab_instruments(&d, " ").locomotive.empty(), "names without the spaces at their ends");
    check(i.gauges.size() == 2 && i.lamps.size() == 2, "needles and lamps");
    check(i.gauges[0].name == "ST_GM" && i.gauges[1].name == "ST_GM#2" && i.gauges[0].label == "ТМ" && i.lamps[1].name == "#4", "each has its own name");
    check(cab_instruments(nullptr, "b").gauges.empty(), "no cab, no instruments");
}

} // namespace

int main() {
    set_ui_language(UiLanguage::english);
    told();
    first_word();
    rates();
    commands();
    refusals();
    buttons();
    the_port();
    instruments();
    if (failures == 0) std::cout << "cab API: all good\n";
    return failures == 0 ? 0 : 1;
}

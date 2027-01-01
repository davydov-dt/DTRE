// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// A dispatcher's workplace (workplace.hpp): the simulator of openrts-arm, a
// server's line in its place, the same in a window of the game.

#include <openrts/dispatch/workplace.hpp>

#include "case_desk.hpp"

#include <openrts/core/json5.hpp>
#include <openrts/dispatch/desk.hpp>
#include <openrts/dispatch/hump_desk.hpp>
#include <openrts/dispatch/line_desk.hpp>
#include <openrts/dispatch/timetable_desk.hpp>
#include <openrts/dispatch/sounds.hpp>
#include <openrts/signalling/sim/local_session.hpp>
#include <openrts/signalling/sim/recording.hpp>
#include <openrts/signalling/sim/remote.hpp>
#include <openrts/signalling/sim/room.hpp>
#include <openrts/signalling/sim/simulator.hpp>
#include <openrts/signalling/sim/timetable_line.hpp>
#include <openrts/ui/cargo_text.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cfloat>
#include <climits>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <future>
#include <map>
#include <optional>
#include <sstream>
#include <utility>

#include <imgui.h>
#include <imgui_internal.h>

namespace openrts::dispatch {

namespace sg = signalling;
namespace sim = signalling::sim;
namespace fs = std::filesystem;
using sg::ix;
using ui::tr;
using ui::trf;

namespace {

constexpr int max_ticks_per_frame = 4; // the time slows down rather than skip (an invitation's hold counts on it)
constexpr float strip_height = 62.0f;
constexpr float shelf_height = 236.0f; // of the hump's block console

std::optional<std::string> read_file(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return std::nullopt;
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

bool write_file(const fs::path& file, const std::string& text) {
    std::ofstream out(file, std::ios::binary);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    return static_cast<bool>(out);
}

std::string utf8(const fs::path& path) {
    const auto u = path.u8string();
    return {reinterpret_cast<const char*>(u.data()), u.size()};
}

// One of the trainer's lines: a file "sim-*.json5" of the folder the program's line is in (the
// stations' diagrams, "*.layout.json5", lie there too). `about`: the file's own word of what it is for.
struct LineChoice {
    fs::path file;
    std::string label; // «Ольховая — Ивовая: участковая станция Кленовая»
};

std::vector<LineChoice> trainer_lines(const fs::path& folder) {
    std::vector<LineChoice> found;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(folder, ec)) {
        if (!entry.is_regular_file(ec)) continue;
        const std::string name = utf8(entry.path().filename());
        if (!name.starts_with("sim-") || !name.ends_with(".json5") || name.ends_with(".layout.json5")) continue;
        const auto text = read_file(entry.path());
        if (!text) continue;
        const auto parsed = core::json5::parse(*text);
        if (!parsed.ok() || !parsed.value->is_object()) continue;
        const auto* stations = parsed.value->find("stations");
        if (!stations || !stations->is_array() || !parsed.value->find("scenario")) continue;
        const auto word = [&](const char* key) {
            const auto* v = parsed.value->find(key);
            return v && v->is_string() ? v->string : std::string();
        };
        LineChoice choice;
        choice.file = entry.path();
        choice.label = word("name");
        if (choice.label.empty()) choice.label = name;
        if (const auto about = word("about"); !about.empty()) choice.label += ": " + about;
        found.push_back(std::move(choice));
    }
    std::sort(found.begin(), found.end(), [](const LineChoice& a, const LineChoice& b) { return a.file.filename() < b.file.filename(); });
    return found;
}

fs::path path_of(const std::string& text) { return fs::path(std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size())); }

// "20261218-142233": only for a file's name, never in the model.
std::string stamp() {
    const std::time_t now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    char text[32];
    std::strftime(text, sizeof text, "%Y%m%d-%H%M%S", &local);
    return text;
}

void select_tab(const char* name) {
    ImGuiWindow* window = ImGui::FindWindowByName(name);
    if (window && window->DockNode && window->DockNode->TabBar) window->DockNode->TabBar->NextSelectedTabId = window->TabId;
}

bool tab_shown(const char* name) {
    const ImGuiWindow* window = ImGui::FindWindowByName(name);
    return window && window->DockTabIsVisible;
}

// A button lit as the chosen one of its row.
bool choice_button(const char* label, const bool chosen, const ImVec2 size = {0.0f, 0.0f}) {
    if (chosen) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
    const bool pressed = ImGui::Button(label, size);
    if (chosen) ImGui::PopStyleColor();
    return pressed;
}

} // namespace

struct Workplace::Impl {
    WorkplaceOptions options;
    dispatch::Fonts fonts;
    std::shared_ptr<const sim::Line> line;       // the line the windows show: the simulator's own, or the server's
    std::shared_ptr<const sim::Line> local_line; // the simulator's own
    std::vector<LineChoice> lines;               // the trainer's lines to choose from («Файл» → «Учебная линия»)
    // «Маршрут RTS…»: a real route as the trainer's line, built off the window's thread.
    struct RouteJob {
        sim::LineResult line;
        std::string note;
    };
    bool route_open = false;
    char route_root[512] = "";
    char route_name[128] = "";
    std::vector<std::string> route_names; // the routes of the folder typed
    bool route_listed = false;
    std::future<RouteJob> route_job;
    std::string route_asked; // the one being built
    std::string route_error;
    std::optional<RouteJob> route_built; // built and waiting for the seat to be chosen
    std::string route_built_name;
    char route_seat[128] = "";   // the station the person will sit at
    bool route_auto = false;     // a script's: the built route is taken at once
    std::string on_route;        // the route that is the trainer's line now; empty: one of its own lines
    fs::path records;
    // The simulator of this process; none while the line is a server's.
    std::unique_ptr<sim::Simulator> simulator;
    // A server's line in place of it: the connection, then the consoles' link over it.
    std::unique_ptr<ServerConnection> server;
    std::unique_ptr<sim::RemoteLink> remote;
    bool on_line = false;            // the server's line has come: the simulator has stepped aside
    std::uint64_t remote_serial = 0; // the seat the windows were made for
    struct Wanted {
        sg::Role role = sg::Role::dsp;
        std::string station;
        std::vector<std::string> sections;
    };
    std::optional<Wanted> wanted; // the seat asked for: asked again after a reconnection
    std::string wanted_note; // why it could not be: said in the seats' window
    bool net_menu = true; // «Подключиться к серверу…» is in the menu (not in a build of the simulator alone)
    bool embedded = false;   // one window of the game: no simulator, the server's line from the start
    bool keyboard = false;   // embedded: one of these windows had the focus a frame ago
    bool docked_once = false; // embedded: the game's window has had its dock space (kept alive while hidden)
    double connect_at = 0.0; // when the connection was asked for (ImGui's time)
    bool show_file_menu = false; // a script's "sim.menu:file": the menu is opened for a capture
    bool connect_open = false;
    std::string connect_error;
    char connect_address[96] = "127.0.0.1";
    char connect_nick[32] = "";
    char connect_password[64] = "";
    bool picker_open = false;         // the seats' window over a seat already taken
    std::vector<char> pick_sections;  // its ДНЦ's sections ticked
    double rate_at = 0.0;             // the status line's traffic
    std::uint64_t rate_bytes = 0;
    double rate_kbs = 0.0;
    int script_wait = 0;              // a capture's script: frames to let pass
    double script_until = 0.0;        // ... or real time to wait for
    std::uint64_t windows_serial = 0; // changes when the consoles' windows are dropped: the old ones are gone
    // What «Тренажёр» shows of the faults and the trains: the simulator's own, or what the server tells.
    sim::TrainerState trainer;
    std::unique_ptr<sim::LocalSession> session;
    std::unique_ptr<dispatch::Client> client;
    std::unique_ptr<dispatch::Desk> desk; // the ДСП's station, or the one the ДНЦ has opened
    std::unique_ptr<dispatch::LineDesk> line_desk;
    std::unique_ptr<dispatch::HumpDesk> hump; // the ДСПГ's, on a server's line; it has its own diagram's desk
    std::unique_ptr<dispatch::GraphDesk> graph;
    std::string graph_train; // the train last chosen on the graph
    std::uint64_t graph_note = 0; // ... and the mark last clicked there (GraphDesk::note_serial)
    std::unique_ptr<dispatch::SelectorDesk> selector;
    dispatch::CaseDesk cases; // the cases of wrong signals: reported, fetched, looked at
    sg::Role role = sg::Role::dsp;
    sg::StationId station = sg::StationId::none; // the ДСП's or the ДСПГ's seat, or the station the ДНЦ has opened

    // The simulator's time.
    int speed = 1;
    bool paused = false;
    double carry = 0.0;
    int steps = 0; // single steps asked for

    // A recording being played: its inputs go in at their ticks.
    std::vector<sim::Input> playing;
    std::size_t next_input = 0;
    sg::Tick play_end = 0;
    std::string play_hash;
    std::string play_name;

    // The windows.
    int frames = 0;
    int laid_out_at = -1;
    bool relayout = true;
    std::optional<std::pair<sg::Role, sg::StationId>> seat_asked; // a script's change of seat, done at the frame's end
    bool use_saved = true;      // the next layout: the seat's saved one when there is one (not «Расставить окна заново»)
    std::string layout_role;    // whose layout ImGui holds now: "dsp", "dnc"; empty: none yet
    bool layout_restored = false; // it was read from the seat's file
    bool layout_midway = false;   // ... after a change of seat, not at the program's start
    std::map<ImGuiID, int> tab_order; // the file's order of the tabs, by window
    int resort_at = -1;               // the frame after which the tabs are put in that order
    bool selector_open = false;
    // The trainer's timetable: the plan, the forecast and the alarms told to the consoles; its windows.
    dispatch::TimetableDesk timetable;
    bool timetable_open = false;
    bool route_data_open = false;
    std::shared_ptr<const sim::Line> route_base; // the route's line as it was built, before its seat and its timetable
    std::string route_base_seat;
    bool help_open = false;
    bool legend_open = false;
    bool hint_ends = true;
    dispatch::SoundSettings sound; // «Вид»: the bells on or off, their loudness (kept in the layouts' folder)
    dispatch::Bells bells_ringing; // the bells that ring now
    dispatch::ApproachWatch approach_watch; // the approach bell: once for each train that comes
    bool script_talk = false; // a capture's script holds a talk button ("sim.voice:talk:…" until "sim.voice:release")
    std::vector<std::string> front; // tabs to show once laid out
    std::vector<std::string> script; // a capture's: what the mouse would do, one a frame
    std::size_t script_at = 0;
    std::string script_menu;        // "menu:view" of a script: the menu to open this frame
    std::string message;            // the last answer of «Тренажёр»'s own buttons
    Tone message_tone = Tone::info;
    char record_title[96] = "";
    struct File {
        fs::path path;
        std::string name;
    };
    std::vector<File> files;
    double files_at = -100.0;
    std::string chosen_train;
    // A real route's line: the train chosen in «Линия» (its id on the server), the number typed for it.
    std::uint64_t chosen_real = 0;
    char real_number[16] = "";
    std::string picked_real; // the train chosen on the diagram, as last seen
    // A new train's form.
    char number[16] = "2501";
    int kind = 1;
    int dir = 0;
    int place = 0;
    int speed_kmh = 80;
    int length_m = 400;
    bool no_loco = false; // the new train is cars standing with no locomotive
    int uncouple_n = 1;   // so many cars of the chosen train are left standing
    int order_n = 5;      // so many cars' lengths the chosen train is told to run
    int stop = 0;

    // The desk of the diagram shown: a station's, or the hump's.
    [[nodiscard]] dispatch::Desk* diagram_desk() const { return desk ? desk.get() : hump ? &hump->desk : nullptr; }
    [[nodiscard]] const sg::Infrastructure& infra() const { return *line->infra; }
    [[nodiscard]] const sg::State& state() const { return simulator ? simulator->world().state() : client->state(); }
    [[nodiscard]] sg::Tick tick() const { return simulator ? simulator->tick() : client ? client->clock.tick : 0; }
    [[nodiscard]] std::int64_t start_s() const { return simulator ? simulator->start_s() : client ? client->hello().start_s : 0; }
    // This console's user number: the simulator's one person, or what the server gave.
    [[nodiscard]] std::uint32_t me() const { return on_line && remote ? remote->me() : sim::player_user; }
    // A real route's line: the trains are the players' and the server's, the time the server's game time.
    [[nodiscard]] bool real_line() const { return line && !line->route.empty(); }
    // The faults, the trains and the time are this console's to run (a server may keep them to itself).
    [[nodiscard]] bool trainer_open() const { return simulator || (on_line && remote && remote->trainer_open() && server && server->state() == ServerConnection::State::up); }
    [[nodiscard]] std::string person_name(const std::uint32_t user) const {
        if (on_line && remote)
            for (const auto& p : remote->people())
                if (p.user == user) return p.name;
        return {};
    }

    void say(std::string text, const Tone tone = Tone::info) {
        message = std::move(text);
        message_tone = tone;
    }

    void act(sim::SimAction action) {
        if (simulator) simulator->act(std::move(action));
        else if (on_line && remote) remote->act(action);
    }

    [[nodiscard]] std::unique_ptr<dispatch::Desk> make_desk(const sg::StationId id) {
        auto d = std::make_unique<dispatch::Desk>(*client, id, line->stations[ix(id)].layout);
        d->real_line = real_line();
        if (!line->stations[ix(id)].shapes.empty()) d->shapes = &line->stations[ix(id)].shapes;
        d->hint_ends = hint_ends;
        d->can_report = takes_cases();
        return d;
    }

    // --- The cases of wrong signals (case_desk.hpp)

    // The server on a real route's line keeps them, from the wire's level 11 on.
    [[nodiscard]] bool takes_cases() const {
        return remote && on_line && real_line() && client && client->hello().knows(11) && server && server->state() == ServerConnection::State::up;
    }
    [[nodiscard]] dispatch::CaseDesk::Host case_host() {
        dispatch::CaseDesk::Host host;
        host.line = line;
        host.remote = takes_cases() ? remote.get() : nullptr;
        host.client = client.get();
        host.station = station;
        host.records = records;
        host.trainer = !embedded;
        host.line_of = [this](const std::string& hash) -> std::shared_ptr<const sim::Line> {
            if (local_line && local_line->infra->hash == hash) return local_line;
            for (const auto& choice : lines)
                if (auto loaded = sim::load_line(choice.file); loaded.ok() && loaded.line->infra->hash == hash) return loaded.line;
            return nullptr;
        };
        if (options.routes.open && route_root[0] != 0)
            host.build = [open = options.routes.open, root = path_of(route_root)](const std::string& route) {
                std::string note;
                return open(root, route, note);
            };
        return host;
    }
    // «Продолжить в тренажёре»: the simulator of this process on a copy of the line, from the moment looked at.
    void go_on(dispatch::CaseReview::GoOn on) {
        if (on_line) disconnect();
        playing.clear();
        next_input = 0;
        adopt(on.simulator->line_ptr(), false);
        on_route.clear();
        role = sg::Role::dsp;
        const auto at = infra().station(on.station);
        station = at != sg::StationId::none ? at : static_cast<sg::StationId>(0);
        paused = true;
        speed = 1;
        // The seats were people's of the server: this station is the person's now, the others are the automation's.
        for (std::size_t i = 0; i < infra().stations.size(); ++i) {
            sim::SimAction a;
            a.kind = sim::SimAction::Kind::set_control;
            a.object = infra().stations[i].name;
            const bool own = static_cast<sg::StationId>(i) == station;
            a.control = own ? sg::Control::dsp : sg::Control::nobody;
            a.user = own ? sim::player_user : 0;
            on.simulator->act(std::move(a));
        }
        const std::string from = on.from;
        start(std::move(on.simulator));
        steps = 1; // the seats' actions take a tick
        cases.close_review();
        say(trf("A copy goes on from %s. It stands: «Продолжить» or a step runs it. A train that stood is held; where on its section a train was, and its stops, are not known.", from.c_str()), Tone::ok);
    }

    // This console's seat: a ДСП at a station, or the ДНЦ. A new session, as a console that has just connected.
    void drop_windows() {
        ++windows_serial;
        desk.reset();
        line_desk.reset();
        hump.reset();
        graph.reset();
        selector.reset();
        client.reset();
    }

    // The consoles' windows on a session: the simulator's, or a seat's on a server's line.
    void make_windows(sg::Session& on, const sg::Role r) {
        client = std::make_unique<dispatch::Client>(on);
        const auto* yard = r == sg::Role::hump ? infra().hump_of(station) : nullptr;
        if (yard) {
            hump = std::make_unique<dispatch::HumpDesk>(*client, *yard, line->stations[ix(station)].layout);
            hump->desk.real_line = real_line();
            hump->desk.hint_ends = hint_ends;
            hump->ask = [this](const sg::HumpAsk& ask) { if (remote) remote->ask_hump(ask); };
            if (!hump_view_read && !options.layouts.empty()) {
                std::error_code ec;
                hump_blocks = fs::exists(hump_file(), ec);
            }
            hump_view_read = true;
            hump->set_blocks(hump_blocks);
        } else if (r == sg::Role::dsp) desk = make_desk(station);
        else line_desk = std::make_unique<dispatch::LineDesk>(*client);
        graph = std::make_unique<dispatch::GraphDesk>(*client);
        selector = std::make_unique<dispatch::SelectorDesk>(*client);
        relayout = true;
        use_saved = true;
        // The last one gets the focus.
        front = {"###object", "###sim", "###queue", "###journal", r == sg::Role::dnc ? "###line" : "###station"};
    }

    void seat(const sg::Role r, const sg::StationId s) {
        role = r;
        station = r == sg::Role::dsp ? s : sg::StationId::none;
        remember_route();
        drop_windows();
        session = std::make_unique<sim::LocalSession>(*simulator, r, station);
        make_windows(*session, r);
    }

    // A simulator in place of the one that ran: the consoles connect anew.
    void start(std::unique_ptr<sim::Simulator> fresh) {
        drop_windows();
        session.reset();
        simulator = std::move(fresh);
        timetable.begin(line, simulator.get());
        carry = 0.0;
        steps = 0;
        if (role == sg::Role::dsp && (station == sg::StationId::none || ix(station) >= infra().stations.size())) station = static_cast<sg::StationId>(0);
        seat(role, station);
    }

    // --- The trainer's lines

    [[nodiscard]] fs::path line_file() const { return options.layouts / "trainer-line.txt"; }

    // The simulator's line from now on; one of the trainer's own files is opened again at the next start.
    void adopt(const std::shared_ptr<const sim::Line>& other, const bool remember = true) {
        if (other == local_line && other == line) return;
        drop_windows();
        line = other;
        local_line = other;
        if (remember) on_route.clear();
        if (options.layouts.empty() || !remember) return;
        std::error_code ec;
        fs::remove(route_file(), ec); // one of the trainer's own lines is the last one now
        fs::create_directories(options.layouts, ec);
        (void)write_file(line_file(), other->file);
    }

    // Another of the trainer's lines, its scenario from the start.
    void choose_line(const LineChoice& choice) {
        auto loaded = sim::load_line(choice.file);
        if (!loaded.ok()) {
            say(trf("%s: %s", utf8(choice.file.filename()).c_str(), loaded.error.c_str()), Tone::error);
            return;
        }
        playing.clear();
        next_input = 0;
        adopt(loaded.line);
        role = sg::Role::dsp;
        // The station the scenario gives to the person.
        station = static_cast<sg::StationId>(0);
        for (const auto& hold : line->scenario.controls)
            if (hold.control == sg::Control::dsp && hold.user == sim::player_user)
                if (const auto id = infra().station(hold.station); id != sg::StationId::none) {
                    station = id;
                    break;
                }
        paused = false;
        speed = 1;
        start(std::make_unique<sim::Simulator>(line, line->scenario));
        say(trf("Training line «%s»: its scenario is started", line->name.c_str()), Tone::ok);
    }

    // --- A real route as the trainer's line

    [[nodiscard]] fs::path root_file() const { return options.layouts / "rts-root.txt"; }
    // The route open last and the station the person sat at (two lines); none: a trainer's own line was.
    [[nodiscard]] fs::path route_file() const { return options.layouts / "rts-route.txt"; }

    // The route and the seat are opened again at the next start.
    void remember_route() {
        if (on_route.empty() || options.layouts.empty() || !line || !simulator) return;
        std::error_code ec;
        fs::create_directories(options.layouts, ec);
        if (route_root[0] != 0) (void)write_file(root_file(), route_root);
        const std::string seat_name = role == sg::Role::dsp && station != sg::StationId::none && ix(station) < infra().stations.size() ? infra().at(station).name : std::string();
        (void)write_file(route_file(), on_route + "\n" + seat_name);
    }

    // The route's line with the person at one of its stations: the one asked for, else the first.
    // ... and with the route's timetable: its file in the layouts' folder (made where there is none), the
    // line's running times, the scenario that runs its trains (dispatch/timetable_desk.hpp).
    [[nodiscard]] std::shared_ptr<const sim::Line> seated(const std::shared_ptr<const sim::Line>& built, const std::string& seat,
                                                          const std::optional<std::int32_t> start_s = {}) {
        auto own = std::make_shared<sim::Line>(*built);
        const auto& in = *own->infra;
        if (in.stations.empty()) return own;
        const auto asked = in.station(seat);
        own->scenario.controls.push_back({asked != sg::StationId::none ? in.at(asked).name : in.stations.front().name, sg::Control::dsp, sim::player_user});
        route_base = built;
        route_base_seat = seat;
        timetable.route(*own, options.layouts, own->name, start_s);
        return own;
    }

    void take_route(const std::shared_ptr<const sim::Line>& built, const std::string& note, const std::string& seat_name,
                    const std::optional<std::int32_t> start_s = {}) {
        playing.clear();
        next_input = 0;
        adopt(seated(built, seat_name, start_s), false);
        on_route = line->name;
        role = sg::Role::dsp;
        station = static_cast<sg::StationId>(0);
        for (const auto& hold : line->scenario.controls)
            if (const auto id = infra().station(hold.station); id != sg::StationId::none) station = id;
        paused = false;
        speed = 1;
        start(std::make_unique<sim::Simulator>(line, line->scenario));
        say(note, Tone::ok);
    }

    void ask_route() {
        if (!options.routes.open || route_job.valid()) return;
        route_error.clear();
        route_asked = route_name;
        route_job = std::async(std::launch::async, [open = options.routes.open, root = path_of(route_root), name = std::string(route_name)] {
            RouteJob job;
            job.line = open(root, name, job.note);
            return job;
        });
    }

    // «Маршрут RTS как учебная линия»: the game's folder, its routes, the one to open.
    void route_window() {
        if (route_job.valid() && route_job.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            auto done = route_job.get();
            if (!done.line.ok()) {
                route_error = done.line.error;
                route_open = true;
            } else if (simulator && !on_line) { // (a server's line taken meanwhile: the route is dropped)
                // The seat: the station named before, when the route has it; else its first.
                const auto& in = *done.line.line->infra;
                if (in.station(route_seat) == sg::StationId::none) std::snprintf(route_seat, sizeof route_seat, "%s", in.stations.empty() ? "" : in.stations.front().name.c_str());
                route_built = std::move(done);
                route_built_name = route_asked;
                if (route_auto) {
                    route_auto = false;
                    start_route();
                    return;
                }
                route_open = true;
            }
        }
        if (!route_open) return;
        const bool busy = route_job.valid();
        bool open = true;
        ImGui::SetNextWindowPos(work_centre(), ImGuiCond_Appearing, {0.5f, 0.5f});
        ImGui::SetNextWindowSize({640.0f, 0.0f}, ImGuiCond_Always);
        if (begin_floating((std::string(tr("A route of RTS as the training line")) + "###route").c_str(), &open,
                         ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoCollapse)) {
            ui::wrapped_text(tr("The trainer reads the route's own track and signals from the game's folder and builds the line, the stations' "
                                "diagrams and the interlocking's routes, as the server does. Nothing is written into the game's folder; the trains "
                                "are the trainer's («Тренажёр» → «Поезда»)."));
            if (!route_error.empty()) banner(Tone::error, nullptr, route_error);
            else if (busy) banner(Tone::info, nullptr, trf("Route «%s» is being read and its line built...", route_asked.c_str()));
            ImGui::BeginDisabled(busy);
            ImGui::TextUnformatted(tr("The game's folder (the one that holds ROUTES)"));
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::InputText("##root", route_root, sizeof route_root)) route_listed = false;
            if (!route_listed) {
                route_names = options.routes.list ? options.routes.list(path_of(route_root)) : std::vector<std::string>{};
                route_listed = true;
            }
            ImGui::TextUnformatted(tr("Its routes (the folders of ROUTES with a track database)"));
            if (route_names.empty()) {
                ImGui::TextDisabled("%s", tr("no routes are found in this folder"));
            } else {
                const float row = ImGui::GetTextLineHeightWithSpacing();
                const float rows = static_cast<float>(std::min<std::size_t>(route_names.size(), 8));
                if (ImGui::BeginChild("##routes", {0.0f, rows * row + ImGui::GetStyle().WindowPadding.y * 2.0f}, ImGuiChildFlags_Borders)) {
                    for (const auto& name : route_names)
                        if (ImGui::Selectable(name.c_str(), name == route_name)) std::snprintf(route_name, sizeof route_name, "%s", name.c_str());
                }
                ImGui::EndChild();
            }
            ImGui::EndDisabled();
            // The route is built: the station to sit at, then the trainer starts on it.
            const bool built = route_built && route_built_name == route_name && !busy;
            if (built) {
                banner(Tone::ok, nullptr, route_built->note);
                ImGui::TextUnformatted(tr("Your seat: the DSP of which station (it can be changed later in «Тренажёр» → «Моё место»)"));
                const auto& stations = route_built->line.line->infra->stations;
                const float row = ImGui::GetTextLineHeightWithSpacing();
                const float rows = static_cast<float>(std::min<std::size_t>(stations.size(), 8));
                if (ImGui::BeginChild("##seats", {0.0f, rows * row + ImGui::GetStyle().WindowPadding.y * 2.0f}, ImGuiChildFlags_Borders)) {
                    for (const auto& s : stations)
                        if (ImGui::Selectable(s.name.c_str(), s.name == route_seat)) std::snprintf(route_seat, sizeof route_seat, "%s", s.name.c_str());
                }
                ImGui::EndChild();
            }
            const float half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) / 2.0f;
            bool started = false;
            if (built) {
                ImGui::BeginDisabled(route_seat[0] == 0);
                if (ImGui::Button(trf("Start: the DSP of %s", route_seat).c_str(), {half, 0.0f})) started = true;
                ImGui::EndDisabled();
            } else {
                ImGui::BeginDisabled(busy || route_root[0] == 0 || route_name[0] == 0);
                if (ImGui::Button(route_name[0] != 0 ? trf("Open route «%s»", route_name).c_str() : tr("Open the route"), {half, 0.0f})) ask_route();
                ImGui::EndDisabled();
            }
            ImGui::SameLine();
            if (ImGui::Button(tr("Close"), {half, 0.0f})) open = false;
            if (started) {
                ImGui::End();
                start_route();
                return;
            }
        }
        ImGui::End();
        if (!open) route_open = false;
    }

    // The built route becomes the trainer's line, the person at the station chosen.
    void start_route() {
        if (!route_built) return;
        const auto built = std::move(*route_built);
        route_built.reset();
        route_open = false;
        take_route(built.line.line, built.note, route_seat);
    }

    // The line a recording or a snapshot was made on: this one, or another of the trainer's
    // lines with that track (the file's `infra`); null: none of them.
    [[nodiscard]] std::shared_ptr<const sim::Line> line_of(const core::json5::Value& file) const {
        const auto* v = file.find("infra");
        const std::string hash = v && v->is_string() ? v->string : std::string();
        if (hash.empty() || hash == line->infra->hash) return line;
        for (const auto& choice : lines)
            if (auto loaded = sim::load_line(choice.file); loaded.ok() && loaded.line->infra->hash == hash) return loaded.line;
        return nullptr;
    }

    void step_once() {
        while (next_input < playing.size() && playing[next_input].tick <= simulator->tick()) simulator->replay(playing[next_input++]);
        const auto& out = simulator->step();
        session->on_step(out);
        if (!playing.empty() && simulator->tick() >= play_end) {
            const bool same = simulator->hash() == play_hash;
            say(same ? trf("Recording «%s» is played to its end: the state is the recorded one (hash %s)", play_name.c_str(), play_hash.c_str())
                     : trf("Recording «%s» is played to its end, but the state differs from the recorded one: the model has changed, or commands were given while it played",
                           play_name.c_str()),
                same ? Tone::ok : Tone::error);
            playing.clear();
            next_input = 0;
        }
    }

    // --- Files

    void save(const bool snapshot) {
        if (!simulator) {
            // The server writes it and sends its text: the file is made here when it comes (pump_server).
            if (!on_line || !remote) return;
            sim::SaveAsk ask;
            ask.snapshot = snapshot;
            ask.title = record_title;
            remote->save(ask);
            say(snapshot ? tr("The snapshot is asked of the server...") : tr("The recording is asked of the server..."));
            return;
        }
        std::error_code ec;
        fs::create_directories(records, ec);
        const fs::path file = records / ((snapshot ? "snapshot-" : "recording-") + stamp() + ".json5");
        const std::string text = snapshot ? sim::write_snapshot(*simulator) : sim::write_recording(sim::make_recording(*simulator, record_title), *simulator);
        if (!write_file(file, text)) {
            say(trf("Cannot write %s", utf8(file).c_str()), Tone::error);
            return;
        }
        say(snapshot ? trf("The snapshot is saved: %s", utf8(file).c_str())
                     : trf("The recording is saved: %s (%d commands and actions, state hash %s)", utf8(file).c_str(),
                           static_cast<int>(simulator->inputs().size()), simulator->hash().c_str()),
            Tone::ok);
        files_at = -100.0;
    }

    // --- A server's line

    [[nodiscard]] fs::path server_file() const { return options.layouts / "server.txt"; }
    [[nodiscard]] fs::path sound_file() const { return options.layouts / "sound.txt"; }

    void read_sound() {
        if (options.layouts.empty()) return;
        if (const auto text = read_file(sound_file())) sound = dispatch::sound_settings_from(*text);
    }
    void write_sound() {
        if (options.layouts.empty()) return;
        std::error_code ec;
        fs::create_directories(options.layouts, ec);
        (void)write_file(sound_file(), dispatch::sound_settings_text(sound));
    }
    // The bells of this seat, once a frame. A paused trainer is silent: its time stands.
    void ring(const double time) {
        bells_ringing = {};
        const bool known = client && (simulator || client->mirror.valid);
        if (known && !(simulator && paused)) {
            bells_ringing = dispatch::calls_now(client->voice);
            const auto coming = approach_watch.step(infra(), &state(), role == sg::Role::dsp ? station : sg::StationId::none, time);
            bells_ringing.approach = coming.approach;
            bells_ringing.home = coming.home;
        }
        if (options.sound) options.sound->play(bells_ringing, sound);
    }
    // The selector's voice, once a frame: the microphone while a talk button
    // is held, to the server; the others' talks the server relayed, to the
    // sound. Only on a server that carries the voice (Hello::voice): a
    // trainer's bots say nothing and hear nothing.
    void carry_voice(const double time) {
        if (selector) {
            if (!selector_open && selector->speaking()) selector->release();
            selector->sound = options.sound ? std::optional<dispatch::VoiceSound>(options.sound->voice_sound()) : std::nullopt;
        }
        if (!options.sound) return;
        const bool up = on_line && remote && server && server->state() == ServerConnection::State::up;
        const bool carried = up && client && client->hello().people && client->hello().voice;
        const auto in = up ? server->take_voice() : std::vector<dispatch::VoicePacket>{};
        const bool talking = carried && ((selector && selector->speaking()) || script_talk);
        const auto out = options.sound->voice(talking, carried ? in : std::vector<dispatch::VoicePacket>{}, sound, time);
        if (carried)
            for (const auto& packet : out) server->send_voice(packet);
    }

    // The last server's address and the name used there (never the password).
    void read_server_form() {
        if (options.layouts.empty()) return;
        const auto text = read_file(server_file());
        if (!text) return;
        std::istringstream lines(*text);
        std::string address, nick;
        std::getline(lines, address);
        std::getline(lines, nick);
        const auto trimmed = [](std::string t) {
            while (!t.empty() && (t.back() == 13 || t.back() == ' ')) t.pop_back();
            return t;
        };
        address = trimmed(address);
        nick = trimmed(nick);
        if (!address.empty()) std::snprintf(connect_address, sizeof connect_address, "%s", address.c_str());
        if (!nick.empty()) std::snprintf(connect_nick, sizeof connect_nick, "%s", nick.c_str());
    }

    void connect(ServerAsk ask) {
        if (!options.layouts.empty()) {
            std::error_code ec;
            fs::create_directories(options.layouts, ec);
            std::string kept = ask.address;
            kept += char(10);
            kept += ask.nick;
            kept += char(10);
            (void)write_file(server_file(), kept);
        }
        connect_error.clear();
        if (on_line) drop_windows(); // a connection anew: the old seat's windows go with its session
        remote.reset();
        server = options.connector ? options.connector(ask) : nullptr;
        connect_at = ImGui::GetTime();
    }

    // Back to the simulator of this process.
    void disconnect() {
        if (embedded) return; // none there
        drop_windows();
        remote.reset();
        server.reset();
        on_line = false;
        wanted.reset();
        picker_open = false;
        connect_open = false;
        connect_error.clear();
        line = local_line;
        role = sg::Role::dsp;
        // The station the scenario gives to the person, as at the program's start.
        station = static_cast<sg::StationId>(0);
        for (const auto& hold : line->scenario.controls)
            if (hold.control == sg::Control::dsp && hold.user == sim::player_user)
                if (const auto id = infra().station(hold.station); id != sg::StationId::none) {
                    station = id;
                    break;
                }
        paused = false;
        speed = 1;
        start(std::make_unique<sim::Simulator>(line, line->scenario));
        say(tr("Disconnected from the server: the simulator of this program runs again"), Tone::ok);
    }

    void ask_seat(const sg::Role r, const sg::StationId s, std::vector<std::string> sections) {
        if (!on_line || !remote) return;
        sg::wire::SeatAsk ask;
        ask.role = r;
        ask.station = r != sg::Role::dnc ? s : sg::StationId::none;
        wanted_note.clear();
        if (r == sg::Role::dnc && sections.empty())
            for (const auto& section : line->sections) sections.push_back(section.name);
        ask.sections = sections;
        wanted = Wanted{r, r != sg::Role::dnc && s != sg::StationId::none ? infra().at(s).name : std::string(), std::move(sections)};
        remote->ask_seat(ask);
    }

    void leave_seat() {
        if (!on_line || !remote) return;
        sg::wire::SeatAsk ask;
        ask.leave = true;
        wanted.reset();
        remote->ask_seat(ask);
    }

    // The seat the server gave (or took back): the windows are made on its session.
    void remote_seated() {
        remote_serial = remote->serial();
        drop_windows();
        auto* on = remote->session();
        if (!on) return;
        role = on->hello().you.role;
        station = role != sg::Role::dnc ? on->hello().station : sg::StationId::none;
        make_windows(*on, role);
        picker_open = false;
    }

    // Once a frame, before the consoles' own pump.
    void pump_server(const double time) {
        if (!server) return;
        const auto link = server->state();
        const auto give_up = [&](std::string why) {
            connect_error = std::move(why);
            remote.reset();
            server.reset();
            connect_open = true;
        };
        if (!remote) {
            if (link == ServerConnection::State::connecting) return;
            if (link != ServerConnection::State::up) {
                give_up(server->error());
                return;
            }
            remote = std::make_unique<sim::RemoteLink>(server->wire());
            remote_serial = 0;
        }
        remote->pump();
        if (remote->line() == nullptr) {
            // Not on the line yet: its files are still to come, or do not read here.
            if (!remote->error().empty()) give_up(remote->error());
            else if (link != ServerConnection::State::up) give_up(server->error());
            return;
        }
        if (simulator || line != remote->line()) {
            // The server's line has come: the simulator of this process steps aside.
            drop_windows();
            session.reset();
            simulator.reset();
            playing.clear();
            next_input = 0;
            line = remote->line();
            on_line = true;
            connect_open = false;
            message.clear();
            // A seat may come with the line, in the same pump: the server gives a console
            // back the seat it kept for it (testers 2026-12-22: a ДСП back after a crash saw
            // only the seats' window, his station marked as his). It is taken below.
            remote_serial = 0;
            pick_sections.assign(line->sections.size(), 0);
            if (wanted) {
                // The seat of before the connection broke, or the one asked on the command line.
                const auto id = wanted->role != sg::Role::dnc ? infra().station(wanted->station) : sg::StationId::none;
                if (wanted->role == sg::Role::hump && !(id != sg::StationId::none && infra().hump_of(id))) {
                    // An older server's line, or a map with no hump there.
                    wanted_note = trf("this server has no hump's console at «%s»", wanted->station.c_str());
                    wanted.reset();
                } else if (wanted->role == sg::Role::dnc || id != sg::StationId::none) ask_seat(wanted->role, id, wanted->sections);
                else wanted.reset();
            }
        }
        if (remote->serial() != remote_serial) remote_seated();
        if (auto saved = remote->take_saved()) {
            std::error_code ec;
            fs::create_directories(records, ec);
            const fs::path file = records / ((saved->snapshot ? "snapshot-" : "recording-") + stamp() + ".json5");
            if (!write_file(file, saved->text)) say(trf("Cannot write %s", utf8(file).c_str()), Tone::error);
            else say(saved->snapshot ? trf("The snapshot is saved: %s", utf8(file).c_str()) : trf("The server's recording is saved: %s", utf8(file).c_str()), Tone::ok);
            files_at = -100.0;
        }
        if (time - rate_at >= 2.0) {
            const auto now = remote->counts().bytes_in;
            rate_kbs = rate_at > 0.0 && now >= rate_bytes ? static_cast<double>(now - rate_bytes) / 1000.0 / (time - rate_at) : 0.0;
            rate_bytes = now;
            rate_at = time;
        }
    }

    void banner(const Tone tone, const char* lead, const std::string& text) {
        std::vector<dispatch::Block> blocks(1);
        blocks[0].kind = "banner";
        blocks[0].tone = tone;
        if (lead) blocks[0].lead = lead;
        blocks[0].text = text;
        dispatch::Context context;
        context.fonts = &fonts;
        dispatch::draw_blocks(blocks, context);
    }

    // «Подключение к серверу»: the form, the connection's state, what went wrong.
    void connect_window() {
        const bool busy = server && (!on_line || !remote || remote->line() == nullptr) && server->state() != ServerConnection::State::lost;
        const bool lost = on_line && server && remote && server->state() == ServerConnection::State::lost;
        if (lost || (on_line && !server)) connect_open = true;
        if (!connect_open && !busy && connect_error.empty()) return;
        bool open = true;
        ImGui::SetNextWindowPos(work_centre(), ImGuiCond_Appearing, {0.5f, 0.5f});
        ImGui::SetNextWindowSize({560.0f, 0.0f}, ImGuiCond_Always);
        if (begin_floating((std::string(tr("Connection to a server")) + "###connect").c_str(), &open, ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoCollapse)) {
            if (lost) banner(Tone::error, nullptr, trf("The connection is lost: %s. The windows show the last state.", server->error().c_str()));
            else if (!connect_error.empty()) banner(Tone::error, nullptr, trf("Not connected: %s", connect_error.c_str()));
            else if (busy) banner(Tone::info, nullptr, remote ? tr("Logged in: the server's line is being read...") : tr("Connecting..."));
            ImGui::BeginDisabled(busy);
            ImGui::TextUnformatted(tr("The server's address (host or host:port; the port is 800 when none)"));
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::InputText("##address", connect_address, sizeof connect_address);
            ImGui::TextUnformatted(tr("Your name on the server (up to 15 characters)"));
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::InputText("##nick", connect_nick, sizeof connect_nick);
            ImGui::TextUnformatted(tr("The dispatcher's password (not needed on the server's own computer)"));
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::InputText("##password", connect_password, sizeof connect_password, ImGuiInputTextFlags_Password);
            ImGui::EndDisabled();
            const float half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) / 2.0f;
            ImGui::BeginDisabled(busy || connect_address[0] == 0 || connect_nick[0] == 0);
            if (ImGui::Button(on_line ? tr("Connect again") : tr("Connect"), {half, 0.0f})) connect(ServerAsk{connect_address, connect_nick, connect_password});
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (!simulator) {
                if (ImGui::Button(tr("Back to the simulator"), {half, 0.0f})) {
                    ImGui::End();
                    disconnect();
                    return;
                }
            } else if (ImGui::Button(busy ? tr("Cancel (the connection)") : tr("Close"), {half, 0.0f})) {
                open = false;
            }
            ui::wrapped_hint(tr("The server keeps a line for the consoles when it is started with --signalling-line. Until the line has come, the simulator of this program runs on."));
        }
        ImGui::End();
        if (!open && simulator) {
            connect_open = false;
            connect_error.clear();
            // The form closed while the connection was being made: it is dropped.
            if (server) {
                remote.reset();
                server.reset();
            }
        }
    }

    // «Место на линии»: the seats of a server's line, who sits where.
    void seat_picker() {
        if (!on_line || !remote || !server || remote->line() == nullptr) return;
        const bool must = client == nullptr; // no seat yet: the window stays
        if (!must && !picker_open) return;
        const auto& in = infra();
        const auto& people = remote->people();
        const auto dsp_at = [&](const sg::StationId id) -> const sg::wire::Person* {
            for (const auto& p : people)
                if (p.seated && p.role == sg::Role::dsp && p.station == id) return &p;
            return nullptr;
        };
        const auto hump_at = [&](const sg::StationId id) -> const sg::wire::Person* {
            for (const auto& p : people)
                if (p.seated && p.role == sg::Role::hump && p.station == id) return &p;
            return nullptr;
        };
        const auto dnc_of = [&](const std::string& section) -> const sg::wire::Person* {
            for (const auto& p : people)
                if (p.seated && p.role == sg::Role::dnc && std::find(p.sections.begin(), p.sections.end(), section) != p.sections.end()) return &p;
            return nullptr;
        };
        ImGui::SetNextWindowPos(work_centre(), ImGuiCond_Appearing, {0.5f, 0.5f});
        ImGui::SetNextWindowSize({640.0f, 0.0f}, ImGuiCond_Always);
        bool open = true;
        if (begin_floating((std::string(tr("A seat on the line")) + "###seat_picker").c_str(), must ? nullptr : &open, ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoCollapse)) {
            ui::wrapped_text(trf("Server %s · the line «%s» · you are %s", server->address().c_str(), line->name.c_str(), remote->my_name().c_str()).c_str());
            if (const auto why = !remote->seat_refusal().empty() ? remote->seat_refusal() : wanted_note; !why.empty()) banner(Tone::error, tr("The seat is not given:"), why);
            if (remote->seat_pending()) ImGui::TextDisabled("%s", tr("the server is asked for the seat..."));
            // The hump yards of the line; a line without them (an older server's too) has none of this.
            if (!in.humps.empty()) {
                ImGui::SeparatorText(tr("A hump yard's DSPG: one person a hump"));
                if (ImGui::BeginTable("##hump_seats", 3, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg)) {
                    ImGui::TableSetupColumn(tr("Station"), ImGuiTableColumnFlags_WidthFixed, 130.0f);
                    ImGui::TableSetupColumn(tr("Who sits there"), ImGuiTableColumnFlags_WidthStretch);
                    ImGui::TableSetupColumn("##sit", ImGuiTableColumnFlags_WidthFixed, 170.0f);
                    for (std::size_t i = 0; i < in.humps.size(); ++i) {
                        const auto id = in.humps[i].station;
                        const auto* who = hump_at(id);
                        const bool mine = who && who->user == remote->me();
                        ImGui::TableNextRow();
                        ImGui::TableNextColumn();
                        ImGui::AlignTextToFramePadding();
                        ImGui::TextUnformatted(in.at(id).name.c_str());
                        ImGui::TableNextColumn();
                        ImGui::AlignTextToFramePadding();
                        if (mine) ImGui::TextUnformatted(tr("you (this seat)"));
                        else if (who) ImGui::TextUnformatted(who->name.c_str());
                        else ImGui::TextDisabled("%s", tr("free: the station's DSP has the hump"));
                        ImGui::TableNextColumn();
                        ImGui::PushID(static_cast<int>(i));
                        ImGui::BeginDisabled((who != nullptr && !mine) || remote->seat_pending());
                        if (ImGui::Button(tr("Sit as its DSPG"), {-FLT_MIN, 0.0f})) ask_seat(sg::Role::hump, id, {});
                        ImGui::EndDisabled();
                        ImGui::PopID();
                    }
                    ImGui::EndTable();
                }
            }
            ImGui::SeparatorText(tr("A station's DSP: one person a station"));
            if (ImGui::BeginTable("##dsp_seats", 3, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg)) {
                ImGui::TableSetupColumn(tr("Station"), ImGuiTableColumnFlags_WidthFixed, 130.0f);
                ImGui::TableSetupColumn(tr("Who sits there"), ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn("##sit", ImGuiTableColumnFlags_WidthFixed, 170.0f);
                ImGui::TableHeadersRow();
                for (std::size_t i = 0; i < in.stations.size(); ++i) {
                    const auto id = static_cast<sg::StationId>(i);
                    const auto* who = dsp_at(id);
                    const bool mine = who && who->user == remote->me();
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextUnformatted(in.stations[i].name.c_str());
                    ImGui::TableNextColumn();
                    ImGui::AlignTextToFramePadding();
                    if (mine) ImGui::TextUnformatted(tr("you (this seat)"));
                    else if (who) ImGui::TextUnformatted(who->name.c_str());
                    else ImGui::TextDisabled("%s", tr("free: the automation or a bot"));
                    ImGui::TableNextColumn();
                    ImGui::PushID(static_cast<int>(i));
                    // His own seat may be asked again: the server gives it back as it is.
                    ImGui::BeginDisabled((who != nullptr && !mine) || remote->seat_pending());
                    if (ImGui::Button(tr("Sit as its DSP"), {-FLT_MIN, 0.0f})) ask_seat(sg::Role::dsp, id, {});
                    ImGui::EndDisabled();
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
            ImGui::SeparatorText(tr("The DNC: one person a section"));
            if (pick_sections.size() != line->sections.size()) pick_sections.assign(line->sections.size(), 0);
            bool any = false;
            for (std::size_t i = 0; i < line->sections.size(); ++i) {
                const auto& section = line->sections[i];
                const auto* who = dnc_of(section.name);
                const bool mine = who && who->user == remote->me();
                const bool taken = who && !mine;
                // One section: nothing to choose between.
                if (line->sections.size() == 1 && !taken) pick_sections[i] = 1;
                std::string stations;
                for (const auto id : section.stations) stations += (stations.empty() ? "" : ", ") + in.at(id).name;
                bool ticked = !taken && pick_sections[i] != 0;
                ImGui::PushID(static_cast<int>(i));
                ImGui::BeginDisabled(taken);
                if (ImGui::Checkbox("##tick", &ticked)) pick_sections[i] = ticked ? 1 : 0;
                ImGui::EndDisabled();
                ImGui::PopID();
                ImGui::SameLine();
                ui::wrapped_text((trf("section «%s»: %s", section.name.c_str(), stations.c_str()) + " · " +
                                  (mine ? std::string(tr("you (this seat)")) : who ? trf("the DNC is %s", who->name.c_str()) : std::string(tr("no DNC: the server answers requests"))))
                                     .c_str());
                any = any || (!taken && pick_sections[i] != 0);
            }
            ImGui::BeginDisabled(!any || remote->seat_pending());
            if (ImGui::Button(tr("Sit as the DNC of the ticked sections"), {ImGui::GetContentRegionAvail().x, 0.0f})) {
                std::vector<std::string> sections;
                for (std::size_t i = 0; i < line->sections.size(); ++i) {
                    const auto* who = dnc_of(line->sections[i].name);
                    if (pick_sections[i] != 0 && !(who && who->user != remote->me())) sections.push_back(line->sections[i].name);
                }
                ask_seat(sg::Role::dnc, sg::StationId::none, std::move(sections));
            }
            ImGui::EndDisabled();
            if (line->sections.size() > 1) ui::wrapped_hint(tr("One person may hold several sections: tick every one you take."));
            ui::wrapped_hint(tr("A DSP's seat gives the station's window; its routes become yours by «Запросить управление» and the DNC's directive (the server's own where nobody sits as the DNC)."));
            ImGui::SeparatorText(tr("On the line now"));
            if (people.empty()) ImGui::TextDisabled("%s", tr("nobody yet"));
            for (const auto& p : people) {
                std::string seat_text = tr("no seat yet");
                if (p.seated && p.role == sg::Role::dsp && p.station != sg::StationId::none) seat_text = trf("DSP of %s", in.at(p.station).name.c_str());
                else if (p.seated && p.role == sg::Role::hump && p.station != sg::StationId::none) seat_text = trf("DSPG of %s", in.at(p.station).name.c_str());
                else if (p.seated) {
                    std::string sections;
                    for (const auto& section : p.sections) sections += (sections.empty() ? "" : ", ") + section;
                    seat_text = trf("the DNC of %s", sections.c_str());
                }
                ImGui::BulletText("%s", (p.name + (p.user == remote->me() ? std::string(" (") + tr("you") + ")" : std::string()) + ": " + seat_text).c_str());
            }
            const float half = embedded ? ImGui::GetContentRegionAvail().x : (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) / 2.0f;
            ImGui::BeginDisabled(must);
            if (ImGui::Button(tr("Leave my seat"), {half, 0.0f})) leave_seat();
            ImGui::EndDisabled();
            if (!embedded) {
                ImGui::SameLine();
                if (ImGui::Button(tr("Disconnect: back to the simulator"), {half, 0.0f})) {
                    ImGui::End();
                    disconnect();
                    return;
                }
            }
        }
        ImGui::End();
        if (!open) picker_open = false;
    }

    // The seat a recording or a snapshot was made at: the ДНЦ's when a person
    // sat there, else the station the person held (or took first).
    void seat_of(const sim::Simulator& s, const std::vector<sim::Input>* inputs) {
        const auto& in = s.infra();
        const auto& st = s.world().state();
        if (s.dnc() == "player") {
            role = sg::Role::dnc;
            return;
        }
        for (std::size_t i = 0; i < st.stations.size(); ++i)
            if (st.stations[i].control == sg::Control::dsp && st.stations[i].user == sim::player_user) {
                role = sg::Role::dsp;
                station = static_cast<sg::StationId>(i);
                return;
            }
        if (!inputs) return;
        for (const auto& input : *inputs) {
            if (!input.action) continue;
            if (input.action->kind == sim::SimAction::Kind::dnc && input.action->object == "player") {
                role = sg::Role::dnc;
                return;
            }
            if (input.action->kind == sim::SimAction::Kind::set_control && input.action->user == sim::player_user)
                if (const auto id = in.station(input.action->object); id != sg::StationId::none) {
                    role = sg::Role::dsp;
                    station = id;
                    return;
                }
        }
    }

    // A recording (played from its start) or a snapshot (the simulator goes on from it).
    bool open_file(const fs::path& file, const sg::Tick until, const bool at_once, const bool own_seat = true) {
        const auto text = read_file(file);
        if (!text) {
            say(trf("Cannot read %s", utf8(file).c_str()), Tone::error);
            return false;
        }
        const std::string name = utf8(file.filename());
        if (dispatch::CaseDesk::looks_like_case(*text)) {
            cases.look(*text, name);
            return true;
        }
        const auto parsed = core::json5::parse(*text);
        // A file of another of the trainer's lines: that line is taken with it. One of no line
        // known here is read on this one, which says how its track differs.
        auto on = line;
        if (!on_line && !embedded && parsed.ok() && parsed.value->is_object())
            if (auto other = line_of(*parsed.value)) on = std::move(other);
        if (parsed.ok() && parsed.value->is_object() && parsed.value->find("inputs")) {
            auto read = sim::read_recording(*text, *on);
            if (!read.ok()) {
                say(trf("%s: %s", name.c_str(), read.error.c_str()), Tone::error);
                return false;
            }
            std::string error;
            auto fresh = sim::start_from(read.recording->start, on, error);
            if (!fresh) {
                say(trf("%s: %s", name.c_str(), error.c_str()), Tone::error);
                return false;
            }
            adopt(on);
            if (own_seat) seat_of(*fresh, &read.recording->inputs);
            start(std::move(fresh));
            playing = std::move(read.recording->inputs);
            next_input = 0;
            while (next_input < playing.size() && playing[next_input].tick < simulator->tick()) ++next_input;
            play_end = read.recording->end_tick;
            play_hash = read.recording->end_hash;
            play_name = read.recording->title.empty() ? name : read.recording->title;
            say(trf("Recording «%s» is being played: %d commands and actions, to %s", play_name.c_str(), static_cast<int>(playing.size()),
                    sg::clock_text(play_end, simulator->start_s()).c_str()));
            if (at_once) {
                const sg::Tick stop_at = until != 0 ? std::min(until, play_end) : play_end;
                while (simulator->tick() < stop_at) step_once();
                paused = true;
            } else {
                paused = false;
            }
            return true;
        }
        std::string error;
        auto fresh = sim::read_snapshot(*text, on, error);
        if (!fresh) {
            say(trf("%s: %s", name.c_str(), error.c_str()), Tone::error);
            return false;
        }
        playing.clear();
        next_input = 0;
        adopt(on);
        if (own_seat) seat_of(*fresh, nullptr);
        start(std::move(fresh));
        say(trf("The snapshot %s is loaded: %s", name.c_str(), sg::clock_text(simulator->tick(), simulator->start_s()).c_str()), Tone::ok);
        return true;
    }

    void scan_files(const double time) {
        if (time - files_at < 2.0) return;
        files_at = time;
        files.clear();
        std::error_code ec;
        std::vector<std::pair<fs::file_time_type, fs::path>> found;
        for (const auto& entry : fs::directory_iterator(records, ec)) {
            if (!entry.is_regular_file(ec) || entry.path().extension() != ".json5") continue;
            found.emplace_back(entry.last_write_time(ec), entry.path());
        }
        std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        for (std::size_t i = 0; i < found.size() && i < 12; ++i) files.push_back({found[i].second, utf8(found[i].second.filename())});
    }

    // --- The seats

    // A capture's step on the simulator's own window: dnc:bot|none,
    // control:<station>:nobody|bot|dc|you, request:<station>, ring:dnc|<station>,
    // save:recording|snapshot, seat:dnc|<station>, far:on|off[:<station>] (routes to a far signal).
    void scripted(const std::string& step) {
        const auto colon = step.find(':');
        if (colon == std::string::npos) return;
        const std::string what = step.substr(0, colon), rest = step.substr(colon + 1);
        const auto& in = infra();
        if (what == "dnc") {
            sim::SimAction a;
            a.kind = sim::SimAction::Kind::dnc;
            a.object = rest;
            act(std::move(a));
        } else if (what == "control") {
            const auto last = rest.rfind(':');
            if (last == std::string::npos) return;
            const std::string name = rest.substr(0, last), holder = rest.substr(last + 1);
            const auto id = in.station(name);
            if (id == sg::StationId::none) return;
            sim::SimAction a;
            a.kind = sim::SimAction::Kind::set_control;
            a.object = name;
            a.control = holder == "nobody" ? sg::Control::nobody : holder == "dc" ? sg::Control::dc : sg::Control::dsp;
            a.user = holder == "bot" ? sim::dsp_bot_user + static_cast<std::uint32_t>(ix(id)) : holder == "you" ? sim::player_user : 0;
            act(std::move(a));
        } else if (what == "request") {
            sim::SimAction a;
            a.kind = sim::SimAction::Kind::bot_request;
            a.object = rest;
            act(std::move(a));
        } else if (what == "far") {
            const auto of = rest.find(':');
            for (const auto& s : in.stations) {
                if (of != std::string::npos && s.name != rest.substr(of + 1)) continue;
                sim::SimAction a;
                a.kind = sim::SimAction::Kind::compound;
                a.object = s.name;
                a.on = rest.substr(0, of) == "on";
                act(std::move(a));
            }
        } else if (what == "line") {
            // line:<a file's name>: «Файл» → «Учебная линия».
            for (const auto& choice : lines)
                if (utf8(choice.file.filename()) == rest) {
                    choose_line(choice);
                    break;
                }
        } else if (what == "route") {
            // route:window opens «Маршрут RTS…»; route:<name> opens that route of the folder there and
            // starts on it; route:pick:<name> builds it and stays at the choice of the seat.
            route_open = true;
            if (rest != "window") {
                const bool pick = rest.starts_with("pick:");
                std::snprintf(route_name, sizeof route_name, "%s", rest.c_str() + (pick ? 5 : 0));
                route_auto = !pick;
                ask_route();
            }
        } else if (what == "ring") {
            if (session && simulator) session->ring_from(rest == "dnc" ? sg::StationId::none : in.station(rest));
            selector_open = true;
        } else if (what == "voice") {
            // voice:call:<station>, voice:answer:<station>|dnc, voice:join, voice:all;
            // voice:talk:<station>|dnc holds the talk button until voice:release:<station>|dnc;
            // voice:tone:on|off puts a tone in place of the microphone.
            const auto second = rest.find(':');
            const std::string verb = rest.substr(0, second), where = second == std::string::npos ? std::string() : rest.substr(second + 1);
            const auto at = where.empty() || where == "dnc" ? sg::StationId::none : in.station(where);
            using K = sg::VoiceAction::Kind;
            if (verb == "tone") {
                if (options.sound) options.sound->test_tone(where != "off");
            } else {
                const K k = verb == "call" ? K::call : verb == "answer" ? K::answer : verb == "join" ? K::join_channel : verb == "all" ? K::call_all : K::talk;
                if (k == K::talk) script_talk = verb != "release";
                if (client) client->session.voice(sg::VoiceAction{k, at, verb != "release"});
            }
            selector_open = true;
        } else if (what == "save") {
            save(rest == "snapshot");
        } else if (what == "seat") {
            // After this frame's windows, as the window's own list does it: the seat left keeps its layout whole.
            if (rest == "dnc") seat_asked = {sg::Role::dnc, sg::StationId::none};
            else if (const auto id = in.station(rest); id != sg::StationId::none) seat_asked = {sg::Role::dsp, id};
        } else if (what == "menu") {
            show_file_menu = rest == "file"; // a capture of the «Файл» menu
        } else if (what == "reverse") {
            // reverse:<number>: the «Поезда» list's «сменить направление» (a shunting move brought back).
            sim::SimAction a;
            a.kind = sim::SimAction::Kind::reverse_train;
            a.number = rest;
            act(std::move(a));
        } else if (what == "train") {
            chosen_train = rest; // train:<number>: chosen in the «Поезда» list
        } else if (what == "stand") {
            // stand:<number>:<cars>:<left|right>:<a section>: a locomotive with so many cars, held there, its head that way.
            const auto first = rest.find(':'), second = rest.find(':', first == std::string::npos ? first : first + 1), third = rest.find(':', second == std::string::npos ? second : second + 1);
            if (first == std::string::npos || second == std::string::npos || third == std::string::npos) return;
            sim::SimAction a;
            a.kind = sim::SimAction::Kind::add_train;
            a.number = a.train.number = rest.substr(0, first);
            a.train.kind = 3;
            a.train.cars = std::atoi(rest.substr(first + 1, second - first - 1).c_str());
            a.train.dir = rest.substr(second + 1, third - second - 1) == "left" ? std::int8_t{-1} : std::int8_t{+1};
            a.train.where = rest.substr(third + 1);
            a.train.speed_kmh = 15;
            a.train.held = true;
            act(std::move(a));
        } else if (what == "go") {
            // go:<number>: let go, and it runs by the shunting signals.
            for (const auto kind : {sim::SimAction::Kind::shunting_train, sim::SimAction::Kind::hold_train}) {
                sim::SimAction a;
                a.kind = kind;
                a.number = rest;
                a.on = kind == sim::SimAction::Kind::shunting_train;
                act(std::move(a));
            }
        } else if (what == "couple") {
            // couple:<number>: the list's «Прицепка».
            sim::SimAction a;
            a.kind = sim::SimAction::Kind::couple_train;
            a.number = rest;
            act(std::move(a));
        } else if (what == "order") {
            // order:<number>:<cars>: the list's «Проехать N ваг. и встать».
            const auto colon = rest.find(':');
            if (colon == std::string::npos) return;
            sim::SimAction a;
            a.kind = sim::SimAction::Kind::order_train;
            a.number = rest.substr(0, colon);
            a.cars = std::atoi(rest.c_str() + colon + 1);
            act(std::move(a));
        } else if (what == "uncouple") {
            // uncouple:<number>:<cars>:<left|right>: so many of its cars are left standing.
            const auto first = rest.find(':'), second = rest.find(':', first == std::string::npos ? first : first + 1);
            if (first == std::string::npos || second == std::string::npos) return;
            sim::SimAction a;
            a.kind = sim::SimAction::Kind::uncouple_train;
            a.number = rest.substr(0, first);
            a.cars = std::atoi(rest.substr(first + 1, second - first - 1).c_str());
            a.side = rest.substr(second + 1) == "left" ? std::int8_t{-1} : std::int8_t{+1};
            act(std::move(a));
        }
    }

    void change_seat(const sg::Role r, const sg::StationId s) {
        if (!simulator) {
            ask_seat(r, s, {});
            return;
        }
        if (r == role && s == station) return;
        const auto& st = state();
        // What the person leaves is nobody's again: the automation runs it.
        if (role == sg::Role::dsp && station != sg::StationId::none) {
            const auto& old = st.stations[ix(station)];
            if (old.control == sg::Control::dsp && old.user == sim::player_user) {
                sim::SimAction a;
                a.kind = sim::SimAction::Kind::set_control;
                a.object = infra().at(station).name;
                a.control = sg::Control::nobody;
                act(std::move(a));
            }
        }
        if (role == sg::Role::dnc && r != sg::Role::dnc) {
            for (std::size_t i = 0; i < st.stations.size(); ++i)
                if (st.stations[i].control == sg::Control::dc) {
                    sim::SimAction a;
                    a.kind = sim::SimAction::Kind::set_control;
                    a.object = infra().stations[i].name;
                    a.control = sg::Control::nobody;
                    act(std::move(a));
                }
            sim::SimAction a;
            a.kind = sim::SimAction::Kind::dnc;
            a.object = "none";
            act(std::move(a));
        }
        if (r == sg::Role::dnc) {
            sim::SimAction a;
            a.kind = sim::SimAction::Kind::dnc;
            a.object = "player";
            act(std::move(a));
        }
        seat(r, s);
        if (paused) steps += 1; // the seat's own actions take a tick
    }

    // --- The windows

    // The ДСП's windows and the ДНЦ's differ: each seat's layout is its own file.
    [[nodiscard]] const char* role_key() const { return role == sg::Role::dnc ? "dnc" : role != sg::Role::hump ? "dsp" : hump_blocks ? "hump-blocks" : "hump"; }
    [[nodiscard]] fs::path layout_file(const std::string& key) const { return options.layouts / ("layout-1-" + key + ".ini"); }

    // The hump's console stands as a block one: that file is there. Its windows lie otherwise then, by a layout of its own.
    [[nodiscard]] fs::path hump_file() const { return options.layouts / "hump-blocks.txt"; }
    bool hump_blocks = false, hump_view_read = false;
    void hump_look() {
        if (!hump || hump->by_blocks() == hump_blocks) return;
        hump_blocks = hump->by_blocks();
        relayout = use_saved = true;
        front = {"###object", "###journal", "###hump", "###station"};
        if (options.layouts.empty()) return;
        std::error_code ec;
        fs::create_directories(options.layouts, ec);
        if (hump_blocks) (void)write_file(hump_file(), "the hump's console: a block one\n");
        else fs::remove(hump_file(), ec);
    }

    void write_layout() {
        if (options.layouts.empty() || layout_role.empty() || frames < 4) return;
        std::error_code ec;
        fs::create_directories(options.layouts, ec);
        // ImGui opens the file by a UTF-8 name.
        ImGui::SaveIniSettingsToDisk(utf8(layout_file(layout_role)).c_str());
        ImGui::GetIO().WantSaveIniSettings = false;
    }

    void between_frames() {
        if (resort_at >= 0 && frames >= resort_at) {
            resort_at = -1;
            sort_tabs();
        }
        if (options.layouts.empty()) return;
        register_console_settings(); // before the file is read: the console's own lines in it
        const std::string key = role_key();
        if (key != layout_role) {
            write_layout(); // the seat left: its layout as it stood
            ImGui::ClearIniSettings();
            dispatch::panels().mini_placed = false; // this seat's file says where its own is
            layout_role = key;
            layout_restored = false;
            layout_midway = frames > 0;
            std::error_code ec;
            if (const auto file = layout_file(key); fs::exists(file, ec)) {
                ImGui::LoadIniSettingsFromDisk(utf8(file).c_str());
                layout_restored = true;
                if (layout_midway) {
                    // ImGui docks the windows shown a frame ago at once and the others as they come, which
                    // loses the file's order of the tabs: it is put back once all of them stand.
                    tab_order.clear();
                    auto& settings = GImGui->SettingsWindows;
                    for (auto* s = settings.begin(); s != nullptr; s = settings.next_chunk(s))
                        if (s->DockId != 0 && s->DockOrder >= 0) tab_order[s->ID] = s->DockOrder;
                    resort_at = frames + 3;
                }
            }
            ImGui::GetIO().WantSaveIniSettings = false;
        } else if (ImGui::GetIO().WantSaveIniSettings) {
            write_layout();
        }
    }

    // Between frames: the tabs of every place in `tab_order`.
    void sort_tabs() {
        std::vector<ImGuiTabBar*> bars;
        for (ImGuiWindow* w : GImGui->Windows)
            if (w->DockNode && w->DockNode->TabBar && std::find(bars.begin(), bars.end(), w->DockNode->TabBar) == bars.end())
                bars.push_back(w->DockNode->TabBar);
        const auto order = [&](const ImGuiTabItem& tab) {
            const auto it = tab.Window ? tab_order.find(tab.Window->ID) : tab_order.end();
            return it == tab_order.end() ? INT_MAX : it->second;
        };
        for (auto* bar : bars)
            std::stable_sort(bar->Tabs.begin(), bar->Tabs.end(), [&](const ImGuiTabItem& x, const ImGuiTabItem& y) { return order(x) < order(y); });
    }

    void lay_out(const ImGuiID dockspace, const ImVec2 size) {
        dispatch::panels().mini_placed = false; // it finds its place beside the graph anew
        ImGui::DockBuilderRemoveNode(dockspace);
        ImGui::DockBuilderAddNode(dockspace, ImGuiDockNodeFlags_DockSpace);
        ImGui::DockBuilderSetNodeSize(dockspace, size);
        ImGuiID bar = 0, rest = 0, right = 0, middle = 0, right_top = 0, right_bottom = 0, bottom = 0, centre = 0, queue = 0, journal = 0;
        ImGui::DockBuilderSplitNode(dockspace, ImGuiDir_Up, std::clamp(strip_height / std::max(1.0f, size.y), 0.03f, 0.5f), &bar, &rest);
        if (role == sg::Role::hump && hump_blocks) {
            // A block console: the field, its shelf along the whole of the bottom, the rest in a column beside the field.
            ImGuiID shelf = 0;
            ImGui::DockBuilderSplitNode(rest, ImGuiDir_Down, std::clamp(shelf_height / std::max(1.0f, size.y - strip_height), 0.1f, 0.5f), &shelf, &rest);
            ImGui::DockBuilderSplitNode(rest, ImGuiDir_Right, std::clamp(380.0f / std::max(1.0f, size.x), 0.1f, 0.4f), &right, &centre);
            ImGui::DockBuilderSplitNode(right, ImGuiDir_Up, 0.5f, &right_top, &right_bottom);
            tab_order.clear();
            const std::pair<const char*, ImGuiID> places[] = {{"###commands", bar},     {"###station", centre}, {"###sorting", centre}, {"###graph", centre},        {"###hump", shelf},
                                                              {"###object", right_top}, {"###queue", right_top}, {"###sim", right_top},  {"###journal", right_bottom}};
            for (const auto& [name, node] : places) {
                ImGui::DockBuilderDockWindow(name, node);
                tab_order[ImHashStr(name)] = static_cast<int>(tab_order.size());
            }
            resort_at = frames + 3;
            for (const auto id : {bar, shelf})
                if (auto* node = ImGui::DockBuilderGetNode(id))
                    node->LocalFlags |= ImGuiDockNodeFlags_NoTabBar | ImGuiDockNodeFlags_NoWindowMenuButton | ImGuiDockNodeFlags_NoCloseButton;
            ImGui::DockBuilderFinish(dockspace);
            return;
        }
        ImGui::DockBuilderSplitNode(rest, ImGuiDir_Right, std::clamp(430.0f / std::max(1.0f, size.x), 0.1f, 0.6f), &right, &middle);
        // The hump's windows need the height: what is about an object and the server lies under the diagram there.
        const bool at_hump = role == sg::Role::hump;
        if (at_hump) right_top = right_bottom = right;
        else ImGui::DockBuilderSplitNode(right, ImGuiDir_Up, 0.5f, &right_top, &right_bottom);
        const float rest_h = std::max(1.0f, size.y - strip_height);
        ImGui::DockBuilderSplitNode(middle, ImGuiDir_Down, std::clamp(270.0f / rest_h, 0.1f, 0.6f), &bottom, &centre);
        ImGui::DockBuilderSplitNode(bottom, ImGuiDir_Left, 0.55f, &queue, &journal);
        // The tabs of a place in this order (windows already shown would else keep theirs before the new ones).
        tab_order.clear();
        const auto dock = [&](const char* name, const ImGuiID node) {
            ImGui::DockBuilderDockWindow(name, node);
            tab_order[ImHashStr(name)] = static_cast<int>(tab_order.size());
        };
        dock("###commands", bar);
        if (role == sg::Role::dnc) dock("###line", centre);
        dock("###station", centre);
        if (at_hump) dock("###sorting", centre);
        dock("###graph", centre);
        if (at_hump) {
            dock("###hump", right);
            right_top = right_bottom = journal;
        }
        if (role == sg::Role::dnc) dock("###line_alerts", right_top);
        dock("###object", right_top);
        dock("###sim", right_bottom);
        if (role == sg::Role::dnc) dock("###line_trains", queue);
        dock("###queue", queue);
        if (role == sg::Role::dnc) dock("###line_journal", journal);
        dock("###journal", journal);
        resort_at = frames + 3;
        if (auto* node = ImGui::DockBuilderGetNode(bar))
            node->LocalFlags |= ImGuiDockNodeFlags_NoTabBar | ImGuiDockNodeFlags_NoWindowMenuButton | ImGuiDockNodeFlags_NoCloseButton;
        ImGui::DockBuilderFinish(dockspace);
    }

    double frame_dt = 0.0;    // this frame's real time
    bool case_shown = false;  // a case was looked at a frame ago
    bool leave_asked = false; // «Отключиться» of the menu: done after the frame's windows

    bool menu_bar() {
        bool open = true;
        if (!(embedded ? ImGui::BeginMenuBar() : ImGui::BeginMainMenuBar())) return open;
        if (std::exchange(show_file_menu, false)) ImGui::OpenPopup(tr("File"));
        if (ImGui::BeginMenu(tr("File"))) {
            if (!embedded && ImGui::MenuItem(tr("Start the scenario anew"), nullptr, false, simulator != nullptr)) {
                playing.clear();
                next_input = 0;
                start(std::make_unique<sim::Simulator>(line, line->scenario));
                say(tr("The scenario is started anew"), Tone::ok);
            }
            // The trainer's other lines: the one chosen starts its own scenario.
            if (!embedded && lines.size() > 1 && ImGui::BeginMenu(tr("Training line"), simulator != nullptr)) {
                const LineChoice* asked = nullptr;
                for (const auto& choice : lines) {
                    const bool current = local_line && utf8(choice.file.stem()) == local_line->file;
                    if (ImGui::MenuItem(choice.label.c_str(), nullptr, current) && !current) asked = &choice;
                }
                ImGui::EndMenu();
                if (asked) choose_line(*asked);
            }
            // A real route of the game in place of them.
            if (!embedded && options.routes.open && ImGui::MenuItem(tr("A route of RTS..."), nullptr, false, simulator != nullptr)) route_open = true;
            if (!embedded) ImGui::Separator();
            if (ImGui::MenuItem(tr("Save a recording"), nullptr, false, simulator || client)) save(false);
            if (ImGui::MenuItem(tr("Save a snapshot"), nullptr, false, simulator || client)) save(true);
            ImGui::Separator();
            if (ImGui::MenuItem(tr("Report a wrong signal…"), nullptr, false, takes_cases())) cases.report({});
            if (ImGui::MenuItem(tr("Wrong signals: the cases…"))) cases.show_list();
            ImGui::Separator();
            if (embedded) {
                if (ImGui::MenuItem(tr("A seat on the line..."), nullptr, false, on_line && client)) picker_open = true;
                ImGui::Separator();
            } else if (net_menu || on_line) {
                if (ImGui::MenuItem(tr("Connect to a server..."), nullptr, false, !on_line)) connect_open = true;
                if (ImGui::MenuItem(tr("A seat on the line..."), nullptr, false, on_line && client)) picker_open = true;
                if (ImGui::MenuItem(tr("Disconnect: back to the simulator"), nullptr, false, on_line)) leave_asked = true;
                ImGui::Separator();
            }
            // The game's window: closed, the seat on the line stays this console's.
            if (ImGui::MenuItem(embedded ? tr("Hide the console's window") : tr("Quit"))) open = false;
            ImGui::EndMenu();
        }
        if (script_menu == "view") {
            // A capture's script: «Вид» opened as a click on it would.
            ImGui::OpenPopup(tr("View"));
            script_menu.clear();
        }
        if (ImGui::BeginMenu(tr("View"))) {
            if (ImGui::MenuItem(tr("Lay the windows out anew"))) {
                relayout = true;
                use_saved = false;
                dispatch::panels() = {};
            }
            // The panels a cross closes.
            auto& shown = dispatch::panels();
            const auto panel = [](const char* name, bool& on) {
                if (!ImGui::MenuItem(name, nullptr, on)) return;
                on = !on;
                ImGui::MarkIniSettingsDirty();
            };
            if (line_desk) {
                panel(tr("Trains on the line (a panel)"), shown.line_trains);
                panel(tr("The line's journal"), shown.line_journal);
            }
            if (diagram_desk()) panel(tr("The station's protocol (a panel)"), shown.journal);
            panel(tr("The line's mini-diagram (a window)"), shown.mini);
            panel(tr("The legend under a diagram"), shown.legend);
            ImGui::Separator();
            if (ImGui::MenuItem(tr("Hint a route's possible ends"), nullptr, hint_ends)) {
                hint_ends = !hint_ends;
                if (auto* d = diagram_desk()) d->hint_ends = hint_ends;
            }
            if (options.sound) {
                // The bells: the approach bell of one's own station, a neighbour's and the ДНЦ's calls.
                ImGui::Separator();
                if (!options.sound->device()) {
                    ImGui::BeginDisabled();
                    ImGui::MenuItem(options.sound->note().c_str());
                    ImGui::EndDisabled();
                } else {
                    if (ImGui::MenuItem(sound.on ? tr("Sound: on (the bells, the selector's voices)") : tr("Sound: off"))) {
                        sound.on = !sound.on;
                        write_sound();
                    }
                    int percent = static_cast<int>(std::lround(sound.volume * 100.0f));
                    ImGui::SetNextItemWidth(160.0f);
                    if (ImGui::SliderInt("##sound_volume", &percent, 0, 100, tr("Loudness of the bells: %d %%"))) sound.volume = static_cast<float>(percent) / 100.0f;
                    if (ImGui::IsItemDeactivatedAfterEdit()) write_sound();
                    int voices = static_cast<int>(std::lround(sound.voice_volume * 100.0f));
                    ImGui::SetNextItemWidth(260.0f);
                    if (ImGui::SliderInt("##voice_volume", &voices, 0, 200, tr("Loudness of the selector's voices: %d %%"))) sound.voice_volume = static_cast<float>(voices) / 100.0f;
                    if (ImGui::IsItemDeactivatedAfterEdit()) write_sound();
                }
                // The selector's microphone: which one, how loud; without one the console hears and cannot speak.
                const auto voice = options.sound->voice_sound();
                if (voice.microphones.empty()) {
                    ImGui::BeginDisabled();
                    ImGui::MenuItem(voice.note.empty() ? tr("Microphone: none found") : voice.note.c_str());
                    ImGui::EndDisabled();
                } else {
                    const std::string chosen = sound.microphone.empty() ? std::string(tr("the system's own")) : sound.microphone;
                    if (ImGui::BeginMenu(trf("Microphone: %s", chosen.c_str()).c_str())) {
                        if (ImGui::MenuItem(tr("the system's own"), nullptr, sound.microphone.empty())) {
                            sound.microphone.clear();
                            write_sound();
                        }
                        for (const auto& name : voice.microphones)
                            if (ImGui::MenuItem(name.c_str(), nullptr, sound.microphone == name)) {
                                sound.microphone = name;
                                write_sound();
                            }
                        ImGui::EndMenu();
                    }
                    if (!voice.note.empty()) {
                        ImGui::BeginDisabled();
                        ImGui::MenuItem(voice.note.c_str());
                        ImGui::EndDisabled();
                    }
                    int gain = static_cast<int>(std::lround(sound.microphone_gain * 100.0f));
                    ImGui::SetNextItemWidth(260.0f);
                    if (ImGui::SliderInt("##microphone_gain", &gain, 0, 300, tr("Loudness of the microphone: %d %%"))) sound.microphone_gain = static_cast<float>(gain) / 100.0f;
                    if (ImGui::IsItemDeactivatedAfterEdit()) write_sound();
                }
                if (ImGui::MenuItem(tr("Look for microphones again"))) options.sound->find_microphones();
            }
            ImGui::Separator();
            if (ImGui::MenuItem(tr("Selector"), "F6", selector_open)) selector_open = !selector_open;
            if (ImGui::MenuItem(tr("Train graph (ГИД)"))) front = {"###graph"};
            if (!embedded && simulator) {
                if (ImGui::MenuItem(tr("Timetable"), nullptr, timetable_open)) timetable_open = !timetable_open;
                if (ImGui::MenuItem(tr("The route's data"), nullptr, route_data_open)) route_data_open = !route_data_open;
            }
            ImGui::EndMenu();
        }
        if (!real_line() && ImGui::BeginMenu(tr("Simulator"))) {
            const bool mine = trainer_open() && (simulator || client);
            if (ImGui::MenuItem(paused ? tr("Resume") : tr("Pause"), tr("Space"), false, mine)) set_time(speed, !paused, 0);
            for (const int s : {1, 2, 5, 10})
                if (ImGui::MenuItem(trf("Speed ×%d", s).c_str(), nullptr, speed == s, mine)) set_time(s, paused, 0);
            ImGui::Separator();
            if (ImGui::MenuItem(tr("Step: 1 tick (0.1 s)"), nullptr, false, paused && mine)) set_time(speed, paused, 1);
            if (ImGui::MenuItem(tr("Step: 1 s"), nullptr, false, paused && mine)) set_time(speed, paused, sg::ticks_per_second);
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu(tr("Help"))) {
            if (ImGui::MenuItem(tr("How to work with the console"))) help_open = true;
            if (ImGui::MenuItem(tr("Symbols"))) legend_open = true;
            ImGui::EndMenu();
        }
        const std::string right = !line ? std::string() : on_line && server ? trf("server %s · %s", server->address().c_str(), line->name.c_str()) : trf("simulator · %s", line->name.c_str());
        const float w = ImGui::CalcTextSize(right.c_str()).x;
        // Only where it does not run over the menus (a narrow window of the game).
        if (const float at = ImGui::GetWindowWidth() - w - ImGui::GetStyle().WindowPadding.x - 4.0f; at > ImGui::GetCursorPosX() + 8.0f) {
            ImGui::SameLine(at);
            ImGui::TextDisabled("%s", right.c_str());
        }
        if (embedded) ImGui::EndMenuBar();
        else ImGui::EndMainMenuBar();
        return open;
    }

    // The time's run: the simulator's own, or asked of the server (its trainer's time is every console's, or the server's alone).
    void set_time(const int new_speed, const bool new_paused, const int new_steps) {
        if (simulator) {
            speed = new_speed;
            paused = new_paused;
            steps += new_steps;
        } else if (on_line && remote && client && trainer_open()) {
            sg::wire::ClockAsk ask;
            ask.speed = new_speed;
            ask.paused = new_paused;
            ask.steps = new_steps;
            remote->set_clock(ask);
        }
    }

    // The simulator's time: a strip of its own under the menu.
    // The same in the game's window: rows of that window, a row lower where its width ends.
    // A real line's time: the server's game time, read only.
    [[nodiscard]] std::string server_time_text() const {
        return trf("The server's game time %s · ×%d · %s", sg::clock_text(tick(), start_s(), true).c_str(), speed,
                   paused ? tr("stands (the time)") : tr("runs (the time)"));
    }

    void time_rows() {
        if (!client) return; // the window says itself what it waits for
        if (real_line()) {
            ImGui::PushStyleColor(ImGuiCol_Text, paused ? dispatch::tone_colour(Tone::warn) : ImGui::GetColorU32(ImGuiCol_Text));
            ui::wrapped_text(server_time_text().c_str());
            ImGui::PopStyleColor();
            return;
        }
        const bool mine = trainer_open();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(tr("The line's time (the server's):"));
        ImGui::BeginDisabled(!mine);
        ui::same_line_if_fits(170.0f);
        if (ImGui::Button(paused ? tr("Resume (Space)") : tr("Pause (Space)"), {170.0f, 0.0f})) set_time(speed, !paused, 0);
        for (const int s : {1, 2, 5, 10}) {
            ui::same_line_if_fits(40.0f);
            if (choice_button(("×" + std::to_string(s)).c_str(), speed == s, {40.0f, 0.0f})) set_time(s, paused, 0);
        }
        ImGui::BeginDisabled(!paused);
        ui::same_line_for(tr("Step: 1 tick (0.1 s)"));
        if (ImGui::Button(tr("Step: 1 tick (0.1 s)"))) set_time(speed, paused, 1);
        ui::same_line_for(tr("Step: 1 s"));
        if (ImGui::Button(tr("Step: 1 s"))) set_time(speed, paused, sg::ticks_per_second);
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        std::string text = trf("Game time %s · tick %llu", sg::clock_text(tick(), start_s(), true).c_str(), static_cast<unsigned long long>(tick()));
        text += " · ";
        text += paused ? tr("paused: commands act after «Продолжить» or a step") : trf("runs ×%d", speed);
        if (paused && trainer.queued > 0) text += trf(" · waiting for a step: %d", static_cast<int>(trainer.queued));
        text += std::string(" · ") + (mine ? tr("the time is everybody's here") : tr("the time is run by the server"));
        ImGui::PushStyleColor(ImGuiCol_Text, paused ? dispatch::tone_colour(Tone::warn) : ImGui::GetColorU32(ImGuiCol_Text));
        ui::same_line_if_fits(ImGui::CalcTextSize(text.c_str()).x);
        ImGui::AlignTextToFramePadding();
        ui::wrapped_text(text.c_str());
        ImGui::PopStyleColor();
    }

    void time_strip() {
        const ImGuiWindowFlags flags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDecoration;
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {8.0f, 4.0f});
        if (ImGui::BeginViewportSideBar("##sim_time", ImGui::GetMainViewport(), ImGuiDir_Up, ImGui::GetFrameHeight() + 8.0f, flags)) {
            ImGui::AlignTextToFramePadding();
            if (!simulator && !client) {
                // A server's line with no seat taken: its time is told to the seats.
                ImGui::TextDisabled("%s", on_line && remote && remote->line() ? tr("The line's time is shown once you sit at a seat.") : tr("Connecting to the server..."));
                ImGui::End();
                ImGui::PopStyleVar();
                return;
            }
            if (real_line()) {
                ImGui::PushStyleColor(ImGuiCol_Text, paused ? dispatch::tone_colour(Tone::warn) : ImGui::GetColorU32(ImGuiCol_Text));
                ImGui::TextUnformatted(server_time_text().c_str());
                ImGui::PopStyleColor();
                ImGui::End();
                ImGui::PopStyleVar();
                return;
            }
            const bool mine = trainer_open();
            ImGui::TextUnformatted(simulator ? tr("Simulator's time:") : tr("The line's time (the server's):"));
            ImGui::SameLine();
            ImGui::BeginDisabled(!mine);
            if (ImGui::Button(paused ? tr("Resume (Space)") : tr("Pause (Space)"), {170.0f, 0.0f})) set_time(speed, !paused, 0);
            for (const int s : {1, 2, 5, 10}) {
                ImGui::SameLine(0.0f, s == 1 ? 12.0f : 3.0f);
                if (choice_button(("×" + std::to_string(s)).c_str(), speed == s, {40.0f, 0.0f})) set_time(s, paused, 0);
            }
            ImGui::SameLine(0.0f, 12.0f);
            ImGui::BeginDisabled(!paused);
            if (ImGui::Button(tr("Step: 1 tick (0.1 s)"))) set_time(speed, paused, 1);
            ImGui::SameLine(0.0f, 3.0f);
            if (ImGui::Button(tr("Step: 1 s"))) set_time(speed, paused, sg::ticks_per_second);
            ImGui::EndDisabled();
            ImGui::EndDisabled();
            std::string text = trf("Game time %s · tick %llu", sg::clock_text(tick(), start_s(), true).c_str(), static_cast<unsigned long long>(tick()));
            text += " · ";
            text += paused ? tr("paused: commands act after «Продолжить» or a step") : trf("runs ×%d", speed);
            if (paused && trainer.queued > 0) text += trf(" · waiting for a step: %d", static_cast<int>(trainer.queued));
            if (!simulator) text += std::string(" · ") + (mine ? tr("the time is everybody's here") : tr("the time is run by the server"));
            ImGui::SameLine(0.0f, 16.0f);
            ImGui::PushStyleColor(ImGuiCol_Text, paused ? dispatch::tone_colour(Tone::warn) : ImGui::GetColorU32(ImGuiCol_Text));
            ImGui::TextUnformatted(text.c_str());
            ImGui::PopStyleColor();
        }
        ImGui::End();
        ImGui::PopStyleVar();
    }

    void seats_part() {
        const auto& in = infra();
        const auto& st = state();
        // Whose seat this is.
        const bool own = simulator != nullptr; // the simulator of this program: the person takes any seat by hand
        const bool open_menu = trainer_open();
        const sg::StationId own_station = client && client->hello().you.role != sg::Role::dnc ? client->hello().station : station;
        std::string mine = role == sg::Role::dnc ? std::string(tr("DNC of the section"))
                           : role == sg::Role::hump ? trf("DSPG of %s", in.at(own_station).name.c_str()) : trf("DSP of %s", in.at(own_station).name.c_str());
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(tr("My seat:"));
        ImGui::SameLine();
        if (!own) {
            if (role == sg::Role::dnc && on_line && remote) {
                std::string sections;
                for (const auto& section : remote->seat().sections) sections += (sections.empty() ? "" : ", ") + section;
                mine = trf("the DNC of %s", sections.c_str());
            }
            ImGui::TextUnformatted(mine.c_str());
            if (ImGui::Button(tr("A seat on the line..."), {ImGui::GetContentRegionAvail().x, 0.0f})) picker_open = true;
        } else if (ImGui::SetNextItemWidth(-FLT_MIN); ImGui::BeginCombo("##seat", mine.c_str())) {
            for (std::size_t i = 0; i < in.stations.size(); ++i) {
                const bool chosen = role == sg::Role::dsp && ix(station) == i;
                if (ImGui::Selectable(trf("DSP of %s", in.stations[i].name.c_str()).c_str(), chosen) && !chosen) {
                    change_seat(sg::Role::dsp, static_cast<sg::StationId>(i));
                    ImGui::EndCombo();
                    return;
                }
            }
            if (ImGui::Selectable(tr("DNC of the section"), role == sg::Role::dnc) && role != sg::Role::dnc) {
                change_seat(sg::Role::dnc, sg::StationId::none);
                ImGui::EndCombo();
                return;
            }
            ImGui::EndCombo();
        }
        // The ДНЦ.
        if (on_line && remote && line->sections.size() > 1) {
            // A server's line of several dispatch sections: each with its own ДНЦ, the person's own marked.
            ImGui::TextUnformatted(tr("The DNC by sections:"));
            for (const auto& section : line->sections) {
                const sg::wire::Person* who = nullptr;
                for (const auto& p : remote->people())
                    if (p.seated && p.role == sg::Role::dnc && std::find(p.sections.begin(), p.sections.end(), section.name) != p.sections.end()) who = &p;
                const bool me = who && who->user == remote->me();
                const bool my_section = role == sg::Role::dnc ? me : std::find(section.stations.begin(), section.stations.end(), own_station) != section.stations.end();
                std::string text = trf("section «%s»: %s", section.name.c_str(),
                                       me ? tr("you") : who ? who->name.c_str() : tr("no DNC: the server answers requests"));
                if (my_section && !me) text += std::string(" · ") + tr("your section");
                ui::wrapped_text(text.c_str());
            }
        } else {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(tr("The DNC on the line:"));
        ImGui::SameLine();
        if (role == sg::Role::dnc) {
            ImGui::TextUnformatted(tr("you"));
        } else if (!own && trainer.dnc == "player") {
            // A person, on a server's line.
            std::string names;
            if (on_line && remote)
                for (const auto& p : remote->people())
                    if (p.seated && p.role == sg::Role::dnc) names += (names.empty() ? "" : ", ") + p.name;
            ImGui::TextUnformatted(names.empty() ? tr("a person") : names.c_str());
        } else {
            const bool bot = trainer.dnc == "bot";
            ImGui::BeginDisabled(!open_menu);
            const auto set_dnc = [&](const char* who) {
                sim::SimAction a;
                a.kind = sim::SimAction::Kind::dnc;
                a.object = who;
                act(std::move(a));
            };
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::BeginCombo("##dnc", bot ? tr("a bot DNC") : tr("nobody: the server answers requests"))) {
                if (ImGui::Selectable(tr("nobody: the server answers requests"), !bot) && bot) set_dnc("none");
                if (ImGui::Selectable(tr("a bot DNC"), bot) && !bot) set_dnc("bot");
                ImGui::EndCombo();
            }
            ImGui::EndDisabled();
        }
        }
        // The rules.
        if (real_line()) {
            ui::wrapped_text((std::string(tr("Rules:")) + " " + (st.professional ? tr("«Профессиональные» (a switch is thrown in 3 s)") : tr("«Игровые» (a switch is thrown in 1 s)")) +
                              " · " + tr("the server's setting"))
                                 .c_str());
        } else {
        ImGui::TextUnformatted(tr("Rules:"));
        ImGui::BeginDisabled(!open_menu);
        const auto rules = [&](const bool professional) {
            sim::SimAction a;
            a.kind = sim::SimAction::Kind::rules;
            a.on = professional;
            act(std::move(a));
        };
        if (ImGui::RadioButton(tr("«Игровые» (a switch is thrown in 1 s)"), !st.professional) && st.professional) rules(false);
        if (ImGui::RadioButton(tr("«Профессиональные» (a switch is thrown in 3 s)"), st.professional) && !st.professional) rules(true);
        ImGui::EndDisabled();
        }
        // Routes past the first train signal: each station's setting. An older server has none.
        if (client && client->hello().knows(6)) {
            const auto set = [&](const std::size_t i, const bool on) {
                sim::SimAction a;
                a.kind = sim::SimAction::Kind::compound;
                a.object = in.stations[i].name;
                a.on = on;
                act(std::move(a));
            };
            std::string where;
            std::size_t on = 0;
            for (std::size_t i = 0; i < in.stations.size(); ++i)
                if (st.stations[i].compound) {
                    ++on;
                    where += (where.empty() ? "" : ", ") + in.stations[i].name;
                }
            if (on == 0) where = tr("off (a setting)");
            else if (on == in.stations.size()) where = tr("every station");
            if (real_line()) {
                ui::wrapped_text((std::string(tr("Routes to a far signal:")) + " " + where + " · " + tr("the server's setting")).c_str());
            } else {
                ui::wrapped_text(tr("Routes to a far signal:"));
                ImGui::BeginDisabled(!open_menu);
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (ImGui::BeginCombo("##far", where.c_str())) {
                    bool every = on == in.stations.size();
                    if (ImGui::Checkbox(tr("every station"), &every))
                        for (std::size_t i = 0; i < in.stations.size(); ++i)
                            if (st.stations[i].compound != every) set(i, every);
                    ImGui::Separator();
                    for (std::size_t i = 0; i < in.stations.size(); ++i) {
                        bool station_on = st.stations[i].compound;
                        ImGui::PushID(static_cast<int>(i));
                        if (ImGui::Checkbox(in.stations[i].name.c_str(), &station_on)) set(i, station_on);
                        ImGui::PopID();
                    }
                    ImGui::EndCombo();
                }
                ImGui::EndDisabled();
            }
        }
        // Who holds each station.
        if (ImGui::BeginTable("##holders", 2, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg)) {
            ImGui::TableSetupColumn(tr("Station"), ImGuiTableColumnFlags_WidthFixed, 132.0f);
            ImGui::TableSetupColumn(tr("Who sets its routes"), ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableHeadersRow();
            for (std::size_t i = 0; i < in.stations.size(); ++i) {
                const auto& s = st.stations[i];
                const bool my_station = role == sg::Role::dsp && ix(station) == i;
                const char* names[] = {tr("nobody: the automation"), tr("a bot DSP"), tr("central control (the DNC)"), tr("you, its DSP")};
                // 4: another person, on a server's line.
                int now = 0;
                if (s.control == sg::Control::dc) now = 2;
                else if (s.control == sg::Control::dsp) now = s.user == me() ? 3 : s.user >= sim::dsp_bot_user ? 1 : 4;
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                ui::wrapped_text(in.stations[i].name.c_str()); // a real route's names are long
                ImGui::TableNextColumn();
                ImGui::PushID(static_cast<int>(i));
                const char* brief[] = {real_line() ? tr("nobody (a station)") : tr("automation"), tr("a bot DSP"), tr("the DNC (central)"), tr("you, its DSP")};
                std::string shown = now == 4 ? trf("DSP %s", person_name(s.user).c_str()) : std::string(brief[now]);
                if (s.directive) shown += std::string(" · ") + tr("a directive waits");
                else if (s.request_user != 0) shown += std::string(" · ") + tr("a request waits");
                // A person's station is not taken by hand on a server's line: only the game's way.
                if (!own && (now >= 3 || !open_menu)) {
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextUnformatted(shown.c_str());
                    ImGui::PopID();
                    continue;
                }
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (ImGui::BeginCombo("##who", shown.c_str())) {
                    for (int k = 0; k < 4; ++k) {
                        if (k == 3 && (!my_station || !own)) continue;
                        if (ImGui::Selectable(names[k], k == now) && k != now) {
                            sim::SimAction a;
                            a.kind = sim::SimAction::Kind::set_control;
                            a.object = in.stations[i].name;
                            a.control = k == 0 ? sg::Control::nobody : k == 2 ? sg::Control::dc : sg::Control::dsp;
                            a.user = k == 1 ? sim::dsp_bot_user + static_cast<std::uint32_t>(i) : k == 3 ? sim::player_user : 0;
                            act(std::move(a));
                        }
                    }
                    if ((now == 0 || now == 2) && ImGui::Selectable(tr("a bot DSP comes and asks the DNC for control"))) {
                        sim::SimAction a;
                        a.kind = sim::SimAction::Kind::bot_request;
                        a.object = in.stations[i].name;
                        act(std::move(a));
                    }
                    ImGui::EndCombo();
                }
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        if (real_line())
            ui::wrapped_hint(tr("A station becomes yours the game's way: «Запросить управление» on the station's strip, the DNC's directive (the server's own where no DNC "
                                "sits), «Принять». A station nobody holds keeps the routes that were set."));
        else
        ui::wrapped_hint(own ? tr("By hand here, as the simulator's own action. The game's way: «Запросить управление» on the station's strip, the DNC's directive, «Принять».")
                             : tr("On a server's line a station becomes a person's only the game's way: «Запросить управление» on the station's strip, the DNC's directive, «Принять». "
                                  "By hand here: the automation, a bot or central control for a station nobody holds."));
    }

    void faults_part() {
        const auto& in = infra();
        const auto fault = [&](const sim::SimAction::Kind kind, const std::string& object, const bool on, const sg::LampFault lamp = sg::LampFault::none) {
            sim::SimAction a;
            a.kind = kind;
            a.object = object;
            a.on = on;
            a.lamp = lamp;
            act(std::move(a));
        };
        using K = sim::SimAction::Kind;
        const float w = ImGui::GetContentRegionAvail().x;
        if (!trainer_open()) {
            ui::wrapped_hint(tr("On this server the faults, the trains and the time are the server's alone."));
            return;
        }
        if (simulator) {
            if (trainer.link_up) {
                if (ImGui::Button(tr("Link to the server: break it"), {w, 0.0f})) fault(K::link, {}, false);
            } else if (ImGui::Button(tr("Link to the server: restore it"), {w, 0.0f})) {
                fault(K::link, {}, true);
            }
        } else {
            ui::wrapped_hint(tr("A fault switched on here is everybody's on the line: the server's journal names who did it."));
        }
        const auto* pick = desk && desk->selected() ? &*desk->selected() : nullptr;
        if (!pick || pick->kind == diagram::PickKind::train || pick->kind == diagram::PickKind::crossing) {
            ui::wrapped_hint(tr("Choose a section, a switch or a signal on the diagram (LMB): its faults are switched on here."));
        } else {
            const std::string key = desk->key_of(*pick);
            if (pick->kind == diagram::PickKind::section) {
                const auto id = in.section(key);
                ImGui::TextUnformatted(trf("Chosen on the diagram: section %s", pick->key.c_str()).c_str());
                if (id != sg::SectionId::none) {
                    const bool on = trainer.has_false_occupancy(id);
                    if (ImGui::Button(on ? tr("False occupancy: take it off") : tr("False occupancy: switch it on"), {w, 0.0f})) fault(K::false_occupancy, key, !on);
                }
            } else if (pick->kind == diagram::PickKind::switch_) {
                const auto id = in.sw(key);
                ImGui::TextUnformatted(trf("Chosen on the diagram: switch %s", pick->key.c_str()).c_str());
                if (id != sg::SwitchId::none) {
                    const bool lost = trainer.has_no_control(id);
                    if (ImGui::Button(lost ? tr("Loss of the position's control: restore it") : tr("Loss of the position's control: switch it on"), {w, 0.0f}))
                        fault(K::switch_control, key, !lost);
                    if (trainer.has_run_through(id)) {
                        if (ImGui::Button(tr("Run-through: repair the switch"), {w, 0.0f})) fault(K::repair_switch, key, true);
                    } else if (ImGui::Button(tr("Run-through: trail the switch (взрез)"), {w, 0.0f})) {
                        fault(K::run_through, key, true);
                    }
                }
            } else {
                const auto id = in.signal(key);
                ImGui::TextUnformatted(trf("Chosen on the diagram: signal %s", pick->key.c_str()).c_str());
                if (id != sg::SignalId::none) {
                    const auto lamp = trainer.lamp(id);
                    if (choice_button(tr("Lamp burnt out: a permissive one"), lamp == sg::LampFault::permissive, {w, 0.0f})) fault(K::lamp_fault, key, true, sg::LampFault::permissive);
                    if (choice_button(tr("Lamp burnt out: the red one"), lamp == sg::LampFault::red, {w, 0.0f})) fault(K::lamp_fault, key, true, sg::LampFault::red);
                    ImGui::BeginDisabled(lamp == sg::LampFault::none);
                    if (ImGui::Button(tr("Replace the lamps"), {w, 0.0f})) fault(K::lamp_fault, key, true, sg::LampFault::none);
                    ImGui::EndDisabled();
                }
            }
        }
        // What is switched on now.
        int shown = 0;
        const auto row = [&](const std::string& text, const K kind, const std::string& object) {
            ImGui::PushID(shown++);
            if (ImGui::SmallButton(tr("take off"))) fault(kind, object, kind == K::repair_switch || kind == K::lamp_fault, sg::LampFault::none);
            ImGui::SameLine();
            ImGui::PushStyleColor(ImGuiCol_Text, dispatch::tone_colour(Tone::warn));
            ui::wrapped_text(text.c_str());
            ImGui::PopStyleColor();
            ImGui::PopID();
        };
        ImGui::SeparatorText(tr("Switched on now"));
        const auto where = [&](const sg::StationId id) { return id == sg::StationId::none ? std::string() : in.at(id).name + ": "; };
        for (std::size_t i = 0; i < in.sections.size(); ++i)
            if (trainer.has_false_occupancy(static_cast<sg::SectionId>(i)))
                row(where(in.sections[i].station) + trf("false occupancy of %s", in.sections[i].name.c_str()), K::false_occupancy, in.sections[i].key);
        for (std::size_t i = 0; i < in.switches.size(); ++i) {
            const auto id = static_cast<sg::SwitchId>(i);
            if (trainer.has_no_control(id)) row(where(in.switches[i].station) + trf("switch %s: no control of its position", in.switches[i].number.c_str()), K::switch_control, in.switches[i].key);
            if (trainer.has_run_through(id)) row(where(in.switches[i].station) + trf("switch %s: run through", in.switches[i].number.c_str()), K::repair_switch, in.switches[i].key);
        }
        for (std::size_t i = 0; i < in.signals.size(); ++i)
            if (const auto lamp = trainer.lamp(static_cast<sg::SignalId>(i)); lamp != sg::LampFault::none)
                row(where(in.signals[i].station) + (lamp == sg::LampFault::red ? trf("signal %s: the red lamp has burnt out", in.signals[i].name.c_str())
                                                                               : trf("signal %s: a permissive lamp has burnt out", in.signals[i].name.c_str())),
                    K::lamp_fault, in.signals[i].key);
        if (!trainer.link_up) {
            ImGui::PushStyleColor(ImGuiCol_Text, dispatch::tone_colour(Tone::error));
            ui::wrapped_text(tr("the link to the server is lost: the console shows the last state, commands do not go"));
            ImGui::PopStyleColor();
            ++shown;
        }
        if (shown == 0) ImGui::TextDisabled("%s", tr("no faults"));
    }

    // The scenario's tasks: each with what is asked and whether it is done, and when.
    void tasks_part() {
        for (std::size_t i = 0; i < trainer.tasks.size(); ++i) {
            const auto& t = trainer.tasks[i];
            const bool done = t.done != 0;
            const bool late = done && t.by_s != 0 && start_s() + static_cast<std::int64_t>(t.done / sg::ticks_per_second) > t.by_s;
            const std::string by = t.by_s != 0 ? sg::clock_text(0, t.by_s) : std::string();
            ImGui::PushStyleColor(ImGuiCol_Text, done ? dispatch::tone_colour(late ? Tone::warn : Tone::ok) : ImGui::GetColorU32(ImGuiCol_Text));
            ui::wrapped_text((std::to_string(i + 1) + ". " + t.text).c_str());
            ImGui::PopStyleColor();
            const std::string state = done ? (late ? trf("done at %s, later than asked (by %s)", sg::clock_text(t.done, start_s()).c_str(), by.c_str())
                                                   : trf("done at %s", sg::clock_text(t.done, start_s()).c_str()))
                                      : !by.empty() ? trf("not done yet; to be done by %s", by.c_str())
                                                    : std::string(tr("not done yet"));
            ui::wrapped_hint(state.c_str());
        }
    }

    void trains_part() {
        const auto& in = infra();
        const auto train_action = [&](const sim::SimAction::Kind kind, const std::string& train, const bool on) {
            sim::SimAction a;
            a.kind = kind;
            a.number = train;
            a.on = on;
            act(std::move(a));
        };
        using K = sim::SimAction::Kind;
        if (!trainer_open()) {
            ui::wrapped_hint(tr("On this server the faults, the trains and the time are the server's alone."));
            return;
        }
        const float rows = std::min<float>(static_cast<float>(trainer.trains.size()), 6.0f) + 1.3f;
        if (ImGui::BeginTable("##trains", 3, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY, {0.0f, rows * ImGui::GetTextLineHeightWithSpacing() + 6.0f})) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn(tr("Train"), ImGuiTableColumnFlags_WidthFixed, 62.0f);
            ImGui::TableSetupColumn(tr("Where"), ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn(tr("State (a train's)"), ImGuiTableColumnFlags_WidthFixed, 150.0f);
            ImGui::TableHeadersRow();
            for (const auto& t : trainer.trains) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                const bool is_chosen = chosen_train == t.number;
                // Cars with no locomotive run no way: no arrow.
                if (ImGui::Selectable(((!t.loco ? "  " : t.dir > 0 ? "→ " : "← ") + t.number).c_str(), is_chosen, ImGuiSelectableFlags_SpanAllColumns)) chosen_train = t.number;
                ImGui::TableNextColumn();
                if (t.section != sg::SectionId::none && ix(t.section) < in.sections.size()) {
                    const auto& section = in.at(t.section);
                    const std::string where_text = section.station != sg::StationId::none ? in.at(section.station).name + ", " + section.name
                                        : section.stretch != sg::StretchId::none ? in.at(section.stretch).name + ", " + in.at(section.stretch).tracks[section.stretch_track].name
                                                                                 : section.name;
                    ImGui::TextUnformatted(where_text.c_str());
                }
                ImGui::TableNextColumn();
                std::string what = !t.loco    ? trf("%d car(s), no loco", static_cast<int>(t.cars))
                                   : t.held   ? tr("held by the simulator")
                                   : t.dwelling ? tr("a station stop")
                                   : t.speed_kmh == 0 ? tr("stands")
                                                      : trf("%d km/h", static_cast<int>(t.speed_kmh));
                if (t.shunting) what += std::string(", ") + tr("shunting (a train)");
                if (t.loco && t.cars > 0) what += ", " + trf("%d car(s)", static_cast<int>(t.cars));
                if (t.coupling) what += std::string(", ") + tr("coupling (a train)");
                if (t.order_m > 0) what += ", " + trf("order: %d m more", static_cast<int>(t.order_m));
                ui::wrapped_text(what.c_str());
            }
            ImGui::EndTable();
        }
        // Not by its row: the table is not drawn once it is scrolled out of the panel.
        const auto of_number = std::find_if(trainer.trains.begin(), trainer.trains.end(), [&](const sim::TrainerTrain& t) { return t.number == chosen_train; });
        const sim::TrainerTrain* chosen = of_number != trainer.trains.end() ? &*of_number : nullptr;
        ImGui::BeginDisabled(!chosen);
        const bool cut = chosen && !chosen->loco; // cars with no locomotive: only taken off
        const float third = (ImGui::GetContentRegionAvail().x - 2.0f * ImGui::GetStyle().ItemSpacing.x) / 3.0f;
        ImGui::BeginDisabled(cut);
        if (ImGui::Button(chosen && chosen->held ? tr("Let it go") : tr("Hold it"), {third, 0.0f}) && chosen) train_action(K::hold_train, chosen->number, !chosen->held);
        ImGui::SameLine();
        if (ImGui::Button(tr("Turn it round"), {third, 0.0f}) && chosen) train_action(K::reverse_train, chosen->number, true);
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button(tr("Take it off"), {third, 0.0f}) && chosen) train_action(K::remove_train, chosen->number, true);
        ImGui::BeginDisabled(cut);
        if (ImGui::Button(chosen && chosen->shunting ? tr("Shunting mode: switch off") : tr("Shunting mode: switch on"), {ImGui::GetContentRegionAvail().x, 0.0f}) && chosen)
            train_action(K::shunting_train, chosen->number, !chosen->shunting);
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        ui::wrapped_hint(chosen ? tr("In the shunting mode a train runs by the shunting signals, else by the train signals.") : tr("Choose a train in the table."));
        if (chosen && !cut) {
            // A word to its driver: so many cars on and stand.
            ImGui::SeparatorText(tr("An order to the driver"));
            ImGui::SetNextItemWidth(110.0f);
            ImGui::InputInt(tr("cars to run"), &order_n, 1, 5);
            order_n = std::clamp(order_n, 1, 100);
            const auto order = [&](const int cars) {
                sim::SimAction a;
                a.kind = K::order_train;
                a.number = chosen->number;
                a.cars = cars;
                act(std::move(a));
            };
            if (ImGui::Button(trf("Run %d car(s) on and stand", order_n).c_str(), {ImGui::GetContentRegionAvail().x, 0.0f})) order(order_n);
            if (chosen->order_m > 0 && ImGui::Button(trf("Order: call off (%d m left)", static_cast<int>(chosen->order_m)).c_str(), {ImGui::GetContentRegionAvail().x, 0.0f}))
                order(0);
            ui::wrapped_hint(tr("The train runs so many cars on the way it faces, as far as the signals let it, and stands held; then «Отпустить» or a new order. A car is 14 m; the train's own cars are as long as they are."));
        }
        if (chosen) {
            // Its cars: what it is made of, left to right as on the diagram, and what is done with them.
            ImGui::SeparatorText(tr("Cars (a train's)"));
            const int left = chosen->dir > 0 ? chosen->cars - chosen->ahead : chosen->ahead;
            const int right = chosen->cars - left;
            if (cut) {
                ui::wrapped_text(trf("%d car(s) with no locomotive: they stand until a locomotive couples to them", static_cast<int>(chosen->cars)).c_str());
            } else if (chosen->cars == 0) {
                ui::wrapped_text(tr("A locomotive alone, or a train that is not taken apart"));
            } else {
                std::string made;
                if (left > 0) made += trf("%d car(s)", left) + " — ";
                made += tr("locomotive");
                if (right > 0) made += " — " + trf("%d car(s)", right);
                ui::wrapped_text(trf("The consist, left to right: %s", made.c_str()).c_str());
            }
            if (!cut) {
                const float half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) / 2.0f;
                if (chosen->cars > 0) {
                    uncouple_n = std::clamp(uncouple_n, 1, std::max(1, std::max(left, right)));
                    ImGui::SetNextItemWidth(110.0f);
                    ImGui::InputInt(tr("cars to uncouple"), &uncouple_n, 1, 5);
                    uncouple_n = std::clamp(uncouple_n, 1, std::max(1, std::max(left, right)));
                    const auto uncouple = [&](const int side) {
                        sim::SimAction a;
                        a.kind = K::uncouple_train;
                        a.number = chosen->number;
                        a.cars = uncouple_n;
                        a.side = static_cast<std::int8_t>(side);
                        act(std::move(a));
                    };
                    const bool rolls = chosen->speed_kmh != 0;
                    ImGui::BeginDisabled(rolls || left < uncouple_n);
                    if (ImGui::Button(trf("Uncouple %d on the left", uncouple_n).c_str(), {half, 0.0f})) uncouple(-1);
                    ImGui::EndDisabled();
                    ImGui::SameLine();
                    ImGui::BeginDisabled(rolls || right < uncouple_n);
                    if (ImGui::Button(trf("Uncouple %d on the right", uncouple_n).c_str(), {half, 0.0f})) uncouple(+1);
                    ImGui::EndDisabled();
                }
                if (ImGui::Button(chosen->coupling ? tr("Coupling: call off") : tr("Coupling: run up and couple"), {ImGui::GetContentRegionAvail().x, 0.0f}))
                    train_action(K::couple_train, chosen->number, !chosen->coupling);
                ui::wrapped_hint(tr("A train stands 10 m before cars or another train on its way. Told to couple, it runs up to the cars with no locomotive before it and takes them; onto their track it goes by a shunting route. Cars are uncoupled from a standing train."));
            }
        }
        if (trainer.waiting > 0) {
            ImGui::TextDisabled("%s", trf("Still to come: %d; the next is %s at %s", static_cast<int>(trainer.waiting), trainer.next_number.c_str(),
                                          sg::clock_text(static_cast<sg::Tick>(trainer.next_at_s) * sg::ticks_per_second, start_s()).c_str())
                                          .c_str());
        }

        ImGui::SeparatorText(tr("A new train"));
        ImGui::SetNextItemWidth(70.0f);
        ImGui::InputText(tr("number"), number, sizeof number);
        ImGui::SameLine();
        const char* kinds[] = {tr("passenger"), tr("freight"), tr("suburban"), tr("shunting (a train)")};
        ImGui::SetNextItemWidth(140.0f);
        if (ImGui::Combo("##kind", &kind, kinds, 4)) {
            // Its length with it (testers 2026-12-23: a shunting engine put
            // with a freight train's 400 m stood at a dead end's end over its
            // switches): passenger and freight 400 m as before, a suburban
            // unit of ten cars 220, a shunting unit a locomotive alone (the
            // simulator takes it as one piece, consist()).
            constexpr int usual_m[] = {400, 400, 220, 20};
            length_m = usual_m[std::clamp(kind, 0, 3)];
        }
        ImGui::RadioButton(tr("odd, to the right"), &dir, 0);
        ImGui::SameLine();
        ImGui::RadioButton(tr("even, to the left"), &dir, 1);
        const auto* pick = desk && desk->selected() && desk->selected()->kind == diagram::PickKind::section ? &*desk->selected() : nullptr;
        ImGui::RadioButton(tr("comes from the line's end"), &place, 0);
        ImGui::BeginDisabled(!pick);
        ImGui::RadioButton(pick ? trf("stands on the chosen section %s", pick->key.c_str()).c_str() : tr("stands on a section chosen on the diagram"), &place, 1);
        ImGui::EndDisabled();
        if (!pick && place == 1) place = 0;
        ImGui::BeginDisabled(place != 1);
        ImGui::Checkbox(tr("cars with no locomotive (on the chosen section)"), &no_loco);
        ImGui::EndDisabled();
        if (place != 1) no_loco = false;
        ImGui::SetNextItemWidth(110.0f);
        ImGui::InputInt(tr("km/h"), &speed_kmh, 10, 20);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(110.0f);
        ImGui::InputInt(tr("m long"), &length_m, 50, 100);
        speed_kmh = std::clamp(speed_kmh, 10, 160);
        length_m = std::clamp(length_m, 20, 1500);
        std::string stop_name = stop == 0 ? std::string(tr("no stops: it runs through")) : trf("a stop of 2 min at %s", in.stations[static_cast<std::size_t>(stop - 1)].name.c_str());
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::BeginCombo("##stop", stop_name.c_str())) {
            if (ImGui::Selectable(tr("no stops: it runs through"), stop == 0)) stop = 0;
            for (std::size_t i = 0; i < in.stations.size(); ++i)
                if (ImGui::Selectable(trf("a stop of 2 min at %s", in.stations[i].name.c_str()).c_str(), stop == static_cast<int>(i) + 1)) stop = static_cast<int>(i) + 1;
            ImGui::EndCombo();
        }
        const bool named = number[0] != 0;
        ImGui::BeginDisabled(!named);
        if (ImGui::Button(tr("Add the train"), {ImGui::GetContentRegionAvail().x, 0.0f})) {
            sim::SimAction a;
            a.kind = K::add_train;
            a.train.number = number;
            a.train.kind = static_cast<std::uint8_t>(kind);
            a.train.dir = dir == 0 ? std::int8_t{+1} : std::int8_t{-1};
            a.train.length_m = length_m;
            a.train.speed_kmh = speed_kmh;
            if (place == 1 && pick) a.train.where = desk->key_of(*pick);
            a.train.loco = !(no_loco && place == 1 && pick);
            if (stop > 0) a.train.stops.push_back({in.stations[static_cast<std::size_t>(stop - 1)].name, 120});
            act(std::move(a));
            chosen_train = number;
        }
        ImGui::EndDisabled();
    }

    // Where the chosen train's cars go to be loaded and unloaded, and from a
    // seat another place for them (docs/cargo.md, "Destinations"). A route
    // without such places: nothing here.
    void destinations_part(const sim::LineTrain& train) {
        const auto& trains = remote->trains();
        if (std::none_of(trains.begin(), trains.end(), [](const sim::LineTrain& t) { return !t.works.empty(); })) return;
        ImGui::SeparatorText(tr("Where its cars go"));
        for (const auto& w : train.works)
            ui::wrapped_text(ui::cars_going_text(w.action, w.name, w.tracks, static_cast<unsigned>(w.cars), w.by_hand).c_str());
        if (train.works.empty()) ImGui::TextDisabled("%s", tr("no destination"));
        if (!remote->session()) return;
        using What = sim::DestinationAsk::What;
        const auto& offer = remote->destinations();
        const bool here = offer && offer->train == train.id;
        const auto order = [&](sim::DestinationAsk ask) {
            ask.train = train.id;
            remote->ask_destinations(ask);
            say(tr("The server is asked to change the train's destination"));
        };
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::BeginCombo("##destination", tr("Send elsewhere..."), ImGuiComboFlags_HeightLarge)) {
            // The places as they are now: the cars' cargo and way change.
            if (ImGui::IsWindowAppearing()) remote->ask_destinations({.train = train.id, .what = What::places});
            if (here) {
                for (std::size_t k = 0; k < offer->places.size(); ++k) {
                    const auto& p = offer->places[k];
                    const auto text = ui::work_choice_text({.action = p.action, .name = p.name, .tracks = p.tracks, .purpose = p.purpose, .km = p.km, .other_cargo = p.other_cargo});
                    if (ImGui::Selectable((text + "##place" + std::to_string(k)).c_str())) order({.what = What::send, .place = p.key, .action = p.action});
                }
                if (offer->places.empty()) ImGui::TextDisabled("%s", tr("nothing suits now"));
            } else {
                ImGui::TextDisabled("%s", tr("waiting for the server's state..."));
            }
            ImGui::Separator();
            if (ImGui::Selectable(tr("Nowhere"))) order({.what = What::nowhere});
            if (ImGui::Selectable(tr("Chosen by the server"))) order({.what = What::by_itself});
            ImGui::EndCombo();
        }
        if (here && !offer->error.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, dispatch::tone_colour(Tone::warn));
            ui::wrapped_text(offer->error.c_str());
            ImGui::PopStyleColor();
        }
    }

    // A real line's trains: whose each is and where. Nothing here moves one.
    void real_trains_part() {
        const auto& in = infra();
        const auto& trains = remote->trains();
        // A train chosen on the diagram: its row here (where its cars go).
        const auto picked = desk && desk->selected() && desk->selected()->kind == diagram::PickKind::train ? desk->selected()->key : std::string();
        if (picked != picked_real) {
            const auto it = std::find_if(trains.begin(), trains.end(), [&](const sim::LineTrain& t) { return t.number == picked; });
            if (picked.empty() || it != trains.end()) picked_real = picked; // else once the list has it
            // Two trains may have one number: the row clicked stays.
            const bool same = std::any_of(trains.begin(), trains.end(), [&](const sim::LineTrain& t) { return t.id == chosen_real && t.number == picked; });
            if (!picked.empty() && it != trains.end() && !same) {
                chosen_real = it->id;
                std::snprintf(real_number, sizeof real_number, "%s", it->number.c_str());
            }
        }
        // Three columns for a narrow window: the number over its kind, who drives, where over what it does.
        if (ImGui::BeginTable("##real_trains", 3, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable,
                              {0.0f, std::min<float>(static_cast<float>(trains.size()), 6.0f) * 2.0f * ImGui::GetTextLineHeightWithSpacing() +
                                         ImGui::GetTextLineHeightWithSpacing() * 1.3f + 6.0f})) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn(tr("Train"), ImGuiTableColumnFlags_WidthFixed, 104.0f);
            ImGui::TableSetupColumn(tr("Who drives"), ImGuiTableColumnFlags_WidthFixed, 96.0f);
            ImGui::TableSetupColumn(tr("Where and state"), ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableHeadersRow();
            const char* kinds[] = {tr("passenger"), tr("freight"), tr("suburban"), tr("shunting (a train)"), tr("other (a train)")};
            for (const auto& t : trains) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::PushID(static_cast<int>(t.id));
                const std::string name = (t.dir > 0 ? "\xE2\x86\x92 " : t.dir < 0 ? "\xE2\x86\x90 " : "") + (t.number.empty() ? std::string(tr("no number")) : t.number);
                if (ImGui::Selectable(name.c_str(), chosen_real == t.id, ImGuiSelectableFlags_SpanAllColumns)) {
                    chosen_real = t.id;
                    std::snprintf(real_number, sizeof real_number, "%s", t.number.c_str());
                    // The same train on the diagram.
                    if (desk && !t.number.empty()) desk->select({diagram::PickKind::train, t.number});
                }
                ImGui::PopID();
                ImGui::TextDisabled("%s", kinds[std::min<std::size_t>(t.kind, 4)]);
                ImGui::TableNextColumn();
                ui::wrapped_text(t.who == sim::LineTrain::Who::server ? tr("the server") : t.who == sim::LineTrain::Who::player ? t.driver.c_str() : tr("nobody (a train)"));
                ImGui::TableNextColumn();
                if (t.section != sg::SectionId::none && ix(t.section) < in.sections.size()) {
                    const auto& section = in.at(t.section);
                    const std::string where_text = section.station != sg::StationId::none ? in.at(section.station).name + ", " + section.name
                                        : section.stretch != sg::StretchId::none ? in.at(section.stretch).name + ", " + in.at(section.stretch).tracks[section.stretch_track].name
                                                                                 : section.name;
                    ui::wrapped_text(where_text.c_str());
                } else {
                    ImGui::TextDisabled("%s", tr("off the line's track"));
                }
                if (t.state == sim::LineTrain::State::unknown) {
                    ImGui::PushStyleColor(ImGuiCol_Text, dispatch::tone_colour(Tone::warn));
                    ui::wrapped_text(tr("not known where"));
                    ImGui::PopStyleColor();
                } else if (t.state == sim::LineTrain::State::stands) {
                    ImGui::TextDisabled("%s", tr("stands"));
                } else {
                    ImGui::TextDisabled("%s", t.speed_kmh > 0 ? trf("runs, %d km/h", static_cast<int>(t.speed_kmh)).c_str() : tr("runs"));
                }
            }
            ImGui::EndTable();
        }
        if (trains.empty()) ImGui::TextDisabled("%s", tr("no trains on the server now"));
        ui::wrapped_hint(tr("The trains are the players' and the server's: a console moves none. A row chosen here is the train chosen on the diagram."));
        // Not by its row: the table is not drawn once it is scrolled out of the panel, and what stands under it went with
        // it, so that the panel jumped at each step of the wheel (dispatchers 2026-12-31).
        const auto of_id = std::find_if(trains.begin(), trains.end(), [&](const sim::LineTrain& t) { return t.id == chosen_real; });
        const sim::LineTrain* chosen = of_id != trains.end() ? &*of_id : nullptr;
        if (chosen) destinations_part(*chosen);
        // A number is the ДНЦ's to give.
        if (role == sg::Role::dnc) {
            ImGui::BeginDisabled(!chosen);
            ImGui::SetNextItemWidth(90.0f);
            ImGui::InputText("##real_number", real_number, sizeof real_number, ImGuiInputTextFlags_CharsDecimal);
            ImGui::SameLine();
            const bool typed = real_number[0] != 0;
            ImGui::BeginDisabled(!typed);
            if (ImGui::Button(tr("Give the train this number"), {ImGui::GetContentRegionAvail().x, 0.0f}) && chosen) {
                sim::NumberAsk ask;
                ask.train = chosen->id;
                ask.number = real_number;
                remote->give_number(ask);
                say(trf("The number %s is asked of the server for the train", real_number));
            }
            ImGui::EndDisabled();
            ImGui::EndDisabled();
            if (!chosen) ui::wrapped_hint(tr("Choose a train in the table to give it a number."));
        } else {
            ui::wrapped_hint(tr("A train's number is given by the DNC."));
        }
    }

    // A real line's faults: what has happened in the game. None is switched on from a console.
    void real_faults_part() {
        const auto& in = infra();
        const auto& st = state();
        // The server's state comes after the line's description: until it has come (or when it is
        // of another line) there is nothing to read (testers 2026-12-22: a crash on choosing a
        // station at the ДСП's console).
        if (st.switches.size() != in.switches.size() || (!simulator && client && !client->mirror.valid)) {
            ImGui::TextDisabled("%s", tr("waiting for the server's state..."));
            return;
        }
        const sg::StationId mine = role != sg::Role::dnc ? station : sg::StationId::none;
        int shown = 0;
        const auto row = [&](const sg::StationId where, const std::string& text) {
            if (mine != sg::StationId::none && where != mine) return;
            ImGui::PushStyleColor(ImGuiCol_Text, dispatch::tone_colour(Tone::warn));
            ui::wrapped_text((mine == sg::StationId::none && where != sg::StationId::none ? in.at(where).name + ": " + text : text).c_str());
            ImGui::PopStyleColor();
            ++shown;
        };
        for (std::size_t i = 0; i < in.switches.size(); ++i) {
            const auto& s = st.switches[i];
            if (s.run_through)
                row(in.switches[i].station, trf("switch %s: run through: its control comes back when the train is off it", in.switches[i].number.c_str()));
            else if (s.position == sg::Position::lost)
                row(in.switches[i].station, trf("switch %s: no control of its position", in.switches[i].number.c_str()));
        }
        for (const auto& t : remote->trains())
            if (t.state == sim::LineTrain::State::unknown)
                row(t.section != sg::SectionId::none && ix(t.section) < in.sections.size() ? in.at(t.section).station : sg::StationId::none,
                    trf("train %s: its place is not known (no word from its player): the sections ahead of it are taken as occupied",
                        t.number.empty() ? tr("no number") : t.number.c_str()));
        if (shown == 0) ImGui::TextDisabled("%s", mine != sg::StationId::none ? tr("none at your station") : tr("none on the line"));
        ui::wrapped_hint(tr("Only what has happened in the game is here: a console switches no fault on."));
    }

    void files_part(const double time) {
        if (real_line()) {
            if (ImGui::Button(tr("Save a snapshot"), {ImGui::GetContentRegionAvail().x, 0.0f})) save(true);
            ui::wrapped_hint(trf("A snapshot: the interlocking's state now, written by the server and kept on this computer. A real line has no recording: its "
                                 "trains are the game's. Folder: %s",
                                 utf8(records).c_str())
                                 .c_str());
            return;
        }
        scan_files(time);
        const float half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) / 2.0f;
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputTextWithHint("##title", tr("what the recording shows (its title, optional)"), record_title, sizeof record_title);
        if (ImGui::Button(tr("Save a recording"), {half, 0.0f})) save(false);
        ImGui::SameLine();
        if (ImGui::Button(tr("Save a snapshot"), {half, 0.0f})) save(true);
        ui::wrapped_hint(trf("A recording: every command and action from the start, with its tick; played again it gives the same state. A snapshot: the state now. "
                             "Folder: %s",
                             utf8(records).c_str())
                             .c_str());
        if (!simulator) {
            ui::wrapped_hint(tr("The server writes them, of everybody's commands on the line; the file is kept on this computer and opens in the simulator (after «Отключиться»)."));
            return;
        }
        if (!playing.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, dispatch::tone_colour(Tone::info));
            ui::wrapped_text(trf("Recording «%s» is being played: %d of %d, to %s", play_name.c_str(), static_cast<int>(next_input), static_cast<int>(playing.size()),
                                 sg::clock_text(play_end, simulator->start_s()).c_str())
                                 .c_str());
            ImGui::PopStyleColor();
            const float whole = ImGui::GetContentRegionAvail().x;
            if (ImGui::Button(tr("Play it to the end at once"), {whole, 0.0f})) {
                int guard = 0;
                while (!playing.empty() && guard++ < 5'000'000) step_once();
                paused = true;
            }
            if (ImGui::Button(tr("Stop playing, go on by hand"), {whole, 0.0f})) {
                playing.clear();
                next_input = 0;
            }
        }
        ImGui::SeparatorText(tr("Saved files"));
        if (files.empty()) ImGui::TextDisabled("%s", tr("none yet"));
        for (std::size_t i = 0; i < files.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::SmallButton(tr("open (a file)"))) {
                const fs::path file = files[i].path;
                ImGui::PopID();
                open_file(file, 0, false);
                return;
            }
            ImGui::SameLine();
            ImGui::TextUnformatted(files[i].name.c_str());
            ImGui::PopID();
        }
        if (ImGui::Button(tr("Start the scenario anew"), {ImGui::GetContentRegionAvail().x, 0.0f})) {
            playing.clear();
            next_input = 0;
            start(std::make_unique<sim::Simulator>(line, line->scenario));
            say(tr("The scenario is started anew"), Tone::ok);
        }
    }

    void sim_window(const double time) {
        const bool real = real_line() && on_line && remote;
        if (!ImGui::Begin((std::string(real ? tr("The line (a window)") : tr("Simulator")) + "###sim").c_str())) {
            ImGui::End();
            return;
        }
        if (!message.empty()) {
            std::vector<dispatch::Block> banner(1);
            banner[0].kind = "banner";
            banner[0].tone = message_tone;
            banner[0].text = message;
            dispatch::Context context;
            context.fonts = &fonts;
            dispatch::draw_blocks(banner, context);
        }
        const auto part = [&](const char* id, const char* label, const bool usual) {
            const bool wanted = options.open.empty() ? usual : options.open.find(id) != std::string::npos;
            ImGui::SetNextItemOpen(wanted, ImGuiCond_Once);
            return ImGui::CollapsingHeader(label);
        };
        if (real) {
            // A real route's line: the server's time, its trains, what has gone wrong in the game.
            ImGui::PushStyleColor(ImGuiCol_Text, paused ? dispatch::tone_colour(Tone::warn) : ImGui::GetColorU32(ImGuiCol_Text));
            ui::wrapped_text(server_time_text().c_str());
            ImGui::PopStyleColor();
            ui::wrapped_hint(tr("The time is the server's game time: no console runs it."));
            if (part("trains", tr("Trains"), true)) real_trains_part();
            if (part("faults", tr("Faults"), true)) real_faults_part();
            if (part("seats", tr("Seats: who holds what"), true)) seats_part();
            if (part("files", tr("Snapshot (a part)"), false)) files_part(time);
            ImGui::End();
            return;
        }
        if (!trainer.tasks.empty()) {
            const auto done = std::count_if(trainer.tasks.begin(), trainer.tasks.end(), [](const sim::TrainerTask& t) { return t.done != 0; });
            const std::string label = trf("Tasks: %d of %d done", static_cast<int>(done), static_cast<int>(trainer.tasks.size())) + "###tasks";
            if (part("tasks", label.c_str(), true)) tasks_part();
        }
        if (part("seats", tr("Seats: who holds what"), true)) seats_part();
        if (part("faults", tr("Faults"), true)) faults_part();
        if (part("trains", tr("Trains"), false)) trains_part();
        if (part("files", tr("Recording and snapshot"), false)) files_part(time);
        if (simulator && part("calls", tr("Selector: a call to me"), false)) {
            ui::wrapped_hint(tr("The others are bots here: these buttons make one of them call you."));
            const auto& in = infra();
            if (role == sg::Role::dsp) {
                if (ImGui::Button(tr("The DNC calls me"))) {
                    session->ring_from(sg::StationId::none);
                    selector_open = true;
                }
                for (const auto id : in.stretches_of(station)) {
                    const auto other = in.at(id).a == station ? in.at(id).b : in.at(id).a;
                    if (other == sg::StationId::none) continue;
                    ImGui::SameLine();
                    if (ImGui::Button(trf("%s calls me", in.at(other).name.c_str()).c_str())) {
                        session->ring_from(other);
                        selector_open = true;
                    }
                }
            } else {
                ImGui::TextDisabled("%s", tr("the DNC is called by nobody: he calls the stations himself"));
            }
        }
        ImGui::End();
    }

    void help_window() {
        if (!help_open) return;
        ImGui::SetNextWindowSize({720.0f, 0.0f}, ImGuiCond_Appearing);
        if (begin_floating((std::string(tr("How to work with the console")) + "###sim_help").c_str(), &help_open, ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings)) {
            const char* lines[] = {
                tr("A route: LMB on the start signal, LMB on the end (the end signal or the track), RMB on the diagram to confirm. Esc drops what is picked."),
                tr("A shunting route toward a stretch ends behind the shunting signal at the throat's boundary: click that signal as the end. "
                   "The move stands before the entry signal and comes back into the station by the same shunting signal."),
                tr("Any other command: its directive on the command bar (or the object's menu by the middle button, or a button of the object's panel), "
                   "the object by LMB, RMB to confirm. The right button only confirms."),
                tr("A responsible command (artificial release, invitation, auxiliary throw, opening a track) opens its own window after RMB: the reason and «Подтвердить»."),
                tr("An invitation burns while RMB is held on the diagram, until the train's head passes the signal."),
                tr("Refusals are lines of the messages window; the strip over the diagram repeats the last one and can outline what blocks."),
                tr("The simulator's time is the strip under the menu: pause, speed, a step. Faults, trains, seats, recordings: the «Тренажёр» window."),
                tr("Found something wrong? Save a recording («Тренажёр» › «Запись и снимок») and send the file: played again it gives the same state."),
            };
            for (const char* line_text : lines) {
                ImGui::Bullet();
                ui::wrapped_text(line_text);
            }
        }
        ImGui::End();
    }

    // The game's window the workplace stands in.
    [[nodiscard]] std::string host_name() const {
        std::string label = tr("Console (АРМ) of the DSP and the DNC");
        if (client && line) label = role == sg::Role::dnc ? trf("АРМ ДНЦ · %s", line->name.c_str())
                                    : role == sg::Role::hump ? trf("АРМ ДСПГ · %s", infra().at(client->hello().station).name.c_str()) : trf("АРМ ДСП · %s", infra().at(client->hello().station).name.c_str());
        return label + "###arm_host";
    }

    // In the game's window: what it waits for or what went wrong, with a way to ask again.
    void host_notice(const double now) {
        if (!server) {
            banner(Tone::error, nullptr, trf("Not connected: %s", connect_error.empty() ? tr("no connection") : connect_error.c_str()));
            if (ImGui::Button(tr("Connect again"))) connect(ServerAsk{});
            return;
        }
        const auto link = server->state();
        if (on_line && remote && link == ServerConnection::State::lost) {
            banner(Tone::error, nullptr, trf("The connection is lost: %s. The windows show the last state.", server->error().c_str()));
            if (ImGui::Button(tr("Connect again"))) connect(ServerAsk{});
            return;
        }
        if (on_line && remote && remote->line() != nullptr) return;
        banner(Tone::info, nullptr, tr("Logged in: the server's line is being read..."));
        if (now - connect_at > 4.0) {
            ui::wrapped_hint(tr("The server has not sent its line. It keeps a line for the consoles when it is started with --signalling-line; without one this window has nothing to show."));
            if (ImGui::Button(tr("Ask the server again"))) connect(ServerAsk{});
        }
    }

    bool frame(const double time, const double dt, const bool still, const bool shown) {
        ++frames;
        if (leave_asked) {
            leave_asked = false;
            if (on_line) disconnect();
        }
        // The game's keys are the consoles' only while one of their windows has the focus.
        if (embedded) set_keys_enabled(keyboard && shown);
        // ... nor while a case is looked at: Space and the arrows are its own.
        else set_keys_enabled(!cases.focused());
        update(time, dt, still);
        frame_dt = dt;
        if (embedded && !shown) {
            keyboard = false;
            // The windows stay docked while the host is hidden: a dock space left out of a frame turns into
            // a floating node, an empty title bar in the middle of the game.
            if (docked_once) ImGui::DockSpace(ImHashStr("arm_sim_dockspace"), {0.0f, 0.0f}, ImGuiDockNodeFlags_KeepAliveOnly);
            return true;
        }
        const int first = GImGui->WindowsActiveCount;
        const bool open = draw(time, still);
        if (embedded) {
            const ImGuiWindow* focused = GImGui->NavWindow;
            keyboard = focused && focused->LastFrameActive == ImGui::GetFrameCount() && focused->BeginOrderWithinContext >= first &&
                       focused->BeginOrderWithinContext < GImGui->WindowsActiveCount;
            if (keyboard) ImGui::SetNextFrameWantCaptureKeyboard(true);
            reset_work_area();
        }
        return open;
    }

    void update(const double time, const double dt, const bool still) {
        // A server's line: what came by the wire, the seat given or taken back.
        pump_server(time);
        // The time.
        const auto& io = ImGui::GetIO();
        if (!io.WantTextInput && key_pressed(ImGuiKey_Space)) set_time(speed, !paused, 0);
        if (!io.WantTextInput && key_pressed(ImGuiKey_F6) && role == sg::Role::dsp && client) selector_open = !selector_open;
        if (simulator) {
            if (!still && !paused) carry += std::min(dt, 0.25) * speed * sg::ticks_per_second;
            int n = steps;
            steps = 0;
            const int whole = std::min(static_cast<int>(carry), max_ticks_per_frame);
            carry -= whole;
            if (carry > max_ticks_per_frame) carry = 0.0;
            n += whole;
            for (int i = 0; i < n; ++i) step_once();
        }
        // A capture's script: one step a frame, once the windows have settled
        // (with a server asked for: once the seat's state has come from it).
        const bool script_ready = server || on_line ? !simulator && client && client->mirror.valid : true;
        if (script_wait > 0) {
            --script_wait;
        } else if (frames >= 6 && script_at < script.size() && script[script_at].starts_with("case.") && cases.busy()) {
            // An answer of the server's, a case being read: the script waits for it.
        } else if (time < script_until) {
            // "sleep:1.5": real seconds, for a capture with other consoles on the same server.
        } else if (frames >= 6 && script_at < script.size() && script_ready) {
            const std::string& token = script[script_at++];
            if (token.starts_with("step:")) {
                if (simulator)
                    for (int i = std::atoi(token.c_str() + 5); i > 0; --i) step_once();
                else set_time(speed, paused, std::atoi(token.c_str() + 5));
            } else if (token.starts_with("wait:")) {
                script_wait = std::max(0, std::atoi(token.c_str() + 5));
            } else if (token.starts_with("sleep:")) {
                script_until = time + std::atof(token.c_str() + 6);
            } else if (token.starts_with("speed:")) {
                set_time(std::clamp(std::atoi(token.c_str() + 6), 1, 10), paused, 0);
            } else if (token.starts_with("pause:")) {
                set_time(speed, token != "pause:0", 0);
            } else if (token.starts_with("sim.")) {
                scripted(token.substr(4));
            } else if (token.starts_with("case.")) {
                cases.perform(case_host(), token.substr(5));
            } else if (token.starts_with("panel:")) {
                // panel:<trains, journal, protocol, legend or mini>:<0 or 1>, as «Вид» has them
                auto& shown = dispatch::panels();
                for (const auto& [name, on] : {std::pair<std::string_view, bool*>{"trains", &shown.line_trains}, {"journal", &shown.line_journal}, {"protocol", &shown.journal}, {"legend", &shown.legend}, {"mini", &shown.mini}})
                    if (std::string_view(token).substr(6).starts_with(name)) *on = !token.ends_with(":0");
            } else if (token.starts_with("menu:")) {
                script_menu = token.substr(5);
            } else if (hump) {
                hump->perform(token);
            } else if (token == "station.back") {
                if (desk) desk->console.back_asked = true; // the toolbar's «← Участок»
            } else if (token.starts_with("line")) {
                if (line_desk) line_desk->perform(token);
            } else if (token.starts_with("graph.")) {
                if (graph) graph->perform(token);
            } else if (desk) {
                desk->perform(token);
            }
        }
        if (simulator) {
            session->set_clock(speed, paused);
            trainer = sim::trainer_state(*simulator);
        } else if (on_line && remote) {
            trainer = remote->trainer();
        }
        if (client) {
            client->pump();
            if (!simulator) {
                // The line's time is the server's: the strip shows what it runs at.
                speed = client->clock.speed;
                paused = client->clock.paused;
            }
            tell_trains();
            place_trains();
            look_at_crossings();
            look_at_coding();
            if (desk) desk->update();
            if (line_desk) line_desk->update();
            if (hump) {
                hump->view = remote ? remote->hump() : std::nullopt;
                hump->update();
            }
        }
        ring(time);
        carry_voice(time);
    }

    // Where each train is along the line: a real line's from its server's list, the simulator's from the trainer.
    void place_trains() {
        client->train_places.clear();
        if (remote)
            for (const auto& t : remote->trains())
                if (t.at_mm) client->train_places[static_cast<sg::TrainId>(t.id)] = *t.at_mm;
        for (const auto& t : trainer.trains) {
            if (t.at_mm == 0) continue;
            for (const auto& mark : client->state().trains)
                if (mark.number == t.number) client->train_places[mark.id] = t.at_mm;
        }
    }

    // The level crossings the server tells of beside the interlocking's state: an older server's, and those
    // off its graph. The rest are in the state (Desk::build_state).
    void look_at_crossings() {
        if (remote && on_line) client->crossings = remote->crossings();
        else client->crossings.clear();
    }

    // Whose codes are in the rails: on a real line what the server says of it; a trainer's line is openRTS's whole.
    void look_at_coding() {
        if (real_line()) return client->set_coding(remote && on_line ? remote->coding() : sg::CodedLine{});
        sg::CodedLine whole;
        whole.settings = sg::CodingTable::built_in()->settings();
        whole.sections.resize(client->infra().sections.size());
        for (std::size_t i = 0; i < whole.sections.size(); ++i) whole.sections[i] = static_cast<sg::SectionId>(i);
        client->set_coding(std::move(whole));
    }

    // What is known of each train besides the interlocking's mark, for its card: a real line's from
    // the server (who drives, what the train is made of), a trainer's line's from the trainer.
    void tell_trains() {
        // The trains' cars: a real route's, from a server that has words for them.
        const bool tells = remote && on_line && line && !line->route.empty() && client->hello().knows(8);
        if (tells && !client->ask_papers) client->ask_papers = [this](const sg::PapersAsk& ask) { if (remote) remote->ask_papers(ask); };
        else if (!tells) client->ask_papers = nullptr;
        if (remote)
            for (auto& consist : remote->take_papers()) client->take(std::move(consist));
        std::vector<dispatch::TrainFacts> facts;
        if (remote && on_line)
            for (const auto& t : remote->trains()) {
                if (t.number.empty()) continue;
                dispatch::TrainFacts f;
                f.number = t.number;
                f.id = t.id;
                f.who = t.who == sim::LineTrain::Who::server ? dispatch::TrainFacts::Who::server
                        : t.who == sim::LineTrain::Who::player ? dispatch::TrainFacts::Who::player : dispatch::TrainFacts::Who::nobody;
                f.driver = t.driver;
                f.speed_kmh = t.speed_kmh;
                f.length_m = t.length_m;
                f.mass_t = t.mass_t;
                f.axles = t.axles;
                f.cars = t.cars;
                f.engines = t.engines;
                f.loco = t.loco;
                if (t.state == sim::LineTrain::State::unknown) f.note = tr("not known where");
                facts.push_back(std::move(f));
            }
        for (const auto& t : trainer.trains) {
            if (t.number.empty() || std::any_of(facts.begin(), facts.end(), [&](const dispatch::TrainFacts& f) { return f.number == t.number; })) continue;
            dispatch::TrainFacts f;
            f.number = t.number;
            f.who = dispatch::TrainFacts::Who::trainer;
            f.speed_kmh = t.speed_kmh;
            f.length_m = t.length_m;
            // Its normative graph: from the plan it was given with (the simulator's own trains, or the
            // line's scenario where the trainer runs on a server) and the line's running times.
            if (line && line->route.empty()) {
                const auto& plans = simulator ? simulator->plans() : line->scenario.trains;
                const auto plan = std::find_if(plans.rbegin(), plans.rend(), [&](const sim::TrainPlan& p) { return p.number == t.number; });
                if (plan != plans.rend()) f.plan = sim::planned_times(*line, *plan);
            }
            if (t.held) f.note = tr("held by the trainer");
            else if (t.dwelling) f.note = tr("at its stop");
            facts.push_back(std::move(f));
        }
        client->tell(std::move(facts));
        timetable.update(*client, on_line ? nullptr : simulator.get());
    }

    // The cases' windows; the trainer going on from one of them takes the line's place.
    void case_windows(const double time, const bool still) {
        // The trainer's own time stands while a case is looked at; a server's runs on.
        if (simulator && cases.reviewing() && !case_shown) paused = true;
        case_shown = cases.reviewing();
        cases.draw(case_host(), fonts, time, frame_dt, still);
        if (auto on = cases.take_go_on()) go_on(std::move(*on));
    }

    bool draw(const double time, const bool still) {
        bool open = true;
        if (embedded) {
            // One window of the game: the menu, the time and the status line stand inside it.
            const ImGuiViewport* viewport = ImGui::GetMainViewport();
            ImGui::SetNextWindowPos({viewport->WorkPos.x + viewport->WorkSize.x * 0.03f, viewport->WorkPos.y + viewport->WorkSize.y * 0.05f}, ImGuiCond_FirstUseEver);
            ImGui::SetNextWindowSize({viewport->WorkSize.x * 0.94f, viewport->WorkSize.y * 0.9f}, ImGuiCond_FirstUseEver);
            ImGui::SetNextWindowSizeConstraints({640.0f, 420.0f}, {FLT_MAX, FLT_MAX});
            ImGui::Begin(host_name().c_str(), &open,
                         ImGuiWindowFlags_MenuBar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoDocking);
            set_work_area(ImGui::GetWindowPos(), ImGui::GetWindowSize());
            if (!menu_bar()) open = false;
            time_rows();
            host_notice(time);
        } else {
            open = menu_bar();
            time_strip();
        }
        std::vector<dispatch::StatusItem> status = diagram_desk() ? diagram_desk()->console.status : line_desk ? line_desk->status : std::vector<dispatch::StatusItem>{};
        if (selector)
            if (const auto ringing = selector->ringing(); !ringing.empty()) status.push_back({ringing, Tone::warn, false});
        if (!playing.empty()) status.push_back({tr("A recording is being played"), Tone::info, false});
        if (server) {
            const auto link = server->state();
            std::string text = trf("Server %s", server->address().c_str());
            if (link == ServerConnection::State::connecting) text += std::string(" · ") + tr("connecting...");
            else if (link != ServerConnection::State::up) text += std::string(" · ") + tr("no connection");
            else if (remote) {
                if (const double ms = server->round_trip_ms(); ms >= 0.0) text += trf(" · %d ms", static_cast<int>(std::lround(ms)));
                text += trf(" · %.1f kB/s", rate_kbs);
            }
            status.push_back({std::move(text), link == ServerConnection::State::up ? Tone::normal : link == ServerConnection::State::connecting ? Tone::info : Tone::error, true});
        }
        float status_height = 0.0f;
        if (embedded) status_height = dispatch::status_row_height(status, ImGui::GetContentRegionAvail().x);
        else dispatch::status_bar(status);
        const ImGuiID dockspace = ImHashStr("arm_sim_dockspace");
        // The room the docked windows have.
        const ImVec2 room = embedded ? ImVec2{std::max(200.0f, ImGui::GetContentRegionAvail().x),
                                              std::max(160.0f, ImGui::GetContentRegionAvail().y - status_height - ImGui::GetStyle().ItemSpacing.y)}
                                     : ImGui::GetMainViewport()->WorkSize;
        // A new seat's saved layout is read between frames (the old seat's is written first): the windows wait for it.
        const bool layout_pending = !options.layouts.empty() && layout_role != role_key();
        if (relayout && frames >= 2 && !layout_pending) {
            // The seat's own layout of the last run stands already (between_frames); else the usual one.
            // Read at the start, its tabs in front are the saved ones; after a change of seat, the seat's main ones.
            if (!(use_saved && layout_restored && layout_role == role_key())) lay_out(dockspace, room);
            else if (!layout_midway) front.clear();
            use_saved = true;
            relayout = false;
            laid_out_at = frames;
            if (!options.show.empty()) {
                std::string id;
                for (const char c : options.show + ",") {
                    if (c != ',') {
                        id += c;
                        continue;
                    }
                    if (id == "selector") selector_open = true;
                    else if (id == "timetable") timetable_open = true;
                    else if (id == "routedata") route_data_open = true;
                    else if (!id.empty()) front.push_back("###" + id);
                    id.clear();
                }
            }
        }
        if (embedded) {
            ImGui::DockSpace(dockspace, room);
            docked_once = true;
            dispatch::status_row(status);
            ImGui::End();
        } else {
            ImGui::DockSpaceOverViewport(dockspace, ImGui::GetMainViewport());
        }
        if (frames < 2) return open;
        if (!client) {
            // A server's line with no seat taken (or a connection being made anew): only its own windows.
            const auto before = windows_serial;
            seat_picker();
            if (windows_serial == before && !embedded) connect_window();
            help_window();
            if (windows_serial == before) case_windows(time, still);
            return open;
        }

        // The ДНЦ's bar is the line's while the line's tab is the one shown.
        const bool line_bar = line_desk && (!desk || tab_shown("###line") || !tab_shown("###station"));
        if (line_desk) {
            line_desk->draw(fonts, time, line_bar);
            if (line_desk->open_station) {
                station = *line_desk->open_station;
                line_desk->open_station.reset();
                desk = make_desk(station);
                front.push_back("###station");
                laid_out_at = frames;
            }
            if (line_desk->graph_asked) {
                line_desk->graph_asked = false;
                front.push_back("###graph");
                laid_out_at = frames;
            }
            if (line_desk->selector_asked) {
                line_desk->selector_asked = false;
                selector_open = true;
            }
        }
        if (desk) {
            // The ДНЦ comes to a station's diagram by a double click on the line and goes back by this button
            // or its key (asked for by the dispatcher among the testers).
            const bool from_line = line_desk != nullptr;
            desk->console.back = from_line ? tr("← The line (Backspace)") : "";
            desk->draw(fonts, time, !line_bar);
            const bool key = from_line && !line_bar && !ImGui::GetIO().WantTextInput && key_pressed(ImGuiKey_Backspace);
            if (desk->console.back_asked || key) {
                desk->console.back_asked = false;
                front.push_back("###line");
                laid_out_at = frames;
            }
        }
        if (hump) {
            hump->draw(fonts, time);
            hump_look();
        }
        graph->draw(fonts, time);
        // A train chosen on the graph is the console's chosen object: its card in the «Объект» panel.
        if (graph->selected_train != graph_train) {
            graph_train = graph->selected_train;
            if (auto* d = diagram_desk(); d && !graph_train.empty()) d->select({diagram::PickKind::train, graph_train});
        }
        // ... and a mark clicked there: its words in full, who wrote them and when (a station's plate: its name in full).
        if (graph->note_serial != graph_note) {
            graph_note = graph->note_serial;
            if (auto* d = diagram_desk()) d->show_note(graph->note_title.empty() ? tr("A mark on the graph") : graph->note_title, graph->note);
        }
        sim_window(time);
        if (!embedded) timetable.draw(&timetable_open, &route_data_open);
        if (selector_open) selector->draw(fonts, time, &selector_open);
        help_window();
        // «Вернуться к тренажёру» in one of these makes the simulator's windows anew: nothing of the old ones is used after.
        const auto before = windows_serial;
        if (!embedded) connect_window();
        if (windows_serial == before && !embedded) route_window();
        if (windows_serial == before) seat_picker();
        if (windows_serial == before) {
            if (auto* d = diagram_desk()) {
                d->can_report = takes_cases();
                if (!d->report_asked.empty()) cases.report(std::exchange(d->report_asked, {}));
            }
            case_windows(time, still);
        }
        if (windows_serial != before) {
            seat_asked.reset();
            return open;
        }
        if (legend_open) {
            ImGui::SetNextWindowSize({1400.0f, 900.0f}, ImGuiCond_FirstUseEver);
            dispatch::switch_legend_window(line->stations[role != sg::Role::dnc ? ix(station) : 0].layout, fonts, time, still);
            if (key_pressed(ImGuiKey_Escape)) legend_open = false;
        }
        // The tabs in front, once the windows have been docked (the frame after they first appear).
        if (laid_out_at >= 0 && frames == laid_out_at + 1) {
            for (const auto& name : front) select_tab(name.c_str());
            if (!front.empty()) ImGui::SetWindowFocus(front.back().c_str());
            front.clear();
            laid_out_at = -1;
        }
        if (seat_asked) {
            change_seat(seat_asked->first, seat_asked->second);
            seat_asked.reset();
        }
        // «Расписание» asked for the session anew: the route's file read again, or another start.
        if (timetable.asked.reread || timetable.asked.start_s) {
            const auto ask = std::exchange(timetable.asked, {});
            if (route_base && simulator && !on_route.empty() && line && line->name == on_route) {
                const auto base = route_base;
                const std::string seat_name = role == sg::Role::dsp && station != sg::StationId::none && ix(station) < infra().stations.size()
                                                  ? infra().at(station).name : route_base_seat;
                take_route(base, ask.start_s ? tr("The session is started anew from the time asked") : tr("The timetable's file is read again, the session is started anew"),
                           seat_name, ask.start_s);
            }
        }
        return open;
    }
};

Workplace::Workplace(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
Workplace::~Workplace() = default;

void Workplace::between_frames() {
    impl_->between_frames();
}

void Workplace::save_layout() {
    impl_->write_layout();
}

std::unique_ptr<Workplace> Workplace::open(const WorkplaceOptions& options, const dispatch::Fonts& fonts, std::string& error) {
    auto impl = std::make_unique<Impl>();
    impl->options = options;
    impl->fonts = fonts;
    impl->read_sound();
    // "dnc", or on a server's line "dnc:Западный,Восточный": the ДНЦ of those dispatch sections.
    const bool seat_dnc = options.seat == "dnc" || options.seat.starts_with("dnc:");
    // The seat asked for is the server's to give: taken once its line has come.
    const auto want_seat = [&] {
        if (seat_dnc) {
            std::vector<std::string> sections; // none named: every section of the line
            for (std::size_t at = 4; at < options.seat.size();) {
                const auto end = std::min(options.seat.find(',', at), options.seat.size());
                if (end > at) sections.push_back(options.seat.substr(at, end - at));
                at = end + 1;
            }
            impl->wanted = Impl::Wanted{sg::Role::dnc, {}, std::move(sections)};
        } else if (options.seat.starts_with("hump:")) {
            impl->wanted = Impl::Wanted{sg::Role::hump, options.seat.substr(5), {}};
        } else if (!options.seat.empty()) {
            impl->wanted = Impl::Wanted{sg::Role::dsp, options.seat, {}};
        }
    };
    const auto read_script = [&] {
        std::string token;
        for (const char c : options.script + ";") {
            if (c != ';') {
                token += c;
                continue;
            }
            if (!token.empty()) impl->script.push_back(std::move(token));
            token.clear();
        }
    };
    if (options.embedded) {
        // The game's window: the line of the server the game is connected to, nothing of its own.
        if (!options.connector) {
            error = tr("no connection");
            return nullptr;
        }
        impl->embedded = true;
        impl->net_menu = false;
        impl->records = options.records;
        want_seat();
        read_script();
        impl->connect(ServerAsk{});
        return std::unique_ptr<Workplace>(new Workplace(std::move(impl)));
    }
    impl->lines = trainer_lines(options.line.parent_path());
    sim::LineResult loaded;
    // The line chosen last, when the program was not told which.
    if (options.line_default && !options.layouts.empty())
        if (const auto last = read_file(impl->line_file()))
            for (const auto& choice : impl->lines)
                if (utf8(choice.file.stem()) == *last && choice.file != options.line) loaded = sim::load_line(choice.file);
    // A real route asked for: built here, before the window has anything to show.
    std::string route_note, route_failed;
    // Or the route that was open last, with the seat taken there (the game's folder moved away: the
    // program's own line, and a word why).
    if (options.line_default && !options.layouts.empty() && options.route.empty() && options.routes.open && options.play.empty() && options.connect.empty())
        if (const auto last = read_file(impl->route_file())) {
            const auto cut = last->find('\n');
            const std::string name = last->substr(0, cut), seat_name = cut == std::string::npos ? std::string() : last->substr(cut + 1);
            const auto root = read_file(impl->root_file());
            if (!name.empty() && root && !root->empty()) {
                auto built = options.routes.open(path_of(*root), name, route_note);
                if (built.ok()) {
                    loaded.line = impl->seated(built.line, seat_dnc || !options.seat.empty() ? (seat_dnc ? std::string() : options.seat) : seat_name);
                    loaded.error.clear();
                    impl->on_route = name;
                } else {
                    route_failed = built.error;
                    route_note.clear();
                }
            }
        }
    if (!options.route.empty()) {
        if (!options.routes.open) {
            error = tr("this program opens no routes of RTS");
            return nullptr;
        }
        loaded = options.routes.open(options.route_root, options.route, route_note);
        if (!loaded.ok()) {
            error = loaded.error;
            return nullptr;
        }
        loaded.line = impl->seated(loaded.line, seat_dnc ? std::string() : options.seat);
        impl->on_route = options.route;
    }
    if (!loaded.ok()) loaded = sim::load_line(options.line);
    if (!loaded.ok()) {
        error = loaded.error;
        return nullptr;
    }
    // «Маршрут RTS…» starts from the game's folder used last (or the one given).
    {
        std::string root = utf8(options.route_root);
        if (root.empty() && !options.layouts.empty())
            if (const auto last = read_file(impl->root_file())) root = *last;
        std::snprintf(impl->route_root, sizeof impl->route_root, "%s", root.c_str());
        std::snprintf(impl->route_name, sizeof impl->route_name, "%s", options.route.c_str());
    }
    impl->line = loaded.line;
    impl->local_line = loaded.line;
    impl->records = options.records;
    const auto& in = *impl->line->infra;
    // The seat: as asked, or the first station the scenario gives to the person.
    impl->role = sg::Role::dsp;
    impl->station = static_cast<sg::StationId>(0);
    for (const auto& hold : impl->line->scenario.controls)
        if (hold.control == sg::Control::dsp && hold.user == sim::player_user)
            if (const auto id = in.station(hold.station); id != sg::StationId::none) {
                impl->station = id;
                break;
            }
    if (seat_dnc) {
        impl->role = sg::Role::dnc;
    } else if (options.seat.starts_with("hump:")) {
        if (options.connect.empty()) {
            error = tr("a hump yard's seat is only on a server's line");
            return nullptr;
        }
    } else if (!options.seat.empty()) {
        const auto id = in.station(options.seat);
        // A seat on a server's line is a station of that line: the simulator's own may have none of the name.
        if (id == sg::StationId::none && options.connect.empty()) {
            error = trf("no station «%s» on the line", options.seat.c_str());
            return nullptr;
        }
        if (id != sg::StationId::none) impl->station = id;
    }
    // A case is looked at over the usual line.
    const bool play_case = !options.play.empty() && [&] {
        const auto text = read_file(path_of(options.play));
        return text && dispatch::CaseDesk::looks_like_case(*text);
    }();
    if (options.play.empty() || play_case) {
        impl->start(std::make_unique<sim::Simulator>(impl->line, impl->line->scenario));
        if (play_case) (void)impl->open_file(path_of(options.play), 0, false);
    } else if (!impl->open_file(path_of(options.play), options.until, options.until != 0, options.seat.empty())) {
        error = impl->message;
        return nullptr;
    }
    // A fresh scenario's stations of the person, when he sits elsewhere: a bot
    // ДСП takes them (a recording keeps its own holders).
    if (options.play.empty()) {
        const auto& st = impl->simulator->world().state();
        for (std::size_t i = 0; i < st.stations.size(); ++i) {
            const auto& hold = st.stations[i];
            if (hold.control != sg::Control::dsp || hold.user != sim::player_user) continue;
            if (impl->role == sg::Role::dsp && static_cast<sg::StationId>(i) == impl->station) continue;
            sim::SimAction a;
            a.kind = sim::SimAction::Kind::set_control;
            a.object = in.stations[i].name;
            a.control = sg::Control::dsp;
            a.user = sim::dsp_bot_user + static_cast<std::uint32_t>(i);
            impl->act(std::move(a));
        }
    }
    if (impl->role == sg::Role::dnc && impl->simulator->dnc() != "player") {
        sim::SimAction a;
        a.kind = sim::SimAction::Kind::dnc;
        a.object = "player";
        impl->act(std::move(a));
    }
    read_script();
    // The seat's own action takes a tick (a still capture's time does not run).
    if (impl->simulator->queued() > 0 && impl->paused) impl->step_once();
    if (!options.select.empty() && impl->desk) {
        const auto colon = options.select.find(':');
        if (colon != std::string::npos) {
            const std::string kind = options.select.substr(0, colon);
            diagram::Pick pick;
            pick.kind = kind == "switch" ? diagram::PickKind::switch_ : kind == "section" ? diagram::PickKind::section : kind == "train" ? diagram::PickKind::train : kind == "crossing" ? diagram::PickKind::crossing : diagram::PickKind::signal;
            pick.key = options.select.substr(colon + 1);
            impl->desk->select(pick);
        }
    }
    if (!route_note.empty()) impl->say(route_note, Tone::ok);
    if (!route_failed.empty()) impl->say(route_failed, Tone::error);
    impl->read_server_form();
    impl->net_menu = !options.trainer_only || !options.connect.empty();
    if (!options.connect.empty()) {
        want_seat();
        std::snprintf(impl->connect_address, sizeof impl->connect_address, "%s", options.connect.c_str());
        if (!options.nick.empty()) std::snprintf(impl->connect_nick, sizeof impl->connect_nick, "%s", options.nick.c_str());
        std::snprintf(impl->connect_password, sizeof impl->connect_password, "%s", options.password.c_str());
        if (impl->connect_nick[0] == 0) std::snprintf(impl->connect_nick, sizeof impl->connect_nick, "%s", "arm");
        impl->connect(ServerAsk{impl->connect_address, impl->connect_nick, impl->connect_password});
        impl->connect_open = true;
    }
    return std::unique_ptr<Workplace>(new Workplace(std::move(impl)));
}

bool Workplace::frame(const double time, const double dt, const bool still, const bool shown) { return impl_->frame(time, dt, still, shown); }

bool Workplace::has_keyboard() const { return impl_->embedded && impl_->keyboard; }

bool Workplace::takes_escape() const { return has_keyboard() && (impl_->legend_open || (impl_->diagram_desk() && impl_->diagram_desk()->escapable())); }

bool Workplace::script_done() const { return impl_->script_at >= impl_->script.size() && impl_->script_wait == 0; }

int Workplace::settle_frames() const { return 12 + static_cast<int>(impl_->script.size()) * 2; }

std::string Workplace::title() const {
    if (!impl_->line) return tr("Console (АРМ) of the DSP and the DNC");
    const auto& in = impl_->infra();
    if (impl_->on_line) {
        if (!impl_->client) return trf("openRTS · АРМ, server: %s", impl_->line->name.c_str());
        if (impl_->role == sg::Role::hump) return trf("openRTS · АРМ ДСПГ, server: %s", in.at(impl_->client->hello().station).name.c_str());
        return impl_->role == sg::Role::dnc ? trf("openRTS · АРМ ДНЦ, server: %s", impl_->line->name.c_str())
                                            : trf("openRTS · АРМ ДСП, server: %s", in.at(impl_->client->hello().station).name.c_str());
    }
    return impl_->role == sg::Role::dnc ? trf("openRTS · АРМ ДНЦ, simulator: %s", impl_->line->name.c_str())
                                        : trf("openRTS · АРМ ДСП, simulator: %s", in.at(impl_->station).name.c_str());
}

} // namespace openrts::dispatch

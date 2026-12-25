// The recordings of simulator sessions kept as regression tests
// (tests/data/signalling/*.json5, docs/signalling-recordings.md): each is
// played again on the simulator's line and must end in the state whose hash it
// carries. A dispatcher saves a recording in the АРМ («Сохранить запись»), a
// developer puts the file into that folder.
//
//   openrts_signalling_replay                 every recording of the folder
//   openrts_signalling_replay --rebless       the same, and where the end differs the file gets the
//                                             new end and the rules' version of today; what changed
//                                             is printed (a rules' change made on purpose)
//   openrts_signalling_replay --generate      writes this program's own recordings again
//   openrts_signalling_replay --journal [file] prints the journal of what happens while it plays
//   --train <number or id>                    with it: where that train's head and tail are each time
//                                             it stops, starts or turns round
//   --data <folder>, --line <file>            another folder, another line

#include <openrts/signalling/canonical.hpp>
#include <openrts/signalling/sim/recording.hpp>
#include <openrts/signalling/sim/simulator.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace {

using namespace openrts::signalling;
namespace sim = openrts::signalling::sim;

int failures = 0;

std::string read_file(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

void write_file(const std::filesystem::path& file, const std::string& text) {
    std::ofstream out(file, std::ios::binary);
    out << text;
}

// --- This program's own recordings: scripts on the live simulator

struct Script {
    std::shared_ptr<const sim::Line> line;
    std::unique_ptr<sim::Simulator> sim;
    std::vector<Reply> replies;
    Actor dsp{sim::player_user, 1, Role::dsp};

    Script(std::shared_ptr<const sim::Line> l, const sim::Scenario& scenario) : line(std::move(l)), sim(std::make_unique<sim::Simulator>(line, scenario)) {}

    [[nodiscard]] const Infrastructure& in() const { return sim->infra(); }
    [[nodiscard]] const State& st() const { return sim->world().state(); }
    [[nodiscard]] SignalId signal(const std::string& name) const { return in().signal("Берёзово:" + name); }
    [[nodiscard]] SectionId section(const std::string& name) const { return in().section("Берёзово:" + name); }
    [[nodiscard]] SwitchId sw(const std::string& number) const { return in().sw("Берёзово:" + number); }
    [[nodiscard]] bool occupied(const std::string& name) const { return st().sections[ix(section(name))].occupancy != Occupancy::free; }

    void run(int ticks) {
        for (int i = 0; i < ticks; ++i) {
            const auto& out = sim->step();
            replies.insert(replies.end(), out.world.replies.begin(), out.world.replies.end());
        }
    }
    template <class Condition> void until(Condition done, int limit = 20000) {
        for (int i = 0; i < limit && !done(); ++i) run(1);
    }
    Reply command(CommandBody body, const std::string& reason = {}, std::uint64_t confirm = 0) {
        const auto id = sim->submit(dsp, std::move(body), reason, confirm);
        run(1);
        for (const auto& r : replies)
            if (r.command == id) return r;
        return {};
    }
    // A responsible command: both steps.
    Reply responsible(const CommandBody& body, const std::string& reason) {
        const auto first = command(body);
        run(15); // the dispatcher reads the dialog
        return command(body, reason, first.confirm_token);
    }
    [[nodiscard]] SetRoute route(const std::string& from, const std::string& to_section, RouteKind kind = RouteKind::train) const {
        SetRoute r;
        r.start = signal(from);
        r.end.section = section(to_section);
        r.kind = kind;
        return r;
    }
    [[nodiscard]] bool standing(const std::string& number) const {
        for (const auto& t : sim->trains())
            if (t.number == number) return t.speed_mm_s == 0;
        return false;
    }
    void save(const std::filesystem::path& folder, const char* name, const char* title) const {
        write_file(folder / name, sim::write_recording(sim::make_recording(*sim, title), *sim));
        std::printf("written %s: %zu inputs, ends at tick %llu, hash %s\n", name, sim->inputs().size(), static_cast<unsigned long long>(sim->tick()),
                    sim->hash().c_str());
    }
};

sim::Scenario scenario_with(std::vector<sim::TrainPlan> trains, bool professional = false) {
    sim::Scenario s;
    s.professional = professional;
    s.controls.push_back({"Берёзово", Control::dsp, sim::player_user});
    s.trains = std::move(trains);
    return s;
}

void generate(const std::shared_ptr<const sim::Line>& line, const std::filesystem::path& folder) {
    std::filesystem::create_directories(folder);
    {
        // A reception and a departure each way, a stop on the timetable.
        Script s(line, scenario_with({{"301", 0, +1, 0, "", 350, 100, {{"Берёзово", 30}}, false}, {"2402", 1, -1, 30, "", 650, 70, {}, false}}));
        s.run(20);
        (void)s.command(s.route("Н", "IП"));
        s.run(40);
        (void)s.command(s.route("Ч", "IIП"));
        s.until([&] { return s.occupied("IП") && s.standing("301"); });
        s.run(100);
        (void)s.command(s.route("НI", "Пр-I-1"));
        s.until([&] { return s.occupied("IIП") && s.standing("2402"); });
        s.run(50);
        (void)s.command(s.route("ЧII", "Л-II-1"));
        s.until([&] { return !s.occupied("IП") && !s.occupied("IIП") && !s.occupied("НДП") && !s.occupied("ЧДП"); });
        s.run(300);
        s.save(folder, "01-route.json5", "Маршруты приёма и отправления в обе стороны, стоянка по расписанию");
    }
    {
        // A cancel with the train on the approach: 3 minutes; then the route again.
        Script s(line, scenario_with({{"301", 0, +1, 0, "", 350, 100, {}, false}}));
        s.run(20);
        auto set = s.command(s.route("Н", "IП"));
        const auto approach = s.in().at(s.signal("Н")).approach;
        s.until([&] { return !approach.empty() && s.st().sections[ix(approach.front())].occupancy != Occupancy::free; });
        s.run(20);
        (void)s.command(CancelRoute{set.instance});
        s.until([&] { return s.st().instance(set.instance) == nullptr; });
        s.run(50);
        // A shunting route cancelled with nothing on its approach: 4 s, not a minute.
        set = s.command(s.route("М1", "IIП", RouteKind::shunting));
        s.run(30);
        (void)s.command(CancelRoute{set.instance});
        s.until([&] { return s.st().instance(set.instance) == nullptr; });
        s.run(20);
        (void)s.command(s.route("Н", "IП"));
        s.until([&] { return s.occupied("IП") && s.standing("301"); });
        s.run(100);
        s.save(folder, "02-cancel-delay.json5", "Отмена маршрута с выдержкой 3 мин (поезд на участке приближения) и 4 с (свободен)");
    }
    {
        // A false occupancy, the route refused, the invitation held until the head has passed.
        Script s(line, scenario_with({{"301", 0, +1, 0, "", 350, 100, {}, false}}));
        s.run(20);
        s.sim->act({sim::SimAction::Kind::false_occupancy, "Берёзово:9СП", true});
        s.run(30);
        const auto waiting = s.command(s.route("Н", "IП"));
        s.run(30);
        if (waiting.instance != RouteInstanceId::none) (void)s.command(CancelRoute{waiting.instance});
        const auto approach = s.in().at(s.signal("Н")).approach;
        s.until([&] { return !approach.empty() && s.st().sections[ix(approach.front())].occupancy != Occupancy::free && s.standing("301"); });
        s.run(50);
        Invitation ask;
        ask.signal = s.signal("Н");
        ask.end.section = s.section("IП");
        (void)s.responsible(ask, "ложная занятость 9СП, поезд 301 принимается по пригласительному сигналу");
        s.run(20);
        Invitation beat = ask;
        beat.held = true;
        for (int i = 0; i < 3000 && !s.occupied("НП"); ++i) {
            if (i % 3 == 0) (void)s.sim->submit(s.dsp, beat);
            s.run(1);
        }
        s.until([&] { return s.occupied("IП") && s.standing("301"); });
        // The sections behind it are released by hand: 9СП did not work under the train.
        ArtificialRelease release;
        for (const char* name : {"НП", "1СП", "9СП"})
            if (s.st().sections[ix(s.section(name))].locked_by != RouteInstanceId::none) release.sections.push_back(s.section(name));
        if (!release.sections.empty()) (void)s.responsible(release, "ложная занятость 9СП, поезд 301 прибыл на I путь в полном составе");
        s.run(1900);
        s.sim->act({sim::SimAction::Kind::false_occupancy, "Берёзово:9СП", false});
        s.run(50);
        s.save(folder, "03-invitation.json5", "Ложная занятость 9СП: пригласительный сигнал с удержанием и искусственное размыкание");
    }
    {
        // The direction of track II changed, a departure by the wrong track, and back. Rules 11: the
        // departure asked before the direction is refused (it waited in the queue before), so it is
        // asked again once the direction is changed. 04-direction.json5 of the folder is the recording
        // of rules 10 with the one request, kept as it was made (docs/signalling-recordings.md); this
        // script writes 07. Rules 14: Липовая asks for the direction back only for a train of its own
        // waiting to depart onto track II: 2004, put on its track II while 2003 runs (2003 is received on 4).
        Script s(line, scenario_with({{"2003", 1, +1, 0, "Берёзово:IIП", 400, 70, {}, false}, {"2004", 1, -1, 50, "Липовая:IIП", 400, 70, {}, false}}));
        s.run(20);
        const auto stretch = s.in().stretch("Берёзово — Липовая");
        std::uint8_t track = 0;
        for (std::size_t i = 0; i < s.in().at(stretch).tracks.size(); ++i)
            if (s.in().at(stretch).tracks[i].name == "II") track = static_cast<std::uint8_t>(i);
        (void)s.command(s.route("НII", "Пр-II-1")); // refused: the direction first
        s.run(30);
        (void)s.command(ChangeDirection{stretch, track});
        s.until([&] { return s.st().stretches[ix(stretch)][track].dir == +1 && s.st().stretches[ix(stretch)][track].changing_until == 0; });
        s.run(20);
        (void)s.command(s.route("НII", "Пр-II-1"));
        s.until([&] { return !s.occupied("IIП") && !s.occupied("6СП") && !s.occupied("4СП") && !s.occupied("ЧП"); });
        s.run(100);
        // The direction is Липовая's to ask back now, not Берёзово's.
        (void)s.command(ChangeDirection{stretch, track});
        // Липовая (the automation) takes the train in by НД and, the stretch free, asks for the direction
        // back for 2004.
        const auto asked = [&] { return s.st().stretches[ix(stretch)][track].asked != 0 && s.st().stretches[ix(stretch)][track].changing_until == 0; };
        s.until(asked);
        s.run(50);
        (void)s.command(GiveConsent{stretch, track, false}); // not yet
        s.run(100);
        s.until(asked); // five minutes later it asks again (rules 14; a minute under rules 11 to 13)
        s.run(30);
        (void)s.command(GiveConsent{stretch, track, true});
        s.until([&] { return s.st().stretches[ix(stretch)][track].dir == -1; });
        s.run(100);
        s.save(folder, "07-direction-departure.json5",
               "Смена направления по II пути перегона Берёзово — Липовая, затем отправление по неправильному пути (до смены — отказ)");
    }
    {
        // «Профессиональные»: no queue, every obstacle is a refusal in the journal.
        Script s(line, scenario_with({{"301", 0, +1, 0, "", 350, 100, {}, false}, {"М5", 3, +1, 0, "Берёзово:5П", 40, 40, {}, false}}, true));
        s.run(20);
        (void)s.command(s.route("Н", "3П"));
        s.run(10);
        (void)s.command(s.route("ЧI", "Л-I-1")); // over the locked throat
        (void)s.command(s.route("Н", "IП"));     // a second route from Н
        (void)s.command(s.route("Ч", "5П"));     // no such route
        (void)s.command(s.route("НД", "IIП"));   // free: set
        s.run(40);
        (void)s.command(Block{ref(s.sw("6")), true});
        (void)s.command(s.route("Ч", "4П")); // over the blocked switch
        (void)s.command(Block{ref(s.sw("6")), false});
        (void)s.command(s.route("Н5", "7П", RouteKind::shunting)); // a shunting move into the dead end
        s.run(60);
        (void)s.command(ThrowSwitch{s.sw("14"), true, false}); // locked in the shunting route
        (void)s.command(CloseTrack{s.section("4П"), true});
        (void)s.command(s.route("Ч", "4П")); // a closed track
        s.until([&] { return s.occupied("7П") && s.standing("М5"); }, 4000);
        s.until([&] { return s.occupied("3П") && s.standing("301"); });
        s.run(100);
        s.save(folder, "05-refusal.json5", "«Профессиональные» правила: отказы строкой в протоколе, перевод стрелок 3 с, маневры в тупик");
    }
    {
        // From a snapshot taken in the middle of a session: faults, control of a station, the link.
        sim::Scenario scenario = scenario_with({{"301", 0, +1, 0, "", 350, 100, {{"Берёзово", 30}}, false}, {"2402", 1, -1, 60, "", 650, 70, {}, false}});
        scenario.dnc_bot = true;
        Script before(line, scenario);
        before.run(20);
        (void)before.command(before.route("Н", "3П"));
        before.sim->act({sim::SimAction::Kind::lamp_fault, "Берёзово:Ч", true, LampFault::permissive});
        before.run(900);
        std::string error;
        Script s(line, scenario);
        s.sim = sim::read_snapshot(sim::write_snapshot(*before.sim), line, error);
        if (!s.sim) {
            std::fprintf(stderr, "FAIL: the snapshot for 06 does not read: %s\n", error.c_str());
            ++failures;
            return;
        }
        s.run(10);
        (void)s.command(s.route("Ч", "IIП")); // Ч cannot show a permissive light
        s.sim->act({sim::SimAction::Kind::switch_control, "Берёзово:4", true});
        s.run(50);
        s.sim->act({sim::SimAction::Kind::switch_control, "Берёзово:4", false});
        s.sim->act({sim::SimAction::Kind::lamp_fault, "Берёзово:Ч", true, LampFault::none});
        s.sim->act({sim::SimAction::Kind::link, "", false});
        s.run(100);
        s.sim->act({sim::SimAction::Kind::link, "", true});
        s.run(20);
        (void)s.command(Reopen{s.signal("Ч")});
        // Липовая: its bot ДСП asks for control, then the simulator's hand gives Берёзово to central control and back.
        s.sim->act({sim::SimAction::Kind::bot_request, "Липовая", true});
        s.run(100);
        s.sim->act({sim::SimAction::Kind::set_control, "Берёзово", true, LampFault::none, {}, {}, Control::nobody, 0});
        s.run(30);
        (void)s.command(RequestControl{s.in().station("Берёзово"), true});
        s.run(60);
        (void)s.command(AcceptControl{s.in().station("Берёзово"), true});
        s.until([&] { return s.occupied("IIП"); });
        s.run(300);
        s.save(folder, "06-from-snapshot.json5", "Со снимка: перегоревшая лампа, потеря контроля стрелки, потеря связи, запрос управления у ДНЦ");
    }
}

// --- Playing them

std::string traced; // --train: the train whose place is printed

// "dir -1, head НП 36.5 of 117.0 m, tail 1СП, speed 0.0 m/s".
std::string place_text(const sim::Simulator& s, const sim::Train& t) {
    const auto& in = s.infra();
    if (t.edges.empty()) return "nowhere";
    const auto section = [&](std::uint32_t e) { return in.at(in.edges[e].section).name; };
    char text[256];
    std::snprintf(text, sizeof text, "dir %+d, head %s %.1f of %.1f m, tail %s, edges %zu, speed %.1f m/s%s%s", t.dir, section(t.edges.front()).c_str(),
                  t.head_mm / 1000.0, in.edges[t.edges.front()].length_mm / 1000.0, section(t.edges.back()).c_str(), t.edges.size(),
                  t.speed_mm_s / 1000.0, t.held ? ", held" : "", t.shunting ? ", shunting" : "");
    return text;
}

void play(const std::filesystem::path& file, const std::shared_ptr<const sim::Line>& line, bool rebless, bool journal) {
    const auto name = file.filename().string();
    const auto read = sim::read_recording(read_file(file), *line);
    if (!read.ok()) {
        std::fprintf(stderr, "FAIL: %s: %s\n", name.c_str(), read.error.c_str());
        ++failures;
        return;
    }
    const auto& recording = *read.recording;
    std::string was;
    const auto result = sim::replay(recording, line, [&](const sim::Simulator& s, const sim::StepOutput& out) {
        if (!traced.empty())
            for (const auto& t : s.trains()) {
                if (t.number != traced && std::to_string(static_cast<unsigned>(t.id)) != traced) continue; // its id too: a console may not pass Cyrillic
                char key[64];
                std::snprintf(key, sizeof key, "%d %d %d %d", t.dir, t.speed_mm_s == 0 ? 0 : 1, t.held ? 1 : 0, t.speed_mm_s == 0 ? t.head_mm : 0);
                if (was != key) std::printf("      %s  %s: %s\n", clock_text(s.tick(), s.start_s(), true).c_str(), t.number.c_str(), place_text(s, t).c_str());
                was = key;
            }
        if (!journal) return;
        for (const auto& e : out.world.journal)
            std::printf("      %s  %-10s %s\n", clock_text(e.tick, s.start_s(), true).c_str(),
                        e.station == StationId::none ? "" : s.infra().at(e.station).name.c_str(), e.text.c_str());
    });
    if (!result.ok()) {
        std::fprintf(stderr, "FAIL: %s: %s\n", name.c_str(), result.error.c_str());
        ++failures;
        return;
    }
    if (result.matches && recording.rules == rules_version) {
        std::printf("ok    %s: %zu inputs, tick %llu, hash %s\n", name.c_str(), recording.inputs.size(), static_cast<unsigned long long>(result.tick),
                    result.hash.c_str());
        return;
    }
    // What changed: the hash, the rules' version, and the lines of the end state that differ.
    std::vector<std::string> lines;
    for (const auto& note : read.notes) lines.push_back(note);
    if (!result.matches) lines.push_back("hash " + recording.end_hash + " -> " + result.hash);
    if (recording.rules != rules_version) lines.push_back("rules " + std::to_string(recording.rules) + " -> " + std::to_string(rules_version));
    if (!result.matches && recording.end_state.is_object())
        for (const auto& line_text : sim::state_difference(canonical_text(recording.end_state), result.sim->state_text())) lines.push_back(line_text);
    if (rebless) {
        auto blessed = recording;
        blessed.rules = rules_version;
        blessed.end_hash = result.hash;
        const auto snapshot = result.sim->snapshot();
        if (const auto* state = snapshot.find("sim")) blessed.end_state = *state;
        write_file(file, sim::write_recording(blessed, *result.sim));
        std::printf("BLESS %s\n", name.c_str());
    } else if (result.matches) {
        std::printf("ok    %s (made under older rules; its end is the same)\n", name.c_str());
    } else {
        std::fprintf(stderr, "FAIL: %s: played to another state\n", name.c_str());
        ++failures;
    }
    for (const auto& text : lines) std::fprintf(result.matches || rebless ? stdout : stderr, "      %s\n", text.c_str());
    if (!result.matches && !rebless)
        std::fprintf(stderr, "      if the rules were changed on purpose: raise rules_version and run this program with --rebless\n");
}

} // namespace

int main(int argc, char** argv) {
    openrts::ui::set_ui_language(openrts::ui::UiLanguage::russian);
    std::filesystem::path data = std::filesystem::path(OPENRTS_SOURCE_DIR) / "tests" / "data" / "signalling";
    std::filesystem::path line_file = std::filesystem::path(OPENRTS_SOURCE_DIR) / "arm" / "demo" / "sim-line.json5";
    bool rebless = false, make = false, journal = false;
    std::vector<std::filesystem::path> files;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--rebless") == 0) rebless = true;
        else if (std::strcmp(argv[i], "--generate") == 0) make = true;
        else if (std::strcmp(argv[i], "--journal") == 0) journal = true;
        else if (std::strcmp(argv[i], "--train") == 0 && i + 1 < argc) traced = argv[++i];
        else if (std::strcmp(argv[i], "--data") == 0 && i + 1 < argc) data = argv[++i];
        else if (std::strcmp(argv[i], "--line") == 0 && i + 1 < argc) line_file = argv[++i];
        else files.emplace_back(argv[i]);
    }
    const auto loaded = sim::load_line(line_file);
    if (!loaded.ok()) {
        std::fprintf(stderr, "FAIL: %s\n", loaded.error.c_str());
        return 1;
    }
    if (make) {
        generate(loaded.line, data);
        return failures == 0 ? 0 : 1;
    }
    if (files.empty()) {
        std::error_code ec;
        for (const auto& entry : std::filesystem::directory_iterator(data, ec))
            if (entry.path().extension() == ".json5") files.push_back(entry.path());
        std::sort(files.begin(), files.end());
        if (files.empty()) {
            std::fprintf(stderr, "FAIL: no recordings in %s\n", data.string().c_str());
            return 1;
        }
    }
    for (const auto& file : files) play(file, loaded.line, rebless, journal);
    if (failures == 0) std::printf("signalling replay: %zu recordings%s\n", files.size(), rebless ? " (reblessed where they differed)" : " played to their hashes");
    return failures == 0 ? 0 : 1;
}

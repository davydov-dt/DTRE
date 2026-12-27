// openRTS's САВПЭ and a path edited while it works (docs/savpe.md): its
// stops are the path's as it is now, whatever address its route lies at
// (testers 2026-12-25: a path extended point by point kept the stops of
// its first version).
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include <openrts/core/vfs.hpp>
#include <openrts/formats/track_database.hpp>
#include <openrts/formats/track_sections.hpp>
#include <openrts/simulation/dispatcher.hpp>
#include <openrts/simulation/electronic_map.hpp>
#include <openrts/simulation/speed_limits.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/simulation/train_route.hpp>
#include <openrts/ui/text.hpp>

#include "savpe_voice.hpp"

namespace {

using namespace openrts;
using viewer::SavpeVoice;

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (condition) return;
    ++failures;
    std::cerr << "FAIL: " << what << '\n';
}

std::string platform(const int id, const double offset, const int other, const std::string& station) {
    return "PlatformItem ( TrItemId ( " + std::to_string(id) + " ) TrItemRData ( 0 0 " + std::to_string(offset) + " 0 0 ) TrItemSData ( "
        + std::to_string(offset) + " 00000006 ) PlatformName ( \"" + station + "\" ) Station ( \"" + station + "\" ) PlatformTrItemData ( 00000000 "
        + std::to_string(other) + " ) )\n";
}

// end 10 - [1: 3000 m] - end 11, platforms at 300-500, 1000-1200, 1700-1900 and 2500-2700 m.
std::unique_ptr<simulation::TrackNetwork> line() {
    std::string sections, refs, items;
    for (int i = 0; i < 30; ++i) sections += "1 0 0 0 0 1 1 00 0 0 0 0 " + std::to_string(100.0 * i) + " 0 0 0 ";
    const double starts[] = {300.0, 1000.0, 1700.0, 2500.0};
    const char* names[] = {"Alpha", "Bravo", "Charlie", "Delta"};
    for (int p = 0; p < 4; ++p) {
        items += platform(2 * p, starts[p], 2 * p + 1, names[p]) + platform(2 * p + 1, starts[p] + 200.0, 2 * p, names[p]);
        refs += "TrItemRef ( " + std::to_string(2 * p) + " ) TrItemRef ( " + std::to_string(2 * p + 1) + " ) ";
    }
    const std::string tdb = "SIMISA@@@@@@@@@@JINX0T0t______\nTrackDB ( Serial ( 1 ) TrackNodes ( 11\n"
                            "TrackNode ( 1 TrVectorNode ( TrVectorSections ( 30 " + sections + ") TrItemRefs ( 8 " + refs + ") ) TrPins ( 1 1 "
                            "TrPin ( 10 1 ) TrPin ( 11 1 ) ) )\n"
                            "TrackNode ( 10 TrEndNode ( 0 ) UiD ( 0 0 0 0 0 0 0 0 0 0 0 0 ) TrPins ( 1 0 TrPin ( 1 1 ) ) )\n"
                            "TrackNode ( 11 TrEndNode ( 0 ) UiD ( 0 0 0 0 0 0 0 0 0 0 0 0 ) TrPins ( 1 0 TrPin ( 1 0 ) ) )\n"
                            ") TrItemTable ( 8\n" + items + ") )\n";
    auto lengths = formats::parse_track_sections("SIMISA@@@@@@@@@@JINX0T0t______\nTrackSections ( 1 TrackSection ( 1 SectionSize ( 1.5 100 ) ) )\n");
    auto database = formats::parse_track_database(tdb);
    check(lengths.ok() && database.ok(), "the line parses: " + database.error);
    return std::make_unique<simulation::TrackNetwork>(std::move(database), std::move(lengths));
}

std::string straight(const int count, const double x, const double z) {
    std::string out;
    for (int i = 0; i < count; ++i) out += "1 0 0 0 0 1 1 00 0 0 " + std::to_string(x) + " 0 " + std::to_string(z + 100.0 * i) + " 0 0 0 ";
    return out;
}

// end 10 - [1: 3000 m] - switch 20 - [2: 1000 m] - end 11, its platform at
// 300-850 m, or - [3: 1000 m] - end 12, its platform at 350-660 m.
std::unique_ptr<simulation::TrackNetwork> station() {
    const auto pin = [](const int node, const int direction) { return "TrPin ( " + std::to_string(node) + " " + std::to_string(direction) + " ) "; };
    const auto vector = [](const int index, const int count, const std::string& sections, const std::string& refs, const std::string& pins) {
        return "TrackNode ( " + std::to_string(index) + " TrVectorNode ( TrVectorSections ( " + std::to_string(count) + " " + sections + ") " + refs +
               ") TrPins ( 1 1 " + pins + ") )\n";
    };
    const auto end = [](const int index, const std::string& to) {
        return "TrackNode ( " + std::to_string(index) + " TrEndNode ( 0 ) UiD ( 0 0 0 0 0 0 0 0 0 0 0 0 ) TrPins ( 1 0 " + to + ") )\n";
    };
    const std::string tdb = "SIMISA@@@@@@@@@@JINX0T0t______\nTrackDB ( Serial ( 1 ) TrackNodes ( 20\n" +
                            vector(1, 30, straight(30, 0.0, 0.0), "", pin(10, 1) + pin(20, 1)) +
                            vector(2, 10, straight(10, 0.0, 3000.0), "TrItemRefs ( 2 TrItemRef ( 0 ) TrItemRef ( 1 ) ) ", pin(20, 0) + pin(11, 1)) +
                            vector(3, 10, straight(10, 5.0, 3000.0), "TrItemRefs ( 2 TrItemRef ( 2 ) TrItemRef ( 3 ) ) ", pin(20, 0) + pin(12, 1)) +
                            end(10, pin(1, 1)) + end(11, pin(2, 0)) + end(12, pin(3, 0)) +
                            "TrackNode ( 20 TrJunctionNode ( 0 7 0 ) UiD ( 0 0 55 0 0 0 0 0 0 0 0 0 ) TrPins ( 1 2 " + pin(1, 0) + pin(2, 1) + pin(3, 1) +
                            ") )\n) TrItemTable ( 4\n" + platform(0, 300.0, 1, "Omega") + platform(1, 850.0, 0, "Omega") + platform(2, 350.0, 3, "Omega") +
                            platform(3, 660.0, 2, "Omega") + ") )\n";
    auto lengths = formats::parse_track_sections("SIMISA@@@@@@@@@@JINX0T0t______\nTrackSections ( 1 TrackSection ( 1 SectionSize ( 1.5 100 ) ) )\n");
    auto database = formats::parse_track_database(tdb);
    check(lengths.ok() && database.ok(), "the station parses: " + database.error);
    return std::make_unique<simulation::TrackNetwork>(std::move(database), std::move(lengths));
}

// end 10 - [1: 3000 m] - end 11 with Omega's two platforms in a row, at
// 1000-1268 m and at 1281-1539 m, and a third of its own at 1900-2100 m.
std::unique_ptr<simulation::TrackNetwork> row() {
    const auto end = [](const int index, const int direction) {
        return "TrackNode ( " + std::to_string(index) + " TrEndNode ( 0 ) UiD ( 0 0 0 0 0 0 0 0 0 0 0 0 ) TrPins ( 1 0 TrPin ( 1 " + std::to_string(direction) + " ) ) )\n";
    };
    const std::string tdb = "SIMISA@@@@@@@@@@JINX0T0t______\nTrackDB ( Serial ( 1 ) TrackNodes ( 11\nTrackNode ( 1 TrVectorNode ( TrVectorSections ( 30 " +
                            straight(30, 0.0, 0.0) +
                            ") TrItemRefs ( 6 TrItemRef ( 0 ) TrItemRef ( 1 ) TrItemRef ( 2 ) TrItemRef ( 3 ) TrItemRef ( 4 ) TrItemRef ( 5 ) ) ) TrPins ( 1 1 TrPin ( 10 1 ) TrPin ( 11 1 ) ) )\n" +
                            end(10, 1) + end(11, 0) + ") TrItemTable ( 6\n" + platform(0, 1000.0, 1, "Omega") + platform(1, 1268.0, 0, "Omega") +
                            platform(2, 1281.0, 3, "Omega") + platform(3, 1539.0, 2, "Omega") + platform(4, 1900.0, 5, "Omega") + platform(5, 2100.0, 4, "Omega") + ") )\n";
    auto lengths = formats::parse_track_sections("SIMISA@@@@@@@@@@JINX0T0t______\nTrackSections ( 1 TrackSection ( 1 SectionSize ( 1.5 100 ) ) )\n");
    auto database = formats::parse_track_database(tdb);
    check(lengths.ok() && database.ok(), "the row parses: " + database.error);
    return std::make_unique<simulation::TrackNetwork>(std::move(database), std::move(lengths));
}

simulation::PathPlan to(const double end) {
    return {.name = "path", .start = {1, 50.0, true}, .points = {{.kind = simulation::PlanPointKind::end, .node = 1, .offset = end}}};
}

} // namespace

int main() {
    const auto network = line();
    const core::Vfs vfs;
    const auto stops = [&](SavpeVoice& voice, const SavpeVoice::Setup& setup) {
        if (!voice.fits(setup)) {
            std::string log;
            voice.make(setup, *network, vfs, log);
        }
        return voice.all_stops().size();
    };
    const auto setup_of = [](const simulation::TrainRoute* route) {
        return SavpeVoice::Setup{.train = 7, .route = route, .script = *core::VirtualPath::parse("TRAINS/TRAINSET/none/none.sms"), .route_folder = "none"};
    };

    // The new route where the old one lay.
    {
        SavpeVoice voice;
        auto route = simulation::build_route(*network, to(800.0));
        check(route.ok() && stops(voice, setup_of(&route)) == 1, "the first version: one stop");
        const auto same = route;
        check(same.made == route.made && voice.fits(setup_of(&route)), "the same route, looked at again: nothing made anew");
        route = simulation::build_route(*network, to(2900.0));
        check(stops(voice, setup_of(&route)) == 4, "extended: four stops, not the first version's");
        route = simulation::build_route(*network, to(1500.0));
        check(stops(voice, setup_of(&route)) == 2, "shortened: two");
    }
    // As Track control edits it: the dispatcher's, point after point.
    {
        simulation::Dispatcher dispatcher(*network);
        SavpeVoice voice;
        int at_the_same = 0;
        const simulation::TrainRoute* before = nullptr;
        for (int i = 0; i < 40; ++i) {
            const double ends[] = {800.0, 1500.0, 2100.0, 2900.0};
            const auto plan = to(ends[i % 4]);
            dispatcher.assign(7, plan, simulation::build_route(*network, plan));
            const auto* route = dispatcher.route(7);
            at_the_same += route == before;
            before = route;
            const auto found = stops(voice, setup_of(route));
            check(found == static_cast<std::size_t>(i % 4 + 1), "version " + std::to_string(i) + " of the path: " + std::to_string(found) + " stops");
        }
        std::cout << "a new route at the old one's address " << at_the_same << " times of 39\n";
    }
    // A passenger train without a САВПЭ in its cab: the stops and a timetable's
    // times, nothing said and nothing told of voices.
    {
        const auto route = simulation::build_route(*network, to(2900.0));
        SavpeVoice voice;
        std::string log;
        SavpeVoice::Setup setup{.train = 7, .route = &route, .route_folder = "none"};
        voice.make(setup, *network, vfs, log);
        check(voice.silent() && voice.all_stops().size() == 4 && voice.voices_text().empty() && voice.train_voices().empty(), "the stops alone: " + log);
        auto timetable = simulation::savpe_new_timetable(voice.all_stops());
        timetable.number = 31;
        timetable.path = "path";
        timetable.kind = simulation::SavpeTrainKind::passenger;
        timetable.start = 43200.0;
        timetable.stops[1].stops = false;
        simulation::savpe_make_times(timetable, voice.all_along(), {}, 300.0, 0.0f);
        setup.timetable = &timetable;
        setup.timetable_version = 1;
        check(!voice.fits(setup), "a timetable made: taken anew");
        voice.make(setup, *network, vfs, log);
        check(voice.device().stops().size() == 3 && voice.arrival().size() == 3 && voice.arrival()[2] > voice.arrival()[1] && voice.train_voices().empty(),
              "its three stops with their times: " + log);
        // Along the whole line: nothing said.
        for (int i = 0; i < 280; ++i) voice.update(50.0 + 10.0 * i, -1.0f, 10.0f, 1.0f, nullptr, nullptr, vfs);
        check(voice.said().empty() && voice.place() && *voice.place() > 2800.0, "it follows the train and says nothing");
    }
    // The voice and the doors' order chosen for a train in its timetable
    // (testers 2026-12-27): said along the line; a voice that is not on this
    // computer, the main one, and it is told.
    {
        const auto language = ui::ui_language();
        ui::set_ui_language(ui::UiLanguage::english);
        namespace fs = std::filesystem;
        const auto root = fs::temp_directory_path() / "openrts_savpe_route_test";
        std::error_code error;
        fs::remove_all(root, error);
        const auto put = [&](const std::string& file) {
            const auto path = root / fs::path(std::u8string(file.begin(), file.end()));
            fs::create_directories(path.parent_path());
            std::ofstream(path, std::ios::binary) << "x";
        };
        for (const char* file : {"Alpha.wav", "Bravo.wav", "Charlie.wav", "Delta.wav", "следующая.wav", "двери закрываются.wav", "конечная.wav", "анна/Bravo.wav",
                                 "анна/двери закрываются.wav"})
            put(std::string("SOUND/OPENRTS/SAVPE/none/") + file);
        core::Vfs sounds;
        sounds.mount_directory(root);
        sounds.build_index();
        const auto route = simulation::build_route(*network, to(2900.0));
        const auto told = [&](const std::string& chosen, const bool doors_first, std::string& log) {
            SavpeVoice voice;
            auto setup = setup_of(&route);
            voice.make(setup, *network, sounds, log);
            auto timetable = simulation::savpe_new_timetable(voice.all_stops());
            timetable.number = 6101;
            timetable.path = "path";
            timetable.start = 43200.0;
            timetable.voice = chosen;
            timetable.doors_first = doors_first;
            simulation::savpe_make_times(timetable, voice.all_along(), {}, 300.0, 0.0f);
            setup.timetable = &timetable;
            setup.timetable_version = 1;
            check(!voice.fits(setup), "a timetable made: taken anew");
            log.clear();
            voice.make(setup, *network, sounds, log);
            std::string out;
            for (std::size_t i = 1; i < voice.device().stops().size(); ++i) {
                for (const auto& file : voice.device().departure_files(i)) {
                    const auto folder = file.find("none/");
                    out += (folder == std::string::npos ? file : file.substr(folder + 5)) + ' ';
                }
                out += "| ";
            }
            return out;
        };
        std::string log;
        const std::string usual = "следующая.wav Bravo.wav двери закрываются.wav | следующая.wav Charlie.wav двери закрываются.wav | "
                                  "следующая.wav Delta.wav конечная.wav двери закрываются.wav | ";
        const std::string last = "следующая.wav Delta.wav конечная.wav ";
        const auto main_voice = told("", false, log);
        check(main_voice == usual && log.find("анна") == std::string::npos, "nothing chosen: as it was: " + main_voice);
        const auto turned = told("", true, log);
        check(turned == "двери закрываются.wav следующая.wav Bravo.wav | двери закрываются.wav следующая.wav Charlie.wav | " + last + "двери закрываются.wav | ",
              "the doors first, not to the last stop: " + turned);
        check(log.find("2 of 2") != std::string::npos, "the log tells how many: " + log);
        const auto anna = told("Анна", true, log);
        check(anna == "анна/двери закрываются.wav следующая.wav анна/Bravo.wav | анна/двери закрываются.wav следующая.wav Charlie.wav | " + last +
                          "анна/двери закрываются.wav | ",
              "another voice, the main one's for what it lacks: " + anna);
        check(log.find("«Анна», 1 stops of 4") != std::string::npos, "the log tells the voice: " + log);
        const auto missing = told("Борис", false, log);
        check(missing == usual && log.find("no voice «Борис»") != std::string::npos, "a voice that is not here: the main one, told: " + missing + log);
        fs::remove_all(root, error);
        ui::set_ui_language(language);
    }
    // The leading end by the train's two ends, 200 m long, on a leg from node
    // 1's 50 m on (testers 2026-12-26: a train taken on another track of the
    // last station went back by its length on the screen).
    {
        const auto route = simulation::build_route(*network, to(2900.0));
        const auto& leg = route.legs[0];
        using Place = simulation::TrackLocation;
        const auto lead = [&](const std::optional<Place>& front, const std::optional<Place>& rear) {
            return simulation::savpe_leading_end(leg, front, rear, 200.0).value_or(-1.0);
        };
        const auto is = [](const double at, const double wanted) { return std::abs(at - wanted) < 0.01; };
        check(is(lead(Place{1, 1250.0, true}, Place{1, 1050.0, true}), 1200.0), "both ends on it: the front");
        check(is(lead(Place{7, 40.0, true}, Place{1, 1100.0, true}), 1250.0), "its front gone off it: the train's length past its rear");
        check(is(lead(Place{1, 1100.0, false}, Place{7, 40.0, false}), 1250.0), "the rear leads and has gone off it");
        check(is(lead(Place{1, 60.0, true}, Place{7, 300.0, true}), 10.0), "its rear not on it yet: the front");
        check(is(lead(Place{7, 300.0, false}, Place{1, 60.0, false}), 10.0), "the rear leads, the front not on it yet");
        check(lead(Place{7, 40.0, true}, Place{7, 10.0, true}) < 0.0 && lead({}, {}) < 0.0, "neither on it: not known");
        // Metre by metre off the leg at 1500 m: never back.
        simulation::SavpeReckoning reckoning;
        double was = 1000.0, back = 0.0;
        for (double at = 1000.0; at < 2200.0; at += 1.0) {
            const auto end = [&](const double p) { return p <= 1500.0 ? Place{1, p + 50.0, true} : Place{7, p - 1500.0, true}; };
            auto place = simulation::savpe_leading_end(leg, end(at), end(at - 200.0), 200.0);
            if (place) reckoning.on_path(*place, 1.0);
            else place = reckoning.off_path(1.0, {});
            back = (std::max)(back, was - *place);
            was = *place;
        }
        check(back <= 0.0 && is(was, 2199.0), "taken off its path at a switch: counted on, never back (" + std::to_string(back) + ", " + std::to_string(was) + ")");
    }
    // A station's two platforms in a row (Pavlovsk's 8А and 8Б, 13 m
    // between them): one stop from the first one's beginning, and a train
    // standing at the first is at it. A path that ends at the first: that one.
    {
        const auto yard = row();
        const auto whole = simulation::build_route(*yard, to(2900.0));
        const auto found = simulation::savpe_stops(*yard, whole);
        check(found.size() == 2 && std::abs(found[0].length - 539.0) < 0.1 && std::abs(found[0].far - (1539.0 - 50.0)) < 0.1 && std::abs(found[1].length - 200.0) < 0.1,
              "the two in a row one stop, the third, 361 m on, its own: " + std::to_string(found.size()));
        const auto first = simulation::build_route(*yard, to(1275.0));
        const auto short_way = simulation::savpe_stops(*yard, first);
        check(short_way.size() == 1 && std::abs(short_way[0].far - (1268.0 - 50.0)) < 0.1 && std::abs(short_way[0].length - 268.0) < 0.1, "a path to the first of them");
        for (const auto* stops_of : {&found, &short_way}) {
            if (stops_of->empty()) continue;
            const auto& stop = stops_of->front();
            std::vector<double> along;
            for (const auto& s : *stops_of) along.push_back(s.far);
            simulation::SavpeDevice device(*stops_of, along, simulation::SavpePhrases{});
            double said = -1.0;
            std::size_t changes = 0;
            for (int at = 60; at <= 1260; ++at) { // node 1's metres; the path begins at 50
                const double place = at - 50.0;
                if (at % 10 == 0) changes += device.set_platforms(simulation::savpe_platforms_ahead(*yard, {1, static_cast<double>(at), true}, simulation::SavpeDevice::platform_reach), place, 0).size();
                for (const auto& a : device.update(place, 10.0f, 0.1f))
                    if (a.kind == simulation::SavpeAnnouncement::Kind::arrival && a.stop == 0 && said < 0.0) said = at;
            }
            check(changes == 0 && device.along()[0] == stop.far && std::abs(device.stops()[0].length - stop.length) < 0.1, "the path's own platforms all the way");
            check(std::abs(said - 1000.0) < 2.0, "the arrival at the first one's beginning (" + std::to_string(said) + ")");
        }
        // Standing at the first is standing at the stop: the next told of 15 s on.
        if (found.size() == 2) {
            simulation::SavpeDevice device(found, {found[0].far, found[1].far}, simulation::SavpePhrases{});
            bool told = false;
            for (int place = 800; place <= 1150; ++place) (void)device.update(static_cast<double>(place), 10.0f, 0.1f);
            for (int i = 0; i < 30; ++i)
                for (const auto& a : device.update(1150.0, 0.0f, 1.0f)) told = told || a.kind == simulation::SavpeAnnouncement::Kind::departure;
            check(told, "standing at the first of the row: the next stop told of");
        }
        // Another track's stop in the path: the row's platform whose far end is the nearer.
        auto near_first = short_way, near_second = short_way;
        near_first[0].item = near_second[0].item = 77;
        const auto ahead = simulation::savpe_platforms_ahead(*yard, {1, 500.0, true}, simulation::SavpeDevice::platform_reach);
        simulation::SavpeDevice one(near_first, {1300.0 - 50.0}, simulation::SavpePhrases{}), two(near_second, {1500.0 - 50.0}, simulation::SavpePhrases{});
        (void)one.set_platforms(ahead, 450.0, 0);
        (void)two.set_platforms(ahead, 450.0, 0);
        check(std::abs(one.along()[0] - (1268.0 - 50.0)) < 0.1 && std::abs(one.stops()[0].length - 268.0) < 0.1, "the first of the row");
        check(std::abs(two.along()[0] - (1539.0 - 50.0)) < 0.1 && std::abs(two.stops()[0].length - 539.0) < 0.1, "the second, the row its length");
        (void)two.set_platforms(simulation::savpe_platforms_ahead(*yard, {1, 1270.0, true}, simulation::SavpeDevice::platform_reach), 1270.0 - 50.0, 0);
        check(std::abs(two.stops()[0].length - 539.0) < 0.1, "past the first: the row's length still");
    }
    // The platform of the track the train is really taken on (testers
    // 2026-12-26: 5 and 7 of Тимашевская-1 end 200 m before the path's 9):
    // the way shown and the arrival by it, a 200 m train.
    for (const int thrown_at : {0, 2700}) { // the switch for the other track from the start; 300 m before it
        const auto yard = station();
        const auto route = simulation::build_route(*yard, {.name = "path", .start = {1, 50.0, true}, .points = {{.kind = simulation::PlanPointKind::end, .node = 2, .offset = 900.0}}});
        const auto found = simulation::savpe_stops(*yard, route);
        check(route.ok() && found.size() == 1 && std::abs(found[0].length - 550.0) < 0.1, "the path's stop: Omega's platform of 550 m");
        if (found.empty()) break;
        const auto& leg = route.legs[0];
        simulation::SavpeDevice device(found, {found[0].far}, simulation::SavpePhrases{});
        simulation::SavpeReckoning reckoning;
        double said = -1.0, worst = 0.0;
        std::size_t changes = 0;
        for (int at = 300; at < 3700; ++at) { // node 1's metres, on past the switch
            if (at == (std::max)(thrown_at, 300)) check(yard->throw_junction(20, 1), "the switch thrown");
            const auto end = [&](const int p) {
                return p <= 3000 ? simulation::TrackLocation{1, static_cast<double>(p), true} : simulation::TrackLocation{3, p - 3000.0, true};
            };
            const auto rear = at >= 200 ? std::optional(end(at - 200)) : std::nullopt;
            auto place = simulation::savpe_leading_end(leg, end(at), rear, 200.0);
            if (place) reckoning.on_path(*place, 1.0);
            else place = reckoning.off_path(1.0, {});
            if (at % 10 == 0) changes += device.set_platforms(simulation::savpe_platforms_ahead(*yard, end(at), simulation::SavpeDevice::platform_reach), *place, 0).size();
            for (const auto& a : device.update(*place, 10.0f, 0.1f))
                if (a.kind == simulation::SavpeAnnouncement::Kind::arrival) said = at - 3000.0;
            // 660 m past the switch the platform ends.
            if (at > (std::max)(thrown_at, 2000) + 10 && at < 3660) worst = (std::max)(worst, std::abs(device.along()[0] - *place - (3660.0 - at)));
        }
        const std::string how = thrown_at ? "the switch thrown before it" : "the switch thrown from the start";
        check(worst < 0.5, how + ": the way left is to the platform it comes to (" + std::to_string(worst) + " m off at most)");
        check(changes == 1 && device.other_platform(0) && std::abs(device.stops()[0].length - 310.0) < 0.1, how + ": that platform's length, found once");
        check(std::abs(said - 350.0) < 1.5, how + ": the arrival at that platform's beginning (" + std::to_string(said) + ")");
    }
    // The switch back to the path's track: the path's platform exactly. At a
    // platform's end no longer seen: kept. No platform on the way: the path's.
    {
        simulation::SavpeDevice device({{.name = "Omega", .station_name = "Omega", .far = 3800.0, .length = 550.0, .item = 1}}, {3800.0}, simulation::SavpePhrases{});
        const simulation::SavpePlatform other{.station = "Omega", .far = 1610.0, .length = 310.0, .item = 3}, own{.station = "Omega", .far = 1799.7, .length = 550.0, .item = 1};
        check(device.set_platforms({other}, 1700.0, 0).empty() && device.along()[0] == 3800.0, "over 2 km to it: the path's");
        check(device.set_platforms({other}, 2000.0, 0).size() == 1 && device.along()[0] == 3610.0 && device.other_platform(0), "another track's");
        check(device.set_platforms({own}, 2000.0, 0).size() == 1 && device.along()[0] == 3800.0 && device.stops()[0].length == 550.0 && !device.other_platform(0),
              "the path's again, to its metre");
        check(device.set_platforms({{.station = "Sigma", .far = 1700.0, .length = 300.0, .item = 5}}, 2000.0, 0).empty() && device.along()[0] == 3800.0,
              "another station's: not taken");
        check(device.set_platforms({other}, 2000.0, 1).empty(), "past a reverse point: not this leg's stop");
        (void)device.set_platforms({other}, 2000.0, 0);
        check(device.set_platforms({}, 3606.0, 0).empty() && device.along()[0] == 3610.0, "at its very end: kept");
        check(device.set_platforms({{.station = "Omega", .far = 200.0, .length = -1.0, .item = 3}}, 3410.0, 0).empty() && device.along()[0] == 3610.0 &&
                  device.stops()[0].length == 310.0,
              "at it, its near end behind: its length kept");
        check(device.set_platforms({}, 3000.0, 0).size() == 1 && device.along()[0] == 3800.0, "the way has no platform now: the path's");
    }
    // Switches off the straight on a route: each one's speed from the train
    // signal before it that faces the train.
    {
        auto route = simulation::build_route(*network, to(2900.0));
        for (const double at : {300.0, 900.0, 1000.0, 2800.0}) route.legs[0].junctions.push_back({.junction = 999, .distance = at});
        const simulation::SpeedLimits limits(*network, 0.0f);
        // Node 1's offsets: 50 m more than the route's metres.
        const std::vector<simulation::MapSignal> signals = {
            {.object = 1, .node = 1, .offset = 750.0, .forward = true, .name = "Н"},   // 700 m
            {.object = 2, .node = 1, .offset = 900.0, .forward = false, .name = "Ч2"}, // facing the other way
            {.object = 3, .node = 1, .offset = 1000.0, .forward = true, .name = "М5"}, // a shunting one
            {.object = 4, .node = 2, .offset = 900.0, .forward = true, .name = "Н9"},  // on another track
        };
        const auto bare = simulation::savpe_route_limits(*network, limits, route, simulation::TrainCategory::passenger);
        const auto known = simulation::savpe_route_limits(*network, limits, route, simulation::TrainCategory::passenger, signals);
        check(bare.turns.size() == 4 && bare.turns[1].from < 0.0 && std::abs(bare.turns[1].speed * 3.6f - 40.0f) < 0.1f, "no signals: at the switches");
        check(known.turns.size() == 4 && known.turns[0].from < 0.0 && std::abs(known.turns[1].from - 700.0) < 0.1 && std::abs(known.turns[2].from - 700.0) < 0.1 &&
                  known.turns[1].at == 900.0 && known.turns[3].from < 0.0,
              "both switches past the signal from it; one before it and one 2 km on by themselves");
    }
    if (failures == 0) std::cout << "savpe route: ok\n";
    return failures == 0 ? 0 : 1;
}

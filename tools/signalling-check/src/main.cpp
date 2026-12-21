// openrts-signalling: a route's station diagrams for checking (stage 1a of
// docs/native-signalling-implementation.md).
//
//   openrts-signalling --root <game> --route Kuban_RTS --stations
//       the stations derived from the labels and the route database: their
//       tracks, parks, cuts (entry signals and the neighbours past them)
//   openrts-signalling --root <game> --route Kuban_RTS --layout Краснодар-1
//       [--png out.png] [--json out.layout.json5] [--size 1920x1080]
//       [--parks folder] [--edits file.json5] [--caption]
//       the station laid out: the builder's report; its picture as the ДСП's
//       console draws it, fitted to the size; its layout file (load_layout
//       reads it, openrts-arm shows it); each park's view as a picture
//   openrts-signalling --root <game> --route Kuban_RTS --all [--png-folder dir]
//       every station laid out, a line each and the totals
//
// A tool for checking: its output is English.

#include "raster.hpp"

#include <openrts/core/core.hpp>
#include <openrts/core/installation.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/diagram/builder.hpp>
#include <openrts/formats/png_file.hpp>
#include <openrts/formats/route_database.hpp>
#include <openrts/signalling/derive_stations.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {

using namespace openrts;

struct Options {
    std::filesystem::path root = ".";
    std::string route;
    std::string station;
    bool stations = false;
    bool all = false;
    std::string png;
    std::string png_folder;
    std::string json;
    std::string parks;
    std::string edits;
    bool caption = false;
    bool console = false; // the layout as the consoles of a real route get it
    int width = 1920, height = 1080;
};

void usage() {
    std::fputs("openrts-signalling --root <game> --route <name> (--stations | --layout <station> | --all)\n"
               "  [--png out.png] [--json out.layout.json5] [--size WxH] [--parks folder] [--edits file] [--caption] [--png-folder dir]\n"
               "  [--console]  the layout as the consoles of a real route get it (its own spacing)\n",
               stderr);
}

bool write_file(const std::filesystem::path& path, const std::string& bytes) {
    std::ofstream f(path, std::ios::binary);
    f.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(f);
}

bool write_png(const std::filesystem::path& path, const tools::Picture& p) {
    return write_file(path, formats::encode_png(static_cast<std::uint32_t>(p.width), static_cast<std::uint32_t>(p.height), p.rgba));
}

std::string file_name(std::string name) {
    for (auto& c : name)
        if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|' || c == ' ') c = '_';
    return name;
}

std::vector<diagram::Edit> read_edits(const std::filesystem::path& path) {
    std::vector<diagram::Edit> out;
    std::ifstream f(path, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    const auto parsed = core::json5::parse(ss.str());
    if (!parsed.ok() || !parsed.value->is_array()) {
        std::fprintf(stderr, "edits: %s does not read\n", path.string().c_str());
        return out;
    }
    for (const auto& item : parsed.value->items) {
        if (!item.is_object()) continue;
        diagram::Edit e;
        if (const auto* v = item.find("object"); v && v->is_string()) e.object = v->string;
        if (const auto* v = item.find("place"); v && v->is_string()) e.place = v->string;
        if (const auto* v = item.find("text"); v && v->is_string()) e.text = v->string;
        if (const auto* v = item.find("amount"); v && v->is_number()) e.amount = static_cast<int>(v->number);
        std::string kind = "row";
        if (const auto* v = item.find("kind"); v && v->is_string()) kind = v->string;
        e.kind = kind == "column" ? diagram::EditKind::column : kind == "hide" ? diagram::EditKind::hide : kind == "label" ? diagram::EditKind::label : diagram::EditKind::row;
        out.push_back(e);
    }
    return out;
}

void print_report(const diagram::Report& r) {
    std::printf("  size: %d columns x %d rows; built in %.1f ms\n", r.columns, r.rows, r.milliseconds);
    std::printf("  switches %zu/%zu, tracks %zu/%zu, signals %zu/%zu\n", r.switches_placed, r.switches, r.tracks_placed, r.tracks, r.signals_placed,
                r.signals);
    std::printf("  crossings: real %zu, kept %zu, extra %zu; overlaps %zu; bad switches %zu\n", r.real_crossings, r.kept_crossings,
                r.extra_crossings, r.overlaps, r.bad_switches);
    if (!r.bad_switch_numbers.empty()) {
        std::printf("    bad:");
        for (const auto& n : r.bad_switch_numbers) std::printf(" %s", n.c_str());
        std::printf("\n");
    }
    std::printf("  orientation conflicts %zu, s residual %.2f m, relations dropped %zu, constraints dropped %zu\n", r.orientation_conflicts,
                r.s_residual_max, r.dropped_relations, r.dropped_constraints);
    std::printf("  labels at 1920x1080: %zu, overlapping pairs %zu, over lamps %zu; %.1f px/column; fonts (ImGui px): tracks %.0f, signals %.0f, "
                "switches %.0f (em %.1f/%.1f/%.1f)\n",
                r.whole.labels, r.whole.overlaps, r.whole.over_lamps, r.whole.unit, r.whole.track_px, r.whole.signal_px, r.whole.switch_px,
                r.whole.track_px / 1.117, r.whole.signal_px / 1.117, r.whole.switch_px / 1.117);
    for (const auto& p : r.whole.pairs) std::printf("    overlap: %s\n", p.c_str());
    if (r.edits_applied || r.edits_lost) std::printf("  edits applied %zu, lost %zu\n", r.edits_applied, r.edits_lost);
    for (const auto& l : r.lines) std::printf("  %s\n", l.c_str());
}

} // namespace

int main(int argc, char** argv) {
    core::Utf8CommandLine command_line(argc, argv);
    core::utf8_console();
    ui::set_ui_language(ui::UiLanguage::russian);
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const bool more = i + 1 < argc;
        if (a == "--root" && more) o.root = core::utf8_path(argv[++i]);
        else if (a == "--route" && more) o.route = argv[++i];
        else if (a == "--layout" && more) o.station = argv[++i];
        else if (a == "--stations") o.stations = true;
        else if (a == "--all") o.all = true;
        else if (a == "--png" && more) o.png = argv[++i];
        else if (a == "--png-folder" && more) o.png_folder = argv[++i];
        else if (a == "--json" && more) o.json = argv[++i];
        else if (a == "--parks" && more) o.parks = argv[++i];
        else if (a == "--edits" && more) o.edits = argv[++i];
        else if (a == "--caption") o.caption = true;
        else if (a == "--console") o.console = true;
        else if (a == "--size" && more) {
            const std::string s = argv[++i];
            const auto x = s.find('x');
            if (x != std::string::npos) {
                o.width = std::atoi(s.substr(0, x).c_str());
                o.height = std::atoi(s.substr(x + 1).c_str());
            }
        } else {
            usage();
            return 2;
        }
    }
    if (o.route.empty() || (!o.stations && !o.all && o.station.empty())) {
        usage();
        return 2;
    }
    const auto t0 = std::chrono::steady_clock::now();
    core::Vfs vfs;
    core::mount_installation(vfs, o.root, core::load_installation_config(o.root));
    vfs.build_index();
    const auto route = core::VirtualPath::parse("ROUTES/" + o.route);
    if (!route) {
        std::fprintf(stderr, "no route %s\n", o.route.c_str());
        return 1;
    }
    std::string error;
    const auto network = simulation::TrackNetwork::load(vfs, *route, &error);
    if (!network) {
        std::fprintf(stderr, "the route's track does not load: %s\n", error.c_str());
        return 1;
    }
    const auto database = formats::load_route_database(vfs, *route);
    const auto t1 = std::chrono::steady_clock::now();
    const auto track = signalling::route_track(*network, database);
    const auto stations = signalling::derive_stations(track, *network, database);
    const auto t2 = std::chrono::steady_clock::now();
    std::printf("%s: %zu pieces, %zu switches and ends, %zu named signals of %zu; loaded in %.0f ms, derived in %.0f ms\n", o.route.c_str(),
                track.pieces.size(), track.nodes.size(),
                static_cast<std::size_t>(std::count_if(track.signals.begin(), track.signals.end(), [](const auto& s) { return !s.name.empty(); })),
                track.signals.size(), std::chrono::duration<double, std::milli>(t1 - t0).count(),
                std::chrono::duration<double, std::milli>(t2 - t1).count());
    std::printf("stations %zu; track labels %zu, platforms %zu, route database tracks %zu; САУТ marks %zu, stops %zu, not read %zu\n",
                stations.stations.size(), stations.labels, stations.platforms, stations.rtsdb_tracks, stations.saut_marks, stations.stops,
                stations.unparsed.size());
    for (const auto& n : track.notes) std::printf("  note: %s\n", n.c_str());

    if (o.stations) {
        for (const auto& s : stations.stations) {
            std::printf("%s [%s%s%s]: %zu tracks, %zu parks, %zu cuts, %zu signals\n", s.name.c_str(), s.from_labels ? "labels " : "",
                        s.from_platforms ? "platforms " : "", s.from_rtsdb ? "rtsdb" : "", s.tracks.size(), s.parks.size(), s.cuts.size(), s.signals);
            std::string list;
            for (const auto& t : s.tracks) list += " " + t.number + (t.park.empty() ? "" : "(" + t.park + ")");
            std::printf("   tracks:%s\n", list.c_str());
            for (const auto& c : s.cuts) {
                const std::string sig = c.signal >= 0 ? track.signals[static_cast<std::size_t>(c.signal)].name : "-";
                std::printf("   cut at %s%s -> %s\n", sig.c_str(), c.own ? "" : " (not its own)", c.beyond.empty() ? "(none)" : c.beyond.c_str());
            }
        }
        for (const auto& u : stations.unparsed) std::printf("  not read: %s\n", u.c_str());
        return 0;
    }

    std::vector<diagram::Edit> edits;
    if (!o.edits.empty()) edits = read_edits(core::utf8_path(o.edits));

    if (o.all) {
        std::size_t ok = 0, failed = 0, empty = 0;
        double worst_ms = 0.0;
        for (const auto& st : stations.stations) {
            try {
                const auto sl = diagram::slice(track, st);
                if (sl.edges.empty()) {
                    ++empty;
                    std::printf("%-32s no track in its area\n", st.name.c_str());
                    continue;
                }
                const auto built = diagram::build(sl, edits, o.console ? diagram::console_spacing : diagram::BuildOptions{});
                const auto& r = built.report;
                const bool good = r.switches_placed == r.switches && built.layout.tracks.size() > 0;
                good ? ++ok : ++failed;
                worst_ms = std::max(worst_ms, r.milliseconds);
                std::printf("%-32s %4d x %-3d sw %3zu/%-3zu tr %3zu/%-3zu sig %3zu  cross real %zu kept %zu extra %zu  overlaps %zu bad %zu  labels %zu/%zu  %.1f ms%s\n",
                            st.name.c_str(), r.columns, r.rows, r.switches_placed, r.switches, r.tracks_placed, r.tracks, r.signals_placed,
                            r.real_crossings, r.kept_crossings, r.extra_crossings, r.overlaps, r.bad_switches, r.whole.overlaps, r.whole.labels,
                            r.milliseconds, good ? "" : "  ERROR");
                if (!o.png_folder.empty()) {
                    std::filesystem::create_directories(core::utf8_path(o.png_folder));
                    const auto pic = tools::draw_layout(built.layout, o.width, o.height, {}, o.caption ? st.name : std::string{});
                    write_png(core::utf8_path(o.png_folder) / core::utf8_path(file_name(st.name) + ".png"), pic);
                }
            } catch (const std::exception& e) {
                ++failed;
                std::printf("%-32s ERROR %s\n", st.name.c_str(), e.what());
            }
        }
        std::printf("total %zu stations: laid out %zu, errors %zu, no track %zu; slowest %.1f ms\n", stations.stations.size(), ok, failed, empty,
                    worst_ms);
        return failed ? 1 : 0;
    }

    const auto* st = stations.find(o.station);
    if (!st) {
        std::fprintf(stderr, "no station %s on %s\n", o.station.c_str(), o.route.c_str());
        return 1;
    }
    const auto sl = diagram::slice(track, *st);
    std::printf("%s: %zu nodes, %zu pieces, %zu signals, %zu tracks, %zu parks\n", st->name.c_str(), sl.nodes.size(), sl.edges.size(),
                sl.signals.size(), sl.tracks.size(), sl.parks.size());
    const auto built = diagram::build(sl, edits, o.console ? diagram::console_spacing : diagram::BuildOptions{});
    print_report(built.report);
    if (o.console) {
        // In the console's window: the diagram's part of a 1920 × 1080 screen.
        diagram::LabelView window;
        window.width = o.width;
        window.height = o.height;
        window.xscale = built.layout.xscale;
        window.yscale = built.layout.yscale;
        window.switch_numbers = true;
        const auto count = diagram::count_labels(built.layout, window);
        std::printf("  console %dx%d: unit %.1f px, %.1f px/column; labels %zu, overlapping pairs %zu, over lamps %zu\n", o.width, o.height,
                    count.glyph, count.unit, count.labels, count.overlaps, count.over_lamps);
        for (const auto& p : count.pairs) std::printf("    overlap: %s\n", p.c_str());
    }
    if (!o.json.empty()) {
        const std::string comment = st->name + " (" + o.route + "), laid out by openrts-signalling (stage 1a): no hand edits.";
        if (!write_file(core::utf8_path(o.json), diagram::write_layout(built.layout, &built.source, comment)))
            std::fprintf(stderr, "cannot write %s\n", o.json.c_str());
        else
            std::printf("layout: %s\n", o.json.c_str());
    }
    if (!o.png.empty()) {
        const auto pic = tools::draw_layout(built.layout, o.width, o.height, {}, o.caption ? st->name : std::string{});
        if (write_png(core::utf8_path(o.png), pic)) std::printf("picture: %s\n", o.png.c_str());
    }
    if (!o.parks.empty()) {
        std::filesystem::create_directories(core::utf8_path(o.parks));
        for (const auto& park : sl.parks) {
            const auto view = diagram::park_view(built, sl, park);
            diagram::LabelView lv;
            const auto count = diagram::count_labels(view, lv);
            std::size_t stubs = 0;
            for (const auto& t : view.tracks)
                if (!built.layout.tracks.empty()) {
                    bool whole = false;
                    for (const auto& u : built.layout.tracks)
                        if (std::abs(u.a.x - t.a.x) < 1e-6 && std::abs(u.a.y - t.a.y) < 1e-6 && std::abs(u.b.x - t.b.x) < 1e-6 && std::abs(u.b.y - t.b.y) < 1e-6)
                            whole = true;
                    if (!whole) ++stubs;
                }
            std::printf("  park «%s»: %zu pieces, %zu stubs, %zu switches, %zu signals; labels %zu, overlapping %zu, over lamps %zu, "
                        "neighbours' names across tracks %zu (%.1f px/column)\n",
                        park.c_str(), view.tracks.size(), stubs, view.switches.size(), view.signals.size(), count.labels, count.overlaps,
                        count.over_lamps, count.over_tracks, count.unit);
            for (const auto& p : count.pairs) std::printf("    overlap: %s\n", p.c_str());
            const auto pic = tools::draw_layout(view, o.width, o.height, {}, o.caption ? st->name + " — " + park : std::string{});
            write_png(core::utf8_path(o.parks) / core::utf8_path(file_name(park) + ".png"), pic);
        }
    }
    return 0;
}

// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// openrts-signalling: a route's station diagrams for checking (stage 1a of
// docs/native-signalling-implementation.md).
//
//   openrts-signalling --root <game> --route Kuban_RTS --stations
//       the stations derived from the labels and the route database: their
//       tracks, parks, cuts (entry signals and the neighbours past them)
//   openrts-signalling --root <game> --route Kuban_RTS --layout Краснодар-1
//       [--png out.png] [--json out.layout.json5] [--size 1920x1080]
//       [--parks folder] [--edits file.json5] [--caption] [--closed]
//       --closed: the picture with the level crossings closed
//       the station laid out: the builder's report; its picture as the ДСП's
//       console draws it, fitted to the size; its layout file (load_layout
//       reads it, openrts-arm shows it); each park's view as a picture
//   openrts-signalling --journal compare-….jsonl [--case 12,40] [--root <game> --route Kuban_RTS]
//       a server's journal of the two signallings compared (docs/server.md): its groups, the most
//       frequent first; --case: cases as cards, both sides' lamps and what each of them saw; with
//       the route the group's snapshot is restored and the signal's aspect in it told
//   openrts-signalling --aspects [table.json5] [--root <game> --route <name or "*">] [--list]
//       the table of what a signal shows (signalling/data/cis/aspects.json5, the one built in; or
//       another one): read with every check, its rules; with a route which of them the route's
//       routes come to; another table: the situations, and the route's routes (--list: each), in
//       which it shows other lights than the one built in
//   openrts-signalling --root <game> --route Kuban_RTS --all [--png-folder dir]
//       (each station's picture and its layout, .json)
//       every station laid out, a line each and the totals
//   openrts-signalling --root <game> --route Kuban_RTS --diamonds [--flyovers N]
//       the diamond crossings found (simulation/diamonds.hpp): each with its
//       place, angle, height, the spans, the stations or stretches it lies
//       in, the signals near; the interlocking's section there and the
//       routes over each track; for each, a route over one track set in a
//       World and one over the other asked after it (it must not stand);
//       the first N crossings in plan rejected as flyovers
//       [--no-crossings]  the line built as before: no crossing in the interlocking
//       [--items 10750,10753,...]  TDB signal items: each one's signal, its
//       nearest diamond, the routes from it over a diamond; every pair of
//       those over the two tracks of one diamond tried in a World
//   openrts-signalling --root <game> --route Uspensk_RTS --stretches
//       the line built as the server builds it: its places in order (each
//       with its switches and signals), its stretches with their tracks and
//       blocks, the infrastructure's hash
//   openrts-signalling --root <game> --route Uspensk_RTS --near "пост 1009"
//       the labels and platforms whose text has it: where they lie, and the
//       switches and named signals within 2 km of them (metres, as the crow flies)
//   openrts-signalling --root <game> --route Kuban_RTS --platforms
//   openrts-signalling --root <game> --route "*" --platforms
//       every platform of every station (of every route in ROUTES with "*") as
//       the station's console draws it (diagram::check_platforms): the ones
//       missing, on the wrong side, off their track's line or short; and every
//       platform in the route's TDB by where it lies: on a console, a stop's, a
//       place's name, at a place with no console, outside its station's area
//   openrts-signalling --root <game> --route Kuban_RTS --variants [--list]
//   openrts-signalling --root <game> --route "*" --variants
//       the stations' variant buttons (signalling/variants.hpp): the ways that are
//       not the main one between their ends, the buttons that tell them, those on
//       a track that is a route's end, those with no place on the station's
//       diagram; --list: each button and each such way
//       [--max-variants N] [--slack N]  other limits than the game's (RouteSearch)
//       [--ways НМ5БП ЧМI]  the ways between two signals with their switches on the minus
//       [--missed]  the buttons a way runs over that the table does not have
//   openrts-signalling --root <game> --route "*" --split
//       a station's track in two sections or more («6П», «6П(2)»): each joint
//       between two of them and what stands at it; the masts with no red lens
//   openrts-signalling --root <game> --route "*" --idle [--list]
//       the signals for trains no train route starts from, and the receptions onto the tracks trains leave the
//       other way only (RouteSearch::open_ends), by the kind of their far end
//   openrts-signalling --root <game> --route "*" --blocks [--list]
//       the signals between the stretches' blocks, each way of each track: the
//       route's own and those made at a joint without one; --list: each track's
//       blocks with their lengths
//   openrts-signalling --root <game> --route "*" --signals [--list]
//       the route's named signals: the names of its database at no signal, those on no
//       console, those for trains no train route comes to, the joints of two places
//       with no entry signal at them; --list: each signal and each joint
//   openrts-signalling --root <game> --route "*" --by-hand [--list]
//       the switches thrown on foot; --list: each
//   openrts-signalling --root <game> --route "*" --lamps [--list]
//       the routes whose signal has no green or no yellow lens to open with, by
//       the mast's lenses (rules 19: it opens with those it has); --list: each
//   openrts-signalling --root <game> --route Kuban_RTS --spacing
//   openrts-signalling --root <game> --route "*" --spacing
//       every pair of tracks side by side on the ground (2.5-8 m) that a station's
//       console draws with an empty row between them and no platform there
//       (diagram::spacing_gaps): the tracks, the metres, the columns, why the row
//       stays; how many there were before the last step closed them
//   openrts-signalling --root <game> --route Stepy_Priazovya --invitation [--list]
//   openrts-signalling --root <game> --route "*" --invitation
//       the train signals a train route starts from, by the invitation's light
//       (signalling::invitation_light: a lunar-white lens on the mast, read from
//       the heads' type names and, where a name does not say it, from the lamps
//       of the route's sigcfg): entry, additional entry, exit and route signals
//       with it and without; what STOP_AND_PROCEED and RESTRICTING light on the
//       masts that have it; --list: each signal without the lens, and each
//       whose names and lamps differ
//   openrts-signalling --root <game> --route Kuban_RTS --wire [--list]
//   openrts-signalling --root <game> --route "*" --wire
//   openrts-signalling --root <game> --route Pavlovsk_RTS --inserts
//       the stations' tracks with no overhead wire (signalling/route_wire.hpp), as
//       their consoles hatch them: how many of each station's numbered tracks have
//       none and how many have it over a part, the metres, the shortest stretch
//       drawn; --list: each such track
//   openrts-signalling --root <game> --route Pavlovsk_RTS --crossings [--list]
//   openrts-signalling --root <game> --route "*" --crossings
//       the level crossings on the stations' consoles (signalling/route_crossings.hpp): the
//       route's, those over a station's tracks and the tracks they cross there; --list: each
//       with its places on the track and where its signs stand on the diagram
//   openrts-signalling --root <game> --route "*" --together [out.txt] [--against before.txt] [--list]
//       which routes of each station can stand at once: every one set in a World, every other one of its
//       station asked after it; the matrices are added to out.txt; --against: such a file of another
//       program's, the pairs lost and gained with the reason, --list: every pair
//   openrts-signalling --root <game> --route "*" --flanks [--list]
//       what keeps other moves off the routes where another track joins them (signalling/flanks.hpp), and the
//       switches that could: not locked, for the route's author to say; --list: each of those
//   openrts-signalling --root <game> --route "*" --clearance [--list]
//       the joints with a signal nearer to a switch than its two ways are clear of one another
//       (Infrastructure::tight); --list: each
//   openrts-signalling --root <game> --route "*" --humps [--list]
//       the hump yards openRTS's files of the routes name (signalling/hump_data.hpp), as they are found: the approach
//       tracks, the head switch, the gate, the tracks with their switches, the retarders' positions; --list: where
//       the route's retarders lie
//   openrts-signalling --root <game> --route "*" --groups [--list]
//       the masts that stand for several tracks with no signal of their own (signalling/group_signals.hpp), those the
//       route's file names marked; --list: the way from each track, its switches and sections
//   openrts-signalling --root <game> --route "*" --four-aspects [--list]
//       the stretches whose passing signals light a yellow and a green together: a four-aspect block
//       (RouteBuildOptions::four_aspects turns it on); --list: each stretch's track with its masts
//
// A tool for checking: its output is English.

#include "aspects.hpp"
#include "flanks.hpp"
#include "groups.hpp"
#include "hand_switches.hpp"
#include "journal.hpp"
#include "raster.hpp"
#include "together.hpp"

#include <openrts/assets/route_content.hpp>
#include <openrts/core/core.hpp>
#include <openrts/core/installation.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/diagram/builder.hpp>
#include <openrts/formats/png_file.hpp>
#include <openrts/formats/route_database.hpp>
#include <openrts/formats/signal_config.hpp>
#include <openrts/signalling/author.hpp>
#include <openrts/signalling/canonical.hpp>
#include <openrts/signalling/derive_stations.hpp>
#include <openrts/signalling/route_crossings.hpp>
#include <openrts/signalling/route_line.hpp>
#include <openrts/signalling/route_wire.hpp>
#include <openrts/signalling/variants.hpp>
#include <openrts/signalling/world.hpp>
#include <openrts/simulation/diamonds.hpp>
#include <openrts/simulation/electrification.hpp>
#include <openrts/simulation/retarders.hpp>
#include <openrts/simulation/signals.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/simulation/track_traveller.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <set>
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
    std::string slice_json; // the slice's geometry with the builder's numbers and places, for checking by eye
    bool caption = false;
    bool closed = false;       // the picture's level crossings closed
    bool console = false; // the layout as the consoles of a real route get it
    bool diamonds = false;
    std::size_t flyovers = 10;
    std::vector<std::uint32_t> items;
    bool no_crossings = false; // the line built with no diamond crossings, to compare
    bool stretches = false;    // the places and stretches of the line, its infrastructure's hash
    std::string near;          // the marks with this text and what lies near them
    bool platforms = false;    // every station's platforms checked as their consoles draw them
    bool spacing = false;      // every station's empty rows between near neighbours, as its console draws them
    bool invitation = false;   // the train signals by the invitation's light
    bool variants = false;     // the stations' variant buttons
    bool missed = false;       // with --variants: the buttons that a way runs over and the table has none by
    bool split = false;        // the joints inside one station track
    bool lamps = false;        // the train signals told to show what their mast has no lens for
    bool idle = false;
    bool blocks = false;
    bool signals = false;    // the named signals: on which console each is
    bool by_hand = false;    // the switches thrown on foot
    bool together = false;   // the pairs of routes that can stand at once
    bool flanks = false;     // the flank switches of the routes
    bool clearance = false;  // the joints that do not clear
    bool four_aspects = false; // the stretches with a four-aspect block
    bool humps = false;        // the hump yards
    bool groups = false;       // the masts for several tracks with no signal of their own
    std::string together_out, together_against;
    std::optional<std::uint32_t> max_variants, slack; // with --variants: the search's limits, to compare
    std::string from, to;      // with --variants: the ways between two ends
    bool wire = false;         // the stations' tracks with no overhead wire
    bool inserts = false;      // the wire in no electrosection, which of it is a neutral insert
    bool crossings = false;    // the level crossings on the consoles
    bool list = false;         // with --invitation: each signal without the light; with --variants: each button; with --wire: each track
    int width = 1920, height = 1080;
    std::string journal; // --journal: the two signallings compared
    std::vector<long long> cases;
    bool aspects = false; // the table of what a signal shows
    std::string aspects_file;
};

void usage() {
    std::fputs("openrts-signalling --root <game> --route <name> (--stations | --layout <station> | --all | --diamonds [--flyovers N] [--items a,b,...])\n"
               "  [--png out.png] [--json out.layout.json5] [--size WxH] [--parks folder] [--edits file] [--caption] [--closed] [--png-folder dir]\n"
               "  [--console]  the layout as the consoles of a real route get it (its own spacing)\n"
               "  [--slice file.json]  the station's slice (nodes, pieces, signals: metres) with the switches' numbers and places\n"
               "openrts-signalling --journal <compare-….jsonl> [--case N,N,...] [--root <game> --route <name>]\n"
               "  the two signallings compared: the groups of differences; --case: cases as cards\n"
               "openrts-signalling --aspects [table.json5] [--root <game> --route <name or \"*\">] [--list]\n"
               "  the table of what a signal shows, checked; which rules the route's routes come to\n"
               "openrts-signalling --root <game> --route <name or \"*\"> --platforms\n"
               "  every station's platforms as their consoles draw them; \"*\": every route in ROUTES\n"
               "openrts-signalling --root <game> --route <name or \"*\"> --spacing\n"
               "  the tracks side by side on the ground their consoles draw with an empty row between them, each with why\n"
               "openrts-signalling --root <game> --route <name or \"*\"> --invitation [--list]\n"
               "  the train signals with a lunar-white lens for the invitation and without; --list: each one without\n"
               "openrts-signalling --root <game> --route <name or \"*\"> --variants [--list] [--max-variants N] [--slack N] [--ways <signal> <end signal>] [--missed]\n"
               "  the stations' variant buttons («В1»): how many ways they tell apart; --list: each button and each way\n"
               "openrts-signalling --root <game> --route <name or \"*\"> --split\n"
               "  the station tracks in two sections or more: each joint and what stands at it\n"
               "openrts-signalling --root <game> --route <name or \"*\"> --lamps [--list]\n"
               "openrts-signalling --root <game> --route <name or \"*\"> --idle [--list]\n"
               "openrts-signalling --root <game> --route <name or \"*\"> --blocks [--list]\n"
               "  the routes whose signal has no green or no yellow lens, by the mast's lenses; --list: each route\n"
               "openrts-signalling --root <game> --route <name or \"*\"> --signals [--list]\n"
               "  the named signals: with no name found, on no console, no train route comes to; the joints of two places\n"
               "openrts-signalling --root <game> --route <name or \"*\"> --wire [--list]\n"
               "openrts-signalling --root <game> --route <name> --inserts\n"
               "  the stations' tracks with no overhead wire, as their consoles hatch them; --list: each track\n"
               "openrts-signalling --root <game> --route <name or \"*\"> --crossings [--list]\n"
               "  the level crossings on the stations' consoles; --list: each with its places\n"
               "openrts-signalling --root <game> --route <name or \"*\"> --together [out.txt] [--against before.txt] [--list]\n"
               "  which routes of each station can stand at once; --against: what differs from another program's file\n"
               "openrts-signalling --root <game> --route <name or \"*\"> --flanks | --clearance | --four-aspects [--list]\n"
               "  the flank switches of the routes and those that could be; the joints that do not clear; the four-aspect blocks\n",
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

// Why a row stays empty between two near neighbours (BuildOptions::explain).
std::string gap_reason(const diagram::SpacingGap& g, const diagram::Report::NearGaps& near) {
    using Why = diagram::SpacingGap::Why;
    using Result = diagram::Report::NearGaps::Result;
    // A track by its number, a line with none by the switches at its ends.
    const bool ends = g.by.find("end") != std::string::npos || g.by.find('-') != std::string::npos;
    const std::string line = g.by.empty() || g.by == "end-end" ? std::string("another line") : (ends ? "the line " : "track ") + g.by;
    switch (g.why) {
    case Why::between: return line + " stands between them elsewhere";
    case Why::slip: return "a double slip there: two rows to the line beside it";
    case Why::platform: return "a platform's gap would grow";
    case Why::fault: return "closed, lines crossed or touched there";
    case Why::step: return line + " would step a row at a switch, for fewer metres than a step is worth";
    case Why::farther: return line + " would stand farther from its neighbours";
    case Why::height: return "no row left over or under it";
    case Why::apart: return "a dead end or a branch placed after the rows";
    case Why::worse:
        return near.result == Result::more_faults    ? "closed, the drawing had more faults"
               : near.result == Result::more_labels  ? "closed, more labels stood over one another"
               : near.result == Result::lengths_lost ? "closed, the tracks' lengths were lost"
               : near.result == Result::wider_islands ? "closed, an island was wider"
                                                      : "closed, the drawing had no fewer of them";
    case Why::unknown: break;
    }
    return "a throat's short way: no row of its own";
}

void print_gap(const diagram::SpacingGap& g, const diagram::Report::NearGaps& near) {
    const auto name = [](const std::string& s) { return s.empty() ? std::string("-") : s; };
    std::printf("    %s / %s: %.0f m, %.1f m apart, %d row%s empty, rows %d and %d, columns %.0f..%.0f: %s\n", name(g.upper).c_str(), name(g.lower).c_str(),
                g.metres, g.across, g.rows, g.rows == 1 ? "" : "s", g.upper_row, g.lower_row, g.x0, g.x1, gap_reason(g, near).c_str());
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
    for (const auto& o : r.overlap_places) std::printf("    overlap of lines: %s\n", o.c_str());
    {
        using Result = diagram::Report::SoftRows::Result;
        const auto& s = r.soft_rows;
        const char* why = s.result == Result::kept          ? "kept"
                          : s.result == Result::no_links    ? "no tail or curve"
                          : s.result == Result::taller      ? "taller"
                          : s.result == Result::not_closer  ? "rows not closer"
                          : s.result == Result::more_faults ? "more faults"
                          : s.result == Result::more_labels ? "more labels over one another"
                                                            : "not tried";
        std::printf("  soft rows %s: links %zu, step %d, rows %d / %d, energy %.2f / %.2f, faults %zu %zu %zu / %zu %zu %zu, labels %zu / %zu\n", why,
                    s.links, s.step, s.rows, s.rows_whole, s.energy, s.energy_whole, s.extra, s.bad, s.overlaps, s.extra_whole, s.bad_whole,
                    s.overlaps_whole, s.labels, s.labels_whole);
        for (const auto& o : s.overlap_places) std::printf("    its overlap of lines: %s\n", o.c_str());
    }
    if (r.platform_gaps.wide > 0) {
        using Result = diagram::Report::PlatformGaps::Result;
        const auto& g = r.platform_gaps;
        const char* what = g.result == Result::kept           ? "kept"
                           : g.result == Result::more_faults  ? "not kept: more faults"
                           : g.result == Result::more_labels  ? "not kept: more labels over one another"
                           : g.result == Result::lengths_lost ? "not kept: the tracks' lengths lost"
                                                              : "no block to move";
        std::printf("  platforms' gaps over two rows: %zu, blocks moved a row %zu, left %zu; %s\n", g.wide, g.moves, g.left, what);
    }
    if (r.island_gaps.wide > 0) {
        using Result = diagram::Report::PlatformGaps::Result;
        const auto& g = r.island_gaps;
        const char* what = g.result == Result::kept           ? "kept"
                           : g.result == Result::more_faults  ? "not kept: more faults"
                           : g.result == Result::more_labels  ? "not kept: more labels over one another"
                           : g.result == Result::lengths_lost ? "not kept: the tracks' lengths lost"
                           : g.result == Result::no_closer    ? "not kept: no island closer"
                                                              : "no block to move";
        std::printf("  islands' gaps over one row (others' over two): %zu, blocks moved a row %zu, left %zu; %s\n", g.wide, g.moves, g.left, what);
    }
    {
        using Result = diagram::Report::MainLines::Result;
        const auto& m = r.main_lines;
        const char* what = m.result == Result::kept            ? "kept"
                           : m.result == Result::more_faults   ? "not kept: more faults"
                           : m.result == Result::no_straighter ? "not kept: no straighter"
                                                               : "nothing to do";
        std::printf("  main lines %zu, rows they step %zu, left %zu, turns at a switch %zu, drawings tried %zu, rows %d (before %d), labels over one another %zu (before %zu); %s\n", m.lines,
                    m.steps, m.steps_left, m.turns, m.tries, m.rows_now, m.rows, m.labels_now, m.labels, what);
        if (!m.turns_at.empty()) {
            std::printf("    turns at");
            for (const auto& n : m.turns_at) std::printf(" %s", n.c_str());
            std::printf("\n");
        }
        for (const auto& line : m.tracks) {
            std::string names;
            for (const auto& n : line) names += (names.empty() ? "" : ", ") + n;
            std::printf("    tracks %s\n", names.empty() ? "none with a number" : names.c_str());
        }
    }
    {
        using Result = diagram::Report::Climbs::Result;
        const auto& c = r.climbs;
        const char* what = c.result == Result::kept            ? "kept"
                           : c.result == Result::more_faults   ? "not kept: more faults"
                           : c.result == Result::more_labels   ? "not kept: more labels over one another"
                           : c.result == Result::wider_islands ? "not kept: an island wider"
                           : c.result == Result::farther       ? "not kept: near neighbours farther apart"
                           : c.result == Result::no_lower      ? "not kept: no lower"
                                                               : "nothing to move";
        std::printf("  ways' climbs over a row: %zu rows, left %zu, drawings tried %zu; %s\n", c.rows, c.rows_left, c.tries, what);
        {
            using Street = diagram::Report::Streets::Result;
            const auto& l = r.streets;
            const char* why = l.result == Street::kept            ? "kept"
                              : l.result == Street::no_room       ? "not kept: no room for one"
                              : l.result == Street::more_faults   ? "not kept: more faults"
                              : l.result == Street::more_labels   ? "not kept: more labels over one another or over lamps"
                              : l.result == Street::wider_islands ? "not kept: an island wider"
                              : l.result == Street::dearer        ? "not kept: its rows cost more"
                                                                  : "nothing to move";
            std::printf("  ladders of switches: %zu, one slanting line %zu, now %zu, drawings tried %zu; the last %s\n", l.found, l.before, l.straight, l.tries, why);
            for (const auto& s : l.ladders)
                std::printf("    %s%s\n", s.switches.c_str(), s.on_line == s.count ? "" : (": on one line " + std::to_string(s.on_line)).c_str());
        }
        if (r.low_throats.found > 0) std::printf("  lines' ends by the switch they come from: %zu, drawn so %zu\n", r.low_throats.found, r.low_throats.drawn);
        std::printf("  took: drawings %zu, layouts %zu, solutions of the columns %zu, constraints looked at %zu, labels measured %zu\n", r.effort.drawings, r.effort.layouts,
                    r.effort.solutions, r.effort.constraints, r.effort.labels);
        if (r.scissors.found > 0) std::printf("  scissors' switches off their track's row: %zu, drawings tried %zu, drawn on it %zu\n", r.scissors.found, r.scissors.tries, r.scissors.drawn);
        if (r.straight_ways.found > 0) {
            std::printf("  straight lines that leave their row at a switch: %zu, drawings tried %zu, level now %zu;", r.straight_ways.found, r.straight_ways.tries, r.straight_ways.level);
            for (const auto& s : r.straight_ways.switches) std::printf(" %s", s.c_str());
            std::printf("\n");
        }
        const auto& s = r.slips;
        if (s.found > 0)
            std::printf("  double slips %zu: better with the other line level %zu, drawings tried %zu, turned %zu\n", s.found, s.better, s.tries, s.turned);
    }
    if (r.near_gaps.wide > 0) {
        using Result = diagram::Report::NearGaps::Result;
        const auto& g = r.near_gaps;
        const char* what = g.result == Result::kept            ? "kept"
                           : g.result == Result::more_faults   ? "not kept: more faults"
                           : g.result == Result::more_labels   ? "not kept: more labels over one another"
                           : g.result == Result::lengths_lost  ? "not kept: the tracks' lengths lost"
                           : g.result == Result::wider_islands ? "not kept: an island wider"
                           : g.result == Result::no_closer     ? "not kept: no fewer of them"
                                                               : "nothing to move";
        std::printf("  empty rows between near neighbours: %zu (%.0f m), moves of a row %zu, steps at switches %zu, drawings tried %zu, left %zu (%.0f m); %s\n",
                    g.wide, g.metres, g.moves, g.steps, g.tries, g.left, g.metres_left, what);
        for (const auto& gap : g.gaps) print_gap(gap, g);
    }
    {
        const char* last = r.last_pass == 2 ? "labels off the bars and the station's scale" : r.last_pass == 1 ? "the station's scale alone" : "neither";
        std::printf("  last pass: %s; labels over one another %zu (before it %zu)\n", last, r.labels_last, r.labels_before_last);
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

// The slice as plain JSON: its nodes (a switch with its number and place on
// the grid), its pieces with their lines (metres) and its named signals.
std::string slice_text(const diagram::Slice& sl, const diagram::BuildResult& built) {
    std::string out = "{\"nodes\": [";
    char buf[256];
    std::vector<int> glyph(sl.nodes.size(), -1);
    for (std::size_t k = 0; k < built.source.switches.size(); ++k)
        if (built.source.switches[k].node < sl.nodes.size()) glyph[built.source.switches[k].node] = static_cast<int>(k);
    for (std::size_t i = 0; i < sl.nodes.size(); ++i) {
        const auto& n = sl.nodes[i];
        const char* kind = n.kind == diagram::Slice::Node::Kind::switch_ ? "switch" : n.kind == diagram::Slice::Node::Kind::cut ? "cut" : "end";
        std::snprintf(buf, sizeof buf, "%s{\"i\": %zu, \"kind\": \"%s\", \"x\": %.3f, \"z\": %.3f, \"tdb\": %u, \"edges\": [%d, %d, %d]", i ? ",\n" : "\n",
                      i, kind, n.x, n.z, n.tdb, n.edges[0] == diagram::no_edge ? -1 : static_cast<int>(n.edges[0]),
                      n.edges[1] == diagram::no_edge ? -1 : static_cast<int>(n.edges[1]), n.edges[2] == diagram::no_edge ? -1 : static_cast<int>(n.edges[2]));
        out += buf;
        if (glyph[i] >= 0) {
            const auto& g = built.layout.switches[static_cast<std::size_t>(glyph[i])];
            std::snprintf(buf, sizeof buf, ", \"number\": \"%s\", \"col\": %.3f, \"row\": %.3f", g.number.c_str(), g.at.x, g.at.y);
            out += buf;
        }
        out += "}";
    }
    out += "],\n\"edges\": [";
    for (std::size_t i = 0; i < sl.edges.size(); ++i) {
        const auto& e = sl.edges[i];
        std::snprintf(buf, sizeof buf, "%s{\"i\": %zu, \"a\": %u, \"b\": %u, \"length\": %.3f, \"tdb\": %u, \"from\": %.3f, \"to\": %.3f, \"track\": \"%s\", \"line\": [",
                      i ? ",\n" : "\n", i, e.a, e.b, e.length, e.tdb, e.from, e.to, e.track >= 0 ? sl.tracks[static_cast<std::size_t>(e.track)].number.c_str() : "");
        out += buf;
        for (std::size_t k = 0; k < e.line.size(); ++k) {
            std::snprintf(buf, sizeof buf, "%s[%.3f, %.3f]", k ? ", " : "", e.line[k][0], e.line[k][1]);
            out += buf;
        }
        out += "]}";
    }
    out += "],\n\"signals\": [";
    for (std::size_t i = 0; i < sl.signals.size(); ++i) {
        const auto& g = sl.signals[i];
        std::snprintf(buf, sizeof buf, "%s{\"name\": \"%s\", \"edge\": %u, \"at\": %.3f, \"dir\": %d}", i ? ",\n" : "\n", g.name.c_str(), g.edge, g.at, g.dir);
        out += buf;
    }
    out += "]}\n";
    return out;
}

// The diamonds of a route: what was found, what the interlocking made of each, and that two routes over
// its two tracks do not stand together.
// A route's line as the server and the АРМ build it: with openRTS's corrections of the route (route_corrections.hpp).
signalling::RouteLineResult line_of(const core::Vfs& vfs, const core::VirtualPath& route, const simulation::TrackNetwork& network,
                                    const formats::RouteDatabase& database, const std::span<const diagram::Edit> edits = {},
                                    const signalling::RouteBuildOptions& options = {}, const formats::SignalConfig* lamps = nullptr,
                                    const simulation::Electrification* wire = nullptr, const std::vector<formats::WorldObjectPlacement>* world = nullptr) {
    std::vector<std::string> notes;
    const auto corrections = signalling::load_route_corrections(vfs, route.str(), &notes);
    std::vector<std::string> wrong;
    const auto file = signalling::load_signalling_file(vfs, route, wrong);
    const auto author = file ? file->edits : signalling::AuthorEdits{};
    const auto places = signalling::signal_places(assets::signal_objects(vfs, route, signalling::signal_tiles(author)));
    auto built = signalling::build_route_line(network, database, edits, options, lamps, wire, world, 0.0f, corrections, {.author = &author, .places = &places, .side_tracks = signalling::side_tracks_coded(file ? &*file : nullptr)});
    if (built.ok()) notes.insert(notes.end(), built.line->correction_notes.begin(), built.line->correction_notes.end());
    for (const auto& note : notes) std::printf("  corrections: %s\n", note.c_str());
    if (built.ok())
        for (const auto& note : signalling::author_notes(*built.line)) wrong.push_back(note);
    for (const auto& note : wrong) std::printf("  signalling.json5: %s\n", note.c_str());
    return built;
}

void humps_report(const signalling::Infrastructure& in, const std::string& route) {
    namespace sg = signalling;
    if (in.humps.empty()) return;
    const auto way = [&](const std::vector<sg::SwitchSetting>& list) {
        std::string text;
        for (const auto& s : list) text += (text.empty() ? "" : " ") + in.at(s.sw).number + (s.minus ? "-" : "+");
        return text;
    };
    const auto names = [&](const auto& ids, const auto& name) {
        std::string text;
        for (const auto id : ids) text += (text.empty() ? "" : " ") + name(id);
        return text;
    };
    const auto section = [&](const sg::SectionId id) { return id == sg::SectionId::none ? std::string("-") : in.at(id).name; };
    const auto signal = [&](const sg::SignalId id) { return id == sg::SignalId::none ? std::string("-") : in.at(id).name; };
    for (const auto& h : in.humps) {
        std::printf("%s: the hump of %s, dir %d: head switch %s (section %s), gate %s\n", route.c_str(), in.at(h.station).name.c_str(), h.dir, in.at(h.head).number.c_str(),
                    section(in.at(h.head).section).c_str(), section(h.gate).c_str());
        for (const auto& a : h.approaches)
            std::printf("  approach %s (%s): signal %s, lights%s%s%s%s, pull-up %s, along [%s], way %s, over %s\n", a.track.c_str(), section(a.section).c_str(), signal(a.signal).c_str(),
                        (a.lights & sg::Hump::slow) ? " slow" : "", (a.lights & sg::Hump::normal) ? " normal" : "", (a.lights & sg::Hump::fast) ? " fast" : "",
                        (a.lights & sg::Hump::back) ? " back" : "", signal(a.pull_up).c_str(), names(a.along, signal).c_str(), way(a.way).c_str(), names(a.sections, section).c_str());
        for (const auto& t : h.tracks) std::printf("  track %s (%s): %s\n", t.number.c_str(), section(t.section).c_str(), way(t.way).c_str());
        for (const auto& b : h.brakes) {
            std::string over, ids;
            for (const auto t : b.tracks) over += (over.empty() ? "" : " ") + h.tracks[t].number;
            for (const auto id : b.retarders) ids += (ids.empty() ? "" : " ") + std::to_string(id);
            std::printf("  position %d on %s: retarders %s; to tracks %s; force %d %%, %s\n", b.position, section(b.section).c_str(), ids.c_str(), over.c_str(), b.force, b.held ? "held" : "by a press");
        }
        std::printf("  tree: %s\n  switches: %s\n  signals: %s\n  sections: %s\n", names(h.tree, [&](const auto id) { return in.at(id).number; }).c_str(),
                    names(h.switches, [&](const auto id) { return in.at(id).number; }).c_str(), names(h.signals, signal).c_str(), names(h.sections, section).c_str());
        std::printf("  air: starts %d, full %d, closes %d, lift %d, refill %d (thousandths of kg/cm2)\n", h.air.starts, h.air.full, h.air.closes, h.air.lift, h.air.refill);
        for (const auto& a : h.approaches)
            for (std::size_t r = 0; r < in.table_routes(); ++r) {
                const auto& route_of = in.routes[r];
                if (route_of.destination == a.section || route_of.end_signal == a.signal || route_of.next_signal == a.signal || (!route_of.sections.empty() && route_of.sections.back() == a.section))
                    std::printf("  onto %s: %s%s\n", a.track.c_str(), route_of.name.c_str(), route_of.kind == sg::RouteKind::shunting ? " (shunting)" : "");
            }
    }
}

int diamonds_report(const core::Vfs& vfs, const core::VirtualPath& route, const simulation::TrackNetwork& network, const formats::RouteDatabase& database, const std::size_t flyovers,
                    const std::vector<std::uint32_t>& items, const bool no_crossings) {
    namespace sg = signalling;
    const auto t0 = std::chrono::steady_clock::now();
    const auto search = simulation::find_diamonds(network);
    const auto t1 = std::chrono::steady_clock::now();
    std::printf("diamonds %zu (named by CrossoverItems %zu; item pairs %zu, of them with no crossing found %zu); flyovers left out %zu, "
                "shallow crossings left out %zu, crossings of island tracks (turntables) left out %zu, of a switch's legs %zu; searched in %.0f ms\n",
                search.diamonds.size(),
                static_cast<std::size_t>(std::count_if(search.diamonds.begin(), search.diamonds.end(), [](const auto& d) { return d.items; })),
                search.item_pairs, search.items_unmatched, search.flyovers.size(), search.shallow, search.islands, search.switch_legs, std::chrono::duration<double, std::milli>(t1 - t0).count());
    sg::RouteBuildOptions build_options;
    build_options.diamonds = !no_crossings;
    const auto built = line_of(vfs, route, network, database, {}, build_options);
    if (built.ok())
        std::printf("the interlocking: %zu diamond crossings (%zu off its graph)%s\n", built.line->report.diamonds, built.line->report.diamonds_left_out,
                    no_crossings ? "; built with none, to compare" : "");
    if (!built.ok()) std::printf("the line does not build: %s\n", built.error.c_str());
    const auto* line = built.line.get();
    const auto place_text = [](const auto& d) {
        return std::to_string(d.tile_x) + " " + std::to_string(d.tile_z) + " / " + std::to_string(static_cast<int>(std::lround(d.x))) + " " +
               std::to_string(static_cast<int>(std::lround(d.z)));
    };
    std::size_t refused = 0, checked = 0;
    // By diamond (the ones the line has): the routes over each track.
    std::vector<std::vector<std::vector<sg::RouteId>>> over_of;
    // One route set in a fresh World, a second asked after it: whether each stands.
    const auto pair_check = [&](const sg::RouteId a, const sg::RouteId b) {
        const auto& in = *line->infra;
        sg::World world(line->infra, sg::game_settings(), 1);
        sg::Field field;
        sg::TickOutput out;
        world.tick(field, out);
        const auto ask = [&](const sg::RouteId r, const std::uint64_t id) {
            sg::Command c;
            c.id = id;
            c.actor = sg::Actor{0, 0, sg::Role::server};
            sg::SetRoute set;
            set.start = in.at(r).start;
            set.kind = in.at(r).kind;
            set.route = r;
            c.body = set;
            world.submit(c);
            for (int n = 0; n < 31; ++n) world.tick(field, out);
            for (const auto& x : world.state().routes)
                if (x.route == r && (x.phase == sg::Phase::open || x.phase == sg::Phase::throwing || x.phase == sg::Phase::locked_full ||
                                     x.phase == sg::Phase::locked_preliminary))
                    return true;
            return false;
        };
        const bool first = ask(a, 1);
        return std::pair{first, ask(b, 2)};
    };
    for (std::size_t i = 0; i < search.diamonds.size(); ++i) {
        const auto& d = search.diamonds[i];
        std::printf("diamond %zu: tile/metres %s, height %.1f m; %.1f deg, %+.2f m between the lines%s\n", i + 1, place_text(d).c_str(), d.y,
                    d.angle_deg, d.height_m, !d.items ? "" : d.crossing ? "; CrossoverItems" : "; CrossoverItems only (the lines do not cross)");
        // What each track's node runs between (junction or end nodes) and its length.
        const auto ends_text = [&](const std::uint32_t node) {
            std::string text;
            if (const auto* n = network.node(node)) {
                text = std::to_string(static_cast<int>(std::lround(n->length))) + " m long, from";
                for (std::size_t k = 0; k < n->pins.size() && k < 2; ++k) {
                    const auto* e = network.node(n->pins[k].node);
                    text += (k == 0 ? " " : " to ") + std::string(e && e->kind == formats::TrackNodeKind::junction ? "junction " : "end ") +
                            std::to_string(n->pins[k].node);
                }
            }
            return text;
        };
        if (!line) {
            for (int k = 0; k < 2; ++k)
                std::printf("  track %c: TDB node %u at %.1f m, span %.1f .. %.1f m (%.1f m); %s\n", k == 0 ? 'A' : 'B', d.side[k].node, d.side[k].at,
                            d.side[k].from, d.side[k].to, d.side[k].to - d.side[k].from, ends_text(d.side[k].node).c_str());
            continue;
        }
        const auto& t = line->track;
        const auto& in = *line->infra;
        std::vector<sg::SectionId> sections;
        std::vector<std::vector<sg::RouteId>> over(2);
        for (int k = 0; k < 2; ++k) {
            const auto& s = d.side[k];
            // Its stations by area.
            std::string where;
            for (const auto& st : line->stations.stations)
                for (const auto& a : st.area)
                    if (a.piece < t.pieces.size() && t.pieces[a.piece].tdb == s.node && s.at >= std::min(a.from, a.to) - 0.5 &&
                        s.at <= std::max(a.from, a.to) + 0.5 && where.find(st.name) == std::string::npos)
                        where += (where.empty() ? "" : ", ") + st.name;
            if (where.empty()) where = "no station's area";
            std::printf("  track %c: TDB node %u at %.1f m, span %.1f .. %.1f m (%.1f m); %s\n", k == 0 ? 'A' : 'B', s.node, s.at, s.from, s.to,
                        s.to - s.from, where.c_str());
            // The named signals within 400 m on it.
            for (const auto& sig : t.signals) {
                if (sig.piece >= t.pieces.size() || t.pieces[sig.piece].tdb != s.node || std::abs(sig.offset - s.at) > 400.0 || sig.name.empty()) continue;
                std::string ids;
                for (const auto it : sig.items) ids += " " + std::to_string(it);
                std::printf("    signal %s (%s) at %.0f m, %s; items%s\n", sig.name.c_str(), sg::to_string(sig.function), sig.offset,
                            sig.dir > 0 ? "a→b" : "b→a", ids.c_str());
            }
            // The interlocking's section there and the routes over this track's span.
            const auto e = line->binding.edge_at(s.node, s.at);
            if (e == sg::no_edge) continue;
            const auto sec = in.edges[e].section;
            if (std::find(sections.begin(), sections.end(), sec) == sections.end()) sections.push_back(sec);
            std::vector<std::uint32_t> edges;
            if (const auto it = line->binding.pieces.find(s.node); it != line->binding.pieces.end())
                for (const auto& span : it->second)
                    if (span.from < s.to && span.to > s.from) edges.push_back(span.edge);
            for (std::size_t r = 0; r < in.table_routes(); ++r)
                for (const auto pe : in.routes[r].path)
                    if (std::find(edges.begin(), edges.end(), pe) != edges.end()) {
                        over[static_cast<std::size_t>(k)].push_back(static_cast<sg::RouteId>(r));
                        break;
                    }
        }
        for (const auto sec : sections) {
            const auto& s = in.at(sec);
            const char* kind = s.kind == sg::SectionKind::switch_area ? "switch" : s.kind == sg::SectionKind::block ? "block" : "track";
            std::printf("  section %s (%s, %zu edges)\n", s.key.c_str(), kind, s.edges.size());
        }
        for (int k = 0; k < 2; ++k) {
            const auto& list = over[static_cast<std::size_t>(k)];
            std::string names;
            std::size_t shown = 0;
            for (const auto r : list) {
                if (shown++ == 14) {
                    names += " …";
                    break;
                }
                names += " [" + in.at(r).key + "]";
            }
            std::printf("  routes over track %c: %zu%s\n", k == 0 ? 'A' : 'B', list.size(), names.c_str());
        }
        over_of.push_back(over);
        if (over[0].empty() || over[1].empty()) continue;
        // A pair of routes that share no section and want no switch the other way round, so that only the
        // diamond stands between them; tried in a fresh interlocking until the first one stands (a
        // departure may wait there for its stretch's direction).
        std::size_t candidates = 0, tried = 0;
        bool done = false;
        for (const auto ra : over[0]) {
            for (const auto rb : over[1]) {
                bool shared = ra == rb;
                for (const auto& wa : in.at(ra).switches)
                    for (const auto& wb : in.at(rb).switches) shared = shared || (wa.sw == wb.sw && wa.minus != wb.minus);
                for (const auto sa : in.at(ra).sections)
                    for (const auto sb : in.at(rb).sections) shared = shared || sa == sb;
                if (shared) continue;
                ++candidates;
                if (tried >= 12) continue;
                ++tried;
                const auto [first, second] = pair_check(ra, rb);
                if (!first) continue;
                ++checked;
                if (!second) ++refused;
                std::printf("  check: %s set stands; then %s %s\n", in.at(ra).name.c_str(), in.at(rb).name.c_str(),
                            second ? "STANDS TOO" : "waits (does not stand)");
                done = true;
                break;
            }
            if (done) break;
        }
        if (candidates == 0)
            std::printf("  every pair of routes over the two tracks shares a section or wants a switch the other way: they never stood together\n");
        else if (!done)
            std::printf("  of %zu pairs only the diamond stands between, %zu tried: the first route did not stand alone\n", candidates, tried);
    }
    std::printf("checked %zu diamonds by two routes: the second waited at %zu\n", checked, refused);
    // The signals asked about by their TDB items.
    if (line && !items.empty()) {
        const auto& t = line->track;
        const auto& in = *line->infra;
        std::vector<std::pair<sg::RouteId, int>> theirs; // a route from one of them over a diamond's track; the diamond * 2 + its side
        std::vector<sg::SignalId> listed;
        for (const auto item : items) {
            const signalling::RouteTrack::Signal* found = nullptr;
            for (const auto& sig : t.signals)
                if (std::find(sig.items.begin(), sig.items.end(), item) != sig.items.end()) found = &sig;
            if (!found) {
                std::printf("item %u: no signal of the track has it\n", item);
                continue;
            }
            const auto node = t.pieces[found->piece].tdb;
            std::string near_text = "no diamond";
            if (const auto p = network.point(node, found->offset)) {
                double best = 1e300;
                std::size_t at = 0;
                for (std::size_t i = 0; i < search.diamonds.size(); ++i) {
                    const auto& d = search.diamonds[i];
                    const double dx = (d.tile_x - p->tile_x) * 2048.0 + d.x - p->x, dz = (d.tile_z - p->tile_z) * 2048.0 + d.z - p->z;
                    if (std::hypot(dx, dz) < best) {
                        best = std::hypot(dx, dz);
                        at = i;
                    }
                }
                if (best < 1e300) near_text = "diamond " + std::to_string(at + 1) + " at " + std::to_string(static_cast<int>(std::lround(best))) + " m";
            }
            sg::SignalId id = sg::SignalId::none;
            for (std::size_t si = 0; si < line->binding.signal_items.size(); ++si)
                for (const auto it : line->binding.signal_items[si])
                    if (it == item) id = static_cast<sg::SignalId>(si);
            std::printf("item %u: signal %s (%s), TDB node %u at %.0f m; nearest %s; %s\n", item, found->name.c_str(), sg::to_string(found->function), node,
                        found->offset, near_text.c_str(), id == sg::SignalId::none ? "not in the interlocking" : in.at(id).key.c_str());
            if (id == sg::SignalId::none || std::find(listed.begin(), listed.end(), id) != listed.end()) continue;
            listed.push_back(id);
            for (std::size_t di = 0; di < over_of.size(); ++di)
                for (int k = 0; k < 2; ++k)
                    for (const auto r : over_of[di][static_cast<std::size_t>(k)])
                        if (in.at(r).start == id) {
                            theirs.push_back({r, static_cast<int>(di) * 2 + k});
                            std::printf("  route %s over track %c of diamond %zu\n", in.at(r).name.c_str(), k == 0 ? 'A' : 'B', di + 1);
                        }
        }
        std::size_t pairs = 0, waited = 0;
        for (const auto& [ra, sa] : theirs)
            for (const auto& [rb, sb] : theirs) {
                if (sa / 2 != sb / 2 || sa % 2 != 0 || sb % 2 != 1 || in.at(ra).start == in.at(rb).start) continue;
                ++pairs;
                const auto [first, second] = pair_check(ra, rb);
                if (first && !second) ++waited;
                std::printf("pair at diamond %d: %s set %s; then %s %s\n", sa / 2 + 1, in.at(ra).name.c_str(), first ? "stands" : "DOES NOT STAND",
                            in.at(rb).name.c_str(), second ? "STANDS TOO" : "waits (does not stand)");
            }
        std::printf("pairs of these signals' routes over one diamond's two tracks: %zu, the second waited at %zu\n", pairs, waited);
    }
    for (std::size_t i = 0; i < search.flyovers.size() && i < flyovers; ++i) {
        const auto& d = search.flyovers[i];
        std::printf("flyover %zu: TDB nodes %u at %.1f m and %u at %.1f m; tile/metres %s, %.1f deg, %+.1f m between the lines\n", i + 1, d.side[0].node,
                    d.side[0].at, d.side[1].node, d.side[1].at, place_text(d).c_str(), d.angle_deg, d.height_m);
    }
    return checked == refused ? 0 : 1;
}

// The line as the server builds it: its places, its stretches, its infrastructure's hash.
int stretches_report(const core::Vfs& vfs, const core::VirtualPath& route, const simulation::TrackNetwork& network, const formats::RouteDatabase& database) {
    namespace sg = signalling;
    const auto built = line_of(vfs, route, network, database);
    if (!built.ok()) {
        std::printf("the line does not build: %s\n", built.error.c_str());
        return 1;
    }
    const auto& in = *built.line->infra;
    const auto ix = [](const auto id) { return static_cast<std::size_t>(id); };
    std::printf("places %zu, stretches %zu; infrastructure hash %s\n", in.stations.size(), in.stretches.size(),
                sg::hash_text(sg::canonical_text(sg::infrastructure_value(in, {}))).c_str());
    std::printf("switches outside every area (given to the nearest station) %zu, runs of blocks ending at one (no stretch) %zu, joined through them %zu, "
                "back to their own place (no stretch) %zu, bad junctions %zu, on foot past the access cuts %zu\n",
                built.line->report.switches_off_station, built.line->report.chains_stray, built.line->report.chains_joined,
                built.line->report.chains_looped, built.line->report.bad_junctions, built.line->report.works_switches);
    for (const auto& st : in.stations) {
        std::size_t main_signals = 0;
        for (const auto s : st.signals)
            if (in.signals[ix(s)].kind != sg::SignalKind::shunt) ++main_signals;
        std::printf("place %s: %zu switches, %zu signals (%zu train), %zu sections, %zu tracks; left %s, right %s\n", st.name.c_str(),
                    st.switches.size(), st.signals.size(), main_signals, st.sections.size(), st.tracks.size(),
                    st.left == sg::StretchId::none ? "-" : in.stretches[ix(st.left)].name.c_str(),
                    st.right == sg::StretchId::none ? "-" : in.stretches[ix(st.right)].name.c_str());
    }
    for (const auto& st : in.stretches) {
        std::string tracks;
        for (const auto& tr : st.tracks)
            tracks += " " + tr.name + (tr.normal_dir > 0 ? "(odd," : "(even,") + std::to_string(tr.sections.size()) + " blocks)";
        std::printf("stretch %s:%s\n", st.name.c_str(), tracks.c_str());
        // A stretch of many tracks: where its tracks lie.
        if (st.tracks.size() <= 4) continue;
        const auto& line = *built.line;
        for (std::size_t k = 0; k < st.tracks.size() && k < 8; ++k) {
            const auto& tr = st.tracks[k];
            if (tr.sections.empty() || in.at(tr.sections.front()).edges.empty()) continue;
            const auto edge = in.at(tr.sections.front()).edges.front();
            for (const auto& [tdb, spans] : line.binding.pieces)
                for (const auto& span : spans) {
                    if (span.edge != edge) continue;
                    for (std::uint32_t pi = 0; pi < line.track.pieces.size(); ++pi)
                        if (line.track.pieces[pi].tdb == tdb) {
                            const auto p = line.track.point(pi, (span.from + span.to) / 2);
                            const auto& P = line.track.pieces[pi];
                            std::printf("  track %s: TDB %u (piece %u, %.0f m, nodes %u%s -> %u%s) %.0f..%.0f m, at %.0f %.0f\n", tr.name.c_str(), tdb, pi,
                                        P.length, P.a, line.track.nodes[P.a].junction ? "J" : "E", P.b, line.track.nodes[P.b].junction ? "J" : "E", span.from,
                                        span.to, p[0], p[1]);
                        }
                }
        }
    }
    return 0;
}

// The invitation's light (rules 16, signalling::invitation_light): the train signals of the line as
// the server builds it (with the route's sigcfg) that a train route starts from, by whether their mast
// has a lunar-white lens: read from the heads' type names, and from the lamps where a name does not say
// it (simulation::invitation_lamps: a white lamp of a lens's size), a head of white lamps alone standing
// beside the mast counted to it (simulation::white_lens_apart). And what the routes' own aspects
// light on the masts that have the lens: STOP_AND_PROCEED (the aspect the server holds for the
// invitation) and RESTRICTING (the routes' white).
struct InvitationTotals {
    std::size_t routes = 0;
    std::size_t with[4] = {}, without[4] = {}, unknown[4] = {}; // entry, additional entry, exit, route
    std::size_t no_route = 0;     // train signals no train route starts from: nothing is asked there
    std::size_t added = 0;        // with the lens by the lamps alone: the type names do not say it
    std::size_t apart = 0;        // with the lens standing apart: a head of white lamps alone beside the mast
    std::size_t names_only = 0;   // the white by the names, no white lens among the lamps
    std::size_t unknown_bare = 0; // the lenses not read (asked as before), and by the lamps a train signal with no white lens
    std::size_t no_types = 0;     // none of the mast's types is in sigcfg
    std::size_t held_red = 0, held_white = 0, held_other = 0; // with the lens: what STOP_AND_PROCEED lights
    std::size_t flashing = 0, steady = 0, no_white = 0;       // with the lens: RESTRICTING's white
    void add(const InvitationTotals& o) {
        routes += o.routes;
        for (std::size_t k = 0; k < 4; ++k) {
            with[k] += o.with[k];
            without[k] += o.without[k];
            unknown[k] += o.unknown[k];
        }
        no_route += o.no_route;
        added += o.added;
        apart += o.apart;
        names_only += o.names_only;
        unknown_bare += o.unknown_bare;
        no_types += o.no_types;
        held_red += o.held_red;
        held_white += o.held_white;
        held_other += o.held_other;
        flashing += o.flashing;
        steady += o.steady;
        no_white += o.no_white;
    }
};

void print_invitation_totals(const char* what, const InvitationTotals& t) {
    static const char* const kinds[4] = {"entry", "additional entry", "exit", "route"};
    std::printf("%s\n", what);
    for (std::size_t k = 0; k < 4; ++k)
        std::printf("  %-17s with the white lens %4zu, without %4zu, lenses not read %zu\n", kinds[k], t.with[k], t.without[k], t.unknown[k]);
    std::printf("  train signals with no train route from them (not counted): %zu\n", t.no_route);
    std::printf("  names against lamps: the lens by the lamps alone (added to the letters) %zu; the white by the names and no white lens among the "
                "lamps %zu; lenses not read and no white lens among the lamps %zu; no type of the mast in sigcfg %zu\n",
                t.added, t.names_only, t.unknown_bare, t.no_types);
    std::printf("  the white lens standing apart (a head of white lamps alone beside the mast, counted with the lens): %zu\n", t.apart);
    std::printf("  with the lens, STOP_AND_PROCEED lights: red %zu, a white lamp %zu, something else or nothing %zu\n", t.held_red, t.held_white, t.held_other);
    std::printf("  with the lens, RESTRICTING lights the white: flashing %zu, steady %zu, not at all %zu\n", t.flashing, t.steady, t.no_white);
}

// --variants: every station's variant buttons (signalling/variants.hpp): how many ways that are not the
// main one there are between its routes' ends, how many buttons tell them, how many of those stand on a
// track that is a route's end, how many have no place on the station's diagram; --list, each of them.
struct VariantTotals {
    std::size_t routes = 0;
    std::size_t stations = 0; // with a variant
    std::size_t ways = 0;
    std::size_t buttons = 0;
    std::size_t most = 0;
    std::string most_at;
};

int variants_report(core::Vfs& vfs, const std::string& name, VariantTotals& all, const Options& options) {
    const bool list = options.list;
    namespace sg = signalling;
    const auto route = core::VirtualPath::parse("ROUTES/" + name);
    std::string error;
    const auto network = route ? simulation::TrackNetwork::load(vfs, *route, &error) : nullptr;
    if (!network) {
        std::printf("%s: the route's track does not load: %s\n", name.c_str(), error.c_str());
        return 1;
    }
    sg::RouteBuildOptions build;
    if (options.max_variants) build.search.max_variants = *options.max_variants;
    if (options.slack) build.search.variant_slack = *options.slack;
    const auto built = line_of(vfs, *route, *network, formats::load_route_database(vfs, *route), {}, build);
    if (!built.ok()) {
        std::printf("%s: the line does not build: %s\n", name.c_str(), built.error.c_str());
        return 1;
    }
    const auto& in = *built.line->infra;
    if (!options.from.empty()) {
        for (std::size_t i = 0; i < in.table_routes(); ++i) {
            const auto& r = in.routes[i];
            if (in.at(r.start).name != options.from || r.end_signal == sg::SignalId::none || in.at(r.end_signal).name != options.to) continue;
            std::int64_t mm = 0;
            for (const auto e : r.path) mm += in.edges[e].length_mm;
            std::string minus;
            for (const auto& w : r.switches)
                if (w.minus && !w.flank) minus += (minus.empty() ? "" : ", ") + in.at(w.sw).number;
            std::printf("  %s: %s; %lld m, minus %s; buttons %s\n", in.at(r.station).name.c_str(), r.name.c_str(), static_cast<long long>(mm / 1000), minus.c_str(),
                        sg::variant_names(in, r.buttons).c_str());
        }
        return 0;
    }
    {
        auto again = in;
        const auto t0 = std::chrono::steady_clock::now();
        sg::place_variants(again);
        std::printf("%s: the buttons placed in %.1f ms\n", name.c_str(), std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    }
    ++all.routes;
    if (options.missed) {
        // Between two ends, the buttons a way over the switches runs by (a search with nothing cut) and no
        // way of the table does: a dispatcher presses one and gets a refusal.
        auto wide = build;
        wide.search.max_variants = 100000;
        wide.search.variant_slack = 6;
        const auto every = line_of(vfs, *route, *network, formats::load_route_database(vfs, *route), {}, wide);
        if (!every.ok()) return 1;
        const auto& full = *every.line->infra;
        std::size_t pairs = 0, short_of = 0, missed = 0, by_kept = 0;
        for (std::size_t i = 0; i < in.table_routes(); ++i) {
            const auto id = static_cast<sg::RouteId>(i);
            const auto& r = in.routes[i];
            if (!r.via.empty()) continue; // each pair of ends once, by its main way
            ++pairs;
            std::set<sg::VariantId> here(r.buttons.begin(), r.buttons.end());
            std::uint32_t least = 1000;
            const auto minus = [](const sg::Route& x) {
                return static_cast<std::uint32_t>(std::count_if(x.switches.begin(), x.switches.end(), [](const sg::SwitchSetting& w) { return w.minus && !w.flank; }));
            };
            least = minus(r);
            for (const auto o : sg::other_ways(in, id)) here.insert(in.at(o).buttons.begin(), in.at(o).buttons.end());
            std::map<sg::VariantId, std::uint32_t> could; // the fewest diverging switches over it
            for (std::size_t k = 0; k < full.table_routes(); ++k) {
                const auto& w = full.routes[k];
                if (!sg::same_ends(in, w, r)) continue;
                for (std::size_t v = 0; v < in.variants.size(); ++v)
                    if (std::find(w.path.begin(), w.path.end(), in.variants[v].edge) != w.path.end()) {
                        const auto n = minus(w);
                        const auto at = could.try_emplace(static_cast<sg::VariantId>(v), n).first;
                        at->second = std::min(at->second, n);
                    }
            }
            std::string names;
            for (const auto& [v, n] : could)
                if (!here.contains(v)) {
                    ++missed;
                    if (n <= least + build.search.variant_slack) ++by_kept;
                    names += " " + in.variants[sg::ix(v)].name + "(+" + std::to_string(n - least) + ")";
                }
            if (names.empty()) continue;
            ++short_of;
            if (list) std::printf("    %s %s:%s\n", in.at(r.station).name.c_str(), r.name.c_str(), names.c_str());
        }
        std::printf("%s: pairs of ends %zu, with a button that has a way and is not in the table %zu; buttons %zu, of them within the slack %zu\n", name.c_str(), pairs,
                    short_of, missed, by_kept);
        return 0;
    }
    std::size_t stations = 0;
    for (std::size_t si = 0; si < in.stations.size(); ++si) {
        const auto& st = in.stations[si];
        std::size_t table = 0, ways = 0, two = 0;
        for (const auto id : st.routes) {
            const auto& r = in.at(id);
            ++table;
            if (!r.via.empty()) ++ways;
            if (r.via.size() > 1) ++two;
        }
        if (ways == 0) continue;
        std::map<std::uint32_t, std::vector<diagram::Point>> shapes; // by the derivation's number of the station
        for (std::size_t d = 0; d < built.line->binding.stations.size(); ++d)
            if (static_cast<std::size_t>(built.line->binding.stations[d]) == si) shapes = sg::console_shapes(*built.line, d);
        std::size_t buttons = 0, on_end = 0, undrawn = 0;
        double shortest = 1e9; // the shortest drawn piece with a button, grid units
        std::string names;
        for (std::size_t v = 0; v < in.variants.size(); ++v) {
            const auto& b = in.variants[v];
            if (static_cast<std::size_t>(b.station) != si) continue;
            ++buttons;
            const auto section = in.edges[b.edge].section;
            const bool end = std::any_of(in.routes.begin(), in.routes.end(), [&](const sg::Route& r) { return r.destination == section; });
            const auto shape = shapes.find(b.edge);
            const bool drawn = shape != shapes.end() && shape->second.size() > 1;
            if (end) ++on_end;
            if (!drawn) ++undrawn;
            double drawn_length = 0.0;
            if (drawn)
                for (std::size_t p = 0; p + 1 < shape->second.size(); ++p)
                    drawn_length += std::hypot(shape->second[p + 1].x - shape->second[p].x, shape->second[p + 1].y - shape->second[p].y);
            if (drawn) shortest = std::min(shortest, drawn_length);
            if (list) {
                std::size_t over = 0;
                for (const auto id : st.routes) over += std::count(in.at(id).via.begin(), in.at(id).via.end(), static_cast<sg::VariantId>(v)) > 0 ? 1 : 0;
                char place[80];
                std::snprintf(place, sizeof place, drawn ? ", drawn %.1f long" : ", not drawn", drawn_length);
                names += "    " + b.name + ": " + in.at(section).name + (end ? " (a route's end)" : "") + ", " + std::to_string(in.edges[b.edge].length_mm / 1000) +
                         " m, in " + std::to_string(over) + " names" + place + "\n";
            }
        }
        ++stations;
        all.ways += ways;
        all.buttons += buttons;
        if (buttons > all.most) {
            all.most = buttons;
            all.most_at = st.name + " (" + name + ")";
        }
        std::printf("  %s: routes %zu, not the main way %zu (%zu told by two buttons or more), buttons %zu; on a route's end track %zu, not drawn %zu, the shortest piece drawn %.1f; ways not kept %zu, the most between two ends %zu (%s), walks cut %zu\n",
                    st.name.c_str(), table, ways, two, buttons, on_end, undrawn, shortest, built.line->report.search.stations[si].variants_dropped,
                    built.line->report.search.stations[si].most_ways, built.line->report.search.stations[si].most_ways_route.c_str(), built.line->report.search.stations[si].walks_dropped);
        if (list) {
            std::printf("%s", names.c_str());
            for (const auto id : st.routes)
                if (!in.at(id).via.empty()) std::printf("      %s\n", in.at(id).name.c_str());
        }
    }
    all.stations += stations;
    std::printf("%s: stations %zu, with variants %zu\n", name.c_str(), in.stations.size(), stations);
    return 0;
}

// --lamps: the train signals a route opens with what their mast has no lens for (its own lenses, by its
// heads' names): the green, or the yellow. By the mast's lenses.
int lamps_report(core::Vfs& vfs, const std::string& name, const bool list) {
    namespace sg = signalling;
    const auto route = core::VirtualPath::parse("ROUTES/" + name);
    std::string error;
    const auto network = route ? simulation::TrackNetwork::load(vfs, *route, &error) : nullptr;
    if (!network) return 1;
    const auto built = line_of(vfs, *route, *network, formats::load_route_database(vfs, *route));
    if (!built.ok()) return 1;
    const auto& in = *built.line->infra;
    struct Count {
        std::size_t straight = 0, diverging = 0, wrong = 0;
        std::set<std::string> signals;
    };
    std::map<std::string, Count> by_mast;
    std::size_t masts = 0;
    for (const auto& g : in.signals) masts += !g.lenses.empty() && g.kind != sg::SignalKind::shunt && g.kind != sg::SignalKind::block ? 1 : 0;
    for (std::size_t i = 0; i < in.table_routes(); ++i) {
        const auto& r = in.routes[i];
        if (r.kind != sg::RouteKind::train) continue;
        const auto& g = in.at(r.start);
        const auto has = [&](const char* lamp) { return g.lenses.find(lamp) != std::string::npos; };
        if (g.lenses.empty() || sg::two_yellows(in, r) || (has("З") && has("Ж"))) continue;
        auto& c = by_mast[g.lenses];
        ++(r.wrong_track ? c.wrong : r.diverging ? c.diverging : c.straight);
        c.signals.insert(in.at(g.station).name + " " + g.name);
        if (list) {
            std::printf("route|%s|%s|%s|%s|%s|", g.lenses.c_str(), in.at(g.station).name.c_str(), g.name.c_str(),
                        r.wrong_track ? "wrong" : r.diverging ? "minus" : "straight", r.name.c_str());
            for (const auto item : built.line->binding.signal_items[sg::ix(r.start)]) std::printf(" %u", item);
            std::printf("\n");
        }
    }
    std::printf("%s: train signals with a mast %zu\n", name.c_str(), masts);
    for (const auto& [lenses, c] : by_mast) {
        std::string names;
        std::size_t n = 0;
        for (const auto& s : c.signals)
            if (n++ < 6) names += (names.empty() ? "" : ", ") + s;
        std::printf("  %s: routes straight %zu, over a minus %zu, onto the wrong track %zu; signals %zu: %s\n", lenses.c_str(), c.straight, c.diverging, c.wrong,
                    c.signals.size(), names.c_str());
    }
    return 0;
}

// --idle: the signals for trains no train route starts from, and the receptions onto the tracks trains leave
// the other way only (RouteSearch::open_ends): how many, which tracks.
int idle_report(core::Vfs& vfs, const std::string& name, const bool list) {
    namespace sg = signalling;
    const auto route = core::VirtualPath::parse("ROUTES/" + name);
    std::string error;
    const auto network = route ? simulation::TrackNetwork::load(vfs, *route, &error) : nullptr;
    if (!network) return 1;
    const auto database = formats::load_route_database(vfs, *route);
    std::size_t idle[2]{}, routes[2]{};
    std::string text[2];
    std::map<std::string, std::set<std::string>> tracks; // by station
    std::map<std::string, std::size_t> ends;
    std::size_t receptions = 0;
    for (const bool open_ends : {false, true}) {
        sg::RouteBuildOptions options;
        options.search.open_ends = open_ends;
        const auto built = line_of(vfs, *route, *network, database, {}, options);
        if (!built.ok()) return 1;
        const auto& in = *built.line->infra;
        routes[open_ends] = in.table_routes();
        std::vector<char> starts(in.signals.size(), 0);
        for (std::size_t i = 0; i < in.table_routes(); ++i) {
            const auto& r = in.routes[i];
            if (r.kind != sg::RouteKind::train) continue;
            starts[sg::ix(r.start)] = 1;
            if (r.cls != sg::RouteClass::reception || r.next_signal != sg::SignalId::none) continue;
            ++receptions;
            tracks[in.at(r.station).name].insert(in.at(r.destination).name);
            int dir = r.end_dir();
            auto came = r.path.back();
            const auto end = in.far_node(came, dir);
            std::string what = in.out(end, dir)[0] == sg::no_edge ? "a buffer" : "nothing";
            for (const auto& g : in.signals)
                if (g.node == end && g.dir == dir) what = g.name + " (" + g.lenses + ")";
            {
                auto at = end;
                std::string ahead = "border";
                bool track = false;
                for (int step = 0; step < 200; ++step) {
                    const auto out = in.ways(at, dir, came);
                    if (out[0] == sg::no_edge) { ahead = "end"; break; }
                    auto e = out[0];
                    if (out[1] != sg::no_edge && in.nodes[at].sw != sg::SwitchId::none && in.at(in.nodes[at].sw).minus == e) e = out[1];
                    const auto& sec = in.at(in.edges[e].section);
                    if (sec.kind == sg::SectionKind::block || sec.station != r.station) break;
                    if (sec.kind == sg::SectionKind::track && !track) track = true;
                    came = e;
                    at = in.far_node(e, dir);
                    bool stop = false;
                    for (const auto& g : in.signals)
                        if (g.node == at && g.dir == dir && (g.kind == sg::SignalKind::exit || g.kind == sg::SignalKind::route)) stop = true;
                    if (stop) { ahead = track ? "signal" : "signal at once"; break; }
                }
                what += what == "a buffer" ? "" : " ahead " + ahead;
            }
            ++ends[what == "a buffer" || what == "nothing" ? what : what.find("К") != std::string::npos ? "a red shunting signal" : "a shunting signal"];
            if (list) std::printf("  %s: %s%s; at its end %s\n", in.at(r.station).name.c_str(), r.name.c_str(), r.via.empty() ? "" : " *", what.c_str());
        }
        for (std::size_t g = 0; g < in.signals.size(); ++g) {
            const auto& s = in.signals[g];
            if (starts[g] || s.station == sg::StationId::none || (s.kind != sg::SignalKind::entry && s.kind != sg::SignalKind::exit && s.kind != sg::SignalKind::route)) continue;
            ++idle[open_ends];
            text[open_ends] += "\n    " + in.at(s.station).name + " " + s.name + " (" + s.lenses + ")" + (s.als_only ? " made" : "");
        }
    }
    std::printf("%s: signals for trains with no train route %zu, before %zu; routes %zu, before %zu; receptions to an open end %zu\n", name.c_str(), idle[1], idle[0], routes[1],
                routes[0], receptions);
    for (const auto& [what, n] : ends) std::printf("  to %s: %zu\n", what.c_str(), n);
    for (const auto& [station, names] : tracks) {
        std::string all;
        for (const auto& n : names) all += " " + n;
        std::printf("  %s:%s\n", station.c_str(), all.c_str());
    }
    if (list) std::printf("  before:%s\n  now:%s\n", text[0].c_str(), text[1].c_str());
    return 0;
}

// --split: a station's track in two sections or more («6П», «6П(2)»): each joint between two of them, no
// switch there, and what stands at it.
int split_report(core::Vfs& vfs, const std::string& name) {
    namespace sg = signalling;
    const auto route = core::VirtualPath::parse("ROUTES/" + name);
    std::string error;
    const auto network = route ? simulation::TrackNetwork::load(vfs, *route, &error) : nullptr;
    if (!network) return 1;
    const auto database = formats::load_route_database(vfs, *route);
    const auto built = line_of(vfs, *route, *network, database);
    if (!built.ok()) return 1;
    const auto& in = *built.line->infra;
    const auto base = [](const std::string& text) { return text.substr(0, text.find('(')); };
    std::size_t joints = 0, with_signal = 0;
    for (std::size_t n = 0; n < in.nodes.size(); ++n) {
        const auto* odd = in.out(static_cast<std::uint32_t>(n), +1);
        const auto* even = in.out(static_cast<std::uint32_t>(n), -1);
        if (odd[0] == sg::no_edge || even[0] == sg::no_edge || odd[1] != sg::no_edge || even[1] != sg::no_edge) continue;
        const auto a = in.edges[even[0]].section, c = in.edges[odd[0]].section;
        if (a == c) continue;
        const auto &x = in.at(a), &y = in.at(c);
        if (x.station == sg::StationId::none || x.station != y.station || x.kind != sg::SectionKind::track || y.kind != sg::SectionKind::track) continue;
        const bool same = base(x.name) == base(y.name);
        std::string at;
        bool shown = false;
        for (std::size_t g = 0; g < in.signals.size(); ++g)
            if (in.signals[g].node == n) {
                at += " " + in.signals[g].name + "(" + in.signals[g].lenses + (in.signals[g].dir > 0 ? " odd" : " even") + ", kind " +
                      std::to_string(static_cast<int>(in.signals[g].kind)) + (in.signals[g].als_only ? ", made" : "") + ")";
                shown = true;
            }
        if (!same) continue;
        ++joints;
        with_signal += shown ? 1 : 0;
        std::printf("  %s: %s | %s:%s\n", in.at(x.station).name.c_str(), x.name.c_str(), y.name.c_str(), at.empty() ? " nothing" : at.c_str());
    }
    // The train signals with no red lens: a repeater shows green alone.
    std::map<std::string, std::vector<std::string>> bare;
    for (const auto& s : built.line->track.signals) {
        if (s.name.empty() || s.function == sg::SignalFunction::shunt || s.function == sg::SignalFunction::other || s.lenses.find("К") != std::string::npos) continue;
        bare[(s.lenses.empty() ? std::string("no lens") : s.lenses) + ", function " + std::to_string(static_cast<int>(s.function))].push_back(s.name);
    }
    for (const auto& [what, names] : bare) {
        std::string text;
        for (std::size_t i = 0; i < names.size() && i < 24; ++i) text += " " + names[i];
        std::printf("  no red lens: %s: %zu:%s\n", what.c_str(), names.size(), text.c_str());
    }
    std::printf("%s: joints inside one track %zu, with a signal %zu\n", name.c_str(), joints, with_signal);
    return 0;
}

// --inserts: the wire in no electrosection, m, what lies either side of it by the node, and the neutral inserts the
// profile strip finds there (Electrification::neutral_inserts).
int inserts_report(core::Vfs& vfs, const std::string& name) {
    const auto route = core::VirtualPath::parse("ROUTES/" + name);
    std::string error;
    const auto network = route ? simulation::TrackNetwork::load(vfs, *route, &error) : nullptr;
    if (!network) {
        std::printf("%s: the route's track does not load: %s\n", name.c_str(), error.c_str());
        return 1;
    }
    const auto electrification = simulation::Electrification::load(vfs, *route, *network);
    if (!electrification) {
        std::printf("%s: not electrified\n", name.c_str());
        return 0;
    }
    std::size_t dead = 0, found = 0;
    for (std::uint32_t n = 0; n < network->node_count(); ++n) {
        const auto* node = network->node(n);
        if (!node || node->kind != formats::TrackNodeKind::vector) continue;
        for (const auto& s : electrification->stretches(n)) {
            if (s.section >= 0 || s.state == simulation::LineState::no_wire) continue;
            ++dead;
            const simulation::TrackTraveller middle(*network, n, (s.from + s.to) * 0.5, true);
            const auto at = middle.pose();
            const auto inserts = electrification->neutral_inserts(middle, 3000.0, 3000.0);
            const auto here = std::find_if(inserts.begin(), inserts.end(), [](const auto& i) { return i.from <= 0.0 && i.to >= 0.0; });
            found += here != inserts.end() ? 1 : 0;
            std::printf("  node %u %.0f..%.0f of %.0f, tile %d %d: %s\n", n, s.from, s.to, node->length, at.tile_x, at.tile_z,
                        here != inserts.end() ? "an insert" : "none");
        }
    }
    // The map's marks of one: is it shown there, by the wire or by the mark.
    const auto& items = network->database().items;
    std::size_t marks = 0, shown = 0;
    for (std::uint32_t n = 0; n < network->node_count(); ++n) {
        const auto* node = network->node(n);
        if (!node || node->kind != formats::TrackNodeKind::vector) continue;
        for (const auto& placed : node->items) {
            if (placed.item >= items.size() || items[placed.item].kind != formats::TrackItemKind::siding || !items[placed.item].name.starts_with("%1")) continue;
            ++marks;
            const auto inserts = electrification->neutral_inserts(simulation::TrackTraveller(*network, n, placed.offset, true), 1000.0, 1000.0);
            const auto here = std::find_if(inserts.begin(), inserts.end(), [](const auto& i) { return i.from <= 300.0 && i.to >= -300.0; });
            shown += here != inserts.end() ? 1 : 0;
            if (here != inserts.end()) std::printf("  mark %u, node %u at %.0f: an insert %+.0f..%+.0f\n", items[placed.item].id, n, placed.offset, here->from, here->to);
            else std::printf("  mark %u, node %u at %.0f: none\n", items[placed.item].id, n, placed.offset);
        }
    }
    std::printf("%s: %zu pieces of wire in no electrosection, %zu of them neutral inserts; %zu marks, %zu with an insert\n", name.c_str(), dead, found, marks, shown);
    return 0;
}

// --wire: every station's tracks with no overhead wire (signalling/route_wire.hpp), as its console
// hatches them (diagram::Layout::bare).
int wire_report(core::Vfs& vfs, const std::string& name, const bool list) {
    namespace sg = signalling;
    const auto route = core::VirtualPath::parse("ROUTES/" + name);
    std::string error;
    const auto network = route ? simulation::TrackNetwork::load(vfs, *route, &error) : nullptr;
    if (!network) {
        std::printf("%s: the route's track does not load: %s\n", name.c_str(), error.c_str());
        return 1;
    }
    const auto electrification = simulation::Electrification::load(vfs, *route, *network);
    const auto built = line_of(vfs, *route, *network, formats::load_route_database(vfs, *route), {}, {}, nullptr, electrification.get());
    if (!built.ok()) {
        std::printf("%s: the line does not build: %s\n", name.c_str(), built.error.c_str());
        return 1;
    }
    const auto& line = *built.line;
    static const char* const covers[] = {"not known", "over every track", "over the tracks but these", "none: the route is not electrified"};
    double metres = 0.0, bare = 0.0;
    std::size_t stretches = 0;
    for (const auto& p : line.track.pieces) {
        metres += p.length;
        if (const auto it = line.wire.bare.find(p.tdb); it != line.wire.bare.end())
            for (const auto& r : it->second) {
                bare += r[1] - r[0];
                ++stretches;
            }
    }
    std::printf("%s: the wire: %s; track %.1f km, with no wire %.1f km in %zu stretches\n", name.c_str(), covers[static_cast<std::size_t>(line.wire.cover)], metres / 1000.0,
                bare / 1000.0, stretches);
    if (line.wire.cover != diagram::WireCover::parts) return 0;
    std::size_t all_whole = 0, all_part = 0, all_tracks = 0;
    for (std::size_t d = 0; d < line.diagrams.size(); ++d) {
        const auto& dia = line.diagrams[d];
        if (!dia.made) continue;
        // By the station's track, "" the throats: its metres and those with no wire.
        std::map<int, std::pair<double, double>> by_track;
        for (const auto& e : dia.slice.edges) {
            auto& t = by_track[e.track];
            const double lo = std::min(e.from, e.to), hi = std::max(e.from, e.to);
            t.first += hi - lo;
            if (const auto it = line.wire.bare.find(e.tdb); it != line.wire.bare.end())
                for (const auto& r : it->second) t.second += std::max(0.0, std::min(hi, r[1]) - std::max(lo, r[0]));
        }
        std::size_t whole = 0, part = 0, tracks = 0;
        std::string names;
        for (const auto& [track, m] : by_track) {
            if (track >= 0) ++tracks;
            if (m.second < 1.0) continue;
            const bool all = m.second > m.first - 1.0;
            if (track >= 0) ++(all ? whole : part);
            char text[96];
            std::snprintf(text, sizeof text, all ? ": %.0f m" : ": %.0f m, %.0f of them", m.first, m.second);
            names += "    " + (track < 0 ? std::string("the throats and the tracks with no number") : dia.slice.tracks[static_cast<std::size_t>(track)].number) + text + "\n";
        }
        const auto lines = sg::bare_lines(dia.built, line.wire);
        double shortest = 1e9;
        std::string shorts;
        for (const auto& b : lines) {
            const double l = std::hypot(b.b.x - b.a.x, b.b.y - b.a.y);
            shortest = std::min(shortest, l);
            if (l < 1.0) {
                char text[96];
                std::snprintf(text, sizeof text, " %.2f at %.1f,%.1f", l, b.a.x, b.a.y);
                shorts += text;
            }
        }
        all_whole += whole;
        all_part += part;
        all_tracks += tracks;
        std::printf("  %s: tracks %zu, with no wire %zu, over a part %zu; drawn in %zu lines, the shortest %.2f\n", line.stations.stations[d].name.c_str(), tracks, whole, part,
                    lines.size(), lines.empty() ? 0.0 : shortest);
        if (list) {
            std::printf("%s", names.c_str());
            if (!shorts.empty()) std::printf("    shorter than a column:%s\n", shorts.c_str());
        }
    }
    std::printf("%s: numbered tracks %zu, with no wire %zu, over a part %zu\n", name.c_str(), all_tracks, all_whole, all_part);
    return 0;
}

// --crossings: the level crossings on the stations' consoles (signalling/route_crossings.hpp).
int crossings_report(core::Vfs& vfs, const std::string& name, const bool list) {
    namespace sg = signalling;
    const auto route = core::VirtualPath::parse("ROUTES/" + name);
    std::string error;
    const auto network = route ? simulation::TrackNetwork::load(vfs, *route, &error) : nullptr;
    if (!network) {
        std::printf("%s: the route's track does not load: %s\n", name.c_str(), error.c_str());
        return 1;
    }
    const auto objects = assets::level_crossing_objects(vfs, *route, network->database());
    const auto others = std::count_if(objects.begin(), objects.end(), [](const formats::WorldObjectPlacement& o) { return !sg::crossing_model(core::path_text(o.shape_file)); });
    const auto built = line_of(vfs, *route, *network, formats::load_route_database(vfs, *route), {}, {}, nullptr, nullptr, &objects);
    if (!built.ok()) {
        std::printf("%s: the line does not build: %s\n", name.c_str(), built.error.c_str());
        return 1;
    }
    const auto& line = *built.line;
    std::size_t shown = 0, marks = 0, stations = 0;
    std::string text;
    for (std::size_t d = 0; d < line.diagrams.size(); ++d) {
        const auto layout = sg::console_layout(line, d);
        if (layout.level_crossings.empty()) continue;
        ++stations;
        std::size_t here = 0;
        for (const auto& c : layout.level_crossings) here += c.at.size();
        shown += layout.level_crossings.size();
        marks += here;
        text += "  " + layout.station + ": " + std::to_string(layout.level_crossings.size()) + ", over tracks " + std::to_string(here) + "\n";
        if (!list) continue;
        for (const auto& c : layout.level_crossings) {
            text += "    signs at";
            for (const auto& p : c.at) {
                char at[64];
                std::snprintf(at, sizeof at, " %.2f,%.2f", p.x, p.y);
                text += at;
            }
            text += "\n";
        }
    }
    std::printf("%s: LevelCr objects %zu, of them gates and retarders %zu; crossings %zu; on the consoles of %zu stations %zu, over tracks %zu\n%s", name.c_str(),
                objects.size(), static_cast<std::size_t>(others), line.crossings.size(), stations, shown, marks, text.c_str());
    // As the interlocking has them.
    const auto& in = *line.infra;
    std::vector<std::size_t> routes(in.road_crossings.size(), 0);
    for (std::size_t r = 0; r < in.routes.size(); ++r)
        for (const auto& pass : in.roads_of(static_cast<sg::RouteId>(r))) ++routes[sg::ix(pass.road)];
    std::size_t of_stations = 0, of_stretches = 0, off = 0, part = 0, on_track = 0, routeless = 0;
    std::string each;
    for (std::size_t i = 0; i < in.road_crossings.size(); ++i) {
        const auto& c = in.road_crossings[i];
        const bool station = c.station != sg::StationId::none;
        ++(c.places.empty() ? off : station ? of_stations : of_stretches);
        part += !c.places.empty() && c.places.size() < line.crossings[i].places.size();
        const bool track = std::any_of(c.places.begin(), c.places.end(), [&](const auto& p) { return in.at(in.edges[p.edge].section).kind == sg::SectionKind::track; });
        on_track += station && track;
        routeless += station && routes[i] == 0;
        each += "  " + std::to_string(i) + ": " + (c.places.empty() ? std::string("off the graph") : station ? in.at(c.station).name : std::string("a stretch")) + ", " + c.name +
                ", places " + std::to_string(c.places.size()) + " of " + std::to_string(line.crossings[i].places.size()) + ", notice " + std::to_string(c.notice_mm / 1000) +
                " m, routes " + std::to_string(routes[i]) + (track ? ", on a track" : "") + ";";
        for (const auto& p : line.crossings[i].places) {
            char at[64];
            std::snprintf(at, sizeof at, " node %u at %.1f m;", p.tdb, p.metres);
            each += at;
        }
        each += "\n";
    }
    std::printf("  in the interlocking: of stations %zu (on a numbered or an entry track %zu, with no route over %zu), of stretches %zu, off the graph %zu; only partly on it %zu\n",
                of_stations, on_track, routeless, of_stretches, off, part);
    if (list) std::printf("%s", each.c_str());
    return 0;
}

int invitation_report(core::Vfs& vfs, const std::string& name, InvitationTotals& all, const bool list) {
    namespace sg = signalling;
    using formats::SignalAspect;
    using simulation::LightColour;
    const auto route = core::VirtualPath::parse("ROUTES/" + name);
    std::string error;
    const auto network = route ? simulation::TrackNetwork::load(vfs, *route, &error) : nullptr;
    if (!network) {
        std::printf("%s: the route's track does not load: %s\n", name.c_str(), error.c_str());
        return 1;
    }
    const auto database = formats::load_route_database(vfs, *route);
    const auto config = formats::load_signal_config(vfs, *route);
    if (!config.ok()) std::printf("%s: sigcfg does not read (%s): the lenses are the names' alone\n", name.c_str(), config.error.c_str());
    // As the server's interlocking builds it: with the route's sigcfg.
    const auto built = line_of(vfs, *route, *network, database, {}, {}, config.ok() ? &config : nullptr);
    if (!built.ok()) {
        std::printf("%s: the line does not build: %s\n", name.c_str(), built.error.c_str());
        return 1;
    }
    const auto& line = *built.line;
    const auto& in = *line.infra;
    const auto& tdb = network->database();
    // The letters by the heads' type names alone, by a signal's TDB item.
    std::map<std::uint32_t, std::string> named;
    const auto by_names_alone = sg::route_track(*network, database);
    for (const auto& s : by_names_alone.signals)
        for (const auto item : s.items) named.emplace(item, s.lenses);
    // What an aspect lights on a type: the colours of its lamps, a white one flashing or not.
    struct Lit {
        bool red = false, white = false, white_flashing = false, other = false;
    };
    const auto colour_of = [&](const formats::SignalType& type, const std::uint32_t light) -> std::optional<LightColour> {
        for (const auto& l : type.lights)
            if (l.index == light)
                if (const auto* c = config.find_colour(l.colour)) return simulation::light_colour(c->argb);
        return std::nullopt;
    };
    const auto light_up = [&](Lit& out, const formats::SignalType& type, const SignalAspect aspect) {
        for (const auto& a : type.aspects) {
            if (a.aspect != aspect || a.draw_state_index < 0 || static_cast<std::size_t>(a.draw_state_index) >= type.draw_states.size()) continue;
            for (const auto& d : type.draw_states[static_cast<std::size_t>(a.draw_state_index)].lights) {
                const auto colour = colour_of(type, d.light);
                if (!colour) continue;
                if (*colour == LightColour::red) out.red = true;
                else if (*colour == LightColour::white) (d.flashing ? out.white_flashing : out.white) = true;
                else out.other = true;
            }
        }
    };
    InvitationTotals here;
    here.routes = 1;
    static const char* const kinds[4] = {"entry", "additional entry", "exit", "route"};
    std::vector<std::string> lines;
    for (std::size_t i = 0; i < in.signals.size(); ++i) {
        const auto& s = in.signals[i];
        if (s.als_only || (s.kind != sg::SignalKind::entry && s.kind != sg::SignalKind::exit && s.kind != sg::SignalKind::route)) continue;
        const std::size_t k = s.kind == sg::SignalKind::entry ? (s.wrong_track ? 1 : 0) : s.kind == sg::SignalKind::exit ? 2 : 3;
        bool train = false;
        for (const auto id : in.routes_from(static_cast<sg::SignalId>(i))) train = train || in.at(id).kind == sg::RouteKind::train;
        if (!train) {
            ++here.no_route;
            continue;
        }
        const bool lens = !s.lenses.empty() && sg::invitation_light(s);
        ++(s.lenses.empty() ? here.unknown[k] : lens ? here.with[k] : here.without[k]);
        // The mast by the names alone and by sigcfg.
        std::string type_names, by_names;
        std::vector<const formats::SignalType*> types;
        Lit held, restricting;
        if (i < line.binding.signal_items.size())
            for (const auto item : line.binding.signal_items[i]) {
                if (item >= tdb.items.size()) continue;
                type_names += (type_names.empty() ? "" : " ") + tdb.items[item].name;
                if (const auto it = named.find(item); it != named.end() && by_names.empty()) by_names = it->second;
                const auto* type = config.ok() ? config.find_type(tdb.items[item].name) : nullptr;
                if (!type) continue;
                types.push_back(type);
                light_up(held, *type, SignalAspect::stop_and_proceed);
                light_up(restricting, *type, SignalAspect::restricting);
            }
        const auto lamps = simulation::invitation_lamps(types, config);
        const bool white_name = by_names.find("Б") != std::string::npos;
        std::string note;
        if (config.ok() && types.empty()) {
            ++here.no_types;
            note = "no type of the mast in sigcfg";
        } else if (config.ok() && s.lenses.empty()) {
            if (lamps.missing()) {
                ++here.unknown_bare;
                note = "lenses not read (the invitation is asked as before); by the lamps a train signal with no white lens";
            }
        } else if (config.ok() && lens && !white_name) {
            ++(lamps.white ? here.added : here.apart);
            note = lamps.white ? "the white lens by the lamps, the type names do not say it" : "the white lens stands apart, a head of white lamps alone beside the mast";
        } else if (config.ok() && white_name && !lamps.white) {
            ++here.names_only;
            note = "the white by the names, no white lens among the lamps";
        }
        if (lens && !types.empty()) {
            ++(held.white || held.white_flashing ? here.held_white : held.red ? here.held_red : here.held_other);
            ++(restricting.white_flashing ? here.flashing : restricting.white ? here.steady : here.no_white);
        }
        if (list && (!lens || !note.empty())) {
            const auto station = s.station == sg::StationId::none ? std::string("-") : in.at(s.station).name;
            lines.push_back("  " + station + " " + s.name + " (" + kinds[k] + "): lenses " + (s.lenses.empty() ? std::string("not read") : s.lenses) + "; types " +
                            type_names + (note.empty() ? "" : "; " + note));
        }
    }
    print_invitation_totals((name + ": train signals a train route starts from, by the invitation's light").c_str(), here);
    for (const auto& l : lines) std::printf("%s\n", l.c_str());
    all.add(here);
    return 0;
}

// Every platform of every station as the station's console draws it (diagram::check_platforms;
// dispatchers 2026-12-24, «проверь платформы везде»): the ones not drawn on their side within
// diagram::platform_margin of their track's line over 3/4 of their length at least. And every
// platform item in the route's TDB by where it lies (diagram::slice: a station's platform is one
// in its area, whatever its name): on a console; a stop's (diagram::stop_platform) in a station's
// area or on a stretch; a place's name, shorter than diagram::shortest_platform; at a place with
// no console (a halt on a stretch, or a station none of whose tracks the route names); a
// station's with a console but outside its area (to look into); in an area but on no console.
struct PlatformTotals {
    std::size_t routes = 0, stations = 0, platforms = 0, not_told = 0;
    std::size_t faults[5] = {}; // by PlatformCheck::Fault
    std::size_t items = 0, drawn = 0, twice = 0, stops_in_area = 0, stops_on_stretch = 0, names = 0, no_console = 0, outside = 0, lost = 0;
    void add(const PlatformTotals& o) {
        routes += o.routes;
        stations += o.stations;
        platforms += o.platforms;
        not_told += o.not_told;
        for (std::size_t k = 0; k < 5; ++k) faults[k] += o.faults[k];
        items += o.items;
        drawn += o.drawn;
        twice += o.twice;
        stops_in_area += o.stops_in_area;
        stops_on_stretch += o.stops_on_stretch;
        names += o.names;
        no_console += o.no_console;
        outside += o.outside;
        lost += o.lost;
    }
};

void print_platform_totals(const char* what, const PlatformTotals& t) {
    std::printf("%s%zu stations with platforms, %zu platforms on their consoles: %zu drawn on their side by their line, missing %zu, wrong side %zu, off their "
                "line %zu, short %zu; the ground does not tell the side of %zu. Platform items %zu: on consoles %zu (on two or more %zu); stops' in a station's "
                "area %zu, on stretches %zu; places' names %zu; at places with no console %zu; a station's outside its area %zu; in an area, on no console %zu\n",
                what, t.stations, t.platforms, t.faults[0], t.faults[1], t.faults[2], t.faults[3], t.faults[4], t.not_told, t.items, t.drawn, t.twice,
                t.stops_in_area, t.stops_on_stretch, t.names, t.no_console, t.outside, t.lost);
}

// The empty rows between near neighbours (--spacing).
struct SpacingTotals {
    std::size_t routes = 0, stations = 0, with = 0;     // with: stations with any left
    std::size_t wide = 0, left = 0, steps = 0, kept = 0; // the pairs before the last step, the ones left; its lines' steps, its drawings kept
    double metres = 0.0, metres_left = 0.0;
};

void print_spacing_totals(const std::string& what, const SpacingTotals& t) {
    std::printf("%s%zu routes, %zu stations laid out as their consoles draw them: pairs of near neighbours with an empty row between them %zu (%.0f m), left %zu "
                "(%.0f m) at %zu stations; closed at %zu, lines' steps at switches %zu\n",
                what.c_str(), t.routes, t.stations, t.wide, t.metres, t.left, t.metres_left, t.with, t.kept, t.steps);
}

int spacing_report(core::Vfs& vfs, const std::string& name, SpacingTotals& all) {
    const auto route = core::VirtualPath::parse("ROUTES/" + name);
    std::string error;
    const auto network = route ? simulation::TrackNetwork::load(vfs, *route, &error) : nullptr;
    if (!network) {
        std::printf("%s: the route's track does not load: %s\n", name.c_str(), error.c_str());
        return 1;
    }
    const auto database = formats::load_route_database(vfs, *route);
    const auto track = signalling::route_track(*network, database);
    const auto stations = signalling::derive_stations(track, *network, database);
    SpacingTotals here;
    here.routes = 1;
    auto options = diagram::console_spacing;
    options.explain = true;
    int failed = 0;
    for (const auto& st : stations.stations) {
        try {
            const auto sl = diagram::slice(track, st);
            if (sl.edges.empty()) continue;
            const auto built = diagram::build(sl, {}, options);
            const auto& g = built.report.near_gaps;
            ++here.stations;
            here.wide += g.wide;
            here.metres += g.metres;
            here.left += g.left;
            here.metres_left += g.metres_left;
            if (g.left > 0) ++here.with;
            if (g.result == diagram::Report::NearGaps::Result::kept) {
                ++here.kept;
                here.steps += g.steps;
            }
            if (g.wide == 0) continue;
            std::printf("  %s: %zu (%.0f m), left %zu (%.0f m)\n", st.name.c_str(), g.wide, g.metres, g.left, g.metres_left);
            for (const auto& gap : g.gaps) print_gap(gap, g);
        } catch (const std::exception& e) {
            ++failed;
            std::printf("  %s: ERROR %s\n", st.name.c_str(), e.what());
        }
    }
    print_spacing_totals(name + ": ", here);
    all.routes += here.routes;
    all.stations += here.stations;
    all.with += here.with;
    all.wide += here.wide;
    all.left += here.left;
    all.steps += here.steps;
    all.kept += here.kept;
    all.metres += here.metres;
    all.metres_left += here.metres_left;
    return failed ? 1 : 0;
}

int platforms_report(core::Vfs& vfs, const std::string& name, PlatformTotals& all) {
    using diagram::PlatformCheck;
    using signalling::RouteTrack;
    const auto route = core::VirtualPath::parse("ROUTES/" + name);
    std::string error;
    const auto network = route ? simulation::TrackNetwork::load(vfs, *route, &error) : nullptr;
    if (!network) {
        std::printf("%s: the route's track does not load: %s\n", name.c_str(), error.c_str());
        return 1;
    }
    const auto database = formats::load_route_database(vfs, *route);
    const auto track = signalling::route_track(*network, database);
    const auto stations = signalling::derive_stations(track, *network, database);
    PlatformTotals here;
    here.routes = 1;
    // The place a platform names: its station, else its text before « п.», else its text.
    const auto named = [&](const RouteTrack::Mark& m) {
        if (!m.station.empty()) return m.station;
        const auto at = m.text.find(" п.");
        return at != std::string::npos ? m.text.substr(0, at) : m.text;
    };
    // The station whose area holds half a platform's length at least (-1: none).
    std::vector<std::vector<std::pair<std::size_t, RouteTrack::Span>>> area_of(track.pieces.size());
    for (std::size_t si = 0; si < stations.stations.size(); ++si)
        for (const auto& a : stations.stations[si].area)
            if (a.piece < area_of.size()) area_of[a.piece].push_back({si, a});
    const auto length_of = [](const RouteTrack::Mark& m) {
        double total = 0.0;
        for (const auto& sp : m.spans) total += std::abs(sp.to - sp.from);
        return total;
    };
    const auto holder = [&](const RouteTrack::Mark& m) {
        std::vector<double> in(stations.stations.size(), 0.0);
        for (const auto& sp : m.spans) {
            if (sp.piece >= area_of.size()) continue;
            const double lo = std::min(sp.from, sp.to), hi = std::max(sp.from, sp.to);
            for (const auto& [si, a] : area_of[sp.piece]) in[si] += std::max(0.0, std::min(hi, std::max(a.from, a.to)) - std::max(lo, std::min(a.from, a.to)));
        }
        int best = -1;
        for (std::size_t si = 0; si < in.size(); ++si)
            if (in[si] >= 0.5 * length_of(m) && in[si] > 0.0 && (best < 0 || in[si] > in[static_cast<std::size_t>(best)])) best = static_cast<int>(si);
        return best;
    };
    std::vector<std::string> consoles(track.marks.size()); // the stations whose consoles draw each mark
    std::vector<int> times(track.marks.size(), 0);
    for (const auto& st : stations.stations) {
        try {
            const auto sl = diagram::slice(track, st);
            if (sl.platforms.empty()) continue;
            ++here.stations;
            for (const auto& P : sl.platforms) {
                if (P.mark >= track.marks.size()) continue;
                consoles[P.mark] += (times[P.mark]++ ? ", " : "") + st.name;
                const auto& m = track.marks[P.mark];
                const auto* own = stations.find(named(m));
                if (own != &st)
                    std::printf("  %s: «%s» drawn here; its name says «%s»%s\n", st.name.c_str(), m.text.c_str(), named(m).c_str(),
                                own ? "" : " (no station of the route)");
            }
            if (sl.edges.empty()) continue;
            const auto built = diagram::build(sl, {}, diagram::console_spacing);
            for (const auto& c : diagram::check_platforms(sl, built)) {
                ++here.platforms;
                ++here.faults[static_cast<std::size_t>(c.fault)];
                if (c.side == 0) ++here.not_told;
                if (c.fault == PlatformCheck::Fault::none) continue;
                const auto& P = sl.platforms[c.platform];
                const std::string number = P.track >= 0 && static_cast<std::size_t>(P.track) < sl.tracks.size() ? sl.tracks[static_cast<std::size_t>(P.track)].number : "?";
                char nearest[40] = "none";
                if (c.nearest >= 0.0) std::snprintf(nearest, sizeof nearest, "%.2f rows off", c.nearest);
                std::printf("  %s: «%s» (track %s) %s: on its side (%s) %.1f of %.1f columns within the margin, %.1f at any offset; nearest bar %s\n",
                            st.name.c_str(), P.text.c_str(), number.c_str(), diagram::to_string(c.fault),
                            c.side > 0 ? "above" : c.side < 0 ? "below" : "the ground does not tell", c.drawn, c.want, c.any, nearest);
            }
        } catch (const std::exception& e) {
            std::printf("  %s: ERROR %s\n", st.name.c_str(), e.what());
        }
    }
    // Every platform item by where it lies.
    std::vector<std::string> stops_in(stations.stations.size()); // a station's area: its stops' platforms
    std::vector<std::pair<std::string, int>> places;             // at places with no console: each place, its platforms
    for (std::size_t mi = 0; mi < track.marks.size(); ++mi) {
        const auto& m = track.marks[mi];
        if (m.kind != RouteTrack::Mark::Kind::platform || m.spans.empty()) continue;
        ++here.items;
        if (times[mi] > 0) {
            ++here.drawn;
            if (times[mi] > 1) {
                ++here.twice;
                std::printf("  «%s» on %d consoles: %s\n", m.text.c_str(), times[mi], consoles[mi].c_str());
            }
            continue;
        }
        const int in = holder(m);
        if (diagram::stop_platform(m.station, m.text)) {
            if (in < 0) {
                ++here.stops_on_stretch;
                continue;
            }
            ++here.stops_in_area;
            auto& list = stops_in[static_cast<std::size_t>(in)];
            list += (list.empty() ? "«" : ", «") + m.text + "»";
            continue;
        }
        if (length_of(m) < diagram::shortest_platform) {
            ++here.names;
            std::printf("  «%s» (%s): %.0f m, a place's name, no platform\n", m.text.c_str(), in >= 0 ? stations.stations[static_cast<std::size_t>(in)].name.c_str() : "on a stretch",
                        length_of(m));
            continue;
        }
        if (in >= 0) {
            ++here.lost;
            std::printf("  %s: «%s» in its area, on no console\n", stations.stations[static_cast<std::size_t>(in)].name.c_str(), m.text.c_str());
            continue;
        }
        const auto* own = stations.find(named(m));
        if (own && !own->area.empty()) {
            ++here.outside;
            std::printf("  %s: «%s» outside the station's area\n", own->name.c_str(), m.text.c_str());
            continue;
        }
        ++here.no_console;
        const std::string place = own ? own->name : named(m);
        const auto it = std::find_if(places.begin(), places.end(), [&](const auto& x) { return x.first == place; });
        if (it == places.end()) places.emplace_back(place, 1);
        else ++it->second;
    }
    for (std::size_t si = 0; si < stops_in.size(); ++si)
        if (!stops_in[si].empty()) std::printf("  %s: stops' platforms in its area, not drawn: %s\n", stations.stations[si].name.c_str(), stops_in[si].c_str());
    if (!places.empty()) {
        std::string list;
        for (const auto& [place, count] : places) list += (list.empty() ? "«" : ", «") + place + "» " + std::to_string(count);
        std::printf("  at places with no console (halts on stretches, stations none of whose tracks the route names): %s\n", list.c_str());
    }
    print_platform_totals((name + ": ").c_str(), here);
    all.add(here);
    return 0;
}

} // namespace

// --blocks: every stretch's tracks, the signals between their blocks each way (the route's own and those
// made at a joint without one) and the lengths between.
int blocks_report(core::Vfs& vfs, const std::string& name, const bool list) {
    namespace sg = signalling;
    const auto route = core::VirtualPath::parse("ROUTES/" + name);
    std::string error;
    const auto network = route ? simulation::TrackNetwork::load(vfs, *route, &error) : nullptr;
    if (!network) return 1;
    const auto config = formats::load_signal_config(vfs, *route);
    if (!config.ok()) std::printf("%s: sigcfg does not read (%s): a block ends at every joint\n", name.c_str(), config.error.c_str());
    const auto built = line_of(vfs, *route, *network, formats::load_route_database(vfs, *route), {}, {}, config.ok() ? &config : nullptr);
    if (!built.ok()) return 1;
    const auto& in = *built.line->infra;
    const auto& items = network->database().items;
    // Where a section's middle is in the game: the TDB node and the metres along it (the server's `place`).
    std::map<std::uint32_t, std::string> places;
    for (const auto& [node, spans] : built.line->binding.pieces)
        for (const auto& s : spans) places.emplace(s.edge, std::to_string(node) + " " + std::to_string(static_cast<int>((s.from + s.to) / 2.0)));
    std::size_t owns = 0, mades = 0, throughs = 0, ways = 0;
    const auto types = [&](const sg::SignalId id) {
        std::string text;
        for (const auto item : built.line->binding.signal_items[sg::ix(id)])
            if (item < items.size()) text += (text.empty() ? "" : " ") + items[item].name;
        return text.empty() ? text : "[" + text + "]";
    };
    for (const auto& st : in.stretches)
        for (const auto& t : st.tracks)
            for (const int dir : {+1, -1}) {
                std::size_t own = 0, made = 0, through = 0;
                for (const auto id : t.signals)
                    if (in.at(id).dir == dir) ++(in.at(id).through ? through : in.at(id).als_only ? made : own);
                if (own + made + through == 0) continue;
                owns += own;
                mades += made;
                throughs += through;
                if (through != 0) ++ways;
                if (!list) continue;
                std::string row;
                for (std::size_t k = 0; k < t.sections.size(); ++k) {
                    const auto& sec = in.at(t.sections[dir > 0 ? k : t.sections.size() - 1 - k]);
                    std::int64_t mm = 0;
                    for (const auto e : sec.edges) mm += in.edges[e].length_mm;
                    row += " " + sec.name + "(" + std::to_string(mm / 1000) + (sec.edges.empty() ? "" : " m, " + places[sec.edges.front()]) + ")";
                    for (const auto id : t.signals) {
                        const auto& g = in.at(id);
                        if (g.dir == dir && g.behind == t.sections[dir > 0 ? k : t.sections.size() - 1 - k])
                            row += std::string(g.through ? " ·" : g.als_only ? " ~" : " |") + (g.als_only ? "" : g.name) + types(id) + ">" + (g.ahead == sg::SectionId::none ? "-" : in.at(g.ahead).name);
                    }
                }
                std::printf("  %s %s %s%s: own %zu made %zu none %zu%s:%s\n", st.name.c_str(), t.name.c_str(), dir > 0 ? "odd" : "even", dir == t.normal_dir ? "" : " (wrong way)", own, made, through,
                            t.semi_automatic ? ", semi-automatic block" : "", row.c_str());
            }
    std::size_t longer = 0;
    for (const auto& r : in.routes)
        if (r.cls == sg::RouteClass::departure && r.block.size() > 1) {
            ++longer;
            if (!list) continue;
            std::string row;
            for (const auto sec : r.block) row += " " + in.at(sec).name;
            std::printf("  route %s %s: block%s, then %s\n", in.at(r.station).name.c_str(), r.name.c_str(), row.c_str(),
                        r.block_signal == sg::SignalId::none ? "-" : in.at(r.block_signal).key.c_str());
        }
    std::printf("%s: blocks end at the route's signals %zu, at joints with a head of no name %zu; at %zu on %zu ways none ends; departures with a longer first block %zu\n",
                name.c_str(), owns, mades, throughs, ways, longer);
    return 0;
}

// --signals: every named signal of the route: its kind, its station, the consoles it is drawn on; the
// signals for trains no train route comes to; the joints of two places with no entry signal at them.
int signals_report(core::Vfs& vfs, const std::string& name, const bool list) {
    namespace sg = signalling;
    const auto route = core::VirtualPath::parse("ROUTES/" + name);
    std::string error;
    const auto network = route ? simulation::TrackNetwork::load(vfs, *route, &error) : nullptr;
    if (!network) return 1;
    const auto config = formats::load_signal_config(vfs, *route);
    const auto database = formats::load_route_database(vfs, *route);
    const auto built = line_of(vfs, *route, *network, database, {}, {}, config.ok() ? &config : nullptr);
    if (!built.ok()) return 1;
    const auto& line = *built.line;
    const auto& in = *line.infra;
    std::map<std::uint32_t, sg::SignalId> of_item;
    for (std::size_t i = 0; i < line.binding.signal_items.size(); ++i)
        for (const auto item : line.binding.signal_items[i]) of_item.emplace(item, static_cast<sg::SignalId>(i));
    // By item: the diagrams with it, and those that show it (its station's console).
    std::map<std::uint32_t, std::string> laid, shown;
    for (std::size_t d = 0; d < line.diagrams.size(); ++d) {
        if (!line.diagrams[d].made) continue;
        const auto station = d < line.binding.stations.size() ? line.binding.stations[d] : sg::StationId::none;
        for (const auto& g : line.diagrams[d].built.source.signals) {
            const bool own = std::any_of(g.items.begin(), g.items.end(), [&](const std::uint32_t item) {
                const auto it = of_item.find(item);
                return it != of_item.end() && station != sg::StationId::none && in.at(it->second).station == station;
            });
            for (const auto item : g.items) {
                auto& text = own ? shown[item] : laid[item];
                text += (text.empty() ? "" : ", ") + line.stations.stations[d].name;
            }
        }
    }
    std::vector<std::size_t> arrivals(in.signals.size(), 0), starts(in.signals.size(), 0);
    for (std::size_t i = 0; i < in.table_routes(); ++i) {
        const auto& r = in.routes[i];
        ++starts[sg::ix(r.start)];
        if (r.kind == sg::RouteKind::train && r.next_signal != sg::SignalId::none && r.track_end) ++arrivals[sg::ix(r.next_signal)];
    }
    std::size_t named = 0, unbound = 0, hidden = 0, stretch = 0, unmet = 0;
    for (const auto& s : line.track.signals) {
        if (s.name.empty() || s.items.empty()) continue;
        ++named;
        const auto it = of_item.find(s.items.front());
        const auto* g = it == of_item.end() ? nullptr : &in.at(it->second);
        const bool drawn = shown.contains(s.items.front());
        const bool for_trains = g && (g->kind == sg::SignalKind::exit || g->kind == sg::SignalKind::route);
        const bool lonely = for_trains && g->station != sg::StationId::none && arrivals[sg::ix(it->second)] == 0;
        unbound += g ? 0 : 1;
        stretch += g && g->station == sg::StationId::none ? 1 : 0;
        hidden += g && g->station != sg::StationId::none && !drawn ? 1 : 0;
        unmet += lonely ? 1 : 0;
        if (!list) continue;
        const auto at = line.track.point(s.piece, s.offset);
        std::printf("signal|%s|%s|%s|%s|%s|%s|%s|%s|%s|%zu|%zu|TDB %u %.0f %s|%.0f %.0f|item %u\n", s.name.c_str(), g && g->inward ? "inward" : sg::to_string(s.function), s.lenses.c_str(),
                    g ? (g->station == sg::StationId::none ? "stretch" : in.at(g->station).name.c_str()) : "not in the interlocking",
                    drawn ? shown[s.items.front()].c_str() : "not drawn", laid.contains(s.items.front()) ? laid[s.items.front()].c_str() : "-",
                    g && g->behind != sg::SectionId::none ? in.at(g->behind).name.c_str() : "-", g && g->ahead != sg::SectionId::none ? in.at(g->ahead).name.c_str() : "-",
                    lonely ? "no train route comes" : "-", g ? starts[sg::ix(it->second)] : 0, g ? arrivals[sg::ix(it->second)] : 0, line.track.pieces[s.piece].tdb, s.offset,
                    s.dir > 0 ? "on" : "back", at[0], at[1], s.items.front());
    }
    std::size_t joints = 0;
    for (const auto& st : line.stations.stations)
        for (const auto& c : st.cuts) {
            if (c.signal >= 0 || c.beyond.empty()) continue;
            ++joints;
            if (!list) continue;
            const auto at = line.track.point(c.piece, c.at);
            std::printf("%s|%s|%s|%zu signals|TDB %u %.0f of %.0f, %s|%.0f %.0f\n", c.access ? "access" : "joint", st.name.c_str(), c.beyond.c_str(), st.signals, line.track.pieces[c.piece].tdb, c.at,
                        line.track.pieces[c.piece].length, c.inward > 0 ? "on" : "back", at[0], at[1]);
        }
    std::size_t to_signal = 0, onto_access = 0;
    for (std::size_t i = 0; i < in.table_routes(); ++i) {
        const auto& r = in.routes[i];
        to_signal += r.to_signal() ? 1 : 0;
        const bool access = r.cls == sg::RouteClass::shunting && !r.behind_signal && r.destination != sg::SectionId::none && in.at(r.destination).track.empty();
        onto_access += access ? 1 : 0;
        if (list && r.to_signal()) std::printf("to signal|%s\n", r.key.c_str());
    }
    std::printf("%s: routes %zu, receptions up to a signal behind a switch %zu, shunting routes onto a piece of no track %zu\n", name.c_str(), in.table_routes(), to_signal, onto_access);
    std::size_t with_name = 0;
    for (const auto& u : database.signal_units) with_name += u.name.empty() ? 0 : 1;
    const auto lost = with_name > named ? with_name - named : 0;
    std::printf("%s: named signals %zu, names of the route's database at no signal %zu; not in the interlocking %zu, a stretch's %zu, a station's and on no console %zu; "
                "for trains and no train route comes to it %zu; joints of two places with no entry signal %zu\n",
                name.c_str(), named, lost, unbound, stretch, hidden, unmet, joints);
    return 0;
}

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
        else if (a == "--journal" && more) o.journal = argv[++i];
        else if (a == "--case" && more) {
            std::stringstream list(argv[++i]);
            for (std::string item; std::getline(list, item, ',');)
                if (!item.empty()) o.cases.push_back(std::atoll(item.c_str()));
        }
        else if (a == "--aspects") {
            o.aspects = true;
            if (more && std::string_view(argv[i + 1]).substr(0, 2) != "--") o.aspects_file = argv[++i];
        }
        else if (a == "--stations") o.stations = true;
        else if (a == "--all") o.all = true;
        else if (a == "--png" && more) o.png = argv[++i];
        else if (a == "--png-folder" && more) o.png_folder = argv[++i];
        else if (a == "--json" && more) o.json = argv[++i];
        else if (a == "--parks" && more) o.parks = argv[++i];
        else if (a == "--edits" && more) o.edits = argv[++i];
        else if (a == "--slice" && more) o.slice_json = argv[++i];
        else if (a == "--caption") o.caption = true;
        else if (a == "--closed") o.closed = true;
        else if (a == "--console") o.console = true;
        else if (a == "--diamonds") o.diamonds = true;
        else if (a == "--stretches") o.stretches = true;
        else if (a == "--near" && more) o.near = argv[++i];
        else if (a == "--platforms") o.platforms = true;
        else if (a == "--spacing") o.spacing = true;
        else if (a == "--invitation") o.invitation = true;
        else if (a == "--variants") o.variants = true;
        else if (a == "--lamps") o.lamps = true;
        else if (a == "--split") o.split = true;
        else if (a == "--idle") o.idle = true;
        else if (a == "--blocks") o.blocks = true;
        else if (a == "--signals") o.signals = true;
        else if (a == "--by-hand") o.by_hand = true;
        else if (a == "--together") {
            o.together = true;
            if (more && std::string_view(argv[i + 1]).substr(0, 2) != "--") o.together_out = argv[++i];
        }
        else if (a == "--against" && more) o.together_against = argv[++i];
        else if (a == "--flanks") o.flanks = true;
        else if (a == "--clearance") o.clearance = true;
        else if (a == "--four-aspects") o.four_aspects = true;
        else if (a == "--humps") o.humps = true;
        else if (a == "--groups") o.groups = true;
        else if (a == "--missed") o.missed = true;
        else if (a == "--max-variants" && more) o.max_variants = static_cast<std::uint32_t>(std::atoi(argv[++i]));
        else if (a == "--slack" && more) o.slack = static_cast<std::uint32_t>(std::atoi(argv[++i]));
        else if (a == "--ways" && i + 2 < argc) {
            o.from = argv[++i];
            o.to = argv[++i];
        }
        else if (a == "--wire") o.wire = true;
        else if (a == "--inserts") o.inserts = true;
        else if (a == "--crossings") o.crossings = true;
        else if (a == "--list") o.list = true;
        else if (a == "--no-crossings") o.no_crossings = true;
        else if (a == "--flyovers" && more) o.flyovers = static_cast<std::size_t>(std::atoi(argv[++i]));
        else if (a == "--items" && more) {
            std::stringstream list(argv[++i]);
            for (std::string item; std::getline(list, item, ',');)
                if (!item.empty()) o.items.push_back(static_cast<std::uint32_t>(std::strtoul(item.c_str(), nullptr, 10)));
        }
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
    // A journal says enough of its cases by itself: the route only to restore their snapshots.
    if (!o.journal.empty() && o.route.empty()) return tools::journal_report(core::utf8_path(o.journal), o.cases, nullptr);
    std::shared_ptr<const signalling::AspectTable> aspects;
    if (o.aspects) {
        aspects = tools::read_aspects(o.aspects_file);
        if (!aspects) return 1;
        if (!o.aspects_file.empty()) tools::compare_aspects(*aspects);
        if (o.route.empty()) {
            tools::print_aspects(*aspects, {});
            return 0;
        }
    }
    if (o.route.empty() || (!o.aspects && o.journal.empty() && !o.stations && !o.all && !o.diamonds && !o.stretches && !o.platforms && !o.spacing && !o.invitation && !o.variants && !o.lamps && !o.split && !o.idle && !o.blocks && !o.signals && !o.by_hand && !o.together && !o.flanks && !o.clearance && !o.four_aspects && !o.humps && !o.groups && !o.wire && !o.inserts && !o.crossings && o.near.empty() && o.station.empty())) {
        usage();
        return 2;
    }
    const auto t0 = std::chrono::steady_clock::now();
    core::Vfs vfs;
    core::mount_installation(vfs, o.root, core::load_installation_config(o.root));
    vfs.build_index();
    if (o.together || o.flanks || o.clearance || o.four_aspects || o.humps || o.groups) {
        std::set<std::string> routes;
        std::error_code ec;
        if (o.route != "*") routes.insert(o.route);
        else
            for (const auto& entry : std::filesystem::directory_iterator(o.root / "ROUTES", ec))
                if (entry.is_directory(ec)) routes.insert(core::path_text(entry.path().filename()));
        int failed = 0;
        tools::Together all;
        for (const auto& name : routes) {
            const auto route = core::VirtualPath::parse("ROUTES/" + name);
            std::string error;
            const auto network = route ? simulation::TrackNetwork::load(vfs, *route, &error) : nullptr;
            if (network) (void)simulation::load_retarders(vfs, *route, *network);
            const auto lamps = route ? formats::load_signal_config(vfs, *route) : formats::SignalConfig{};
            const signalling::RouteBuildOptions build{.four_aspects = o.four_aspects}; // turned on to be looked at
            const auto built = network ? line_of(vfs, *route, *network, formats::load_route_database(vfs, *route), {}, build, lamps.ok() ? &lamps : nullptr) : signalling::RouteLineResult{.line = {}, .error = error};
            if (!built.ok()) {
                std::printf("%s: %s\n", name.c_str(), built.error.c_str());
                ++failed;
                continue;
            }
            const auto& in = *built.line->infra;
            if (o.flanks) tools::flanks_report(in, name, o.list);
            if (o.clearance) tools::clearance_report(in, built.line->report, name, o.list);
            if (o.humps) humps_report(in, name);
            if (o.groups) tools::groups_report(in, built.line->binding, name, o.list);
            if (o.humps && o.list && network->retarders())
                for (const auto& p : network->retarders()->points())
                    std::printf("  retarder %u point %u: node %u at %.1f m%s\n", static_cast<unsigned>(p.retarder), static_cast<unsigned>(p.index), p.node, p.offset, p.placed ? "" : " (not on the track)");
            if (o.four_aspects) tools::four_aspects_report(built.line->infra, built.line->report, name, o.list);
            if (!o.together) continue;
            const auto one = tools::together_report(in, name, o.together_out, o.together_against, o.list);
            all.routes += one.routes;
            all.never += one.never;
            all.pairs += one.pairs;
            all.together += one.together;
            all.lost += one.lost;
            all.gained += one.gained;
        }
        if (o.together && routes.size() > 1)
            std::printf("every route: routes %zu (never set %zu), pairs of one station %zu, together %zu; lost %zu, gained %zu\n", all.routes, all.never, all.pairs, all.together, all.lost,
                        all.gained);
        return failed ? 1 : 0;
    }
    if (o.aspects) {
        tools::AspectUse use;
        std::set<std::string> routes;
        std::error_code ec;
        if (o.route != "*") routes.insert(o.route);
        else
            for (const auto& entry : std::filesystem::directory_iterator(o.root / "ROUTES", ec))
                if (entry.is_directory(ec)) routes.insert(core::path_text(entry.path().filename()));
        for (const auto& name : routes) {
            const auto route = core::VirtualPath::parse("ROUTES/" + name);
            std::string error;
            const auto network = route ? simulation::TrackNetwork::load(vfs, *route, &error) : nullptr;
            // The masts' lenses are read with the signals' configuration, as the server does.
            const auto lamps = route ? formats::load_signal_config(vfs, *route) : formats::SignalConfig{};
            const auto built = network ? line_of(vfs, *route, *network, formats::load_route_database(vfs, *route), {}, {}, lamps.ok() ? &lamps : nullptr) : signalling::RouteLineResult{.line = {}, .error = error};
            if (built.ok()) tools::aspects_on_line(*aspects, *built.line->infra, name, o.list, use);
            else std::printf("%s: %s\n", name.c_str(), built.error.c_str());
        }
        tools::print_aspects(*aspects, use);
        return 0;
    }
    if (o.platforms || o.spacing) {
        PlatformTotals all;
        SpacingTotals spacing;
        int failed = 0;
        if (o.route != "*") return o.platforms ? platforms_report(vfs, o.route, all) : spacing_report(vfs, o.route, spacing);
        std::vector<std::string> routes;
        std::error_code ec;
        for (const auto& entry : std::filesystem::directory_iterator(o.root / "ROUTES", ec))
            if (entry.is_directory(ec)) routes.push_back(core::path_text(entry.path().filename()));
        std::sort(routes.begin(), routes.end());
        for (const auto& name : routes) failed += o.platforms ? platforms_report(vfs, name, all) : spacing_report(vfs, name, spacing);
        if (o.spacing) {
            print_spacing_totals("every route: ", spacing);
            return failed ? 1 : 0;
        }
        print_platform_totals(("every route: " + std::to_string(all.routes) + " routes, ").c_str(), all);
        return failed ? 1 : 0;
    }
    if (o.variants) {
        VariantTotals all;
        if (o.route != "*") return variants_report(vfs, o.route, all, o);
        int failed = 0;
        std::vector<std::string> routes;
        std::error_code ec;
        for (const auto& entry : std::filesystem::directory_iterator(o.root / "ROUTES", ec))
            if (entry.is_directory(ec)) routes.push_back(core::path_text(entry.path().filename()));
        std::sort(routes.begin(), routes.end());
        for (const auto& name : routes) failed += variants_report(vfs, name, all, o);
        std::printf("every route: %zu routes, stations with variants %zu, ways that are not the main one %zu, buttons %zu, the most %zu at %s\n", all.routes,
                    all.stations, all.ways, all.buttons, all.most, all.most_at.c_str());
        return failed ? 1 : 0;
    }
    if (o.lamps || o.split || o.idle || o.blocks || o.signals || o.by_hand) {
        const auto report = [&](core::Vfs& files, const std::string& name) {
            if (o.by_hand) return tools::hand_switches_report(files, name, o.list);
            return o.lamps ? lamps_report(files, name, o.list) : o.idle ? idle_report(files, name, o.list) : o.blocks ? blocks_report(files, name, o.list) : o.signals ? signals_report(files, name, o.list) : split_report(files, name);
        };
        if (o.route != "*") return report(vfs, o.route);
        int failed = 0;
        std::error_code ec;
        std::set<std::string> routes;
        for (const auto& entry : std::filesystem::directory_iterator(o.root / "ROUTES", ec))
            if (entry.is_directory(ec)) routes.insert(core::path_text(entry.path().filename()));
        for (const auto& name : routes) failed += report(vfs, name);
        return failed ? 1 : 0;
    }
    if (o.inserts) return inserts_report(vfs, o.route);
    if (o.wire) {
        if (o.route != "*") return wire_report(vfs, o.route, o.list);
        int failed = 0;
        std::vector<std::string> routes;
        std::error_code ec;
        for (const auto& entry : std::filesystem::directory_iterator(o.root / "ROUTES", ec))
            if (entry.is_directory(ec)) routes.push_back(core::path_text(entry.path().filename()));
        std::sort(routes.begin(), routes.end());
        for (const auto& name : routes) failed += wire_report(vfs, name, o.list);
        return failed ? 1 : 0;
    }
    if (o.crossings) {
        if (o.route != "*") return crossings_report(vfs, o.route, o.list);
        int failed = 0;
        std::vector<std::string> routes;
        std::error_code ec;
        for (const auto& entry : std::filesystem::directory_iterator(o.root / "ROUTES", ec))
            if (entry.is_directory(ec)) routes.push_back(core::path_text(entry.path().filename()));
        std::sort(routes.begin(), routes.end());
        for (const auto& name : routes) failed += crossings_report(vfs, name, o.list);
        return failed ? 1 : 0;
    }
    if (o.invitation) {
        InvitationTotals all;
        if (o.route != "*") return invitation_report(vfs, o.route, all, o.list);
        int failed = 0;
        std::vector<std::string> routes;
        std::error_code ec;
        for (const auto& entry : std::filesystem::directory_iterator(o.root / "ROUTES", ec))
            if (entry.is_directory(ec)) routes.push_back(core::path_text(entry.path().filename()));
        std::sort(routes.begin(), routes.end());
        for (const auto& name : routes) failed += invitation_report(vfs, name, all, o.list);
        print_invitation_totals(("every route: " + std::to_string(all.routes) + " routes").c_str(), all);
        return failed ? 1 : 0;
    }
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
    if (!o.journal.empty()) {
        // As the server builds it, or the snapshots are of another line.
        const auto config = formats::load_signal_config(vfs, *route);
        const auto electrification = simulation::Electrification::load(vfs, *route, *network);
        const auto built = line_of(vfs, *route, *network, database, {}, {}, config.ok() ? &config : nullptr, electrification.get());
        if (!built.ok()) {
            std::fprintf(stderr, "the line does not build: %s\n", built.error.c_str());
            return 1;
        }
        return tools::journal_report(core::utf8_path(o.journal), o.cases, built.line->infra.get());
    }
    if (o.diamonds) return diamonds_report(vfs, *route, *network, database, o.flyovers, o.items, o.no_crossings);
    if (o.stretches) return stretches_report(vfs, *route, *network, database);
    const auto t1 = std::chrono::steady_clock::now();
    auto track = signalling::route_track(*network, database);
    const auto corrections = signalling::load_route_corrections(vfs, route->str());
    for (const auto& note : signalling::mark_trap_switches(track, corrections)) std::printf("  corrections: %s\n", note.c_str());
    // The masts' white lenses by the route's sigcfg, as the server's line has them (rules 16).
    if (const auto lamps = formats::load_signal_config(vfs, *route); lamps.ok()) signalling::add_white_lenses(track, network->database(), lamps);
    const auto stations = signalling::derive_stations(track, *network, database);
    for (const auto& note : signalling::find_trap_switches(track, stations, corrections)) std::printf("  corrections: %s\n", note.c_str());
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
    for (const auto& n : stations.notes) std::printf("  stations note: %s\n", n.c_str());

    if (!o.near.empty()) {
        const auto key = signalling::station_key(o.near);
        for (const auto& m : track.marks) {
            if (signalling::station_key(m.text).find(key) == std::string::npos && signalling::station_key(m.station).find(key) == std::string::npos) continue;
            for (const auto& sp : m.spans) {
                const auto p = track.point(sp.piece, (sp.from + sp.to) / 2);
                std::printf("%s «%s» (%s): piece %u (TDB %u, %.0f m long) %.0f..%.0f m, at %.0f %.0f\n",
                            m.kind == signalling::RouteTrack::Mark::Kind::platform ? "platform" : "label", m.text.c_str(), m.station.c_str(), sp.piece,
                            track.pieces[sp.piece].tdb, track.pieces[sp.piece].length, sp.from, sp.to, p[0], p[1]);
                for (std::uint32_t n = 0; n < track.nodes.size(); ++n) {
                    const auto& N = track.nodes[n];
                    const double d = std::hypot(N.x - p[0], N.z - p[1]);
                    if (!N.junction || d > 2000.0) continue;
                    std::printf("  switch node %u at %.0f %.0f (%.0f m): pieces %u %u %u\n", n, N.x, N.z, d, N.pieces[0], N.pieces[1], N.pieces[2]);
                }
                for (const auto& sig : track.signals) {
                    const auto q = track.point(sig.piece, sig.offset);
                    const double d = std::hypot(q[0] - p[0], q[1] - p[1]);
                    if (d > 2000.0 || sig.name.empty()) continue;
                    std::printf("  signal %s (%s) piece %u at %.0f m %s, at %.0f %.0f (%.0f m)\n", sig.name.c_str(), signalling::to_string(sig.function),
                                sig.piece, sig.offset, sig.dir > 0 ? "a->b" : "b->a", q[0], q[1], d);
                }
                for (std::uint32_t pi = 0; pi < track.pieces.size(); ++pi) {
                    const auto& P = track.pieces[pi];
                    const auto a = track.point(pi, 0.0), b = track.point(pi, P.length);
                    if (std::hypot(a[0] - p[0], a[1] - p[1]) > 2000.0 && std::hypot(b[0] - p[0], b[1] - p[1]) > 2000.0) continue;
                    std::printf("  piece %u: nodes %u -> %u, %.0f m\n", pi, P.a, P.b, P.length);
                }
            }
        }
        return 0;
    }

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
        const auto roads = signalling::crossing_roads(signalling::route_crossings(network->database(), assets::level_crossing_objects(vfs, *route, network->database())));
        for (const auto& st : stations.stations) {
            try {
                auto sl = diagram::slice(track, st);
                sl.roads = roads;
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
                std::printf("%-32s %4d x %-3d sw %3zu/%-3zu tr %3zu/%-3zu sig %3zu  cross real %zu kept %zu extra %zu  overlaps %zu bad %zu back %zu  labels %zu/%zu on tracks %zu  empty rows %zu (%.0f m)  mains %zu step %zu > %zu turn %zu  climbs %zu > %zu humps %zu  streets %zu straight %zu > %zu tries %zu  slips %zu better %zu tries %zu turned %zu  roads %zu straight %zu%s  abreast %zu in column %zu > %zu%s%s  %.1f ms%s\n",
                            st.name.c_str(), r.columns, r.rows, r.switches_placed, r.switches, r.tracks_placed, r.tracks, r.signals_placed,
                            r.real_crossings, r.kept_crossings, r.extra_crossings, r.overlaps, r.bad_switches, r.back_switches, r.whole.overlaps, r.whole.labels,
                            r.whole.on_tracks, r.near_gaps.left, r.near_gaps.metres_left, r.main_lines.lines, r.main_lines.steps, r.main_lines.steps_left, r.main_lines.turns,
                            r.climbs.rows, r.climbs.rows_left, r.climbs.humps, r.streets.found, r.streets.before, r.streets.straight, r.streets.tries, r.slips.found, r.slips.better, r.slips.tries, r.slips.turned, r.roads.found, r.roads.straight, r.roads.kept ? " kept" : "",
                            r.abreast.found, r.abreast.before, r.abreast.straight, r.abreast.kept ? " kept" : "",
                            r.low_throats.found > 0 ? ("  low throats " + std::to_string(r.low_throats.found) + " drawn " + std::to_string(r.low_throats.drawn)).c_str() : "", r.milliseconds,
                            good ? "" : "  ERROR");
                if (!o.png_folder.empty()) {
                    std::filesystem::create_directories(core::utf8_path(o.png_folder));
                    const auto pic = tools::draw_layout(built.layout, o.width, o.height, {}, o.caption ? st.name : std::string{});
                    write_png(core::utf8_path(o.png_folder) / core::utf8_path(file_name(st.name) + ".png"), pic);
                    if (!write_file(core::utf8_path(o.png_folder) / core::utf8_path(file_name(st.name) + ".json"), diagram::write_layout(built.layout, &built.source, st.name)))
                        std::fprintf(stderr, "cannot write %s's layout\n", st.name.c_str());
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
    auto sl = diagram::slice(track, *st);
    const auto crossings = signalling::route_crossings(network->database(), assets::level_crossing_objects(vfs, *route, network->database()));
    sl.roads = signalling::crossing_roads(crossings);
    std::printf("%s: %zu nodes, %zu pieces, %zu signals, %zu tracks, %zu parks\n", st->name.c_str(), sl.nodes.size(), sl.edges.size(),
                sl.signals.size(), sl.tracks.size(), sl.parks.size());
    auto options = o.console ? diagram::console_spacing : diagram::BuildOptions{};
    options.explain = true;
    const auto built = diagram::build(sl, edits, options);
    // With the level crossings, as its console has them.
    auto shown = built.layout;
    shown.level_crossings = signalling::crossing_signs(built, shown, crossings);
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
        std::printf("  console %dx%d: unit %.1f px, %.1f px/column; labels %zu, overlapping pairs %zu, over lamps %zu, over a track's line %zu\n",
                    o.width, o.height, count.glyph, count.unit, count.labels, count.overlaps, count.over_lamps, count.on_tracks);
        for (const auto& p : count.pairs) std::printf("    overlap: %s\n", p.c_str());
    }
    if (!o.slice_json.empty() && !write_file(core::utf8_path(o.slice_json), slice_text(sl, built)))
        std::fprintf(stderr, "cannot write %s\n", o.slice_json.c_str());
    if (!o.json.empty()) {
        const std::string comment = st->name + " (" + o.route + "), laid out by openrts-signalling (stage 1a): no hand edits.";
        if (!write_file(core::utf8_path(o.json), diagram::write_layout(shown, &built.source, comment)))
            std::fprintf(stderr, "cannot write %s\n", o.json.c_str());
        else
            std::printf("layout: %s\n", o.json.c_str());
    }
    if (!o.png.empty()) {
        diagram::LiveState state;
        if (o.closed)
            for (const auto& c : shown.level_crossings) state.crossings[c.id] = diagram::CrossingState::closed;
        const auto pic = tools::draw_layout(shown, o.width, o.height, {}, o.caption ? st->name : std::string{}, state);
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

// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A map's signalling file (docs/signalling-file.md): ROUTES/<route>/signalling.json5, of the map or of a mod over it.
// What its author says of the map's signalling beside what openRTS derives of the map by itself: the zones where the
// signals' lights are lit by the interlocking and not by the map's scripts (server/src/signalling_lights.cpp), what is
// coded in the rails there (coding.hpp), and his corrections of what is derived (AuthorEdits; author.hpp puts them into
// the line). The sections that do nothing yet are read and checked and say so in the journal. No file: nothing is other
// than without this program part.
//
//   {
//     format: "openrts.signalling", version: 1,
//     profile: "cis",
//     base: { tdb: "sha1:…", world: "sha1:…", sigcfg: "sha1:…" },
//     zones: [ { name: "Полигон", stations: ["Титаровка", "Ведмидивка"],
//                tracks: ["Титаровка — Ведмидивка:I", "Титаровка — Ведмидивка:II"] } ],
//     signals: { "-4539,14592#10957": { functions: { set: ["shunting"], was: ["exit"] } } },
//     stretches: { "Титаровка — Ведмидивка": { block: { set: "pab", was: "ab3" } } },
//     routes: { "Титаровка:Н-3П": { speed: { set: 25, was: 40 }, flank: { add: [ { switch: "7", at: "plus" } ] } } },
//     stations: { "Титаровка": { tracks: { "3": { coded: { set: true, was: false } } } } },
//     bans: [ { signal: "Титаровка:Н", if: [ { section: "Титаровка:3П" } ], text: "На 3 пути грузят уголь" } ],
//     hidden_doubts: ["-4539,14592#10957:nowhere"],
//   }
//
// The map editor writes the last six; a map's own author needs neither `base` nor `zones` in it.
//
// openRTS's own corrections of the installed maps (route_corrections.hpp, packs/signalling) are another thing: what
// openRTS says of maps it does not own. They lie in GLOBAL/OPENRTS/SIGNALLING and stay as they are.

#include <openrts/signalling/coding.hpp>
#include <openrts/signalling/infrastructure.hpp>

#include <compare>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace openrts::core {
class Vfs;
class VirtualPath;
}

namespace openrts::signalling {

// The files of the map the author had, each as "sha1:" and 40 hex digits.
struct SignallingBase {
    std::string tdb;    // the route's track database
    std::string world;  // the files of its WORLD folder: of the list of their names and hashes
    std::string sigcfg; // sigcfg.dat
    friend bool operator==(const SignallingBase&, const SignallingBase&) = default;
};

// A signal by its object in the world, "<tile x>,<tile z>#<UiD>": the world files, the server and the map editor all find
// it so.
struct SignalKey {
    std::int32_t tile_x = 0, tile_z = 0;
    std::uint32_t uid = 0;
    friend auto operator<=>(const SignalKey&, const SignalKey&) = default;
    [[nodiscard]] std::string text() const;
};
[[nodiscard]] std::optional<SignalKey> parse_signal_key(std::string_view text);

// How trains are kept apart on a stretch: the automatic block by three or four lights, by the cab signal alone (АЛСО),
// the semi-automatic one (ПАБ).
enum class BlockType : std::uint8_t { ab3, ab4, also, pab };
[[nodiscard]] const char* block_word(BlockType type);    // "ab3": as the file has it
[[nodiscard]] const char* function_word(SignalKind kind); // "shunting"

// What the map's author says is other than openRTS derived it, each with the value it stood in for (`was`): where the
// map has changed under it and openRTS derives something else now, it is not put in blindly, it waits for him.
struct AuthorEdits {
    // What a signal is for. Empty: for nothing, it stays out of the interlocking; `was` empty: openRTS found nothing.
    struct Functions {
        std::vector<SignalKind> set, was;
        friend bool operator==(const Functions&, const Functions&) = default;
    };
    struct Block {
        BlockType set = BlockType::ab3;
        std::optional<BlockType> was; // none: not written, or nothing on the map said it
        friend bool operator==(const Block&, const Block&) = default;
    };
    struct OneWay {
        bool set = false;
        std::optional<bool> was;
        friend bool operator==(const OneWay&, const OneWay&) = default;
    };
    struct Stretch {
        std::optional<Block> block;
        std::optional<OneWay> one_way;
        friend bool operator==(const Stretch&, const Stretch&) = default;
    };
    struct Speed {
        int set = 0; // km/h
        std::optional<int> was;
        friend bool operator==(const Speed&, const Speed&) = default;
    };
    struct FlankSwitch {
        std::string sw; // "7", of the route's own station; another's with its name before it: "Титаровка:7"
        bool minus = false;
        friend bool operator==(const FlankSwitch&, const FlankSwitch&) = default;
    };
    struct Route {
        // Its switches ("7+ 9-") where more routes than one lead between its ends: those are told apart by a number
        // (« в2»), and a change of the track may number them anew. Empty: the name is enough.
        std::string way;
        std::optional<OneWay> enabled;
        std::optional<Speed> speed;
        std::vector<FlankSwitch> add, remove;
        [[nodiscard]] bool empty() const noexcept { return !enabled && !speed && add.empty() && remove.empty(); }
        friend bool operator==(const Route&, const Route&) = default;
    };
    struct Track {
        std::optional<OneWay> coded;
        std::optional<std::uint8_t> use; // bits of AuthorRules::Use
        [[nodiscard]] bool empty() const noexcept { return !coded && !use; }
        friend bool operator==(const Track&, const Track&) = default;
    };
    struct When {
        AuthorRules::When::What what = AuthorRules::When::What::occupied;
        std::string object; // "Титаровка:3П", "Титаровка:7", "Титаровка:Н-3П", "Титаровка — Ведмидивка:I"
        std::string way;    // a route's (Route::way)
        bool minus = false; // a switch's
        std::string toward; // a stretch's track: the station
        friend bool operator==(const When&, const When&) = default;
    };
    struct Ban {
        std::string signal; // "Титаровка:Н"; empty: `route` says it
        std::string route, way;
        std::vector<When> when;
        std::string text;
        friend bool operator==(const Ban&, const Ban&) = default;
    };
    // Is it a group signal (group_signals.hpp), whatever openRTS's own file of the route says; `tracks`: these alone of
    // those the rule finds, none named: all of them.
    struct Group {
        bool on = true;
        std::vector<std::string> tracks;
        friend bool operator==(const Group&, const Group&) = default;
    };
    std::map<SignalKey, Functions> signals;
    std::map<SignalKey, Group> groups;        // beside `signals`: either may say nothing of the other's signal
    std::map<std::string, Stretch> stretches; // "Титаровка — Ведмидивка", either end first
    std::map<std::string, Route> routes;      // by the route's key: "Титаровка:Н-3П"
    std::map<std::string, std::map<std::string, Track>> tracks; // by the station's name and the track's number
    std::vector<Ban> bans;
    std::vector<std::string> hidden_doubts;   // the questions he does not care about (author.hpp, Question::key)
    [[nodiscard]] bool empty() const noexcept { return signals.empty() && groups.empty() && stretches.empty() && routes.empty() && tracks.empty() && bans.empty() && hidden_doubts.empty(); }
    friend bool operator==(const AuthorEdits&, const AuthorEdits&) = default;
};

// Of a signal for several things, the one it counts as: a train signal takes shunting moves on as it is. None: nothing.
[[nodiscard]] std::optional<SignalKind> main_function(const std::vector<SignalKind>& functions);

struct SignallingFile {
    struct Zone {
        std::string name;
        std::vector<std::string> stations;
        std::vector<std::string> tracks; // "Титаровка — Ведмидивка:I"
        int line = 0;
        friend bool operator==(const Zone&, const Zone&) = default;
    };
    std::string profile;
    SignallingBase base; // empty: the file does not say
    std::vector<Zone> zones;
    AuthorEdits edits;
    // `coding`: what of the coding table's own answers is another here (CodingSettings).
    struct Coding {
        std::optional<bool> side_tracks, diverging, invitation, semi_automatic;
        friend bool operator==(const Coding&, const Coding&) = default;
    };
    Coding coding;
    std::map<std::string, std::string> esr; // `stations`: their ЕСР codes, by the station's name
    // `aspects`: a table of the map's own beside it (aspect_table.hpp). It is read and checked, and nothing is lit by it.
    std::string aspects;
    // What it has besides: said in the journal (a section with no effect yet, a word not known), in the interface's
    // language.
    std::vector<std::string> notes;
    std::string hash; // of the file's text
};

// The file's text read. None when anything is wrong with it, and `errors` says what, all of it, each with its line.
[[nodiscard]] std::optional<SignallingFile> parse_signalling_file(std::string_view text, std::vector<std::string>& errors);
// The file's text with its author's edits these ones: the rest of it (the zones, the sections of later, the comments) as
// it was. `text` empty: a new file. None when `text` is not such a file.
[[nodiscard]] std::optional<std::string> write_author_edits(std::string_view text, const AuthorEdits& edits);
// Where route folder `route` ("ROUTES/Kuban_RTS") has it.
[[nodiscard]] std::string signalling_file_path(std::string_view route);
// Route `route`'s file; none without one, or with a wrong one (`errors`).
[[nodiscard]] std::optional<SignallingFile> load_signalling_file(const core::Vfs& vfs, const core::VirtualPath& route, std::vector<std::string>& errors);

// What is wrong with an aspect table of a map's own, or how far it is from openRTS's: a line each.
[[nodiscard]] std::vector<std::string> aspect_notes(std::string_view table);
// Are the side tracks coded: by the file, and where it does not say (or there is none, null) by openRTS's own table of codes.
[[nodiscard]] bool side_tracks_coded(const SignallingFile* file);

// The installed map's own.
[[nodiscard]] SignallingBase signalling_base(const core::Vfs& vfs, const core::VirtualPath& route);
// What of the map is not what the file was made for, a line each: it is said and nothing more, as the zones are named by
// stations and tracks.
[[nodiscard]] std::vector<std::string> base_differences(const SignallingBase& file, const SignallingBase& map);

// A zone on the line: its stations, its tracks of stretches, their signals.
struct SignallingZone {
    std::string name;
    std::vector<StationId> stations;
    std::vector<std::pair<StretchId, std::uint8_t>> tracks;
    std::vector<SignalId> signals; // in the line's order
};
// A station whole, or one track of a stretch. A zone that names anything this map has not is left out, and `notes`
// says what: a zone cut short would have other borders than its author meant.
[[nodiscard]] std::vector<SignallingZone> resolve_zones(const SignallingFile& file, const Infrastructure& in, std::vector<std::string>& notes);
// What is coded by the file, the rest as `settings` has it. A station or a track this map has not is said in `notes`; an
// edit the map has changed under is left out (author_rules.hpp tells of it).
[[nodiscard]] CodingSettings coding_settings(const SignallingFile& file, const Infrastructure& in, CodingSettings settings, std::vector<std::string>& notes);

} // namespace openrts::signalling

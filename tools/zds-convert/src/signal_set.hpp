// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The signals of a converted route, either way:
// - ZDS's own signal models (the objects.ref records svetofor*.dat names,
//   else the type's default), lit as their configs say (<record>.ini beside
//   the model or in data/global/signals: lenses, the aspects' lenses, the
//   flag's variants, an offset), with a sigcfg.dat and sigscr.dat of the
//   converter's own: a type a record and flag, every one a Russian
//   automatic block signal (red, yellow before a red, green);
// - else an installed RTS route's signal set (Kuban_RTS's) copied in, a
//   mast by the signal's kind: block (pre-entry with the striped plate),
//   home, exit (on semi-automatic block two lights), route, distant,
//   shunting.
// The aspects give the cab signal's codes and the КЛУБ's (SIGASP: К, КЖ,
// Ж, З). Either way a signal's liter stands on its mast as plates (Static
// objects of the converter's own shapes, a character a plate, drawn with an
// installed RTS route's liters.ace), as ZDS draws its config's plate=.

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <openrts/formats/zds_route.hpp>

namespace openrts::zds {

// Where a liter's plates stand (ZDS's config: plate=X Y Z StepX StepY
// StepZ): the first character's at (x, y, z) from the signal's origin in
// ZDS's axes (x right, y along the way its trains run, z up), each next one
// a step on. As ZDS's plate.dmd the plate spans x - 0.05 .. x + 0.197 and
// z - 0.059 .. z + 0.259, its face at y looking back (-y).
struct SignalPlate {
    double x{}, y{}, z{}, step_x{}, step_y{}, step_z{};
};

// A sign of an RTS route's picture on a mast (the pre-entry signal's three
// stripes): a plate `width` wide centred on x, from z down `height`, its face
// at y - 0.002 looking back (ZDS's axes as SignalPlate's) showing `uv` of
// `image` (u0 v0 u1 v1), its back `back_uv`. The image is the set's (its
// masts' texture).
struct SignalSign {
    std::string image;
    std::array<double, 4> uv{}, back_uv{};
    double x{}, y{}, z{}, width{}, height{};
};

// A signal as placed: its shape, the sub-objects shown, the heads (a
// SignalUnit each: the sub-object and its sigcfg type), where it stands.
struct SignalStyle {
    std::string shape;             // x.s
    std::uint32_t sub_objects{};   // SignalSubObj
    std::vector<std::pair<std::uint32_t, std::string>> heads;
    double side{};                 // m to the right of the track
    // The config's offset (ZDS: X right, Y along the way its trains run, Z
    // up; the turn in radians, clockwise).
    double offset_x{}, offset_y{}, offset_z{}, turn{};
    // The shape's origin above where it stands (also at ZDS's model of
    // it): RTS's masts begin some 1.5 m above their origin (Kuban_RTS sets
    // them that much below its track), ZDS's at theirs.
    double lift{};
    std::optional<SignalPlate> plate; // its liter's plates; none: no plates
    std::optional<SignalSign> sign;   // a sign on its mast (pre-entry stripes)
};

// A liter's plates as written: their place on the mast, the liter.
struct LiterPlate {
    SignalPlate plate;
    std::string liter;
};

struct SignalSet {
    std::filesystem::path from; // an RTS route's set (Kuban_RTS), when that
    // By ZDS's kind of signal (an RTS route's set): "main" (block),
    // "pre_entry", "entry", "entry_diverging", "exit", "exit_pab", "route",
    // "route_diverging", "distant", "shunting"; a kind it lacks is drawn as
    // "main" (shunting: not at all).
    std::map<std::string, SignalStyle> styles;
    // The exits whose next signal on their track is a distant signal of the
    // semi-automatic block (pabline) or whose model column names a PAB one
    // (an RTS route's set: its two-light exit).
    std::set<const formats::ZdsSignal*> pab_exits;
    // ZDS's own: by "<record>|<flag>"; the files written into the route.
    std::map<std::string, SignalStyle> zds_styles;
    std::set<std::string> records; // the records it has (a shape and a config each)
    // Its signals of a route over a crossover: their kind of two yellows
    // (signal_set.cpp's diverging_signals), by the route's own signals.
    std::set<const formats::ZdsSignal*> diverging;
    // The scenery's signal models (the records, lower case) lit closed:
    // their type (an INFO head on no track).
    std::map<std::string, std::string> closed_types;
    // Their liters' plates (ZDS's: the records' configs), by record.
    std::map<std::string, SignalPlate> record_plates;
    std::filesystem::path light_texture; // copied into TEXTURES
    // The plates' characters: an installed RTS route's liters.ace (empty:
    // no plates); `full_liters` when it is the one whose every cell is
    // known (else only the cells all of RTS's liters.ace share).
    std::filesystem::path liter_image;
    bool full_liters = false;
    std::string sigcfg, sigscr;
    std::string error;
    [[nodiscard]] bool ok() const noexcept { return error.empty(); }
    [[nodiscard]] bool zds() const noexcept { return !zds_styles.empty(); }
    // The style of a svetofor*.dat signal; nullptr: none.
    [[nodiscard]] const SignalStyle* style_of(const formats::ZdsSignal& signal) const;
};

// The objects.ref record ZDS draws a svetofor signal with: its model column
// when that names one of `records` (lower case), else the type's: ab_line
// signal_line (signal_pred for the liters 1 and 2: the distant signal),
// ab_entr signal_enter, ab_exit and ab_rout signal_exit (ZDS's docs,
// routes/signals); pabline as ab_line. Lower case.
[[nodiscard]] std::string signal_record(const formats::ZdsSignal& signal, const std::set<std::string>& records);
// The records the route's signals may be drawn with (their model columns
// and the defaults), for the scenery to convert.
[[nodiscard]] std::set<std::string> signal_records(const formats::ZdsRoute& route);

// ZDS's own signals: `shapes` and `configs` by record (the scenery's
// type_shapes / type_configs). A signal whose record has no shape or no
// config is drawn with its type's default; none: left out (notes). The
// lights' glow: `light_texture` (an RTS route's T_SignalLight.ace, copied
// in), else GLOBAL's siglight.ace (a lens's size).
[[nodiscard]] SignalSet zds_signal_set(const formats::ZdsRoute& route, const std::map<std::string, std::string>& shapes,
                                       const std::map<std::string, std::filesystem::path>& configs, const std::filesystem::path& light_texture,
                                       std::vector<std::string>& notes);
// An installed RTS route's T_SignalLight.ace (its TEXTURES); empty: none.
[[nodiscard]] std::filesystem::path signal_light_texture(const std::filesystem::path& rts_route);

// The set of `rts_route` (an installed RTS route folder with sigcfg.dat and
// sigscr.dat) when it has the types and shapes the converter uses (those of
// Kuban_RTS: the block and shunting signals at least, the other kinds when
// it has them); else its error says what it lacks. With `route`, its
// signals sorted (classify_signals).
[[nodiscard]] SignalSet signal_set(const std::filesystem::path& rts_route, const formats::ZdsRoute* route = nullptr);
// The route's signals over a crossover (diverging) and its exits to the
// semi-automatic block (pab_exits), for an RTS route's set.
void classify_signals(SignalSet& set, const formats::ZdsRoute& route);

// The cells of liters.ace a liter's plates show, a character each (8
// columns, 6 rows: row * 8 + column): Cyrillic capitals and digits, Roman
// numerals (I, II, III, IV, V, VI of Latin I and V, or Ukrainian І) a plate
// each, Latin look-alikes as the Cyrillic; a character with no cell a blank
// plate. `full`: the layout of RTS's own liters.ace (А, Г, О, the dash
// too), else the cells every route's copy shares.
[[nodiscard]] std::vector<int> liter_cells(const std::string& liter, bool full);
constexpr int blank_liter_cell = 47;
// An installed RTS route's liters.ace among `rts_routes` (ROUTES) into
// `set` (liter_image, full_liters): the one of RTS's own layout first.
void find_liter_image(SignalSet& set, const std::filesystem::path& rts_routes);
// The shape (x.s) of a liter's plates.
[[nodiscard]] std::string liter_plate_shape(const SignalPlate& plate, const std::string& liter, bool full);
// The shape (x.s) of a sign on a mast.
[[nodiscard]] std::string signal_sign_shape(const SignalSign& sign);
// The signs' shapes (`signs` by shape, write_route's) into the route's
// SHAPES (their images are the set's, copied with it); the shapes written.
std::size_t write_signal_signs(const std::map<std::string, SignalSign>& signs, const std::filesystem::path& route_folder,
                               std::vector<std::string>& notes);
// The plates' shapes (`plates` by shape, write_route's) into the route's
// SHAPES and liters.ace into its TEXTURES; the shapes written.
std::size_t write_liter_plates(const SignalSet& set, const std::map<std::string, LiterPlate>& plates, const std::filesystem::path& route_folder,
                               std::vector<std::string>& notes);

// The route among `rts_root`'s ROUTES the converter takes its signals from
// when ZDS's own cannot be made (no scenery): Kuban_RTS, else the first
// with the set; empty: none.
[[nodiscard]] std::filesystem::path default_signal_route(const std::filesystem::path& rts_root);

// The set into `route_folder`: ZDS's sigcfg.dat and sigscr.dat written;
// an RTS route's copied with its shapes (.s, .sd), their images and the
// lights' textures.
bool copy_signal_set(const SignalSet& set, const std::filesystem::path& route_folder, std::vector<std::string>& notes);

} // namespace openrts::zds

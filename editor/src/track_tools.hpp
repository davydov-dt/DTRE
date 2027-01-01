// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The map editor's track laying (docs/editor.md stage 4, parts 2-4): the
// Track tool's window (tsection.dat's pieces, the magnet's and drawing's
// settings, the section generator's formulas, a chosen alignment's or
// stretch's line of several tracks), a piece laid, an alignment drawn and a
// stretch by formulas laid in the Edit picture with the magnet, their
// joints made, a line made, changed and split, and the MCP tools on the
// track, and the Problems window (track_issues.hpp). The track's objects
// are the World's track scene's (Scenes/track.scene.json5), their steps on
// its undo. The host (host.cpp) runs it.

#include <openrts/core/json5.hpp>
#include <openrts/editor/host.hpp>
#include <openrts/editor/world.hpp>
#include <openrts/formats/track_sections.hpp>
#include <openrts/mcp/endpoint.hpp>
#include <openrts/track/bundle.hpp>
#include <openrts/track/drawing.hpp>
#include <openrts/track/formula.hpp>
#include <openrts/track/magnet.hpp>
#include <openrts/track/network.hpp>
#include <openrts/track/piece.hpp>
#include <openrts/track/turnout.hpp>

#include "track_built.hpp"
#include "track_issues.hpp"
#include "track_map_window.hpp"

#include <imgui.h>

#include <cstdint>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include <glm/vec3.hpp>

namespace openrts::editor {

// What the host tells it each frame.
struct TrackFrame {
    const FrameState* frame = nullptr;
    const Bridge* bridge = nullptr;
    const project::Project* project = nullptr;
    World* world = nullptr;
    Tab tab = Tab::edit;
    Tool tool = Tool::select;
    // The project's track limits set and project.json5 written (the
    // Problems window's); false with the error.
    std::function<bool(const project::TrackLimits&, std::string&)> set_track_limits;
    // The ground's height at a route point, metres (a drawn track's profile).
    std::function<std::optional<double>(double x, double z)> ground_height;
    // The installation and the built route (the build's check reads
    // GLOBAL's tsection.dat there).
    std::filesystem::path installation, output;
    // A platform of the track built, or what is built of it changed: the
    // Fill window's "Platform" with it.
    std::function<void(const ObjectKey&)> build_platform;
};

enum class TrackMode : std::uint8_t {
    piece,     // a library piece laid
    alignment, // track drawn through points
    formula,   // a stretch by formulas (the section generator)
};

// A library piece (track/library.hpp): a tsection.dat TrackShape, or an
// own piece's file in the project's Content.
struct TrackLibraryPiece {
    // Its TrackShape's number; an own piece's is own_piece_base and up (the
    // list's, never written into a scene: the scene names its file).
    std::uint32_t shape = 0;
    std::string file; // its model (the shape's file name; an own piece's, may be empty)
    std::string path; // an own piece's file in Content ('/'); empty: a shape
    std::string name; // the list's: the shape's file, the own piece's name and file
    std::shared_ptr<const track::TrackPieceDefinition> piece;
    [[nodiscard]] bool own() const noexcept { return !path.empty(); }
};
inline constexpr std::uint32_t own_piece_base = 0x80000000u;

// What laying or drawing made.
struct TrackLaid {
    std::optional<ObjectKey> object;
    std::vector<ObjectKey> more; // the others made with it
    std::size_t joints = 0; // the joints made with the track there
    std::vector<track::AlignmentIssue> issues;
    std::optional<track::DrawnAlignment::AlongGround> along_ground; // a drawn one's profile
    std::vector<track::FormulaError> formula_errors;
    std::string error;
};

class TrackTools {
public:
    TrackTools();
    ~TrackTools();
    TrackTools(const TrackTools&) = delete;
    TrackTools& operator=(const TrackTools&) = delete;

    // Before the windows: the route's pieces read again when another
    // project or route shows; a drawing dropped when the tool changes.
    void update(const TrackFrame& frame);
    // In the Edit panel after the picture: laying and drawing (the Track tool).
    void draw_in_picture(ImVec2 pos, ImVec2 size, bool hovered);
    // The Track window (shown with the tool, or opened), and the Problems
    // window when open. `ground_ui`: its part "The ground to the track"
    // (track_ground_tools.hpp).
    void draw_window();
    std::function<void()> ground_ui;
    // The chosen track's parts (track_parts.hpp): its section, when there is something to show.
    std::function<void()> parts_ui;
    void open_window() { window_open_ = true; }
    void open_problems() { problems_.open_window(); }
    void open_track_map() { map_window_.open_window(); }
    [[nodiscard]] TrackMapWindow& track_map() noexcept { return map_window_; }
    [[nodiscard]] TrackIssues& problems() noexcept { return problems_; }
    // The track built as the build would (the Track objects' signal check).
    [[nodiscard]] TrackBuilt& built() noexcept { return built_; }
    // [ and ]: a free piece turned; Backspace: the last point taken back;
    // Enter: the drawing finished (`picture`: the Edit picture has the keys).
    void shortcuts(bool picture);
    // Ctrl+Z: the drawing's last point taken back; `again` (Ctrl+Y): put
    // again. True: a drawing is under way, the key is its own.
    bool line_key(bool again);
    // Esc: a drawing dropped (true: it took the key).
    bool escape();
    [[nodiscard]] bool has_mouse() const noexcept { return has_mouse_; }
    // For the status bar ("" nothing to say).
    [[nodiscard]] std::string status() const;
    // The window's next row, under its modes' buttons (the aids:
    // track_aids.hpp); true while one of them is on: its fields then stand
    // in place of the mode's.
    std::function<bool()> more_ui;
    std::function<void()> put_aid_down;

    // The settings kept between runs (the editor's settings file).
    [[nodiscard]] core::json5::Value settings_json() const;
    void load_settings(const core::json5::Value& value);

    // The MCP tools on the track (docs/editor.md, "MCP").
    void add_tools(mcp::Endpoint& endpoint);

    // The work itself (the picture, MCP, the tests).
    // The pieces: tsection.dat's TrackShapes (the route's VFS; given: the tests').
    [[nodiscard]] const std::vector<TrackLibraryPiece>& library();
    void set_sections(std::shared_ptr<const formats::TrackSectionLibrary> sections);
    [[nodiscard]] const TrackLibraryPiece* library_piece(std::uint32_t shape);
    // An own piece by its file (piece_key's folding).
    [[nodiscard]] const TrackLibraryPiece* own_piece(const std::string& path);
    // The library read again (own pieces' files changed).
    void reload_library();
    // The chosen shape saved as an own piece's file in Content/Track
    // (track/library.hpp), then read and chosen; false with `error`.
    bool save_as_own_piece(std::uint32_t shape, std::string& error, std::string* path = nullptr);
    // A turnout by its parameters (track/turnout.hpp, docs/editor.md stage 5,
    // part 5) saved as an own piece in Content/Track (`path` empty: a new
    // file; else that own piece, made by parameters, written again: the
    // pieces laid with it follow), read and chosen to lay; false with `error`.
    bool save_turnout(const track::TurnoutParameters& parameters, const std::string& path, std::string& error, std::string* saved = nullptr);
    // An own piece's parameters when it was made by them (its file read).
    [[nodiscard]] std::optional<track::TurnoutParameters> turnout_of(const std::string& path);
    // The track scene's connectors (made again when the world changes) and
    // the free ones as the magnet's targets.
    [[nodiscard]] const std::vector<track::NetworkConnector>& connectors();
    [[nodiscard]] std::vector<track::MagnetTarget> free_targets();
    // A piece laid (one step of the undo, `name`): made in the track scene,
    // joined to the free connectors its own meet.
    // `mirrored`: laid as its mirror image (TrackPiece::mirrored).
    TrackLaid lay_piece(const TrackLibraryPiece& piece, const track::PiecePlacement& at, const std::string& name, bool mirrored = false);
    // A library piece's definition as laid: its mirror image when `mirrored`.
    [[nodiscard]] std::shared_ptr<const track::TrackPieceDefinition> laid_piece(const TrackLibraryPiece& piece, bool mirrored);
    // An alignment drawn through route points (the route's metres: x east,
    // y up, z north of tile 0, 0's centre), from a connector and/or to one
    // (one step): joined to them.
    TrackLaid draw_alignment(const std::optional<track::MagnetTarget>& from, std::span<const glm::dvec3> points,
                             const std::optional<track::MagnetTarget>& to, const std::string& name);
    // A stretch by formulas laid (one step): from a connector (along it; an
    // empty grade formula going on at its grade) or at a route place along
    // `heading` (radians); its end joined to a free connector it meets.
    // Mistakes: nothing laid, they in formula_errors.
    TrackLaid lay_formula(track::FormulaText text, const std::optional<track::MagnetTarget>& from, const glm::dvec3& at, double heading,
                          const std::string& name);
    // A formula object's fields set (one step). With mistakes nothing
    // changes (its last good shape stays): they are answered.
    std::vector<track::FormulaError> edit_formula(const ObjectKey& key, const track::FormulaText& text, const std::string& name);
    // A formula object made an alignment, its joints kept (one step): ""
    // or why not (English); `deviation` the largest from its line, m.
    std::string formula_into_alignment(const ObjectKey& key, const std::string& name, double* deviation = nullptr);
    // A line of several tracks (part 4) along an alignment's or a
    // formula's object: made, or its fields set (one step; its joints kept,
    // `fields`' ignored). A new line's axis's own joints go on with its axis
    // track's ends (axis track n), or are made free (axis the middle); its
    // tracks' free ends joined to free connectors they meet. "" or why not
    // (English).
    std::string set_bundle(const ObjectKey& key, const track::BundleFields& fields, const std::string& name);
    // The line taken off, its axis left (one step).
    std::string remove_bundle(const ObjectKey& key, const std::string& name);
    // Split into an alignment per run and a piece per crossover (one step;
    // the line's object goes), its joints carried over. `made`: the new
    // objects; `deviation`: the runs' samples' farthest from them (m).
    std::string split_bundle(const ObjectKey& key, const std::string& name, std::vector<ObjectKey>* made = nullptr,
                             double* deviation = nullptr);
    // The library's crossovers (crossover_geometry finds them), then its
    // turnouts (a crossover of two: turnout_geometry).
    [[nodiscard]] const std::vector<const TrackLibraryPiece*>& crossover_pieces();

    TrackMode mode = TrackMode::piece;
    track::MagnetSettings magnet;
    track::DrawSettings drawing;
    bool along_ground = true;          // a drawn track's profile along the ground (else straight between its ends)
    double grid = 0.0;                 // m: drawn points on a grid of this step (0: none)
    double heading = 0.0;              // radians: a free piece's (and a free formula's)
    std::optional<std::uint32_t> chosen_shape;
    bool lay_mirrored = false; // pieces laid as their mirror images
    // The section generator's: the formulas in the window (a chosen formula
    // object's, else the next one's), the presets' numbers.
    track::FormulaText formula;
    track::PresetSettings preset;
    track::FormulaPreset preset_choice = track::FormulaPreset::whole_curve;
    // The turnout by parameters in the window.
    track::TurnoutParameters turnout;
    // A new line's: its tracks, its axis, its gap.
    std::uint32_t line_tracks = 2;
    track::BundleAxis line_axis = track::BundleAxis::middle;
    double line_gap = track::bundle_default_gap;

private:
    TrackFrame frame_;
    std::string attached_; // the project's root and the route
    const void* attached_route_ = nullptr;
    std::shared_ptr<const formats::TrackSectionLibrary> sections_;
    bool sections_given_ = false;
    std::vector<TrackLibraryPiece> library_;
    std::map<std::uint32_t, std::size_t> by_shape_;
    std::map<std::string, std::size_t> by_path_;  // own pieces by piece_key
    track::PieceSource source_;                   // piece_source(), made once
    std::vector<std::string> library_errors_;     // own pieces' files not read
    std::vector<track::NetworkConnector> connectors_;
    std::uint64_t connectors_revision_ = ~0ull;
    bool window_open_ = false;
    bool aid_on_ = false; // more_ui's, last frame
    bool has_mouse_ = false;
    Tool last_tool_ = Tool::select;
    std::string filter_;
    std::string library_note_; // what "Save as an own piece" did
    std::string turnout_note_; // what saving a turnout by parameters did
    bool turnout_open_ = false; // its section opened next frame
    // turnout_of's last file read.
    std::string turnout_read_path_;
    std::optional<track::TurnoutParameters> turnout_read_;
    std::string last_result_;

    // The drawing under way: from a connector (or its first point), its
    // points. With another tool it waits.
    bool drawing_ = false;
    std::optional<track::MagnetTarget> from_;
    std::vector<glm::dvec3> points_;
    std::vector<std::pair<std::optional<track::MagnetTarget>, std::vector<glm::dvec3>>> taken_; // as it was before each point taken back
    // The connector it starts from as it is now: moved with its track, or no
    // more free, then its place is the first point.
    void follow_from(std::span<const track::MagnetTarget> targets);
    // The cursor's place (route metres) and the target the magnet has there.
    std::optional<glm::dvec3> cursor_;
    std::string preview_line_;

    // A chosen formula object edited in the window: written as typed while
    // it has no mistakes, one step till its fields are let go.
    std::optional<ObjectKey> formula_object_;
    std::uint64_t formula_revision_ = ~0ull;
    bool live_step_ = false;
    bool formula_active_ = false;
    // The formulas worked out in the background (the window does not stop
    // for a slow one): the job, and the last shape that came, shown till
    // the next; `formula_pending_`: the chosen one's fields typed, their
    // shape not come yet (written to it when it comes without mistakes).
    std::future<std::shared_ptr<const track::FormulaShape>> formula_job_;
    std::shared_ptr<const track::FormulaShape> formula_shown_;
    bool formula_pending_ = false;

    // A chosen line edited in the window: its fields as typed, written as
    // they change, one step till they are let go (as the formulas').
    std::optional<ObjectKey> bundle_object_;
    track::BundleFields bundle_edit_;
    std::uint64_t bundle_revision_ = ~0ull;
    bool bundle_step_ = false;
    bool bundle_active_ = false;
    std::vector<const TrackLibraryPiece*> crossovers_;
    bool crossovers_listed_ = false;
    std::string crossover_filter_;
    // The World's piece source holds it weakly (it may outlive this).
    std::shared_ptr<TrackTools*> self_;
    TrackIssues problems_;
    // The track built as the build would (the Problems' notes, the map's
    // network), and the Track map.
    TrackBuilt built_;
    TrackMapWindow map_window_;

    void attach();
    void load_library();
    [[nodiscard]] track::PieceSource piece_source();
    std::size_t join_free(const ObjectKey& key, std::span<const std::uint32_t> skip = {});
    // `drawing`, with the ground when the profile goes along it.
    [[nodiscard]] track::DrawSettings draw_settings() const;
    void finish_drawing(const std::optional<track::MagnetTarget>& to);
    void cancel_drawing();
    void piece_in_picture(ImVec2 pos, ImVec2 size, bool hovered, double metres_per_pixel);
    void alignment_in_picture(ImVec2 pos, ImVec2 size, bool hovered, double metres_per_pixel);
    void formula_in_picture(ImVec2 pos, ImVec2 size, bool hovered, double metres_per_pixel);
    void formula_ui();
    // The shape of `text`: made already (fresh), else the last one that came
    // (or nullptr) while it is worked out in the background.
    std::shared_ptr<const track::FormulaShape> formula_now(const track::FormulaText& text, bool& fresh);
    void write_formula_live();
    void end_formula_step();
    void bundle_ui();
    // The fields into the line (made if none; the step open, it touched).
    void apply_bundle(const ObjectKey& key, const track::BundleFields& fields);
    void write_bundle_live();
    void end_bundle_step();
    // An empty grade formula going on at its joined neighbours' grades.
    void grades_from_neighbours(scene::Object& object);
    [[nodiscard]] std::optional<ImVec2> on_screen(const glm::dvec3& route, ImVec2 pos, ImVec2 size) const;
    void library_ui();
    void drawing_ui();
    // What is set once: folded under "More".
    void more_settings_ui();
    void turnout_ui();
    void add_turnout_tools(mcp::Endpoint& endpoint);
};

} // namespace openrts::editor

// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The map editor's objects on the track (docs/editor.md stage 5, parts
// 2-3): the Track objects tool (U) and its window. A click on the track
// places a signal, a speed post or a kilometre post generator (the
// window's choice); speed posts and the generator: track_speed_posts.cpp;
// a train path: train_path_tools.hpp; a contact line: catenary_tools.hpp.
// A signal of the route's
// sigcfg.dat placed on the track under the cursor, a chosen one dragged
// along the track, Tab: to the other side, F: turned round; its heads'
// ways (the switch's track each is for: its TrSignalDirs link, worked out
// by the build); "Check the signals": the game's signals made from the
// track as the build would build it, the heads not on the track and the
// types not known listed; the MCP tools on them. The objects are the track
// scene's (track/items.hpp, track/attach.hpp), their steps on its undo;
// the World keeps them on their track when it is edited.

#include "track_tools.hpp"
#include "train_path_tools.hpp"
#include "catenary_tools.hpp"

#include <openrts/formats/signal_config.hpp>
#include <openrts/project/signal_units.hpp>
#include <openrts/track/attach.hpp>
#include <openrts/track/chainage.hpp>
#include <openrts/track/items.hpp>

#include <imgui.h>

#include <array>
#include <cstdint>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <vector>

#include <glm/vec3.hpp>

namespace openrts::editor {

// A new signal's place on the track: the track's place, the way its
// trains run (`reversed`: against the path), its side of them and how far.
struct SignalPlacing {
    track::TrackPlaceFound at;
    bool reversed = false;
    track::TrackSide side = track::TrackSide::right;
    double sideways = 2.5;
};

// What a click on the track places.
enum class TrackPlacing : std::uint8_t { signal, speed_post, chainage, platform, siding, level_crossing, train_path, catenary };

// A signal's letters as its mark shows them: "Ч1", a mast's with heads for
// both ways "Ч1 / М2"; "" none. `original`: the project's own .rtsdb (may
// be null).
[[nodiscard]] std::string signal_letters(const track::TrackSignal& signal, const project::RouteSignalUnits* original);
// The name after `last` in a row of signals: its number on by as much as
// from `before`, the one named before it (same letters, 1 or 2 apart), else
// by 2 for М and a number alone, by 1 for the rest. "" without a number.
[[nodiscard]] std::string next_signal_name(const std::string& last, const std::string& before);

// A platform or siding: its name, a platform's station, least wait and
// passengers, its length from its first end the way it faces.
struct SpanSpec {
    bool siding = false;
    std::string name;
    std::string station;
    double length = 200.0;
    std::uint32_t min_wait = 180;
    std::uint32_t passengers = 20;
};

// A level crossing model of the track scene's: a new crossing copies its
// timing from one of them (`sample`).
struct CrossingTemplate {
    std::string model;
    std::size_t count = 0;
    scene::ObjectId sample = 0;
};

// A speed post: what it says and the tracks it is for.
struct SpeedPostSpec {
    track::SpeedPostKind kind = track::SpeedPostKind::limit;
    float speed = 60.0f;          // km/h (mph: mph)
    float number = 0.0f;          // a kilometre post's
    bool mph = false;
    std::uint32_t trains = 0x80u; // 0x20 passenger, 0x40 freight, 0x80 both
    double abreast = 0.0;         // m: the tracks this near get an item too (0: its own alone)
    // A kilometre post's two sides: its trains see its number, the others
    // the next (the kilometre that ends on each side).
    bool two_sided = true;
};

// A speed post model of the track scene's: a new post copies its plates
// and digits from one of them (`sample`).
struct SpeedPostTemplate {
    std::string model;
    std::size_t count = 0;
    std::array<std::size_t, 4> kinds{}; // by SpeedPostKind
    scene::ObjectId sample = 0;
};

// What "Check the signals" found.
struct SignalCheck {
    bool done = false;
    std::string error;
    std::size_t objects = 0, heads = 0, placed = 0, unplaced = 0, unknown_types = 0, without_script = 0;
    std::size_t from_scene = 0, from_tiles = 0; // the signals: the track scene's, the tiles'
    struct Problem {
        std::optional<scene::ObjectId> object; // the track scene's (none: a tile's)
        std::int32_t tile_x = 0, tile_z = 0;
        std::uint32_t uid = 0;
        std::string name;
        std::uint32_t sub_object = 0, item = 0;
        std::string type;
        bool unplaced = false, unknown_type = false, no_script = false;
    };
    std::vector<Problem> problems;
    std::vector<std::string> messages; // the signals' own (the first ones)
    double took_ms = 0.0;
};

class TrackObjectTools {
public:
    explicit TrackObjectTools(TrackTools& track);
    ~TrackObjectTools();
    TrackObjectTools(const TrackObjectTools&) = delete;
    TrackObjectTools& operator=(const TrackObjectTools&) = delete;

    void update(const TrackFrame& frame);
    // In the Edit panel after the picture (the Track objects tool).
    void draw_in_picture(ImVec2 pos, ImVec2 size, bool hovered);
    // The Track objects window (shown with the tool, or opened).
    void draw_window();
    void open_window() { window_open_ = true; }
    // Tab and F over the picture (`picture`: it has the keys): true when F
    // was taken (a chosen object on the track turned round).
    bool shortcuts(bool picture);
    // Esc: a drag or a way's choice dropped (true: it took the key).
    bool escape();
    [[nodiscard]] bool has_mouse() const noexcept { return has_mouse_; }
    [[nodiscard]] std::string status() const;

    [[nodiscard]] core::json5::Value settings_json() const;
    void load_settings(const core::json5::Value& value);
    void add_tools(mcp::Endpoint& endpoint);

    // The work itself (the picture, MCP, the tests).
    // The route's sigcfg.dat (read once a route; given: the tests').
    [[nodiscard]] std::shared_ptr<const formats::SignalConfig> signal_config();
    void set_signal_config(std::shared_ptr<const formats::SignalConfig> config);
    // The track's place nearest a route point (x east, z north of tile 0,
    // 0's centre) within `reach` metres.
    [[nodiscard]] std::optional<track::TrackPlaceFound> track_place(const glm::dvec3& point, double reach);
    // How a signal goes at a route point: on the nearest track's place, on
    // the point's side of it, facing the trains for which that side is
    // `stand` (right: they see it on their right).
    // `only`: on that track object alone (between tracks side by side the
    // nearest is not always the one meant).
    [[nodiscard]] std::optional<SignalPlacing> placing_at(const glm::dvec3& point, double reach, scene::ObjectId only = 0);
    // A signal of the sigcfg shape placed (one step): its model the shape's
    // file, its sub-objects shown those not optional and the optional ones
    // on by default, a head each SIGNAL_HEAD of them (its type the shape's,
    // its item the build's); `letter`, its name in the route database. The
    // key, or none with `error`.
    std::optional<ObjectKey> place_signal(const std::string& shape_file, const SignalPlacing& placing, const std::string& name, std::string& error,
                                          const std::string& letter = {});
    // What RTS keeps of a signal (track_signal_values.cpp). Each change is
    // one step for all the signals given; "" done, else why not.
    // The signals chosen, the active one last (none when it is no signal).
    [[nodiscard]] std::vector<ObjectKey> chosen_signals() const;
    // Its name, flags and default aspect (`back`: of its heads for the trains
    // the other way), whole: as the scene or the project's .rtsdb has them.
    [[nodiscard]] track::SignalUnit signal_unit(const ObjectKey& key, bool back);
    // `edit` changes them; what it left as it was stays untold.
    std::string edit_signal_units(std::span<const ObjectKey> keys, bool back, const std::function<void(track::SignalUnit&)>& edit, const std::string& name);
    std::string set_signal_name(const ObjectKey& key, bool back, const std::string& text);
    // Another shape of sigcfg.dat in its place: the parts it shows by
    // default (a footing both have as it was), the heads both have with
    // their items, places and ways, their types the shape's.
    std::string set_signal_shape(std::span<const ObjectKey> keys, const std::string& shape_file, const std::string& name);
    std::string set_head_type(std::span<const ObjectKey> keys, std::uint32_t sub_object, const std::string& type, const std::string& name);
    // Any of its fields: `edit` calls `begin` before the first change (not
    // at all: nothing to change).
    using SignalEdit = std::function<void(scene::Object&, track::TrackSignal&, const std::function<void()>& begin)>;
    std::string edit_signals(std::span<const ObjectKey> keys, const SignalEdit& edit, const std::string& name);
    // Objects on the track: their attachments changed (one step, `name`),
    // their places following them. False: none of them could change.
    bool edit_attachments(std::span<const ObjectKey> keys, const std::function<void(track::TrackAttachment&)>& edit, const std::string& name);
    bool edit_attachment(const ObjectKey& key, const std::function<void(track::TrackAttachment&)>& edit, const std::string& name) {
        return edit_attachments(std::span<const ObjectKey>(&key, 1), edit, name);
    }
    // Tab: to the other side of the track; F: turned round where they stand
    // (the trains the other way, the side changed with it). One step.
    bool other_side(std::span<const ObjectKey> keys);
    bool turn_round(std::span<const ObjectKey> keys);
    bool other_side(const ObjectKey& key) { return other_side(std::span<const ObjectKey>(&key, 1)); }
    bool turn_round(const ObjectKey& key) { return turn_round(std::span<const ObjectKey>(&key, 1)); }
    // A head's way set (one step): the track and path of the switch it is
    // for (a switch's branch track next to its junction, as the track is
    // built now: anything else refused); none: no way (its link as it is).
    std::string set_head_way(const ObjectKey& key, std::uint32_t sub_object, const std::optional<std::pair<scene::ObjectId, std::uint32_t>>& way,
                             const std::string& name);
    // "" when the track's path is a switch's branch (the track built as
    // the build would), else why it cannot be a head's way.
    [[nodiscard]] std::string why_not_a_way(scene::ObjectId track, std::uint32_t path);
    // A shown sub-object of a signal on or off (one step): a head's comes
    // or goes with it.
    std::string set_sub_object(const ObjectKey& key, std::uint32_t sub_object, bool shown, const std::string& name);
    // "Check the signals": started (its result comes in the background),
    // and the last one (done: it came).
    void start_check();
    [[nodiscard]] bool checking() const noexcept { return check_job_.valid(); }
    [[nodiscard]] const SignalCheck& last_check() const noexcept { return check_; }
    // Waits for a check under way (MCP, the tests).
    const SignalCheck& finish_check();

    // Speed posts (track_speed_posts.cpp).
    // The track scene's speed post models (most used first).
    [[nodiscard]] const std::vector<SpeedPostTemplate>& speed_post_templates();
    // The pickets' model a generator takes when none is chosen: the scene's
    // most used speed post model with plates (its kilometre posts' first);
    // "" when it has none.
    [[nodiscard]] std::string default_picket_model();
    // A speed post placed (one step): `model` one of the templates' (its
    // plates, digits and flags copied from it; another model: none), its
    // flags and values from `spec`, an item on its track and on each track
    // within spec.abreast metres (the build gives their numbers and the
    // angle from its facing).
    std::optional<ObjectKey> place_speed_post(const std::string& model, const SignalPlacing& placing, const SpeedPostSpec& spec, const std::string& name,
                                              std::string& error);
    // What a chosen speed post says changed (one step); `items_again`: its
    // items on its track and those within spec.abreast metres made again.
    std::string set_speed_post(const ObjectKey& key, const SpeedPostSpec& spec, bool items_again, const std::string& name);
    // A post's sign as the game writes its number: the digits' texture, the
    // plates (their places in the model, their turns) and the text's size
    // (height, advance, raise); those given are set (one step). A new
    // model's own: the posts placed after it and the generators copy them
    // from this one.
    std::string set_speed_post_sign(const ObjectKey& key, const std::optional<std::string>& digit_texture,
                                    const std::optional<std::vector<track::SpeedPostPlate>>& plates,
                                    const std::optional<std::array<float, 3>>& text_size, const std::string& name);
    // A speed post's spec as it is.
    [[nodiscard]] std::optional<SpeedPostSpec> speed_post_spec(const ObjectKey& key);
    // A kilometre post generator placed and its posts made (one step): the
    // kilometres grow the way its trains run; its settings `chainage`'s.
    std::optional<ObjectKey> place_chainage(const SignalPlacing& placing, const std::string& name, std::string& error);
    // A generator's settings changed and its posts made again (one step).
    std::string edit_chainage(const ObjectKey& key, const std::function<void(track::TrackChainage&)>& edit, const std::string& name);
    // Its objects made again or deleted (one step); the counts.
    track::ChainageMade remake_chainage(const ObjectKey& key, bool remove_only, const std::string& name);

    // Platforms, sidings and level crossings (track_spans.cpp).
    // A platform or siding placed (one step): its first end at the place,
    // facing the placing's way.
    std::optional<ObjectKey> place_span(const SignalPlacing& placing, const SpanSpec& spec, const std::string& name, std::string& error);
    // A chosen platform's or siding's values changed (one step).
    std::string set_span(const ObjectKey& key, const SpanSpec& spec, const std::string& name);
    [[nodiscard]] std::optional<SpanSpec> span_spec(const ObjectKey& key);
    // The track scene's level crossing models (most used first).
    [[nodiscard]] const std::vector<CrossingTemplate>& crossing_templates();
    // A level crossing placed (one step): `model` (a template's timing
    // copied), an item on its track and on each within `abreast` metres.
    std::optional<ObjectKey> place_crossing(const std::string& model, const SignalPlacing& placing, double abreast, const std::string& name,
                                            std::string& error);
    // A crossing changed (one step); its items made again on its track and
    // those within `abreast` metres (the numbers kept where it stays).
    std::string set_crossing(const ObjectKey& key, const std::function<void(track::TrackLevelCrossing&)>& edit, const std::string& name);
    std::string crossing_items_again(const ObjectKey& key, double abreast, const std::string& name);
    // A platform's or siding's centre line from its first end to its last
    // (walked along the track; the picture's line).
    [[nodiscard]] std::vector<glm::dvec3> span_line(const scene::Object& object);

    // A chosen signal's part of another's making (the host's: its purpose in the signalling).
    std::function<void(const ObjectKey&)> signal_ui;

    // The train paths, the contact lines.
    [[nodiscard]] TrainPathTools& train_paths() noexcept { return paths_; }
    [[nodiscard]] CatenaryTools& contact_lines() noexcept { return lines_; }

    // What a click places, and the speed posts' and generators' settings.
    TrackPlacing placing = TrackPlacing::signal;
    std::string post_model;   // a template's model (speed posts and the generators' posts)
    SpeedPostSpec post;
    std::string picket_model; // a new generator's pickets' (empty: none)
    double chainage_start = 0.0;      // km at a new generator
    double chainage_length = 10000.0; // m covered
    double chainage_posts = 1000.0;   // m between its posts
    double chainage_pickets = 100.0;  // m between its pickets
    double chainage_abreast = 6.0;    // m: the tracks this near get its posts' items
    bool chainage_next_km = false;    // its posts numbered by the next kilometre (else the chainage at them)
    SpanSpec platform_spec{.name = "1", .length = 250.0};
    SpanSpec siding_spec{.siding = true, .length = 850.0};
    std::string crossing_model;
    double crossing_abreast = 10.0; // m: the tracks this near get a crossing's items

    // The settings.
    std::string chosen_shape;                        // a sigcfg shape's file
    track::TrackSide stand = track::TrackSide::right; // new signals on their trains' right
    double sideways = 2.5;                           // m from the track's centre line
    double reach = 25.0;                             // m: the track found this near the cursor
    double step = 1.0;                               // m: dragged along in these (0: freely)

private:
    friend class TrainPathTools;
    friend class TrackGroundTools;
    friend class CatenaryTools;
    TrackTools& track_;
    TrackFrame frame_;
    TrainPathTools paths_{*this, track_};
    CatenaryTools lines_{*this, track_};
    std::optional<ObjectKey> active_; // the choice's active object last seen (a train path, a contact line bring their tool's part)
    std::string attached_;
    const void* attached_route_ = nullptr;
    std::shared_ptr<const formats::SignalConfig> config_;
    bool config_given_ = false;
    std::string config_error_;
    track::TrackPathIndex index_;
    std::uint64_t index_revision_ = ~0ull;
    bool window_open_ = false;
    bool has_mouse_ = false;
    Tool last_tool_ = Tool::select;
    std::string filter_;
    std::string preview_line_, last_result_;
    std::optional<glm::dvec3> cursor_;
    // A drag along the track: the object, the step open.
    std::optional<ObjectKey> dragging_;
    // A head's way chosen by a click on the track.
    std::optional<std::pair<ObjectKey, std::uint32_t>> choosing_way_;
    std::future<SignalCheck> check_job_;
    SignalCheck check_;

    void attach();
    [[nodiscard]] const track::TrackPathIndex& index();
    [[nodiscard]] track::PieceSource pieces() const;
    [[nodiscard]] scene::Scene* track_scene() const;
    [[nodiscard]] std::optional<ImVec2> on_screen(const glm::dvec3& route, ImVec2 pos, ImVec2 size) const;
    [[nodiscard]] std::vector<ObjectKey> chosen_on_track() const;
    void drag_to(const glm::dvec3& point);
    void end_drag(bool keep);
    void window();
    void chosen_ui();
    [[nodiscard]] std::string placed_text(const scene::Object& object) const;
    // The signals (track_signal_values.cpp).
    struct NameEdit { // a letter being typed: of this signal, this way
        ObjectKey key;
        bool back = false;
        std::string text;
    };
    std::optional<NameEdit> name_edit_;
    bool name_drawn_ = false, focus_name_ = false;
    std::string named_last_, named_before_; // the last two letters given
    char list_search_[64]{};                // an open list's
    [[nodiscard]] std::shared_ptr<const project::RouteSignalUnits> original_units();
    [[nodiscard]] track::SignalHead new_head(const formats::SignalSubObject& sub, const scene::Object& object) const;
    void take_name(); // the letter being typed given
    void name_field(const ObjectKey& key, bool back, const std::string& now);
    void shape_field(const std::vector<ObjectKey>& keys);
    void signal_values_ui(const std::vector<ObjectKey>& keys, bool back, bool with_type);
    void heads_ui(const std::vector<ObjectKey>& keys, const formats::SignalShape& shape);
    void sub_objects_ui(const ObjectKey& key, const formats::SignalShape& shape);
    void raw_ui(const ObjectKey& key);
    void signals_ui(const std::vector<ObjectKey>& keys);
    void draw_letters(ImDrawList* list, const std::vector<std::tuple<double, ImVec2, const track::TrackSignal*, bool>>& marks);
    void add_signal_tools(mcp::Endpoint& endpoint);
    // Speed posts and generators (track_speed_posts.cpp).
    std::vector<SpeedPostTemplate> templates_;
    std::uint64_t templates_revision_ = ~0ull;
    double post_abreast_again_ = 0.0;
    std::pair<track::TrackSpot, bool> drag_from_{}; // a drag's object: where it was
    void speed_post_window();
    void speed_post_chosen_ui(const ObjectKey& key, scene::Object& object);
    void chainage_chosen_ui(const ObjectKey& key, scene::Object& object);
    [[nodiscard]] std::vector<track::SpeedPostItem> items_abreast(const track::TrackSpot& spot, double abreast);
    std::string fill_chainage(scene::Object& generator, track::ChainageMade& made);
    // A generator's posts' model set (its plates and digits a template's
    // of that model, if the scene has one): one step, its posts made again.
    std::string set_chainage_model(const ObjectKey& key, const std::string& model, bool pickets);
    // The track scene's speed post of that model (its plates and digits).
    const track::TrackSpeedPost* template_post(const std::string& model);
    void add_speed_post_tools(mcp::Endpoint& endpoint);
    // Platforms, sidings, level crossings (track_spans.cpp).
    std::vector<CrossingTemplate> crossing_templates_;
    std::uint64_t crossing_templates_revision_ = ~0ull;
    std::map<scene::ObjectId, std::vector<glm::dvec3>> span_lines_;
    std::uint64_t span_lines_revision_ = ~0ull;
    void span_window();
    void crossing_window();
    void span_chosen_ui(const ObjectKey& key, scene::Object& object);
    void crossing_chosen_ui(const ObjectKey& key, scene::Object& object);
    void draw_spans(ImDrawList* list, ImVec2 pos, ImVec2 size, const glm::dvec3& eye, const std::vector<ObjectKey>& chosen);
    void add_span_tools(mcp::Endpoint& endpoint);
};

} // namespace openrts::editor

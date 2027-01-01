// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The map editor's roads (docs/editor.md, "Roads"): the Fill tool's "Road".
// Clicks on the ground draw a road's line, the road itself under the
// cursor from the first metre, the ground brought to it; its points are
// dragged, put in and taken away after. One road is one object of the track
// scene (track/road.hpp), it and its ground one step of the undo.
//
// Whatever changes a road (this tool, the gizmo, the Inspector, a paste) or
// what lies under it (the track, another road): at the step's end
// (World::set_before_commit) it is laid again - its crossings, its heights,
// its ground - within the same step. The ground under the platforms
// (platform_tools.hpp) is laid with the roads': one memory of what was
// there before both.

#include <openrts/core/json5.hpp>
#include <openrts/editor/platform_lay.hpp>
#include <openrts/editor/road_lay.hpp>
#include <openrts/editor/world.hpp>
#include <openrts/mcp/endpoint.hpp>
#include <openrts/track/road.hpp>

#include <imgui.h>

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

namespace openrts::editor {

struct FillFrame;
struct SurfaceHit;
struct EditCamera;
class ScatterField;
class PlatformTools;
class FenceTools;

// What a person sets of a road: track::RoadFields without its line and what
// is worked out.
[[nodiscard]] track::RoadFields road_settings(const track::RoadFields& road);
[[nodiscard]] core::json5::Value road_settings_value(const track::RoadFields& road);
// Those given, the rest as `base` has them; within their limits.
[[nodiscard]] track::RoadFields road_settings_from(const core::json5::Value& value, track::RoadFields base);

class RoadTools {
public:
    explicit RoadTools(ScatterField& field);
    ~RoadTools();
    RoadTools(const RoadTools&) = delete;
    RoadTools& operator=(const RoadTools&) = delete;

    void update(const FillFrame& frame, bool on); // `on`: the tool is this one's
    void draw_in_picture(ImVec2 pos, ImVec2 size, bool hovered, const std::optional<glm::dvec3>& cursor);
    // The chosen ones' outlines, whatever tool is on (but the one with its handles).
    void draw_chosen(ImVec2 pos, ImVec2 size);
    // A material dragged from the Materials window over a road in the
    // picture (true: it is this road's, not a model's).
    bool take_material(ImVec2 pos, ImVec2 size, const std::optional<glm::dvec3>& cursor);
    void draw_ui();
    void shortcuts(); // Enter, Backspace
    bool escape();
    [[nodiscard]] bool has_mouse() const noexcept { return has_mouse_; }
    [[nodiscard]] const std::string& status() const noexcept { return line_; }
    [[nodiscard]] core::json5::Value settings_json() const;
    void load_settings(const core::json5::Value& value);
    void add_tools(mcp::Endpoint& endpoint);

    // The work itself (the picture, MCP, the tests).
    track::RoadFields next; // a new road's settings
    bool more = false;      // "More" open
    // A road along route points (metres), one step; what it became: none
    // with `error`.
    std::optional<ObjectKey> draw(std::span<const glm::dvec3> points, const track::RoadFields& settings, const std::string& name, std::string& error);
    // Its fields changed, one step ("" or why not).
    std::string change(const ObjectKey& key, const std::function<void(track::RoadFields&)>& change, const std::string& step);
    std::string lay_again(const ObjectKey& key);
    // The drawing under way: begun at a place (at the end of a road there:
    // that road goes on), its next point, the place its moving end is at,
    // its end. What the mouse does.
    bool begin(const glm::dvec3& place, bool magnet = true);
    void add_point(const glm::dvec3& place, bool magnet = true);
    void move_to(const glm::dvec3& place, bool magnet = true);
    bool finish(); // false: too short, dropped
    void drop();
    [[nodiscard]] bool drawing() const noexcept { return draft_ && draft_->what == Draft::What::draw; }
    [[nodiscard]] bool busy() const noexcept { return static_cast<bool>(draft_); }
    // A point of a road held and let go.
    bool grab_point(const ObjectKey& key, std::size_t point);
    // One more point where the road passes a place; its number.
    std::optional<std::size_t> insert_point(const ObjectKey& key, const glm::dvec3& place);
    std::string remove_point(const ObjectKey& key, std::size_t point);

    [[nodiscard]] std::optional<ObjectKey> chosen();
    // The platforms its ground and its surface are with.
    void set_platforms(PlatformTools* platforms) noexcept { platforms_ = platforms; }
    // The fences, set on the ground after it at the end of a step.
    void set_fences(FenceTools* fences) noexcept { fences_ = fences; }
    // The ground as it will be under a platform being changed; none: as it is.
    void try_platform(std::optional<scene::ObjectId> platform);
    // The track's paths, made again when it changes.
    [[nodiscard]] const track::TrackPathIndex& tracks();

    // The surface of the road or the platform there, if one is there (the route's metres).
    [[nodiscard]] std::optional<double> surface_at(double x, double z);
    // What things are put on: the ground, or a road or a platform over it
    // (`under` from the Edit picture's `camera`).
    void raise_to_surface(SurfaceHit& at);
    void raise_to_surface(SurfaceHit& under, const EditCamera& camera);
    // A level crossing's object where the road crosses the track (one for
    // tracks side by side); "" or why not.
    std::string place_crossings(const ObjectKey& key);

private:
    struct Draft {
        enum class What : std::uint8_t { draw, drag, set };
        ObjectKey key;
        What what = What::draw;
        bool made = false;     // the road is new
        bool at_start = false; // draw: its points go before the first
        std::vector<track::RoadPoint> points; // those fixed, from the object's place
        std::size_t point = 0; // drag: which
        std::optional<glm::dvec3> moving; // the place of the point the mouse has, the route's
        std::optional<std::pair<ObjectKey, bool>> onto; // it ends at that road's end (true: its last): one road
        std::string step;
        bool stale = false; // changed since it was laid
    };
    // A road as the picture shows it.
    struct Shown {
        track::RoadFields fields;
        glm::dvec3 origin{0.0};
        track::RoadLine line; // the route's metres
        std::uint64_t key = 0;
        std::shared_ptr<const track::RoadShape> shape; // when asked for, from the object's place
    };
    struct Landing {
        enum class What : std::uint8_t { free, end, side };
        What what = What::free;
        glm::dvec3 place{0.0};
        ObjectKey road;
        bool last = false; // end: the road's last
    };
    struct Grab {
        std::optional<std::size_t> point; // none: the road between points
        glm::dvec3 place{0.0};
        ImVec2 from{};
    };
    struct Kept {
        std::uint64_t serial = 0;
        std::uint64_t key = 0; // a platform's: PlatformBed::key, where it stood then
        std::vector<RoadGroundSample> samples;
    };
    using Memory = std::map<scene::ObjectId, std::shared_ptr<const Kept>>;
    // What the last laying found.
    struct Figures {
        double length = 0.0, fill = 0.0, cut = 0.0, highest = 0.0, deepest = 0.0, steepest = 0.0, sharpest = 0.0;
        std::size_t crossings = 0, joins = 0, sharp = 0;
    };

    [[nodiscard]] scene::Scene* track_scene();
    [[nodiscard]] SampleReader terrain() const;
    void road_changed();
    void attach();
    void follow(); // the step's end
    void lay_draft(bool now);
    [[nodiscard]] std::vector<PlatformBed> beds();
    void put_points();
    [[nodiscard]] Figures figures(const scene::Object& road, const TrackGround& ground) const;
    [[nodiscard]] const std::map<scene::ObjectId, Shown>& roads();
    [[nodiscard]] Landing land(const glm::dvec3& place, scene::ObjectId but, bool magnet, double reach);
    [[nodiscard]] std::optional<ObjectKey> road_under(const glm::dvec3& place);
    [[nodiscard]] std::optional<ImVec2> on_screen(const glm::dvec3& route, ImVec2 pos, ImVec2 size) const;
    void draw_road(ImDrawList* list, const Shown& road, ImU32 colour, float width, ImVec2 pos, ImVec2 size) const;
    bool settings_ui(track::RoadFields& settings);
    [[nodiscard]] std::vector<std::size_t> bare_crossings(const track::RoadFields& road, const glm::dvec3& origin);
    [[nodiscard]] core::json5::Value describe(const ObjectKey& key, bool details);

    ScatterField& field_;
    PlatformTools* platforms_ = nullptr;
    FenceTools* fences_ = nullptr;
    const FillFrame* frame_ = nullptr;
    World* world_ = nullptr;
    const void* route_ = nullptr;
    std::optional<Draft> draft_;
    std::optional<Grab> grab_;
    track::TrackPathIndex tracks_;
    std::uint64_t tracks_seen_ = ~0ull;
    std::map<scene::ObjectId, Shown> roads_;
    std::uint64_t roads_seen_ = ~0ull;
    std::shared_ptr<const Memory> memory_ = std::make_shared<const Memory>();
    std::uint64_t serial_ = 0;
    Figures figures_;
    std::chrono::steady_clock::time_point laid_at_{};
    std::chrono::steady_clock::duration took_{};
    bool has_mouse_ = false;
    bool on_ = false;
    double metres_per_pixel_ = 0.1;
    std::string line_;
    std::string result_;
};

} // namespace openrts::editor

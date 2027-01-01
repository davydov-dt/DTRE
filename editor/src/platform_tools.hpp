// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The map editor's platforms (docs/editor.md, "Platforms"): the Fill tool's
// "Platform". A click on a track begins one, the platform itself under the
// cursor from the first metre, the second click ends it: along the track
// between them, on the side of it the mouse is on. Its ends and its back
// are dragged after. One platform is one object on the track
// (TrackAttachment, TrackPlatform: its name and station; TrackPlatformBody:
// what is built, track/platform_body.hpp), it and its ground one step of the
// undo; the ground is RoadTools' work.

#include <openrts/core/json5.hpp>
#include <openrts/editor/platform_lay.hpp>
#include <openrts/editor/world.hpp>
#include <openrts/mcp/endpoint.hpp>
#include <openrts/track/items.hpp>
#include <openrts/track/platform_body.hpp>

#include "track_way.hpp"

#include <imgui.h>

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

namespace openrts::editor {

struct FillFrame;
class RoadTools;

// All of them but the side, which is where the mouse is.
[[nodiscard]] core::json5::Value platform_settings_value(const track::PlatformFields& platform);
// Those given, the rest as `base` has them; within their limits.
[[nodiscard]] track::PlatformFields platform_settings_from(const core::json5::Value& value, track::PlatformFields base);

class PlatformTools {
public:
    explicit PlatformTools(RoadTools& roads);
    ~PlatformTools();
    PlatformTools(const PlatformTools&) = delete;
    PlatformTools& operator=(const PlatformTools&) = delete;

    void update(const FillFrame& frame, bool on); // `on`: the tool is this one's
    void draw_in_picture(ImVec2 pos, ImVec2 size, bool hovered, const std::optional<glm::dvec3>& cursor);
    // As RoadTools::draw_chosen.
    void draw_chosen(ImVec2 pos, ImVec2 size);
    // A material dragged from the Materials window over a platform.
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
    track::PlatformFields next; // a new platform's settings
    std::string next_name = "1";
    std::string next_station;
    bool more = false; // "More" open
    // Between the places of the track nearest two route points (metres), one
    // step; what it became: none with `error`.
    std::optional<ObjectKey> place(const glm::dvec3& from, const glm::dvec3& to, const track::PlatformFields& settings, std::string& error);
    // Its fields changed, one step ("" or why not). A platform of the track
    // with nothing built (a converted one) gets its body.
    std::string change(const ObjectKey& key, const std::function<void(track::PlatformFields&)>& change, const std::string& step);
    // The body of one that has none, as `next`; the side the other tracks
    // leave free.
    std::string make(const ObjectKey& key);
    // An island's other track: a platform of it (its name, no body), one step.
    std::optional<ObjectKey> add_second(const ObjectKey& key, std::string& error);
    // The placing under way: begun on the track by a place, its end there;
    // what the mouse does.
    bool begin(const glm::dvec3& place);
    void move_to(const glm::dvec3& place, bool whole = true); // whole: to a metre
    bool finish(); // false: too short, dropped
    void drop();
    // An end of a platform held (move_to, finish).
    bool grab_end(const ObjectKey& key, bool last);
    bool grab_back(const ObjectKey& key); // its width
    [[nodiscard]] bool drawing() const noexcept { return draft_ && draft_->what == Draft::What::draw; }
    [[nodiscard]] bool busy() const noexcept { return static_cast<bool>(draft_); }

    [[nodiscard]] std::optional<ObjectKey> chosen();
    // The platforms where they stand now; the surface of the one there.
    [[nodiscard]] const std::vector<PlatformBed>& beds();
    [[nodiscard]] std::optional<double> surface_at(double x, double z);
    // The platform there (`reach` m beside it too).
    [[nodiscard]] std::optional<ObjectKey> platform_at(const glm::dvec2& place, double reach = 0.0);

private:
    struct Draft {
        enum class What : std::uint8_t { draw, first, last, width, set };
        ObjectKey key;
        What what = What::draw;
        bool made = false;
        TrackWay way;
        double along = 0.0; // m from the way's place, less than 0 behind it
        track::PlatformSide side = track::PlatformSide::right; // of the way onward
        std::string step;
        bool stale = false;
    };
    struct Shown {
        track::PlatformFields fields;
        std::shared_ptr<const track::PlatformLine> line; // null: on no track
        std::shared_ptr<const track::PlatformShape> shape;
    };
    enum class Grip : std::uint8_t { none, first, last, back };

    [[nodiscard]] scene::Scene* track_scene();
    [[nodiscard]] const std::map<scene::ObjectId, Shown>& shown();
    void changed();
    [[nodiscard]] std::optional<track::TrackPlaceFound> track_under(const glm::dvec3& place);
    void put_draft(); // the draft into its object
    void lay_draft(bool now);
    void fit_island(scene::Object& object, bool wanted);
    [[nodiscard]] std::string title_of(const scene::Object& object) const;
    [[nodiscard]] std::optional<track::TrackPlaceFound> second_track(const Shown& platform, double along);
    [[nodiscard]] bool wants_second(const Shown& platform);
    [[nodiscard]] std::optional<ImVec2> on_screen(const glm::dvec3& route, ImVec2 pos, ImVec2 size) const;
    void draw_outline(ImDrawList* list, const track::PlatformLine& line, ImU32 colour, float width, ImVec2 pos, ImVec2 size) const;
    bool settings_ui(track::PlatformFields& settings, const Shown* platform);
    bool things_ui(track::PlatformFields& settings);
    bool names_ui(scene::Object* object);
    bool hold(const ObjectKey& key, Draft::What what, const std::string& step);
    [[nodiscard]] core::json5::Value describe(const ObjectKey& key);

    RoadTools& roads_;
    const FillFrame* frame_ = nullptr;
    World* world_ = nullptr;
    const void* route_ = nullptr;
    std::optional<Draft> draft_;
    struct Grab {
        Grip grip = Grip::none;
        ImVec2 from{};
    };
    std::optional<Grab> grab_;
    std::map<scene::ObjectId, Shown> shown_;
    std::vector<PlatformBed> beds_;
    std::uint64_t shown_seen_ = ~0ull;
    std::chrono::steady_clock::time_point laid_at_{};
    std::chrono::steady_clock::duration took_{};
    bool has_mouse_ = false;
    bool on_ = false;
    double metres_per_pixel_ = 0.1;
    std::string line_;
    std::string result_;
    int thing_open_ = -1;
};

} // namespace openrts::editor

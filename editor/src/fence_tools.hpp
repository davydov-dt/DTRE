// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The map editor's fences (docs/editor.md, "Fences"): the Fill tool's
// "Fence". Drawn by its points as a road is, or along the track between two
// clicks, as far from it as the first one was; the fence itself under the
// mouse from the first metre. A fence is one object of the track scene
// (TrackFence, track/fence.hpp). It stands on what is there - the ground, a
// road, a platform - and changes none of it: at the end of every step that
// changed the ground or the track under it, its posts are set anew in that
// step.

#include <openrts/core/json5.hpp>
#include <openrts/editor/world.hpp>
#include <openrts/mcp/endpoint.hpp>
#include <openrts/track/fence.hpp>

#include "track_way.hpp"

#include <imgui.h>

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
class RoadTools;

// What a person sets of one: without its line, its gates and its levels.
[[nodiscard]] track::FenceFields fence_settings(const track::FenceFields& fence);
[[nodiscard]] core::json5::Value fence_settings_value(const track::FenceFields& fence);
// Those given, the rest as `base` has them, a new kind's own size with it.
[[nodiscard]] track::FenceFields fence_settings_from(const core::json5::Value& value, track::FenceFields base);
void set_fence_kind(track::FenceFields& fence, track::FenceKind kind);

class FenceTools {
public:
    explicit FenceTools(RoadTools& roads);
    ~FenceTools();
    FenceTools(const FenceTools&) = delete;
    FenceTools& operator=(const FenceTools&) = delete;

    void update(const FillFrame& frame, bool on); // `on`: the tool is this one's
    void draw_in_picture(ImVec2 pos, ImVec2 size, bool hovered, const std::optional<glm::dvec3>& cursor);
    // As RoadTools::draw_chosen.
    void draw_chosen(ImVec2 pos, ImVec2 size);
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
    track::FenceFields next;   // a new fence's settings
    bool beside_track = false; // a new one goes along the track
    bool more = false;         // "More" open
    // (One step, the settings' gates in it.)
    std::optional<ObjectKey> draw(std::span<const glm::dvec3> points, const track::FenceFields& settings, std::string& error);
    // Along the track from its place nearest `from` to that nearest `to`,
    // as far from its axis and on that side of it as `from`.
    std::optional<ObjectKey> draw_along(const glm::dvec3& from, const glm::dvec3& to, const track::FenceFields& settings, std::string& error);
    // Its fields changed, one step ("" or why not).
    std::string change(const ObjectKey& key, const std::function<void(track::FenceFields&)>& change, const std::string& step);
    // An opening put where the fence passes a place; its number.
    std::optional<std::size_t> add_gate(const ObjectKey& key, const glm::dvec3& place, double width = 4.0);
    // The drawing under way; what the mouse does.
    bool begin(const glm::dvec3& place, bool magnet = true);
    void add_point(const glm::dvec3& place, bool magnet = true);
    void move_to(const glm::dvec3& place, bool magnet = true);
    bool finish(); // false: too short, dropped
    void drop();
    // Held till finish: a point, one more where it passes a place, an end of
    // one along the track, a gate.
    bool grab_point(const ObjectKey& key, std::size_t point);
    std::optional<std::size_t> insert_point(const ObjectKey& key, const glm::dvec3& place);
    std::string remove_point(const ObjectKey& key, std::size_t point);
    bool grab_end(const ObjectKey& key, bool last);
    bool grab_gate(const ObjectKey& key, std::size_t gate);
    std::string remove_gate(const ObjectKey& key, std::size_t gate);
    [[nodiscard]] bool drawing() const noexcept { return draft_ && draft_->what == Draft::What::draw; }
    [[nodiscard]] bool busy() const noexcept { return static_cast<bool>(draft_); }

    [[nodiscard]] std::optional<ObjectKey> chosen();
    [[nodiscard]] std::optional<ObjectKey> fence_at(const glm::dvec2& place, double reach);
    // Those whose ground is not where their posts are, set on it: part of
    // the step about to end.
    void follow();

private:
    struct Draft {
        enum class What : std::uint8_t { draw, point, first, last, gate, set };
        ObjectKey key;
        What what = What::draw;
        bool made = false;
        bool along = false; // the track
        std::vector<track::FencePoint> points; // those fixed
        std::size_t point = 0;                 // the point or the gate held
        std::optional<glm::dvec3> moving;
        TrackWay way;
        double reached = 0.0;
        std::string step;
    };
    struct Shown {
        track::FenceFields fields;
        std::shared_ptr<const track::FenceLine> line; // null: nowhere
        bool along = false;
    };
    enum class Grip : std::uint8_t { none, point, first, last, gate };
    struct Held {
        Grip grip = Grip::none; // none: the fence between two points
        std::size_t number = 0;
        glm::dvec3 place{0.0};
        ImVec2 from{};
    };

    [[nodiscard]] scene::Scene* track_scene();
    [[nodiscard]] const std::map<scene::ObjectId, Shown>& shown();
    void changed();
    [[nodiscard]] std::optional<double> under(double x, double z); // what it stands on
    void stand(scene::Object& fence); // its levels
    void put_draft();
    bool hold(const ObjectKey& key, Draft::What what, const std::string& step);
    [[nodiscard]] glm::dvec3 land(const glm::dvec3& place, scene::ObjectId but, bool magnet, bool* landed = nullptr);
    [[nodiscard]] std::string new_name();
    [[nodiscard]] std::optional<ImVec2> on_screen(const glm::dvec3& route, ImVec2 pos, ImVec2 size) const;
    void draw_line(ImDrawList* list, const Shown& fence, ImU32 colour, float width, ImVec2 pos, ImVec2 size) const;
    bool settings_ui(track::FenceFields& settings);
    bool gates_ui(track::FenceFields& fence, double length);
    [[nodiscard]] core::json5::Value describe(const ObjectKey& key);

    RoadTools& roads_;
    const FillFrame* frame_ = nullptr;
    World* world_ = nullptr;
    const void* route_ = nullptr;
    std::optional<Draft> draft_;
    std::optional<Held> held_;
    std::map<scene::ObjectId, Shown> shown_;
    std::uint64_t shown_seen_ = ~0ull;
    bool gate_next_ = false; // the next click puts a gate
    bool has_mouse_ = false;
    bool on_ = false;
    double metres_per_pixel_ = 0.1;
    std::string line_;
    std::string result_;
};

} // namespace openrts::editor

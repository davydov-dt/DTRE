// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// What a laid curve consists of (docs/editor.md, "Parts of a curve"): the
// chosen track's straights, transition curves and arcs, each chosen and
// changed by itself, in the Inspector and in the Track window; the track
// taken apart into an object for each and such objects put together
// again. Taken apart or whole, the same parts are shown: a curve cut in
// objects is edited as one, its straights either side giving way.
//
// The work is track/parts.hpp's; here are the World's objects, their
// joints, what stands on them, the window and the MCP tools.

#include <openrts/editor/host.hpp>
#include <openrts/editor/world.hpp>
#include <openrts/mcp/endpoint.hpp>
#include <openrts/track/parts.hpp>

#include <imgui.h>

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace openrts::editor {

// A track's curve as the window shows it.
struct CurveParts {
    std::vector<ObjectKey> objects;           // along it; one: whole
    track::ObjectLine laid;                   // them in the route
    std::vector<track::AlignmentPoint> points; // them as one alignment, from `origin`
    std::vector<track::ProfilePoint> profile;
    glm::dvec3 origin{0.0};                   // (one object: its own points, this 0)
    std::vector<track::CurvePart> parts;
    track::FreeEnds free;
    // The object a part is (or most of it).
    [[nodiscard]] std::size_t object_of(std::size_t part) const;
};
// None: no alignment there, a line of several tracks, or one with mistakes.
[[nodiscard]] std::optional<CurveParts> curve_parts(World& world, const ObjectKey& key);

// In the open step (the caller commits it, or cancels it when there is an
// error, in the interface's language).
struct PartsMade {
    std::vector<ObjectKey> objects;
    std::size_t heads = 0; // signals with a head past the cut they stand at
    std::string error;
};
// An object for each part: the first keeps the track's own (its number,
// its name), what stands on it goes to its parts.
PartsMade take_apart(World& world, const ObjectKey& key);
// Objects joined one after another as one: the first of them.
PartsMade put_together(World& world, std::span<const ObjectKey> keys);
// What stands on a track goes to the nearest place of these laid in its
// stead (within a metre; the rest stays as it is), before it is deleted.
void carry_to(World& world, const ObjectKey& from, std::span<const ObjectKey> to);
std::string edit_curve_part(World& world, const CurveParts& curve, std::size_t part, const track::PartEdit& edit);

struct TrackPartsFrame {
    const FrameState* frame = nullptr;
    World* world = nullptr;
    Tab tab = Tab::edit;
    Tool tool = Tool::select;
};

class TrackParts {
public:
    void update(const TrackPartsFrame& frame);
    // Of the chosen track: its parts, the chosen part's numbers, the
    // buttons (the Inspector's card, the Track window). Nothing for other objects.
    void ui();
    // Several tracks chosen, or none of it: whether ui() draws anything.
    [[nodiscard]] bool has_ui();
    // The chosen part over the Edit picture.
    void draw_in_picture(ImVec2 pos, ImVec2 size);
    // A click on the track chosen already (0..1 of the picture): the part there.
    void clicked_again(const ObjectKey& key, float x, float y);
    void add_tools(mcp::Endpoint& endpoint);
    // "A track beside it" over the chosen one (the host's: the Track tool's aid).
    std::function<void(const ObjectKey&)> beside;

    // Whole steps; an error in the interface's language.
    std::string split(const ObjectKey& key, const std::string& name, PartsMade* made = nullptr);
    std::string join(std::span<const ObjectKey> keys, const std::string& name, PartsMade* made = nullptr);
    std::string edit(const ObjectKey& key, std::size_t part, const track::PartEdit& edit, const std::string& name);
    [[nodiscard]] std::optional<std::size_t> chosen_part() const noexcept { return part_; }
    void choose_part(std::optional<std::size_t> part);

private:
    TrackPartsFrame frame_;
    std::optional<ObjectKey> key_;
    std::uint64_t seen_ = 0;
    std::optional<CurveParts> curve_;
    std::optional<std::size_t> part_;
    // The fields as typed, till they are let go.
    double length_ = 0.0, radius_ = 0.0, cant_ = 0.0;
    std::optional<std::size_t> typed_of_;
    std::string note_;
    bool bad_ = false;
    ImVec2 picture_pos_{}, picture_size_{};

    void refresh();
    [[nodiscard]] std::optional<ObjectKey> chosen_track() const;
    // The chosen tracks that are alignments; empty when something else is chosen too.
    [[nodiscard]] std::vector<ObjectKey> chosen_tracks() const;
    void strip();
    void rows();
    void fields();
    void told(const std::string& error, const std::string& done);
    void choose_with_object(std::size_t part);
};

} // namespace openrts::editor

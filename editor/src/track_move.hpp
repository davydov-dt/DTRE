// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Track moved and turned as other objects are (docs/editor.md, "Moving and
// turning track"): the Move and Turn tools' gizmo on track objects, on what
// stands on the track and on roads. It stands on the track where that is
// seen, turns it about the vertical alone, and its magnet lands a free end
// on another track's as laying does. What the change does to the joints
// with track not chosen is drawn while it lasts and done with it, in its
// one step: those that no longer meet part, ends that meet are joined.

#include <openrts/editor/host.hpp>
#include <openrts/editor/world.hpp>
#include <openrts/mcp/endpoint.hpp>
#include <openrts/track/attach.hpp>
#include <openrts/track/magnet.hpp>
#include <openrts/track/network.hpp>

#include <imgui.h>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace openrts::editor {

class TrackMove {
public:
    // The Track tool's magnet (its settings).
    void set_magnet(const track::MagnetSettings* magnet) noexcept { magnet_ = magnet; }

    // Moved by hand: track, what stands on it, a road. (A train path's and
    // a contact line's places are the rails': they go with those.)
    [[nodiscard]] static bool takes(const scene::Object& object);
    // Of these the ones to move: what stands on a track moved goes with it.
    [[nodiscard]] static std::vector<ObjectKey> moved_of(World& world, std::span<const ObjectKey> keys);

    // Where its gizmo stands: on its line, the start (`centre`: the middle)
    // when that is near enough in the picture, else the place seen best; its
    // heading there. None: an object with no line (its own place).
    struct Handle {
        glm::dvec3 position{0.0};
        double heading = 0.0;
    };
    [[nodiscard]] std::optional<Handle> handle(World& world, const ObjectKey& key, const EditCamera& camera, bool centre);

    // The whole change: turned about a place of the route, then moved.
    struct Motion {
        glm::dvec3 about{0.0};
        glm::dvec3 by{0.0};
        double turn = 0.0; // radians, from north towards east
        [[nodiscard]] glm::dvec3 of(const glm::dvec3& place) const;
    };
    // In the open step: the objects taken and touched, put where the motion
    // says, the joints made and parted. `begin` false: none of them is the
    // track scene's.
    bool begin(World& world, std::span<const ObjectKey> keys);
    // `metres_per_pixel`: at the gizmo, for the magnet; none: the magnet off.
    // Answers the motion with the magnet's part in it.
    Motion put(World& world, const Motion& motion, std::optional<double> metres_per_pixel);
    struct Ends {
        std::size_t parted = 0;
        std::size_t joined = 0;
    };
    Ends finish(World& world);
    void drop() noexcept { going_ = false; }
    [[nodiscard]] bool going() const noexcept { return going_; }
    // Over the picture while it lasts: the ends that part and that join.
    void draw(const EditCamera& camera, ImVec2 pos, ImVec2 size) const;

    // For the tool's line: what is chosen here for it ("" nothing of the
    // track scene's): the joints it would part, or why it is not scaled.
    [[nodiscard]] std::string tool_line(World& world, Tool tool);
    [[nodiscard]] static std::string words(const Ends& ends);

    // The MCP tool: track moved and turned.
    void add_tools(mcp::Endpoint& endpoint, World& world);

private:
    struct Moved {
        ObjectKey key;
        glm::dvec3 position{0.0};
        glm::dquat rotation{1.0, 0.0, 0.0, 0.0};
    };
    // A connector of a track object moved, as it was at the start.
    struct End {
        scene::ObjectId object = 0;
        std::uint32_t index = 0;
        track::Connector connector;
        std::optional<track::Connector> neighbour; // joined to one not moved
        double gap = 0.0, kink = 0.0;              // that joint's
        bool within = false;                       // joined to one moved too
    };
    const track::MagnetSettings* magnet_ = nullptr;
    bool going_ = false;
    std::vector<Moved> moved_;
    std::vector<End> ends_;
    std::vector<track::Connector> targets_; // the free ends not moved
    Motion motion_;

    // The gizmo's place kept while it is seen.
    std::optional<ObjectKey> handle_key_;
    std::uint64_t handle_revision_ = 0;
    bool handle_centre_ = false;
    track::TrackPathLine line_;
    std::optional<double> handle_at_;

    // The tool's line, made again when the world changes.
    std::uint64_t line_revision_ = ~0ull;
    int line_tool_ = -1;
    std::string line_text_;

    [[nodiscard]] static track::Connector moved(const track::Connector& connector, const Motion& motion);
};

} // namespace openrts::editor

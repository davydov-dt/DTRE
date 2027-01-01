// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A car as a tree of its parts (docs/car-editor.md, "One tree, not four
// layers"): what its files hold, read as they are and never written. The
// outside is the body's model with its bogies, wheel sets, pantographs,
// doors, lamps, couplers, load and what stands on its points; the cab (an
// engine's Cabin, else a passenger car's salon) is the second branch of the
// same tree: its seats, controls, instruments, doors, windows, lights and
// rooms. What means something first; the models' own nodes last, inside
// their model. No ImGui and no graphics here: the Hierarchy, the Studio,
// MCP and the tests share it. Reading a car takes the time its models do
// (tens to hundreds of ms): done aside.

#include <openrts/core/vfs.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/editor/consist.hpp>
#include <openrts/formats/rolling_stock.hpp>

#include <glm/mat4x4.hpp>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace openrts::editor {

enum class CarPartKind : std::uint8_t {
    car,        // the root
    model,      // a model of its own: the body, the cab, a load
    group,      // parts of a kind together
    bogie,
    axle,
    pantograph,
    door,
    lamp,
    mirror,     // a side mirror's glass
    point,      // a place with a name (formats::CarAttach), a model on it or none
    coupler,
    fitting,    // a hose, an end cock, a cable, the wheel chocks: by its state
    chair,      // where the driver sits
    control,    // a handle, a switch
    instrument, // a gauge, a lamp, a screen of the desk
    window,
    light,      // a cab's or a salon's light
    room,
    seat,       // a passenger's
    node,       // a node of a model
};

// A model of the car in the car's own space (the body's: x right, y up, z
// its front, metres): its nodes and the triangles the eye sees
// near by, for the outline, the boxes and the choice under a pointer.
struct CarModel {
    enum class Role : std::uint8_t { body, cab, load, object, point } role = Role::body;
    core::VirtualPath path;
    std::string error; // not there, or not read: why
    bool turned = false; // a cab turned round in its car
    glm::mat4 stands{1.0f}; // a load's, a point's: where the car's data have it
    formats::CarAttach::Shown seen = formats::CarAttach::Shown::always; // a point's
    std::vector<glm::mat4> frames; // the body's nodes, for the points on them (attach_frame)
    struct Node {
        std::string name;
        std::int32_t parent = -1;
        std::array<float, 3> at{};         // in the car
        std::array<float, 3> low{}, high{}; // its own triangles' box in the car; low > high: none
        std::uint32_t first{}, count{};     // its triangles
        [[nodiscard]] bool drawn() const noexcept { return count > 0; }
    };
    std::vector<Node> nodes;
    std::vector<std::array<float, 9>> triangles; // by node
    [[nodiscard]] bool ok() const noexcept { return error.empty(); }
    // `node` and everything under it.
    [[nodiscard]] std::vector<std::int32_t> branch(std::int32_t node) const;
    [[nodiscard]] std::int32_t find(std::string_view name) const; // no case; -1 none
};

struct CarPart {
    CarPartKind kind{};
    std::string key;  // the same as long as the car's files are: "door:0"
    std::string name; // for people
    std::string note; // dim beside it: its node, its file
    std::int32_t parent = -1;
    std::vector<std::int32_t> children;
    std::int32_t model = -1;         // whose model it is of
    std::vector<std::int32_t> nodes; // its nodes there, with what is under them
    // Its box in the car (low > high: none); a place with no nodes of its
    // own has a small one round it.
    std::array<float, 3> low{1.0f, 1.0f, 1.0f}, high{-1.0f, -1.0f, -1.0f};
    bool inside = false; // of the cab's branch: seen from within
    std::optional<std::array<float, 3>> glass; // a mirror's: the middle of its glass, in the car
    // What its files say of it, in words: a label and a value.
    std::vector<std::pair<std::string, std::string>> facts;
    // The car's data it stands for (CarDataField paths begin so).
    std::vector<std::string> fields;
    [[nodiscard]] bool placed() const noexcept { return low[0] <= high[0]; }
};

struct CarTree {
    StockItem item;
    std::vector<CarModel> models; // [0] the body when the car has one
    std::vector<CarPart> parts;   // [0] the root; a part after its parent
    std::string error;            // the car's file is not read
    [[nodiscard]] bool ok() const noexcept { return error.empty(); }
    [[nodiscard]] std::int32_t find(std::string_view key) const; // -1 none
    // The nearest part a node of a model belongs to, the node's own when
    // nothing means more (-1: no such node).
    [[nodiscard]] std::int32_t part_of(std::int32_t model, std::int32_t node) const;
    // The cab's model (-1: the car has none).
    [[nodiscard]] std::int32_t cab() const;
    // What a point on this node of the body stands by; the car itself for ""
    // and for a node it has not got.
    [[nodiscard]] glm::mat4 frame_of(std::string_view node) const;
    // Where the eye sits in the cab, in the car (none without a cab).
    std::optional<std::array<float, 3>> seat;
    std::optional<std::array<float, 3>> seat_ahead; // what it looks at (none: out of the nearer end)

private:
    friend class CarTreeMaker;
    friend bool stand_parts(CarTree& tree, const formats::WagonDefinition& car);
    void box_groups(); // a group's box: its parts'
    std::vector<std::vector<std::int32_t>> node_parts_; // by model, by node
};

// The parts whose name or note has every word of `search` (no case), with
// what they stand under; by index: shown or not. Everything for "".
[[nodiscard]] std::vector<bool> find_parts(const CarTree& tree, std::string_view search);

// The nearest thing a ray meets among the models `shown` (by index): the
// model, its node, how far. A face seen from its back is not drawn: only
// where nothing else is met.
struct CarHit {
    std::int32_t model = -1, node = -1;
    float distance = 0.0f;
    bool front = true;
};
[[nodiscard]] std::optional<CarHit> hit_car(const CarTree& tree, const std::array<float, 3>& from, const std::array<float, 3>& direction,
                                            const std::vector<bool>& shown);

// A point's key: "attach:<its name>", in small letters.
[[nodiscard]] std::string attach_key(std::string_view name);
// A mirror's key, by the node of the body it is of: "mirror:12".
[[nodiscard]] std::string mirror_key(std::int32_t node);
// The middle of the flat face of a node of the body that is at `at` (the
// car's space): what a mark of a mirror names it by. None: no face there.
[[nodiscard]] std::optional<std::array<float, 3>> face_centre(const CarModel& model, std::int32_t node, const std::array<float, 3>& at);
[[nodiscard]] const formats::CarAttach* attach_of(const formats::WagonDefinition& car, std::string_view key); // null: no such point

// Where the part of this key stands by the car's own data, in the car's
// space: its second model ("load"), a lamp ("lamp:0"; its first state), a
// point (by its node, if it is on one: CarTree::frame_of). Nothing: its
// models or their descriptions have its place.
[[nodiscard]] std::optional<formats::CarPlace> part_place(const formats::WagonDefinition& car, std::string_view key);
// Those parts of a tree already read where `car` has them now, their boxes
// and triangles with them: at once, no file is read. True: something moved.
bool stand_parts(CarTree& tree, const formats::WagonDefinition& car);

// Reads `car` (as the editor has it: with the project's data). `route`: the
// project's built one, whose models its points may name; `cancel`: looked
// at between its models.
[[nodiscard]] CarTree read_car_tree(const core::Vfs& vfs, const StockItem& item, const formats::WagonDefinition& car,
                                    const std::atomic<bool>* cancel = nullptr, const core::VirtualPath& route = {});

} // namespace openrts::editor

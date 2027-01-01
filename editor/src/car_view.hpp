// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The car editor's mode (docs/car-editor.md, "The mode in the editor"): one
// car opened, its parts as a tree in the Hierarchy (car_tree.hpp), the car
// itself in the Studio window, seen from outside, from within its cab or
// with its body seen through, and what a part is and says over the
// Inspector's data. A click on a part in the picture chooses it in the tree
// and the other way round; the chosen one is outlined. What the car's own
// data place (a lamp, its second model, a point with a model on it) is
// moved and turned there with the map's gizmo or by its numbers in the
// Inspector, into the open project; a model dragged from "Assets" onto the
// car stands there on a point of its own.
// The windows are the map's and the consist's own: the host says whose they
// are now. The files are read aside and never written.

#include "car_panel.hpp"

#include <openrts/editor/car_data.hpp>
#include <openrts/editor/car_eye.hpp>
#include <openrts/editor/car_tree.hpp>
#include <openrts/editor/consist_scene.hpp>
#include <openrts/editor/host.hpp>
#include <openrts/mcp/endpoint.hpp>

#include <atomic>
#include <cstdint>
#include <future>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace openrts::editor {

struct CarViewFrame {
    const core::Vfs* vfs = nullptr;
    std::shared_ptr<const core::Vfs> held; // kept by the reading aside
    const Bridge* bridge = nullptr;
    CarDataModel* data = nullptr;
    CarPanel* panel = nullptr;
    std::string route; // the open project's built one ("ROUTES/<id>"; "" none): its models may stand on the car
    Tool tool = Tool::select; // the host's: move and turn are the gizmo's here too
    const Snapping* snap = nullptr;
    std::function<void(Tool)> choose_tool;
};

class CarView {
public:
    using Shown = CarViewAsk::Shown;

    CarView() = default;
    ~CarView();
    CarView(const CarView&) = delete;
    CarView& operator=(const CarView&) = delete;

    // Once a frame before the windows.
    void update(CarViewFrame frame);
    // Another car (the same one: as it was left).
    void open(const StockItem& item);
    void close();
    [[nodiscard]] const std::optional<StockItem>& item() const noexcept { return item_; }

    void draw_tree();
    // The Studio window. Its cross closes the car.
    void draw_studio();
    // Over the car's data in the Inspector: the chosen part. False: the
    // whole car is chosen.
    bool draw_part();
    // Once a frame after the windows: the picture's models let go once it
    // was not shown for a while.
    void end_frame();

    // Choices and the eye, for the windows, MCP and the tests.
    bool choose(std::string_view key); // "": the whole car; false: no such part
    // Esc: what is being moved goes back, else the whole car is chosen.
    void escape();
    void look_at_chosen();
    // The chosen part while it is moved; the pointer over the gizmo.
    [[nodiscard]] const std::optional<formats::CarPlace>& moved() const noexcept { return moved_; }
    [[nodiscard]] bool over_gizmo() const noexcept { return gizmo_over_; }
    void show(Shown shown);
    // The coupling planes, with the same car coupled at both ends.
    void show_planes(bool shown);
    [[nodiscard]] bool planes_shown() const noexcept { return planes_; }
    [[nodiscard]] const CarTree* tree() const noexcept { return tree_ ? &*tree_ : nullptr; }
    [[nodiscard]] const std::string& chosen() const noexcept { return chosen_; }
    [[nodiscard]] std::int32_t chosen_lamp() const; // its number in the car's data (-1: no lamp)
    [[nodiscard]] Shown shown() const noexcept { return shown_; }
    [[nodiscard]] bool has_cab() const;
    // The part seen at a point of the picture, 0..1 from its top left; and
    // where in the car that is (past the car: in the plane through its
    // middle, facing the eye).
    [[nodiscard]] std::int32_t part_at(float x, float y) const;
    // A click there: that part chosen (none there: the whole car).
    void click(float x, float y);
    [[nodiscard]] glm::vec3 place_at(float x, float y) const;
    // A point there with this model on it ("": the point alone), named after
    // it and chosen; "" done, else why not. `model`: as "Assets" gives it to
    // a drag, a path in the project's Content or in the game's files.
    std::string put_model(std::string model, const glm::vec3& at);
    void new_point();     // with no model yet, at the picture's middle
    void delete_chosen(); // a point: with the model on it

    // car_open, car_tree, car_view, car_place, car_attach, car_mirror; `opened`: a tool opened a car.
    void add_tools(mcp::Endpoint& endpoint, std::function<void(const StockItem&)> opened);
    [[nodiscard]] std::string state_json() const;
    // For the status bar: the car and its chosen part.
    [[nodiscard]] std::string status() const;

private:
    struct Eye {
        glm::vec3 target{0.0f, 2.0f, 0.0f};
        float yaw = 0.0f, pitch = 0.0f, distance = 0.0f;
    };
    void read_aside();
    void took_tree(CarTree tree);
    void place_eyes();
    void take_seat();
    void fit(Eye& eye, const glm::vec3& low, const glm::vec3& high, float share, float closest) const;
    [[nodiscard]] Eye& eye() { return shown_ == Shown::cab ? inside_ : outside_; }
    [[nodiscard]] const Eye& eye() const { return shown_ == Shown::cab ? inside_ : outside_; }
    [[nodiscard]] std::vector<bool> models_shown() const;
    void mark_chosen();
    void fill_rows();
    void tree_row(std::size_t row);
    void place_cars();
    bool planes(const CarEye& seen, ImVec2 corner, bool hovered);
    // Where the chosen part stands by the car's data (none: not by them).
    [[nodiscard]] std::optional<CarDataModel::Standing> standing() const;
    void gizmo(const CarEye& seen, ImVec2 corner);
    struct Dot { // to be chosen by a click
        std::int32_t part;
        ImVec2 at;
        ImVec4 colour;
    };
    [[nodiscard]] std::int32_t dots(const std::vector<Dot>& all, bool hovered) const;
    [[nodiscard]] std::int32_t lamps(const CarEye& seen, ImVec2 corner, bool hovered);
    [[nodiscard]] std::int32_t points(const CarEye& seen, ImVec2 corner, bool hovered);
    [[nodiscard]] std::optional<CarHit> hit_at(const CarEye& seen, float x, float y) const;
    [[nodiscard]] const formats::CarAttach* point() const; // the chosen one (null: another part)
    [[nodiscard]] glm::mat4 stands_by() const;             // what the chosen part's place is by: a node of the body, else the car
    std::string add_point(formats::CarAttach made); // no name: after its model
    std::string change_point(std::string_view name, const formats::CarAttach& now, const std::string& step);
    // How the car's file names this model ("" done, else why it cannot).
    [[nodiscard]] std::string named_model(std::string model, std::string& out) const;
    // The same place in the car, by another node's numbers.
    [[nodiscard]] formats::CarAttach moved_to(const formats::CarAttach& point, const std::string& node) const;
    void point_rows();
    // The chosen node of the body, or its mirror: what is said of it as a
    // mirror, by the model or by hand, and the buttons that say it.
    void mirror_rows();
    std::string mark_mirror(bool mirror); // "" done
    std::string unmark_mirror();
    [[nodiscard]] std::int32_t mirror_node() const; // the chosen one's node of the body (-1: none)
    void place_rows();
    void take_moved();
    void tool_keys();
    void picture_buttons();
    void picture();

    CarViewFrame frame_;
    std::optional<StockItem> item_;
    // Its files, read aside; read again when the project's data of it change.
    std::optional<CarTree> tree_;
    std::future<CarTree> reading_;
    std::shared_ptr<std::atomic<bool>> cancel_;
    std::vector<std::future<CarTree>> left_; // of cars closed while they were read
    std::uint64_t read_revision_ = 0;
    std::uint64_t placed_revision_ = ~std::uint64_t{0}; // of the data the cars stand by
    std::string read_data_; // what the project says of it, as it was read
    const core::Vfs* read_files_ = nullptr;
    std::uint64_t read_generation_ = 0; // of those files
    std::string wanted_;                // a part's key, to be chosen once the tree has it
    double reading_since_ = 0.0;
    ConsistScene scene_;

    // The tree.
    std::set<std::string> opened_;
    char search_[96]{};
    struct Line {
        std::int32_t part;
        std::int32_t depth;
        bool open;
    };
    std::vector<Line> lines_;
    std::string lines_key_;
    std::uint64_t tree_count_ = 0; // trees taken: the lines are of the last
    std::string chosen_;           // a part's key ("" the whole car)
    std::int32_t chosen_part_ = -1;
    bool to_chosen_ = false; // the tree scrolls to it

    // The picture.
    Shown shown_ = Shown::outside;
    Eye outside_, inside_;
    std::vector<std::int32_t> outlined_, gear_;
    bool outlined_cab_ = false, outlined_load_ = false;
    std::string outlined_point_;
    glm::vec3 box_low_{1.0f}, box_high_{-1.0f};
    glm::vec3 whole_low_{1.0f}, whole_high_{-1.0f}; // the choice with all that is under it
    std::uint64_t mark_key_ = 0;
    bool dragged_ = false;
    // The coupling planes: shown with the same car coupled at both ends;
    // the one held and how far from its plane it was taken hold of.
    bool planes_ = false;
    int plane_held_ = 0; // 1 the front's, -1 the rear's
    bool plane_dropped_ = false; // given up by Esc, the button still down
    float plane_grab_ = 0.0f, plane_length_ = 0.0f;
    // The chosen part while it is moved: by the gizmo, or its numbers in the
    // Inspector (`typing_`); into the project once let go.
    std::optional<formats::CarPlace> moved_;
    bool typing_ = false;
    char name_text_[128]{}; // the chosen point's name while it is typed
    std::string name_of_;
    char node_search_[64]{};
    // Where the click that chose the part met the body: the node, the point
    // in the car. For a mirror's mark: the face there.
    std::optional<std::pair<std::int32_t, std::array<float, 3>>> clicked_;
    bool gizmo_over_ = false, gizmo_held_ = false, gizmo_turns_ = false;
    bool eye_held_ = false; // the picture's own drag, the eye's
    glm::mat4 gizmo_from_{1.0f}, gizmo_pivot_{1.0f}, gizmo_now_{1.0f};
    float width_ = 1.0f, height_ = 1.0f;
    ConsistViewShown last_;
    bool drawn_ = false, held_ = false;
    double unseen_since_ = 0.0;
};

} // namespace openrts::editor

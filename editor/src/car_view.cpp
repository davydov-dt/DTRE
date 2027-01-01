// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "car_view.hpp"

#include <openrts/assets/car_model.hpp>
#include <openrts/assets/model_import.hpp>
#include <openrts/core/core.hpp>
#include <openrts/editor/car_eye.hpp>
#include <openrts/ui/game_view.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include <imgui.h>
#include <imgui_internal.h>
#include <ImGuizmo.h>

#include <algorithm>
#include <cfloat>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <utility>

namespace openrts::editor {

using ui::tr;
using ui::trf;
namespace json5 = core::json5;
namespace look = ui::look;

namespace {

constexpr const char* tree_id = "###inspector_tree";
constexpr const char* studio_id = "###editor_consist_studio";
constexpr std::string_view points_group = "car/points"; // of the tree
constexpr double held_unseen = 8.0; // the picture's models are kept this long after it was last shown, s
constexpr float nearest = 0.35f, farthest = 160.0f; // the eye from what it looks at, m

[[nodiscard]] glm::vec3 to_glm(const std::array<float, 3>& v) {
    return {v[0], v[1], v[2]};
}

[[nodiscard]] look::Icon icon_of(const CarPartKind kind) {
    using look::Icon;
    switch (kind) {
    case CarPartKind::car: return Icon::train;
    case CarPartKind::model: return Icon::cube;
    case CarPartKind::group: return Icon::folder;
    case CarPartKind::bogie: return Icon::layers;
    case CarPartKind::axle: return Icon::pivot;
    case CarPartKind::pantograph: return Icon::plug;
    case CarPartKind::door: return Icon::crossing;
    case CarPartKind::lamp: return Icon::light;
    case CarPartKind::mirror: return Icon::image;
    case CarPartKind::point: return Icon::pin;
    case CarPartKind::coupler: return Icon::magnet;
    case CarPartKind::fitting: return Icon::track;
    case CarPartKind::chair: return Icon::pin;
    case CarPartKind::control: return Icon::sliders;
    case CarPartKind::instrument: return Icon::clock;
    case CarPartKind::window: return Icon::tile;
    case CarPartKind::light: return Icon::light;
    case CarPartKind::room: return Icon::grid;
    case CarPartKind::seat: return Icon::pin;
    case CarPartKind::node: return Icon::object;
    }
    return Icon::object;
}

[[nodiscard]] const char* shown_key(const CarViewAsk::Shown shown) {
    switch (shown) {
    case CarViewAsk::Shown::outside: return "outside";
    case CarViewAsk::Shown::cab: return "cab";
    case CarViewAsk::Shown::section: return "section";
    }
    return "";
}

// Text on the picture: a dark plate under it.
void plate_text(ImDrawList* draw, const ImVec2 at, const char* text) {
    const auto size = ImGui::CalcTextSize(text);
    const float pad = ImGui::GetFontSize() * 0.3f;
    draw->AddRectFilled({at.x - pad, at.y - pad * 0.5f}, {at.x + size.x + pad, at.y + size.y + pad * 0.5f}, look::u32(look::colour::base, 0.72f), pad);
    draw->AddText(at, look::u32(look::colour::text), text);
}

[[nodiscard]] std::uint64_t mixed(std::uint64_t seed, const std::uint64_t value) {
    seed ^= value + 0x9E3779B97F4A7C15ull + (seed << 6) + (seed >> 2);
    return seed;
}

// A node of the body by its other key: once marked a mirror it is one of
// the mirrors, no more it is a node again ("" neither).
[[nodiscard]] std::string as_mirror_or_not(const std::string_view key) {
    constexpr std::string_view node = "node:0:", mirror = "mirror:";
    if (key.starts_with(node)) return std::string(mirror) + std::string(key.substr(node.size()));
    if (key.starts_with(mirror)) return std::string(node) + std::string(key.substr(mirror.size(), key.find('#') - mirror.size()));
    return {};
}

// Who has the place of a part the car's own data say nothing of; null: it
// has none, or it is said elsewhere (a coupler's: the car's length).
[[nodiscard]] const char* placed_by(const CarTree& tree, const CarPart& part) {
    switch (part.kind) {
    case CarPartKind::car:
    case CarPartKind::model:
    case CarPartKind::group:
    case CarPartKind::coupler: return nullptr;
    default: break;
    }
    const bool of_model = !part.nodes.empty() && part.model >= 0 && tree.models[static_cast<std::size_t>(part.model)].role != CarModel::Role::object;
    return !of_model ? tr("Placed by the model's .sd: only shown here") : tr("Stands in the model itself: only shown here");
}

// A place for MCP: its six numbers, what the files have when it is another.
[[nodiscard]] json5::Value place_json(const CarDataModel::Standing& standing) {
    const auto numbers = [](const formats::CarPlace& place) {
        auto out = mcp::object_value();
        for (const auto& [name, value] : {std::pair{"x", place.x}, std::pair{"y", place.y}, std::pair{"z", place.z}, std::pair{"yaw", place.yaw}, std::pair{"pitch", place.pitch}, std::pair{"roll", place.roll}})
            mcp::set_member(out, name, mcp::number_value(std::round(static_cast<double>(value) * 1e4) / 1e4));
        return out;
    };
    auto out = numbers(standing.now);
    if (standing.changed) mcp::set_member(out, "file", numbers(standing.file));
    return out;
}

[[nodiscard]] std::string companion_name(const StockItem& item) {
    return core::fold_case(formats::wagon_override_path(item.folder, item.name, item.engine).str());
}

} // namespace

CarView::~CarView() {
    if (cancel_) *cancel_ = true;
    if (reading_.valid()) reading_.wait();
    for (auto& one : left_)
        if (one.valid()) one.wait();
}

// The car read

void CarView::update(CarViewFrame frame) {
    frame_ = std::move(frame);
    std::erase_if(left_, [](auto& one) { return !one.valid() || one.wait_for(std::chrono::seconds(0)) == std::future_status::ready; });
    if (!item_) return;
    if (reading_.valid() && reading_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) took_tree(reading_.get());
    // The cars and what the data place on them stand by the data of now,
    // whatever is still being read.
    if (frame_.data && placed_revision_ != frame_.data->revision()) {
        place_cars();
        if (tree_ && stand_parts(*tree_, frame_.data->car(*item_))) mark_chosen();
    }
    if (!frame_.data || !frame_.held || reading_.valid()) return;
    // The project's data of it changed, or the game's files are others (a
    // route's own): read again, the old tree stays till then.
    const bool other_files = read_files_ != frame_.held.get();
    // A model of a point that was not there: the project was built since.
    const bool awaited = tree_ && read_generation_ != frame_.held->generation() &&
                         std::any_of(tree_->models.begin(), tree_->models.end(), [](const CarModel& model) { return model.role == CarModel::Role::point && !model.ok(); });
    if (tree_ && !other_files && !awaited && read_revision_ == frame_.data->revision()) return;
    const auto of_project = frame_.data->companions();
    read_revision_ = frame_.data->revision();
    std::string now = frame_.route + "\n";
    for (const auto& [path, bytes] : of_project)
        if (core::fold_case(path) == companion_name(*item_)) now += bytes;
    if (tree_ && !other_files && !awaited && now == read_data_) return;
    read_files_ = frame_.held.get();
    read_generation_ = frame_.held->generation();
    read_data_ = std::move(now);
    read_aside();
}

void CarView::read_aside() {
    const auto& car = frame_.data->car(*item_);
    cancel_ = std::make_shared<std::atomic<bool>>(false);
    if (!tree_) reading_since_ = ImGui::GetTime();
    reading_ = std::async(std::launch::async, [files = frame_.held, item = *item_, car, cancel = cancel_, route = core::VirtualPath::parse(frame_.route).value_or(core::VirtualPath{})] {
        return read_car_tree(*files, item, car, cancel.get(), route);
    });
    place_cars();
}

// Its picture: the one car on the track; while its coupling planes are
// shown, the same car coupled at both its ends.
void CarView::place_cars() {
    const auto& car = frame_.data->car(*item_);
    placed_revision_ = frame_.data->revision();
    ConsistSceneCar placed;
    placed.engine = item_->engine;
    placed.folder = item_->folder;
    placed.name = item_->name;
    placed.read = car.ok();
    placed.model = true;
    placed.length = plane_held_ != 0 ? plane_length_ : car.ok() && car.length > 0.5f ? (std::min)(car.length, consist_longest_car) : consist_unread_length;
    const std::size_t count = planes_ && car.ok() ? 3 : 1;
    scene_ = {};
    scene_.length = placed.length * static_cast<float>(count);
    for (std::size_t i = 0; i < count; ++i) {
        placed.index = i;
        placed.front = placed.length * static_cast<float>(i);
        placed.rear = placed.front + placed.length;
        scene_.cars.push_back(placed);
    }
    scene_.key = mixed(mixed(std::hash<std::string>{}(companion_name(*item_)), static_cast<std::uint64_t>(std::lround(placed.length * 10000.0f))), count) | 1u;
}

void CarView::took_tree(CarTree tree) {
    const bool first = !tree_;
    tree_ = std::move(tree);
    ++tree_count_;
    if (frame_.data) (void)stand_parts(*tree_, frame_.data->car(*item_)); // moved while it was read
    if (first) {
        opened_ = {"car"};
        place_eyes();
    }
    gear_.clear();
    for (const auto& part : tree_->parts)
        if ((part.kind == CarPartKind::bogie || part.kind == CarPartKind::axle) && part.model >= 0 && tree_->models[static_cast<std::size_t>(part.model)].role == CarModel::Role::body)
            for (const auto node : part.nodes) {
                const auto under = tree_->models[static_cast<std::size_t>(part.model)].branch(node);
                gear_.insert(gear_.end(), under.begin(), under.end());
            }
    std::sort(gear_.begin(), gear_.end());
    gear_.erase(std::unique(gear_.begin(), gear_.end()), gear_.end());
    if (shown_ == Shown::cab && !has_cab()) shown_ = Shown::outside;
    const auto was = chosen_;
    if (!wanted_.empty() && tree_->find(wanted_) >= 0) (void)choose(std::exchange(wanted_, {}));
    else if (!choose(was) && !choose(as_mirror_or_not(was))) (void)choose("");
}

void CarView::open(const StockItem& item) {
    if (item_ && core::fold_case(item_->folder + "/" + item_->name) == core::fold_case(item.folder + "/" + item.name) && item_->engine == item.engine) return;
    close();
    item_ = item;
    shown_ = Shown::outside;
    search_[0] = '\0';
}

void CarView::close() {
    if (cancel_) *cancel_ = true;
    if (reading_.valid()) left_.push_back(std::move(reading_));
    reading_ = {};
    item_.reset();
    planes_ = false;
    plane_held_ = 0;
    moved_.reset();
    typing_ = gizmo_over_ = gizmo_held_ = eye_held_ = false;
    tree_.reset();
    chosen_.clear();
    wanted_.clear();
    chosen_part_ = -1;
    outlined_.clear();
    scene_ = {};
    last_ = {};
}

bool CarView::has_cab() const {
    return tree_ && tree_->cab() >= 0 && tree_->seat && tree_->models[static_cast<std::size_t>(tree_->cab())].ok();
}

// The eye

// The eye from where it looks so that a box fills `share` of the picture,
// in its middle.
void CarView::fit(Eye& eye, const glm::vec3& low, const glm::vec3& high, const float share, const float closest) const {
    eye.target = 0.5f * (low + high);
    eye.distance = farthest;
    const float half_width = 0.5f * width_, half_height = 0.5f * height_;
    // Where the box is in the picture, -1..1; nothing: a corner is behind the eye.
    const auto seen = [&](const float distance) -> std::optional<glm::vec4> {
        const auto from = car_eye(eye.target, eye.yaw, eye.pitch, distance);
        glm::vec4 bounds{FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX};
        for (int corner = 0; corner < 8; ++corner) {
            const auto at = from.pixel({corner & 1 ? high.x : low.x, corner & 2 ? high.y : low.y, corner & 4 ? high.z : low.z}, width_, height_);
            if (!at) return std::nullopt;
            const float x = at->x / half_width - 1.0f, y = at->y / half_height - 1.0f;
            bounds = {(std::min)(bounds.x, x), (std::min)(bounds.y, y), (std::max)(bounds.z, x), (std::max)(bounds.w, y)};
        }
        return bounds;
    };
    for (int turn = 0; turn < 4; ++turn) {
        float near_by = closest, far_off = farthest;
        for (int i = 0; i < 24; ++i) {
            const float middle = 0.5f * (near_by + far_off);
            const auto box = seen(middle);
            const bool fits = box && (std::max)(box->z - box->x, box->w - box->y) <= 2.0f * share;
            (fits ? far_off : near_by) = middle;
        }
        eye.distance = far_off;
        const auto box = seen(eye.distance);
        if (!box) break;
        const auto from = car_eye(eye.target, eye.yaw, eye.pitch, eye.distance);
        const float metres = eye.distance * std::tan(0.5f * from.lens) / half_height;
        eye.target += from.right * (0.5f * (box->x + box->z) * half_width * metres) - from.up * (0.5f * (box->y + box->w) * half_height * metres);
    }
}

// A three quarter view of the whole car; the driver's own place, looking
// along the car out of the nearer end.
void CarView::place_eyes() {
    const float length = scene_.cars.empty() ? consist_unread_length : scene_.cars.front().length;
    outside_ = {.target = {0.0f, 1.9f, 0.0f}, .yaw = 0.72f, .pitch = 0.17f};
    glm::vec3 low{-1.55f, 0.0f, -0.5f * length}, high{1.55f, 3.6f, 0.5f * length};
    if (tree_ && !tree_->parts.empty() && tree_->parts.front().placed()) high.y = std::clamp(tree_->parts.front().high[1], 1.5f, 6.0f);
    fit(outside_, low, high, 0.84f, 3.0f);
    take_seat();
}

void CarView::take_seat() {
    if (!tree_ || !tree_->seat) return;
    inside_.target = to_glm(*tree_->seat);
    inside_.yaw = inside_.target.z >= 0.0f ? std::numbers::pi_v<float> : 0.0f;
    inside_.pitch = 0.16f;
    inside_.distance = 0.0f;
    if (!tree_->seat_ahead) return;
    const auto way = to_glm(*tree_->seat_ahead) - inside_.target;
    if (glm::length(way) < 0.05f) return;
    inside_.yaw = std::atan2(-way.x, -way.z);
    inside_.pitch = std::clamp(std::asin(-glm::normalize(way).y), -0.4f, 0.4f);
}

void CarView::show(const Shown shown) {
    if (shown == Shown::cab && !has_cab()) return;
    shown_ = shown;
}

void CarView::show_planes(const bool shown) {
    planes_ = shown;
    plane_held_ = 0;
    if (shown && shown_ == Shown::cab) shown_ = Shown::outside;
    if (item_ && frame_.data) place_cars();
}

// The planes a car touches its neighbours in: half its length from its
// middle, so both move together. Dragged along the car; the length goes
// into the project once let go. True: a plane has the mouse.
bool CarView::planes(const CarEye& seen, const ImVec2 corner, const bool hovered) {
    if (!planes_ || shown_ == Shown::cab || !tree_ || !tree_->ok() || !item_) return false;
    const auto& io = ImGui::GetIO();
    const auto* field = frame_.data->field(*item_, "length");
    const bool locked = !field || !frame_.data->locked(*item_).empty();
    const float length = scene_.cars.front().length;
    auto* draw = ImGui::GetWindowDrawList();
    const auto at = [&](const glm::vec3& point) -> std::optional<ImVec2> {
        const auto pixel = seen.pixel(point, width_, height_);
        if (!pixel) return std::nullopt;
        return ImVec2{corner.x + pixel->x, corner.y + pixel->y};
    };
    constexpr float grip = 1.06f; // the couplers' axis over the rails, m
    const float reach = look::px(13.0f);
    // Where along the car the pointer is, on the line of the couplers' axis.
    const auto along = [&]() -> std::optional<float> {
        const auto way = seen.ray(io.MousePos.x - corner.x, io.MousePos.y - corner.y, width_, height_);
        const glm::vec3 axis{0.0f, 0.0f, 1.0f}, between = seen.from - glm::vec3{0.0f, grip, 0.0f};
        const float b = glm::dot(way, axis), d = glm::dot(way, between), e = glm::dot(axis, between), under = 1.0f - b * b;
        if (under < 1e-4f) return std::nullopt; // looked at along it
        return (e - b * d) / under;
    };
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) plane_dropped_ = false;
    bool busy = plane_held_ != 0 || plane_dropped_;
    for (const int end : {1, -1}) {
        const float z = 0.5f * length * static_cast<float>(end);
        const auto centre = at({0.0f, grip, z});
        const auto a = at({-1.5f, 0.35f, z}), b = at({1.5f, 0.35f, z}), c = at({1.5f, 1.9f, z}), d = at({-1.5f, 1.9f, z});
        const auto out = at({0.0f, grip, z + 0.9f}), in = at({0.0f, grip, z - 0.9f});
        if (!centre || !a || !b || !c || !d || !out || !in) continue;
        const bool over = !busy && hovered && !locked && std::hypot(io.MousePos.x - centre->x, io.MousePos.y - centre->y) < reach;
        const bool held = plane_held_ == end, lit = over || held;
        const ImVec4 colour = lit ? look::colour::accent_hovered : look::colour::axis_z;
        draw->AddQuadFilled(*a, *b, *c, *d, look::u32(colour, lit ? 0.26f : 0.15f));
        draw->AddQuad(*a, *b, *c, *d, look::u32(colour, 0.95f), look::px(1.5f));
        if (!locked) {
            // The handle: along the car both ways.
            const float thick = look::px(lit ? 3.0f : 2.0f), tip = look::px(8.0f);
            for (const auto& to : {*out, *in}) {
                const ImVec2 way{to.x - centre->x, to.y - centre->y};
                const float far_off = std::hypot(way.x, way.y);
                if (far_off < tip * 1.5f) continue;
                const ImVec2 unit{way.x / far_off, way.y / far_off};
                const float shown = (std::min)(far_off, look::px(46.0f));
                const ImVec2 end_at{centre->x + unit.x * shown, centre->y + unit.y * shown};
                draw->AddLine(*centre, {end_at.x - unit.x * tip, end_at.y - unit.y * tip}, look::u32(colour), thick);
                draw->AddTriangleFilled(end_at, {end_at.x - unit.x * tip - unit.y * tip * 0.6f, end_at.y - unit.y * tip + unit.x * tip * 0.6f},
                                        {end_at.x - unit.x * tip + unit.y * tip * 0.6f, end_at.y - unit.y * tip - unit.x * tip * 0.6f}, look::u32(colour));
            }
            draw->AddCircleFilled(*centre, look::px(lit ? 7.0f : 5.5f), look::u32(colour));
            draw->AddCircle(*centre, look::px(lit ? 7.0f : 5.5f), look::u32(look::colour::base, 0.8f), 0, look::px(1.5f));
        }
        if (over) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            busy = true;
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
                if (const auto where = along()) {
                    plane_held_ = end;
                    plane_grab_ = *where - z;
                    plane_length_ = length;
                }
        }
    }
    if (plane_held_ != 0) {
        dragged_ = true; // the click chooses nothing
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            plane_held_ = 0;
            plane_dropped_ = true;
            place_cars();
        } else if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            if (const auto where = along()) {
                // By the centimetre; with Shift by the millimetre.
                const float step = io.KeyShift ? 0.001f : 0.01f;
                const float half = std::round((*where - plane_grab_) * static_cast<float>(plane_held_) / step) * step;
                const float now = std::clamp(2.0f * half, 1.0f, consist_longest_car);
                if (now != plane_length_) {
                    plane_length_ = now;
                    place_cars();
                }
            }
        } else {
            plane_held_ = 0;
            json5::Value value;
            value.kind = json5::Kind::number;
            value.number = std::round(static_cast<double>(plane_length_) * 1000.0) / 1000.0;
            const auto before = frame_.data->value(*item_, "length", false);
            if (before && std::abs(before->now.number - value.number) > 1e-4)
                if (const auto error = frame_.data->set(std::span(&*item_, 1), "length", value); !error.empty()) look::toast(look::Icon::error, error, look::Tone::bad);
            place_cars();
        }
    }
    // The length in words over the car's middle.
    if (const auto top = at({0.0f, 0.2f, 0.0f})) {
        const bool fine = std::abs(length * 100.0f - std::round(length * 100.0f)) > 0.03f; // set by the millimetre
        const auto text = fine ? trf("Length %.3f m: from plane to plane", static_cast<double>(length)) : trf("Length %.2f m: from plane to plane", static_cast<double>(length));
        const auto size = ImGui::CalcTextSize(text.c_str());
        plate_text(draw, {std::floor(top->x - size.x * 0.5f), std::floor((std::min)(top->y + size.y, corner.y + height_ - size.y * 3.2f))}, text.c_str());
    }
    return busy;
}

// What the car's own data place: a lamp, its second model, a point

const formats::CarAttach* CarView::point() const {
    return tree_ && item_ && frame_.data && chosen_part_ > 0 ? attach_of(frame_.data->car(*item_), chosen_) : nullptr;
}

glm::mat4 CarView::stands_by() const {
    const auto* one = point();
    return one ? tree_->frame_of(one->node) : glm::mat4{1.0f};
}

std::optional<CarDataModel::Standing> CarView::standing() const {
    if (!tree_ || !item_ || !frame_.data || chosen_part_ <= 0) return std::nullopt;
    return frame_.data->standing(*item_, chosen_);
}

void CarView::take_moved() {
    typing_ = false;
    const auto place = std::exchange(moved_, std::nullopt);
    if (!place || !tree_ || chosen_part_ <= 0) return;
    if (const auto error = frame_.data->stand(*item_, chosen_, *place, tree_->parts[static_cast<std::size_t>(chosen_part_)].name); !error.empty())
        look::toast(look::Icon::error, error, look::Tone::bad);
}

// The map's keys of the same tools.
void CarView::tool_keys() {
    if (!frame_.choose_tool) return;
    for (const auto& [key, tool] : {std::pair{ImGuiKey_Q, Tool::select}, std::pair{ImGuiKey_W, Tool::move}, std::pair{ImGuiKey_E, Tool::rotate}})
        if (ImGui::Shortcut(key)) frame_.choose_tool(tool), frame_.tool = tool;
}

// The chosen one's gizmo, the map's own: the arrows move it, the rings turn
// it, by the same steps, along the car's axes or its own.
void CarView::gizmo(const CarEye& seen, const ImVec2 corner) {
    const auto standing = this->standing();
    const bool tool = frame_.tool == Tool::move || frame_.tool == Tool::rotate;
    if (!standing || typing_ || (!tool && !gizmo_held_) || !frame_.data->locked(*item_).empty()) {
        gizmo_over_ = gizmo_held_ = false;
        return;
    }
    static constexpr Snapping none;
    const auto& snap = frame_.snap ? *frame_.snap : none;
    if (!gizmo_held_) {
        gizmo_turns_ = frame_.tool == Tool::rotate;
        gizmo_from_ = gizmo_pivot_ = stands_by() * car_place_matrix(standing->now);
        if (snap.space == Space::world)
            for (int k = 0; k < 3; ++k) gizmo_pivot_[k] = glm::mat4{1.0f}[k];
        gizmo_now_ = gizmo_pivot_;
    }
    // A lamp is the same however it leans about its own beam.
    const bool leans = standing->leans || snap.space == Space::world;
    const auto operation = !gizmo_turns_ ? ImGuizmo::TRANSLATE : ImGuizmo::OPERATION(ImGuizmo::ROTATE_X | ImGuizmo::ROTATE_Y | (leans ? ImGuizmo::ROTATE_Z : 0));
    const bool snapping = snap.on != ImGui::GetIO().KeyCtrl; // Ctrl: the other way
    const float step = gizmo_turns_ ? snap.rotate : snap.move, steps[3] = {step, step, step};
    const auto view = seen.view(), projection = seen.projection(width_, height_);
    ImGuizmo::SetOrthographic(false);
    ImGuizmo::SetDrawlist();
    ImGuizmo::SetRect(corner.x, corner.y, width_, height_);
    ImGuizmo::PushID(0x0ca27);
    if (gizmo_held_ && !moved_) {
        // Given up (Esc): it lets go of the button too.
        ImGuizmo::Enable(false);
        ImGuizmo::Enable(true);
        gizmo_held_ = gizmo_over_ = false;
        ImGuizmo::PopID();
        return;
    }
    ImGuizmo::Manipulate(&view[0][0], &projection[0][0], operation, snap.space == Space::world ? ImGuizmo::WORLD : ImGuizmo::LOCAL, &gizmo_now_[0][0], nullptr,
                         snapping ? steps : nullptr);
    const bool held = ImGuizmo::IsUsing();
    gizmo_over_ = ImGuizmo::IsOver();
    ImGuizmo::PopID();
    if (held) {
        dragged_ = true; // the click chooses nothing
        const auto place = car_place_of(glm::inverse(stands_by()) * gizmo_now_ * glm::inverse(gizmo_pivot_) * gizmo_from_);
        auto now = standing->now;
        if (gizmo_turns_) now.yaw = place.yaw, now.pitch = place.pitch, now.roll = standing->leans ? place.roll : now.roll;
        else now.x = place.x, now.y = place.y, now.z = place.z;
        moved_ = now;
    } else if (gizmo_held_) {
        take_moved();
    }
    gizmo_held_ = held;
}

// The lamps while one of them, or all of them, are chosen: a point at each,
// to be chosen by a click; the chosen one's glow in its size, or its beam.
// The part under the pointer, -1 none.
std::int32_t CarView::lamps(const CarEye& seen, const ImVec2 corner, const bool hovered) {
    if (!tree_ || !item_ || chosen_part_ <= 0) return -1;
    const auto& chosen = tree_->parts[static_cast<std::size_t>(chosen_part_)];
    const bool one = chosen.kind == CarPartKind::lamp;
    if (!one && (chosen.kind != CarPartKind::group || chosen.children.empty() || tree_->parts[static_cast<std::size_t>(chosen.children.front())].kind != CarPartKind::lamp)) return -1;
    const auto& lights = frame_.data->car(*item_).lights;
    auto* draw = ImGui::GetWindowDrawList();
    const auto at = [&](const glm::vec3& point) -> std::optional<ImVec2> {
        const auto pixel = seen.pixel(point, width_, height_);
        if (!pixel) return std::nullopt;
        return ImVec2{corner.x + pixel->x, corner.y + pixel->y};
    };
    std::vector<Dot> all;
    const auto& group = one ? tree_->parts[static_cast<std::size_t>(chosen.parent)] : chosen;
    for (const auto index : group.children) {
        const auto& part = tree_->parts[static_cast<std::size_t>(index)];
        const auto number = static_cast<std::size_t>(std::atoi(part.key.c_str() + part.key.find(':') + 1));
        if (part.kind != CarPartKind::lamp || number >= lights.size() || lights[number].states.empty()) continue;
        const auto& light = lights[number];
        const auto& state = light.states.front();
        const bool is_chosen = index == chosen_part_;
        const auto place = is_chosen && moved_ ? *moved_ : formats::light_place(light, state);
        const auto pixel = at({place.x, place.y, place.z});
        const ImVec4 colour{static_cast<float>(state.colour >> 16 & 255u) / 255.0f, static_cast<float>(state.colour >> 8 & 255u) / 255.0f, static_cast<float>(state.colour & 255u) / 255.0f, 1.0f};
        if (is_chosen) {
            // A ring facing the eye round a glow; a beam's cone, not longer
            // than an eye takes in at once.
            const auto stands = car_place_matrix(place);
            const auto middle = glm::vec3{stands[3]}, ahead = glm::vec3{stands[2]};
            const float length = std::clamp(state.radius, 0.5f, 2.4f);
            const float wide = light.type == 0 ? std::clamp(state.radius, 0.03f, 1.0f) : length * std::tan(glm::radians(std::clamp(state.angle, 4.0f, 60.0f)));
            const auto centre = light.type == 0 ? middle : middle + ahead * length;
            const auto side = light.type == 0 ? seen.right : glm::vec3{stands[0]}, over = light.type == 0 ? seen.up : glm::vec3{stands[1]};
            constexpr int steps = 32;
            std::vector<ImVec2> ring;
            for (int k = 0; k < steps; ++k) {
                const float turn = 2.0f * std::numbers::pi_v<float> * static_cast<float>(k) / static_cast<float>(steps);
                const auto rim = at(centre + (side * std::cos(turn) + over * std::sin(turn)) * wide);
                if (!rim) continue;
                ring.push_back(*rim);
                if (light.type != 0 && k % (steps / 4) == 0 && pixel) draw->AddLine(*pixel, *rim, look::u32(look::colour::accent_hovered, 0.75f), look::px(1.2f));
            }
            if (ring.size() == steps) draw->AddPolyline(ring.data(), steps, look::u32(look::colour::accent_hovered, 0.95f), ImDrawFlags_Closed, look::px(1.5f));
        }
        if (pixel) all.push_back({index, *pixel, colour});
    }
    return dots(all, hovered);
}

// The dots drawn, the one under the pointer lit: its part, -1 none.
std::int32_t CarView::dots(const std::vector<Dot>& all, const bool hovered) const {
    const auto& mouse = ImGui::GetIO().MousePos;
    std::int32_t under = -1;
    float nearest_one = look::px(9.0f);
    for (const auto& dot : all)
        if (const float far_off = std::hypot(mouse.x - dot.at.x, mouse.y - dot.at.y); hovered && dot.part != chosen_part_ && far_off < nearest_one) under = dot.part, nearest_one = far_off;
    auto* draw = ImGui::GetWindowDrawList();
    for (const auto& dot : all) {
        const bool lit = dot.part == under, is_chosen = dot.part == chosen_part_;
        const float size = look::px(lit ? 6.0f : 4.5f);
        draw->AddCircleFilled(dot.at, size + look::px(1.5f), look::u32(lit || is_chosen ? look::colour::accent_hovered : look::colour::base, 0.9f));
        draw->AddCircleFilled(dot.at, size, ImGui::GetColorU32(dot.colour));
    }
    if (under >= 0) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    return under;
}

// The points while one of them, or all of them, are chosen.
std::int32_t CarView::points(const CarEye& seen, const ImVec2 corner, const bool hovered) {
    if (!tree_ || !item_ || chosen_part_ <= 0) return -1;
    const auto& chosen = tree_->parts[static_cast<std::size_t>(chosen_part_)];
    const auto& group = chosen.kind == CarPartKind::point ? tree_->parts[static_cast<std::size_t>(chosen.parent)] : chosen;
    if (group.kind != CarPartKind::group || group.children.empty() || tree_->parts[static_cast<std::size_t>(group.children.front())].kind != CarPartKind::point) return -1;
    const auto& car = frame_.data->car(*item_);
    std::vector<Dot> all;
    for (const auto index : group.children) {
        const auto* one = attach_of(car, tree_->parts[static_cast<std::size_t>(index)].key);
        if (!one) continue;
        const auto stands = tree_->frame_of(one->node) * car_place_matrix(index == chosen_part_ && moved_ ? *moved_ : one->place);
        if (const auto pixel = seen.pixel(glm::vec3{stands[3]}, width_, height_)) all.push_back({index, {corner.x + pixel->x, corner.y + pixel->y}, one->model.empty() ? look::colour::text : look::colour::accent});
    }
    return dots(all, hovered);
}

// A model put on the car

std::string CarView::named_model(std::string model, std::string& out) const {
    std::replace(model.begin(), model.end(), '\\', '/');
    // What lies where the game looks for a car's models, by its name there
    // alone; what a build makes of a source, by the source's.
    for (const auto& folder : {"TRAINS/TRAINSET/" + item_->folder, std::string("TRAINS/OBJECTS"), std::string("GLOBAL/SHAPES"), frame_.route})
        if (!folder.empty() && model.size() > folder.size() + 1 && core::fold_case(model.substr(0, folder.size() + 1)) == core::fold_case(folder) + "/") {
            model.erase(0, folder.size() + 1);
            break;
        }
    if (!model.empty()) {
        if (assets::model_file(model) == assets::ModelFile::none) return trf("%s is not a model", model.c_str());
        // One not built yet is in the project's Content.
        const auto content = frame_.data->project() / "Content";
        std::error_code error;
        const auto route = core::VirtualPath::parse(frame_.route).value_or(core::VirtualPath{});
        const bool there = (frame_.vfs && !assets::car_model_path(*frame_.vfs, item_->folder, model, route).empty()) || std::filesystem::is_regular_file(content / core::utf8_path(model), error) ||
                           std::filesystem::is_regular_file(content / "SHAPES" / core::utf8_path(model), error);
        if (!there) return trf("The game does not find the model %s", model.c_str());
    }
    out = std::move(model);
    return {};
}

std::string CarView::put_model(std::string model, const glm::vec3& at) {
    if (!tree_ || !item_) return tr("The car is being read...");
    if (auto why = frame_.data->locked(*item_); !why.empty()) return why;
    formats::CarAttach made{.place = {at.x, at.y, at.z}, .shown = shown_ == Shown::cab ? formats::CarAttach::Shown::inside : formats::CarAttach::Shown::always};
    if (auto why = named_model(std::move(model), made.model); !why.empty()) return why;
    return add_point(std::move(made));
}

std::string CarView::add_point(formats::CarAttach made) {
    if (made.name.empty()) {
        const auto file = made.model.substr(made.model.rfind('/') + 1);
        made.name = frame_.data->free_attach_name(*item_, file.substr(0, file.rfind('.')));
    }
    if (auto why = frame_.data->put_attach(*item_, made, {}, trf("Put on the car: %s", made.name.c_str())); !why.empty()) return why;
    wanted_ = attach_key(formats::attach_name(made.name));
    if (frame_.choose_tool && frame_.tool != Tool::rotate) frame_.choose_tool(Tool::move), frame_.tool = Tool::move;
    return {};
}

void CarView::new_point() {
    if (const auto error = put_model({}, place_at(0.5f, 0.5f)); !error.empty()) look::toast(look::Icon::error, error, look::Tone::bad);
}

void CarView::delete_chosen() {
    const auto* one = point();
    if (!one || moved_) return;
    if (const auto error = frame_.data->take_attach(*item_, one->name); !error.empty()) look::toast(look::Icon::error, error, look::Tone::bad);
}

void CarView::look_at_chosen() {
    if (!tree_) return;
    if (chosen_part_ <= 0) {
        place_eyes();
        return;
    }
    const auto& part = tree_->parts[static_cast<std::size_t>(chosen_part_)];
    if (whole_low_.x > whole_high_.x) return;
    const auto low = whole_low_, high = whole_high_;
    const auto centre = 0.5f * (low + high);
    const float radius = (std::max)(0.5f * glm::length(high - low), 0.06f);
    if (part.inside && has_cab()) {
        shown_ = Shown::cab;
        // From where the driver sits, nearer to a small thing.
        const auto seat = to_glm(*tree_->seat);
        auto way = centre - seat;
        const float far_off = glm::length(way);
        if (far_off < 0.05f || (glm::all(glm::greaterThan(seat, low)) && glm::all(glm::lessThan(seat, high)))) {
            take_seat(); // all round the driver: the cab itself, its controls together
            return;
        }
        way /= far_off;
        const float wanted = std::clamp(radius / std::tan(0.5f * car_inside_lens) * 1.7f, 0.38f, far_off);
        inside_.target = centre - way * wanted;
        inside_.yaw = std::atan2(-way.x, -way.z);
        inside_.pitch = std::asin(std::clamp(-way.y, -1.0f, 1.0f));
        inside_.distance = 0.0f;
        return;
    }
    if (shown_ == Shown::cab) shown_ = Shown::outside;
    // From the side it is on; the roof's from above.
    const float half_length = 0.5f * (scene_.cars.empty() ? 14.0f : scene_.cars.front().length);
    const float along = centre.z / (std::max)(half_length, 1.0f), across = centre.x / 1.6f;
    const float side = std::abs(across) > 0.15f ? across : std::sin(outside_.yaw) >= 0.0f ? 0.6f : -0.6f;
    const float ahead = std::abs(along) > 0.92f ? along * 1.6f : along * 0.55f;
    outside_.yaw = std::atan2(side, ahead);
    const auto size = high - low;
    const bool flat = size.y < 0.1f * (std::min)(size.x, size.z); // a sheet: seen from its side it is a line
    outside_.pitch = centre.y > 3.4f || flat ? 0.55f : centre.y < 1.0f ? 0.03f : 0.14f;
    fit(outside_, low, high, 0.62f, 1.6f);
}

std::vector<bool> CarView::models_shown() const {
    std::vector<bool> shown;
    using Seen = formats::CarAttach::Shown;
    const bool within = shown_ == Shown::cab;
    for (const auto& model : tree_->models)
        shown.push_back(model.role == CarModel::Role::point ? shown_ == Shown::section || model.seen != (within ? Seen::outside : Seen::inside) : (model.role == CarModel::Role::cab) == within);
    return shown;
}

std::optional<CarHit> CarView::hit_at(const CarEye& seen, const float x, const float y) const {
    const auto way = seen.ray(x * width_, y * height_, width_, height_);
    const std::array<float, 3> origin{seen.from.x, seen.from.y, seen.from.z}, direction{way.x, way.y, way.z};
    if (shown_ == Shown::section && tree_->cab() >= 0) {
        // What is in the body stands before the body it is seen through.
        std::vector<bool> only(tree_->models.size(), false);
        only[static_cast<std::size_t>(tree_->cab())] = true;
        if (const auto hit = hit_car(*tree_, origin, direction, only)) return hit;
    }
    return hit_car(*tree_, origin, direction, models_shown());
}

std::int32_t CarView::part_at(const float x, const float y) const {
    if (!tree_) return -1;
    const auto& from = eye();
    const auto hit = hit_at(car_eye(from.target, from.yaw, from.pitch, from.distance), x, y);
    return hit ? tree_->part_of(hit->model, hit->node) : -1;
}

void CarView::click(const float x, const float y) {
    if (!tree_) return;
    const auto& from = eye();
    const auto seen = car_eye(from.target, from.yaw, from.pitch, from.distance);
    const auto hit = hit_at(seen, x, y);
    const auto under = hit ? tree_->part_of(hit->model, hit->node) : -1;
    (void)choose(under > 0 ? tree_->parts[static_cast<std::size_t>(under)].key : std::string());
    clicked_.reset();
    if (hit && under > 0 && tree_->models[static_cast<std::size_t>(hit->model)].role == CarModel::Role::body) {
        const auto at = seen.from + seen.ray(x * width_, y * height_, width_, height_) * hit->distance;
        clicked_.emplace(hit->node, std::array<float, 3>{at.x, at.y, at.z});
    }
}

glm::vec3 CarView::place_at(const float x, const float y) const {
    if (!tree_) return {};
    const auto& from = eye();
    const auto seen = car_eye(from.target, from.yaw, from.pitch, from.distance);
    const auto way = seen.ray(x * width_, y * height_, width_, height_);
    if (const auto hit = hit_at(seen, x, y)) return seen.from + way * hit->distance;
    if (shown_ == Shown::cab) return seen.from + way;
    const auto& whole = tree_->parts.front();
    const auto middle = whole.placed() ? 0.5f * (to_glm(whole.low) + to_glm(whole.high)) : glm::vec3{0.0f, 2.0f, 0.0f};
    const auto at = seen.from + way * (glm::dot(middle - seen.from, seen.ahead) / (std::max)(glm::dot(way, seen.ahead), 0.05f));
    const float half = 0.5f * (scene_.cars.empty() ? consist_unread_length : scene_.cars.front().length) + 2.0f;
    return glm::clamp(at, glm::vec3{-4.0f, 0.0f, -half}, glm::vec3{4.0f, 7.0f, half});
}

// The choice

bool CarView::choose(const std::string_view key) {
    if (key != chosen_) moved_.reset(), clicked_.reset(), typing_ = false;
    chosen_part_ = -1;
    chosen_ = std::string(key);
    if (!key.empty()) {
        if (!tree_) return false;
        chosen_part_ = tree_->find(key);
        if (chosen_part_ < 0) {
            chosen_.clear();
            mark_chosen();
            return false;
        }
        if (chosen_part_ == 0) chosen_.clear();
        for (auto up = tree_->parts[static_cast<std::size_t>(chosen_part_)].parent; up >= 0; up = tree_->parts[static_cast<std::size_t>(up)].parent)
            opened_.insert(tree_->parts[static_cast<std::size_t>(up)].key);
        to_chosen_ = true;
    }
    mark_chosen();
    return true;
}

std::int32_t CarView::chosen_lamp() const {
    constexpr std::string_view lamp = "lamp:";
    std::int32_t out = -1;
    if (item_ && chosen_.starts_with(lamp)) std::from_chars(chosen_.data() + lamp.size(), chosen_.data() + chosen_.size(), out);
    return out;
}

void CarView::escape() {
    if (plane_held_ != 0 || plane_dropped_) return; // planes() lets it go
    if (!moved_ && !gizmo_held_) {
        (void)choose("");
        return;
    }
    // The gizmo sees itself let go; a number's field too.
    moved_.reset();
    if (std::exchange(typing_, false)) ImGui::ClearActiveID();
}

// What the picture outlines for the choice: its nodes, a group's all its
// parts', a box for what has none.
void CarView::mark_chosen() {
    outlined_.clear();
    outlined_cab_ = outlined_load_ = false;
    outlined_point_.clear();
    box_low_ = whole_low_ = glm::vec3{1.0f};
    box_high_ = whole_high_ = glm::vec3{-1.0f};
    mark_key_ = mixed(tree_count_, std::hash<std::string>{}(chosen_));
    if (!tree_ || chosen_part_ <= 0) return;
    std::int32_t of_model = -1;
    std::vector<std::int32_t> work{chosen_part_};
    glm::vec3 low{FLT_MAX}, high{-FLT_MAX};
    while (!work.empty()) {
        const auto& part = tree_->parts[static_cast<std::size_t>(work.back())];
        work.pop_back();
        if (part.placed()) low = glm::min(low, to_glm(part.low)), high = glm::max(high, to_glm(part.high));
        const bool drawn_model = part.model >= 0 && tree_->models[static_cast<std::size_t>(part.model)].role != CarModel::Role::object;
        if (drawn_model && (of_model < 0 || of_model == part.model)) {
            const auto& model = tree_->models[static_cast<std::size_t>(part.model)];
            auto nodes = part.nodes;
            // A model whole.
            if (nodes.empty() && part.kind == CarPartKind::model)
                for (std::size_t n = 0; n < model.nodes.size(); ++n)
                    if (model.nodes[n].parent < 0) nodes.push_back(static_cast<std::int32_t>(n));
            if (!nodes.empty()) of_model = part.model;
            for (const auto node : nodes) {
                const auto under = model.branch(node);
                outlined_.insert(outlined_.end(), under.begin(), under.end());
            }
            if (!nodes.empty()) continue; // its parts are of them
        }
        for (const auto child : part.children) work.push_back(child);
    }
    std::sort(outlined_.begin(), outlined_.end());
    outlined_.erase(std::unique(outlined_.begin(), outlined_.end()), outlined_.end());
    if (of_model >= 0) {
        const auto role = tree_->models[static_cast<std::size_t>(of_model)].role;
        outlined_cab_ = role == CarModel::Role::cab;
        outlined_load_ = role == CarModel::Role::load;
        if (role == CarModel::Role::point)
            for (const auto& part : tree_->parts)
                if (part.model == of_model) outlined_point_ = part.key;
        const auto& nodes = tree_->models[static_cast<std::size_t>(of_model)].nodes;
        if (std::none_of(outlined_.begin(), outlined_.end(), [&](const std::int32_t node) { return nodes[static_cast<std::size_t>(node)].drawn(); })) outlined_.clear();
    }
    if (low.x <= high.x) whole_low_ = low, whole_high_ = high;
    // (A lamp and a point have their own marks: lamps(), points().)
    const auto& chosen = tree_->parts[static_cast<std::size_t>(chosen_part_)];
    const bool all_points = chosen.key == points_group;
    if (all_points) outlined_.clear(), outlined_point_.clear(); // each has its dot
    if (outlined_.empty() && !all_points && chosen.kind != CarPartKind::lamp && chosen.kind != CarPartKind::point && low.x <= high.x) box_low_ = low - glm::vec3{0.01f}, box_high_ = high + glm::vec3{0.01f};
}

// The tree

void CarView::fill_rows() {
    lines_.clear();
    if (!tree_ || tree_->parts.empty()) return;
    const std::string search = search_;
    std::vector<bool> found;
    if (!search.empty()) found = find_parts(*tree_, search);
    std::vector<std::pair<std::int32_t, std::int32_t>> work{{0, 0}};
    while (!work.empty()) {
        const auto [index, depth] = work.back();
        work.pop_back();
        const auto& part = tree_->parts[static_cast<std::size_t>(index)];
        const bool open = !part.children.empty() && (!search.empty() || opened_.contains(part.key));
        lines_.push_back({index, depth, open});
        if (!open) continue;
        for (auto child = part.children.rbegin(); child != part.children.rend(); ++child) {
            const auto& one = tree_->parts[static_cast<std::size_t>(*child)];
            if (one.key == points_group && one.children.empty() && !frame_.data->locked(*item_).empty()) continue; // none, and none can be made
            if (found.empty() || found[static_cast<std::size_t>(*child)]) work.push_back({*child, depth + 1});
        }
    }
    if (!found.empty() && !found.front()) lines_.clear();
}

void CarView::tree_row(const std::size_t row) {
    const auto line = lines_[row];
    const auto& part = tree_->parts[static_cast<std::size_t>(line.part)];
    ImGui::PushID(part.key.c_str());
    const float step = std::floor(ImGui::GetTreeNodeToLabelSpacing() * 0.72f); // whole pixels: a name's place is as wide as it is
    if (line.depth > 0) ImGui::Indent(step * static_cast<float>(line.depth));
    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth;
    const bool adds = part.key == points_group && frame_.data->locked(*item_).empty();
    if (adds) flags |= ImGuiTreeNodeFlags_AllowOverlap;
    if (part.children.empty()) flags |= ImGuiTreeNodeFlags_Leaf;
    if (line.part == chosen_part_ || (line.part == 0 && chosen_part_ < 0)) flags |= ImGuiTreeNodeFlags_Selected;
    ImGui::SetNextItemOpen(line.open);
    const bool open = ImGui::TreeNodeEx("##part", flags);
    if (open != line.open && !part.children.empty()) {
        if (open) opened_.insert(part.key);
        else opened_.erase(part.key);
    }
    if (ImGui::IsItemClicked(ImGuiMouseButton_Left) && !ImGui::IsItemToggledOpen()) {
        const std::string key = line.part == 0 ? std::string() : part.key;
        (void)choose(key);
        to_chosen_ = false; // it is under the pointer
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) look_at_chosen();
    }
    const bool broken = part.kind == CarPartKind::model && part.model >= 0 && !tree_->models[static_cast<std::size_t>(part.model)].ok();
    look::row_text(look::label(broken ? look::Icon::error : icon_of(part.kind), part.name.c_str()).c_str());
    // The files' own name for it only beside a whole name: the Inspector has it too.
    if (!part.note.empty()) {
        const float gap = look::px(8.0f), name_end = ImGui::GetItemRectMax().x;
        const auto* window = ImGui::GetCurrentWindow();
        if (broken) look::row_note(part.note.c_str(), look::Tone::bad);
        else if (name_end + window->Scroll.x + gap + ImGui::CalcTextSize(part.note.c_str()).x <= window->InnerClipRect.Max.x - look::px(2.0f)) look::row_note(part.note.c_str());
    }
    // Beside its whole name, or in the Inspector alone.
    const auto* window = ImGui::GetCurrentWindow();
    const std::string plus = std::string(look::glyph(look::Icon::plus)) + "##add";
    const float gap = look::px(8.0f), wide = ImGui::CalcTextSize(plus.c_str(), nullptr, true).x + 2.0f * ImGui::GetStyle().FramePadding.x;
    if (adds && ImGui::GetItemRectMax().x + window->Scroll.x + gap + wide <= window->InnerClipRect.Max.x) {
        ImGui::SameLine(0.0f, gap);
        if (ImGui::SmallButton(plus.c_str())) new_point();
    }
    if (line.depth > 0) ImGui::Unindent(step * static_cast<float>(line.depth));
    ImGui::PopID();
}

void CarView::draw_tree() {
    if (!item_) return;
    ui::dockable_next_window();
    const std::string title = std::string(tr("Hierarchy")) + tree_id;
    if (!ImGui::Begin(title.c_str())) {
        ImGui::End();
        return;
    }
    if (!tree_) {
        look::empty_state(look::Icon::train, item_->name.c_str(), frame_.held ? tr("The car is being read...") : tr("The game's files are not in yet."));
        ImGui::End();
        return;
    }
    if (!tree_->ok()) {
        look::empty_state(look::Icon::error, trf("%s is not read", item_->name.c_str()).c_str(), (tree_->error + "\n" + tr("The game shows no such car either: look at its file.")).c_str());
        ImGui::End();
        return;
    }
    if (ImGui::Shortcut(ImGuiKey_F)) look_at_chosen();
    if (ImGui::Shortcut(ImGuiKey_Delete)) delete_chosen();
    tool_keys();
    ImGui::SetNextItemWidth(-FLT_MIN);
    look::search_field("##car_parts", tr("Search among the car's parts"), search_, sizeof search_);
    if (ImGui::BeginChild("##car_tree", {0.0f, 0.0f}, ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar)) {
        fill_rows();
        if (lines_.empty()) look::empty_state(look::Icon::search, tr("Nothing found."), tr("Try a part of the name: door, lamp, axle."));
        int wanted = -1;
        if (std::exchange(to_chosen_, false))
            for (std::size_t i = 0; i < lines_.size(); ++i)
                if (lines_[i].part == chosen_part_) wanted = static_cast<int>(i);
        const float line = ImGui::GetTextLineHeightWithSpacing();
        if (wanted >= 0) {
            const float y = line * static_cast<float>(wanted), tall = ImGui::GetWindowHeight();
            if (y < ImGui::GetScrollY() || y + line > ImGui::GetScrollY() + tall) ImGui::SetScrollY((std::max)(0.0f, y - tall * 0.4f));
        }
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(lines_.size()), line);
        while (clipper.Step())
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) tree_row(static_cast<std::size_t>(i));
    }
    ImGui::EndChild();
    ImGui::End();
}

// The Studio

void CarView::picture_buttons() {
    const auto mode = [&](const Shown which, const look::Icon icon, const char* text, const bool first) {
        const look::ButtonLook how{.selected = shown_ == which};
        if (!first) ui::same_line_if_fits(look::button_width(icon, text, how));
        if (look::button(icon, text, how)) show(which);
    };
    mode(Shown::outside, look::Icon::eye, tr("Outside"), true);
    if (has_cab()) mode(Shown::cab, look::Icon::sliders, tree_ && tree_->item.engine ? tr("Cab") : tr("Salon"), false);
    mode(Shown::section, look::Icon::layers, tr("See-through"), false);
    if (tree_ && tree_->ok() && shown_ != Shown::cab) {
        const look::ButtonLook coupled{.selected = planes_};
        ui::same_line_if_fits(look::button_width(look::Icon::magnet, tr("Coupled"), coupled));
        if (look::button(look::Icon::magnet, tr("Coupled"), coupled)) show_planes(!planes_);
    }
    const look::ButtonLook to_chosen{.quiet = true, .enabled = chosen_part_ > 0 && whole_low_.x <= whole_high_.x};
    ui::same_line_if_fits(look::button_width(look::Icon::centre, tr("Show the chosen"), to_chosen));
    if (look::button(look::Icon::centre, tr("Show the chosen"), to_chosen)) look_at_chosen();
    const look::ButtonLook whole{.quiet = true};
    ui::same_line_if_fits(look::button_width(look::Icon::fullscreen, tr("Whole car"), whole));
    if (look::button(look::Icon::fullscreen, tr("Whole car"), whole)) {
        if (shown_ == Shown::cab) shown_ = Shown::outside;
        place_eyes();
    }
}

void CarView::picture() {
    auto& io = ImGui::GetIO();
    const float em = ImGui::GetFontSize();
    const auto room = ImGui::GetContentRegionAvail();
    width_ = std::floor((std::max)(room.x, em * 8.0f));
    height_ = std::floor((std::max)(room.y, em * 6.0f));
    // Over the gizmo's handles the left button is its own: ImGuizmo takes a
    // click only where no item is under the pointer.
    const bool to_gizmo = (gizmo_over_ || gizmo_held_) && !eye_held_ && !ImGui::IsMouseDown(ImGuiMouseButton_Right) && !ImGui::IsMouseDown(ImGuiMouseButton_Middle);
    if (to_gizmo) ImGui::Dummy({width_, height_});
    else ImGui::InvisibleButton("##car", {width_, height_}, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle | ImGuiButtonFlags_MouseButtonRight);
    const bool hovered = ImGui::IsItemHovered(), active = !to_gizmo && ImGui::IsItemActive();
    eye_held_ = active;
    const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    // A model from "Assets" held over the picture.
    std::string carried;
    bool let_go = false;
    if (tree_ && tree_->ok() && ImGui::BeginDragDropTarget()) {
        if (const auto* payload = ImGui::AcceptDragDropPayload("OPENRTS_ASSET", ImGuiDragDropFlags_AcceptBeforeDelivery | ImGuiDragDropFlags_AcceptNoDrawDefaultRect)) {
            carried.assign(static_cast<const char*>(payload->Data), static_cast<std::size_t>(payload->DataSize));
            let_go = payload->IsDelivery();
        }
        ImGui::EndDragDropTarget();
    }
    ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
    if (!to_gizmo && ImGui::IsItemActivated()) dragged_ = false;
    auto& eye = this->eye();
    const bool inside = shown_ == Shown::cab;
    const bool holds = plane_held_ != 0 || plane_dropped_; // a coupling plane has the mouse, not the eye
    const auto kept = [&](glm::vec3 at) {
        // Within the cab, and not far from the car.
        glm::vec3 low{-6.0f, -1.0f, -0.5f * scene_.length - 6.0f}, high{6.0f, 8.0f, 0.5f * scene_.length + 6.0f};
        if (inside && tree_ && tree_->cab() >= 0)
            for (const auto& part : tree_->parts)
                if (part.key == "cab" && part.placed()) low = to_glm(part.low), high = to_glm(part.high);
        return glm::clamp(at, low, high);
    };
    if (active && !holds && (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f)) {
        const auto button = ImGui::IsMouseDown(ImGuiMouseButton_Left) ? ImGuiMouseButton_Left : ImGui::IsMouseDown(ImGuiMouseButton_Right) ? ImGuiMouseButton_Right : ImGuiMouseButton_Middle;
        const auto travelled = ImGui::GetMouseDragDelta(button, io.MouseDragThreshold);
        if (travelled.x != 0.0f || travelled.y != 0.0f) dragged_ = true;
        if (button == ImGuiMouseButton_Left && !io.KeyShift) {
            if (inside) {
                // The head turned: what is under the pointer goes with it.
                const float turn = car_inside_lens / height_;
                eye.yaw -= io.MouseDelta.x * turn;
                eye.pitch = std::clamp(eye.pitch - io.MouseDelta.y * turn, -1.45f, 1.45f);
            } else {
                eye.yaw += io.MouseDelta.x * 0.008f;
                eye.pitch = std::clamp(eye.pitch + io.MouseDelta.y * 0.008f, -0.35f, 1.45f);
            }
        } else {
            const auto seen = car_eye(eye.target, eye.yaw, eye.pitch, eye.distance);
            const float metres = 2.0f * (inside ? 1.0f : eye.distance) * std::tan(0.5f * seen.lens) / height_;
            eye.target = kept(eye.target - seen.right * (io.MouseDelta.x * metres) + seen.up * (io.MouseDelta.y * metres));
        }
    }
    if (hovered && io.MouseWheel != 0.0f) {
        if (inside) eye.target = kept(eye.target + car_eye(eye.target, eye.yaw, eye.pitch, 0.0f).ahead * (io.MouseWheel * 0.12f));
        else eye.distance = std::clamp(eye.distance * std::exp(-io.MouseWheel * 0.15f), nearest, farthest);
    }

    ConsistViewShown shown;
    if (frame_.bridge && frame_.bridge->consist_view && !scene_.cars.empty()) {
        CarViewAsk car;
        car.shown = shown_;
        car.target = eye.target;
        car.gear = gear_;
        car.in_cab = outlined_cab_;
        car.in_load = outlined_load_;
        car.in_point = outlined_point_;
        car.outlined = outlined_;
        car.low = box_low_;
        car.high = box_high_;
        car.key = mark_key_;
        car.index = scene_.cars.size() / 2;
        if (moved_ && (chosen_ == "load" || point())) car.moved = chosen_, car.moved_at = *moved_;
        ConsistViewAsk ask;
        ask.kind = ConsistViewAsk::Kind::car;
        ask.car = &car;
        ask.scene = &scene_;
        ask.width = static_cast<int>(width_);
        ask.height = static_cast<int>(height_);
        ask.yaw = eye.yaw;
        ask.pitch = eye.pitch;
        ask.distance = eye.distance;
        const auto back = ImGui::GetStyleColorVec4(ImGuiCol_WindowBg);
        const auto& mark = look::colour::accent_hovered;
        ask.background[0] = back.x, ask.background[1] = back.y, ask.background[2] = back.z;
        ask.accent[0] = mark.x, ask.accent[1] = mark.y, ask.accent[2] = mark.z;
        shown = frame_.bridge->consist_view(ask);
    }
    last_ = shown;
    auto* draw = ImGui::GetWindowDrawList();
    const float rounding = look::px(5.0f);
    if (shown.texture) {
        draw->AddImageRounded(shown.texture, a, b, {0.0f, 0.0f}, {1.0f, 1.0f}, IM_COL32_WHITE, rounding);
    } else {
        draw->AddRectFilled(a, b, look::u32(look::colour::base), rounding);
        const char* text = tr("The game draws this picture: there is none here.");
        const auto size = ImGui::CalcTextSize(text);
        if (size.x + em < width_) draw->AddText({std::floor((a.x + b.x - size.x) * 0.5f), std::floor((a.y + b.y - size.y) * 0.5f)}, look::u32(look::colour::text_dim), text);
    }
    // The box of what has no drawn part of its own.
    if (box_low_.x <= box_high_.x) {
        const auto seen = car_eye(eye.target, eye.yaw, eye.pitch, eye.distance);
        std::array<std::optional<glm::vec2>, 8> at;
        for (int k = 0; k < 8; ++k) at[static_cast<std::size_t>(k)] = seen.pixel({k & 1 ? box_high_.x : box_low_.x, k & 2 ? box_high_.y : box_low_.y, k & 4 ? box_high_.z : box_low_.z}, width_, height_);
        draw->PushClipRect(a, b, true);
        for (int k = 0; k < 8; ++k)
            for (const int side : {1, 2, 4})
                if (const auto &one = at[static_cast<std::size_t>(k)], &other = at[static_cast<std::size_t>(k | side)]; (k & side) == 0 && one && other)
                    draw->AddLine({a.x + one->x, a.y + one->y}, {a.x + other->x, a.y + other->y}, look::u32(look::colour::accent_hovered, 0.55f), look::px(1.0f));
        draw->PopClipRect();
    }
    // Chosen by a click; what is under the pointer named.
    const bool clicked = !to_gizmo && ImGui::IsItemDeactivated() && !dragged_ && ImGui::IsMouseReleased(ImGuiMouseButton_Left);
    const bool twice = hovered && !to_gizmo && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
    draw->PushClipRect(a, b, true);
    const auto seen_from = car_eye(eye.target, eye.yaw, eye.pitch, eye.distance);
    const bool on_plane = planes(seen_from, a, hovered && !to_gizmo);
    const bool pointing = !on_plane && !to_gizmo && ((hovered && !active) || clicked || twice);
    auto lamp = lamps(seen_from, a, pointing);
    if (lamp < 0) lamp = points(seen_from, a, pointing);
    gizmo(seen_from, a);
    if (!carried.empty()) {
        const float x = (io.MousePos.x - a.x) / width_, y = (io.MousePos.y - a.y) / height_;
        const auto at = place_at(x, y);
        const auto locked = frame_.data->locked(*item_);
        if (const auto pixel = seen_from.pixel(at, width_, height_); pixel && locked.empty()) {
            const ImVec2 to{a.x + pixel->x, a.y + pixel->y};
            draw->AddCircle(to, look::px(9.0f), look::u32(look::colour::accent_hovered), 0, look::px(2.0f));
            draw->AddCircleFilled(to, look::px(3.0f), look::u32(look::colour::accent_hovered));
        }
        plate_text(draw, {a.x + em * 0.6f, b.y - em * 1.6f}, locked.empty() ? trf("Put it here: %s", carried.substr(carried.find_last_of("/\\") + 1).c_str()).c_str() : locked.c_str());
        if (let_go)
            if (const auto error = put_model(carried, at); !error.empty()) look::toast(look::Icon::error, error, look::Tone::bad);
    }
    draw->PopClipRect();
    const auto under = lamp >= 0 ? lamp : tree_ && pointing && !gizmo_over_ ? part_at((io.MousePos.x - a.x) / width_, (io.MousePos.y - a.y) / height_) : -1;
    if ((clicked && !on_plane) || (twice && under > 0)) {
        if (lamp < 0 && under > 0) click((io.MousePos.x - a.x) / width_, (io.MousePos.y - a.y) / height_);
        else (void)choose(under > 0 ? tree_->parts[static_cast<std::size_t>(under)].key : std::string());
    }
    if (twice && under > 0) look_at_chosen();
    if (!tree_ || shown.loading > 0 || reading_.valid()) {
        const std::string text = shown.loading > 0 ? trf("Models loading: %d", shown.loading) : std::string(tr("The car is being read..."));
        plate_text(draw, {a.x + em * 0.6f, a.y + em * 0.45f}, text.c_str());
    }
    if (!carried.empty()) return; // it says what it would do
    if (under > 0 && !active) plate_text(draw, {a.x + em * 0.6f, b.y - em * 1.6f}, tree_->parts[static_cast<std::size_t>(under)].name.c_str());
    else if (!active) {
        const bool can_move = frame_.tool != Tool::move && frame_.tool != Tool::rotate && standing() && frame_.data->locked(*item_).empty();
        const char* text = can_move ? tr("W: move it. E: turn it.") : inside ? tr("Drag: look round. Wheel: forward.") : tr("Drag: look round. Wheel: closer.");
        if (shown.texture) plate_text(draw, {a.x + em * 0.6f, b.y - em * 1.6f}, text);
        else draw->AddText({a.x + em * 0.6f, b.y - em * 1.6f}, look::u32(look::colour::text_dim), text);
    }
}

void CarView::draw_studio() {
    if (!item_) return;
    ui::dockable_next_window();
    ui::dock_next_beside("###editor_edit");
    ImGui::SetNextWindowSize({look::px(920.0f), look::px(560.0f)}, ImGuiCond_FirstUseEver);
    const std::string title = std::string(tr("Studio")) + studio_id;
    bool open = true;
    if (ImGui::Begin(title.c_str(), &open)) {
        drawn_ = true;
        if (ImGui::Shortcut(ImGuiKey_F)) look_at_chosen();
        if (ImGui::Shortcut(ImGuiKey_Delete)) delete_chosen();
        tool_keys();
        picture_buttons();
        picture();
    }
    ImGui::End();
    if (!open) close();
}

// The Inspector

// Where the chosen part stands, as the map's Inspector has an object's: the
// place, then the turns about the same axes (up and down, about the
// vertical, to its side).
void CarView::place_rows() {
    const auto standing = this->standing();
    const bool locked = !frame_.data->locked(*item_).empty();
    auto place = moved_ ? *moved_ : standing->now;
    const auto row = [&](const char* id, const char* label, const std::array<float*, 3>& numbers, const int count, const float speed, const char* format) {
        double values[3]{};
        for (std::size_t k = 0; k < 3; ++k) values[k] = std::abs(*numbers[k]) < 0.0005f ? 0.0 : static_cast<double>(*numbers[k]);
        const double before[3]{values[0], values[1], values[2]};
        look::form_wide(label);
        if (look::drag_axes(id, values, count, speed, format, locked)) {
            for (std::size_t k = 0; k < 3; ++k)
                if (values[k] != before[k]) *numbers[k] = static_cast<float>(values[k]);
            moved_ = place;
            typing_ = true;
        }
        if (typing_ && ImGui::IsItemDeactivated()) take_moved();
    };
    look::begin_form("##place", 0.40f);
    row("##at", tr("Stands at, m"), {&place.x, &place.y, &place.z}, 3, 0.005f, "%.3f");
    row("##turned", tr("Turned by, degrees"), {&place.pitch, &place.yaw, &place.roll}, standing->leans ? 3 : 2, 0.25f, "%.2f");
    look::end_form();
    if (!standing->changed || locked) return;
    const auto& name = tree_->parts[static_cast<std::size_t>(chosen_part_)].name;
    if (ImGui::SmallButton(look::label(look::Icon::undo, tr("Revert")).c_str())) {
        moved_.reset(), typing_ = false;
        if (const auto error = frame_.data->stand_back(*item_, chosen_, name); !error.empty()) look::toast(look::Icon::error, error, look::Tone::bad);
    }
    const auto& file = standing->file;
    const auto &now = standing->now;
    std::string was;
    char text[96];
    if (file.x != now.x || file.y != now.y || file.z != now.z) {
        std::snprintf(text, sizeof text, "%.3f  %.3f  %.3f", static_cast<double>(file.x), static_cast<double>(file.y), static_cast<double>(file.z));
        was = trf("in the file: %s", text);
    }
    if (file.yaw != now.yaw || file.pitch != now.pitch || file.roll != now.roll) {
        std::snprintf(text, sizeof text, standing->leans ? "%.2f\xC2\xB0  %.2f\xC2\xB0  %.2f\xC2\xB0" : "%.2f\xC2\xB0  %.2f\xC2\xB0", static_cast<double>(file.pitch), static_cast<double>(file.yaw), static_cast<double>(file.roll));
        was = was.empty() ? trf("in the file: %s", text) : was + "\n" + text;
    }
    // Beside the button where the numbers fit whole, else under it.
    ui::same_line_if_fits(ImGui::CalcTextSize(was.c_str()).x);
    ui::wrapped_hint(was.c_str());
}

formats::CarAttach CarView::moved_to(const formats::CarAttach& point, const std::string& node) const {
    auto out = point;
    out.node = node;
    out.place = car_place_of(glm::inverse(tree_->frame_of(node)) * tree_->frame_of(point.node) * car_place_matrix(point.place));
    return out;
}

std::string CarView::change_point(const std::string_view name, const formats::CarAttach& now, const std::string& step) {
    auto error = frame_.data->put_attach(*item_, now, name, step);
    if (const auto key = attach_key(formats::attach_name(now.name)); error.empty() && key != attach_key(name) && chosen_ == attach_key(name)) wanted_ = key;
    return error;
}

// The chosen point: its name, the model on it, when that is seen and what
// it moves with.
void CarView::point_rows() {
    const auto now = *point();
    const bool locked = !frame_.data->locked(*item_).empty();
    using Seen = formats::CarAttach::Shown;
    const auto change = [&](const formats::CarAttach& other, const std::string& step) {
        const auto error = change_point(now.name, other, step);
        if (error.empty()) return;
        look::toast(look::Icon::error, error, look::Tone::bad);
        name_of_.clear(); // as it is, not as it was typed
    };
    ImGui::BeginDisabled(locked);
    look::begin_form("##point", 0.40f);
    look::form_row(tr("Name"));
    if (name_of_ != now.name) std::snprintf(name_text_, sizeof name_text_, "%s", now.name.c_str()), name_of_ = now.name;
    ImGui::InputText("##name", name_text_, sizeof name_text_);
    if (ImGui::IsItemDeactivatedAfterEdit() && now.name != name_text_) {
        auto other = now;
        other.name = name_text_;
        change(other, trf("Renamed: %s", now.name.c_str()));
    }
    look::form_row(tr("Model"));
    const auto file = now.model.substr(now.model.find_last_of("/\\") + 1);
    const float cross = now.model.empty() || locked ? 0.0f : ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x;
    ImGui::PushStyleColor(ImGuiCol_Text, now.model.empty() ? look::colour::text_dim : look::colour::text);
    ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, {0.0f, 0.5f});
    ImGui::Button((now.model.empty() ? std::string(tr("Drag one here")) : file + "##model").c_str(), {(std::max)(ImGui::GetContentRegionAvail().x - cross, look::px(24.0f)), 0.0f});
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    if (!locked && ImGui::BeginDragDropTarget()) {
        if (const auto* payload = ImGui::AcceptDragDropPayload("OPENRTS_ASSET")) {
            auto other = now;
            const auto error = named_model(std::string(static_cast<const char*>(payload->Data), static_cast<std::size_t>(payload->DataSize)), other.model);
            if (error.empty()) change(other, trf("Another model: %s", now.name.c_str()));
            else look::toast(look::Icon::error, error, look::Tone::bad);
        }
        ImGui::EndDragDropTarget();
    }
    if (cross > 0.0f) {
        ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
        if (ImGui::Button((std::string(look::glyph(look::Icon::close)) + "##no_model").c_str(), {ImGui::GetFrameHeight(), 0.0f})) {
            auto other = now;
            other.model.clear();
            change(other, trf("Without a model: %s", now.name.c_str()));
        }
    }
    look::form_row(tr("Seen"));
    const std::pair<Seen, const char*> seen[] = {{Seen::always, tr("always")}, {Seen::outside, tr("from outside only")}, {Seen::inside, tr("from inside only")}};
    if (ImGui::BeginCombo("##seen", seen[static_cast<std::size_t>(now.shown)].second)) {
        for (const auto& [which, name] : seen)
            if (ImGui::Selectable(name, which == now.shown) && which != now.shown) {
                auto other = now;
                other.shown = which;
                change(other, trf("When it is seen: %s", now.name.c_str()));
            }
        ImGui::EndCombo();
    }
    look::form_row(tr("Moves with"));
    if (ImGui::BeginCombo("##node", now.node.empty() ? tr("the car") : now.node.c_str(), ImGuiComboFlags_HeightLarge)) {
        if (ImGui::IsWindowAppearing()) node_search_[0] = '\0', ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(-FLT_MIN);
        look::search_field("##nodes", tr("Search among the car's parts"), node_search_, sizeof node_search_);
        const auto wanted = core::fold_case(node_search_);
        std::set<std::string> listed;
        // The same place in the car, by the other's numbers.
        const auto one = [&](const std::string& node, const std::string& name) {
            if (!listed.insert(core::fold_case(node)).second || core::fold_case(name + " " + node).find(wanted) == std::string::npos) return;
            const bool is_now = core::fold_case(node) == core::fold_case(now.node);
            if (!ImGui::Selectable((name + "##" + node).c_str(), is_now) || is_now) return;
            change(moved_to(now, node), trf("Moves with another part: %s", now.name.c_str()));
        };
        one({}, tr("the car"));
        for (const auto& part : tree_->parts) {
            const bool moves = part.kind == CarPartKind::bogie || part.kind == CarPartKind::axle || part.kind == CarPartKind::pantograph || part.kind == CarPartKind::door || part.kind == CarPartKind::fitting;
            if (!moves || part.model != 0 || part.nodes.empty()) continue;
            const auto& node = tree_->models.front().nodes[static_cast<std::size_t>(part.nodes.front())].name;
            if (!node.empty()) one(node, part.name + " (" + node + ")");
        }
        if (!tree_->models.empty())
            for (const auto& node : tree_->models.front().nodes)
                if (!node.name.empty()) one(node.name, node.name);
        ImGui::EndCombo();
    }
    look::end_form();
    ImGui::EndDisabled();
}

std::int32_t CarView::mirror_node() const {
    if (!tree_ || chosen_part_ <= 0) return -1;
    const auto& part = tree_->parts[static_cast<std::size_t>(chosen_part_)];
    if (part.model < 0 || tree_->models[static_cast<std::size_t>(part.model)].role != CarModel::Role::body) return -1;
    // A click chooses the whole body, or a node over the one it met.
    if (clicked_) return clicked_->first;
    return (part.kind == CarPartKind::mirror || part.kind == CarPartKind::node) && !part.nodes.empty() ? part.nodes.front() : -1;
}

std::string CarView::mark_mirror(const bool mirror) {
    const auto node = mirror_node();
    if (node < 0) return tr("Click the glass in the picture or choose its node");
    const auto& part = tree_->parts[static_cast<std::size_t>(chosen_part_)];
    formats::CarMirror mark{.node = tree_->models[static_cast<std::size_t>(part.model)].nodes[static_cast<std::size_t>(node)].name, .mirror = mirror};
    if (mark.node.empty()) return tr("The node has no name");
    // One face: of the mirror chosen, or the one clicked; else all the node.
    if (part.glass) {
        mark.at = part.glass;
    } else if (clicked_) {
        mark.at = face_centre(tree_->models[static_cast<std::size_t>(part.model)], node, clicked_->second);
        if (!mark.at) return tr("There is no flat face there");
    }
    const auto error = frame_.data->mark_mirror(*item_, mark);
    if (error.empty() && mirror && part.kind != CarPartKind::mirror) wanted_ = mirror_key(node);
    return error;
}

std::string CarView::unmark_mirror() {
    const auto node = mirror_node();
    if (node < 0) return tr("Click the glass in the picture or choose its node");
    const auto model = tree_->parts[static_cast<std::size_t>(chosen_part_)].model;
    return frame_.data->unmark_mirrors(*item_, tree_->models[static_cast<std::size_t>(model)].nodes[static_cast<std::size_t>(node)].name);
}

void CarView::mirror_rows() {
    const auto node = mirror_node();
    if (node < 0 || !frame_.data->locked(*item_).empty()) return;
    const auto& part = tree_->parts[static_cast<std::size_t>(chosen_part_)];
    const auto& name = tree_->models[static_cast<std::size_t>(part.model)].nodes[static_cast<std::size_t>(node)].name;
    const auto& marks = frame_.data->car(*item_).mirrors;
    const bool marked = std::any_of(marks.begin(), marks.end(), [&](const formats::CarMirror& one) { return core::fold_case(one.node) == core::fold_case(name); });
    const auto said = [](const std::string& error) {
        if (!error.empty()) look::toast(look::Icon::error, error, look::Tone::bad);
    };
    const bool mirror = part.kind == CarPartKind::mirror;
    if (!mirror) {
        look::begin_form("##mirror", 0.40f);
        look::form_row(tr("Mirror"), marked);
        ImGui::TextUnformatted(clicked_ ? tr("no: the face clicked") : tr("no: the whole node"));
        look::end_form();
    }
    const char* label = mirror ? tr("Not a mirror") : tr("This is a mirror");
    const auto icon = mirror ? look::Icon::close : look::Icon::image;
    if (look::button(icon, label)) said(mark_mirror(!mirror));
    if (!marked) return;
    ui::same_line_if_fits(look::button_width(look::Icon::undo, tr("As found"), {.quiet = true}));
    if (look::button(look::Icon::undo, tr("As found"), {.quiet = true})) said(unmark_mirror());
}

bool CarView::draw_part() {
    if (!tree_ || chosen_part_ <= 0 || !frame_.panel) return false;
    const auto& part = tree_->parts[static_cast<std::size_t>(chosen_part_)];
    if (look::begin_card("car_part", part.name.c_str(), icon_of(part.kind))) {
        // A model that can be chosen here is said once: the choice, its
        // whole path under it.
        const std::string path = part.kind == CarPartKind::model && part.model >= 0 && !part.fields.empty() && frame_.panel->can_change(*item_, part.fields.front())
                                     ? tree_->models[static_cast<std::size_t>(part.model)].path.str()
                                     : std::string();
        const bool of_point = part.kind == CarPartKind::point;
        if (of_point) {
            if (point()) point_rows();
            for (const auto& [name, value] : part.facts) {
                // A file of the project's not built yet is no mistake.
                const auto* one = point();
                std::error_code error;
                if (name == tr("Not shown") && one && std::filesystem::is_regular_file(frame_.data->project() / "Content" / core::utf8_path(one->model), error)) look::note(look::Icon::info, tr("The model is not built yet"), look::Tone::neutral);
                else if (name == tr("Not shown") || name == tr("Moves with")) look::note(look::Icon::error, value.c_str(), look::Tone::bad);
            }
        }
        if (!part.note.empty() && path.empty() && !of_point) look::hint(part.note.c_str());
        if (!part.facts.empty() && !of_point) {
            look::begin_form("##facts", 0.40f);
            for (const auto& [name, value] : part.facts) {
                if (!path.empty() && value == path) continue;
                look::form_row(name.c_str());
                wrapped_path(value);
            }
            look::end_form();
        }
        if (!part.fields.empty()) frame_.panel->draw_part(std::span(&*item_, 1), part.fields, path);
        if (standing()) place_rows();
        else if (const auto* by = placed_by(*tree_, part)) look::hint(by);
        mirror_rows();
        if (part.key == points_group && frame_.data->locked(*item_).empty()) {
            if (part.children.empty()) look::hint(tr("Drag a model from \"Assets\" onto the car"));
            if (look::button(look::Icon::plus, tr("New point"))) new_point();
            ui::same_line_if_fits(look::button_width(look::Icon::centre, tr("Show the chosen")));
        }
        // (An empty group has nothing to look at.)
        if (whole_low_.x <= whole_high_.x) {
            if (look::button(look::Icon::centre, tr("Show the chosen"))) look_at_chosen();
            ui::same_line_if_fits(look::button_width(look::Icon::none, tr("To the whole car"), {.quiet = true}));
        }
        if (look::button(look::Icon::none, tr("To the whole car"), {.quiet = true})) (void)choose("");
        if (of_point && point() && frame_.data->locked(*item_).empty()) {
            const look::ButtonLook how{.quiet = true, .key = "Del"};
            ui::same_line_if_fits(look::button_width(look::Icon::trash, tr("Delete"), how));
            if (look::button(look::Icon::trash, tr("Delete"), how)) delete_chosen();
        }
    }
    look::end_card();
    return true;
}

void CarView::end_frame() {
    // A number let go by its window going away.
    if (typing_ && !ImGui::IsAnyItemActive()) take_moved();
    const bool drawn = std::exchange(drawn_, false);
    if (!drawn && gizmo_held_) gizmo_held_ = gizmo_over_ = false, moved_.reset();
    if (drawn) {
        held_ = true;
        unseen_since_ = ImGui::GetTime();
        return;
    }
    last_ = {};
    if (!held_ || (item_ && ImGui::GetTime() - unseen_since_ < held_unseen)) return;
    held_ = false;
    if (frame_.bridge && frame_.bridge->car_view_close) frame_.bridge->car_view_close();
}

std::string CarView::status() const {
    if (!item_) return {};
    const std::string car = item_->name + (item_->engine ? ".eng" : ".wag");
    return tree_ && chosen_part_ > 0 ? car + ": " + tree_->parts[static_cast<std::size_t>(chosen_part_)].name : car;
}

// MCP

std::string CarView::state_json() const {
    auto state = mcp::object_value();
    if (!item_) {
        mcp::set_member(state, "car", mcp::string_value(""));
        return json5::write(state, {.strict = true});
    }
    mcp::set_member(state, "car", mcp::string_value(item_->folder + "/" + item_->name + (item_->engine ? ".eng" : ".wag")));
    mcp::set_member(state, "reading", mcp::boolean_value(!tree_ || reading_.valid()));
    if (tree_) {
        if (!tree_->ok()) mcp::set_member(state, "error", mcp::string_value(tree_->error));
        mcp::set_member(state, "parts", mcp::number_value(static_cast<double>(tree_->parts.size())));
        mcp::set_member(state, "cab", mcp::boolean_value(has_cab()));
    }
    mcp::set_member(state, "chosen", mcp::string_value(chosen_));
    if (const auto stands = standing()) mcp::set_member(state, "place", place_json(*stands));
    mcp::set_member(state, "shown", mcp::string_value(shown_key(shown_)));
    mcp::set_member(state, "coupled", mcp::boolean_value(planes_));
    const auto& eye = this->eye();
    mcp::set_member(state, "yaw", mcp::number_value(eye.yaw));
    mcp::set_member(state, "pitch", mcp::number_value(eye.pitch));
    mcp::set_member(state, "distance", mcp::number_value(eye.distance));
    auto target = mcp::array_value();
    for (int k = 0; k < 3; ++k) target.items.push_back(mcp::number_value(eye.target[k]));
    mcp::set_member(state, "target", std::move(target));
    mcp::set_member(state, "width", mcp::number_value(width_));
    mcp::set_member(state, "height", mcp::number_value(height_));
    mcp::set_member(state, "picture", mcp::boolean_value(last_.texture != ImTextureID{}));
    mcp::set_member(state, "loading", mcp::number_value(last_.loading));
    mcp::set_member(state, "memory_bytes", mcp::number_value(static_cast<double>(last_.memory)));
    mcp::set_member(state, "draw_ms", mcp::number_value(last_.draw_ms));
    return json5::write(state, {.strict = true});
}

void CarView::add_tools(mcp::Endpoint& endpoint, std::function<void(const StockItem&)> opened) {
    using mcp::object_schema;
    using mcp::typed_schema;
    endpoint.add_tool({
        .name = "car_open",
        .title = "Open a car in the car editor",
        .description = "Opens one car of the game's files in the car editor (docs/car-editor.md): its parts as a tree in the Hierarchy, the car in the "
                       "Studio window, its data in the Inspector. Read only: a change goes into the open project (car_data_set). car and folder: "
                       "TRAINS/TRAINSET/<folder>/<car>; engine true: an .eng. close true: the car is closed. Its files are read aside: car_view's "
                       "`reading` says when they are in.",
        .input_schema = object_schema({{"car", typed_schema("string", "The file's name without .eng or .wag.")},
                                       {"folder", typed_schema("string", "Its folder in TRAINS/TRAINSET (left out: the car's name).")},
                                       {"engine", typed_schema("boolean", "An .eng, not a .wag.")},
                                       {"close", typed_schema("boolean", "Close the car.")}}),
        .changes = false,
        .call =
            [this, opened = std::move(opened)](const json5::Value& args, const mcp::Reply& reply) {
                if (const auto* shut = args.find("close"); shut && shut->is_boolean() && shut->boolean) {
                    close();
                    return reply(mcp::text_result(state_json()));
                }
                const auto* car = args.find("car");
                if (!car || !car->is_string() || car->string.empty()) return reply(mcp::text_result("name the car: {car, folder, engine}", true));
                const auto* folder = args.find("folder");
                const auto* engine = args.find("engine");
                opened({.folder = folder && folder->is_string() && !folder->string.empty() ? folder->string : car->string,
                        .name = car->string,
                        .engine = engine && engine->is_boolean() && engine->boolean});
                reply(mcp::text_result(state_json()));
            },
    });
    endpoint.add_tool({
        .name = "car_tree",
        .title = "The open car's parts",
        .description = "The parts of the car open in the car editor, as its files have them: the body with its bogies, axles, pantographs, doors, lamps, "
                       "couplers, load and additional models, and the cab (or salon) as a branch of the same tree with its controls and instruments; "
                       "the models' own nodes last. Lines: the key, the kind, the name, the note; indented by depth. part: only what is under that "
                       "key; search: only parts with these words; depth: levels shown (2 when left out); most: lines at most (300 when left out). "
                       "facts true: with what the files say of each and its box in the car (metres; x right, y up, z the front).",
        .input_schema = object_schema({{"part", typed_schema("string", "Only what is under this key.")},
                                       {"search", typed_schema("string", "Only the parts with these words in the name or note.")},
                                       {"depth", typed_schema("integer", "Levels shown.")},
                                       {"most", typed_schema("integer", "Lines at most.")},
                                       {"facts", typed_schema("boolean", "With what the files say and the boxes.")}}),
        .changes = false,
        .call =
            [this](const json5::Value& args, const mcp::Reply& reply) {
                if (!item_) return reply(mcp::text_result("no car is open: car_open", true));
                if (!tree_) return reply(mcp::text_result("its files are still being read", true));
                if (!tree_->ok()) return reply(mcp::text_result(tree_->error, true));
                const auto text_of = [&](const char* key) {
                    const auto* value = args.find(key);
                    return value && value->is_string() ? value->string : std::string();
                };
                const auto number_of = [&](const char* key, const int usual) {
                    const auto* value = args.find(key);
                    return value && value->is_number() ? static_cast<int>(value->number) : usual;
                };
                const auto search = text_of("search"), under = text_of("part");
                const auto found = find_parts(*tree_, search);
                const auto* facts = args.find("facts");
                const bool said = facts && facts->is_boolean() && facts->boolean;
                const int deep = number_of("depth", search.empty() ? 2 : 100), most = number_of("most", 300);
                const auto top = under.empty() ? 0 : tree_->find(under);
                if (top < 0) return reply(mcp::text_result("no part " + under, true));
                std::string out;
                int lines = 0, more = 0;
                std::vector<std::pair<std::int32_t, int>> work{{top, 0}};
                while (!work.empty()) {
                    const auto [index, depth] = work.back();
                    work.pop_back();
                    const auto& part = tree_->parts[static_cast<std::size_t>(index)];
                    if (!found[static_cast<std::size_t>(index)]) continue;
                    if (lines >= most) {
                        ++more;
                        continue;
                    }
                    ++lines;
                    out.append(static_cast<std::size_t>(depth) * 2, ' ');
                    out += part.key + "  " + part.name;
                    if (!part.note.empty()) out += "  (" + part.note + ")";
                    if (depth >= deep && !part.children.empty()) out += "  +" + std::to_string(part.children.size());
                    if (said) {
                        for (const auto& [name, value] : part.facts) out += "; " + name + ": " + value;
                        if (part.placed()) {
                            char box[160];
                            std::snprintf(box, sizeof box, "; box %.2f %.2f %.2f .. %.2f %.2f %.2f", part.low[0], part.low[1], part.low[2], part.high[0], part.high[1], part.high[2]);
                            out += box;
                        }
                    }
                    out += '\n';
                    if (depth >= deep) continue;
                    for (auto child = part.children.rbegin(); child != part.children.rend(); ++child) work.push_back({*child, depth + 1});
                }
                if (more > 0) out += "... and more: a part or a search narrows it\n";
                reply(mcp::text_result(out.empty() ? "nothing found" : out));
            },
    });
    endpoint.add_tool({
        .name = "car_view",
        .title = "The car editor's picture and choice",
        .description = "The car open in the car editor: with no arguments the state (the car, whether its files are still read, the chosen part, the "
                       "eye, the models still loading). Sets what is given: shown (outside, cab, section: the body seen through), choose (a part's "
                       "key of car_tree, \"\" the whole car: outlined in the picture, shown in the Inspector), focus (true: the eye goes to the "
                       "chosen part), pick {x, y} (0..1 of the picture: chooses what is seen there, as a click does), yaw, pitch (radians), "
                       "distance (m), target [x, y, z] (m in the car: x right, y up, z its front), coupled (true: the same car coupled at both "
                       "its ends, with the planes they meet in: half the car's length from its middle).",
        .input_schema = object_schema({{"shown", typed_schema("string", "outside, cab or section.")},
                                       {"choose", typed_schema("string", "A part's key; empty: the whole car.")},
                                       {"focus", typed_schema("boolean", "The eye to the chosen part.")},
                                       {"coupled", typed_schema("boolean", "With the same car at both ends and the coupling planes.")},
                                       {"pick", typed_schema("object", "{x, y}, 0..1 of the picture from its top left.")},
                                       {"yaw", typed_schema("number", "Round the car, radians (0: before its front).")},
                                       {"pitch", typed_schema("number", "Above it, radians.")},
                                       {"distance", typed_schema("number", "Metres from the point looked at.")},
                                       {"target", typed_schema("array", "The point looked at, metres in the car.")}}),
        .changes = false,
        .call =
            [this](const json5::Value& args, const mcp::Reply& reply) {
                if (args.items.empty() && args.members.empty()) return reply(mcp::text_result(state_json()));
                if (!item_) return reply(mcp::text_result("no car is open: car_open", true));
                if (!tree_) return reply(mcp::text_result("its files are still being read", true));
                const auto number = [&](const char* key) -> std::optional<float> {
                    const auto* value = args.find(key);
                    return value && value->is_number() ? std::optional<float>{static_cast<float>(value->number)} : std::nullopt;
                };
                if (const auto* mode = args.find("shown"); mode && mode->is_string()) {
                    if (mode->string == "cab" && !has_cab()) return reply(mcp::text_result("this car has no cab and no salon", true));
                    if (mode->string == "cab") show(Shown::cab);
                    else if (mode->string == "section") show(Shown::section);
                    else if (mode->string == "outside") show(Shown::outside);
                    else return reply(mcp::text_result("shown: outside, cab or section", true));
                }
                if (const auto* coupled = args.find("coupled"); coupled && coupled->is_boolean()) show_planes(coupled->boolean);
                if (const auto* part = args.find("choose"); part && part->is_string())
                    if (!choose(part->string)) return reply(mcp::text_result("no part " + part->string + ": car_tree lists them", true));
                if (const auto* at = args.find("pick")) {
                    const auto *x = at->find("x"), *y = at->find("y");
                    if (!x || !y || !x->is_number() || !y->is_number()) return reply(mcp::text_result("pick: {x, y}, 0..1", true));
                    click(static_cast<float>(x->number), static_cast<float>(y->number));
                }
                if (const auto* go = args.find("focus"); go && go->is_boolean() && go->boolean) look_at_chosen();
                auto& seen = eye();
                if (const auto yaw = number("yaw")) seen.yaw = *yaw;
                if (const auto pitch = number("pitch")) seen.pitch = std::clamp(*pitch, -1.45f, 1.45f);
                if (const auto distance = number("distance"); distance && shown_ != Shown::cab) seen.distance = std::clamp(*distance, nearest, farthest);
                if (const auto* target = args.find("target"); target && target->items.size() == 3)
                    for (int k = 0; k < 3; ++k)
                        if (target->items[static_cast<std::size_t>(k)].is_number()) seen.target[k] = static_cast<float>(target->items[static_cast<std::size_t>(k)].number);
                reply(mcp::text_result(state_json()));
            },
    });
    endpoint.add_tool({
        .name = "car_attach",
        .title = "The open car's points and the models on them",
        .description = "A point of the open car is a place with a name, and a model standing on it (docs/car-editor.md). Into the open project, one step of "
                       "the undo; the game's files are not written. model with no name: a new point with it, named after it; name with no such "
                       "point: a new one of that name. Else the point `name` is changed: model (a path in the project's Content, as "
                       "\"Models/aerial.glb\", a shape of SHAPES, a file of the car's folder or a path in the game's files; \"\" none), shown "
                       "(always, outside, inside), node (a node of the car's model it moves with, its place in the car kept; \"\" the car), rename. "
                       "at {x, y}: a new one is put where the picture shows that point (0..1 from its top left; left out: its middle); its "
                       "place in numbers is car_place's (\"attach:<name>\"). delete true: the point goes. The answer: every point the car has.",
        .input_schema = object_schema({{"name", typed_schema("string", "The point's name.")},
                                       {"model", typed_schema("string", "The model on it.")},
                                       {"shown", typed_schema("string", "always, outside or inside.")},
                                       {"node", typed_schema("string", "The node of the car's model it moves with.")},
                                       {"rename", typed_schema("string", "Another name for it.")},
                                       {"at", typed_schema("object", "{x, y}, 0..1 of the picture: where a new one is put.")},
                                       {"delete", typed_schema("boolean", "Take it away.")}}),
        .changes = true,
        .call =
            [this](const json5::Value& args, const mcp::Reply& reply) {
                if (!item_) return reply(mcp::text_result("no car is open: car_open", true));
                if (!tree_) return reply(mcp::text_result("its files are still being read", true));
                const auto text_of = [&](const char* key) -> std::optional<std::string> {
                    const auto* value = args.find(key);
                    return value && value->is_string() ? std::optional(value->string) : std::nullopt;
                };
                const auto name = text_of("name"), model = text_of("model"), node = text_of("node"), shown = text_of("shown"), rename = text_of("rename");
                using Seen = formats::CarAttach::Shown;
                if (shown && *shown != "always" && *shown != "outside" && *shown != "inside") return reply(mcp::text_result("shown: always, outside or inside", true));
                const auto* taken = args.find("delete");
                const auto* there = name ? attach_of(frame_.data->car(*item_), attach_key(*name)) : nullptr;
                std::string error;
                if (taken && taken->is_boolean() && taken->boolean) {
                    error = there ? frame_.data->take_attach(*item_, there->name) : "no such point";
                } else if (name || model) {
                    formats::CarAttach other;
                    if (there) {
                        other = *there;
                    } else {
                        float x = 0.5f, y = 0.5f;
                        if (const auto* at = args.find("at")) {
                            if (const auto* across = at->find("x"); across && across->is_number()) x = static_cast<float>(across->number);
                            if (const auto* down = at->find("y"); down && down->is_number()) y = static_cast<float>(down->number);
                        }
                        const auto at = place_at(x, y);
                        other.name = name.value_or("");
                        other.place = {at.x, at.y, at.z};
                        if (shown_ == Shown::cab) other.shown = Seen::inside;
                    }
                    if (model) error = named_model(*model, other.model);
                    if (node) other = moved_to(other, *node);
                    if (shown) other.shown = *shown == "outside" ? Seen::outside : *shown == "inside" ? Seen::inside : Seen::always;
                    if (error.empty()) error = frame_.data->locked(*item_);
                    if (error.empty() && !there) error = add_point(std::move(other));
                    if (error.empty() && there) {
                        const auto was = there->name;
                        if (rename) other.name = *rename;
                        error = change_point(was, other, trf("Changed: %s", was.c_str()));
                    }
                }
                if (!error.empty()) return reply(mcp::text_result(error, true));
                auto all = mcp::array_value();
                for (const auto& one : frame_.data->car(*item_).attached) {
                    auto point = mcp::object_value();
                    mcp::set_member(point, "name", mcp::string_value(one.name));
                    mcp::set_member(point, "part", mcp::string_value(attach_key(one.name)));
                    mcp::set_member(point, "model", mcp::string_value(one.model));
                    if (!one.node.empty()) mcp::set_member(point, "node", mcp::string_value(one.node));
                    mcp::set_member(point, "shown", mcp::string_value(one.shown == Seen::outside ? "outside" : one.shown == Seen::inside ? "inside" : "always"));
                    if (const auto stands = frame_.data->standing(*item_, attach_key(one.name))) mcp::set_member(point, "place", place_json(*stands));
                    all.items.push_back(std::move(point));
                }
                reply(mcp::text_result(json5::write(all, {.strict = true})));
            },
    });
    endpoint.add_tool({
        .name = "car_mirror",
        .title = "The open car's side mirrors",
        .description = "The side mirrors of the open car: its model's, found by their names and form, and what is said of them by hand "
                       "(docs/car-editor.md). mirror true: the chosen node of the body (car_view: choose, pick) is a mirror, after a pick the face "
                       "picked alone; false: the chosen mirror or node is none; found true: what was said of the node by hand is taken back. Into the "
                       "open project, one step of the undo; the game's files are not written. The answer: every mirror the car has.",
        .input_schema = object_schema({{"mirror", typed_schema("boolean", "The chosen part is a mirror, or is not.")},
                                       {"found", typed_schema("boolean", "Take back what was said of it by hand.")}}),
        .changes = true,
        .call =
            [this](const json5::Value& args, const mcp::Reply& reply) {
                if (!item_) return reply(mcp::text_result("no car is open: car_open", true));
                if (!tree_) return reply(mcp::text_result("its files are still being read", true));
                std::string error;
                if (const auto* found = args.find("found"); found && found->is_boolean() && found->boolean) error = unmark_mirror();
                else if (const auto* mirror = args.find("mirror"); mirror && mirror->is_boolean()) error = mark_mirror(mirror->boolean);
                if (!error.empty()) return reply(mcp::text_result(error, true));
                auto out = mcp::object_value();
                auto all = mcp::array_value();
                for (const auto& part : tree_->parts) {
                    if (part.kind != CarPartKind::mirror || !part.glass) continue;
                    auto one = mcp::object_value();
                    mcp::set_member(one, "part", mcp::string_value(part.key));
                    mcp::set_member(one, "node", mcp::string_value(part.note));
                    auto at = mcp::array_value();
                    for (const auto value : *part.glass) at.items.push_back(mcp::number_value(std::round(static_cast<double>(value) * 1e3) / 1e3));
                    mcp::set_member(one, "at", std::move(at));
                    all.items.push_back(std::move(one));
                }
                mcp::set_member(out, "mirrors", std::move(all));
                auto marks = mcp::array_value();
                for (const auto& mark : frame_.data->car(*item_).mirrors) marks.items.push_back(mcp::string_value(formats::write_mirror(mark)));
                mcp::set_member(out, "marks", std::move(marks));
                // (The mirrors are those of the files as read: again after a mark.)
                mcp::set_member(out, "reading", mcp::boolean_value(reading_.valid()));
                reply(mcp::text_result(json5::write(out, {.strict = true})));
            },
    });
    endpoint.add_tool({
        .name = "car_place",
        .title = "Where a part of the open car stands",
        .description = "Moves or turns what the car's own data place: a lamp (\"lamp:0\"), its second model (\"load\"), a point with its model "
                       "(\"attach:<name>\": by the node it moves with, if it is on one). Into the open project, one step of "
                       "the undo, as the gizmo in the Studio does; the game's files are not written. Only what is given changes: x, y, z (metres in the "
                       "car: x right, y up, z its front), yaw (about the vertical, 180 backwards), pitch (up and down, a positive one dips), roll (to its side; "
                       "a lamp has none), degrees. revert true: where the files have it. With the part alone: where it stands now, and in the files.",
        .input_schema = object_schema({{"part", typed_schema("string", "Its key in car_tree (left out: the chosen part).")},
                                       {"x", typed_schema("number", "Metres to the right.")},
                                       {"y", typed_schema("number", "Metres up.")},
                                       {"z", typed_schema("number", "Metres to the front.")},
                                       {"yaw", typed_schema("number", "Degrees about the vertical.")},
                                       {"pitch", typed_schema("number", "Degrees up and down.")},
                                       {"roll", typed_schema("number", "Degrees to its side.")},
                                       {"revert", typed_schema("boolean", "As in the car's files.")}}),
        .changes = true,
        .call =
            [this](const json5::Value& args, const mcp::Reply& reply) {
                if (!item_) return reply(mcp::text_result("no car is open: car_open", true));
                if (!tree_) return reply(mcp::text_result("its files are still being read", true));
                const auto* named = args.find("part");
                const auto key = named && named->is_string() ? named->string : chosen_;
                const auto part = tree_->find(key);
                const auto stands = frame_.data->standing(*item_, key);
                if (part < 0 || !stands) return reply(mcp::text_result(key.empty() ? "name a part: car_tree lists them" : key + ": the car's data do not place it", true));
                const auto& name = tree_->parts[static_cast<std::size_t>(part)].name;
                auto place = stands->now;
                bool given = false;
                for (const auto& [word, number] : {std::pair{"x", &place.x}, std::pair{"y", &place.y}, std::pair{"z", &place.z}, std::pair{"yaw", &place.yaw}, std::pair{"pitch", &place.pitch}, std::pair{"roll", &place.roll}})
                    if (const auto* value = args.find(word); value && value->is_number()) *number = static_cast<float>(value->number), given = true;
                std::string error;
                if (const auto* back = args.find("revert"); back && back->is_boolean() && back->boolean) error = frame_.data->stand_back(*item_, key, name);
                else if (given) error = frame_.data->stand(*item_, key, place, name);
                if (!error.empty()) return reply(mcp::text_result(error, true));
                reply(mcp::text_result(json5::write(place_json(*frame_.data->standing(*item_, key)), {.strict = true})));
            },
    });
}

} // namespace openrts::editor

// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "track_tools.hpp"

#include "track_parts.hpp"

#include <openrts/assets/route_content.hpp>
#include <openrts/core/core.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/project/project.hpp>
#include <openrts/scene/components.hpp>
#include <openrts/scene/scene.hpp>
#include <openrts/track/alignment.hpp>
#include <openrts/track/components.hpp>
#include <openrts/track/library.hpp>
#include <openrts/ui/game_view.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <numbers>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

namespace openrts::editor {

namespace json5 = core::json5;
namespace look = ui::look;
using ui::tr;
using ui::trf;

namespace {

constexpr double tile_size = formats::route_tile_size;
constexpr double degrees = std::numbers::pi / 180.0;
// Connectors that meet within these are joined when a piece is laid.
constexpr double join_gap = 0.01;
constexpr double join_kink = 0.5 * degrees;

[[nodiscard]] double number_of(const json5::Value* value, const double otherwise) {
    return value && value->is_number() ? value->number : otherwise;
}
[[nodiscard]] bool bool_of(const json5::Value* value, const bool otherwise) {
    return value && value->is_boolean() ? value->boolean : otherwise;
}
[[nodiscard]] std::string string_of(const json5::Value* value, std::string otherwise = {}) {
    return value && value->is_string() ? value->string : std::move(otherwise);
}

[[nodiscard]] glm::dvec3 route_metres(const formats::RoutePosition& place) {
    return {place.tile_x * tile_size + place.x, place.y, place.tile_z * tile_size + place.z};
}

[[nodiscard]] json5::Value place_value(const glm::dvec3& p) {
    const auto tx = static_cast<std::int32_t>(std::floor((p.x + tile_size * 0.5) / tile_size));
    const auto tz = static_cast<std::int32_t>(std::floor((p.z + tile_size * 0.5) / tile_size));
    return mcp::object_value({{"tile_x", mcp::number_value(tx)},
                              {"tile_z", mcp::number_value(tz)},
                              {"x", mcp::number_value(p.x - tx * tile_size)},
                              {"y", mcp::number_value(p.y)},
                              {"z", mcp::number_value(p.z - tz * tile_size)}});
}

[[nodiscard]] json5::Value track_key_value(const scene::ObjectId id) {
    return mcp::object_value({{"track", mcp::boolean_value(true)}, {"id", mcp::number_value(static_cast<double>(id))}});
}

[[nodiscard]] std::string lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

[[nodiscard]] std::string stem(const std::string& file) {
    auto name = file.substr(file.find_last_of("/\\") + 1);
    if (const auto dot = name.rfind('.'); dot != std::string::npos) name.resize(dot);
    return name;
}

[[nodiscard]] const char* issue_text(const track::AlignmentIssueKind kind) {
    switch (kind) {
    case track::AlignmentIssueKind::too_few_points: return "fewer than two points";
    case track::AlignmentIssueKind::same_point: return "two points in one place";
    case track::AlignmentIssueKind::sharp_corner: return "a corner without a radius";
    case track::AlignmentIssueKind::turns_back: return "a point turns back";
    case track::AlignmentIssueKind::transitions_too_long: return "transitions longer than the curve allows (shortened)";
    case track::AlignmentIssueKind::curves_overlap: return "curves overlap on a leg";
    }
    return "?";
}

[[nodiscard]] std::string issues_line(const std::vector<track::AlignmentIssue>& issues) {
    std::string line;
    for (const auto& issue : issues) {
        if (!line.empty()) line += "; ";
        line += trf("point %zu: %s", issue.point + 1, tr(issue_text(issue.kind)));
    }
    return line;
}

[[nodiscard]] json5::Value issues_value(const std::vector<track::AlignmentIssue>& issues) {
    std::vector<json5::Value> list;
    for (const auto& issue : issues)
        list.push_back(mcp::object_value({{"point", mcp::number_value(static_cast<double>(issue.point))},
                                          {"issue", mcp::string_value(issue_text(issue.kind))}}));
    return mcp::array_value(std::move(list));
}

// The pose of a path's point in the route: the piece placed.
[[nodiscard]] glm::dvec3 path_point(const track::PiecePath& path, const double s, const track::PiecePlacement& at) {
    const auto pose = track::path_pose(path, s);
    return at.position + at.rotation * glm::dvec3(pose.position.x, path.start.y, pose.position.y);
}

constexpr ImU32 colour_free = IM_COL32(255, 230, 120, 230);
constexpr ImU32 colour_landed = IM_COL32(90, 230, 110, 240);
constexpr ImU32 colour_bad = IM_COL32(255, 80, 70, 240);
constexpr ImU32 colour_target = IM_COL32(120, 200, 255, 220);

// A form's row: the label, then its field.
bool double_row(const char* label, const char* id, double& value, const double step, const double fast, const char* format) {
    look::form_row(label);
    return ImGui::InputDouble(id, &value, step, fast, format);
}
// The labels' share of these rows.
constexpr float form_share = 0.52f;

// A message's translated template with its parts put in ("%s" in order;
// Luau's end of the text named).
[[nodiscard]] std::string filled(const char* format, const std::vector<std::string>& arguments) {
    const std::string_view text = format;
    std::string out;
    std::size_t next = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text.compare(i, 2, "%s") != 0) {
            out += text[i];
            continue;
        }
        if (next < arguments.size()) {
            const auto& part = arguments[next++];
            out += part == "<eof>" || part == "'<eof>'" ? std::string(tr("the formula's end")) : part;
        }
        ++i;
    }
    return out;
}

// A formula's mistake for the window and the status line.
[[nodiscard]] std::string formula_error_text(const track::FormulaError& e) {
    const char* field = "";
    switch (e.field) {
    case track::FormulaField::length: field = tr("Length"); break;
    case track::FormulaField::curvature: field = tr("Curvature"); break;
    case track::FormulaField::cant: field = tr("Cant"); break;
    case track::FormulaField::grade: field = tr("Grade"); break;
    }
    std::string text = field;
    if (e.column) text += trf(", column %zu", *e.column);
    if (e.at) text += trf(", at s = %.2f m", *e.at);
    // The message's Russian template with Luau's parts put in.
    return text + ": " + filled(tr(e.message.c_str()), e.arguments);
}

[[nodiscard]] json5::Value formula_errors_value(const std::vector<track::FormulaError>& errors) {
    std::vector<json5::Value> list;
    for (const auto& e : errors)
        list.push_back(mcp::object_value({{"field", mcp::string_value(track::formula_field_key(e.field))},
                                          {"column", e.column ? mcp::number_value(static_cast<double>(*e.column)) : mcp::null_value()},
                                          {"at", e.at ? mcp::number_value(*e.at) : mcp::null_value()},
                                          {"message", mcp::string_value(track::formula_error_message(e))}}));
    return mcp::array_value(std::move(list));
}

// A yaw of `heading` (radians, right positive) as the object's rotation.
[[nodiscard]] glm::quat yaw(const double heading) {
    return glm::normalize(glm::quat(glm::angleAxis(heading, glm::dvec3(0.0, 1.0, 0.0))));
}

void label_at(ImDrawList* list, const ImVec2 at, const std::string& text) {
    if (text.empty()) return;
    const ImVec2 size = ImGui::CalcTextSize(text.c_str());
    const ImVec2 a{at.x + 16.0f, at.y + 16.0f};
    list->AddRectFilled({a.x - 4.0f, a.y - 2.0f}, {a.x + size.x + 4.0f, a.y + size.y + 2.0f}, IM_COL32(0, 0, 0, 170), 3.0f);
    list->AddText(a, IM_COL32(255, 255, 255, 255), text.c_str());
}

} // namespace

TrackTools::TrackTools() { problems_.set_built(&built_); }
TrackTools::~TrackTools() = default;

void TrackTools::update(const TrackFrame& frame) {
    frame_ = frame;
    attach();
    problems_.update(frame_, piece_source());
    map_window_.update(frame_, built_, problems_);
    if (frame_.tool != Tool::track && !drawing_) taken_.clear();
    // The formula's fields let go: its step ends; the line's likewise.
    if (live_step_ && !formula_active_) end_formula_step();
    formula_active_ = false;
    if (bundle_step_ && !bundle_active_) end_bundle_step();
    bundle_active_ = false;
}

void TrackTools::attach() {
    const bool active = frame_.world && frame_.world->active() && frame_.project;
    const std::string key = active ? core::path_text(frame_.project->root) : std::string();
    const void* route = active && frame_.frame ? frame_.frame->route_content.get() : nullptr;
    if (key == attached_ && route == attached_route_) return;
    attached_ = key;
    attached_route_ = route;
    cancel_drawing();
    live_step_ = false;
    formula_object_.reset();
    bundle_step_ = false;
    bundle_object_.reset();
    connectors_.clear();
    connectors_revision_ = ~0ull;
    if (!sections_given_) sections_.reset();
    library_.clear();
    by_shape_.clear();
    by_path_.clear();
    library_errors_.clear();
    crossovers_.clear();
    crossovers_listed_ = false;
    if (chosen_shape && *chosen_shape >= own_piece_base) chosen_shape.reset();
    source_ = nullptr;
    // The World places a line's crossovers by the library's pieces.
    if (active) {
        if (!self_) self_ = std::make_shared<TrackTools*>(this);
        const std::weak_ptr<TrackTools*> weak = self_;
        frame_.world->set_track_pieces([weak](const track::TrackPiece& piece) -> std::shared_ptr<const track::TrackPieceDefinition> {
            const auto self = weak.lock();
            return self ? (*self)->piece_source()(piece) : nullptr;
        });
    }
}

void TrackTools::set_sections(std::shared_ptr<const formats::TrackSectionLibrary> sections) {
    sections_ = std::move(sections);
    sections_given_ = static_cast<bool>(sections_);
    library_.clear();
    by_shape_.clear();
    by_path_.clear();
    crossovers_.clear();
    crossovers_listed_ = false;
    connectors_revision_ = ~0ull;
}

void TrackTools::reload_library() {
    library_.clear();
    by_shape_.clear();
    by_path_.clear();
    library_errors_.clear();
    crossovers_.clear();
    crossovers_listed_ = false;
    connectors_revision_ = ~0ull;
    if (chosen_shape && *chosen_shape >= own_piece_base) chosen_shape.reset();
    turnout_read_path_.clear();
    source_ = nullptr;
    built_.read_inputs_again();
    if (frame_.world) frame_.world->track_pieces_changed();
}

bool TrackTools::save_as_own_piece(const std::uint32_t shape, std::string& error, std::string* saved) {
    load_library();
    const auto* entry = library_piece(shape);
    const auto* definition = sections_ ? sections_->shape(shape) : nullptr;
    if (!entry || entry->own() || !definition) {
        error = tr("not a shape of the library");
        return false;
    }
    if (!frame_.project) {
        error = tr("no project is open");
        return false;
    }
    const auto text = track::shape_piece_text(*definition, *sections_, error);
    if (text.empty()) return false;
    std::vector<std::string> taken;
    for (const auto& [key, _] : by_path_) taken.push_back(key);
    for (const auto& f : library_errors_) taken.push_back(track::piece_key(f.substr(0, f.find(": "))));
    auto stem_name = entry->file;
    if (const auto dot = stem_name.rfind('.'); dot != std::string::npos) stem_name.erase(dot);
    const auto path = track::new_piece_path(stem_name, taken);
    const auto file = frame_.project->content() / std::filesystem::path(std::u8string(path.begin(), path.end()));
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    {
        std::ofstream out(file, std::ios::binary);
        out << text;
        if (!out) {
            error = trf("%s: cannot be written", path.c_str());
            return false;
        }
    }
    reload_library();
    load_library();
    if (const auto* made = own_piece(path)) chosen_shape = made->shape;
    if (saved) *saved = path;
    return true;
}

void TrackTools::load_library() {
    if (!library_.empty()) return;
    if (!sections_) {
        if (!frame_.bridge || !frame_.bridge->vfs || !frame_.frame || !frame_.frame->route_content) return;
        const auto vfs = frame_.bridge->vfs();
        if (!vfs) return;
        sections_ = std::make_shared<const formats::TrackSectionLibrary>(formats::load_track_sections(*vfs, frame_.frame->route_content->route()));
    }
    for (const auto& [index, shape] : sections_->shapes) {
        std::string error;
        auto piece = track::piece_from_msts(shape, *sections_, error);
        if (!error.empty() || piece.connectors.empty()) continue;
        library_.push_back({.shape = index,
                            .file = shape.file_name,
                            .name = shape.file_name,
                            .piece = std::make_shared<const track::TrackPieceDefinition>(std::move(piece))});
    }
    std::sort(library_.begin(), library_.end(), [](const TrackLibraryPiece& a, const TrackLibraryPiece& b) {
        const auto la = lower(a.file), lb = lower(b.file);
        return la != lb ? la < lb : a.shape < b.shape;
    });
    // The project's own pieces first (track/library.hpp).
    if (frame_.project) {
        std::vector<TrackLibraryPiece> own;
        for (const auto& f : track::read_piece_files(frame_.project->content())) {
            if (!f.piece) {
                library_errors_.push_back(f.path + ": " + f.error);
                continue;
            }
            TrackLibraryPiece entry;
            entry.shape = own_piece_base + static_cast<std::uint32_t>(own.size());
            entry.file = f.piece->model.path;
            entry.path = f.path;
            entry.name = f.piece->name.empty() ? f.path : f.piece->name + " (" + f.path + ")";
            entry.piece = f.piece;
            own.push_back(std::move(entry));
        }
        library_.insert(library_.begin(), std::make_move_iterator(own.begin()), std::make_move_iterator(own.end()));
    }
    for (std::size_t i = 0; i < library_.size(); ++i) {
        by_shape_[library_[i].shape] = i;
        if (library_[i].own()) by_path_[track::piece_key(library_[i].path)] = i;
    }
}

const TrackLibraryPiece* TrackTools::own_piece(const std::string& path) {
    load_library();
    const auto it = by_path_.find(track::piece_key(path));
    return it == by_path_.end() ? nullptr : &library_[it->second];
}

const std::vector<TrackLibraryPiece>& TrackTools::library() {
    load_library();
    return library_;
}

const TrackLibraryPiece* TrackTools::library_piece(const std::uint32_t shape) {
    load_library();
    const auto it = by_shape_.find(shape);
    return it == by_shape_.end() ? nullptr : &library_[it->second];
}

track::PieceSource TrackTools::piece_source() {
    // Made once (its mirrors' cache with it), again when the library is read again.
    if (!source_)
        source_ = track::with_mirroring([this](const track::TrackPiece& piece) -> std::shared_ptr<const track::TrackPieceDefinition> {
            // Its own file, else its shape.
            if (!piece.piece.path.empty())
                if (const auto* entry = own_piece(piece.piece.path)) return entry->piece;
            if (!piece.msts_shape) return nullptr;
            const auto* entry = library_piece(*piece.msts_shape);
            return entry && !entry->own() ? entry->piece : nullptr;
        });
    return source_;
}

const std::vector<track::NetworkConnector>& TrackTools::connectors() {
    auto* world = frame_.world;
    if (!world || !world->active()) {
        connectors_.clear();
        return connectors_;
    }
    if (connectors_revision_ == world->revision()) return connectors_;
    connectors_.clear();
    if (auto* s = world->scene(SceneKey::track_scene())) connectors_ = track::track_connectors(*s, piece_source());
    connectors_revision_ = world->revision();
    return connectors_;
}

std::vector<track::MagnetTarget> TrackTools::free_targets() { return track::free_targets(connectors()); }

std::size_t TrackTools::join_free(const ObjectKey& key, const std::span<const std::uint32_t> skip) {
    auto* world = frame_.world;
    auto* object = world->find(key);
    if (!object) return 0;
    std::size_t made = 0;
    const auto own = track::object_connectors(*object, piece_source());
    // The others' as they are (this one's changes do not move them).
    const auto others = connectors();
    for (const auto& c : own) {
        if (c.joint.joined() || std::find(skip.begin(), skip.end(), c.index) != skip.end()) continue;
        for (const auto& other : others) {
            if (other.object == key.id || other.joint.joined()) continue;
            const auto fit = track::joint_fit(c.connector, other.connector);
            if (fit.gap > join_gap || fit.kink > join_kink) continue;
            const ObjectKey other_key{key.scene, other.object};
            auto* neighbour = world->find(other_key);
            const auto* back = neighbour ? track::joint_of(static_cast<const scene::Object&>(*neighbour), other.index) : nullptr;
            if (!neighbour || (back && back->joined())) continue;
            world->touch(other_key);
            world->touch(key);
            if (track::join(*object, c.index, *neighbour, other.index)) ++made;
            break;
        }
    }
    return made;
}

std::shared_ptr<const track::TrackPieceDefinition> TrackTools::laid_piece(const TrackLibraryPiece& piece, const bool mirrored) {
    if (!mirrored) return piece.piece;
    track::TrackPiece laid;
    if (piece.own()) laid.piece.path = piece.path;
    else laid.msts_shape = piece.shape;
    laid.mirrored = true;
    return piece_source()(laid);
}

TrackLaid TrackTools::lay_piece(const TrackLibraryPiece& piece, const track::PiecePlacement& at, const std::string& name, const bool mirrored) {
    TrackLaid laid;
    auto* world = frame_.world;
    if (!world || !world->active()) {
        laid.error = tr("the live world is off: open the project whose built route the game shows");
        return laid;
    }
    if (world->stepping()) {
        laid.error = tr("a gesture is under way in the editor: try again");
        return laid;
    }
    const auto track_key = SceneKey::track_scene();
    const auto key = world->make_object(track_key, piece.own() ? (piece.piece->name.empty() ? stem(piece.path) : piece.piece->name) : stem(piece.file));
    if (!key) {
        laid.error = trf("the track scene did not read: %s", world->load_error(track_key).c_str());
        return laid;
    }
    auto* object = world->find(*key);
    object->transform().position = at.position;
    object->transform().rotation = glm::normalize(glm::quat(at.rotation));
    // An own piece without a model is drawn as its paths.
    if (!piece.file.empty()) object->add<scene::Model>().file.path = piece.file;
    auto& component = object->add<track::TrackPiece>();
    if (piece.own()) component.piece.path = piece.path;
    else component.msts_shape = piece.shape;
    component.mirrored = mirrored;
    component.joints.resize(piece.piece->connectors.size());
    world->changed(track_key);
    laid.joints = join_free(*key);
    world->commit(name);
    laid.object = key;
    world->choose(std::span(&*key, 1));
    return laid;
}

track::DrawSettings TrackTools::draw_settings() const {
    auto settings = drawing;
    if (along_ground) settings.ground = frame_.ground_height;
    return settings;
}

TrackLaid TrackTools::draw_alignment(const std::optional<track::MagnetTarget>& from, const std::span<const glm::dvec3> points,
                                     const std::optional<track::MagnetTarget>& to, const std::string& name) {
    TrackLaid laid;
    auto* world = frame_.world;
    if (!world || !world->active()) {
        laid.error = tr("the live world is off: open the project whose built route the game shows");
        return laid;
    }
    if (world->stepping()) {
        laid.error = tr("a gesture is under way in the editor: try again");
        return laid;
    }
    const auto track_key = SceneKey::track_scene();
    // The connectors it joins: there and free.
    for (const auto* end : {&from, &to}) {
        if (!*end) continue;
        auto* other = world->find({track_key, (*end)->object});
        const auto* joint = other ? track::joint_of(static_cast<const scene::Object&>(*other), (*end)->index) : nullptr;
        if (!other || (joint && joint->joined())) {
            laid.error = tr("the connector to join is not there or not free");
            return laid;
        }
    }
    const auto drawn = track::draw_alignment(from ? std::optional(from->connector) : std::nullopt, points,
                                             to ? std::optional(to->connector) : std::nullopt, draw_settings());
    laid.issues = drawn.issues;
    laid.along_ground = drawn.along_ground;
    if (!drawn.ok()) {
        laid.error = tr("an alignment needs two points (or a connector and a point)");
        return laid;
    }
    const auto key = world->make_object(track_key, {}); // (World::label names it by its length)
    if (!key) {
        laid.error = trf("the track scene did not read: %s", world->load_error(track_key).c_str());
        return laid;
    }
    auto* object = world->find(*key);
    object->transform().position = drawn.origin;
    drawn.apply(object->add<track::TrackAlignment>());
    world->changed(track_key);
    std::vector<std::uint32_t> joined;
    const std::pair<const std::optional<track::MagnetTarget>*, std::uint32_t> ends[] = {{&from, 0u}, {&to, 1u}};
    for (const auto& [end, index] : ends) {
        if (!*end) continue;
        const ObjectKey other_key{track_key, (*end)->object};
        world->touch(other_key);
        if (track::join(*object, index, *world->find(other_key), (*end)->index)) {
            ++laid.joints;
            joined.push_back(index);
        }
    }
    laid.joints += join_free(*key, joined);
    world->commit(name);
    laid.object = key;
    world->choose(std::span(&*key, 1));
    return laid;
}

void TrackTools::grades_from_neighbours(scene::Object& object) {
    auto* stretch = object.get<track::TrackFormula>();
    if (!stretch || !stretch->grade.empty()) return;
    const auto* scene = frame_.world->scene(SceneKey::track_scene());
    if (!scene) return;
    // A neighbour's grade going out of it is this one's going on (start)
    // or coming in (end).
    const auto grade_out = [&](const track::TrackJoint& joint) -> std::optional<double> {
        if (!joint.joined()) return std::nullopt;
        const auto* other = scene->find(joint.object.id);
        if (!other) return std::nullopt;
        for (const auto& c : track::object_connectors(*other, piece_source()))
            if (c.index == joint.connector) return c.connector.grade;
        return std::nullopt;
    };
    if (const auto g = grade_out(stretch->start)) stretch->grade_start = *g * 1000.0;
    if (const auto g = grade_out(stretch->end)) stretch->grade_end = -*g * 1000.0;
}

TrackLaid TrackTools::lay_formula(track::FormulaText text, const std::optional<track::MagnetTarget>& from, const glm::dvec3& at,
                                  const double along, const std::string& name) {
    TrackLaid laid;
    auto* world = frame_.world;
    if (!world || !world->active()) {
        laid.error = tr("the live world is off: open the project whose built route the game shows");
        return laid;
    }
    if (world->stepping()) {
        laid.error = tr("a gesture is under way in the editor: try again");
        return laid;
    }
    const auto track_key = SceneKey::track_scene();
    glm::dvec3 position = at;
    double heading_now = along;
    if (from) {
        auto* other = world->find({track_key, from->object});
        const auto* joint = other ? track::joint_of(static_cast<const scene::Object&>(*other), from->index) : nullptr;
        if (!other || (joint && joint->joined())) {
            laid.error = tr("the connector to join is not there or not free");
            return laid;
        }
        position = from->connector.position;
        heading_now = from->connector.heading;
        if (text.grade.empty()) text.grade_start = text.grade_end = from->connector.grade * 1000.0;
    }
    const auto shape = track::formula_shape(text);
    if (!shape->ok()) {
        laid.formula_errors = shape->errors();
        laid.error = tr("the formulas have mistakes");
        return laid;
    }
    const auto key = world->make_object(track_key, {});
    if (!key) {
        laid.error = trf("the track scene did not read: %s", world->load_error(track_key).c_str());
        return laid;
    }
    auto* object = world->find(*key);
    object->transform().position = position;
    object->transform().rotation = yaw(heading_now);
    track::set_formula_text(object->add<track::TrackFormula>(), text);
    world->changed(track_key);
    std::vector<std::uint32_t> joined;
    if (from) {
        const ObjectKey other_key{track_key, from->object};
        world->touch(other_key);
        if (track::join(*object, 0, *world->find(other_key), from->index)) {
            ++laid.joints;
            joined.push_back(0);
        }
    }
    laid.joints += join_free(*key, joined);
    grades_from_neighbours(*object);
    world->changed(track_key);
    world->commit(name);
    laid.object = key;
    world->choose(std::span(&*key, 1));
    return laid;
}

std::vector<track::FormulaError> TrackTools::edit_formula(const ObjectKey& key, const track::FormulaText& text, const std::string& name) {
    auto* world = frame_.world;
    if (!world || !world->active()) return {{track::FormulaField::curvature, std::nullopt, "the live world is off", std::nullopt}};
    if (world->stepping()) return {{track::FormulaField::curvature, std::nullopt, "a gesture is under way in the editor: try again", std::nullopt}};
    auto* object = world->find(key);
    auto* stretch = object ? object->get<track::TrackFormula>() : nullptr;
    if (!stretch) return {{track::FormulaField::curvature, std::nullopt, "not a stretch by formulas", std::nullopt}};
    const auto shape = track::formula_shape(text);
    if (!shape->ok()) return shape->errors();
    world->touch(key);
    track::set_formula_text(*stretch, text);
    world->changed(key.scene);
    join_free(key);
    grades_from_neighbours(*object);
    world->changed(key.scene);
    world->commit(name);
    return {};
}

std::string TrackTools::formula_into_alignment(const ObjectKey& key, const std::string& name, double* deviation) {
    auto* world = frame_.world;
    if (!world || !world->active()) return "the live world is off";
    if (world->stepping()) return "a gesture is under way in the editor: try again";
    auto* object = world->find(key);
    auto* stretch = object ? object->get<track::TrackFormula>() : nullptr;
    if (!stretch) return "not a stretch by formulas";
    const auto shape = track::formula_shape(*stretch);
    const auto made = track::formula_to_alignment(*shape);
    if (deviation) *deviation = made.deviation;
    if (!made.ok()) return made.error;
    world->touch(key);
    const auto start = stretch->start, end = stretch->end;
    object->remove(*stretch);
    auto& alignment = object->add<track::TrackAlignment>();
    alignment.points = made.points;
    alignment.profile = made.profile;
    alignment.start = start;
    alignment.end = end;
    world->changed(key.scene);
    world->commit(name);
    return {};
}

// Lines of several tracks

const std::vector<const TrackLibraryPiece*>& TrackTools::crossover_pieces() {
    if (crossovers_listed_) return crossovers_;
    crossovers_.clear();
    // The crossover pieces first, then the turnouts (a crossover of two).
    for (const auto& entry : library())
        if (entry.piece && track::crossover_geometry(*entry.piece)) crossovers_.push_back(&entry);
    for (const auto& entry : library())
        if (entry.piece && !track::crossover_geometry(*entry.piece) && track::turnout_geometry(*entry.piece)) crossovers_.push_back(&entry);
    crossovers_listed_ = !library_.empty();
    return crossovers_;
}

void TrackTools::apply_bundle(const ObjectKey& key, const track::BundleFields& fields) {
    auto* world = frame_.world;
    auto* object = world->find(key);
    if (!object) return;
    auto& scene = object->scene();
    // A connector's joint made free, its neighbour's too (touched first).
    const auto free = [&](const std::uint32_t index) {
        const auto* joint = track::joint_of(static_cast<const scene::Object&>(*object), index);
        if (!joint || !joint->joined()) return;
        if (world->find({key.scene, joint->object.id})) world->touch({key.scene, joint->object.id});
        track::unjoin(scene, *object, index);
    };
    auto* bundle = object->get<track::TrackBundle>();
    // A new line whose axis is one of its tracks: the axis's joints go on
    // with that track's ends (they lie there); else they are made free.
    std::optional<std::uint32_t> moved_to;
    track::TrackJoint moved[2];
    if (!bundle) {
        const auto axis_track = static_cast<std::uint32_t>(fields.axis);
        if (fields.axis != track::BundleAxis::middle && axis_track < fields.tracks.size()) {
            moved_to = axis_track;
            for (std::uint32_t i = 0; i < 2; ++i)
                if (auto* joint = track::joint_of(*object, i)) {
                    moved[i] = *joint;
                    *joint = {};
                }
        } else {
            free(0);
            free(1);
        }
        bundle = &object->add<track::TrackBundle>();
    }
    for (auto t = static_cast<std::uint32_t>(fields.tracks.size()); t < bundle->tracks.size(); ++t) {
        free(2 * t);
        free(2 * t + 1);
    }
    const auto kept = bundle->tracks;
    track::set_bundle_fields(*bundle, fields);
    for (std::size_t t = 0; t < bundle->tracks.size(); ++t) {
        bundle->tracks[t].start = t < kept.size() ? kept[t].start : track::TrackJoint{};
        bundle->tracks[t].end = t < kept.size() ? kept[t].end : track::TrackJoint{};
    }
    if (moved_to) {
        // The neighbours told the ends' new numbers (track n: 2n, 2n + 1).
        const auto renumber = [&](const track::TrackJoint& joint) {
            auto out = joint;
            if (joint.joined() && joint.object.id == key.id && joint.connector < 2) out.connector = 2 * *moved_to + joint.connector;
            return out;
        };
        for (std::uint32_t i = 0; i < 2; ++i) {
            auto& end = i == 0 ? bundle->tracks[*moved_to].start : bundle->tracks[*moved_to].end;
            end = renumber(moved[i]);
            if (!moved[i].joined() || moved[i].object.id == key.id) continue;
            auto* neighbour = world->find({key.scene, moved[i].object.id});
            if (!neighbour) continue;
            world->touch({key.scene, moved[i].object.id});
            if (auto* back = track::joint_of(*neighbour, moved[i].connector); back && back->object.id == key.id && back->connector == i)
                back->connector = 2 * *moved_to + i;
        }
    }
}

std::string TrackTools::set_bundle(const ObjectKey& key, const track::BundleFields& fields, const std::string& name) {
    auto* world = frame_.world;
    if (!world || !world->active()) return "the live world is off";
    if (world->stepping()) return "a gesture is under way in the editor: try again";
    const auto* object = world->find(key);
    if (!object || !key.scene.track || !(object->get<track::TrackAlignment>() || object->get<track::TrackFormula>()))
        return "not an alignment or a stretch by formulas of the track scene";
    if (fields.tracks.size() < 2 || fields.tracks.size() > track::bundle_max_tracks) return "a line has from 2 to 4 tracks";
    world->touch(key);
    apply_bundle(key, fields);
    world->changed(key.scene);
    join_free(key);
    world->commit(name);
    return {};
}

std::string TrackTools::remove_bundle(const ObjectKey& key, const std::string& name) {
    auto* world = frame_.world;
    if (!world || !world->active()) return "the live world is off";
    if (world->stepping()) return "a gesture is under way in the editor: try again";
    auto* object = world->find(key);
    auto* bundle = object ? object->get<track::TrackBundle>() : nullptr;
    if (!bundle) return "not a line of tracks";
    world->touch(key);
    for (std::uint32_t c = 0; c < 2 * bundle->tracks.size(); ++c) {
        const auto* joint = track::joint_of(static_cast<const scene::Object&>(*object), c);
        if (!joint || !joint->joined()) continue;
        if (world->find({key.scene, joint->object.id})) world->touch({key.scene, joint->object.id});
        track::unjoin(object->scene(), *object, c);
    }
    object->remove(*bundle);
    world->changed(key.scene);
    join_free(key);
    world->commit(name);
    return {};
}

std::string TrackTools::split_bundle(const ObjectKey& key, const std::string& name, std::vector<ObjectKey>* made, double* deviation) {
    auto* world = frame_.world;
    if (!world || !world->active()) return "the live world is off";
    if (world->stepping()) return "a gesture is under way in the editor: try again";
    auto* object = world->find(key);
    const auto* bundle = object ? object->get<track::TrackBundle>() : nullptr;
    if (!bundle) return "not a line of tracks";
    const auto shape = track::bundle_shape(*object, piece_source());
    if (!shape || !shape->ok()) return "the line has no tracks (its axis has mistakes?)";
    // The runs (then the straights between two turnouts) fitted first:
    // nothing changes if one does not fit.
    std::vector<const track::BundleRun*> curves;
    for (const auto& run : shape->runs()) curves.push_back(&run);
    for (const auto& link : shape->links()) curves.push_back(&link);
    std::vector<track::FittedAlignment> fits;
    double worst = 0.0;
    for (const auto* run : curves) {
        fits.push_back(track::fit_alignment(run->samples));
        const auto& fit = fits.back();
        if (fit.points.size() < 2) return "a track's run is too short to split";
        worst = std::max(worst, fit.deviation);
        if (fit.deviation > 0.001 || fit.kink > 0.01 * degrees) {
            if (deviation) *deviation = fit.deviation;
            return "a track's run is not within a millimetre of its arcs";
        }
    }
    if (deviation) *deviation = worst;
    const std::string base = World::own_name(*object);
    const auto joints = bundle->tracks;
    world->touch(key);
    std::vector<ObjectKey> runs, links;
    std::vector<std::vector<ObjectKey>> crossings; // each crossover's pieces
    const std::size_t run_count = shape->runs().size();
    for (std::size_t i = 0; i < curves.size(); ++i) {
        const auto& run = *curves[i];
        const auto made_key = world->make_object(key.scene, base.empty()    ? std::string()
                                                            : i < run_count ? trf("%s: track %u", base.c_str(), run.track + 1)
                                                                            : trf("%s: crossover %u", base.c_str(),
                                                                                  static_cast<unsigned>(*run.from_crossover + 1)));
        if (!made_key) {
            world->cancel();
            return "the track scene did not take a new object";
        }
        auto* o = world->find(*made_key);
        o->transform().position = fits[i].origin;
        auto& alignment = o->add<track::TrackAlignment>();
        alignment.points = fits[i].points;
        alignment.profile = fits[i].profile;
        (i < run_count ? runs : links).push_back(*made_key);
    }
    for (const auto& place : shape->crossovers()) {
        const auto shape_number = bundle->crossovers[place.index].msts_shape;
        const auto* entry = library_piece(shape_number);
        auto& made_pieces = crossings.emplace_back();
        for (const auto& laid : place.pieces) {
            const std::string file = entry ? entry->file : laid.piece->model.path;
            const auto made_key = world->make_object(key.scene, stem(file));
            if (!made_key) {
                world->cancel();
                return "the track scene did not take a new object";
            }
            auto* o = world->find(*made_key);
            o->transform().position = laid.position;
            o->transform().rotation = glm::normalize(glm::quat(laid.rotation));
            o->add<scene::Model>().file.path = file;
            auto& piece = o->add<track::TrackPiece>();
            piece.msts_shape = shape_number;
            piece.joints.resize(laid.piece->connectors.size());
            made_pieces.push_back(*made_key);
        }
        // Two turnouts whose diverging ends meet: joined to each other.
        if (place.turnout && !place.link)
            track::join(*world->find(made_pieces[0]), place.turnout->diverging, *world->find(made_pieces[1]), place.turnout->diverging);
    }
    // Inside: each run (and straight between turnouts) to its crossovers' pieces.
    for (std::size_t i = 0; i < curves.size(); ++i) {
        const auto& run = *curves[i];
        auto* o = world->find(i < run_count ? runs[i] : links[i - run_count]);
        if (run.from_crossover) track::join(*o, 0, *world->find(crossings[*run.from_crossover][run.from_piece]), run.from_connector);
        if (run.to_crossover) track::join(*o, 1, *world->find(crossings[*run.to_crossover][run.to_piece]), run.to_connector);
    }
    // Outside: the line's ends' neighbours to the runs that end there.
    const auto run_at = [&](const std::uint32_t connector) -> std::optional<std::pair<ObjectKey, std::uint32_t>> {
        const std::uint32_t track = connector / 2;
        const bool start = connector % 2 == 0;
        for (std::size_t i = 0; i < shape->runs().size(); ++i) {
            const auto& run = shape->runs()[i];
            if (run.track == track && (start ? !run.from_crossover : !run.to_crossover)) return std::pair{runs[i], start ? 0u : 1u};
        }
        return std::nullopt;
    };
    for (std::uint32_t c = 0; c < 2 * joints.size(); ++c) {
        const auto& joint = c % 2 == 0 ? joints[c / 2].start : joints[c / 2].end;
        if (!joint.joined()) continue;
        const auto mine = run_at(c);
        if (!mine) continue;
        std::optional<std::pair<ObjectKey, std::uint32_t>> other;
        if (joint.object.id == key.id) {
            other = run_at(joint.connector); // a track of this line
        } else if (world->find({key.scene, joint.object.id})) {
            world->touch({key.scene, joint.object.id});
            other = std::pair{ObjectKey{key.scene, joint.object.id}, joint.connector};
        }
        if (other) track::join(*world->find(mine->first), mine->second, *world->find(other->first), other->second);
    }
    std::vector<ObjectKey> all = runs;
    for (const auto& pieces : crossings) all.insert(all.end(), pieces.begin(), pieces.end());
    all.insert(all.end(), links.begin(), links.end());
    carry_to(*world, key, all);
    world->touch_tree(key);
    object->scene().destroy(*object);
    world->changed(key.scene);
    world->commit(name);
    world->choose(all);
    if (made) *made = std::move(all);
    return {};
}

void TrackTools::write_bundle_live() {
    auto* world = frame_.world;
    if (!bundle_object_ || !world) return;
    auto* object = world->find(*bundle_object_);
    const auto* bundle = object ? object->get<track::TrackBundle>() : nullptr;
    if (!bundle || track::bundle_fields(*bundle) == bundle_edit_) return;
    if (!bundle_step_) {
        if (world->stepping()) return;
        world->touch(*bundle_object_);
        bundle_step_ = true;
    }
    apply_bundle(*bundle_object_, bundle_edit_);
    world->changed(bundle_object_->scene);
}

void TrackTools::end_bundle_step() {
    if (!bundle_step_) return;
    bundle_step_ = false;
    auto* world = frame_.world;
    if (!world) return;
    if (bundle_object_ && world->find(*bundle_object_)) {
        join_free(*bundle_object_);
        world->changed(bundle_object_->scene);
    }
    world->commit(tr("Edit a line of tracks"));
    bundle_revision_ = ~0ull;
}

std::shared_ptr<const track::FormulaShape> TrackTools::formula_now(const track::FormulaText& text, bool& fresh) {
    using namespace std::chrono_literals;
    if (formula_job_.valid() && formula_job_.wait_for(0s) == std::future_status::ready) formula_shown_ = formula_job_.get();
    if (auto ready = track::formula_shape_cached(text)) {
        fresh = true;
        formula_shown_ = ready;
        return ready;
    }
    fresh = false;
    if (!formula_job_.valid()) formula_job_ = std::async(std::launch::async, [text] { return track::formula_shape(text); });
    return formula_shown_;
}

void TrackTools::write_formula_live() {
    auto* world = frame_.world;
    if (!formula_object_ || !world) return;
    auto* object = world->find(*formula_object_);
    auto* component = object ? object->get<track::TrackFormula>() : nullptr;
    if (!component || track::formula_text(*component) == formula) return;
    if (!live_step_) {
        if (world->stepping()) return;
        world->touch(*formula_object_);
        live_step_ = true;
    }
    track::set_formula_text(*component, formula);
    world->changed(formula_object_->scene);
}

void TrackTools::end_formula_step() {
    if (!live_step_) return;
    live_step_ = false;
    auto* world = frame_.world;
    if (!world) return;
    if (formula_object_)
        if (auto* object = world->find(*formula_object_)) {
            join_free(*formula_object_);
            grades_from_neighbours(*object);
            world->changed(formula_object_->scene);
        }
    world->commit(tr("Edit a stretch by formulas"));
    // The window reads it back (its grades may follow its neighbours).
    formula_revision_ = ~0ull;
}

// The picture

std::optional<ImVec2> TrackTools::on_screen(const glm::dvec3& route, const ImVec2 pos, const ImVec2 size) const {
    const auto& camera = frame_.frame->edit_camera;
    const auto origin = route_metres(camera.origin);
    const glm::vec3 p(route - origin);
    const glm::mat4 projection = glm::perspective(camera.fov, camera.aspect, 0.05f, 10000.0f);
    const glm::vec4 clip = projection * camera.view * glm::vec4(p, 1.0f);
    if (clip.w <= 0.05f) return std::nullopt;
    const float x = clip.x / clip.w, y = clip.y / clip.w;
    if (std::abs(x) > 4.0f || std::abs(y) > 4.0f) return std::nullopt;
    return ImVec2{pos.x + (x + 1.0f) * 0.5f * size.x, pos.y + (1.0f - y) * 0.5f * size.y};
}

void TrackTools::draw_in_picture(const ImVec2 pos, const ImVec2 size, const bool hovered) {
    has_mouse_ = false;
    preview_line_.clear();
    const bool on = frame_.world && frame_.world->active() && frame_.tab == Tab::edit && frame_.tool == Tool::track && frame_.frame
                    && frame_.frame->edit_camera.valid && size.x > 0.0f && size.y > 0.0f;
    if (!on) {
        cursor_.reset();
        return;
    }
    const auto& io = ImGui::GetIO();
    cursor_.reset();
    if (hovered && frame_.bridge && frame_.bridge->ground_under) {
        const float x = (io.MousePos.x - pos.x) / size.x, y = (io.MousePos.y - pos.y) / size.y;
        if (x >= 0.0f && y >= 0.0f && x <= 1.0f && y <= 1.0f)
            if (const auto hit = frame_.bridge->ground_under(x, y)) cursor_ = route_metres(hit->place);
    }
    double metres_per_pixel = 0.0;
    if (cursor_) {
        const auto& camera = frame_.frame->edit_camera;
        const auto eye = route_metres(camera.origin) + glm::dvec3(camera.eye);
        metres_per_pixel = glm::length(*cursor_ - eye) * 2.0 * std::tan(camera.fov * 0.5) / size.y;
    }
    if (mode == TrackMode::piece) piece_in_picture(pos, size, hovered, metres_per_pixel);
    else if (mode == TrackMode::alignment) alignment_in_picture(pos, size, hovered, metres_per_pixel);
    else formula_in_picture(pos, size, hovered, metres_per_pixel);
}

void TrackTools::piece_in_picture(const ImVec2 pos, const ImVec2 size, const bool hovered, const double metres_per_pixel) {
    const auto& io = ImGui::GetIO();
    const auto* entry = chosen_shape ? library_piece(*chosen_shape) : nullptr;
    if (!entry) {
        preview_line_ = tr("Choose a piece in the Track window.");
        return;
    }
    if (!cursor_) return;
    auto* list = ImGui::GetWindowDrawList();
    const auto definition = laid_piece(*entry, lay_mirrored);
    if (!definition) return;
    const auto& piece = *definition;
    auto magnet_now = magnet;
    // Ctrl held: the magnet off (as the gizmo's snapping); Alt is the view's.
    if (io.KeyCtrl) magnet_now.on = false;
    const auto targets = free_targets();
    auto at = track::piece_at(*cursor_, heading);
    const auto snap = track::snap_piece(piece, at, targets, magnet_now, metres_per_pixel);
    if (snap) at = snap->placement;
    const auto placed = track::piece_connectors(piece, at.position, at.rotation);
    // Its paths.
    for (const auto& path : piece.paths) {
        const double length = track::path_length(path);
        const int steps = std::clamp(static_cast<int>(std::ceil(length / 1.0)), 4, 400);
        std::optional<ImVec2> last;
        for (int i = 0; i <= steps; ++i) {
            const auto p = on_screen(path_point(path, length * i / steps, at), pos, size);
            if (p && last) list->AddLine(*last, *p, snap ? colour_landed : colour_free, 2.5f);
            last = p;
        }
    }
    // Its connectors; each one's joint as it would be: green within 1 mm and
    // 0.01 degrees, red past them (another free end near it).
    const double reach = (std::max)(magnet_now.radius, magnet_now.radius_pixels * metres_per_pixel);
    std::string joint_line;
    for (std::uint32_t c = 0; c < placed.size(); ++c) {
        const auto p = on_screen(placed[c].position, pos, size);
        if (!p) continue;
        const bool landed = snap && snap->own == c;
        const track::MagnetTarget* near_target = nullptr;
        double best = reach;
        for (const auto& t : targets) {
            const double d = glm::length(glm::dvec2(t.connector.position.x - placed[c].position.x, t.connector.position.z - placed[c].position.z));
            if (d <= best) {
                best = d;
                near_target = &t;
            }
        }
        if (!near_target) {
            list->AddCircle(*p, 5.0f, colour_free, 0, 2.0f);
            continue;
        }
        const auto fit = track::joint_fit(placed[c], near_target->connector);
        const bool good = landed || track::fits(fit);
        list->AddCircleFilled(*p, 6.0f, good ? colour_landed : colour_bad);
        if (!joint_line.empty()) joint_line += "; ";
        joint_line += trf("joint: gap %.3f m, kink %.2f°", fit.gap, fit.kink / degrees);
    }
    std::string line = trf("%s (shape %u)", entry->file.c_str(), entry->shape);
    if (snap && snap->turned_round) line += ", " + std::string(tr("turned round"));
    if (lay_mirrored) line += ", " + std::string(tr("mirrored"));
    if (!magnet_now.on) line += ", " + std::string(tr("the magnet off"));
    if (!joint_line.empty()) line += "\n" + joint_line;
    preview_line_ = line;
    label_at(list, io.MousePos, line);
    has_mouse_ = hovered;
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !io.KeyAlt) {
        const auto laid = lay_piece(*entry, at, tr("Lay a piece of track"), lay_mirrored);
        if (!laid.error.empty()) last_result_ = laid.error;
        else last_result_ = trf("Laid %s, joints made: %zu.", entry->file.c_str(), laid.joints);
        // The next piece goes on the same way.
        heading = track::placement_heading(at.rotation);
    }
}

void TrackTools::alignment_in_picture(const ImVec2 pos, const ImVec2 size, const bool hovered, const double metres_per_pixel) {
    const auto& io = ImGui::GetIO();
    auto* list = ImGui::GetWindowDrawList();
    auto magnet_now = magnet;
    if (io.KeyCtrl) magnet_now.on = false;
    const auto targets = free_targets();
    follow_from(targets);
    // The free ends near the cursor, the one the magnet has.
    std::optional<std::size_t> target;
    if (cursor_) {
        target = track::snap_point(*cursor_, targets, magnet_now, metres_per_pixel);
        if (from_ && target && targets[*target].object == from_->object && targets[*target].index == from_->index) target.reset();
        for (const auto& t : targets) {
            if (glm::length(t.connector.position - *cursor_) > 300.0) continue;
            const auto a = on_screen(t.connector.position, pos, size);
            const auto b = on_screen(t.connector.position + glm::dvec3(std::sin(t.connector.heading), 0.0, std::cos(t.connector.heading)) * 4.0, pos, size);
            if (a && b) list->AddLine(*a, *b, colour_target, 2.0f);
            if (a) list->AddCircle(*a, 4.0f, colour_target, 0, 1.5f);
        }
    }
    std::optional<glm::dvec3> point = cursor_;
    if (point && magnet_now.on && grid > 0.0) {
        point->x = std::round(point->x / grid) * grid;
        point->z = std::round(point->z / grid) * grid;
    }
    if (target) {
        if (const auto a = on_screen(targets[*target].connector.position, pos, size)) list->AddCircle(*a, 9.0f, colour_landed, 0, 3.0f);
    }
    // The alignment as it would be with the cursor's point (or its target) next.
    if (drawing_) {
        auto pts = points_;
        std::optional<track::Connector> end;
        if (target) end = targets[*target].connector;
        else if (point) pts.push_back(*point);
        const auto drawn = track::draw_alignment(from_ ? std::optional(from_->connector) : std::nullopt, pts, end, draw_settings());
        if (drawn.ok()) {
            track::TrackAlignment alignment;
            drawn.apply(alignment);
            scene::Scene scratch;
            auto& o = scratch.create("preview");
            o.transform().position = drawn.origin;
            const track::AlignmentShape shape(alignment);
            const double length = shape.plan.length;
            const int steps = std::clamp(static_cast<int>(std::ceil(length / 2.0)), 8, 2000);
            const ImU32 colour = drawn.issues.empty() ? (end ? colour_landed : colour_free) : colour_bad;
            std::optional<ImVec2> last;
            for (int i = 0; i <= steps; ++i) {
                const auto p = on_screen(track::alignment_pose(shape, o.transform(), length * i / steps).position, pos, size);
                if (p && last) list->AddLine(*last, *p, colour, 2.5f);
                last = p;
            }
            // Its intersection points and legs.
            std::optional<ImVec2> before;
            for (const auto& ip : alignment.points) {
                const auto p = on_screen(drawn.origin + glm::dvec3(ip.position.x, 0.0, ip.position.y), pos, size);
                if (p) list->AddRect({p->x - 3.0f, p->y - 3.0f}, {p->x + 3.0f, p->y + 3.0f}, IM_COL32(255, 255, 255, 200));
                if (p && before) list->AddLine(*before, *p, IM_COL32(255, 255, 255, 90), 1.0f);
                before = p;
            }
            preview_line_ = trf("%.1f m, points: %zu", length, alignment.points.size());
            if (const auto& g = drawn.along_ground) {
                preview_line_ += "\n" + trf("grade to %.1f‰; cutting to %.1f m, embankment to %.1f m", g->steepest * 1000.0, (std::max)(g->cut, 0.0), (std::max)(g->fill, 0.0));
                if (g->over_limit) preview_line_ += "\n" + std::string(tr("the ends are too far apart in height for a gentler grade"));
            }
            if (!drawn.issues.empty()) preview_line_ += "\n" + issues_line(drawn.issues);
        }
    } else {
        preview_line_ = tr("Click to start: on a free end (the magnet) or on the ground.");
    }
    std::string line = preview_line_;
    if (target) line += "\n" + std::string(drawing_ ? tr("Click: end on this free end.") : tr("Click: start from this free end."));
    if (!magnet_now.on) line += "\n" + std::string(tr("the magnet off"));
    if (cursor_) label_at(list, io.MousePos, line);
    has_mouse_ = hovered;
    if (!hovered || io.KeyAlt) return;
    if (drawing_ && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        finish_drawing(std::nullopt);
        return;
    }
    if (!ImGui::IsMouseClicked(ImGuiMouseButton_Left) || !point) return;
    taken_.clear();
    if (!drawing_) {
        drawing_ = true;
        points_.clear();
        from_.reset();
        if (target) from_ = targets[*target];
        else points_.push_back(*point);
        return;
    }
    if (target) {
        finish_drawing(targets[*target]);
        return;
    }
    points_.push_back(*point);
}

void TrackTools::formula_in_picture(const ImVec2 pos, const ImVec2 size, const bool hovered, const double metres_per_pixel) {
    const auto& io = ImGui::GetIO();
    auto* list = ImGui::GetWindowDrawList();
    auto magnet_now = magnet;
    if (io.KeyCtrl) magnet_now.on = false;
    if (!cursor_) return;
    const auto targets = free_targets();
    const auto target = track::snap_point(*cursor_, targets, magnet_now, metres_per_pixel);
    // Where it would start: on the free end the magnet has, along it; else
    // at the cursor along the heading ([ and ]).
    auto text = formula;
    scene::Transform at;
    at.position = *cursor_;
    double along = heading;
    if (target) {
        at.position = targets[*target].connector.position;
        along = targets[*target].connector.heading;
        if (text.grade.empty()) text.grade_start = text.grade_end = targets[*target].connector.grade * 1000.0;
        if (const auto a = on_screen(at.position, pos, size)) list->AddCircle(*a, 9.0f, colour_landed, 0, 3.0f);
    }
    at.rotation = yaw(along);
    bool fresh = false;
    const auto shape = formula_now(text, fresh);
    std::string line;
    if (!fresh) line = std::string(tr("Working the formulas out…")) + "\n";
    if (!shape) {
    } else if (!shape->ok()) {
        line += formula_error_text(shape->errors().front());
    } else {
        const double length = shape->length();
        const int steps = std::clamp(static_cast<int>(std::ceil(length / 2.0)), 8, 4000);
        std::optional<ImVec2> last;
        for (int i = 0; i <= steps; ++i) {
            const auto p = on_screen(track::formula_pose(*shape, at, length * i / steps).position, pos, size);
            if (p && last) list->AddLine(*last, *p, target ? colour_landed : colour_free, 2.5f);
            last = p;
        }
        line += trf("%.1f m, turns %.2f°", length, shape->end().heading / degrees);
        // Its end against the free end nearest it.
        const auto ends = track::formula_connectors(*shape, at);
        const double reach = (std::max)(magnet_now.radius, magnet_now.radius_pixels * metres_per_pixel) * 4.0;
        const track::MagnetTarget* near_end = nullptr;
        double best = reach;
        for (std::size_t i = 0; i < targets.size(); ++i) {
            if (target && i == *target) continue;
            const double d = glm::length(targets[i].connector.position - ends[1].position);
            if (d <= best) {
                best = d;
                near_end = &targets[i];
            }
        }
        if (const auto p = on_screen(ends[1].position, pos, size)) {
            if (near_end) {
                const auto fit = track::joint_fit(ends[1], near_end->connector);
                list->AddCircleFilled(*p, 6.0f, track::fits(fit) ? colour_landed : colour_bad);
                line += "\n" + trf("end: gap %.3f m, kink %.2f°, curvature jump %.5f 1/m", fit.gap, fit.kink / degrees, fit.curvature);
            } else {
                list->AddCircle(*p, 5.0f, colour_free, 0, 2.0f);
            }
        }
    }
    if (target) line += "\n" + std::string(tr("Click: lay it on from this free end."));
    if (!magnet_now.on) line += "\n" + std::string(tr("the magnet off"));
    preview_line_ = line;
    label_at(list, io.MousePos, line);
    has_mouse_ = hovered;
    if (!hovered || io.KeyAlt || !ImGui::IsMouseClicked(ImGuiMouseButton_Left)) return;
    if (!fresh) {
        last_result_ = tr("Not laid: the formulas are still worked out; click again when the stretch shows.");
        return;
    }
    const auto laid = lay_formula(formula, target ? std::optional(targets[*target]) : std::nullopt, *cursor_, heading,
                                  tr("Lay a stretch by formulas"));
    if (!laid.error.empty()) {
        last_result_ = laid.error;
        if (!laid.formula_errors.empty()) last_result_ += ": " + formula_error_text(laid.formula_errors.front());
    } else {
        last_result_ = trf("Laid a stretch by formulas, joints made: %zu.", laid.joints);
    }
}

void TrackTools::finish_drawing(const std::optional<track::MagnetTarget>& to) {
    if (!drawing_) return;
    follow_from(free_targets());
    const auto laid = draw_alignment(from_, points_, to, tr("Draw track"));
    // Not laid: its points stay.
    if (!laid.error.empty()) {
        last_result_ = laid.error;
        return;
    }
    last_result_ = trf("Drawn, joints made: %zu.", laid.joints);
    if (!laid.issues.empty()) last_result_ += " " + issues_line(laid.issues);
    cancel_drawing();
}

void TrackTools::cancel_drawing() {
    drawing_ = false;
    from_.reset();
    points_.clear();
    taken_.clear();
}

void TrackTools::follow_from(const std::span<const track::MagnetTarget> targets) {
    if (!from_) return;
    const auto now = std::find_if(targets.begin(), targets.end(), [&](const auto& t) { return t.object == from_->object && t.index == from_->index; });
    if (now != targets.end()) {
        from_ = *now;
        return;
    }
    points_.insert(points_.begin(), from_->connector.position);
    from_.reset();
}

bool TrackTools::line_key(const bool again) {
    if (frame_.tool != Tool::track || mode != TrackMode::alignment) return false;
    if (again) {
        if (taken_.empty()) return drawing_;
        std::tie(from_, points_) = std::move(taken_.back());
        taken_.pop_back();
        drawing_ = true;
        return true;
    }
    if (!drawing_) {
        taken_.clear(); // the project's step goes first now
        return false;
    }
    taken_.emplace_back(from_, points_);
    if (!points_.empty()) points_.pop_back();
    else from_.reset();
    drawing_ = from_ || !points_.empty();
    return true;
}

void TrackTools::shortcuts(const bool picture) {
    if (frame_.tool != Tool::track || !picture || ImGui::GetIO().WantTextInput) return;
    const double step = (ImGui::GetIO().KeyShift ? 1.0 : 15.0) * degrees;
    if (mode != TrackMode::alignment) {
        if (ImGui::IsKeyPressed(ImGuiKey_LeftBracket)) heading = track::wrap_angle(heading - step);
        if (ImGui::IsKeyPressed(ImGuiKey_RightBracket)) heading = track::wrap_angle(heading + step);
    } else if (drawing_) {
        if (ImGui::IsKeyPressed(ImGuiKey_Backspace, false)) line_key(false);
        if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)) finish_drawing(std::nullopt);
    }
}

bool TrackTools::escape() {
    if (frame_.tool != Tool::track || !drawing_) return false;
    cancel_drawing();
    return true;
}

std::string TrackTools::status() const {
    if (frame_.tool != Tool::track) return {};
    if (!preview_line_.empty()) {
        auto line = preview_line_;
        std::replace(line.begin(), line.end(), '\n', ' ');
        // (The window has the keys on its buttons.)
        if (drawing_) line = std::string(tr("double click: the end")) + "; " + line;
        return line;
    }
    return last_result_;
}

// Settings

json5::Value TrackTools::settings_json() const {
    return mcp::object_value({
        {"mode", mcp::string_value(mode == TrackMode::piece ? "piece" : mode == TrackMode::alignment ? "alignment" : "formula")},
        {"magnet", mcp::boolean_value(magnet.on)},
        {"magnet_radius", mcp::number_value(magnet.radius)},
        {"magnet_pixels", mcp::number_value(magnet.radius_pixels)},
        {"magnet_angle", mcp::number_value(magnet.angle)},
        {"radius", mcp::number_value(drawing.radius)},
        {"transition", mcp::number_value(drawing.transition)},
        {"vertical_radius", mcp::number_value(drawing.vertical_radius)},
        {"along_ground", mcp::boolean_value(along_ground)},
        {"max_grade", mcp::number_value(drawing.max_grade * 1000.0)},
        {"grid", mcp::number_value(grid)},
        {"mirrored", mcp::boolean_value(lay_mirrored)},
        {"shape", chosen_shape && *chosen_shape < own_piece_base ? mcp::number_value(*chosen_shape) : mcp::null_value()},
        {"formula", mcp::object_value({{"length", mcp::number_value(formula.length)},
                                       {"by_radius", mcp::boolean_value(formula.by_radius)},
                                       {"curvature", mcp::string_value(formula.curvature)},
                                       {"cant", mcp::string_value(formula.cant)},
                                       {"grade", mcp::string_value(formula.grade)},
                                       {"grade_start", mcp::number_value(formula.grade_start)},
                                       {"grade_end", mcp::number_value(formula.grade_end)},
                                       {"preset", mcp::string_value(formula.preset)}})},
        {"preset", mcp::object_value({{"choice", mcp::string_value(track::formula_preset_key(preset_choice))},
                                      {"radius", mcp::number_value(preset.radius)},
                                      {"transition", mcp::number_value(preset.transition)},
                                      {"cant", mcp::number_value(preset.cant)},
                                      {"length", mcp::number_value(preset.length)},
                                      {"left", mcp::boolean_value(preset.left)}})},
        {"turnout", reflect::to_json5(turnout)},
    });
}

void TrackTools::load_settings(const json5::Value& value) {
    if (!value.is_object()) return;
    const auto mode_name = string_of(value.find("mode"));
    mode = mode_name == "alignment" ? TrackMode::alignment : mode_name == "formula" ? TrackMode::formula : TrackMode::piece;
    magnet.on = bool_of(value.find("magnet"), magnet.on);
    magnet.radius = std::clamp(number_of(value.find("magnet_radius"), magnet.radius), 0.1, 50.0);
    magnet.radius_pixels = std::clamp(number_of(value.find("magnet_pixels"), magnet.radius_pixels), 0.0, 100.0);
    magnet.angle = std::clamp(number_of(value.find("magnet_angle"), magnet.angle), 0.0, 90.0);
    drawing.radius = std::clamp(number_of(value.find("radius"), drawing.radius), 10.0, 100000.0);
    drawing.transition = std::clamp(number_of(value.find("transition"), drawing.transition), 0.0, 1000.0);
    drawing.vertical_radius = std::clamp(number_of(value.find("vertical_radius"), drawing.vertical_radius), 100.0, 1000000.0);
    along_ground = bool_of(value.find("along_ground"), along_ground);
    drawing.max_grade = std::clamp(number_of(value.find("max_grade"), drawing.max_grade * 1000.0), 0.0, 100.0) / 1000.0;
    grid = std::clamp(number_of(value.find("grid"), grid), 0.0, 1000.0);
    lay_mirrored = bool_of(value.find("mirrored"), lay_mirrored);
    if (const auto* shape = value.find("shape"); shape && shape->is_number() && shape->number < own_piece_base)
        chosen_shape = static_cast<std::uint32_t>(shape->number);
    if (const auto* f = value.find("formula"); f && f->is_object()) {
        formula.length = std::clamp(number_of(f->find("length"), formula.length), 0.1, 20000.0);
        formula.by_radius = bool_of(f->find("by_radius"), formula.by_radius);
        formula.curvature = string_of(f->find("curvature"), formula.curvature);
        formula.cant = string_of(f->find("cant"), formula.cant);
        formula.grade = string_of(f->find("grade"), formula.grade);
        formula.grade_start = std::clamp(number_of(f->find("grade_start"), formula.grade_start), -1000.0, 1000.0);
        formula.grade_end = std::clamp(number_of(f->find("grade_end"), formula.grade_end), -1000.0, 1000.0);
        formula.preset = string_of(f->find("preset"), formula.preset);
    }
    if (const auto* p = value.find("preset"); p && p->is_object()) {
        if (const auto choice = track::formula_preset_of(string_of(p->find("choice")))) preset_choice = *choice;
        preset.radius = std::clamp(number_of(p->find("radius"), preset.radius), 1.0, 1e6);
        preset.transition = std::clamp(number_of(p->find("transition"), preset.transition), 0.1, 20000.0);
        preset.cant = std::clamp(number_of(p->find("cant"), preset.cant), 0.0, 1000.0);
        preset.length = std::clamp(number_of(p->find("length"), preset.length), 0.1, 20000.0);
        preset.left = bool_of(p->find("left"), preset.left);
    }
    if (const auto* t = value.find("turnout"); t && t->is_object()) {
        reflect::Reading reading;
        reflect::from_json5(turnout, *t, reading);
    }
}

// The window

void TrackTools::library_ui() {
    const auto& pieces = library();
    if (pieces.empty()) {
        ui::wrapped_hint(tr("No pieces: the route's tsection.dat was not read."));
        return;
    }
    for (const auto& e : library_errors_) ui::wrapped_text(trf("An own piece not read: %s", e.c_str()).c_str());
    ImGui::SetNextItemWidth(-FLT_MIN);
    char buffer[128] = {};
    std::snprintf(buffer, sizeof(buffer), "%s", filter_.c_str());
    if (ImGui::InputTextWithHint("##track_filter", tr("Filter by the file's name"), buffer, sizeof(buffer))) filter_ = buffer;
    std::vector<std::size_t> shown;
    const auto wanted = lower(filter_);
    std::size_t own = 0;
    for (std::size_t i = 0; i < pieces.size(); ++i) {
        own += pieces[i].own();
        if (wanted.empty() || lower(pieces[i].name).find(wanted) != std::string::npos) shown.push_back(i);
    }
    ui::wrapped_hint(trf("%zu of %zu pieces (the project's own %zu, then tsection.dat's shapes).", shown.size(), pieces.size(), own).c_str());
    // The rows under it (the aids, the folded sections, the last row) stay
    // in sight while the window has the room.
    const float line = ImGui::GetTextLineHeightWithSpacing();
    const float height = (std::max)(line * 5.0f, ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing() * 5.5f - line * 2.0f);
    if (ImGui::BeginChild("##track_pieces", {0.0f, height}, ImGuiChildFlags_Borders,
                          ImGuiWindowFlags_HorizontalScrollbar)) {
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(shown.size()));
        while (clipper.Step())
            for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
                const auto& entry = pieces[shown[static_cast<std::size_t>(row)]];
                const auto label = (entry.own() ? trf("Own: %s: connectors %zu, paths %zu%s", entry.name.c_str(), entry.piece->connectors.size(),
                                                      entry.piece->paths.size(), entry.file.empty() ? tr(", no model (drawn as its paths)") : "")
                                                 : trf("%s (shape %u): connectors %zu, paths %zu", entry.file.c_str(), entry.shape,
                                                       entry.piece->connectors.size(), entry.piece->paths.size()))
                                   + (entry.piece->by_hand ? tr(", thrown by hand") : "") + "##piece" + std::to_string(entry.shape);
                if (ImGui::Selectable(label.c_str(), chosen_shape && *chosen_shape == entry.shape)) chosen_shape = entry.shape;
            }
    }
    ImGui::EndChild();
}

void TrackTools::drawing_ui() {
    look::begin_form("##drawing", form_share);
    double_row(tr("Curves' radius, m"), "##draw_radius", drawing.radius, 10.0, 100.0, "%.0f");
    double_row(tr("Transition curves, m"), "##draw_transition", drawing.transition, 5.0, 20.0, "%.0f");
    drawing.radius = std::clamp(drawing.radius, 10.0, 100000.0);
    drawing.transition = std::clamp(drawing.transition, 0.0, 1000.0);
    ui::wrapped_checkbox(tr("Profile along the ground"), &along_ground);
    if (along_ground) {
        double grade = drawing.max_grade * 1000.0;
        if (double_row(tr("Grades no steeper than, ‰"), "##draw_grade", grade, 1.0, 5.0, "%.1f")) drawing.max_grade = std::clamp(grade, 0.0, 100.0) / 1000.0;
    }
    look::end_form();
    if (!drawing_) return;
    ui::wrapped_text(trf("Drawing: points %zu%s.", points_.size(), from_ ? tr(", from a free end") : "").c_str());
    if (ImGui::Button(tr("End here (Enter)"))) finish_drawing(std::nullopt);
    ui::same_line_for(tr("A point back (Backspace)"));
    if (ImGui::Button(tr("A point back (Backspace)"))) line_key(false);
    ui::same_line_for(tr("Drop (Esc)"));
    if (ImGui::Button(tr("Drop (Esc)"))) cancel_drawing();
}

void TrackTools::more_settings_ui() {
    if (!ImGui::CollapsingHeader((std::string(tr("More")) + "###track_more").c_str())) return;
    look::begin_form("##track_more", form_share);
    if (mode == TrackMode::piece || (mode == TrackMode::formula && !formula_object_)) {
        double shown = heading / degrees;
        if (double_row(mode == TrackMode::piece ? tr("A free piece's heading, ° ([ and ])") : tr("A free stretch's heading, ° ([ and ])"), "##heading",
                       shown, 1.0, 15.0, "%.1f"))
            heading = track::wrap_angle(shown * degrees);
    }
    if (mode == TrackMode::alignment) {
        double_row(tr("Vertical curves' radius, m"), "##draw_vertical", drawing.vertical_radius, 500.0, 2000.0, "%.0f");
        double_row(tr("Grid of the points, m (0: none)"), "##draw_grid", grid, 1.0, 5.0, "%.1f");
        drawing.vertical_radius = std::clamp(drawing.vertical_radius, 100.0, 1000000.0);
        grid = std::clamp(grid, 0.0, 1000.0);
    }
    if (magnet.on) {
        double_row(tr("The magnet's reach, m"), "##magnet_radius", magnet.radius, 0.1, 1.0, "%.2f");
        double_row(tr("or pixels of the screen"), "##magnet_pixels", magnet.radius_pixels, 1.0, 4.0, "%.0f");
        double_row(tr("The magnet turns by up to, °"), "##magnet_angle", magnet.angle, 1.0, 5.0, "%.1f");
        magnet.radius = std::clamp(magnet.radius, 0.1, 50.0);
        magnet.radius_pixels = std::clamp(magnet.radius_pixels, 0.0, 100.0);
        magnet.angle = std::clamp(magnet.angle, 0.0, 90.0);
    }
    look::end_form();
    if (mode != TrackMode::piece || library().empty()) return;
    ui::wrapped_checkbox(tr("Lay as the mirror image (left for right; drawn by its paths)"), &lay_mirrored);
    // The project's own pieces (.trackpiece.json5 in Content): read again,
    // a shape saved as one to start from.
    if (ImGui::Button(tr("Read the own pieces again"))) reload_library();
    const auto* chosen_entry = chosen_shape ? library_piece(*chosen_shape) : nullptr;
    ui::same_line_for(tr("Save the shape as an own piece"));
    ImGui::BeginDisabled(!chosen_entry || chosen_entry->own() || !frame_.project);
    if (ImGui::Button(tr("Save the shape as an own piece"))) {
        std::string error, path;
        library_note_ = save_as_own_piece(*chosen_shape, error, &path) ? trf("Saved as %s: its geometry and model are edited in the file.", path.c_str())
                                                                        : trf("Not saved: %s", error.c_str());
    }
    ImGui::EndDisabled();
    if (!library_note_.empty()) ui::wrapped_text(library_note_.c_str());
}

void TrackTools::formula_ui() {
    auto* world = frame_.world;
    const auto track_key = SceneKey::track_scene();
    // The chosen formula object: the window edits it.
    std::optional<ObjectKey> chosen;
    if (const auto active = world->active_choice(); active && active->scene == track_key)
        if (const auto* object = world->find(*active); object && object->get<track::TrackFormula>()) chosen = *active;
    if (chosen != formula_object_) {
        end_formula_step();
        formula_object_ = chosen;
        formula_revision_ = ~0ull;
        formula_pending_ = false;
    }
    track::TrackFormula* component = nullptr;
    if (formula_object_)
        if (auto* object = world->find(*formula_object_)) component = object->get<track::TrackFormula>();
    // Its fields as they are now (undone, changed elsewhere), unless typed.
    if (component && !live_step_ && !formula_pending_ && formula_revision_ != world->revision()) {
        formula = track::formula_text(*component);
        formula_revision_ = world->revision();
    }
    if (component) {
        const auto* object = world->find(*formula_object_);
        ui::wrapped_text(trf("Editing %s: changes go to it as they are typed; with a mistake it keeps its last good shape.",
                             World::label(*object).c_str())
                             .c_str());
        if (ImGui::Button(tr("Lay a new one (choose nothing)"))) world->choose_none();
    }
    look::begin_form("##formula", form_share);
    bool edited = false;
    bool active = false;
    const auto note_active = [&] { active = active || ImGui::IsItemActive(); };

    // The presets.
    ImGui::SeparatorText(tr("Presets"));
    // The name on its own row (wrapped), the list under it.
    ui::wrapped_text(trf("Preset: %s", tr(track::formula_preset_name(preset_choice))).c_str());
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("##formula_preset", tr("Choose a preset"))) {
        for (std::size_t i = 0; i < track::formula_preset_count; ++i) {
            const auto p = static_cast<track::FormulaPreset>(i);
            if (ImGui::Selectable(tr(track::formula_preset_name(p)), p == preset_choice)) preset_choice = p;
        }
        ImGui::EndCombo();
    }
    const bool curve = preset_choice != track::FormulaPreset::straight && preset_choice != track::FormulaPreset::cant_linear
                       && preset_choice != track::FormulaPreset::cant_s;
    const bool transition = preset_choice == track::FormulaPreset::clothoid || preset_choice == track::FormulaPreset::bloss
                            || preset_choice == track::FormulaPreset::sine || preset_choice == track::FormulaPreset::whole_curve;
    const bool whole = !transition || preset_choice == track::FormulaPreset::whole_curve;
    if (curve) {
        double_row(tr("Radius, m"), "##preset_radius", preset.radius, 10.0, 100.0, "%.0f");
        ui::wrapped_checkbox(preset.left ? tr("Turns to the left") : tr("Turns to the right"), &preset.left);
    }
    if (transition) double_row(tr("Transition, m"), "##preset_transition", preset.transition, 5.0, 20.0, "%.1f");
    if (preset_choice != track::FormulaPreset::straight) double_row(tr("Cant, mm"), "##preset_cant", preset.cant, 5.0, 20.0, "%.0f");
    if (whole && preset_choice != track::FormulaPreset::cant_linear && preset_choice != track::FormulaPreset::cant_s)
        double_row(tr("Length, m"), "##preset_length", preset.length, 10.0, 100.0, "%.1f");
    preset.radius = std::clamp(preset.radius, 1.0, 1e6);
    preset.transition = std::clamp(preset.transition, 0.1, 20000.0);
    preset.cant = std::clamp(preset.cant, 0.0, 1000.0);
    preset.length = std::clamp(preset.length, 0.1, 20000.0);
    if (ImGui::Button(tr("Fill the formulas in"))) {
        track::apply_preset(formula, preset_choice, preset);
        edited = true;
    }

    // The formulas.
    ImGui::SeparatorText(tr("Formulas of s (0..L) with math"));
    bool fresh = false;
    const auto shape = formula_now(formula, fresh);
    // Till its shape comes, the mistakes the parser sees at once.
    std::vector<track::FormulaError> quick;
    if (!fresh)
        for (const auto [field, text] : {std::pair{track::FormulaField::curvature, &formula.curvature},
                                         std::pair{track::FormulaField::cant, &formula.cant},
                                         std::pair{track::FormulaField::grade, &formula.grade}})
            if (auto e = track::check_formula(*text, field)) quick.push_back(std::move(*e));
    const auto& errors = fresh ? shape->errors() : quick;
    const auto field_errors = [&](const track::FormulaField field, const std::string& text) {
        for (const auto& e : errors) {
            if (e.field != field) continue;
            // A caret under the column, where it shows.
            if (e.column) {
                const float before = ImGui::CalcTextSize(text.c_str(), text.c_str() + std::min(text.size(), *e.column - 1)).x;
                const float x = ImGui::GetStyle().FramePadding.x + before;
                if (x < ImGui::GetContentRegionAvail().x - 8.0f) {
                    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + x);
                    ImGui::TextColored({1.0f, 0.4f, 0.35f, 1.0f}, "^");
                }
            }
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4{1.0f, 0.45f, 0.4f, 1.0f});
            ui::wrapped_text(formula_error_text(e).c_str());
            ImGui::PopStyleColor();
        }
    };
    const auto text_row = [&](const char* label, const char* id, std::string& value, const track::FormulaField field) {
        ui::wrapped_text(label);
        char buffer[1024] = {};
        std::snprintf(buffer, sizeof(buffer), "%s", value.c_str());
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::InputText(id, buffer, sizeof(buffer))) {
            value = buffer;
            edited = true;
        }
        note_active();
        field_errors(field, value);
    };
    if (double_row(tr("Length L, m"), "##formula_length", formula.length, 1.0, 10.0, "%.2f")) edited = true;
    note_active();
    field_errors(track::FormulaField::length, {});
    if (ui::wrapped_checkbox(formula.by_radius ? tr("Given as the radius R(s)") : tr("Given as the curvature k(s)"), &formula.by_radius))
        edited = true;
    text_row(formula.by_radius ? tr("Radius R(s), m (+ to the left, - to the right, 0: straight)")
                               : tr("Curvature k(s), 1/m (+ to the left, - to the right)"),
             "##formula_curvature", formula.curvature, track::FormulaField::curvature);
    text_row(tr("Cant h(s), mm (on the curve's outer rail)"), "##formula_cant", formula.cant, track::FormulaField::cant);
    text_row(tr("Grade i(s), per mille (empty: from the grade at its start to the one at its end)"), "##formula_grade", formula.grade,
             track::FormulaField::grade);
    if (formula.grade.find_first_not_of(" \t") == std::string::npos) {
        if (double_row(tr("Grade at the start, per mille (a joined neighbour's when laid)"), "##formula_grade_start", formula.grade_start, 0.5, 5.0,
                       "%.2f"))
            edited = true;
        note_active();
        if (double_row(tr("Grade at the end, per mille"), "##formula_grade_end", formula.grade_end, 0.5, 5.0, "%.2f")) edited = true;
        note_active();
    }
    if (edited) {
        formula.length = std::clamp(formula.length, 0.1, 20000.0);
        formula_pending_ = component != nullptr;
    }
    formula_active_ = formula_active_ || active;
    // The chosen one's shape written when it has come (now, or frames on).
    bool now_fresh = false;
    const auto now = formula_now(formula, now_fresh);
    if (formula_pending_ && now_fresh) {
        formula_pending_ = false;
        if (component && now->ok()) write_formula_live();
    }
    if (!now_fresh) ui::wrapped_text(tr("Working the formulas out…"));

    // Its plots and joints (the last shape that came while the new one is
    // worked out).
    if (now && now->ok()) {
        ImGui::SeparatorText(tr("Along s"));
        const double length = now->length();
        ui::wrapped_text(trf("%.2f m, turns %.3f° (%s), integrated in %zu steps.", length, std::abs(now->end().heading) / degrees,
                             now->end().heading < 0.0 ? tr("to the left") : tr("to the right"), now->steps())
                             .c_str());
        constexpr int samples = 200;
        std::array<float, samples> k{}, h{}, i{};
        // Rounding's dust (1e-21) shown as the 0 it is.
        const auto clean = [](const double v) { return static_cast<float>(std::abs(v) < 1e-12 ? 0.0 : v); };
        for (int n = 0; n < samples; ++n) {
            const auto p = now->at(length * n / (samples - 1));
            k[n] = clean(-p.curvature); // as written: left positive
            h[n] = clean(p.cant);
            i[n] = clean(p.grade * 1000.0);
        }
        const auto plot = [&](const char* label, const char* id, const std::array<float, samples>& values) {
            const auto [low, high] = std::minmax_element(values.begin(), values.end());
            ui::wrapped_text(trf("%s: from %.5g to %.5g", label, *low, *high).c_str());
            const float pad = (*high - *low) * 0.1f + 1e-6f;
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::PlotLines(id, values.data(), samples, 0, nullptr, *low - pad, *high + pad, {0.0f, 54.0f});
        };
        plot(tr("Curvature k, 1/m (+ to the left)"), "##plot_k", k);
        plot(tr("Cant h, mm"), "##plot_h", h);
        plot(tr("Grade i, per mille"), "##plot_i", i);
        if (component) {
            const auto* object = world->find(*formula_object_);
            const auto ends = track::formula_connectors(*now, object->transform());
            const auto& all = connectors();
            for (std::uint32_t end = 0; end < 2; ++end) {
                const auto& joint = end == 0 ? component->start : component->end;
                const char* which = end == 0 ? tr("Start joint") : tr("End joint");
                if (!joint.joined()) {
                    ui::wrapped_text(trf("%s: free.", which).c_str());
                    continue;
                }
                const auto it = std::find_if(all.begin(), all.end(), [&](const track::NetworkConnector& c) {
                    return c.object == joint.object.id && c.index == joint.connector;
                });
                if (it == all.end()) {
                    ui::wrapped_text(trf("%s: joined to an object that is not there.", which).c_str());
                    continue;
                }
                const auto fit = track::joint_fit(ends[end], it->connector);
                const bool good = track::fits(fit);
                ImGui::PushStyleColor(ImGuiCol_Text, good ? ImVec4{0.5f, 0.95f, 0.55f, 1.0f} : ImVec4{1.0f, 0.45f, 0.4f, 1.0f});
                ui::wrapped_text(trf("%s: joined; gap %.4f m, kink %.3f°, curvature jump %.6f 1/m, cant jump %.1f mm.", which, fit.gap,
                                     fit.kink / degrees, fit.curvature, fit.cant)
                                     .c_str());
                ImGui::PopStyleColor();
            }
            if (ImGui::Button(tr("To alignment (where it is arcs and clothoids)"))) {
                end_formula_step();
                double deviation = 0.0;
                const auto error = formula_into_alignment(*formula_object_, tr("Turn a stretch by formulas into an alignment"), &deviation);
                last_result_ = error.empty() ? trf("Turned into an alignment, within %.3f mm of the formulas.", deviation * 1000.0)
                                             : std::string(tr("Not turned into an alignment: ")) + tr(error.c_str());
            }
        }
    }
    look::end_form();
}

void TrackTools::bundle_ui() {
    auto* world = frame_.world;
    const auto track_key = SceneKey::track_scene();
    // The chosen alignment or stretch: made a line, or its line edited.
    std::optional<ObjectKey> chosen;
    if (const auto active = world->active_choice(); active && active->scene == track_key)
        if (const auto* object = world->find(*active); object && (object->get<track::TrackAlignment>() || object->get<track::TrackFormula>()))
            chosen = *active;
    if (chosen != bundle_object_) {
        end_bundle_step();
        bundle_object_ = chosen;
        bundle_revision_ = ~0ull;
    }
    if (!bundle_object_) return;
    auto* object = world->find(*bundle_object_);
    if (!object) return;
    ImGui::Separator();
    if (!ImGui::CollapsingHeader(tr("A line of several tracks"), ImGuiTreeNodeFlags_DefaultOpen)) return;
    look::begin_form("bundle", form_share);
    const auto axis_combo = [&](track::BundleAxis& axis, const std::size_t tracks) {
        const auto name = [](const track::BundleAxis a) -> std::string {
            return a == track::BundleAxis::middle ? std::string(tr("the middle between the outer tracks"))
                                                  : trf("track %d", static_cast<int>(a) + 1);
        };
        ui::wrapped_text(trf("The axis: %s", name(axis).c_str()).c_str());
        bool changed = false;
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::BeginCombo("##axis", tr("Choose the axis"))) {
            for (std::size_t i = 0; i <= tracks; ++i) {
                const auto a = i == tracks ? track::BundleAxis::middle : static_cast<track::BundleAxis>(i);
                if (ImGui::Selectable(name(a).c_str(), a == axis)) {
                    axis = a;
                    changed = true;
                }
            }
            ImGui::EndCombo();
        }
        return changed;
    };
    auto* bundle = object->get<track::TrackBundle>();
    if (!bundle) {
        ui::wrapped_hint(tr("The chosen alignment or stretch becomes the axis of 2-4 tracks laid along it, each at its gap from the next; "
                            "crossovers go between them. The tracks' ends are the connectors: its own joints go on with the axis "
                            "track's ends (with the middle as the axis they are made free)."));
        int count = static_cast<int>(line_tracks);
        ui::wrapped_text(trf("Tracks: %d", count).c_str());
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::SliderInt("##line_tracks", &count, 2, 4, "%d")) line_tracks = static_cast<std::uint32_t>(std::clamp(count, 2, 4));
        axis_combo(line_axis, line_tracks);
        double_row(tr("Gap between neighbouring tracks, m"), "##line_gap", line_gap, 0.1, 0.5, "%.3f");
        line_gap = std::clamp(line_gap, 1.0, 50.0);
        if (ImGui::Button(tr("Make a line of tracks"))) {
            track::BundleFields fields;
            fields.axis = line_axis;
            fields.tracks.resize(line_tracks);
            fields.spacing.push_back({0.0, line_gap, line_gap, line_gap});
            const auto error = set_bundle(*bundle_object_, fields, tr("Make a line of tracks"));
            last_result_ = error.empty() ? std::string(tr("Made a line of tracks.")) : std::string(tr("Not made: ")) + tr(error.c_str());
            bundle_revision_ = ~0ull;
        }
        look::end_form();
        return;
    }
    // Its fields as they are now (undone, changed elsewhere), unless typed.
    if (!bundle_step_ && bundle_revision_ != world->revision()) {
        bundle_edit_ = track::bundle_fields(*bundle);
        bundle_revision_ = world->revision();
    }
    auto& f = bundle_edit_;
    if (f.spacing.empty()) f.spacing.push_back({});
    bool edited = false, active = false;
    const auto note = [&] { active = active || ImGui::IsItemActive(); };
    const auto shape = track::bundle_shape(*object, piece_source());
    const double length = shape ? shape->length() : 0.0;

    int count = static_cast<int>(f.tracks.size());
    ui::wrapped_text(trf("Tracks: %d (numbered from the left along the axis)", count).c_str());
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::SliderInt("##tracks", &count, 2, 4, "%d")) {
        f.tracks.resize(static_cast<std::size_t>(std::clamp(count, 2, 4)));
        edited = true;
    }
    note();
    if (axis_combo(f.axis, f.tracks.size())) edited = true;

    ImGui::SeparatorText(tr("Spacing points"));
    for (std::size_t i = 0; i < f.spacing.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        auto& p = f.spacing[i];
        ui::wrapped_text(i == 0 ? tr("The gaps from the line's start") : trf("Point %zu", i + 1).c_str());
        if (i > 0) {
            if (double_row(tr("Reached at chainage, m"), "##at", p.chainage, 1.0, 10.0, "%.1f")) edited = true;
            note();
        }
        for (std::size_t g = 0; g + 1 < f.tracks.size(); ++g) {
            double& gap = g == 0 ? p.gap_1 : g == 1 ? p.gap_2 : p.gap_3;
            const auto label = trf("Gap between tracks %zu and %zu, m", g + 1, g + 2);
            const auto id = "##gap" + std::to_string(g);
            if (double_row(label.c_str(), id.c_str(), gap, 0.05, 0.5, "%.3f")) edited = true;
            note();
            gap = std::clamp(gap, 1.0, 50.0);
        }
        if (i > 0) {
            if (double_row(tr("Changed over before it, m (0: at once)"), "##over", p.length, 1.0, 10.0, "%.1f")) edited = true;
            note();
            p.length = std::max(p.length, 0.0);
            bool cosine = p.change == track::SpacingChange::cosine;
            if (ui::wrapped_checkbox(cosine ? tr("Changed by a cosine") : tr("Changed by two arcs (a reverse S)"), &cosine)) {
                p.change = cosine ? track::SpacingChange::cosine : track::SpacingChange::arcs;
                edited = true;
            }
            if (ImGui::Button(tr("Remove the point"))) {
                f.spacing.erase(f.spacing.begin() + static_cast<std::ptrdiff_t>(i));
                edited = true;
                ImGui::PopID();
                break;
            }
        }
        p.chainage = std::clamp(p.chainage, 0.0, std::max(length, 0.0));
        ImGui::PopID();
    }
    if (ImGui::Button(tr("Add a spacing point"))) {
        auto p = f.spacing.back();
        p.chainage = std::min(p.chainage + std::max(length / 4.0, 1.0), length);
        p.length = std::min(50.0, std::max(p.chainage - f.spacing.back().chainage, 0.0));
        f.spacing.push_back(p);
        edited = true;
    }

    ImGui::SeparatorText(tr("Cant"));
    for (std::size_t t = 0; t < f.tracks.size(); ++t) {
        ImGui::PushID(static_cast<int>(100 + t));
        bool own = f.tracks[t].cant.has_value();
        const auto label = own ? trf("Track %zu: its own cant", t + 1) : trf("Track %zu: the axis's cant", t + 1);
        if (ui::wrapped_checkbox(label.c_str(), &own)) {
            f.tracks[t].cant = own ? std::optional<float>(0.0f) : std::nullopt;
            edited = true;
        }
        if (own) {
            double cant = *f.tracks[t].cant;
            if (double_row(tr("Its cant, mm"), "##cant", cant, 5.0, 20.0, "%.0f")) {
                f.tracks[t].cant = static_cast<float>(std::clamp(cant, 0.0, 1000.0));
                edited = true;
            }
            note();
        }
        ImGui::PopID();
    }

    ImGui::SeparatorText(tr("Crossovers"));
    const auto& shapes = crossover_pieces();
    const auto shape_name = [&](const std::uint32_t number) -> std::string {
        const auto* entry = library_piece(number);
        if (!entry) return trf("shape %u (not in the library)", number);
        if (const auto g = track::crossover_geometry(*entry->piece))
            return trf("%s: a crossover, spacing %.3f m, %.1f m long", entry->file.c_str(), g->spacing(), g->length);
        if (const auto t = track::turnout_geometry(*entry->piece))
            return trf(t->side > 0.0 ? "%s: two right-hand turnouts (from the left track forward), spacing %.2f m at least"
                                     : "%s: two left-hand turnouts (from the right track forward), spacing %.2f m at least",
                       entry->file.c_str(), 2.0 * std::abs(t->side));
        return entry->file;
    };
    if (shapes.empty())
        ui::wrapped_hint(tr("The library has no crossovers (two parallel tracks with a path from one to the other) nor turnouts."));
    else
        ui::wrapped_hint(tr("A crossover is a crossover piece, or two turnouts of the library and a straight between them: right-hand "
                            "ones lead from the left track forward to the right one, left-hand ones the other way."));
    for (std::size_t k = 0; k < f.crossovers.size(); ++k) {
        ImGui::PushID(static_cast<int>(200 + k));
        auto& x = f.crossovers[k];
        ui::wrapped_text(trf("Crossover %zu: %s", k + 1, shape_name(x.msts_shape).c_str()).c_str());
        if (double_row(tr("Its start at chainage, m"), "##at", x.chainage, 1.0, 10.0, "%.1f")) edited = true;
        note();
        x.chainage = std::clamp(x.chainage, 0.0, std::max(length, 0.0));
        int between = static_cast<int>(x.between);
        const int last = static_cast<int>(f.tracks.size()) - 1;
        ui::wrapped_text(trf("Between tracks %d and %d", between, between + 1).c_str());
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::SliderInt("##between", &between, 1, std::max(last, 1), "%d")) {
            x.between = static_cast<std::uint32_t>(std::clamp(between, 1, std::max(last, 1)));
            edited = true;
        }
        note();
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::BeginCombo("##shape", tr("Choose its crossover or turnout"))) {
            ImGui::SetNextItemWidth(-FLT_MIN);
            char buffer[128];
            std::snprintf(buffer, sizeof(buffer), "%s", crossover_filter_.c_str());
            if (ImGui::InputTextWithHint("##filter", tr("Filter by the file's name"), buffer, sizeof(buffer))) crossover_filter_ = buffer;
            const auto wanted = lower(crossover_filter_);
            for (const auto* entry : shapes) {
                if (!wanted.empty() && lower(entry->file).find(wanted) == std::string::npos) continue;
                if (ImGui::Selectable(shape_name(entry->shape).c_str(), entry->shape == x.msts_shape)) {
                    x.msts_shape = entry->shape;
                    edited = true;
                }
            }
            ImGui::EndCombo();
        }
        if (ImGui::Button(tr("Remove the crossover"))) {
            f.crossovers.erase(f.crossovers.begin() + static_cast<std::ptrdiff_t>(k));
            edited = true;
            ImGui::PopID();
            break;
        }
        ImGui::PopID();
    }
    if (!shapes.empty() && ImGui::Button(tr("Add a crossover"))) {
        track::BundleCrossover x;
        x.msts_shape = shapes.front()->shape;
        const auto g = track::crossover_geometry(*shapes.front()->piece);
        const auto t = g ? std::nullopt : track::turnout_geometry(*shapes.front()->piece);
        const auto span = g ? std::optional<double>(g->length) : t ? track::turnout_crossover_length(*t, track::bundle_default_gap) : std::nullopt;
        x.chainage = std::max(0.0, (length - span.value_or(0.0)) / 2.0);
        f.crossovers.push_back(x);
        edited = true;
    }
    if (edited) write_bundle_live();
    bundle_active_ = bundle_active_ || active;

    // What it makes: each track, its ends' joints, the issues.
    const auto now = track::bundle_shape(*object, piece_source());
    if (now && now->ok()) {
        ImGui::SeparatorText(tr("Its tracks"));
        const auto& all = connectors();
        const auto ends = now->connectors();
        for (std::uint32_t t = 0; t < now->tracks(); ++t) {
            double total = 0.0;
            std::size_t runs = 0;
            for (const auto& run : now->runs())
                if (run.track == t) {
                    total += run.length();
                    ++runs;
                }
            const double sharpest = now->sharpest()[t];
            const std::string radius = std::isfinite(sharpest) ? trf("%.0f m", sharpest) : std::string(tr("none (straight)"));
            ui::wrapped_text(trf("Track %u: %.2f m in %zu runs; its sharpest radius %s.", t + 1, total, runs, radius.c_str()).c_str());
            for (std::uint32_t end = 0; end < 2; ++end) {
                const auto& joint = end == 0 ? bundle->tracks[t].start : bundle->tracks[t].end;
                const char* which = end == 0 ? tr("its start") : tr("its end");
                if (!joint.joined()) {
                    ui::wrapped_text(trf("  %s: free.", which).c_str());
                    continue;
                }
                const auto it = std::find_if(all.begin(), all.end(), [&](const track::NetworkConnector& c) {
                    return c.object == joint.object.id && c.index == joint.connector;
                });
                if (it == all.end()) {
                    ui::wrapped_text(trf("  %s: joined to an object that is not there.", which).c_str());
                    continue;
                }
                const auto fit = track::joint_fit(ends[2 * t + end], it->connector);
                ImGui::PushStyleColor(ImGuiCol_Text, track::fits(fit) ? ImVec4{0.5f, 0.95f, 0.55f, 1.0f} : ImVec4{1.0f, 0.45f, 0.4f, 1.0f});
                ui::wrapped_text(trf("  %s: joined; gap %.4f m, kink %.3f°.", which, fit.gap, fit.kink / degrees).c_str());
                ImGui::PopStyleColor();
            }
        }
    } else {
        ui::wrapped_hint(tr("No tracks drawn: its axis has mistakes."));
    }
    if (now && !now->issues().empty()) {
        ImGui::SeparatorText(tr("Issues"));
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4{1.0f, 0.45f, 0.4f, 1.0f});
        for (const auto& issue : now->issues()) ui::wrapped_text(filled(tr(issue.message.c_str()), issue.arguments).c_str());
        ImGui::PopStyleColor();
    }
    ImGui::Separator();
    if (ImGui::Button(tr("Split into separate alignments"))) {
        end_bundle_step();
        double deviation = 0.0;
        std::vector<ObjectKey> made;
        const auto error = split_bundle(*bundle_object_, tr("Split a line of tracks"), &made, &deviation);
        last_result_ = error.empty() ? trf("Split into %zu objects, within %.3f mm of the tracks.", made.size(), deviation * 1000.0)
                                     : std::string(tr("Not split: ")) + tr(error.c_str());
        look::end_form();
        return;
    }
    ui::same_line_for(tr("Take the line off (its axis stays)"));
    if (ImGui::Button(tr("Take the line off (its axis stays)"))) {
        end_bundle_step();
        const auto error = remove_bundle(*bundle_object_, tr("Take a line of tracks off"));
        last_result_ = error.empty() ? std::string(tr("The line taken off.")) : std::string(tr("Not taken off: ")) + tr(error.c_str());
        bundle_revision_ = ~0ull;
    }
    look::end_form();
}

void TrackTools::draw_window() {
    problems_.draw_window();
    map_window_.draw_window();
    const bool tool_on = frame_.tool == Tool::track;
    const bool chosen = tool_on && last_tool_ != Tool::track;
    last_tool_ = frame_.tool;
    if (chosen) window_open_ = true;
    if (!window_open_) return;
    ui::dockable_next_window();
    ImGui::SetNextWindowSize({380.0f, 620.0f}, ImGuiCond_FirstUseEver);
    if (chosen) ImGui::SetNextWindowFocus();
    const std::string title = std::string(tr("Track laying")) + "###editor_track";
    if (!ImGui::Begin(title.c_str(), &window_open_)) {
        ImGui::End();
        return;
    }
    if (!frame_.world || !frame_.world->active()) {
        ui::wrapped_hint(tr("Track is laid on the open project's built route (the Edit tab)."));
        ImGui::End();
        return;
    }
    if (!tool_on) ui::wrapped_hint(tr("Choose the Track laying tool (Y) to lay track in the picture."));
    // What is laid first, then what it is laid with, what is set once folded.
    bool first = true;
    const bool aid = aid_on_;
    for (const auto& [label, which] : {std::pair{tr("Pieces"), TrackMode::piece}, std::pair{tr("Drawing"), TrackMode::alignment},
                                       std::pair{tr("Formulas"), TrackMode::formula}}) {
        if (!first) ui::same_line_for(label);
        first = false;
        if (look::button(look::Icon::none, label, {.selected = mode == which && !aid})) {
            mode = which;
            cancel_drawing();
            if (put_aid_down) put_aid_down();
        }
    }
    aid_on_ = more_ui && more_ui();
    if (aid_on_) {
        ImGui::End();
        return;
    }
    ui::wrapped_checkbox(magnet.on ? tr("Magnet: on (Ctrl held turns it off)") : tr("Magnet: off"), &magnet.on);
    ImGui::Separator();
    if (mode == TrackMode::piece) library_ui();
    else if (mode == TrackMode::formula) formula_ui();
    else drawing_ui();
    if (parts_ui) parts_ui();
    bundle_ui();
    if (!preview_line_.empty()) {
        ImGui::Separator();
        ui::wrapped_text(preview_line_.c_str());
    }
    if (!last_result_.empty()) ui::wrapped_hint(last_result_.c_str());
    ImGui::Separator();
    if (mode == TrackMode::piece) turnout_ui();
    if (ground_ui) ground_ui();
    more_settings_ui();
    ImGui::Separator();
    if (ImGui::Button(tr("Problems: the track checked"))) problems_.open_window();
    ui::same_line_for(tr("Track map"));
    if (ImGui::Button(tr("Track map"))) map_window_.open_window();
    ImGui::End();
}

// MCP

void TrackTools::add_tools(mcp::Endpoint& endpoint) {
    problems_.add_tools(endpoint);
    map_window_.add_tools(endpoint);
    using mcp::object_schema;
    using mcp::typed_schema;
    const auto off = [this]() -> std::optional<mcp::ToolResult> {
        if (!frame_.world || !frame_.world->active()) return mcp::text_result("the live world is off: open the project whose built route the game shows", true);
        if (frame_.world->stepping()) return mcp::text_result("a gesture is under way in the editor: try again", true);
        return std::nullopt;
    };
    const auto place_from = [this](const json5::Value* value) -> std::optional<glm::dvec3> {
        if (!value || !value->is_object()) return std::nullopt;
        for (const char* needed : {"tile_x", "tile_z", "x", "z"})
            if (const auto* v = value->find(needed); !v || !v->is_number()) return std::nullopt;
        formats::RoutePosition place{static_cast<std::int32_t>(number_of(value->find("tile_x"), 0)),
                                     static_cast<std::int32_t>(number_of(value->find("tile_z"), 0)), number_of(value->find("x"), 0), 0.0,
                                     number_of(value->find("z"), 0)};
        if (const auto* y = value->find("y"); y && y->is_number()) place.y = y->number;
        else if (frame_.bridge && frame_.bridge->ground_at)
            if (const auto hit = frame_.bridge->ground_at(place)) place.y = hit->place.y;
        return route_metres(place);
    };
    // A connector named by its object's id and its number: free, as a target.
    const auto target_from = [this](const json5::Value* value, std::string& error) -> std::optional<track::MagnetTarget> {
        if (!value || !value->is_object()) return std::nullopt;
        const auto id = static_cast<scene::ObjectId>(number_of(value->find("id"), 0));
        const auto index = static_cast<std::uint32_t>(number_of(value->find("index"), 0));
        for (const auto& c : connectors())
            if (c.object == id && c.index == index) {
                if (c.joint.joined()) error = "that connector is joined already";
                return track::MagnetTarget{c.connector, c.object, c.index};
            }
        error = "no such connector in the track scene";
        return std::nullopt;
    };
    const auto connector_value = [](const track::NetworkConnector& c) {
        auto value = place_value(c.connector.position);
        mcp::set_member(value, "object", track_key_value(c.object));
        mcp::set_member(value, "index", mcp::number_value(c.index));
        mcp::set_member(value, "heading", mcp::number_value(c.connector.heading / degrees));
        mcp::set_member(value, "grade", mcp::number_value(c.connector.grade));
        mcp::set_member(value, "joined", mcp::boolean_value(c.joint.joined()));
        return value;
    };
    const auto place_schema = typed_schema("object", "A route place {tile_x, tile_z, x, z, y}: x metres east and z north of the tile's centre; "
                                                     "y left out: the ground's height there.");
    const auto connector_schema = typed_schema("object", "A connector of the track scene: {id, index} (track_connectors lists them).");

    add_turnout_tools(endpoint);

    endpoint.add_tool({
        .name = "track_library",
        .title = "The track's pieces",
        .description = "The pieces track_lay_piece lays (docs/editor.md stage 4, part 7): the project's own pieces first "
                       "(.trackpiece.json5 files in Content: piece, its file; name; own: true; file, its model, may be empty: drawn as "
                       "its paths), then the route's tsection.dat TrackShapes (shape, its number; file, its model), each with its "
                       "connectors and paths; by_hand: true, a turnout thrown by hand (in a scenario and on a server only these are "
                       "thrown on foot; any laid turnout is made one by its TrackPiece's by_hand, object_set); errors: own pieces' "
                       "files not read. filter: part of the name; offset, limit (up to "
                       "500); reload: the own pieces read again; save_shape: a shape saved as an own piece's file in Content/Track "
                       "(its path answered as saved).",
        .input_schema = object_schema({{"filter", typed_schema("string", "Part of the name (the model's file, an own piece's name and file).")},
                                       {"reload", typed_schema("boolean", "Read the own pieces' files again.")},
                                       {"save_shape", typed_schema("integer", "A TrackShape saved as an own piece's file.")},
                                       {"offset", typed_schema("integer", "The first (0 default).")},
                                       {"limit", typed_schema("integer", "How many (1..500, default 50).")}}),
        .call =
            [this](const json5::Value& args, const mcp::Reply& reply) {
                if (const auto* again = args.find("reload"); again && again->is_boolean() && again->boolean) reload_library();
                std::string saved;
                if (const auto* save = args.find("save_shape"); save && save->is_number()) {
                    std::string error;
                    if (!save_as_own_piece(static_cast<std::uint32_t>(save->number), error, &saved))
                        return reply(mcp::text_result("save_shape: " + error, true));
                }
                const auto wanted = lower(string_of(args.find("filter")));
                const auto offset = static_cast<std::size_t>(std::clamp(number_of(args.find("offset"), 0.0), 0.0, 1e9));
                const auto limit = static_cast<std::size_t>(std::clamp(number_of(args.find("limit"), 50.0), 1.0, 500.0));
                std::vector<json5::Value> list;
                std::size_t matched = 0;
                for (const auto& entry : library()) {
                    if (!wanted.empty() && lower(entry.name).find(wanted) == std::string::npos) continue;
                    if (matched++ < offset || list.size() >= limit) continue;
                    std::vector<json5::Value> connectors;
                    for (const auto& c : entry.piece->connectors)
                        connectors.push_back(mcp::object_value({{"x", mcp::number_value(c.position.x)},
                                                                {"z", mcp::number_value(c.position.z)},
                                                                {"heading", mcp::number_value(c.heading)}}));
                    std::vector<std::pair<std::string, json5::Value>> members;
                    if (entry.own()) {
                        members.emplace_back("piece", mcp::string_value(entry.path));
                        members.emplace_back("name", mcp::string_value(entry.piece->name));
                        members.emplace_back("own", mcp::boolean_value(true));
                    } else {
                        members.emplace_back("shape", mcp::number_value(entry.shape));
                    }
                    members.emplace_back("file", mcp::string_value(entry.file));
                    members.emplace_back("paths", mcp::number_value(static_cast<double>(entry.piece->paths.size())));
                    if (entry.piece->main_route) members.emplace_back("main_route", mcp::number_value(*entry.piece->main_route));
                    if (entry.piece->by_hand) members.emplace_back("by_hand", mcp::boolean_value(true));
                    members.emplace_back("connectors", mcp::array_value(std::move(connectors)));
                    list.push_back(mcp::object_value(std::move(members)));
                }
                std::vector<json5::Value> errors;
                for (const auto& e : library_errors_) errors.push_back(mcp::string_value(e));
                std::vector<std::pair<std::string, json5::Value>> out{{"matched", mcp::number_value(static_cast<double>(matched))},
                                                                      {"pieces", mcp::array_value(std::move(list))},
                                                                      {"errors", mcp::array_value(std::move(errors))}};
                if (!saved.empty()) out.emplace_back("saved", mcp::string_value(saved));
                reply(mcp::text_result(json5::write(mcp::object_value(std::move(out)), {.strict = true})));
            },
    });

    endpoint.add_tool({
        .name = "track_connectors",
        .title = "The track's connectors near a place",
        .description = "The track scene's connectors within radius metres (default 50) of a route place, nearest first: each one's "
                       "object ({track: true, id}), number (index), place, heading (degrees from north to east, out of its track), "
                       "grade (rise per metre going out) and whether it is joined. free: only the free ones (default true).",
        .input_schema = object_schema({{"at", place_schema},
                                       {"radius", typed_schema("number", "Metres (default 50).")},
                                       {"free", typed_schema("boolean", "Only the free ones (default true).")},
                                       {"limit", typed_schema("integer", "How many (1..500, default 50).")}},
                                      {"at"}),
        .call =
            [this, off, place_from, connector_value](const json5::Value& args, const mcp::Reply& reply) {
                if (!frame_.world || !frame_.world->active()) return reply(mcp::text_result("the live world is off", true));
                const auto at = place_from(args.find("at"));
                if (!at) return reply(mcp::text_result("at: {tile_x, tile_z, x, z} is needed", true));
                const double radius = std::clamp(number_of(args.find("radius"), 50.0), 0.1, 100000.0);
                const bool only_free = bool_of(args.find("free"), true);
                const auto limit = static_cast<std::size_t>(std::clamp(number_of(args.find("limit"), 50.0), 1.0, 500.0));
                std::vector<std::pair<double, const track::NetworkConnector*>> near;
                for (const auto& c : connectors()) {
                    if (only_free && c.joint.joined()) continue;
                    const double d = glm::length(glm::dvec2(c.connector.position.x - at->x, c.connector.position.z - at->z));
                    if (d <= radius) near.emplace_back(d, &c);
                }
                std::sort(near.begin(), near.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
                std::vector<json5::Value> list;
                for (const auto& [d, c] : near) {
                    if (list.size() >= limit) break;
                    auto value = connector_value(*c);
                    mcp::set_member(value, "distance", mcp::number_value(d));
                    list.push_back(std::move(value));
                }
                reply(mcp::text_result(json5::write(mcp::array_value(std::move(list)), {.strict = true})));
            },
    });

    endpoint.add_tool({
        .name = "track_lay_piece",
        .title = "Lay a piece of track",
        .description = "Lays a library piece (track_library's shape, or an own piece's file: piece) in the track scene, one step of "
                       "the undo (\"MCP: ...\"): on a "
                       "connector (its own connector own, default 0, landing on it exactly, facing it, on its grade), or at a route "
                       "place with heading degrees, the magnet landing it on a free end near (magnet: false turns it off). Its "
                       "connectors meeting free ones are joined. Answers its object, joints made and connectors.",
        .input_schema = object_schema({{"shape", typed_schema("integer", "The TrackShape's number.")},
                                       {"piece", typed_schema("string", "An own piece's file in Content (instead of shape).")},
                                       {"mirrored", typed_schema("boolean", "Laid as its mirror image (a left turnout of a right one; default false).")},
                                       {"connector", connector_schema},
                                       {"own", typed_schema("integer", "The piece's connector that lands on it (default 0).")},
                                       {"at", place_schema},
                                       {"heading", typed_schema("number", "Degrees from north to east (with at).")},
                                       {"magnet", typed_schema("boolean", "With at: the magnet (default true).")}}),
        .changes = true,
        .call =
            [this, off, place_from, target_from, connector_value](const json5::Value& args, const mcp::Reply& reply) {
                if (auto refused = off()) return reply(std::move(*refused));
                const auto own_file = string_of(args.find("piece"));
                const auto* entry = !own_file.empty() ? own_piece(own_file) : library_piece(static_cast<std::uint32_t>(number_of(args.find("shape"), -1.0)));
                if (!entry || (own_file.empty() && entry->own()))
                    return reply(mcp::text_result(own_file.empty() ? "shape: not a piece of the library (track_library)" : "piece: not an own piece (track_library)",
                                                  true));
                const bool mirrored = bool_of(args.find("mirrored"), false);
                const auto definition = laid_piece(*entry, mirrored);
                if (!definition) return reply(mcp::text_result("the piece's mirror image was not made", true));
                track::PiecePlacement placement;
                bool landed = false, turned_round = false;
                if (const auto* c = args.find("connector")) {
                    std::string error;
                    const auto target = target_from(c, error);
                    if (!target || !error.empty()) return reply(mcp::text_result(error, true));
                    const auto own = static_cast<std::uint32_t>(number_of(args.find("own"), 0.0));
                    if (own >= definition->connectors.size()) return reply(mcp::text_result("own: the piece has no such connector", true));
                    placement = track::piece_on_connector(*definition, own, target->connector);
                    landed = true;
                } else {
                    const auto at = place_from(args.find("at"));
                    if (!at) return reply(mcp::text_result("connector or at is needed", true));
                    placement = track::piece_at(*at, number_of(args.find("heading"), 0.0) * degrees);
                    auto settings = magnet;
                    settings.on = bool_of(args.find("magnet"), true);
                    const auto targets = free_targets();
                    if (const auto snap = track::snap_piece(*definition, placement, targets, settings, 0.0)) {
                        placement = snap->placement;
                        landed = true;
                        turned_round = snap->turned_round;
                    }
                }
                frame_.world->set_step_prefix("MCP: ");
                const auto laid = lay_piece(*entry, placement, tr("Lay a piece of track"), mirrored);
                frame_.world->set_step_prefix({});
                if (!laid.error.empty()) return reply(mcp::text_result(laid.error, true));
                std::vector<json5::Value> list;
                for (const auto& c : connectors())
                    if (c.object == laid.object->id) list.push_back(connector_value(c));
                reply(mcp::text_result(json5::write(mcp::object_value({{"object", track_key_value(laid.object->id)},
                                                                       {"landed", mcp::boolean_value(landed)},
                                                                       {"turned_round", mcp::boolean_value(turned_round)},
                                                                       {"joints", mcp::number_value(static_cast<double>(laid.joints))},
                                                                       {"connectors", mcp::array_value(std::move(list))}}),
                                                    {.strict = true})));
            },
    });

    endpoint.add_tool({
        .name = "track_draw",
        .title = "Draw track",
        .description = "Draws an alignment (free track) through route places, one step of the undo (\"MCP: ...\"): from a connector "
                       "(from: along it, the first place put on its line) and/or into one (to), each place a corner of the given "
                       "radius (less where its legs are short), transitions of that length. Heights: the ends' (connectors' or the "
                       "places'), their grades kept near them; between them (profile: ground) along the ground, no steeper than max_grade "
                       "where the ends let it, or (straight) straight. Answers its object, length, joints made, what is wrong with it and, "
                       "along the ground, its steepest grade (steepest, per mille), cut_m, fill_m (its deepest cutting, highest embankment) "
                       "and over_limit (the ends' heights need a steeper grade than max_grade).",
        .input_schema = object_schema({{"points", typed_schema("array", "Route places [{tile_x, tile_z, x, z, y}].")},
                                       {"from", connector_schema},
                                       {"to", connector_schema},
                                       {"radius", typed_schema("number", "Curves' radius, m (default: the window's).")},
                                       {"transition", typed_schema("number", "Transition curves, m (default: the window's).")},
                                       {"profile", typed_schema("string", "\"ground\" or \"straight\" (default: the window's, ground).")},
                                       {"max_grade", typed_schema("number", "Along the ground: the steepest grade, per mille (default: the window's, 10).")}}),
        .changes = true,
        .call =
            [this, off, place_from, target_from, connector_value](const json5::Value& args, const mcp::Reply& reply) {
                if (auto refused = off()) return reply(std::move(*refused));
                std::vector<glm::dvec3> points;
                if (const auto* list = args.find("points"); list && list->is_array())
                    for (const auto& item : list->items) {
                        const auto p = place_from(&item);
                        if (!p) return reply(mcp::text_result("points: each {tile_x, tile_z, x, z}", true));
                        points.push_back(*p);
                    }
                std::optional<track::MagnetTarget> from, to;
                for (const auto& [name, end] : {std::pair{"from", &from}, std::pair{"to", &to}}) {
                    const auto* value = args.find(name);
                    if (!value) continue;
                    std::string error;
                    *end = target_from(value, error);
                    if (!*end || !error.empty()) return reply(mcp::text_result(std::string(name) + ": " + error, true));
                }
                const auto profile = string_of(args.find("profile"));
                if (!profile.empty() && profile != "ground" && profile != "straight")
                    return reply(mcp::text_result("profile: ground or straight", true));
                const auto saved = drawing;
                const bool saved_along = along_ground;
                drawing.radius = std::clamp(number_of(args.find("radius"), drawing.radius), 1.0, 100000.0);
                drawing.transition = std::clamp(number_of(args.find("transition"), drawing.transition), 0.0, 1000.0);
                drawing.max_grade = std::clamp(number_of(args.find("max_grade"), drawing.max_grade * 1000.0), 0.0, 100.0) / 1000.0;
                if (!profile.empty()) along_ground = profile == "ground";
                frame_.world->set_step_prefix("MCP: ");
                const auto laid = draw_alignment(from, points, to, tr("Draw track"));
                frame_.world->set_step_prefix({});
                drawing = saved;
                along_ground = saved_along;
                if (!laid.error.empty()) return reply(mcp::text_result(laid.error, true));
                double length = 0.0;
                if (const auto* object = frame_.world->find(*laid.object))
                    if (const auto* alignment = object->get<track::TrackAlignment>()) length = track::AlignmentShape(*alignment).plan.length;
                std::vector<json5::Value> list;
                for (const auto& c : connectors())
                    if (c.object == laid.object->id) list.push_back(connector_value(c));
                auto told = mcp::object_value({{"object", track_key_value(laid.object->id)},
                                               {"length", mcp::number_value(length)},
                                               {"joints", mcp::number_value(static_cast<double>(laid.joints))},
                                               {"issues", issues_value(laid.issues)},
                                               {"connectors", mcp::array_value(std::move(list))}});
                if (const auto& g = laid.along_ground) {
                    mcp::set_member(told, "steepest", mcp::number_value(g->steepest * 1000.0));
                    mcp::set_member(told, "cut_m", mcp::number_value((std::max)(g->cut, 0.0)));
                    mcp::set_member(told, "fill_m", mcp::number_value((std::max)(g->fill, 0.0)));
                    mcp::set_member(told, "over_limit", mcp::boolean_value(g->over_limit));
                }
                reply(mcp::text_result(json5::write(told, {.strict = true})));
            },
    });

    // A formula's fields from the call: a preset filled in first, then the
    // fields given over it (the window's formulas where neither says).
    const auto formula_from = [this](const json5::Value& args, track::FormulaText text, std::string& error) {
        if (const auto* p = args.find("preset"); p && p->is_object()) {
            const auto choice = track::formula_preset_of(string_of(p->find("name")));
            if (!choice) {
                error = "preset.name: one of straight, arc, clothoid, bloss, sine, whole_curve, cant_linear, cant_s";
                return text;
            }
            track::PresetSettings settings = preset;
            settings.radius = number_of(p->find("radius"), settings.radius);
            settings.transition = number_of(p->find("transition"), settings.transition);
            settings.cant = number_of(p->find("cant"), settings.cant);
            settings.length = number_of(p->find("length"), settings.length);
            settings.left = bool_of(p->find("left"), settings.left);
            track::apply_preset(text, *choice, settings);
        }
        text.length = number_of(args.find("length"), text.length);
        text.by_radius = bool_of(args.find("by_radius"), text.by_radius);
        text.curvature = string_of(args.find("curvature"), text.curvature);
        text.cant = string_of(args.find("cant"), text.cant);
        text.grade = string_of(args.find("grade"), text.grade);
        text.grade_start = number_of(args.find("grade_start"), text.grade_start);
        text.grade_end = number_of(args.find("grade_end"), text.grade_end);
        return text;
    };
    const auto formula_value = [this](const scene::ObjectId id) {
        auto value = mcp::object_value({{"object", track_key_value(id)}});
        const auto* object = frame_.world->find({SceneKey::track_scene(), id});
        const auto* formula = object ? object->get<track::TrackFormula>() : nullptr;
        if (formula) {
            const auto shape = track::formula_shape(*formula);
            mcp::set_member(value, "length", mcp::number_value(shape->length()));
            mcp::set_member(value, "turn", mcp::number_value(shape->end().heading / degrees));
            mcp::set_member(value, "steps", mcp::number_value(static_cast<double>(shape->steps())));
            mcp::set_member(value, "curvature", mcp::string_value(formula->curvature));
            mcp::set_member(value, "cant", mcp::string_value(formula->cant));
            mcp::set_member(value, "grade", mcp::string_value(formula->grade));
            mcp::set_member(value, "grade_start", mcp::number_value(formula->grade_start));
            mcp::set_member(value, "grade_end", mcp::number_value(formula->grade_end));
        }
        return value;
    };
    const auto formula_schema = [&](std::vector<std::pair<std::string, json5::Value>> extra) {
        extra.push_back({"length", typed_schema("number", "L, metres.")});
        extra.push_back({"by_radius", typed_schema("boolean", "curvature is the radius R(s), m (0: straight).")});
        extra.push_back({"curvature", typed_schema("string", "k(s), 1/m, left positive (or R(s) with by_radius): a Luau expression of s and L with math.")});
        extra.push_back({"cant", typed_schema("string", "h(s), mm, the outer rail's.")});
        extra.push_back({"grade", typed_schema("string", "i(s), per mille; empty: from grade_start to grade_end (the neighbours' when joined).")});
        extra.push_back({"grade_start", typed_schema("number", "Per mille.")});
        extra.push_back({"grade_end", typed_schema("number", "Per mille.")});
        extra.push_back({"preset", typed_schema("object", "Filled in first: {name: straight|arc|clothoid|bloss|sine|whole_curve|cant_linear|cant_s, "
                                                          "radius, transition, cant, length, left}.")});
        return object_schema(std::move(extra));
    };

    endpoint.add_tool({
        .name = "track_formula",
        .title = "Lay or edit a stretch by formulas",
        .description = "The section generator (docs/editor.md stage 4): a stretch whose curvature k(s) (1/m, left positive) or radius "
                       "R(s), cant h(s) (mm) and grade i(s) (per mille) are one-line Luau expressions of s (0..L) and L with math. "
                       "Without object: laid, one step of the undo (\"MCP: ...\"), from a connector (along it) or at a route place "
                       "with heading degrees; its end joined to a free end it meets. With object ({id}): that stretch's formulas set "
                       "(the fields not given kept). A mistake changes nothing: the mistakes are answered with their field, column "
                       "(in the formula) and s.",
        .input_schema = formula_schema({{"object", typed_schema("object", "A stretch by formulas of the track scene: {id}.")},
                                        {"connector", connector_schema},
                                        {"at", place_schema},
                                        {"heading", typed_schema("number", "Degrees from north to east (with at).")}}),
        .changes = true,
        .call =
            [this, off, place_from, target_from, connector_value, formula_from, formula_value](const json5::Value& args,
                                                                                                const mcp::Reply& reply) {
                if (auto refused = off()) return reply(std::move(*refused));
                std::string error;
                if (const auto* o = args.find("object"); o && o->is_object()) {
                    const ObjectKey key{SceneKey::track_scene(), static_cast<scene::ObjectId>(number_of(o->find("id"), 0))};
                    const auto* object = frame_.world->find(key);
                    const auto* component = object ? object->get<track::TrackFormula>() : nullptr;
                    if (!component) return reply(mcp::text_result("object: not a stretch by formulas of the track scene", true));
                    const auto text = formula_from(args, track::formula_text(*component), error);
                    if (!error.empty()) return reply(mcp::text_result(error, true));
                    frame_.world->set_step_prefix("MCP: ");
                    const auto errors = edit_formula(key, text, tr("Edit a stretch by formulas"));
                    frame_.world->set_step_prefix({});
                    auto value = formula_value(key.id);
                    mcp::set_member(value, "changed", mcp::boolean_value(errors.empty()));
                    mcp::set_member(value, "errors", formula_errors_value(errors));
                    return reply(mcp::text_result(json5::write(value, {.strict = true}), !errors.empty()));
                }
                const auto text = formula_from(args, formula, error);
                if (!error.empty()) return reply(mcp::text_result(error, true));
                std::optional<track::MagnetTarget> from;
                glm::dvec3 at{0.0};
                if (const auto* c = args.find("connector")) {
                    from = target_from(c, error);
                    if (!from || !error.empty()) return reply(mcp::text_result("connector: " + error, true));
                } else {
                    const auto place = place_from(args.find("at"));
                    if (!place) return reply(mcp::text_result("connector or at is needed", true));
                    at = *place;
                }
                frame_.world->set_step_prefix("MCP: ");
                const auto laid = lay_formula(text, from, at, number_of(args.find("heading"), 0.0) * degrees, tr("Lay a stretch by formulas"));
                frame_.world->set_step_prefix({});
                if (!laid.error.empty()) {
                    auto value = mcp::object_value({{"error", mcp::string_value(laid.error)}, {"errors", formula_errors_value(laid.formula_errors)}});
                    return reply(mcp::text_result(json5::write(value, {.strict = true}), true));
                }
                auto value = formula_value(laid.object->id);
                mcp::set_member(value, "joints", mcp::number_value(static_cast<double>(laid.joints)));
                std::vector<json5::Value> list;
                for (const auto& c : connectors())
                    if (c.object == laid.object->id) list.push_back(connector_value(c));
                mcp::set_member(value, "connectors", mcp::array_value(std::move(list)));
                reply(mcp::text_result(json5::write(value, {.strict = true})));
            },
    });

    endpoint.add_tool({
        .name = "track_formula_to_alignment",
        .title = "Turn a stretch by formulas into an alignment",
        .description = "A stretch by formulas whose curvature is straights, arcs and clothoids from straight to arc, its grade straight "
                       "grades and vertical curves, its cant run out along the transitions, becomes an alignment (intersection points), "
                       "its joints kept: one step of the undo. Answers how far the alignment is from the formulas' line (within a "
                       "millimetre, or it is refused with why).",
        .input_schema = object_schema({{"object", typed_schema("object", "A stretch by formulas of the track scene: {id}.")}}, {"object"}),
        .changes = true,
        .call =
            [this, off](const json5::Value& args, const mcp::Reply& reply) {
                if (auto refused = off()) return reply(std::move(*refused));
                const auto* o = args.find("object");
                if (!o || !o->is_object()) return reply(mcp::text_result("object: {id} is needed", true));
                const ObjectKey key{SceneKey::track_scene(), static_cast<scene::ObjectId>(number_of(o->find("id"), 0))};
                double deviation = 0.0;
                frame_.world->set_step_prefix("MCP: ");
                const auto error = formula_into_alignment(key, tr("Turn a stretch by formulas into an alignment"), &deviation);
                frame_.world->set_step_prefix({});
                if (!error.empty())
                    return reply(mcp::text_result(deviation > 0.0 ? error + " (" + std::to_string(deviation * 1000.0) + " mm off)" : error, true));
                reply(mcp::text_result(json5::write(mcp::object_value({{"object", track_key_value(key.id)}, {"deviation", mcp::number_value(deviation)}}),
                                                    {.strict = true})));
            },
    });

    // A line's state: its tracks, crossovers, issues and connectors.
    const auto line_value = [this, connector_value](const ObjectKey& key) {
        auto value = mcp::object_value({{"object", track_key_value(key.id)}});
        const auto* object = frame_.world->find(key);
        const auto* bundle = object ? object->get<track::TrackBundle>() : nullptr;
        const auto shape = object ? track::bundle_shape(*object, piece_source()) : nullptr;
        if (!bundle || !shape) return value;
        mcp::set_member(value, "length", mcp::number_value(shape->length()));
        std::vector<json5::Value> tracks;
        for (std::uint32_t t = 0; t < shape->tracks(); ++t) {
            double total = 0.0;
            std::vector<json5::Value> runs;
            for (const auto& run : shape->runs())
                if (run.track == t) {
                    total += run.length();
                    runs.push_back(mcp::object_value({{"from", mcp::number_value(run.from)}, {"to", mcp::number_value(run.to)},
                                                      {"length", mcp::number_value(run.length())}}));
                }
            const double sharpest = shape->sharpest()[t];
            tracks.push_back(mcp::object_value({{"track", mcp::number_value(t + 1)},
                                                {"length", mcp::number_value(total)},
                                                {"sharpest_radius", std::isfinite(sharpest) ? mcp::number_value(sharpest) : mcp::null_value()},
                                                {"cant", bundle->tracks[t].cant ? mcp::number_value(*bundle->tracks[t].cant) : mcp::null_value()},
                                                {"runs", mcp::array_value(std::move(runs))}}));
        }
        mcp::set_member(value, "tracks", mcp::array_value(std::move(tracks)));
        std::vector<json5::Value> crossings;
        for (const auto& x : shape->crossovers()) {
            std::vector<json5::Value> places;
            for (const auto& piece : x.pieces) places.push_back(place_value(piece.position));
            crossings.push_back(mcp::object_value({{"index", mcp::number_value(static_cast<double>(x.index))},
                                                   {"between", mcp::number_value(x.left + 1)},
                                                   {"kind", mcp::string_value(x.turnout ? "turnouts" : "crossover")},
                                                   {"from", mcp::number_value(x.from)},
                                                   {"to", mcp::number_value(x.to)},
                                                   {"spacing", mcp::number_value(x.spacing)},
                                                   {"link", x.link ? mcp::number_value(shape->links()[*x.link].length()) : mcp::null_value()},
                                                   {"pieces", mcp::array_value(std::move(places))}}));
        }
        mcp::set_member(value, "crossovers", mcp::array_value(std::move(crossings)));
        std::vector<json5::Value> issues;
        for (const auto& issue : shape->issues())
            issues.push_back(mcp::object_value({{"message", mcp::string_value(track::bundle_issue_message(issue))},
                                                {"at", mcp::number_value(issue.at)},
                                                {"track", issue.track ? mcp::number_value(*issue.track + 1) : mcp::null_value()},
                                                {"crossover", issue.crossover ? mcp::number_value(static_cast<double>(*issue.crossover)) : mcp::null_value()}}));
        mcp::set_member(value, "issues", mcp::array_value(std::move(issues)));
        std::vector<json5::Value> ends;
        for (const auto& c : connectors())
            if (c.object == key.id) ends.push_back(connector_value(c));
        mcp::set_member(value, "connectors", mcp::array_value(std::move(ends)));
        return value;
    };

    endpoint.add_tool({
        .name = "track_bundle",
        .title = "Make or change a line of several tracks",
        .description = "A line of 2-4 tracks (docs/editor.md stage 4, part 4) along an alignment or a stretch by formulas, its axis: one "
                       "step of the undo. object {id}: the axis's object (made a line, or its line changed; the fields not given kept). "
                       "tracks: 2-4, numbered from the left along the axis. axis: 1-4 (a track) or \"middle\" (between the outer ones). "
                       "spacing: [{at, gaps: [m between tracks 1-2, 2-3, 3-4], length: m it changes over before at, change: \"arcs\" "
                       "(a reverse S) or \"cosine\"}], the first from the start. cants: per track, mm or null (the axis's). crossovers: "
                       "[{at: its start's chainage, between: the left track (1-3), shape: a tsection.dat TrackShape that is a crossover, "
                       "or a turnout (part 5): two of it and a straight between, a right-hand one from the left track forward to the "
                       "right one, a left-hand one the other way, the gap at least the two turnouts' width}]; "
                       "the gap held at its own there, the two tracks cut by it. A new line with track n as its axis carries the "
                       "axis's joints to track n's ends (the middle as the axis: made free). remove: true takes the line off (its axis "
                       "stays). "
                       "Its tracks' free ends join free connectors they meet. Answers each "
                       "track's length, runs and sharpest radius, the crossovers placed, the issues and the connectors (track n's start "
                       "2n - 2, its end 2n - 1).",
        .input_schema = object_schema({{"object", typed_schema("object", "An alignment or a stretch by formulas of the track scene: {id}.")},
                                       {"tracks", typed_schema("integer", "2-4.")},
                                       {"axis", typed_schema("string", "\"middle\", or a track's number 1-4.")},
                                       {"spacing", typed_schema("array", "[{at, gaps, length, change}] by chainage.")},
                                       {"cants", typed_schema("array", "Per track: mm, or null for the axis's.")},
                                       {"crossovers", typed_schema("array", "[{at, between, shape}].")},
                                       {"remove", typed_schema("boolean", "Take the line off.")}},
                                      {"object"}),
        .changes = true,
        .call =
            [this, off, line_value](const json5::Value& args, const mcp::Reply& reply) {
                if (auto refused = off()) return reply(std::move(*refused));
                const auto* o = args.find("object");
                if (!o || !o->is_object()) return reply(mcp::text_result("object: {id} is needed", true));
                const ObjectKey key{SceneKey::track_scene(), static_cast<scene::ObjectId>(number_of(o->find("id"), 0))};
                const auto* object = frame_.world->find(key);
                if (!object) return reply(mcp::text_result("object: not in the track scene", true));
                if (bool_of(args.find("remove"), false)) {
                    frame_.world->set_step_prefix("MCP: ");
                    const auto error = remove_bundle(key, tr("Take a line of tracks off"));
                    frame_.world->set_step_prefix({});
                    if (!error.empty()) return reply(mcp::text_result(error, true));
                    return reply(mcp::text_result(json5::write(line_value(key), {.strict = true})));
                }
                track::BundleFields fields;
                if (const auto* bundle = object->get<track::TrackBundle>()) {
                    fields = track::bundle_fields(*bundle);
                } else {
                    fields.tracks.resize(2);
                    fields.spacing.push_back({});
                }
                if (const auto* v = args.find("tracks"); v && v->is_number()) {
                    const auto n = static_cast<long long>(v->number);
                    if (n < 2 || n > 4) return reply(mcp::text_result("tracks: 2-4", true));
                    fields.tracks.resize(static_cast<std::size_t>(n));
                }
                if (const auto* v = args.find("axis")) {
                    if (v->is_string() && v->string == "middle") {
                        fields.axis = track::BundleAxis::middle;
                    } else {
                        const auto n = v->is_number() ? static_cast<long long>(v->number)
                                       : v->is_string()  ? std::atoll(v->string.c_str())
                                                         : 0;
                        if (n < 1 || n > static_cast<long long>(fields.tracks.size()))
                            return reply(mcp::text_result("axis: \"middle\" or a track's number", true));
                        fields.axis = static_cast<track::BundleAxis>(n - 1);
                    }
                }
                if (const auto* v = args.find("spacing")) {
                    if (!v->is_array() || v->items.empty()) return reply(mcp::text_result("spacing: a list of points", true));
                    fields.spacing.clear();
                    for (const auto& item : v->items) {
                        track::BundleSpacing p;
                        p.chainage = number_of(item.find("at"), 0.0);
                        if (const auto* gaps = item.find("gaps"); gaps && gaps->is_array()) {
                            double* slot[3] = {&p.gap_1, &p.gap_2, &p.gap_3};
                            for (std::size_t g = 0; g < gaps->items.size() && g < 3; ++g)
                                if (gaps->items[g].is_number()) *slot[g] = gaps->items[g].number;
                        }
                        p.length = number_of(item.find("length"), 0.0);
                        const auto change = string_of(item.find("change"), "arcs");
                        if (change != "arcs" && change != "cosine") return reply(mcp::text_result("spacing: change is arcs or cosine", true));
                        p.change = change == "cosine" ? track::SpacingChange::cosine : track::SpacingChange::arcs;
                        fields.spacing.push_back(p);
                    }
                }
                if (const auto* v = args.find("cants")) {
                    if (!v->is_array()) return reply(mcp::text_result("cants: a list", true));
                    for (std::size_t t = 0; t < fields.tracks.size(); ++t)
                        fields.tracks[t].cant = t < v->items.size() && v->items[t].is_number() ? std::optional<float>(static_cast<float>(v->items[t].number))
                                                                                                 : std::nullopt;
                }
                if (const auto* v = args.find("crossovers")) {
                    if (!v->is_array()) return reply(mcp::text_result("crossovers: a list", true));
                    fields.crossovers.clear();
                    for (const auto& item : v->items) {
                        track::BundleCrossover x;
                        x.chainage = number_of(item.find("at"), 0.0);
                        x.between = static_cast<std::uint32_t>(number_of(item.find("between"), 1.0));
                        x.msts_shape = static_cast<std::uint32_t>(number_of(item.find("shape"), 0.0));
                        fields.crossovers.push_back(x);
                    }
                }
                frame_.world->set_step_prefix("MCP: ");
                const auto error = set_bundle(key, fields, object->get<track::TrackBundle>() ? tr("Edit a line of tracks") : tr("Make a line of tracks"));
                frame_.world->set_step_prefix({});
                if (!error.empty()) return reply(mcp::text_result(error, true));
                reply(mcp::text_result(json5::write(line_value(key), {.strict = true})));
            },
    });

    endpoint.add_tool({
        .name = "track_bundle_split",
        .title = "Split a line of tracks",
        .description = "A line of several tracks becomes separate objects (one step of the undo): each track's run between the line's "
                       "ends and its crossovers an alignment (a chain of arcs within a millimetre of the track, no transitions), each "
                       "crossover its library piece; the joints between them made, the line's ends' joints carried over. Answers the "
                       "new objects and how far the alignments are from the tracks (m).",
        .input_schema = object_schema({{"object", typed_schema("object", "A line of tracks of the track scene: {id}.")}}, {"object"}),
        .changes = true,
        .call =
            [this, off](const json5::Value& args, const mcp::Reply& reply) {
                if (auto refused = off()) return reply(std::move(*refused));
                const auto* o = args.find("object");
                if (!o || !o->is_object()) return reply(mcp::text_result("object: {id} is needed", true));
                const ObjectKey key{SceneKey::track_scene(), static_cast<scene::ObjectId>(number_of(o->find("id"), 0))};
                std::vector<ObjectKey> made;
                double deviation = 0.0;
                frame_.world->set_step_prefix("MCP: ");
                const auto error = split_bundle(key, tr("Split a line of tracks"), &made, &deviation);
                frame_.world->set_step_prefix({});
                if (!error.empty()) return reply(mcp::text_result(error, true));
                std::vector<json5::Value> list;
                for (const auto& k : made) list.push_back(track_key_value(k.id));
                reply(mcp::text_result(json5::write(mcp::object_value({{"objects", mcp::array_value(std::move(list))},
                                                                       {"deviation", mcp::number_value(deviation)}}),
                                                    {.strict = true})));
            },
    });
}

} // namespace openrts::editor

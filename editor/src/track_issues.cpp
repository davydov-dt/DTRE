// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "track_issues.hpp"

#include "track_tools.hpp"

#include <openrts/assets/route_content.hpp>
#include <openrts/core/core.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/scene/scene.hpp>
#include <openrts/ui/game_view.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/text.hpp>

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

#include <glm/geometric.hpp>
#include <glm/mat4x4.hpp>

namespace openrts::editor {

namespace json5 = core::json5;
using ui::tr;
using ui::trf;

namespace {

constexpr double tile_size = formats::route_tile_size;
// The track settled this long after a change before it is checked again.
constexpr auto settle = std::chrono::milliseconds(400);

[[nodiscard]] double number_of(const json5::Value* value, const double otherwise) {
    return value && value->is_number() ? value->number : otherwise;
}

[[nodiscard]] std::string number(const double value, const int decimals) {
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%.*f", decimals, value);
    return buffer;
}

// A template translated with its parts put in ("%s" in order).
[[nodiscard]] std::string filled(const char* format, const std::vector<std::string>& arguments) {
    const std::string_view text = format;
    std::string out;
    std::size_t next = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text.compare(i, 2, "%s") != 0) {
            out += text[i];
            continue;
        }
        if (next < arguments.size()) out += arguments[next++];
        ++i;
    }
    return out;
}

// An issue's text in the interface's language.
[[nodiscard]] std::string issue_text(const track::TrackIssue& issue) {
    // The build's: a track item's kind ("signal") translated too.
    auto arguments = issue.arguments;
    if (issue.kind == track::TrackIssueKind::build && arguments.size() >= 2) arguments[1] = tr(arguments[1].c_str());
    const auto message = filled(tr(issue.message.c_str()), arguments);
    if (issue.where.empty()) return message;
    return filled(tr(issue.where.c_str()), issue.where_arguments) + ": " + message;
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

// The limits' fields: their names (project.json5's, MCP's), labels, units' formats.
struct LimitField {
    const char* key;
    const char* label;
    double project::TrackLimits::*field;
    const char* format;
    const char* hint; // under its field ("" none)
};
constexpr LimitField limit_fields[] = {
    {"min_radius_main", "Least radius of main tracks, m", &project::TrackLimits::min_radius_main, "%.0f",
     "300 m by default (a mountain line); for a high-speed line raise it up to 2000 m."},
    {"min_radius_station", "Least radius of station tracks, m", &project::TrackLimits::min_radius_station, "%.0f",
     "200 m by default: an assumption, change it as the route needs."},
    {"max_grade_main", "Steepest grade of main tracks, per mille", &project::TrackLimits::max_grade_main, "%.1f", ""},
    {"max_grade_station", "Steepest grade of station tracks, per mille", &project::TrackLimits::max_grade_station, "%.1f",
     "1.5 per mille by default; 2.5 in hard conditions (an assumption)."},
    {"max_cant", "Highest cant, mm", &project::TrackLimits::max_cant, "%.0f", ""},
    {"max_cant_ramp", "Steepest run-out of cant, mm per metre", &project::TrackLimits::max_cant_ramp, "%.1f",
     "Usually 1 mm a metre, 3 at most: a steeper run-out is told (an assumption)."},
    {"transition_radius", "A curve under this radius meets a straight through a transition curve, m", &project::TrackLimits::transition_radius,
     "%.0f", ""},
};

} // namespace

track::TrackLimits track_limits_of(const project::TrackLimits& l) {
    return {.min_radius_main = l.min_radius_main,
            .min_radius_station = l.min_radius_station,
            .max_grade_main = l.max_grade_main,
            .max_grade_station = l.max_grade_station,
            .max_cant = l.max_cant,
            .max_cant_ramp = l.max_cant_ramp,
            .transition_radius = l.transition_radius};
}

// Every kind shown but the limits': those the project's tick shows
// (railwaymen found the radius hints needless).
TrackIssues::TrackIssues() {
    shown_.fill(true);
    shown_[static_cast<std::size_t>(track::TrackIssueKind::limits)] = false;
}

bool TrackIssues::kind_shown(const track::TrackIssueKind kind) const {
    if (kind == track::TrackIssueKind::limits && frame_ && frame_->project) return frame_->project->track_limits.listed;
    return shown_[static_cast<std::size_t>(kind)];
}

void TrackIssues::show_kind(const track::TrackIssueKind kind, const bool on) {
    shown_[static_cast<std::size_t>(kind)] = on;
    if (kind != track::TrackIssueKind::limits || !frame_ || !frame_->project) return;
    // Kept in the project (project.json5).
    auto l = limits();
    l.listed = on;
    std::string error;
    limits_error_.clear();
    if (!set_limits(l, error)) limits_error_ = trf("The limits were not written: %s", error.c_str());
}

TrackIssues::~TrackIssues() {
    if (holes_cancel_) holes_cancel_->store(true);
    signals_cancel_.store(true);
    if (signals_job_.valid()) signals_job_.wait();
}

void TrackIssues::update(const TrackFrame& frame, track::PieceSource pieces) {
    frame_ = &frame;
    pieces_ = std::move(pieces);
    // Another project or route: what was found is not its.
    const bool active = frame.world && frame.world->active() && frame.project;
    const std::string key = active ? core::path_text(frame.project->root) + "|"
                                         + (frame.frame && frame.frame->route_content ? frame.frame->route_content->route().str() : std::string())
                                   : std::string();
    if (key != attached_) {
        attached_ = key;
        if (holes_cancel_) holes_cancel_->store(true);
        holes_cancel_.reset();
        holes_job_ = {};
        holes_.clear();
        holes_state_ = HolesState::none;
        result_ = {};
        built_.clear();
        signals_cancel_.store(true);
        if (signals_job_.valid()) signals_job_.wait();
        signals_job_ = {};
        signals_cancel_.store(false);
        signals_.clear();
        signals_begun_ = signals_asked_;
        build_error_.clear();
        build_stats_ = {};
        built_once_ = false;
        checked_ = false;
        chosen_.reset();
        checked_revision_ = ~0ull;
        editing_active_ = false;
    }
    take_holes();
    take_signals(false);
    if (!active) return;
    // The track changed: checked again once it settles (the window open).
    const auto revision = frame.world->track_revision();
    if (revision != seen_revision_) {
        seen_revision_ = revision;
        changed_at_ = std::chrono::steady_clock::now();
    }
    if (!open_ || !auto_check_) return;
    if (holes_state_ == HolesState::none && !holes_cancel_) find_holes();
    const bool stale = !checked_ || revision != checked_revision_ || limits() != checked_limits_;
    if (stale && !frame.world->stepping() && std::chrono::steady_clock::now() - changed_at_ >= settle) check();
}

project::TrackLimits TrackIssues::limits() const {
    return frame_ && frame_->project ? frame_->project->track_limits : project::TrackLimits{};
}

bool TrackIssues::set_limits(const project::TrackLimits& limits, std::string& error) {
    if (!frame_ || !frame_->project) {
        error = "no project open";
        return false;
    }
    if (!frame_->set_track_limits) {
        error = "the limits cannot be written here";
        return false;
    }
    if (!frame_->set_track_limits(limits, error)) return false;
    return true;
}

const track::TrackCheck& TrackIssues::check() {
    const auto* scene = frame_ && frame_->world && frame_->world->active() ? frame_->world->scene(SceneKey::track_scene()) : nullptr;
    const auto started = std::chrono::steady_clock::now();
    if (scene) result_ = track::check_track(*scene, pieces_, track_limits_of(limits()));
    else result_ = {};
    took_ms_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    built_.clear();
    if (scene) check_build();
    ++signals_asked_;
    take_signals(false);
    checked_ = true;
    checked_revision_ = frame_ && frame_->world ? frame_->world->track_revision() : ~0ull;
    checked_limits_ = limits();
    chosen_.reset();
    return result_;
}

void TrackIssues::check_build() {
    built_once_ = true;
    build_error_.clear();
    build_stats_ = {};
    if (!frame_ || !built_cache_) return;
    const auto* built = built_cache_->get(*frame_);
    build_ms_ = built_cache_->took_ms();
    if (!built) {
        build_error_ = built_cache_->error();
        return;
    }
    build_stats_ = built->stats;
    for (const auto& b : built->issues) {
        track::TrackIssue issue;
        issue.kind = track::TrackIssueKind::build;
        issue.message = b.message;
        issue.arguments = b.arguments;
        issue.position = b.position;
        issue.objects = b.objects;
        built_.push_back(std::move(issue));
    }
    // The train paths with no way.
    for (const auto& path : built_cache_->train_paths(*frame_)) {
        if (path.way.ok()) continue;
        const auto& p = *path.way.problem;
        track::TrackIssue issue;
        issue.kind = track::TrackIssueKind::train_path;
        issue.message = p.message;
        issue.arguments = p.arguments;
        issue.where = "Train path \"%s\"";
        issue.where_arguments = {path.name};
        issue.position = p.position;
        issue.objects = p.objects;
        issue.objects.insert(issue.objects.begin(), path.object);
        built_.push_back(std::move(issue));
    }
}

void TrackIssues::check_signals() {
    signals_begun_ = signals_asked_;
    const auto* built = frame_ && built_cache_ ? built_cache_->get(*frame_) : nullptr;
    const auto* scene = built ? frame_->world->scene(SceneKey::track_scene()) : nullptr;
    const auto* inputs = built ? built_cache_->inputs(*frame_) : nullptr;
    if (!scene || !inputs) {
        signals_.clear();
        return;
    }
    signals_job_ = std::async(std::launch::async, [signals = project::scene_signal_units(*scene, *built), inputs = *inputs, built = *built, cancel = &signals_cancel_] {
        std::vector<track::TrackIssue> out;
        for (auto& found : project::check_signal_units(signals, inputs, built, cancel)) {
            track::TrackIssue issue;
            issue.kind = track::TrackIssueKind::signal_values;
            issue.message = std::move(found.message);
            issue.arguments = std::move(found.arguments);
            issue.position = found.position;
            issue.objects = std::move(found.objects);
            out.push_back(std::move(issue));
        }
        return out;
    });
}

void TrackIssues::take_signals(const bool wait) {
    using namespace std::chrono_literals;
    // A later check asked while one ran: that one's result, then its own.
    for (;;) {
        if (signals_job_.valid()) {
            if (!wait && signals_job_.wait_for(0ms) != std::future_status::ready) return;
            signals_ = signals_job_.get();
            chosen_.reset();
        }
        if (signals_begun_ == signals_asked_ || (frame_ && frame_->world && frame_->world->stepping())) return;
        check_signals();
        if (!signals_job_.valid()) return;
    }
}

void TrackIssues::find_holes() {
    if (holes_cancel_) holes_cancel_->store(true);
    holes_cancel_.reset();
    holes_state_ = HolesState::none;
    if (!frame_ || !frame_->bridge || !frame_->bridge->vfs || !frame_->frame || !frame_->frame->route_content) return;
    auto vfs = frame_->bridge->vfs();
    if (!vfs) return;
    holes_cancel_ = std::make_shared<std::atomic<bool>>(false);
    holes_state_ = HolesState::looking;
    holes_job_ = std::async(std::launch::async, [vfs, route = frame_->frame->route_content->route(), cancel = holes_cancel_] {
        return assets::uncovered_holes(vfs, route, cancel.get());
    });
}

void TrackIssues::take_holes() {
    using namespace std::chrono_literals;
    if (!holes_job_.valid() || holes_job_.wait_for(0ms) != std::future_status::ready) return;
    auto found = holes_job_.get();
    holes_.clear();
    for (const auto& h : found) {
        track::TrackIssue issue;
        issue.kind = track::TrackIssueKind::hole;
        if (h.cover.missing.empty()) {
            issue.message = "a terrain hole of %s square metres that no model covers";
            issue.arguments = {number(h.hole.area(), 0)};
        } else {
            std::string names;
            for (const auto& name : h.cover.missing) names += (names.empty() ? "" : ", ") + name;
            issue.message = "a terrain hole of %s square metres: models near it are missing: %s";
            issue.arguments = {number(h.hole.area(), 0), names};
        }
        issue.where = "tile %s %s";
        issue.where_arguments = {std::to_string(h.hole.tile_x), std::to_string(h.hole.tile_z)};
        issue.position = {h.hole.tile_x * tile_size + h.hole.centre_x(), h.height, h.hole.tile_z * tile_size + h.hole.centre_z()};
        holes_.push_back(std::move(issue));
    }
    holes_state_ = HolesState::done;
    chosen_.reset();
}

void TrackIssues::set_trains(std::vector<project::TrainProblem> problems, std::function<void(const project::TrainProblem&)> open) {
    trains_ = std::move(problems);
    open_train_ = std::move(open);
    train_lines_.clear();
    for (const auto& problem : trains_) {
        track::TrackIssue issue;
        issue.kind = track::TrackIssueKind::trains;
        issue.message = "%s"; // in the interface's language already
        issue.arguments = {project::train_problem_text(problem)};
        train_lines_.push_back(std::move(issue));
    }
    chosen_.reset();
}

std::vector<const track::TrackIssue*> TrackIssues::issues() const {
    std::vector<const track::TrackIssue*> out;
    out.reserve(result_.issues.size() + built_.size() + signals_.size() + holes_.size() + train_lines_.size());
    // The trains' few first: the track's can be hundreds.
    for (const auto& issue : train_lines_) out.push_back(&issue);
    for (const auto& issue : result_.issues) out.push_back(&issue);
    for (const auto& issue : built_) out.push_back(&issue);
    for (const auto& issue : signals_) out.push_back(&issue);
    for (const auto& issue : holes_) out.push_back(&issue);
    return out;
}

bool TrackIssues::go_to(const track::TrackIssue& issue) {
    if (issue.kind == track::TrackIssueKind::trains) {
        for (std::size_t i = 0; i < train_lines_.size(); ++i)
            if (&train_lines_[i] == &issue && open_train_) {
                open_train_(trains_[i]);
                return true;
            }
        return false;
    }
    if (!frame_ || !frame_->world || !frame_->world->active()) return false;
    std::vector<ObjectKey> keys;
    for (const auto id : issue.objects)
        if (frame_->world->find({SceneKey::track_scene(), id})) keys.push_back({SceneKey::track_scene(), id});
    if (!keys.empty()) frame_->world->choose(keys);
    if (!frame_->bridge || !frame_->bridge->set_camera) return !keys.empty();
    return camera_over(*frame_, issue.position);
}

bool camera_over(const TrackFrame& frame, const glm::dvec3& place, const double distance) {
    return camera_to(frame.bridge, frame.frame, place, distance).empty();
}

std::string camera_to(const Bridge* bridge, const FrameState* frame, const glm::dvec3& place, const double distance) {
    if (!bridge || !bridge->set_camera) return "no camera here";
    double yaw = 0.0;
    if (frame && frame->edit_camera.valid) {
        const glm::vec3 forward = glm::normalize(glm::vec3{-glm::inverse(frame->edit_camera.view)[2]});
        if (std::hypot(forward.x, forward.z) > 1e-3) yaw = std::atan2(forward.x, forward.z);
    }
    constexpr double pitch = 35.0 * 3.14159265358979323846 / 180.0;
    const glm::dvec3 ahead(std::sin(yaw) * std::cos(pitch), -std::sin(pitch), std::cos(yaw) * std::cos(pitch));
    auto from = place_value(place - ahead * distance);
    from.members.emplace_back("yaw", mcp::number_value(yaw * 180.0 / 3.14159265358979323846));
    from.members.emplace_back("pitch", mcp::number_value(35.0));
    return bridge->set_camera(from);
}

void TrackIssues::limits_ui() {
    if (!ImGui::CollapsingHeader(tr("Limits (under them: a warning)"))) return;
    if (!frame_ || !frame_->project) {
        ui::wrapped_hint(tr("Open a project: the limits are its settings."));
        return;
    }
    ui::wrapped_hint(tr("The project's settings (project.json5). A track is a main or a station one by its \"use\" field (the Inspector)."));
    if (!editing_active_) editing_ = limits();
    bool active = false;
    bool done = false;
    for (const auto& f : limit_fields) {
        ImGui::PushID(f.key);
        ui::wrapped_text(tr(f.label));
        ImGui::SetNextItemWidth(-FLT_MIN);
        double value = editing_.*f.field;
        if (ImGui::InputDouble("##v", &value, 0.0, 0.0, f.format) && value > 0.0) editing_.*f.field = value;
        active = active || ImGui::IsItemActive();
        done = done || ImGui::IsItemDeactivatedAfterEdit();
        if (*f.hint) ui::wrapped_hint(tr(f.hint));
        ImGui::PopID();
    }
    editing_active_ = active;
    if (ImGui::Button(tr("The defaults"))) {
        // The tick showing them stays as it is.
        editing_ = project::TrackLimits{.listed = limits().listed};
        done = true;
    }
    if (done) {
        std::string error;
        limits_error_.clear();
        if (!set_limits(editing_, error)) limits_error_ = trf("The limits were not written: %s", error.c_str());
        editing_active_ = false;
    }
    if (!limits_error_.empty()) ui::wrapped_text(limits_error_.c_str());
}

// Of the track: what the last check found, the limits.
void TrackIssues::track_summary() {
    if (ImGui::Button(tr("Check again"))) {
        check();
        find_holes();
    }
    ui::same_line_for(tr("Check again after each change"));
    ui::wrapped_checkbox(tr("Check again after each change"), &auto_check_);
    if (checked_) {
        std::size_t errors = 0;
        for (const auto& issue : result_.issues) errors += !track::track_issue_warning(issue.kind);
        ui::wrapped_text(trf("%zu track objects checked in %.0f ms: %zu errors, %zu warnings.", result_.objects, took_ms_, errors,
                             result_.issues.size() - errors)
                             .c_str());
    } else {
        ui::wrapped_text(tr("Not checked yet."));
    }
    if (built_once_) {
        if (!build_error_.empty())
            ui::wrapped_text(trf("The track not built: %s", build_error_.c_str()).c_str());
        else
            ui::wrapped_text(trf("Built as the build would in %.0f ms: %zu track nodes (%zu with new numbers), track items: %zu kept, %zu put again, %zu lost.",
                                 build_ms_, build_stats_.vector_nodes + build_stats_.junctions + build_stats_.ends, build_stats_.numbers_new,
                                 build_stats_.items_kept, build_stats_.items_moved, build_stats_.items_lost)
                                 .c_str());
    }
    if (signals_job_.valid()) ui::wrapped_text(tr("Signals' letters: being checked..."));
    switch (holes_state_) {
    case HolesState::none: ui::wrapped_text(tr("Terrain holes: not looked for (the route's files are not here).")); break;
    case HolesState::looking: ui::wrapped_text(tr("Terrain holes: being looked for...")); break;
    case HolesState::done: ui::wrapped_text(trf("Terrain holes no model covers: %zu.", holes_.size()).c_str()); break;
    }
    limits_ui();
}

void TrackIssues::draw_window() {
    if (!open_) return;
    ui::dockable_next_window();
    ImGui::SetNextWindowSize({640.0f, 420.0f}, ImGuiCond_FirstUseEver);
    const std::string title = std::string(tr("Problems")) + "###editor_track_issues";
    if (!ImGui::Begin(title.c_str(), &open_)) {
        ImGui::End();
        return;
    }
    if (frame_ && frame_->world && frame_->world->active()) {
        track_summary();
    } else {
        ui::wrapped_hint(tr("The track is checked on the open project's built route (the Edit tab)."));
        if (train_lines_.empty()) {
            ImGui::End();
            return;
        }
    }

    // The kinds shown, with their counts.
    const auto all = issues();
    std::array<std::size_t, track::track_issue_kind_count> counts{};
    for (const auto* issue : all) ++counts[static_cast<std::size_t>(issue->kind)];
    // Side by side while they fit (the list keeps the height).
    ImGui::SeparatorText(tr("Show"));
    for (std::size_t k = 0; k < track::track_issue_kind_count; ++k) {
        const auto label = trf("%s (%zu)", tr(track::track_issue_kind_name(static_cast<track::TrackIssueKind>(k))), counts[k]);
        if (k > 0)
            ui::same_line_if_fits(ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize(label.c_str()).x);
        ImGui::PushID(static_cast<int>(k));
        const auto kind = static_cast<track::TrackIssueKind>(k);
        bool on = kind_shown(kind);
        if (ui::wrapped_checkbox(label.c_str(), &on)) show_kind(kind, on);
        ImGui::PopID();
    }
    std::vector<std::size_t> rows;
    for (std::size_t i = 0; i < all.size(); ++i)
        if (kind_shown(all[i]->kind)) rows.push_back(i);
    ImGui::SeparatorText(tr("The problems"));
    ui::wrapped_hint(tr("A click on a line shows the place or opens the consist."));
    if (rows.empty()) {
        ui::wrapped_text(all.empty() ? tr("No problems.") : tr("None of the kinds shown."));
        ImGui::End();
        return;
    }
    // One line each, as wide as its text: the table scrolls sideways.
    constexpr ImGuiTableFlags flags = ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV;
    if (ImGui::BeginTable("##problems", 3, flags, {0.0f, -FLT_MIN})) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(tr("Severity"), ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn(tr("Kind"), ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn(tr("Problem"), ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableHeadersRow();
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(rows.size()));
        while (clipper.Step()) {
            for (int r = clipper.DisplayStart; r < clipper.DisplayEnd; ++r) {
                const auto index = rows[static_cast<std::size_t>(r)];
                const auto& issue = *all[index];
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::PushID(static_cast<int>(index));
                const bool chosen = chosen_ == index;
                const bool warning = track::track_issue_warning(issue.kind);
                ImGui::PushStyleColor(ImGuiCol_Text, warning ? ImVec4(1.0f, 0.82f, 0.35f, 1.0f) : ImVec4(1.0f, 0.42f, 0.38f, 1.0f));
                const bool clicked = ImGui::Selectable(warning ? tr("warning") : tr("error"), chosen, ImGuiSelectableFlags_SpanAllColumns);
                ImGui::PopStyleColor();
                if (clicked) {
                    chosen_ = index;
                    go_to(issue);
                }
                ImGui::PopID();
                ImGui::TableSetColumnIndex(1);
                ImGui::TextUnformatted(tr(track::track_issue_kind_name(issue.kind)));
                ImGui::TableSetColumnIndex(2);
                const auto text = issue_text(issue);
                ImGui::TextUnformatted(text.c_str());
            }
        }
        ImGui::EndTable();
    }
    ImGui::End();
}

void TrackIssues::add_tools(mcp::Endpoint& endpoint) {
    using mcp::object_schema;
    using mcp::typed_schema;
    std::vector<std::string> kinds;
    for (std::size_t k = 0; k < track::track_issue_kind_count; ++k) kinds.push_back(track::track_issue_kind_key(static_cast<track::TrackIssueKind>(k)));
    endpoint.add_tool({
        .name = "track_check",
        .title = "Check the track",
        .description = "The Problems list (docs/editor.md stage 4, part 5): the track scene checked now (joints apart or bent, one way or "
                       "to nothing; curvature jumps with no transition curve; cant jumps; radius, grade, cant and its run-out past the "
                       "project's limits; tracks crossing with no diamond; free ends; the objects' own: alignments' plans, formulas' "
                       "mistakes, lines' issues; the converter's notes), the build's notes (the track built as the project's build "
                       "would, part 6: pieces left out, rings, track items put again or lost; build: its numbers or error), the train "
                       "paths with no way (their rails gone, not joined), what the last build says of the project's consists and cars "
                       "(trains: cars that are nowhere) and the terrain's holes no model covers (looked for in the "
                       "background: holes is \"looking\" till they come), the signals' letters and the dispatcher's route points "
                       "(signal_values; in the background too, waited for when the kind is asked). Each with its level: an error (joints, crossings, the "
                       "objects' own, the train paths) or a warning (the rest). kinds: those listed (joint, curvature_jump, cant_jump, limits, "
                       "crossing, free_end, shape, converted, build, hole, train_path, trains, catenary, msts_joint: two converted objects' joints apart within 0.2 m, a "
                       "warning); offset, limit (up to 500, default 50); go_to: an index of the list "
                       "answered, its objects chosen and the camera taken there, or its consist opened; holes_again: the holes looked for again.",
        .input_schema = object_schema({{"kinds", mcp::object_value({{"type", mcp::string_value("array")},
                                                                    {"items", mcp::enum_schema(kinds, "A kind of problem.")},
                                                                    {"description", mcp::string_value("Only these kinds (all by default).")}})},
                                       {"offset", typed_schema("integer", "The first (0 default).")},
                                       {"limit", typed_schema("integer", "How many (1..500, default 50).")},
                                       {"go_to", typed_schema("integer", "An index in the list: its objects chosen, the camera there.")},
                                       {"holes_again", typed_schema("boolean", "Look for the terrain's holes again.")}}),
        .call =
            [this](const json5::Value& args, const mcp::Reply& reply) {
                if (!frame_ || !frame_->world || !frame_->world->active())
                    return reply(mcp::text_result("the live world is off: open the project whose built route the game shows", true));
                if (frame_->world->stepping()) return reply(mcp::text_result("a gesture is under way in the editor: try again", true));
                check();
                if (const auto* again = args.find("holes_again"); (again && again->is_boolean() && again->boolean) || holes_state_ == HolesState::none)
                    find_holes();
                std::array<bool, track::track_issue_kind_count> wanted{};
                const auto* given = args.find("kinds");
                if (given && given->is_array() && !given->items.empty()) {
                    for (const auto& item : given->items)
                        for (std::size_t k = 0; k < wanted.size(); ++k)
                            if (item.is_string() && item.string == track::track_issue_kind_key(static_cast<track::TrackIssueKind>(k))) wanted[k] = true;
                } else {
                    wanted.fill(true);
                }
                // The signals' letters: waited for when asked by their kind.
                if (given && given->is_array() && !given->items.empty() && wanted[static_cast<std::size_t>(track::TrackIssueKind::signal_values)]) finish_signals();
                const auto all = issues();
                std::vector<const track::TrackIssue*> list;
                std::array<std::size_t, track::track_issue_kind_count> counts{};
                for (const auto* issue : all) {
                    ++counts[static_cast<std::size_t>(issue->kind)];
                    if (wanted[static_cast<std::size_t>(issue->kind)]) list.push_back(issue);
                }
                std::string went;
                if (const auto* index = args.find("go_to"); index && index->is_number()) {
                    const auto i = static_cast<std::size_t>(std::max(0.0, index->number));
                    if (i >= list.size()) return reply(mcp::text_result("go_to: past the list's end", true));
                    went = go_to(*list[i]) ? "done" : "no camera here";
                }
                const auto offset = static_cast<std::size_t>(std::clamp(number_of(args.find("offset"), 0.0), 0.0, 1e9));
                const auto limit = static_cast<std::size_t>(std::clamp(number_of(args.find("limit"), 50.0), 1.0, 500.0));
                std::vector<json5::Value> answered;
                for (std::size_t i = offset; i < list.size() && answered.size() < limit; ++i) {
                    const auto& issue = *list[i];
                    std::vector<json5::Value> objects;
                    for (const auto id : issue.objects) objects.push_back(mcp::number_value(static_cast<double>(id)));
                    auto line = mcp::object_value({{"index", mcp::number_value(static_cast<double>(i))},
                                                   {"kind", mcp::string_value(track::track_issue_kind_key(issue.kind))},
                                                   {"level", mcp::string_value(track::track_issue_warning(issue.kind) ? "warning" : "error")},
                                                   {"message", mcp::string_value(track::track_issue_message(issue))}});
                    if (issue.kind != track::TrackIssueKind::trains) { // a consist is nowhere on the track
                        mcp::set_member(line, "objects", mcp::array_value(std::move(objects)));
                        mcp::set_member(line, "place", place_value(issue.position));
                    }
                    answered.push_back(std::move(line));
                }
                std::vector<std::pair<std::string, json5::Value>> count_members;
                for (std::size_t k = 0; k < counts.size(); ++k)
                    count_members.emplace_back(track::track_issue_kind_key(static_cast<track::TrackIssueKind>(k)),
                                               mcp::number_value(static_cast<double>(counts[k])));
                const char* holes = holes_state_ == HolesState::done ? "done" : holes_state_ == HolesState::looking ? "looking" : "none";
                std::vector<std::pair<std::string, json5::Value>> limit_members;
                const auto l = limits();
                for (const auto& f : limit_fields) limit_members.emplace_back(f.key, mcp::number_value(l.*f.field));
                limit_members.emplace_back("listed", mcp::boolean_value(kind_shown(track::TrackIssueKind::limits)));
                std::vector<std::pair<std::string, json5::Value>> out{
                    {"objects", mcp::number_value(static_cast<double>(result_.objects))},
                    {"connectors", mcp::number_value(static_cast<double>(result_.connectors))},
                    {"took_ms", mcp::number_value(took_ms_)},
                    {"counts", mcp::object_value(std::move(count_members))},
                    {"matched", mcp::number_value(static_cast<double>(list.size()))},
                    {"holes", mcp::string_value(holes)},
                    {"signals", mcp::string_value(signals_job_.valid() ? "looking" : "done")},
                    {"limits", mcp::object_value(std::move(limit_members))},
                    {"issues", mcp::array_value(std::move(answered))},
                };
                if (!build_error_.empty()) {
                    out.emplace_back("build", mcp::object_value({{"error", mcp::string_value(build_error_)}}));
                } else if (built_once_) {
                    const auto& b = build_stats_;
                    const auto n = [](const std::size_t v) { return mcp::number_value(static_cast<double>(v)); };
                    out.emplace_back("build", mcp::object_value({{"took_ms", mcp::number_value(build_ms_)},
                                                                 {"vector_nodes", n(b.vector_nodes)},
                                                                 {"junctions", n(b.junctions)},
                                                                 {"ends", n(b.ends)},
                                                                 {"geometry_kept", n(b.geometry_kept)},
                                                                 {"numbers_kept", n(b.numbers_kept)},
                                                                 {"numbers_original", n(b.numbers_original)},
                                                                 {"numbers_new", n(b.numbers_new)},
                                                                 {"items", n(b.items)},
                                                                 {"items_kept", n(b.items_kept)},
                                                                 {"items_moved", n(b.items_moved)},
                                                                 {"items_lost", n(b.items_lost)}}));
                }
                if (!went.empty()) out.emplace_back("went", mcp::string_value(went));
                reply(mcp::text_result(json5::write(mcp::object_value(std::move(out)), {.strict = true})));
            },
    });

    std::vector<std::pair<std::string, json5::Value>> fields;
    for (const auto& f : limit_fields) fields.emplace_back(f.key, typed_schema("number", f.label));
    fields.emplace_back("defaults", typed_schema("boolean", "The defaults first (listed stays)."));
    fields.emplace_back("listed", typed_schema("boolean", "The Problems window lists the issues past the limits (its kind ticked; off by "
                                                          "default, kept in the project)."));
    endpoint.add_tool({
        .name = "track_limits",
        .title = "The track's limits",
        .description = "The project's track limits the checks hold the track to (under them a warning in the Problems list): the ones "
                       "given set (over 0) and project.json5 written; answered all of them. defaults: true sets the defaults first "
                       "(least radius of main tracks 300 m, up to 2000 m for a high-speed line; of station tracks 200 m, an "
                       "assumption; the others a draft).",
        .input_schema = object_schema(fields),
        .changes = true,
        .call =
            [this](const json5::Value& args, const mcp::Reply& reply) {
                if (!frame_ || !frame_->project) return reply(mcp::text_result("no project open", true));
                auto l = limits();
                if (const auto* d = args.find("defaults"); d && d->is_boolean() && d->boolean) l = project::TrackLimits{.listed = l.listed};
                if (const auto* v = args.find("listed")) {
                    if (!v->is_boolean()) return reply(mcp::text_result("listed: true or false", true));
                    l.listed = v->boolean;
                }
                for (const auto& f : limit_fields)
                    if (const auto* v = args.find(f.key)) {
                        if (!v->is_number() || !(v->number > 0.0)) return reply(mcp::text_result(std::string(f.key) + ": a number over 0", true));
                        l.*f.field = v->number;
                    }
                std::string error;
                if (!set_limits(l, error)) return reply(mcp::text_result(error, true));
                std::vector<std::pair<std::string, json5::Value>> members;
                const auto now = limits();
                for (const auto& f : limit_fields) members.emplace_back(f.key, mcp::number_value(now.*f.field));
                members.emplace_back("listed", mcp::boolean_value(now.listed));
                reply(mcp::text_result(json5::write(mcp::object_value(std::move(members)), {.strict = true})));
            },
    });
}

} // namespace openrts::editor

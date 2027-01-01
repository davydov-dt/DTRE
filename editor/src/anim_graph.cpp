// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "anim_graph.hpp"

#include <openrts/anim/clip.hpp>
#include <openrts/anim/crowd.hpp>
#include <openrts/anim/program.hpp>
#include <openrts/anim/schema.hpp>
#include <openrts/assets/model_import.hpp>
#include <openrts/assets/model_loader.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/mcp/endpoint.hpp>
#include <openrts/project/build.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <future>
#include <iterator>

namespace openrts::editor {

namespace json5 = core::json5;
namespace look = ui::look;
namespace colour = ui::look::colour;
namespace fs = std::filesystem;
using ui::tr;
using ui::trf;

namespace {

constexpr float pi = 3.14159265358979f;
constexpr float view_fov = 0.62f;
constexpr float first_yaw = 0.62f, first_pitch = 0.16f;

[[nodiscard]] std::string utf8(const fs::path& path) {
    const auto text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}
[[nodiscard]] fs::path from_utf8(const std::string& text) { return fs::path(std::u8string(text.begin(), text.end())); }

[[nodiscard]] std::optional<std::string> bytes_of(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return std::nullopt;
    return std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

[[nodiscard]] bool may_have_bones(const std::string_view name) {
    const auto kind = assets::model_file(name);
    return kind == assets::ModelFile::gltf || kind == assets::ModelFile::fbx;
}

// A graph's name without its extension, as a person has it.
[[nodiscard]] std::string stem_of(const std::string& name) {
    const auto low = core::fold_case(name);
    return low.ends_with(anim::graph_extension) ? name.substr(0, name.size() - anim::graph_extension.size()) : name;
}

// A model the graph may be shown on.
struct Model {
    enum class From : std::uint8_t { people, project, disk, game } from = From::people;
    std::string id;   // as it is remembered: "people:driver", "Content/Models/man.glb", "E:/man.glb", "MODELS/crane.glb"
    std::string name; // shown
    std::string note;
    fs::path file;    // on the disk
    std::string game; // for the picture: in the game's files (a person's: the bridge's id)
    std::uint32_t colours = 1;
};

struct Loaded {
    std::shared_ptr<const anim::Rig> rig;
    std::string error;
};

[[nodiscard]] Loaded load(const Model& model, const std::shared_ptr<const core::Vfs>& vfs,
                          const std::function<std::shared_ptr<const anim::Rig>(const core::Vfs&, const std::string&, std::string&)>& people) {
    Loaded out;
    try {
        if (model.from == Model::From::people) {
            out.rig = people && vfs ? people(*vfs, model.game, out.error) : nullptr;
        } else if (!model.file.empty()) {
            const auto bytes = bytes_of(model.file);
            if (!bytes) return {nullptr, tr("the file does not open")};
            const auto name = utf8(model.file.filename());
            const auto read = assets::import_model(assets::model_file(name), *bytes, name, [&](const std::string_view beside) { return bytes_of(model.file.parent_path() / from_utf8(std::string(beside))); });
            out = {read.model.rig, read.model.error};
        } else {
            const auto path = core::VirtualPath::parse(model.game);
            if (!vfs || !path) return {nullptr, tr("the file does not open")};
            const auto read = assets::load_msts_shape(*vfs, *path);
            out = {read.model.rig, read.model.error};
        }
    } catch (const std::exception& e) {
        out = {nullptr, e.what()};
    }
    if (!out.rig && out.error.empty()) out.error = tr("the model has no bones");
    return out;
}

// "0.96 s".
[[nodiscard]] std::string seconds_text(const double seconds) {
    char number[32];
    std::snprintf(number, sizeof number, seconds < 9.95 ? "%.2f" : "%.1f", seconds);
    return trf("%s s", number);
}

// A unit may have a percent sign; in a format it is two.
[[nodiscard]] std::string format_with(const char* number, const std::string& unit) {
    std::string out = number;
    if (unit.empty()) return out;
    out += ' ';
    for (const char c : std::string(tr(unit.c_str()))) out += c == '%' ? "%%" : std::string(1, c);
    return out;
}

class Animation final : public GraphCompanion {
public:
    ~Animation() override {
        if (loading_.valid()) loading_.wait();
        close_picture();
    }

    void update(const GraphFrame& frame, const GraphPlace& place, const graph::Document& document, const std::uint64_t revision) override {
        frame_ = frame;
        place_ = place;
        find_model();
        take_loaded();
        if (rig_ && (revision != made_of_ || rig_ != made_with_)) make(document, revision);
        if (!figure_) return;
        float dt = playing_ ? std::clamp(frame.seconds, 0.0f, 0.25f) * speed_ : 0.0f;
        dt += std::exchange(step_, 0.0f);
        const bool still = std::exchange(refresh_, false);
        if (dt > 0.0f || still) {
            if (still) figure_->at_once();
            auto* one = figure_.get();
            anim::update({&one, 1}, dt);
            // The floor goes back under one that walks.
            for (const auto& node : figure_->animator.program().nodes)
                if (node.ground_speed != anim::Program::none) {
                    floor_ = std::fmod(floor_ + figure_->animator.value(figure_->animator.program().parameters[node.ground_speed].name) * dt, 1000.0f);
                    break;
                }
            for (auto& event : figure_->animator.take_events()) {
                heard_.push_back({event.name, 0.0f});
                if (heard_.size() > 4) heard_.erase(heard_.begin());
            }
        }
        for (auto& event : heard_) event.second += frame.seconds;
        std::erase_if(heard_, [](const auto& e) { return e.second > 2.5f; });
        see();
    }

    std::vector<GraphName> names(const std::string_view what) const override {
        std::vector<GraphName> out;
        if (!rig_) return out;
        if (what == "clip")
            for (const auto& clip : rig_->clips) out.push_back({clip->name, seconds_text(clip->duration)});
        else if (what == "bone")
            for (const auto& joint : rig_->joints) out.push_back({joint.name, {}});
        return out;
    }
    std::uint64_t names_version() const override { return version_; }

    std::vector<graph::Message> check(const graph::Document& document) override {
        if (!rig_) return {};
        std::vector<graph::Message> messages;
        (void)anim::make_program(document, rig_, messages);
        return messages;
    }

    look::Icon icon(const graph::NodeKind& kind) const override {
        if (kind.name == "clip") return look::Icon::play;
        if (kind.name == "blend1d") return look::Icon::sliders;
        if (kind.name == "blend2d") return look::Icon::move;
        if (kind.name == "machine") return look::Icon::graph;
        if (kind.name == "random") return look::Icon::refresh;
        return look::Icon::file;
    }

    // A clip's length, its events along it, where it is now.
    void draw_facts(const std::string& path, const graph::Node& node) override {
        const auto name = node.properties.text_or("clip", "");
        if (node.kind != "clip" || name.empty()) return;
        if (!rig_) {
            look::hint(tr("Choose a model to see its clips."));
            return;
        }
        const auto clip = rig_->clip(name);
        if (!clip) return;
        look::section(tr("In the model"), look::Icon::clock);
        std::string words = seconds_text(clip->duration);
        words += std::string(". ") + (clip->loop ? tr("Goes round") : tr("Plays once"));
        if (clip->stride > 0.0f) {
            char metres[32];
            std::snprintf(metres, sizeof metres, "%.2f", static_cast<double>(clip->stride));
            words += ". " + trf("%s m a turn", metres);
        }
        ui::wrapped_text(words.c_str());
        float phase = -1.0f;
        if (const auto now = live_.nodes.find(path); now != live_.nodes.end() && now->second.weight > 0.0f) phase = now->second.phase;
        const float wide = ImGui::GetContentRegionAvail().x, high = look::px(22.0f);
        const auto at = ImGui::GetCursorScreenPos();
        ImGui::Dummy({wide, high});
        auto& list = *ImGui::GetWindowDrawList();
        list.AddRectFilled(at, {at.x + wide, at.y + high}, look::u32(colour::field), look::px(4.0f));
        const float length = (std::max)(clip->duration, 1e-4f);
        if (phase >= 0.0f) list.AddRectFilled(at, {at.x + wide * phase, at.y + high}, look::u32(colour::accent_soft), look::px(4.0f));
        for (const auto& event : clip->events) {
            const float x = at.x + wide * std::clamp(event.time / length, 0.0f, 1.0f);
            list.AddLine({x, at.y + look::px(3.0f)}, {x, at.y + high - look::px(3.0f)}, look::u32(colour::warn), look::px(2.0f));
        }
        if (clip->events.empty()) {
            look::hint(tr("No events."));
            return;
        }
        std::string all;
        for (const auto& event : clip->events) all += (all.empty() ? "" : ", ") + event.name + " " + seconds_text(event.time);
        look::hint(trf("Events: %s", all.c_str()).c_str());
    }

    bool has_preview() const override { return true; }

    void draw_preview(const ImVec2 size) override {
        if (ImGui::BeginChild("##animation_preview", size, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollWithMouse)) {
            model_row();
            // As tall as what is under it leaves (its rows wrap by the width).
            const float room = std::floor(ImGui::GetContentRegionAvail().y - under_);
            picture({ImGui::GetContentRegionAvail().x, (std::max)(room, look::px(80.0f))});
            const float from = ImGui::GetCursorPosY();
            controls();
            under_ = ImGui::GetCursorPosY() - from + ImGui::GetStyle().ItemSpacing.y;
        }
        ImGui::EndChild();
    }

    void draw_parameter(const graph::Parameter& parameter) override {
        ImGui::BeginDisabled(!figure_);
        float value = figure_ ? figure_->animator.value(parameter.name) : static_cast<float>(parameter.otherwise);
        bool set = false;
        switch (parameter.type) {
        case graph::ParameterType::trigger:
            if (ImGui::Button((std::string(value != 0.0f ? tr("Waits for its transition") : tr("Pull the trigger")) + "##value").c_str(), {ImGui::CalcItemWidth(), 0.0f}) && figure_)
                (void)figure_->animator.fire(parameter.name);
            break;
        case graph::ParameterType::boolean: {
            bool on = value != 0.0f;
            if (ImGui::Checkbox((std::string(on ? tr("yes") : tr("no")) + "###value").c_str(), &on)) value = on ? 1.0f : 0.0f, set = true;
            break;
        }
        case graph::ParameterType::integer: {
            int whole = static_cast<int>(std::lround(value));
            const auto format = format_with("%d", parameter.unit);
            const bool limits = parameter.min && parameter.max;
            set = limits ? ImGui::SliderInt("##value", &whole, static_cast<int>(*parameter.min), static_cast<int>(*parameter.max), format.c_str()) : ImGui::DragInt("##value", &whole, 0.05f, 0, 0, format.c_str());
            value = static_cast<float>(whole);
            break;
        }
        case graph::ParameterType::real: {
            const auto format = format_with("%.2f", parameter.unit);
            const bool limits = parameter.min && parameter.max;
            set = limits ? ImGui::SliderFloat("##value", &value, static_cast<float>(*parameter.min), static_cast<float>(*parameter.max), format.c_str())
                         : ImGui::DragFloat("##value", &value, (std::max)(std::abs(value) * 0.01f, 0.01f), 0.0f, 0.0f, format.c_str());
            break;
        }
        }
        if (set && figure_) (void)figure_->animator.set(parameter.name, value);
        ImGui::EndDisabled();
    }

    const GraphLive* live() const override { return figure_ ? &live_ : nullptr; }

    bool may_enter(const graph::Document& document, const std::string_view path) const override {
        const auto slash = path.rfind('/');
        if (!figure_ || slash == std::string_view::npos) return false;
        const auto* outer = graph::find(document, path.substr(0, slash));
        return outer && (outer->kind == "machine" || outer->kind == "random");
    }
    void enter(const std::string_view path) override {
        if (figure_ && figure_->animator.go(path)) refresh_ = true;
    }

    void shown(const bool visible) override {
        if (!visible) close_picture();
    }

    std::string tool(const json5::Value& args, json5::Value& out) override;

private:
    // --- the model
    [[nodiscard]] std::vector<Model> models() const {
        std::vector<Model> out;
        const auto name = place_.name();
        const auto stem = stem_of(name);
        std::error_code ec;
        // Beside the graph, of its name: its own.
        if (!place_.file.empty())
            for (const char* extension : {".glb", ".gltf", ".fbx"}) {
                const auto file = place_.file.parent_path() / from_utf8(stem + extension);
                if (!fs::is_regular_file(file, ec)) continue;
                Model model{.from = Model::From::disk, .id = utf8(file), .name = stem + extension, .note = tr("beside the graph"), .file = file};
                if (!place_.source.empty()) model.id = "Content/" + place_.source.substr(0, place_.source.size() - name.size()) + stem + extension, model.from = Model::From::project;
                out.push_back(std::move(model));
            }
        if (!place_.game.empty() && frame_.vfs)
            for (const char* extension : {".glb", ".gltf", ".fbx"}) {
                const auto path = core::VirtualPath::parse(place_.game.substr(0, place_.game.size() - name.size()) + stem + extension);
                if (!path || !frame_.vfs->exists(*path)) continue;
                const bool same = std::any_of(out.begin(), out.end(), [&](const Model& m) { return m.name == stem + extension; });
                if (same) out.back().game = path->str();
                else out.push_back({.from = Model::From::game, .id = path->str(), .name = stem + extension, .note = tr("beside the graph"), .game = path->str()});
            }
        // The project's other models.
        if (!frame_.content.empty()) {
            std::size_t looked = 0;
            for (auto it = fs::recursive_directory_iterator(frame_.content, fs::directory_options::skip_permission_denied, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
                if (++looked > 20000) break;
                if (!it->is_regular_file(ec) || !may_have_bones(utf8(it->path().filename()))) continue;
                const auto source = utf8(fs::relative(it->path(), frame_.content, ec));
                if (std::any_of(out.begin(), out.end(), [&](const Model& m) { return m.id == "Content/" + source; })) continue;
                out.push_back({.from = Model::From::project, .id = "Content/" + source, .name = source, .note = tr("the project's"), .file = it->path()});
            }
        }
        for (const auto& person : people_)
            out.push_back({.from = Model::From::people, .id = "people:" + person.name, .name = person.name, .note = person.graph == stem ? std::string(tr("its own graph")) : std::string(tr("people")), .game = person.id,
                           .colours = (std::max)(person.colours, 1u)});
        return out;
    }

    [[nodiscard]] fs::path choices_file() const {
        return !frame_.content.empty() ? frame_.content.parent_path() / "Library" / "graph_models.json5" : frame_.settings.empty() ? fs::path() : frame_.settings / "graph_models.json5";
    }
    [[nodiscard]] std::string choice_key() const { return !place_.source.empty() ? "Content/" + place_.source : place_.key(); }

    void find_model() {
        if (asked_people_ && listed_) return;
        if (!asked_people_ && frame_.bridge && frame_.bridge->bones_models) {
            if (!frame_.vfs) return; // the game's files are still read
            if (!people_load_.valid()) people_load_ = std::async(std::launch::async, [vfs = frame_.vfs, people = frame_.bridge->bones_models] { return people(*vfs); });
            if (people_load_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
            people_ = people_load_.get();
        }
        asked_people_ = listed_ = true;
        models_ = models();
        if (!chosen_.id.empty()) return; // chosen meanwhile
        // The one chosen for it the last time, else its own, else the first
        // person whose graph has its name.
        std::string wanted;
        if (const auto file = choices_file(); !file.empty())
            if (const auto bytes = bytes_of(file)) {
                const auto all = json5::parse(*bytes);
                if (const auto* one = all.ok() ? all.value->find(choice_key()) : nullptr) {
                    if (const auto* id = one->find("model"); id && id->is_string()) wanted = id->string;
                    if (const auto* set = one->find("colours"); set && set->is_number()) colours_ = static_cast<std::uint32_t>((std::max)(set->number, 0.0));
                }
            }
        const auto stem = stem_of(place_.name());
        const Model* found = nullptr;
        for (const auto& model : models_)
            if (!wanted.empty() && model.id == wanted) found = &model;
        if (!found && !models_.empty() && models_.front().from != Model::From::people && models_.front().note == tr("beside the graph")) found = &models_.front();
        if (!found)
            for (const auto& person : people_)
                if (person.graph == stem) {
                    for (const auto& model : models_)
                        if (model.from == Model::From::people && model.game == person.id && (!found || model.name == stem)) found = &model;
                }
        if (found) choose(*found, false);
    }

    void choose(const Model& model, const bool remember) {
        chosen_ = model;
        if (remember) colours_ = 0, keep_choice();
        error_.clear();
        wanted_ = true;
        framed_ = false;
    }

    void keep_choice() const {
        const auto file = choices_file();
        if (file.empty()) return;
        json5::Value all = mcp::object_value();
        if (const auto bytes = bytes_of(file))
            if (auto read = json5::parse(*bytes); read.ok() && read.value->is_object()) all = std::move(*read.value);
        mcp::set_member(all, choice_key(), mcp::object_value({{"model", mcp::string_value(chosen_.id)}, {"colours", mcp::number_value(colours_)}}));
        std::error_code ec;
        fs::create_directories(file.parent_path(), ec);
        (void)project::write_file_atomically(file, json5::write(all));
    }

    void take_loaded() {
        if (loading_.valid()) {
            if (loading_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
            auto loaded = loading_.get();
            if (loading_id_ == chosen_.id) {
                error_ = loaded.error;
                if (loaded.rig != rig_) rig_ = std::move(loaded.rig), ++version_;
                if (!rig_) figure_.reset(), live_ = {}, made_with_.reset();
            }
        }
        // The model's file written again (an export): read again.
        if (!wanted_ && !chosen_.file.empty()) {
            const double now = ImGui::GetTime();
            if (now - looked_ > 1.0) {
                looked_ = now;
                std::error_code ec;
                const auto time = fs::last_write_time(chosen_.file, ec);
                if (!ec && time != time_) wanted_ = true;
            }
        }
        if (!wanted_) return;
        wanted_ = false;
        loading_id_ = chosen_.id;
        std::error_code ec;
        if (!chosen_.file.empty()) time_ = fs::last_write_time(chosen_.file, ec);
        loading_ = std::async(std::launch::async, [model = chosen_, vfs = frame_.vfs, people = frame_.bridge ? frame_.bridge->bones_rig : nullptr] { return load(model, vfs, people); });
    }

    void make(const graph::Document& document, const std::uint64_t revision) {
        made_of_ = revision;
        const bool other_rig = made_with_ != rig_;
        made_with_ = rig_;
        std::vector<graph::Message> messages;
        const auto program = anim::make_program(document, rig_, messages);
        // With an error in it what it was before goes on.
        broken_ = !program;
        if (!program) {
            if (other_rig) figure_.reset(), live_ = {};
            return;
        }
        if (!figure_) figure_ = std::make_unique<anim::Figure>(program, 1u);
        else figure_->change(program);
        refresh_ = true;
        if (!framed_) frame_model();
    }

    // The eye put where the whole of it is seen.
    void frame_model() {
        if (!rig_) return;
        framed_ = true;
        std::vector<anim::Matrix34> joints(rig_->joints.size());
        anim::Pose rest;
        anim::rest_pose(*rig_, rest);
        anim::place_joints(*rig_, rest, joints);
        glm::vec3 low{1e9f}, high{-1e9f};
        for (const auto& joint : joints) {
            const auto p = joint.point(glm::vec3{0.0f});
            low = (glm::min)(low, p);
            high = (glm::max)(high, p);
        }
        if (joints.empty() || !(high.x >= low.x)) low = glm::vec3{-1.0f, 0.0f, -1.0f}, high = glm::vec3{1.0f, 2.0f, 1.0f};
        const float size = (std::max)(glm::length(high - low), 0.4f);
        target_ = (low + high) * 0.5f;
        target_.x = std::abs(target_.x) < size * 0.1f ? 0.0f : target_.x;
        target_.y += size * 0.05f; // words stand over the picture
        distance_ = first_distance_ = size * 0.72f / std::tan(view_fov * 0.5f);
        yaw_ = first_yaw;
        pitch_ = first_pitch;
    }

    // --- the picture
    [[nodiscard]] glm::vec3 eye() const {
        // (0: before its face.)
        return target_ + glm::vec3{std::sin(yaw_) * std::cos(pitch_), std::sin(pitch_), std::cos(yaw_) * std::cos(pitch_)} * distance_;
    }

    void model_row() {
        const bool several = chosen_.colours > 1;
        const auto set = several ? trf("Colours %u/%u", colours_ % chosen_.colours + 1, chosen_.colours) : std::string();
        const float beside = several ? look::button_width(look::Icon::none, set.c_str()) + ImGui::GetStyle().ItemInnerSpacing.x : 0.0f;
        const float room = ImGui::GetContentRegionAvail().x;
        const bool fits = room - beside >= look::px(120.0f);
        ImGui::SetNextItemWidth(fits ? room - beside : room);
        if (ImGui::BeginCombo("##model", chosen_.id.empty() ? tr("Choose a model") : chosen_.name.c_str(), ImGuiComboFlags_HeightLarge)) {
            if (ImGui::IsWindowAppearing()) {
                models_ = models();
                search_[0] = '\0';
                ImGui::SetKeyboardFocusHere();
            }
            ImGui::SetNextItemWidth((std::max)(ImGui::GetContentRegionAvail().x, look::px(220.0f)));
            look::search_field("##model_search", tr("Search"), search_, sizeof search_);
            const auto wanted = ui::search_form(search_);
            bool any = false;
            std::optional<Model> taken;
            for (const auto& model : models_) {
                if (!wanted.empty() && ui::search_form(model.name).find(wanted) == std::string::npos) continue;
                any = true;
                ImGui::PushID(model.id.c_str());
                if (ImGui::Selectable(model.name.c_str(), model.id == chosen_.id)) taken = model;
                look::row_note(model.note.c_str());
                ImGui::PopID();
            }
            if (!any) look::hint(tr("Nothing found."));
            if (taken) {
                choose(*taken, true);
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndCombo();
        }
        if (!several) return;
        if (fits) ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
        if (look::button(look::Icon::none, set.c_str())) colours_ = (colours_ + 1) % chosen_.colours, keep_choice();
    }

    void picture(const ImVec2 size) {
        const auto at = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("##view", size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
        auto& io = ImGui::GetIO();
        const bool hovered = ImGui::IsItemHovered(), held = ImGui::IsItemActive();
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
        if (held && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            yaw_ = std::remainder(yaw_ + io.MouseDelta.x * 0.01f, 2.0f * pi);
            pitch_ = std::clamp(pitch_ + io.MouseDelta.y * 0.01f, -0.3f, 1.5f);
        } else if (held) {
            const float metres = 2.0f * distance_ * std::tan(view_fov * 0.5f) / (std::max)(size.y, 1.0f);
            const auto forward = glm::normalize(target_ - eye());
            const auto right = glm::normalize(glm::cross(glm::vec3{0.0f, 1.0f, 0.0f}, forward));
            target_ += (glm::cross(forward, right) * io.MouseDelta.y - right * io.MouseDelta.x) * metres;
        }
        if (hovered && io.MouseWheel != 0.0f) distance_ = std::clamp(distance_ * std::pow(0.88f, io.MouseWheel), first_distance_ * 0.15f, first_distance_ * 8.0f);
        if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) frame_model();
        auto& list = *ImGui::GetWindowDrawList();
        const ImVec2 end{at.x + size.x, at.y + size.y};
        list.AddRectFilled(at, end, look::u32(colour::base), look::px(4.0f));
        list.PushClipRect(at, end, true);
        BonesViewShown shown;
        if (figure_ && frame_.bridge && frame_.bridge->bones_view && !(chosen_.game.empty() && chosen_.file.empty())) {
            asked_picture_ = true;
            const auto background = colour::base;
            shown = frame_.bridge->bones_view({.model = chosen_.game,
                                               .file = chosen_.file,
                                               .version = static_cast<std::uint64_t>(time_.time_since_epoch().count()),
                                               .colours = colours_ % (std::max)(chosen_.colours, 1u),
                                               .bones = figure_->bones(),
                                               .before = figure_->bones_before(),
                                               .stamp = figure_->stamp(),
                                               .width = static_cast<int>(size.x),
                                               .height = static_cast<int>(size.y),
                                               .eye = eye(),
                                               .target = target_,
                                               .fov = view_fov,
                                               .floor_shift = floor_,
                                               .background = {background.x, background.y, background.z}});
        }
        picture_ms_ = shown.draw_ms;
        if (shown.texture) list.AddImageRounded(shown.texture, at, end, {0.0f, 0.0f}, {1.0f, 1.0f}, IM_COL32_WHITE, look::px(4.0f));
        else draw_floor(list, at, size);
        if (figure_ && (bones_ || !shown.texture)) draw_bones(list, at, size);
        // What it is at, over the picture.
        const float line = ImGui::GetTextLineHeightWithSpacing(), pad = look::px(8.0f);
        const auto say = [&](const std::string& text, const float y, const ImVec4& tone, const float alpha = 1.0f) {
            const float wrap = (std::max)(size.x - pad * 2.0f, 1.0f);
            list.AddText(nullptr, 0.0f, {at.x + pad + 1.0f, y + 1.0f}, IM_COL32(0, 0, 0, static_cast<int>(170.0f * alpha)), text.c_str(), nullptr, wrap);
            list.AddText(nullptr, 0.0f, {at.x + pad, y}, look::u32(tone, alpha), text.c_str(), nullptr, wrap);
        };
        if (figure_) {
            const auto state = figure_->animator.state();
            if (!state.empty()) {
                const float share = figure_->animator.share();
                say(share < 1.0f ? trf("Goes to: %s, %d %%", std::string(state).c_str(), static_cast<int>(std::lround(share * 100.0f))) : trf("Now: %s", std::string(state).c_str()), at.y + pad, colour::text);
            }
            float y = end.y - pad - line * static_cast<float>(heard_.size());
            for (const auto& [name, age] : heard_) {
                say(name, y, colour::warn, std::clamp(2.5f - age, 0.0f, 1.0f));
                y += line;
            }
            if (broken_) say(tr("The graph has an error: as it was before it."), at.y + pad + line, colour::bad);
            else if (!shown.error.empty()) say(trf("The model is not drawn: %s", shown.error.c_str()), at.y + pad + line, colour::warn);
            else if (shown.loading) say(tr("Reading the model..."), at.y + pad + line, colour::text_dim);
        }
        list.PopClipRect();
        const auto over = [&](const std::string& text, const ImVec4& tone) {
            const float wrap = (std::max)(size.x - pad * 2.0f, 1.0f);
            const auto wide = ImGui::CalcTextSize(text.c_str(), nullptr, false, wrap);
            list.AddText(nullptr, 0.0f, {at.x + (size.x - wide.x) * 0.5f, at.y + (size.y - wide.y) * 0.5f}, look::u32(tone), text.c_str(), nullptr, wrap);
        };
        if (!error_.empty()) over(error_, colour::warn);
        else if (chosen_.id.empty()) over(tr("Choose a model: the graph plays on it."), colour::text_dim);
        else if (!figure_) over(broken_ ? tr("Set the errors right: then it plays.") : tr("Reading the model..."), colour::text_dim);
    }

    // The model's space on the picture; false: behind the eye.
    struct Lens {
        glm::vec3 eye, right, up, forward;
        ImVec2 centre;
        float scale = 1.0f;
        [[nodiscard]] bool project(const glm::vec3& p, ImVec2& out) const {
            const auto d = p - eye;
            const float z = glm::dot(d, forward);
            if (z < 0.05f) return false;
            out = {centre.x + glm::dot(d, right) / z * scale, centre.y - glm::dot(d, up) / z * scale};
            return true;
        }
    };
    [[nodiscard]] Lens lens(const ImVec2 at, const ImVec2 size) const {
        Lens out;
        out.eye = eye();
        out.forward = glm::normalize(target_ - out.eye);
        out.right = glm::normalize(glm::cross(glm::vec3{0.0f, 1.0f, 0.0f}, out.forward));
        out.up = glm::cross(out.forward, out.right);
        out.centre = {at.x + size.x * 0.5f, at.y + size.y * 0.5f};
        out.scale = size.y * 0.5f / std::tan(view_fov * 0.5f);
        return out;
    }

    void draw_floor(ImDrawList& list, const ImVec2 at, const ImVec2 size) const {
        const auto l = lens(at, size);
        const float reach = (std::max)(std::ceil(distance_ * 0.6f), 2.0f), cell = reach > 12.0f ? 5.0f : reach > 5.0f ? 1.0f : 0.5f;
        const float shift = std::fmod(floor_, cell);
        const auto segment = [&](glm::vec3 a, const glm::vec3 b) {
            constexpr int pieces = 12;
            ImVec2 before{};
            bool had = l.project(a, before);
            const auto step = (b - a) / static_cast<float>(pieces);
            for (int i = 0; i < pieces; ++i) {
                a += step;
                ImVec2 now{};
                const bool has = l.project(a, now);
                const float fade = 1.0f - std::clamp(glm::length(glm::vec2{a.x, a.z}) / reach, 0.0f, 1.0f);
                if (had && has) list.AddLine(before, now, look::u32(colour::rim, fade * 0.8f), look::px(1.0f));
                before = now;
                had = has;
            }
        };
        for (float t = -reach; t <= reach + 0.001f; t += cell) {
            segment({t, 0.0f, -reach}, {t, 0.0f, reach});
            segment({-reach, 0.0f, t - shift}, {reach, 0.0f, t - shift});
        }
    }

    void draw_bones(ImDrawList& list, const ImVec2 at, const ImVec2 size) const {
        const auto l = lens(at, size);
        const auto& joints = figure_->animator.program().rig->joints;
        std::vector<ImVec2> places(joints.size());
        std::vector<bool> seen(joints.size());
        for (std::size_t i = 0; i < joints.size(); ++i) seen[i] = l.project(figure_->joint(joints[i].name).point(glm::vec3{0.0f}), places[i]);
        for (std::size_t i = 0; i < joints.size(); ++i) {
            if (!seen[i]) continue;
            const auto parent = joints[i].parent;
            if (parent >= 0 && seen[static_cast<std::size_t>(parent)]) list.AddLine(places[static_cast<std::size_t>(parent)], places[i], look::u32(colour::accent_text, 0.9f), look::px(2.5f));
            list.AddCircleFilled(places[i], look::px(2.5f), look::u32(colour::text));
        }
    }

    void controls() {
        const look::ButtonLook how{.enabled = figure_ != nullptr};
        if (look::button(playing_ ? look::Icon::pause : look::Icon::play, playing_ ? tr("Pause##graph") : tr("Play##graph"), how)) playing_ = !playing_;
        ui::same_line_if_fits(look::button_width(look::Icon::none, tr("Frame"), how));
        if (look::button(look::Icon::none, tr("Frame"), how)) playing_ = false, step_ = 1.0f / 30.0f;
        ui::same_line_if_fits(look::button_width(look::Icon::refresh, tr("Anew"), how));
        if (look::button(look::Icon::refresh, tr("Anew"), how)) restart();
        look::same_line_for_box(tr("Bones"));
        (void)look::checkbox(tr("Bones"), &bones_);
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::SliderFloat("##speed", &speed_, 0.0f, 2.0f, (std::string(tr("Speed")) + ": \xC3\x97%.2f").c_str());
    }

    // From its beginning, the parameters as they are set.
    void restart() {
        if (!figure_) return;
        const auto before = std::move(figure_);
        figure_ = std::make_unique<anim::Figure>(before->animator.shared_program(), ++seed_);
        for (const auto& p : before->animator.program().parameters)
            if (p.type != graph::ParameterType::trigger) (void)figure_->animator.set(p.name, before->animator.value(p.name));
        refresh_ = true;
        heard_.clear();
    }

    // What of the graph plays, for its canvas.
    void see() {
        live_.nodes.clear();
        live_.links.clear();
        const auto now = figure_->animator.playing();
        const auto& program = figure_->animator.program();
        for (std::size_t i = 0; i < now.size(); ++i) {
            const auto& one = now[i];
            const auto& node = program.nodes[i];
            live_.nodes[node.path] = {.weight = one.weight, .phase = one.phase, .current = one.current && one.weight > 0.0f};
            if (one.link != anim::Program::none && one.weight > 0.0f) live_.links[node.path][one.link] = {.share = one.share};
        }
    }

    void close_picture() {
        if (std::exchange(asked_picture_, false) && frame_.bridge && frame_.bridge->bones_view_close) frame_.bridge->bones_view_close();
    }

    GraphFrame frame_;
    GraphPlace place_;
    std::vector<BonesModel> people_;
    std::future<std::vector<BonesModel>> people_load_;
    std::vector<Model> models_;
    bool asked_people_ = false, listed_ = false;
    Model chosen_;
    std::uint32_t colours_ = 0;
    std::string error_, loading_id_;
    std::future<Loaded> loading_;
    bool wanted_ = false;
    double looked_ = 0.0;
    fs::file_time_type time_{};

    std::shared_ptr<const anim::Rig> rig_, made_with_;
    std::uint64_t made_of_ = 0, version_ = 0;
    std::unique_ptr<anim::Figure> figure_;
    std::uint32_t seed_ = 1;
    bool broken_ = false;
    GraphLive live_;

    bool playing_ = true, refresh_ = false, bones_ = false;
    bool asked_picture_ = false;
    float speed_ = 1.0f, step_ = 0.0f, floor_ = 0.0f, picture_ms_ = 0.0f;
    std::vector<std::pair<std::string, float>> heard_; // the last events, how long ago
    glm::vec3 target_{0.0f, 0.9f, 0.0f};
    float yaw_ = first_yaw, pitch_ = first_pitch, distance_ = 4.0f, first_distance_ = 4.0f;
    bool framed_ = false;
    float under_ = 0.0f; // how tall the rows under the picture are, px
    char search_[96]{};
};

std::string Animation::tool(const json5::Value& args, json5::Value& out) {
    const auto text = [&](const char* name) {
        const auto* v = args.find(name);
        return v && v->is_string() ? v->string : std::string();
    };
    const auto number = [&](const char* name, float& to) {
        if (const auto* v = args.find(name); v && v->is_number()) to = static_cast<float>(v->number);
    };
    if (const auto wanted = core::fold_case(text("model")); !wanted.empty()) {
        models_ = models();
        const auto found = std::find_if(models_.begin(), models_.end(), [&](const Model& m) { return core::fold_case(m.id) == wanted || core::fold_case(m.name) == wanted; });
        if (found == models_.end()) return "no such model: " + text("model");
        choose(Model(*found), true);
    }
    if (const auto* v = args.find("colours"); v && v->is_number() && v->number >= 0.0) colours_ = static_cast<std::uint32_t>(v->number), keep_choice();
    if (const auto* v = args.find("bones"); v && v->is_boolean()) bones_ = v->boolean;
    if (const auto* v = args.find("play"); v && v->is_boolean()) playing_ = v->boolean;
    number("speed", speed_);
    speed_ = std::clamp(speed_, 0.0f, 2.0f);
    number("yaw", yaw_);
    number("pitch", pitch_);
    number("distance", distance_);
    if (args.find("parameters") || args.find("fire") || args.find("state") || args.find("step") || args.find("anew")) {
        if (!figure_) return rig_ || error_.empty() ? "nothing plays yet: the model is still read, or the graph has an error (graph_check)" : "no model: " + error_;
        if (const auto* v = args.find("anew"); v && v->is_boolean() && v->boolean) restart();
        if (const auto* all = args.find("parameters"); all && all->is_object())
            for (const auto& [name, value] : all->members) {
                const float v = value.is_boolean() ? (value.boolean ? 1.0f : 0.0f) : static_cast<float>(value.number);
                if (!figure_->animator.set(name, v)) return "no such parameter, or it is a trigger: " + name;
            }
        if (const auto trigger = text("fire"); !trigger.empty() && !figure_->animator.fire(trigger)) return "no such trigger: " + trigger;
        if (const auto state = text("state"); !state.empty()) {
            if (!figure_->animator.go(state)) return "no machine has such a state: " + state;
            refresh_ = true;
        }
        if (const auto* v = args.find("step"); v && v->is_number()) {
            auto* one = figure_.get();
            figure_->at_once();
            for (float left = std::clamp(static_cast<float>(v->number), 0.0f, 60.0f); left > 0.0f; left -= 1.0f / 30.0f) anim::update({&one, 1}, (std::min)(left, 1.0f / 30.0f));
            for (auto& event : figure_->animator.take_events()) heard_.push_back({event.name, 0.0f});
            see();
        }
    }
    std::vector<json5::Value> list;
    for (const auto& model : models_) {
        if (list.size() >= 60) break;
        list.push_back(mcp::object_value({{"name", mcp::string_value(model.name)}, {"id", mcp::string_value(model.id)}, {"colours", mcp::number_value(model.colours)}}));
    }
    mcp::set_member(out, "model", mcp::string_value(chosen_.id));
    if (!error_.empty()) mcp::set_member(out, "error", mcp::string_value(error_));
    mcp::set_member(out, "models", mcp::array_value(std::move(list)));
    mcp::set_member(out, "playing", mcp::boolean_value(playing_));
    if (rig_) {
        std::vector<json5::Value> clips;
        for (const auto& clip : rig_->clips) clips.push_back(mcp::object_value({{"name", mcp::string_value(clip->name)}, {"seconds", mcp::number_value(std::round(clip->duration * 1000.0) / 1000.0)}}));
        mcp::set_member(out, "clips", mcp::array_value(std::move(clips)));
        mcp::set_member(out, "bones", mcp::number_value(static_cast<double>(rig_->bones.size())));
    }
    if (!figure_) return {};
    auto values = mcp::object_value();
    for (const auto& p : figure_->animator.program().parameters) mcp::set_member(values, p.name, mcp::number_value(std::round(figure_->animator.value(p.name) * 1000.0) / 1000.0));
    mcp::set_member(out, "parameters", std::move(values));
    std::vector<json5::Value> nodes;
    for (const auto& [path, node] : live_.nodes) {
        if (!(node.weight > 0.001f)) continue;
        auto one = mcp::object_value({{"node", mcp::string_value(path)}, {"weight", mcp::number_value(std::round(node.weight * 1000.0) / 1000.0)}});
        if (node.phase >= 0.0f) mcp::set_member(one, "phase", mcp::number_value(std::round(node.phase * 1000.0) / 1000.0));
        if (node.current) mcp::set_member(one, "current", mcp::boolean_value(true));
        nodes.push_back(std::move(one));
    }
    mcp::set_member(out, "nodes", mcp::array_value(std::move(nodes)));
    std::vector<json5::Value> events;
    for (const auto& [name, age] : heard_) events.push_back(mcp::string_value(name));
    mcp::set_member(out, "events", mcp::array_value(std::move(events)));
    mcp::set_member(out, "picture_ms", mcp::number_value(std::round(picture_ms_ * 100.0) / 100.0));
    return {};
}

// A new one: one state machine with one clip in it, the usual beginning.
[[nodiscard]] graph::Document fresh() {
    const auto& schema = anim::graph_schema();
    graph::Document out{.kind = std::string(anim::graph_kind)};
    auto body = graph::make_node(schema, "machine", "body", {.x = 0.0, .y = 0.0});
    body.nodes.push_back(graph::make_node(schema, "clip", "stand", {.x = 0.0, .y = 0.0}));
    out.nodes.push_back(std::move(body));
    return out;
}

} // namespace

GraphKind animation_graph_kind() {
    return {.schema = &anim::graph_schema(),
            .extension = std::string(anim::graph_extension),
            .what = "Animation graph",
            .file = "person",
            .fresh = fresh,
            .companion = [] { return std::make_unique<Animation>(); }};
}

} // namespace openrts::editor

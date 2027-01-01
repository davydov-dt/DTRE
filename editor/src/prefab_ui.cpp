// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// Prefabs in the editor's windows (docs/editor.md, stage 6): the name asked
// for one to be made, the Inspector's part for a copy, the line over the Edit
// picture while one is open, what a click on a copy chooses. The work itself
// is World's (editor/world.hpp, "Prefabs").

#include "field_ui.hpp"
#include "objects.hpp"

#include <openrts/assets/block_model.hpp>
#include <openrts/assets/route_content.hpp>
#include <openrts/assets/world_scene.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/formats/route_world.hpp>
#include <openrts/project/project.hpp>
#include <openrts/scene/block.hpp>
#include <openrts/scene/components.hpp>
#include <openrts/scene/prefab.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include <imgui.h>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <set>
#include <system_error>
#include <utility>

namespace openrts::editor {

using ui::tr;
using ui::trf;
namespace json5 = core::json5;
namespace look = ui::look;

namespace {

// "street/lamp" → "Prefabs/street/lamp.prefab.json5".
std::string file_named(const std::string& name) {
    return "Prefabs/" + name + std::string(scene::prefab_suffix);
}

std::filesystem::path path_of(const std::string& text) {
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

// A name Windows takes for a file, or a folder and a file.
bool good_name(const std::string& name) {
    if (name.empty() || name.find_first_of("<>:\"\\|?*") != std::string::npos) return false;
    if (std::any_of(name.begin(), name.end(), [](const char c) { return static_cast<unsigned char>(c) < 0x20; })) return false;
    for (std::size_t at = 0;;) {
        const auto slash = name.find('/', at);
        const auto part = name.substr(at, slash == std::string::npos ? std::string::npos : slash - at);
        if (part.empty() || part.front() == ' ' || part.back() == ' ' || part.back() == '.') return false;
        if (slash == std::string::npos) return true;
        at = slash + 1;
    }
}

// "Light: Intensity", in the Inspector's words ("Scale": a place says it
// alone).
std::string change_name(const scene::PrefabOverride& change) {
    if (change.component.empty()) return change.field == "name" ? tr("Name") : tr("Active");
    const auto component = component_title(change.component);
    if (change.field.empty()) return component + ": " + (change.value.is_null() ? tr("taken off") : tr("put on"));
    std::string field = change.field;
    const auto* type = change.component == "Transform" ? &reflect::type_of<scene::Transform>() : assets::world_registry().find(change.component);
    if (const auto* member = type ? type->find(change.field) : nullptr; member && !member->meta.label.empty()) field = tr(std::string(member->meta.label).c_str());
    return change.component == "Transform" ? field : component + ": " + field;
}

// What an object shows in a picture: its model, its lamp.
void add_to_picture(ThumbnailScene& out, const scene::Object& object, const glm::vec3& position, const glm::quat& rotation, const glm::vec3& scale) {
    if (const auto* model = object.get<scene::Model>(); model && !model->file.path.empty())
        out.models.push_back({.file = model->file.path, .place = glm::scale(glm::translate(glm::mat4(1.0f), position) * glm::mat4_cast(rotation), scale)});
    if (const auto* block = object.get<scene::Block>())
        if (auto shape = assets::block_shape(*block))
            out.models.push_back({.figure = std::move(shape), .place = glm::scale(glm::translate(glm::mat4(1.0f), position) * glm::mat4_cast(rotation), scale)});
    if (const auto* light = object.get<scene::Light>()) out.lamps.push_back({.position = position, .colour = light->colour});
}

// The project's prefabs: their files from Content, by name.
std::vector<std::string> prefabs_in(const std::filesystem::path& content) {
    std::vector<std::string> out;
    std::error_code ec;
    for (std::filesystem::recursive_directory_iterator it(content, std::filesystem::directory_options::skip_permission_denied, ec), end; !ec && it != end;
         it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        const auto relative = it->path().lexically_relative(content).generic_u8string();
        std::string path(relative.begin(), relative.end());
        if (scene::prefab_file(path)) out.push_back(std::move(path));
    }
    std::sort(out.begin(), out.end());
    return out;
}

} // namespace

std::optional<std::pair<std::string, ObjectKey>> ObjectsEditor::prefab_of(const ObjectKey& key) {
    const auto* object = world_.find(key);
    if (!object || (!object->get<scene::Prefab>() && !object->get<scene::PrefabPart>())) return std::nullopt;
    for (const auto* up = object; up; up = up->parent())
        if (const auto* prefab = up->get<scene::Prefab>()) return std::pair{prefab->file.path, ObjectKey{key.scene, up->id()}};
    return std::nullopt;
}

std::optional<ObjectKey> ObjectsEditor::picked(const ObjectKey& key, const bool whole) {
    if (const auto open = world_.open_prefab(); open && key.scene != *open) return std::nullopt;
    if (!world_.prefab_part(key)) return key;
    const auto copy = world_.prefab_copy(key);
    if (!copy) return key;
    if (!whole)
        for (const auto& chosen : world_.choice())
            if (world_.prefab_copy(chosen) == copy) return key;
    return copy;
}

// (That it is a copy its icon and its colour say.)
std::string ObjectsEditor::prefab_note(const ObjectKey& key, const scene::Object& object, look::Tone& tone) {
    const auto* prefab = object.get<scene::Prefab>();
    if (!prefab) return {};
    if (!world_.prefab_problem(prefab->file.path).empty()) {
        tone = look::Tone::bad;
        return tr("(prefab: an error)");
    }
    return world_.prefab_changes(key).empty() ? std::string() : std::string(tr("(changed)"));
}

Thumbnail ObjectsEditor::prefab_picture(const std::string& path) {
    if (!world_.active() || !frame_.bridge || !frame_.bridge->scene_thumbnail) return {.state = Thumbnail::State::failed};
    // Those not read yet a few a frame: a folder of hundreds shown at once.
    if (prefab_reading_ > 8.0 && !prefab_pictures_.contains(scene::prefab_key(path))) return {};
    const auto began = std::chrono::steady_clock::now();
    const auto objects = world_.prefab_objects(path);
    prefab_reading_ += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
    if (objects->parts.empty())
        if (const auto problem = world_.prefab_problem(path); !problem.empty()) return {.state = Thumbnail::State::failed, .error = problem};
    const auto scene_of = [&] {
        ThumbnailScene out{.route = world_.content() ? std::string(world_.content()->route().filename()) : std::string()};
        scene::Scene whole;
        auto& copy = whole.create({});
        copy.add<scene::Prefab>().file.path = path;
        (void)scene::expand_prefab(copy, [&](const std::string&) { return objects; }, assets::world_registry());
        for (const auto* object : whole.ordered()) {
            if (!object->active_in_hierarchy()) continue;
            const auto pose = scene::world_pose(*object);
            add_to_picture(out, *object, glm::vec3(pose.position), pose.rotation, pose.scale);
        }
        return out;
    };
    // Named by what is in it, so a changed one is made again; the last one
    // stays till then, and while it is being changed.
    std::uint64_t mark = 1469598103934665603ULL;
    const auto add = [&](const std::uint64_t value) { mark = (mark ^ value) * 1099511628211ULL; };
    for (const auto& part : objects->parts) {
        add(part.hash);
        add(static_cast<std::uint64_t>(part.parent + 1));
    }
    auto& last = prefab_pictures_[scene::prefab_key(path)];
    const auto now = path + " " + std::to_string(mark);
    auto before = last.empty() || last == now ? Thumbnail{} : frame_.bridge->scene_thumbnail(last, {});
    if (last != now) before.fresh = false;
    if (world_.stepping() && last != now) return before;
    const auto shown = frame_.bridge->scene_thumbnail(now, scene_of);
    if (shown.state == Thumbnail::State::ready) last = now;
    return shown.state == Thumbnail::State::waiting && before.state == Thumbnail::State::ready ? before : shown;
}

ThumbnailScene ObjectsEditor::picture_of(const std::span<const ObjectKey> keys) {
    ThumbnailScene out{.route = world_.content() ? std::string(world_.content()->route().filename()) : std::string()};
    std::optional<RoutePose> first; // the others from it
    std::set<ObjectKey> seen;
    std::vector<ObjectKey> stack(keys.begin(), keys.end());
    while (!stack.empty()) {
        const auto key = stack.back();
        stack.pop_back();
        const auto* object = world_.find(key);
        if (!object || !seen.insert(key).second) continue;
        for (const auto* child : object->children()) stack.push_back({key.scene, child->id()});
        const auto pose = object->active_in_hierarchy() ? world_.route_pose(key) : std::nullopt;
        if (!pose) continue;
        if (!first) first = pose;
        const glm::dvec3 tiles{(pose->tile_x - first->tile_x) * formats::route_tile_size, 0.0, (pose->tile_z - first->tile_z) * formats::route_tile_size};
        add_to_picture(out, *object, glm::vec3(tiles + pose->position - first->position), pose->rotation, pose->scale);
    }
    return out;
}

// Making one

void ObjectsEditor::ask_prefab() {
    const auto active = world_.active_choice();
    const auto* object = active ? world_.find(*active) : nullptr;
    const auto* project = world_.project();
    if (!object || !project) return;
    // The last chosen's name: a model's file without its kind.
    auto name = World::label(*object);
    auto low = name;
    std::transform(low.begin(), low.end(), low.begin(), [](const unsigned char c) { return static_cast<char>(std::tolower(c)); });
    for (const std::string_view kind : {".s", ".gltf", ".glb"})
        if (low.size() > kind.size() && low.ends_with(kind)) name.resize(name.size() - kind.size());
    if (name.starts_with('#')) name = tr("Prefab");
    for (auto& c : name)
        if (static_cast<unsigned char>(c) < 0x20 || std::strchr("<>:\"/\\|?*", c)) c = '_';
    // (Whole letters of it, should it be long.)
    if (name.size() > 96) {
        std::size_t end = 96;
        while (end > 0 && (static_cast<unsigned char>(name[end]) & 0xC0) == 0x80) --end;
        name.resize(end);
    }
    while (!name.empty() && (name.back() == ' ' || name.back() == '.')) name.pop_back();
    auto free = name;
    std::error_code ec;
    for (int n = 2; n < 1000 && std::filesystem::exists(project->content() / path_of(file_named(free)), ec); ++n) free = name + " " + std::to_string(n);
    std::snprintf(prefab_name_, sizeof prefab_name_, "%s", free.c_str());
    prefab_from_.assign(world_.choice().begin(), world_.choice().end());
    prefab_preview_ = picture_of(prefab_from_);
    prefab_preview_name_ = "a prefab to make " + std::to_string(++prefab_previews_);
    prefab_error_.clear();
    prefab_asked_ = true;
}

void ObjectsEditor::prefab_dialog() {
    const std::string title = std::string(tr("Make a prefab")) + "###make_prefab";
    if (std::exchange(prefab_asked_, false)) ImGui::OpenPopup(title.c_str());
    if (!look::begin_dialog(title.c_str(), 580.0f)) return;
    // All of it as it will be, beside its name.
    const auto picture = frame_.bridge && frame_.bridge->scene_thumbnail ? frame_.bridge->scene_thumbnail(prefab_preview_name_, [this] { return prefab_preview_; })
                                                                         : Thumbnail{.state = Thumbnail::State::failed};
    const float side = look::px(150.0f), gap = look::px(14.0f);
    const bool pictured = picture.state != Thumbnail::State::failed && ImGui::GetContentRegionAvail().x > side * 2.0f;
    if (pictured) {
        const auto at = ImGui::GetCursorScreenPos();
        const ImVec2 end{at.x + side, at.y + side};
        auto* list = ImGui::GetWindowDrawList();
        list->AddRectFilled(at, end, look::u32(look::colour::raised), look::px(6.0f));
        if (picture.state == Thumbnail::State::ready) list->AddImageRounded(picture.texture, at, end, {0.0f, 0.0f}, {1.0f, 1.0f}, IM_COL32_WHITE, look::px(6.0f));
        list->AddRect(at, end, look::u32(look::colour::border_soft), look::px(6.0f));
        ImGui::Dummy({side, side});
        ImGui::SameLine(0.0f, gap);
    }
    ImGui::BeginGroup();
    look::hint(trf("Objects: %zu. A copy of the prefab will stand here.", prefab_from_.size()).c_str());
    ImGui::Spacing();
    look::form_wide(tr("Name"));
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    if (ImGui::InputText("##prefab_name", prefab_name_, sizeof prefab_name_, ImGuiInputTextFlags_AutoSelectAll)) prefab_error_.clear();
    const std::string name = prefab_name_;
    const bool good = good_name(name);
    if (!name.empty() && !good) look::note(look::Icon::error, tr("No file can have this name."), look::Tone::bad);
    else look::hint(("Content/" + file_named(name)).c_str());
    if (!prefab_error_.empty()) look::note(look::Icon::error, prefab_error_.c_str(), look::Tone::bad);
    ImGui::EndGroup();
    const auto choice = look::dialog_buttons(tr("Make"), tr("Cancel"), good && !world_.stepping());
    // (They may be gone meanwhile: an AI client's edits.)
    const bool there = std::all_of(prefab_from_.begin(), prefab_from_.end(), [&](const ObjectKey& key) { return world_.find(key) != nullptr; });
    if (choice == look::DialogChoice::cancel || !there) {
        ImGui::CloseCurrentPopup();
    } else if (choice == look::DialogChoice::ok && world_.make_prefab(prefab_from_, file_named(name), prefab_error_)) {
        scroll_to_ = world_.active_choice();
        ImGui::CloseCurrentPopup();
    }
    look::end_dialog();
}

// Open

bool ObjectsEditor::open_prefab(const std::string& path, const std::optional<ObjectKey>& copy, std::string& error) {
    if (!world_.active()) {
        error = tr("A prefab opens in the project's route: open the route first (the button over the Edit picture).");
        return false;
    }
    // Where a copy of it stands: the chosen one's, or the nearest to where
    // the camera looks; none there: on the ground it looks at.
    auto at = copy;
    if (!at)
        if (const auto active = world_.active_choice())
            if (const auto of = prefab_of(*active); of && scene::prefab_key(of->first) == scene::prefab_key(path)) at = of->second;
    const bool in_sight = at.has_value();
    const auto centre = at ? std::nullopt : view_centre();
    if (centre) at = copy_near(path, *centre, 150.0);
    if (!world_.open_prefab(path, at, at ? std::nullopt : centre, error)) return false;
    // (A prefab inside it that does not read: put right here.)
    if (const auto problem = world_.prefab_problem(path); !problem.empty()) look::toast(look::Icon::warning, problem, look::Tone::warn, 7.0f, "prefab");
    if (in_sight) return true;
    std::vector<ObjectKey> roots;
    if (const auto open = world_.open_prefab())
        if (const auto* s = world_.scene(*open))
            for (const auto* root : s->roots()) roots.push_back({*open, root->id()});
    focus_on(roots);
    return true;
}

bool ObjectsEditor::open_asked(const std::string& path) {
    std::string error;
    if (open_prefab(path, std::nullopt, error)) return true;
    look::toast(look::Icon::warning, error, look::Tone::warn, 7.0f, "prefab");
    return false;
}

std::optional<ObjectKey> ObjectsEditor::copy_near(const std::string& path, const RoutePose& place, const double within) {
    std::optional<ObjectKey> out;
    double nearest = within;
    const auto wanted = scene::prefab_key(path);
    for (const auto& key : world_.scenes()) {
        if (!key.is_tile() || !world_.loaded(key)) continue;
        for (const auto* object : world_.scene(key)->ordered()) {
            const auto* prefab = object->get<scene::Prefab>();
            if (!prefab || object->get<scene::PrefabPart>() || scene::prefab_key(prefab->file.path) != wanted) continue;
            const auto pose = world_.route_pose({key, object->id()});
            if (!pose) continue;
            const double away = std::hypot((pose->tile_x - place.tile_x) * formats::route_tile_size + pose->position.x - place.position.x,
                                           (pose->tile_z - place.tile_z) * formats::route_tile_size + pose->position.z - place.position.z);
            if (away >= nearest) continue;
            nearest = away;
            out = ObjectKey{key, object->id()};
        }
    }
    return out;
}

void ObjectsEditor::open_here(const std::string& path, const ObjectKey& copy) {
    prefab_error_.clear();
    if (!open_prefab(path, copy, prefab_error_)) prefab_error_at_ = world_.prefab_copy(copy).value_or(copy);
}

// Over the picture's top, the compass in its corner left clear: the prefab
// (one opened inside another after it), what the edits do, the way out.
void ObjectsEditor::prefab_bar(const ImVec2 pos, const ImVec2 size) {
    const auto open = world_.open_prefabs();
    if (open.empty()) return;
    std::string names;
    for (const auto& key : open) names += (names.empty() ? "" : " / ") + scene::prefab_name(world_.prefab_path(key));
    const std::string title = look::label(look::Icon::prefab, trf("Prefab: %s", names.c_str()).c_str());
    const char* note = tr("The edits go to every copy.");
    const look::ButtonLook finish_look{.primary = true, .key = "Esc"};
    const auto& style = ImGui::GetStyle();
    const float margin = look::px(12.0f), corner = size.x >= look::px(240.0f) ? look::px(96.0f) : margin, gap = look::px(14.0f);
    const float room = (std::max)(size.x - margin - corner, look::px(120.0f));
    const float button = look::button_width(look::Icon::check, tr("Done"), finish_look);
    auto* bold = look::font(look::Font::bold);
    const float words = bold->CalcTextSizeA(bold->FontSize, FLT_MAX, 0.0f, title.c_str()).x, more = ImGui::CalcTextSize(note).x;
    const float whole = words + more + button + gap * 2.0f + style.WindowPadding.x * 2.0f;
    const bool narrow = whole > room; // a line each
    const float left = narrow ? margin : std::clamp((size.x - whole) * 0.5f, margin, margin + room - whole);
    ImGui::SetCursorScreenPos({std::floor(pos.x + left), std::floor(pos.y + margin)});
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4{look::colour::base.x, look::colour::base.y, look::colour::base.z, 0.94f});
    ImGui::PushStyleColor(ImGuiCol_Border, look::colour::accent);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, look::px(6.0f));
    bool done = false;
    if (ImGui::BeginChild("##prefab_bar", {narrow ? room : whole + 1.0f, 0.0f}, ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::AlignTextToFramePadding();
        {
            const look::FontScope bold_scope(look::Font::bold);
            ImGui::PushTextWrapPos(narrow ? 0.0f : -1.0f);
            ImGui::TextUnformatted(title.c_str());
            ImGui::PopTextWrapPos();
        }
        if (!narrow) ImGui::SameLine(0.0f, gap);
        if (narrow) look::hint(note);
        else ImGui::TextColored(look::colour::text_dim, "%s", note);
        if (!narrow) ImGui::SameLine(0.0f, gap);
        done = look::button(look::Icon::check, tr("Done"), finish_look);
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);
    if (done) {
        world_.close_prefab();
        scroll_to_ = world_.active_choice();
    }
}

// The Inspector's part

// A card before the components': which prefab, what this copy has of its
// own, what can be done with it.
void ObjectsEditor::prefab_block(const std::vector<ObjectKey>& keys) {
    std::vector<ObjectKey> copies;
    std::vector<void*> files;
    for (const auto& key : keys) {
        auto* object = world_.find(key);
        auto* prefab = object && !object->get<scene::PrefabPart>() ? object->get<scene::Prefab>() : nullptr;
        if (!prefab) continue;
        copies.push_back(key);
        files.push_back(prefab);
    }
    const bool part = keys.size() == 1 && world_.prefab_part(keys.front());
    if (!part && (copies.empty() || copies.size() != keys.size())) return;
    const auto of = prefab_of(keys.back());
    const auto copy = world_.prefab_copy(keys.back());
    if (!of || !copy) return;
    if (prefab_error_at_ != *copy) prefab_error_.clear();
    prefab_error_at_ = *copy;

    const auto name = scene::prefab_name(of->first);
    const bool same_file = std::all_of(copies.begin(), copies.end(), [&](const ObjectKey& key) {
        const auto one = prefab_of(key);
        return one && scene::prefab_key(one->first) == scene::prefab_key(of->first);
    });
    // What it is, a line each: the first is the card's title while the card
    // has room for it.
    std::vector<std::string> lines;
    if (part) {
        // (One of them may be a copy itself.)
        const auto* object = world_.find(keys.front());
        if (object->get<scene::Prefab>()) lines.push_back(trf("Prefab: %s", name.c_str()));
        const auto within = object->parent() ? prefab_of({keys.front().scene, object->parent()->id()}) : std::nullopt;
        if (within) lines.push_back(trf("Part of the prefab: %s", scene::prefab_name(within->first).c_str()));
    } else if (copies.size() == 1) {
        lines.push_back(trf("Prefab: %s", name.c_str()));
    } else if (same_file) {
        lines.push_back(trf("Prefab: %s, copies: %zu", name.c_str(), copies.size()));
    } else {
        lines.push_back(trf("Copies of prefabs: %zu", copies.size()));
    }
    std::string title = tr("Prefab");
    auto* bold = look::font(look::Font::bold);
    if (!lines.empty() && bold->CalcTextSizeA(bold->FontSize, FLT_MAX, 0.0f, lines.front().c_str()).x + ImGui::GetFontSize() * 3.5f <= ImGui::GetContentRegionAvail().x) {
        title = lines.front();
        lines.erase(lines.begin());
    }
    if (!look::begin_card("prefab_copy", title.c_str(), look::Icon::prefab)) {
        look::end_card();
        return;
    }
    std::function<void()> act; // what a button asked for
    for (const auto& line : lines) {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted(line.c_str());
        ImGui::PopTextWrapPos();
    }
    const auto problem = same_file ? world_.prefab_problem(of->first) : std::string();
    if (!problem.empty()) look::note(look::Icon::warning, problem.c_str(), look::Tone::warn);
    const bool opens = same_file && world_.prefab_unread(of->first).empty();

    bool first = true;
    const auto button = [&](const look::Icon icon, const char* label) {
        if (!first) ui::same_line_if_fits(look::button_width(icon, label));
        first = false;
        return look::button(icon, label);
    };
    if (opens && button(look::Icon::edit, tr("Open the prefab")))
        act = [this, path = of->first, at = of->second] { open_here(path, at); };
    if (part && button(look::Icon::cursor, tr("Choose the whole copy")))
        act = [this, whole = *copy] {
            world_.choose(std::span(&whole, 1));
            scroll_to_ = whole;
        };

    if (copies.size() > 1) {
        if (std::any_of(copies.begin(), copies.end(), [&](const ObjectKey& key) { return !world_.prefab_changes(key).empty(); })
            && button(look::Icon::undo, tr("Revert to the prefab")))
            act = [this, copies] { world_.revert_to_prefab(copies); };
    } else if (!part) { // (a part's own are marked at its fields)
        const auto changes = world_.prefab_changes(*copy);
        const auto added = world_.prefab_additions(*copy);
        const auto count = changes.size() + added.size();
        if (count > 0) {
            // What this copy has of its own: a row leads to its object.
            ImGui::Spacing();
            look::section(trf("Changed in this copy: %zu", count).c_str());
            constexpr std::size_t shown = 200;
            const float row = ImGui::GetTextLineHeightWithSpacing();
            const bool scrolled = count > 8;
            if (ImGui::BeginTable("##prefab_changes", 2, scrolled ? ImGuiTableFlags_ScrollY : 0, {0.0f, scrolled ? row * 9.0f : 0.0f})) {
                ImGui::TableSetupColumn("##what", ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn("##back", ImGuiTableColumnFlags_WidthFixed);
                const auto line = [&](const std::string& text, const std::optional<ObjectKey>& to) {
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    const auto at = ImGui::GetCursorPos();
                    const float wrap = (std::max)(ImGui::GetContentRegionAvail().x, 1.0f);
                    const float height = ImGui::CalcTextSize(text.c_str(), nullptr, false, wrap).y;
                    if (ImGui::Selectable("##to_it", to && world_.chosen(*to), ImGuiSelectableFlags_None, {0.0f, height}) && to)
                        act = [this, chosen = *to] {
                            world_.choose(std::span(&chosen, 1));
                            scroll_to_ = chosen;
                        };
                    ImGui::SetCursorPos(at);
                    ImGui::PushTextWrapPos(at.x + wrap);
                    ImGui::TextUnformatted(text.c_str());
                    ImGui::PopTextWrapPos();
                    ImGui::TableNextColumn();
                };
                auto* object = world_.find(*copy);
                for (std::size_t i = 0; i < (std::min)(changes.size(), shown); ++i) {
                    const auto& change = changes[i];
                    const auto* there = scene::prefab_part(*object, change.object);
                    ImGui::PushID(static_cast<int>(i));
                    line((there ? World::label(*there) : std::string(tr("(no longer in the prefab)"))) + " · " + change_name(change),
                         there ? std::optional(ObjectKey{copy->scene, there->id()}) : std::nullopt);
                    if (take_back_button(false)) act = [this, at = *copy, change] { world_.revert_to_prefab(at, std::span(&change, 1)); };
                    ImGui::PopID();
                }
                for (const auto& key : added) {
                    const auto* child = world_.find(key);
                    if (!child) continue;
                    ImGui::PushID(static_cast<int>(child->id() & 0x7fffffff));
                    line(World::label(*child) + " · " + tr("put under this copy"), key);
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
            if (changes.size() > shown) look::hint(trf("and %zu more", changes.size() - shown).c_str());
            first = true;
            if (opens && button(look::Icon::check, tr("Apply to the prefab")))
                act = [this, at = *copy] { (void)world_.apply_to_prefab(at, prefab_error_); };
            if (!changes.empty() && button(look::Icon::undo, tr("Revert to the prefab")))
                act = [this, at = *copy] { world_.revert_to_prefab(std::span(&at, 1)); };
        }
    }
    if (!prefab_error_.empty()) look::note(look::Icon::error, prefab_error_.c_str(), look::Tone::bad);
    // Which prefab: another one dropped or typed.
    if (!files.empty()) {
        FieldOptions options;
        options.before_change = [&] {
            for (const auto& key : copies) world_.touch(key);
        };
        if (edit_members(reflect::type_of<scene::Prefab>(), files, options)) {
            prefab_error_.clear();
            for (const auto& key : copies) world_.changed(key.scene);
        }
    }
    look::end_card();
    if (!act) return;
    after_windows_ = [this, act] {
        if (world_.stepping()) return;
        prefab_error_.clear();
        act();
    };
}

// MCP

void ObjectsEditor::add_prefab_tool(mcp::Endpoint& endpoint, std::function<mcp::ToolResult(const std::function<mcp::ToolResult()>& work)> step) {
    const auto text = [](const json5::Value& value) { return mcp::text_result(json5::write(value, {.strict = true})); };
    const auto number = [](const std::size_t n) { return mcp::number_value(static_cast<double>(n)); };
    // A copy's changes, each with the part it is of.
    const auto changes_of = [this](const ObjectKey& copy) {
        std::vector<json5::Value> out;
        auto* object = world_.find(copy);
        for (const auto& change : world_.prefab_changes(copy)) {
            std::vector<json5::Value> path;
            for (const auto id : change.object) path.push_back(mcp::number_value(static_cast<double>(id)));
            const auto* part = object ? scene::prefab_part(*object, change.object) : nullptr;
            out.push_back(mcp::object_value({
                {"object", mcp::array_value(std::move(path))},
                {"part", part ? key_value({copy.scene, part->id()}) : mcp::null_value()},
                {"label", mcp::string_value(part ? World::label(*part) : std::string())},
                {"component", mcp::string_value(change.component)},
                {"field", mcp::string_value(change.field)},
                {"value", change.value},
            }));
        }
        std::vector<json5::Value> added;
        for (const auto& key : world_.prefab_additions(copy)) added.push_back(key_value(key));
        return mcp::object_value({{"copy", key_value(copy)}, {"changes", mcp::array_value(std::move(out))}, {"added", mcp::array_value(std::move(added))}});
    };
    endpoint.add_tool({
        .name = "prefab",
        .title = "Prefabs",
        .description = "Prefabs (docs/scene.md): objects kept in a file of the project's Content (*.prefab.json5), its copies placed in "
                       "the tiles (object_create with prefab); the prefab changed, every copy follows. action: list (the project's "
                       "prefabs, their copies in the scenes read so far); make (keys: the objects; file: \"Prefabs/lamp.prefab.json5\"; "
                       "a copy takes their place); open (file, or a copy in keys): its own objects are edited then, their keys {prefab: "
                       "file, id}, new objects go into it; close; changes (a copy in keys): what it has otherwise than its prefab; apply "
                       "(a copy in keys): that goes into the prefab, to every copy; revert (keys: copies, or a part for its changes "
                       "alone); take_apart (keys: copies): their parts become objects of their own under them, no longer following "
                       "the prefab. make, apply, revert and take_apart are steps of the undo.",
        .input_schema = mcp::object_schema({{"action", mcp::enum_schema({"list", "make", "open", "close", "changes", "apply", "revert", "take_apart"}, "What to do.")},
                                            {"file", mcp::typed_schema("string", "The prefab's file from Content.")},
                                            {"keys", mcp::typed_schema("array", "The objects: [{tile_x, tile_z, id}].")}},
                                           {"action"}),
        .changes = true,
        .call =
            [this, step = std::move(step), text, number, changes_of](const json5::Value& args, const mcp::Reply& reply) {
                reply(step([&] {
                    const auto* action = args.find("action");
                    const std::string what = action && action->is_string() ? action->string : std::string();
                    const auto* named = args.find("file");
                    const std::string file = named && named->is_string() ? named->string : std::string();
                    std::vector<ObjectKey> keys;
                    if (const auto* list = args.find("keys"); list && list->is_array())
                        for (const auto& item : list->items)
                            if (const auto key = key_of(item); key && world_.find(*key)) keys.push_back(*key);
                    std::string error;
                    if (what == "list") {
                        // Their copies where the scenes were read.
                        std::map<std::string, std::size_t> copies;
                        for (const auto& key : world_.scenes()) {
                            const auto* s = world_.loaded(key) ? world_.scene(key) : nullptr;
                            if (!s) continue;
                            for (const auto* object : s->ordered())
                                if (const auto* prefab = object->get<scene::Prefab>()) ++copies[scene::prefab_key(prefab->file.path)];
                        }
                        std::vector<json5::Value> list;
                        for (const auto& path : prefabs_in(world_.project()->content())) {
                            const auto* s = world_.scene(world_.prefab_scene(path));
                            auto one = mcp::object_value({{"file", mcp::string_value(path)},
                                                          {"objects", number(s ? s->size() : 0)},
                                                          {"copies", number(copies[scene::prefab_key(path)])}});
                            if (const auto problem = world_.prefab_problem(path); !problem.empty()) mcp::set_member(one, "problem", mcp::string_value(problem));
                            list.push_back(std::move(one));
                        }
                        return text(mcp::array_value(std::move(list)));
                    }
                    if (what == "make") {
                        const auto made = world_.make_prefab(keys, file, error);
                        if (!made) return mcp::text_result("not made: " + error, true);
                        return text(mcp::object_value({{"copy", key_value(*made)}, {"file", mcp::string_value(file)}}));
                    }
                    if (what == "open" || what == "close") {
                        if (what == "open") {
                            const auto of = keys.empty() ? std::nullopt : prefab_of(keys.front());
                            if (!of && file.empty()) return mcp::text_result("not opened: file, or a copy in keys, is needed", true);
                            if (!open_prefab(of ? of->first : file, of ? std::optional(of->second) : std::nullopt, error)) return mcp::text_result("not opened: " + error, true);
                        } else {
                            world_.close_prefab();
                        }
                        std::vector<json5::Value> open;
                        for (const auto& key : world_.open_prefabs()) open.push_back(mcp::string_value(world_.prefab_path(key)));
                        const auto last = world_.open_prefab();
                        const auto problem = last ? world_.prefab_problem(world_.prefab_path(*last)) : std::string();
                        auto answer = mcp::object_value({{"open", mcp::array_value(std::move(open))}});
                        if (!problem.empty()) mcp::set_member(answer, "problem", mcp::string_value(problem));
                        return text(answer);
                    }
                    const auto copy = keys.empty() ? std::nullopt : world_.prefab_copy(keys.front());
                    if (!copy) return mcp::text_result("no such copy of a prefab in keys", true);
                    if (what == "changes") return text(changes_of(*copy));
                    if (what == "take_apart") {
                        for (const auto& key : keys)
                            if (world_.prefab_open_at(key)) return mcp::text_result("not taken apart: " + world_.why_fixed(key), true);
                        std::erase_if(keys, [&](const ObjectKey& key) { return world_.prefab_part(key) || !world_.prefab_copy(key); });
                        if (!world_.take_apart(keys)) return mcp::text_result("not taken apart: whole copies, not locked, are needed", true);
                        std::vector<json5::Value> groups;
                        for (const auto& key : world_.choice()) groups.push_back(key_value(key));
                        return text(mcp::object_value({{"groups", mcp::array_value(std::move(groups))}}));
                    }
                    if (what == "apply") {
                        if (!world_.apply_to_prefab(*copy, error)) return mcp::text_result(error.empty() ? "it is as its prefab is" : "not applied: " + error, true);
                        return text(changes_of(*copy));
                    }
                    if (what == "revert") {
                        const auto* object = world_.find(keys.front());
                        if (const auto* part = object->get<scene::PrefabPart>()) {
                            auto own = world_.prefab_changes(*copy);
                            std::erase_if(own, [&](const scene::PrefabOverride& change) { return change.object != part->object; });
                            world_.revert_to_prefab(*copy, own);
                        } else {
                            world_.revert_to_prefab(keys);
                        }
                        return text(changes_of(*copy));
                    }
                    return mcp::text_result("unknown action", true);
                }));
            },
    });
}

} // namespace openrts::editor

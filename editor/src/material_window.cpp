// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "material_window.hpp"

#include <openrts/assets/content_resolver.hpp>
#include <openrts/assets/model_loader.hpp>
#include <openrts/assets/texture.hpp>
#include <openrts/assets/thumbnail.hpp>
#include <openrts/core/core.hpp>
#include <openrts/core/hash.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/core/json5_edit.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/project/materials.hpp>
#include <openrts/project/project.hpp>
#include <openrts/scene/block.hpp>
#include <openrts/scene/components.hpp>
#include <openrts/ui/game_view.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <exception>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <shellapi.h>
#endif

namespace openrts::editor {

namespace fs = std::filesystem;
namespace look = ui::look;
using ui::tr;
using ui::trf;

namespace {

constexpr const char* window_id = "###editor_materials";
constexpr ImVec4 error_colour = look::colour::bad;

std::int64_t now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

template <class T>
bool ready(const std::future<T>& made) {
    return made.valid() && made.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
}

std::string hex(const std::uint64_t value) {
    char text[20];
    std::snprintf(text, sizeof text, "%016llx", static_cast<unsigned long long>(value));
    return text;
}

// A name in a line `room` wide, its end cut off.
std::string cut_to(const std::string& text, const float room) {
    if (ImGui::CalcTextSize(text.c_str()).x <= room) return text;
    const float dots = ImGui::CalcTextSize("...").x;
    auto end = text.size();
    while (end > 0) {
        do --end;
        while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80); // a letter whole (UTF-8)
        if (ImGui::CalcTextSize(text.data(), text.data() + end).x + dots <= room) break;
    }
    return text.substr(0, end) + "...";
}

// The same with its middle left out: a set's images differ by their names' ends (rust_1K_Color, rust_1K_Roughness).
std::string cut_middle(const std::string& text, const float room) {
    if (ImGui::CalcTextSize(text.c_str()).x <= room) return text;
    const auto letter = [&](const std::size_t at) { return at >= text.size() || (static_cast<unsigned char>(text[at]) & 0xC0) != 0x80; };
    const float dots = ImGui::CalcTextSize("...").x;
    std::size_t from = text.size(), to = 0;
    for (auto at = text.size(); at-- > 0;) {
        if (!letter(at)) continue;
        if (ImGui::CalcTextSize(text.data() + at).x > (room - dots) * 0.65f) break;
        from = at;
    }
    const float tail = ImGui::CalcTextSize(text.data() + from).x;
    for (std::size_t at = 1; at <= from; ++at) {
        if (!letter(at)) continue;
        if (ImGui::CalcTextSize(text.data(), text.data() + at).x + dots + tail > room) break;
        to = at;
    }
    return text.substr(0, to) + "..." + text.substr(from);
}

bool names(const std::string& text, const char* wanted) {
    return wanted[0] == '\0' || core::fold_case(text).find(core::fold_case(wanted)) != std::string::npos;
}

void put(char* place, const std::size_t size, const std::string& text) { std::snprintf(place, size, "%s", text.c_str()); }

float shown_of(const float linear) { return std::pow(std::clamp(linear, 0.0f, 1.0f), 1.0f / 2.2f); }
float linear_of(const float shown) { return std::pow(std::clamp(shown, 0.0f, 1.0f), 2.2f); }

void show_in_explorer([[maybe_unused]] const fs::path& file) {
#ifdef _WIN32
    const std::wstring arguments = L"/select,\"" + fs::path(file).make_preferred().wstring() + L"\"";
    ShellExecuteW(nullptr, L"open", L"explorer.exe", arguments.c_str(), nullptr, SW_SHOWNORMAL);
#endif
}

} // namespace

MaterialWindow::~MaterialWindow() { close_project(); }

fs::path MaterialWindow::content() const { return frame_.project ? frame_.project->content() : core::utf8_path(project_) / "Content"; }

void MaterialWindow::say(std::string text, const bool error) {
    message_ = std::move(text);
    message_error_ = error;
}

// ---- The list ---------------------------------------------------------------

void MaterialWindow::close_project() {
    watcher_.reset();
    stop_ = true;
    if (reading_.valid()) reading_.wait();
    reading_ = {};
    stop_ = false;
    dirty_ = false;
    outdated_ = listed_ = false;
    listing_ = {};
    shown_.clear();
    chosen_.clear();
    draft_ = {};
    name_of_.clear();
    message_.clear();
    ++ask_serial_;
    asking_ = letting_go_ = false;
    target_ = {};
    seen_.reset();
    laid_at_.reset();
    held_.reset();
}

void MaterialWindow::update(const MaterialsFrame& frame) {
    frame_ = frame;
    const auto folder = frame.project ? core::path_text(frame.project->root) : std::string();
    if (folder != project_) {
        close_project();
        project_ = folder;
        if (frame.project) {
            std::string error;
            watcher_ = core::detail::DirectoryWatcher::create(
                content(),
                [this](const core::detail::WatchEvent& event) {
                    if (!event.overflow && core::path_text(event.relative).find(".tmp-") != std::string::npos) return;
                    changed_at_ = now_ms();
                    dirty_ = true;
                },
                error);
            dirty_ = true;
        }
    }
    if (frame.bridge) pictures_.poll(*frame.bridge);
    if (ready(reading_)) {
        auto listing = reading_.get();
        if (outdated_) {
            dirty_ = true;
        } else {
            listing_ = std::move(listing);
            listed_ = true;
        }
    }
    const bool wanted = window_open_ || held_ || letting_go_ || over_frame_ + 30 > ImGui::GetFrameCount() || field_frame_ + 30 > ImGui::GetFrameCount();
    if (wanted && frame.project && dirty_ && !reading_.valid() && now_ms() - changed_at_ > 150) list_in_background();
}

void MaterialWindow::list_in_background() {
    dirty_ = false;
    outdated_ = false;
    reading_ = std::async(std::launch::async, [content = content(), stop = &stop_] { return read_materials(content, stop); });
}

void MaterialWindow::list_now() {
    if (listed_ && !dirty_ && !reading_.valid()) return;
    if (reading_.valid()) (void)reading_.get();
    dirty_ = false;
    outdated_ = false;
    listing_ = read_materials(content());
    listed_ = true;
}

MaterialItem* MaterialWindow::find(const std::string& source) {
    const auto wanted = core::fold_case(source);
    for (auto& item : listing_.items)
        if (item.source == source || core::fold_case(item.source) == wanted) return &item;
    return nullptr;
}

void MaterialWindow::open_material(const std::string& source) {
    window_open_ = show_ = true;
    chosen_ = source;
    std::replace(chosen_.begin(), chosen_.end(), '\\', '/');
    scroll_ = true;
}

// ---- The changes ------------------------------------------------------------

bool MaterialWindow::run(std::vector<FileChange> changes, const std::string& name) {
    std::string error;
    if (!apply_changes(changes, false, error)) {
        say(error, true);
        relist();
        return false;
    }
    if (frame_.world)
        frame_.world->undo().push(change_step((by_tool_ ? "MCP: " : "") + name, std::move(changes), [this](const std::string& problem) {
            say(problem, !problem.empty());
            outdated_ = true;
            relist();
        }));
    // A list being read now may be from before it.
    outdated_ = true;
    relist();
    say({});
    return true;
}

bool MaterialWindow::create(const MaterialPreset& preset) {
    MaterialItem item{.name = tr(preset.name), .patch = preset.patch};
    auto change = new_material(content(), item.name, preset.patch, item.source);
    if (!change) return false;
    item.text = change->after.value_or("");
    item.name = source_file(item.source);
    item.name.resize(item.name.size() - project::material_file_suffix.size());
    item.key = core::hash64(item.text);
    if (!run({std::move(*change)}, trf("New material: %s", item.name.c_str()))) return false;
    chosen_ = item.source;
    scroll_ = true;
    search_[0] = '\0';
    listing_.items.push_back(std::move(item));
    return true;
}

void MaterialWindow::commit_draft(MaterialItem& item) {
    std::string error;
    auto change = edit_change(content(), item, draft_.patch, error);
    if (!change) {
        // Nothing to write (the same numbers), or its file is no material any more.
        if (!error.empty()) say(error, true);
        draft_.patch = item.patch;
        return;
    }
    const auto text = change->after.value_or("");
    if (!run({std::move(*change)}, trf("Material: %s", item.name.c_str()))) {
        draft_ = {};
        return;
    }
    item.text = draft_.text = text;
    item.patch = draft_.patch;
    item.key = core::hash64(text, item.key);
    if (!set_taken_.empty()) say(std::exchange(set_taken_, {}));
}

bool MaterialWindow::lay(const std::string& model, const formats::PrimitiveSelector& part, const std::string& material) {
    std::string error;
    auto change = assign_change(content(), model, part, material, error);
    if (!change) {
        if (!error.empty()) say(error, true);
        return error.empty();
    }
    auto* item = find(material);
    if (!run({std::move(*change)}, material.empty() ? trf("Material off %s", source_file(model).c_str())
                                                    : trf("Material %s on %s", item ? item->name.c_str() : source_file(material).c_str(), source_file(model).c_str())))
        return false;
    const auto same = [&](const MaterialUse& use) { return use.model == model && use.part == part; };
    for (auto& each : listing_.items) std::erase_if(each.uses, same);
    if (item) item->uses.push_back({model, part});
    return true;
}

void MaterialWindow::take_off(const MaterialUse& use) { (void)lay(use.model, use.part, {}); }

void MaterialWindow::rename(const std::string& from, const std::string& name, const std::function<void()>& then) {
    const auto told = [&then] {
        if (then) then();
    };
    auto* item = find(from);
    std::string source, error;
    if (!item) return told();
    const auto changes = rename_change(content(), *item, name, source, error);
    if (!error.empty()) say(error, true);
    if (changes.empty()) return told();
    if (!carry_users_) {
        rename_here(*item, name);
        return told();
    }
    // Scenes name it too (a figure's face, a road, a fence): then the file
    // goes with every reference to it, as the Assets window moves files.
    carry_users_(item->source, source, [this, from = item->source, source, name, then, by_tool = by_tool_](const bool carried, const std::string& problem) {
        if (carried) {
            if (chosen_ == from) chosen_ = source;
            outdated_ = true;
            relist();
            say({});
        } else if (!problem.empty()) {
            say(problem, true);
        } else if (auto* still = find(from)) {
            by_tool_ = by_tool;
            rename_here(*still, name);
            by_tool_ = false;
        }
        if (then) then();
    });
}

void MaterialWindow::rename_here(MaterialItem& item, const std::string& name) {
    std::string source, error;
    auto changes = rename_change(content(), item, name, source, error);
    if (!error.empty()) say(error, true);
    if (changes.empty()) return;
    if (!run(std::move(changes), trf("Material's name: %s", name.c_str()))) return;
    item.source = source;
    item.name = source_file(source);
    item.name.resize(item.name.size() - project::material_file_suffix.size());
    chosen_ = source;
}

void MaterialWindow::copy(const MaterialItem& item) {
    MaterialItem made{.patch = item.patch};
    // Beside it, so that its maps' paths stay right.
    const auto folder = source_folder(item.source);
    std::error_code ec;
    for (int number = 2; number < 10000; ++number) {
        made.name = item.name + " " + std::to_string(number);
        made.source = folder + made.name + std::string(project::material_file_suffix);
        if (!fs::exists(content_path(content(), made.source), ec)) break;
    }
    made.text = item.text;
    made.key = item.key;
    if (!run({{.file = content_path(content(), made.source), .before = std::nullopt, .after = item.text}}, trf("New material: %s", made.name.c_str()))) return;
    chosen_ = made.source;
    scroll_ = true;
    listing_.items.push_back(std::move(made));
}

void MaterialWindow::remove(const MaterialItem& item) {
    std::string error;
    auto changes = delete_change(content(), item, error);
    if (!error.empty()) say(error, true);
    if (changes.empty() || !run(std::move(changes), trf("Delete the material %s", item.name.c_str()))) return;
    const auto source = item.source;
    std::erase_if(listing_.items, [&](const MaterialItem& each) { return each.source == source; });
}

// ---- The pictures -----------------------------------------------------------

ImTextureID MaterialWindow::steady(const std::string& slot, const std::string& key, const PictureMaker::Make& make, const bool first) {
    if (!frame_.bridge || !frame_.bridge->picture) return ImTextureID{};
    auto& shown = shown_[slot];
    if (const auto texture = pictures_.get(*frame_.bridge, key, make, first)) {
        shown = key;
        return texture;
    }
    return shown.empty() || shown == key ? ImTextureID{} : frame_.bridge->picture(shown, 0, 0, {});
}

ImTextureID MaterialWindow::ball(const std::string& slot, const std::string& source, const formats::MaterialPatch& patch, const std::uint64_t key,
                                 const std::string& picture, const float side, const bool first) {
    const auto pixels = static_cast<std::uint32_t>(std::lround(std::clamp(side, 16.0f, 640.0f)));
    auto shown = patch;
    if (!picture.empty()) shown.base_color = formats::MaterialMap{.path = source_file(picture), .from = source};
    return steady(slot, "ball:" + hex(key) + ":" + std::to_string(pixels),
                  [content = content(), source, shown = std::move(shown), pixels, maps = maps_] {
                      return PictureMaker::Picture{pixels, pixels, assets::material_ball(read_preview(content, source, shown, *maps), pixels)};
                  },
                  first);
}

ImTextureID MaterialWindow::image(const ImageItem& item, const float side) {
    if (!frame_.bridge) return ImTextureID{};
    const auto pixels = static_cast<std::uint32_t>(std::lround(std::clamp(side, 16.0f, 256.0f)));
    return pictures_.get(*frame_.bridge, "image:" + item.source + ":" + hex(item.time) + ":" + std::to_string(pixels), [file = content_path(content(), item.source), pixels] {
        const auto map = read_map(file);
        if (!map) return PictureMaker::Picture{};
        return PictureMaker::Picture{pixels, pixels, assets::image_thumbnail({.width = map.width, .height = map.height, .pixels = map.pixels->data()}, pixels)};
    });
}

namespace {

// A ball's place: the picture, or a flat disc till it is made.
void draw_ball(ImDrawList& list, const ImTextureID texture, const ImVec2 at, const float side) {
    if (texture) list.AddImage(texture, at, {at.x + side, at.y + side});
    else list.AddCircleFilled({at.x + side * 0.5f, at.y + side * 0.5f}, side * 0.46f, ImGui::GetColorU32(ImGuiCol_FrameBg), 48);
}

// A tile's ground: the chosen one's, the one's under the mouse.
void draw_tile(ImDrawList& list, const ImVec2 a, const ImVec2 b, const bool chosen, const bool hovered) {
    const float round = ImGui::GetFontSize() * 0.4f;
    if (chosen) {
        list.AddRectFilled(a, b, ImGui::GetColorU32(ImGuiCol_Header), round);
        list.AddRect(a, b, ImGui::GetColorU32(ImGuiCol_CheckMark), round, 0, 1.5f);
    } else if (hovered) {
        list.AddRectFilled(a, b, ImGui::GetColorU32(ImGuiCol_HeaderHovered, 0.45f), round);
    }
}

void centred_text(ImDrawList& list, const std::string& text, const float left, const float width, const float y, const ImU32 colour) {
    const auto shown = cut_to(text, width);
    list.AddText({std::floor(left + (width - ImGui::CalcTextSize(shown.c_str()).x) * 0.5f), y}, colour, shown.c_str());
}

} // namespace

// ---- In another window --------------------------------------------------------

bool MaterialWindow::field(const char* id, std::string& source, const bool same) {
    field_frame_ = ImGui::GetFrameCount();
    const float em = ImGui::GetFontSize();
    const auto& style = ImGui::GetStyle();
    bool changed = false;
    const auto take = [&](const std::string& wanted) {
        changed = !same || wanted != source;
        source = wanted;
    };
    ImGui::PushID(id);
    // The row: its ball, its name, an arrow; beside it a cross.
    const bool some = !source.empty() || !same;
    const float height = std::floor(em * 2.6f), cross = some ? look::button_width(look::Icon::close, "##none", {.quiet = true}) + style.ItemSpacing.x : 0.0f;
    if (ImGui::InvisibleButton("##field", {(std::max)(ImGui::GetContentRegionAvail().x - cross, em * 4.0f), height})) {
        field_search_[0] = '\0';
        ImGui::OpenPopup("##all");
    }
    const auto a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    if (ImGui::BeginDragDropTarget()) {
        if (const auto* payload = ImGui::AcceptDragDropPayload(material_payload)) take(std::string(static_cast<const char*>(payload->Data), static_cast<std::size_t>(payload->DataSize)));
        ImGui::EndDragDropTarget();
    }
    auto* list = ImGui::GetWindowDrawList();
    list->AddRectFilled(a, b, ImGui::GetColorU32(ImGui::IsItemHovered() ? ImGuiCol_FrameBgHovered : ImGuiCol_FrameBg), style.FrameRounding);
    if (style.FrameBorderSize > 0.0f) list->AddRect(a, b, ImGui::GetColorU32(ImGuiCol_Border), style.FrameRounding, 0, style.FrameBorderSize);
    const auto low = core::fold_case(source);
    const auto known = std::find_if(listing_.items.begin(), listing_.items.end(), [&](const MaterialItem& each) { return core::fold_case(each.source) == low; });
    const bool missing = same && !source.empty() && listed_ && known == listing_.items.end();
    const float side = height - em * 0.4f;
    const ImVec2 at{a.x + em * 0.3f, a.y + em * 0.2f};
    const bool ball_there = same && known != listing_.items.end() && known->error.empty();
    if (ball_there) draw_ball(*list, ball("field:" + known->source, known->source, known->patch, known->key, known->picture, side, true), at, side);
    else list->AddCircle({at.x + side * 0.5f, at.y + side * 0.5f}, side * 0.42f, ImGui::GetColorU32(ImGuiCol_TextDisabled), 32, 1.5f);
    auto name = source_file(source);
    if (name.size() > project::material_file_suffix.size() && name.ends_with(project::material_file_suffix)) name.resize(name.size() - project::material_file_suffix.size());
    const std::string text = !same ? std::string(tr("different ones")) : source.empty() ? std::string(tr("none: drag one here")) : missing ? trf("%s: no such file", name.c_str()) : name;
    const char* open = look::glyph(look::Icon::chevron_down);
    const float arrow = ImGui::CalcTextSize(open).x, line = std::floor((a.y + b.y - ImGui::GetTextLineHeight()) * 0.5f), x = at.x + side + em * 0.5f;
    list->AddText({x, line}, missing ? ImGui::GetColorU32(error_colour) : ImGui::GetColorU32(same && !source.empty() ? ImGuiCol_Text : ImGuiCol_TextDisabled),
                  cut_to(text, b.x - x - arrow - style.FramePadding.x * 2.0f).c_str());
    list->AddText({b.x - style.FramePadding.x - arrow, line}, ImGui::GetColorU32(ImGuiCol_TextDisabled), open);
    if (some) {
        ImGui::SameLine();
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (height - ImGui::GetFrameHeight()) * 0.5f);
        if (look::button(look::Icon::close, "##none", {.quiet = true})) take({});
    }
    // All of them, under the row: above it where there is more room.
    const float room = em * 24.0f;
    if (ImGui::IsPopupOpen("##all")) {
        const auto* viewport = ImGui::GetMainViewport();
        const bool above = viewport->WorkPos.y + viewport->WorkSize.y - b.y < em * 22.0f && a.y - viewport->WorkPos.y > viewport->WorkPos.y + viewport->WorkSize.y - b.y;
        ImGui::SetNextWindowPos({b.x, above ? a.y - 2.0f : b.y + 2.0f}, ImGuiCond_Always, {1.0f, above ? 1.0f : 0.0f});
    }
    if (ImGui::BeginPopup("##all")) {
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(room);
        ImGui::InputTextWithHint("##find_material", tr("Find a material"), field_search_, sizeof field_search_);
        std::vector<const MaterialItem*> found;
        for (const auto& each : listing_.items)
            if (names(each.name, field_search_)) found.push_back(&each);
        if (listed_ && listing_.items.empty()) ui::wrapped_hint(tr("The project has no materials yet: make one in the Materials window."));
        else if (listed_ && found.empty()) look::hint(tr("No such material."));
        constexpr std::size_t columns = 4;
        const float line_height = ImGui::GetTextLineHeight();
        const float cell = std::floor((room - style.ScrollbarSize) / static_cast<float>(columns)), tile_side = std::floor(cell - em * 1.0f), row = tile_side + line_height + em * 0.9f;
        const auto rows = (found.size() + columns - 1) / columns;
        if (rows > 0 && ImGui::BeginChild("##materials", {room, (std::min)(static_cast<float>(rows) * row, em * 18.0f)})) {
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0.0f, 0.0f});
            ImGuiListClipper clipper;
            clipper.Begin(static_cast<int>(rows), row);
            while (clipper.Step())
                for (int r = clipper.DisplayStart; r < clipper.DisplayEnd; ++r) {
                    const auto start = ImGui::GetCursorPos();
                    for (std::size_t c = 0; c < columns; ++c) {
                        const auto i = static_cast<std::size_t>(r) * columns + c;
                        if (i >= found.size()) break;
                        const auto& item = *found[i];
                        ImGui::SetCursorPos({start.x + static_cast<float>(c) * cell, start.y});
                        ImGui::PushID(item.source.c_str());
                        const bool pressed = ImGui::InvisibleButton("##one", {cell - 2.0f, row - 2.0f});
                        const auto ta = ImGui::GetItemRectMin(), tb = ImGui::GetItemRectMax();
                        auto* inside = ImGui::GetWindowDrawList();
                        draw_tile(*inside, ta, tb, same && core::fold_case(item.source) == low, ImGui::IsItemHovered());
                        const ImVec2 place{std::floor(ta.x + (cell - 2.0f - tile_side) * 0.5f), ta.y + em * 0.3f};
                        draw_ball(*inside, item.error.empty() ? ball("tile:" + item.source, item.source, item.patch, item.key, item.picture, tile_side, false) : ImTextureID{}, place, tile_side);
                        centred_text(*inside, item.name, ta.x + em * 0.2f, cell - 2.0f - em * 0.4f, tb.y - line_height - 1.0f, ImGui::GetColorU32(item.error.empty() ? ImGuiCol_Text : ImGuiCol_TextDisabled));
                        if (pressed) {
                            take(item.source);
                            ImGui::CloseCurrentPopup();
                        }
                        ImGui::PopID();
                    }
                    ImGui::SetCursorPos(start);
                    ImGui::Dummy({room, row});
                }
            clipper.End();
            ImGui::PopStyleVar();
        }
        if (rows > 0) ImGui::EndChild();
        ImGui::EndPopup();
    }
    ImGui::PopID();
    return changed;
}

// ---- The window -------------------------------------------------------------

void MaterialWindow::draw_window() {
    if (!window_open_) return;
    ui::dockable_next_window();
    ImGui::SetNextWindowSize({460.0f, 720.0f}, ImGuiCond_FirstUseEver);
    const std::string title = std::string(tr("Materials")) + window_id;
    if (!ImGui::Begin(title.c_str(), &window_open_)) {
        ImGui::End();
        return;
    }
    if (!frame_.project) {
        look::empty_state(look::Icon::folder, tr("No project is open."), tr("Its materials will be here."));
        ImGui::End();
        return;
    }
    toolbar();
    if (!message_.empty()) {
        if (message_error_) look::note(look::Icon::error, message_.c_str(), look::Tone::bad);
        else look::hint(message_.c_str());
    }
    const float em = ImGui::GetFontSize();
    if (!listed_) {
        look::hint(tr("Reading the materials..."));
    } else if (listing_.items.empty()) {
        ImGui::Dummy({0.0f, em * 0.5f});
        ui::wrapped_text(tr("No materials yet. What to begin with?"));
        ImGui::Dummy({0.0f, em * 0.3f});
        presets(ImGui::GetContentRegionAvail().x);
    } else {
        if (!find(chosen_)) chosen_ = listing_.items.front().source;
        const auto room = ImGui::GetContentRegionAvail();
        // Beside each other when there is room, else one above the other.
        if (room.x >= em * 48.0f) {
            const float width = std::floor((std::min)(room.x * 0.5f, room.x - em * 26.0f));
            ImGui::BeginChild("##materials_left", {width, room.y});
            gallery(ImGui::GetContentRegionAvail().y);
            ImGui::EndChild();
            ImGui::SameLine(0.0f, em);
        } else {
            gallery(std::floor(room.y * 0.42f));
            ImGui::Separator();
        }
        if (ImGui::BeginChild("##material", {0.0f, 0.0f}))
            if (auto* item = find(chosen_)) details(*item);
        ImGui::EndChild();
    }
    ImGui::End();
}

void MaterialWindow::toolbar() {
    const char* label = tr("New");
    const look::ButtonLook how{.menu = true};
    const float width = look::button_width(look::Icon::plus, label, how);
    ImGui::SetNextItemWidth((std::max)(ImGui::GetFontSize() * 5.0f, ImGui::GetContentRegionAvail().x - width - ImGui::GetStyle().ItemSpacing.x));
    look::search_field("##materials_search", tr("Find a material"), search_, sizeof search_);
    ImGui::SameLine();
    if (look::button(look::Icon::plus, label, how)) ImGui::OpenPopup("##new_material_from");
    if (ImGui::BeginPopup("##new_material_from")) {
        presets(ImGui::GetFontSize() * 31.0f);
        ImGui::EndPopup();
    }
}

void MaterialWindow::presets(const float room) {
    const float em = ImGui::GetFontSize();
    const int columns = std::clamp(static_cast<int>(room / (em * 6.0f)), 1, 7);
    const float cell = std::floor((std::min)(room / static_cast<float>(columns), em * 8.0f));
    const float side = std::floor(cell - em * 1.4f), height = side + ImGui::GetTextLineHeight() + em * 1.1f;
    const auto start = ImGui::GetCursorPos();
    auto* list = ImGui::GetWindowDrawList();
    const auto& all = material_presets();
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto r = static_cast<float>(i / static_cast<std::size_t>(columns)), c = static_cast<float>(i % static_cast<std::size_t>(columns));
        ImGui::SetCursorPos({start.x + c * cell, start.y + r * height});
        ImGui::PushID(static_cast<int>(i));
        const bool pressed = ImGui::InvisibleButton("##preset", {cell - 2.0f, height - 2.0f});
        const auto a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
        draw_tile(*list, a, b, false, ImGui::IsItemHovered());
        draw_ball(*list, ball(std::string("preset:") + all[i].name, "Materials/" + std::string(all[i].name), all[i].patch, core::hash64(all[i].name), {}, side, false),
                  {std::floor(a.x + (cell - side) * 0.5f), a.y + em * 0.4f}, side);
        centred_text(*list, tr(all[i].name), a.x, cell - 2.0f, b.y - ImGui::GetTextLineHeight() - em * 0.25f, ImGui::GetColorU32(ImGuiCol_Text));
        ImGui::PopID();
        if (pressed && create(all[i])) ImGui::CloseCurrentPopup();
    }
}

void MaterialWindow::gallery(const float height) {
    std::vector<std::size_t> found;
    for (std::size_t i = 0; i < listing_.items.size(); ++i)
        if (names(listing_.items[i].name, search_)) found.push_back(i);
    const float em = ImGui::GetFontSize();
    const float line = ImGui::GetTextLineHeight();
    const auto columns_of = [&](const float room) { return (std::max)(1, static_cast<int>(room / (em * 6.2f))); };
    const float room = ImGui::GetContentRegionAvail().x;
    // As high as its rows, up to `height`.
    const float cell_first = std::floor(room / static_cast<float>(columns_of(room)));
    const float side_first = std::floor((std::min)(cell_first - em * 1.2f, em * 6.4f));
    const float row_first = side_first + line + em * 1.1f;
    const auto rows_first = (found.size() + static_cast<std::size_t>(columns_of(room)) - 1) / static_cast<std::size_t>(columns_of(room));
    const float needed = (std::max)(static_cast<float>(rows_first) * row_first, row_first) + 2.0f;
    if (!ImGui::BeginChild("##materials_gallery", {0.0f, (std::min)(needed, height)})) {
        ImGui::EndChild();
        return;
    }
    if (found.empty()) look::hint(tr("No such material."));
    const float inside = ImGui::GetContentRegionAvail().x; // narrower by the scrollbar
    const int columns = columns_of(inside);
    const float cell = std::floor(inside / static_cast<float>(columns));
    const float side = std::floor((std::min)(cell - em * 1.2f, em * 6.4f)), row_height = side + line + em * 1.1f;
    const int rows = static_cast<int>((found.size() + static_cast<std::size_t>(columns) - 1) / static_cast<std::size_t>(columns));
    // Opened from elsewhere: its tile comes into sight.
    if (scroll_) {
        for (std::size_t i = 0; i < found.size(); ++i) {
            if (listing_.items[found[i]].source != chosen_) continue;
            scroll_ = false;
            const float top = static_cast<float>(i / static_cast<std::size_t>(columns)) * row_height, high = ImGui::GetWindowHeight();
            if (top < ImGui::GetScrollY() || top + row_height > ImGui::GetScrollY() + high) ImGui::SetScrollY((std::max)(0.0f, top - (high - row_height) * 0.5f));
            break;
        }
    }
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0.0f, 0.0f});
    ImGuiListClipper clipper;
    clipper.Begin(rows, row_height);
    while (clipper.Step())
        for (int r = clipper.DisplayStart; r < clipper.DisplayEnd; ++r) {
            const auto start = ImGui::GetCursorPos();
            for (int c = 0; c < columns; ++c) {
                const auto i = static_cast<std::size_t>(r) * static_cast<std::size_t>(columns) + static_cast<std::size_t>(c);
                if (i >= found.size()) break;
                if (found[i] >= listing_.items.size()) continue; // one was just deleted by its menu
                ImGui::SetCursorPos({start.x + static_cast<float>(c) * cell, start.y});
                tile(listing_.items[found[i]], {cell - 2.0f, row_height - 2.0f}, side);
            }
            ImGui::SetCursorPos(start);
            ImGui::Dummy({inside, row_height});
        }
    clipper.End();
    ImGui::PopStyleVar();
    ImGui::EndChild();
}

void MaterialWindow::tile(MaterialItem& item, const ImVec2 size, const float side) {
    const float em = ImGui::GetFontSize();
    ImGui::PushID(item.source.c_str());
    if (ImGui::InvisibleButton("##tile", size)) chosen_ = item.source;
    const auto a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    const bool hovered = ImGui::IsItemHovered();
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) chosen_ = item.source;
    drag_source(item);
    const bool wide_name = ImGui::CalcTextSize(item.name.c_str()).x > size.x - em * 0.5f;
    if (hovered && wide_name && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("%s", item.name.c_str());
    auto* list = ImGui::GetWindowDrawList();
    draw_tile(*list, a, b, item.source == chosen_, hovered);
    const ImVec2 at{std::floor(a.x + (size.x - side) * 0.5f), a.y + em * 0.4f};
    draw_ball(*list, item.error.empty() ? ball("tile:" + item.source, item.source, item.patch, item.key, item.picture, side, false) : ImTextureID{}, at, side);
    if (!item.error.empty()) {
        const auto mark = ImGui::CalcTextSize("!");
        list->AddText({at.x + (side - mark.x) * 0.5f, at.y + (side - mark.y) * 0.5f}, ImGui::GetColorU32(error_colour), "!");
    }
    centred_text(*list, item.name, a.x + em * 0.25f, size.x - em * 0.5f, b.y - ImGui::GetTextLineHeight() - em * 0.25f,
                 item.error.empty() ? ImGui::GetColorU32(ImGuiCol_Text) : ImGui::GetColorU32(error_colour));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {em * 0.5f, em * 0.35f});
    const bool menu = ImGui::BeginPopupContextItem("##menu");
    if (menu) {
        tile_menu(item); // it may take the item away: nothing of it after this
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
    ImGui::PopID();
}

void MaterialWindow::tile_menu(MaterialItem& item) {
    // A texture's own goes by the texture's name.
    if (item.picture.empty() && ImGui::MenuItem(tr("Rename"))) {
        chosen_ = item.source;
        name_focus_ = true;
    }
    const bool duplicate = item.error.empty() && ImGui::MenuItem(tr("Duplicate"));
    if (ImGui::MenuItem(tr("Show in Explorer"))) show_in_explorer(content_path(content(), item.source));
    ImGui::Separator();
    const bool gone = ImGui::MenuItem(tr("Delete"));
    if (duplicate) copy(item);
    else if (gone) remove(item);
}

void MaterialWindow::drag_source(const MaterialItem& item) {
    if (!item.error.empty() || !ImGui::BeginDragDropSource()) return;
    ImGui::SetDragDropPayload(material_payload, item.source.data(), item.source.size());
    const float side = ImGui::GetFontSize() * 3.4f;
    const auto at = ImGui::GetCursorScreenPos();
    ImGui::Dummy({side, side});
    draw_ball(*ImGui::GetWindowDrawList(), ball("drag", item.source, item.patch, item.key, item.picture, side, true), at, side);
    ImGui::SameLine();
    ImGui::BeginGroup();
    ImGui::TextUnformatted(item.name.c_str());
    const bool over = over_frame_ + 2 >= ImGui::GetFrameCount();
    if (over && !target_.why.empty()) {
        ImGui::TextColored(error_colour, "%s", target_.why.c_str());
    } else {
        ImGui::TextDisabled("%s", over && target_.found() ? target_line().c_str() : tr("Drag it onto a model"));
        if (over && target_.found()) ImGui::TextDisabled("%s", target_.figure ? tr("Ctrl: the whole figure") : tr("Ctrl: the whole model"));
    }
    ImGui::EndGroup();
    ImGui::EndDragDropSource();
}

std::string MaterialWindow::target_line() const {
    if (target_.figure) {
        const auto* object = target_.key && frame_.world ? frame_.world->find(*target_.key) : nullptr;
        return (object ? World::label(*object) + ": " : std::string()) + target_.face.value_or(std::string());
    }
    return source_file(target_.model.empty() ? target_.file.str() : target_.model) + ": " + part_label(target_.selector);
}

// ---- The chosen one ---------------------------------------------------------

void MaterialWindow::details(MaterialItem& item) {
    const float em = ImGui::GetFontSize();
    if (draft_.source != item.source || draft_.text != item.text) draft_ = {item.source, item.text, item.patch};
    if (name_of_ != item.source) {
        put(name_, sizeof name_, item.name);
        name_of_ = item.source;
    }
    // The ball, its name beside it; the first properties under the name.
    const float room = ImGui::GetContentRegionAvail().x;
    const float side = std::floor(std::clamp(room * 0.32f, em * 6.0f, em * 13.0f));
    const auto at = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##ball", {side, side});
    if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    drag_source(item);
    const auto key = draft_.patch == item.patch ? item.key : core::hash64(formats::write_material(draft_.patch), item.key);
    draw_ball(*ImGui::GetWindowDrawList(),
              item.error.empty() ? ball("big", item.source, draft_.patch, key, item.picture, side, true) : ImTextureID{}, at, side);
    ImGui::SameLine(0.0f, em);
    ImGui::BeginGroup();
    if (item.picture.empty()) {
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (std::exchange(name_focus_, false)) ImGui::SetKeyboardFocusHere();
        ImGui::InputText("##material_name", name_, sizeof name_);
        if (ImGui::IsItemDeactivatedAfterEdit()) {
            if (item.name != name_) rename(std::string(item.source), name_);
            put(name_, sizeof name_, item.name);
            name_of_ = item.source;
        }
    } else {
        ui::wrapped_text(item.name.c_str());
        look::hint(trf("The material of %s", source_file(item.picture).c_str()).c_str());
    }
    if (!item.error.empty()) {
        look::note(look::Icon::error, item.error.c_str(), look::Tone::bad);
        if (look::button(look::Icon::folder, tr("Show in Explorer"))) show_in_explorer(content_path(content(), item.source));
        ImGui::EndGroup();
        return;
    }
    // Its colour, and the picture under it.
    const float width = ImGui::GetContentRegionAvail().x;
    colour<4>("##colour", draft_.patch.base_color_factor, width);
    slot("##picture", draft_.patch.base_color, true, width);
    ImGui::EndGroup();
    ImGui::Dummy({0.0f, em * 0.2f});
    main_fields();
    if (frame_.frame && frame_.frame->rts_shading) look::hint(tr("RTS's own light shows only the colour."));
    if (look::begin_card("material_more", tr("More##material"), look::Icon::sliders, false)) more_fields();
    look::end_card();
    where_used(item);
    // Written once the mouse (or the keyboard) is done with it.
    if (draft_.patch != item.patch && !ImGui::IsAnyItemActive()) commit_draft(item);
}

void MaterialWindow::main_fields() {
    auto& p = draft_.patch;
    if (!look::begin_form("material_main")) return;
    const bool packed = p.orm.has_value();
    number(tr("Roughness"), p.roughness, 1.0f, 0.0f, 1.0f, "%.2f");
    number(tr("Metallic"), p.metallic, packed || p.metallic_map ? 1.0f : 0.0f, 0.0f, 1.0f, "%.2f");
    slot_row(tr("Relief"), "##normal", p.normal);
    if (p.normal) number(tr("Relief's strength"), p.normal_strength, 1.0f, 0.0f, 2.0f, "%.2f");
    look::end_form();
}

void MaterialWindow::more_fields() {
    auto& p = draft_.patch;
    if (!look::begin_form("material_more")) return;
    const auto map = [&](const char* label, const char* id, std::optional<formats::MaterialMap>& place) {
        slot_row(label, id, place);
    };
    if (p.normal) {
        look::form_row(tr("Green points down (DirectX)"));
        bool down = p.normal_y == formats::NormalY::down;
        if (ImGui::Checkbox("##normal_down", &down)) p.normal_y = down ? formats::NormalY::down : formats::NormalY::up;
    }
    map(tr("Roughness map"), "##roughness_map", p.roughness_map);
    map(tr("Metallic map"), "##metallic_map", p.metallic_map);
    map(tr("Occlusion map"), "##ao_map", p.ao_map);
    map(tr("All three in one (ORM)"), "##orm", p.orm);
    if (p.orm) {
        look::form_row(tr("Its channels"));
        int layout = static_cast<int>(p.layout.value_or(formats::OrmLayout::orm));
        const char* layouts[] = {"glTF: ORM", "MRAO", "Unity HDRP"};
        if (ImGui::Combo("##layout", &layout, layouts, 3)) p.layout = static_cast<formats::OrmLayout>(layout);
    }
    if (p.orm || p.ao_map) number(tr("Occlusion"), p.ao_strength, 1.0f, 0.0f, 1.0f, "%.2f");
    look::form_row(tr("Emission"));
    {
        // Black: none.
        auto glow = p.emissive_factor ? p.emissive_factor : std::optional(std::array<float, 3>{0.0f, 0.0f, 0.0f});
        const auto before = glow;
        colour<3>("##glow", glow, ImGui::GetContentRegionAvail().x);
        if (glow != before) p.emissive_factor = glow;
    }
    const bool glows = p.emissive || (p.emissive_factor && *p.emissive_factor != std::array<float, 3>{0.0f, 0.0f, 0.0f});
    if (glows) {
        number(tr("Glow strength"), p.emissive_strength, 1.0f, 0.0f, 100.0f, "%.1f", ImGuiSliderFlags_Logarithmic);
        map(tr("Emission map"), "##emissive", p.emissive);
    }
    number(tr("Reflection"), p.specular, 1.0f, 0.0f, 1.0f, "%.2f");
    number(tr("Reflection straight on"), p.reflectance, 0.04f, 0.0f, 0.16f, "%.3f");
    map(tr("Height map"), "##height", p.height);
    if (p.height) {
        std::optional<float> depth = p.height_scale.value_or(0.01f) * 100.0f;
        const auto before = depth;
        number(tr("Its depth, cm"), depth, 1.0f, 0.0f, 10.0f, "%.1f");
        if (depth != before) p.height_scale = *depth * 0.01f;
    }
    look::form_row(tr("Transparency"));
    {
        int mode = p.alpha_mode ? static_cast<int>(*p.alpha_mode) + 1 : 0;
        const char* modes[] = {tr("as the model has it"), tr("solid"), tr("cut out"), tr("see-through")};
        if (ImGui::Combo("##alpha", &mode, modes, 4)) {
            if (mode == 0) p.alpha_mode.reset();
            else p.alpha_mode = static_cast<formats::AlphaMode>(mode - 1);
            if (mode == 3 && !p.base_color_factor) p.base_color_factor = std::array<float, 4>{1.0f, 1.0f, 1.0f, 0.5f};
        }
    }
    if (p.alpha_mode == formats::AlphaMode::blend) {
        auto factor = p.base_color_factor.value_or(std::array<float, 4>{1.0f, 1.0f, 1.0f, 1.0f});
        std::optional<float> alpha = factor[3];
        number(tr("Density"), alpha, 1.0f, 0.0f, 1.0f, "%.2f");
        if (*alpha != factor[3]) {
            factor[3] = *alpha;
            p.base_color_factor = factor;
        }
    }
    if (p.alpha_mode == formats::AlphaMode::mask) number(tr("Cut below"), p.alpha_cutoff, 0.3f, 0.0f, 1.0f, "%.2f");
    look::end_form();
}

std::size_t MaterialWindow::figures_with(const std::string& source) {
    if (!frame_.world || !frame_.world->active()) return 0;
    auto& world = *frame_.world;
    if (figures_seen_ == world.revision() && figures_of_ == source) return figures_;
    figures_seen_ = world.revision();
    figures_of_ = source;
    figures_ = 0;
    for (const auto& key : world.scenes()) {
        auto* s = world.loaded(key) ? world.scene(key) : nullptr;
        if (!s) continue;
        for (const auto* object : s->ordered()) {
            const auto* block = object->get<scene::Block>();
            for (std::size_t i = 0; block && i < scene::face_count(*block); ++i) {
                if (scene::face_look(*block, i)->material.path != source) continue;
                ++figures_;
                break;
            }
        }
    }
    return figures_;
}

void MaterialWindow::where_used(MaterialItem& item) {
    look::section(tr("On the models"), look::Icon::cube);
    const auto figures = figures_with(item.source);
    if (figures > 0) ui::wrapped_text(trf("Figures on the tiles read: %zu", figures).c_str());
    if (figures > 0 && item.uses.empty()) return;
    if (item.uses.empty()) {
        look::hint(tr("Nowhere yet: drag the ball onto a model."));
        return;
    }
    const float cross = look::button_width(look::Icon::close, "##off", {.quiet = true});
    std::optional<MaterialUse> gone;
    int number = 0;
    for (const auto& use : item.uses) {
        ImGui::PushID(number++);
        const float room = ImGui::GetContentRegionAvail().x - cross - ImGui::GetStyle().ItemSpacing.x;
        ImGui::AlignTextToFramePadding();
        const auto line = source_file(use.model) + ": " + part_label(use.part);
        const auto shown = cut_to(line, room);
        ImGui::TextUnformatted(shown.c_str());
        if (shown != line && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", line.c_str());
        ImGui::SameLine(ImGui::GetCursorPosX() + room + ImGui::GetStyle().ItemSpacing.x);
        if (look::button(look::Icon::close, "##off", {.quiet = true})) gone = use;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Take it off"));
        ImGui::PopID();
    }
    if (gone) take_off(*gone);
}

void MaterialWindow::number(const char* label, std::optional<float>& value, const float otherwise, const float low, const float high, const char* format,
                            const int flags) {
    look::form_row(label);
    float now = value.value_or(otherwise);
    ImGui::PushID(label);
    if (ImGui::SliderFloat("##value", &now, low, high, format, ImGuiSliderFlags_AlwaysClamp | flags)) value = now;
    ImGui::PopID();
}

template <std::size_t N>
void MaterialWindow::colour(const char* id, std::optional<std::array<float, N>>& value, const float width) {
    std::array<float, N> linear;
    if (value) linear = *value;
    else linear.fill(1.0f);
    ImVec4 shown{shown_of(linear[0]), shown_of(linear[1]), shown_of(linear[2]), 1.0f};
    ImGui::PushID(id);
    if (ImGui::ColorButton("##swatch", shown, ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoDragDrop, {width, ImGui::GetFrameHeight()}))
        ImGui::OpenPopup("##colour");
    if (ImGui::BeginPopup("##colour")) {
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 15.0f);
        if (ImGui::ColorPicker3("##picker", &shown.x, ImGuiColorEditFlags_NoSidePreview | ImGuiColorEditFlags_NoSmallPreview)) {
            const float rgb[] = {shown.x, shown.y, shown.z};
            for (std::size_t k = 0; k < 3; ++k) linear[k] = linear_of(rgb[k]);
            value = linear;
        }
        ImGui::EndPopup();
    }
    ImGui::PopID();
}

// A map's row in a form: its label at the middle of the slot, which is higher than a field.
void MaterialWindow::slot_row(const char* label, const char* id, std::optional<formats::MaterialMap>& map) {
    const float top = ImGui::GetCursorPosY();
    ImGui::SetCursorPosY(top + std::floor((slot_height() - ImGui::GetFrameHeight()) * 0.5f));
    look::form_row(label);
    ImGui::SetCursorPosY(top);
    slot(id, map, false, ImGui::GetContentRegionAvail().x);
}

float MaterialWindow::slot_height() { return std::floor(ImGui::GetFrameHeight() * 1.35f); }

void MaterialWindow::slot(const char* id, std::optional<formats::MaterialMap>& map, const bool picture, const float width) {
    const float em = ImGui::GetFontSize();
    const float height = slot_height();
    ImGui::PushID(id);
    if (ImGui::InvisibleButton("##slot", {(std::max)(width, em * 3.0f), height})) {
        image_search_[0] = '\0';
        ImGui::OpenPopup("##pick");
    }
    const auto a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    auto* list = ImGui::GetWindowDrawList();
    const auto& style = ImGui::GetStyle();
    list->AddRectFilled(a, b, ImGui::GetColorU32(ImGui::IsItemHovered() ? ImGuiCol_FrameBgHovered : ImGuiCol_FrameBg), style.FrameRounding);
    if (style.FrameBorderSize > 0.0f) list->AddRect(a, b, ImGui::GetColorU32(ImGuiCol_Border), style.FrameRounding, 0, style.FrameBorderSize);
    float x = a.x + style.FramePadding.x;
    std::string text = picture ? (map ? tr("plain colour") : tr("the model's own picture")) : tr("none");
    bool missing = false;
    if (map && !map->path.empty()) {
        const auto source = project::rebased_path(map->path, source_folder(draft_.source), {});
        text = source_file(source);
        const auto low = core::fold_case(source);
        const auto known = std::find_if(listing_.images.begin(), listing_.images.end(), [&](const ImageItem& each) { return core::fold_case(each.source) == low; });
        missing = known == listing_.images.end();
        const float side = height - 6.0f;
        if (!missing)
            if (const auto texture = image(*known, side)) list->AddImageRounded(texture, {x, a.y + 3.0f}, {x + side, a.y + 3.0f + side}, {0.0f, 0.0f}, {1.0f, 1.0f}, IM_COL32_WHITE, 2.0f);
        x += side + style.ItemInnerSpacing.x;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", missing ? trf("%s is not in the project", source.c_str()).c_str() : source.c_str());
    }
    const char* open = look::glyph(look::Icon::chevron_down);
    const float arrow = ImGui::CalcTextSize(open).x, line = std::floor((a.y + b.y - ImGui::GetTextLineHeight()) * 0.5f);
    const auto shown = cut_to(text, b.x - x - arrow - style.FramePadding.x * 2.0f);
    list->AddText({x, line}, missing ? ImGui::GetColorU32(error_colour) : ImGui::GetColorU32(ImGuiCol_Text), shown.c_str());
    list->AddText({b.x - style.FramePadding.x - arrow, line}, ImGui::GetColorU32(ImGuiCol_TextDisabled), open);
    if (ImGui::IsPopupOpen("##pick")) {
        // Under its row as a list is, its right edge the row's; above it where there is more room.
        const auto* viewport = ImGui::GetMainViewport();
        const float gap = 2.0f, around = ImGui::GetFrameHeightWithSpacing() + style.WindowPadding.y * 2.0f + gap * 2.0f;
        const float under = viewport->WorkPos.y + viewport->WorkSize.y - b.y - around, over = a.y - viewport->WorkPos.y - around;
        const bool above = under < em * 21.0f && over > under;
        picker_tall_ = std::floor(std::clamp(above ? over : under, em * 8.0f, em * 21.0f));
        ImGui::SetNextWindowPos({b.x, above ? a.y - gap : b.y + gap}, ImGuiCond_Always, {1.0f, above ? 1.0f : 0.0f});
    }
    if (ImGui::BeginPopup("##pick")) {
        picker(map, picture);
        ImGui::EndPopup();
    }
    ImGui::PopID();
}

void MaterialWindow::picker(std::optional<formats::MaterialMap>& map, const bool picture) {
    const float em = ImGui::GetFontSize();
    const float room = em * 27.0f;
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    ImGui::SetNextItemWidth(room);
    ImGui::InputTextWithHint("##find_image", tr("Find an image"), image_search_, sizeof image_search_);
    // Without an image first, then the project's.
    const std::size_t special = image_search_[0] != '\0' ? 0 : picture ? 2 : 1;
    std::vector<const ImageItem*> found;
    for (const auto& each : listing_.images)
        if (names(each.source, image_search_)) found.push_back(&each);
    if (ImGui::BeginChild("##images", {room, picker_tall_})) {
        const float inside = ImGui::GetContentRegionAvail().x;
        constexpr std::size_t columns = 4;
        const float cell = std::floor(inside / static_cast<float>(columns)), side = std::floor(cell - em * 1.0f), row_height = side + ImGui::GetTextLineHeight() + em * 0.9f;
        const auto count = special + found.size();
        if (count == 0) ui::wrapped_hint(tr("No such image in the project."));
        const auto low = map ? core::fold_case(project::rebased_path(map->path, source_folder(draft_.source), {})) : std::string();
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0.0f, 0.0f});
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>((count + columns - 1) / columns), row_height);
        while (clipper.Step())
            for (int r = clipper.DisplayStart; r < clipper.DisplayEnd; ++r) {
                const auto start = ImGui::GetCursorPos();
                for (std::size_t c = 0; c < columns; ++c) {
                    const auto i = static_cast<std::size_t>(r) * columns + c;
                    if (i >= count) break;
                    ImGui::SetCursorPos({start.x + static_cast<float>(c) * cell, start.y});
                    ImGui::PushID(static_cast<int>(i));
                    const bool pressed = ImGui::InvisibleButton("##image", {cell - 2.0f, row_height - 2.0f});
                    const auto a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
                    auto* list = ImGui::GetWindowDrawList();
                    const ImVec2 at{std::floor(a.x + (cell - 2.0f - side) * 0.5f), a.y + em * 0.3f};
                    const auto text = ImGui::GetColorU32(ImGuiCol_Text);
                    if (i < special) {
                        // Plain colour (the colour itself), or the model's own picture; for a map: none.
                        const bool plain = picture && i == 0;
                        draw_tile(*list, a, b, plain ? map && map->path.empty() : !map, ImGui::IsItemHovered());
                        const ImVec2 corner{at.x + side, at.y + side};
                        if (plain) {
                            const auto factor = draft_.patch.base_color_factor.value_or(std::array<float, 4>{1.0f, 1.0f, 1.0f, 1.0f});
                            list->AddRectFilled(at, corner, ImGui::GetColorU32(ImVec4{shown_of(factor[0]), shown_of(factor[1]), shown_of(factor[2]), 1.0f}), 4.0f);
                        } else {
                            list->AddRect(at, corner, ImGui::GetColorU32(ImGuiCol_Border), 4.0f);
                            if (!picture) list->AddLine({at.x + side * 0.3f, at.y + side * 0.7f}, {at.x + side * 0.7f, at.y + side * 0.3f}, ImGui::GetColorU32(ImGuiCol_TextDisabled), 1.5f);
                        }
                        centred_text(*list, plain ? tr("plain colour") : picture ? tr("the model's own") : tr("none"), a.x, cell - 2.0f, b.y - ImGui::GetTextLineHeight() - 1.0f, text);
                        if (pressed) {
                            if (plain) map = formats::MaterialMap{};
                            else map.reset();
                            ImGui::CloseCurrentPopup();
                        }
                    } else {
                        const auto& item = *found[i - special];
                        draw_tile(*list, a, b, !low.empty() && core::fold_case(item.source) == low, ImGui::IsItemHovered());
                        if (const auto texture = image(item, side)) list->AddImage(texture, at, {at.x + side, at.y + side});
                        else list->AddRectFilled(at, {at.x + side, at.y + side}, ImGui::GetColorU32(ImGuiCol_FrameBg), 4.0f);
                        const auto name = source_file(item.source);
                        centred_text(*list, cut_middle(name.substr(0, name.rfind('.')), cell - 6.0f), a.x, cell - 2.0f, b.y - ImGui::GetTextLineHeight() - 1.0f, text);
                        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("%s", item.source.c_str());
                        if (pressed) {
                            take_image(map, item.source, picture);
                            ImGui::CloseCurrentPopup();
                        }
                    }
                    ImGui::PopID();
                }
                ImGui::SetCursorPos(start);
                ImGui::Dummy({inside, row_height});
            }
        clipper.End();
        ImGui::PopStyleVar();
    }
    ImGui::EndChild();
}

void MaterialWindow::take_image(std::optional<formats::MaterialMap>& map, const std::string& source, const bool picture) {
    auto& p = draft_.patch;
    // A picture of a set, for a material without maps: the set whole.
    const bool bare = picture && !p.orm && !p.ao_map && !p.roughness_map && !p.metallic_map && !p.normal && !p.emissive && !p.height;
    const auto had = p.base_color_factor;
    map = formats::MaterialMap{.path = project::rebased_path(source, {}, source_folder(draft_.source)), .from = draft_.source};
    if (picture && had) {
        // Its own colours: the plain colour's is not laid over them.
        p.base_color_factor = std::array<float, 4>{1.0f, 1.0f, 1.0f, (*had)[3]};
    }
    if (&map == &p.roughness_map) p.roughness = 1.0f; // the map as it is
    if (&map == &p.metallic_map) p.metallic = 1.0f;
    if (&map == &p.orm) p.roughness = p.metallic = 1.0f;
    if (&map == &p.emissive && !p.emissive_factor) p.emissive_factor = std::array<float, 3>{1.0f, 1.0f, 1.0f};
    if (!bare) return;
    if (const auto more = take_map_set(p, map_set(source, listing_.images), draft_.source)) set_taken_ = trf("Taken with it: %zu more maps", more);
}

// ---- The drop onto a model's part --------------------------------------------

namespace {

// A part's own picture as the game finds it: beside the model, in the
// route's TEXTURES, in GLOBAL's (in summer, by day).
assets::PreviewMap own_picture(const core::Vfs& vfs, const core::VirtualPath& model, const std::string& image) {
    std::vector<core::VirtualPath> places;
    const auto add = [&](const std::optional<core::VirtualPath>& path) {
        if (path) places.push_back(*path);
    };
    add(model.parent().resolve(image));
    const auto& text = model.str();
    if (core::fold_case(text.substr(0, 7)) == "routes/")
        if (const auto slash = text.find('/', 7); slash != std::string::npos) add(core::VirtualPath::parse(text.substr(0, slash) + "/TEXTURES/" + image));
    add(core::VirtualPath::parse("GLOBAL/TEXTURES/" + image));
    for (const auto& place : places) {
        if (!assets::exists(vfs, place)) continue;
        const auto found = assets::load_texture_image(vfs, place);
        if (!found.ok()) return {};
        return preview_of(*found.image);
    }
    return {};
}

} // namespace

std::optional<glm::mat4> MaterialWindow::placed(const ObjectKey& key) const {
    const auto pose = frame_.world ? frame_.world->route_pose(key) : std::nullopt;
    if (!pose) return std::nullopt;
    const auto& origin = frame_.frame->edit_camera.origin;
    constexpr double tile = 2048.0;
    glm::mat4 m = glm::mat4_cast(pose->rotation);
    for (int k = 0; k < 3; ++k) m[k] *= pose->scale[k];
    m[3] = glm::vec4{static_cast<float>((pose->tile_x - origin.tile_x) * tile + pose->position.x - origin.x), static_cast<float>(pose->position.y - origin.y),
                     static_cast<float>((pose->tile_z - origin.tile_z) * tile + pose->position.z - origin.z), 1.0f};
    return m;
}

void MaterialWindow::new_drag() {
    ++ask_serial_; // an answer still under way is the last drag's
    asking_ = known_ = letting_go_ = false;
    target_ = {};
}

void MaterialWindow::over_picture(const std::string& source, const float x, const float y, const bool whole, const ImVec2 size) {
    dragged_ = source;
    over_x_ = x;
    over_y_ = y;
    over_whole_ = whole;
    over_frame_ = ImGui::GetFrameCount();
    laid_at_.reset();
    if (!asking_ && frame_.bridge->pick) {
        asking_ = true;
        const int serial = ++ask_serial_;
        const float rx = 3.0f / size.x, ry = 3.0f / size.y;
        frame_.bridge->pick(x - rx, y - ry, x + rx, y + ry, [this, serial](const PickResult& result) {
            if (serial != ask_serial_) return;
            asking_ = false;
            if (result.done) find_target(result);
        });
    }
    find_part();
}

void MaterialWindow::find_target(const PickResult& result) {
    const auto object = result.objects.empty() ? std::optional<PickedObject>() : std::optional(result.objects.front());
    if (known_ && object == target_.object) return; // as it was
    known_ = true;
    target_ = {.object = object};
    if (!object) {
        target_.why = tr("There is no model here");
        return;
    }
    auto* world = frame_.world;
    if (!world || !world->active() || !frame_.project) {
        target_.why = tr("The game shows another route, not the project's");
        return;
    }
    target_.key = world->by_uid(object->tile_x, object->tile_z, object->uid);
    auto* placed_object = target_.key ? world->find(*target_.key) : nullptr;
    if (placed_object && placed_object->get<scene::Block>() && onto_figure_) {
        target_.figure = true;
        target_.why = world->why_fixed(*target_.key);
        return;
    }
    const auto* model = placed_object ? placed_object->get<scene::Model>() : nullptr;
    const auto vfs = frame_.bridge->vfs ? frame_.bridge->vfs() : nullptr;
    if (!model || !vfs) {
        target_.why = tr("This takes no material");
        return;
    }
    const auto at = assets::ContentResolver(vfs).resolve(assets::AssetKind::shape, model->file.path, {.route_name = frame_.project->id});
    if (!at.found()) {
        target_.why = tr("The model's file is not there");
        return;
    }
    target_.file = *at.resolved_path;
    // The project's own: its source lies in Content/.
    if (const auto route = core::VirtualPath::parse("ROUTES/" + frame_.project->id); route && target_.file.is_within(*route) && target_.file.str().size() > route->str().size()) {
        auto source = target_.file.str().substr(route->str().size() + 1);
        std::error_code ec;
        if (fs::is_regular_file(content_path(content(), source), ec)) target_.model = std::move(source);
    }
    if (target_.model.empty()) target_.why = tr("The model is not the project's");
}

void MaterialWindow::find_part() {
    if (known_ && target_.figure) {
        target_.face = target_.why.empty() ? onto_figure_(*target_.key, over_x_, over_y_, over_whole_, dragged_, false) : std::nullopt;
        return;
    }
    if (ready(look_read_)) {
        look_ = look_read_.get();
        look_key_ = look_wanted_;
    }
    if (!known_ || !target_.key || target_.file.empty() || !target_.why.empty()) return;
    const auto vfs = frame_.bridge->vfs ? frame_.bridge->vfs() : nullptr;
    if (!vfs) return;
    const auto wanted = target_.file.key() + "|" + std::to_string(vfs->generation());
    if (look_key_ != wanted) {
        target_.part.reset();
        if (look_read_.valid()) return; // the one being read first
        look_wanted_ = wanted;
        look_read_ = std::async(std::launch::async, [vfs, file = target_.file]() -> std::shared_ptr<const Look> {
            auto look = std::make_shared<Look>();
            look->file = file;
            try {
                look->model = assets::load_msts_shape(*vfs, file).model;
                look->parts = assets::material_signatures(look->model);
            } catch (const std::exception& e) {
                look->model = {};
                look->model.error = e.what();
            }
            return look;
        });
        return;
    }
    if (!look_ || !look_->model.ok()) {
        target_.why = tr("The model does not read");
        return;
    }
    const auto& camera = frame_.frame->edit_camera;
    const auto stands = placed(*target_.key);
    if (!stands) return;
    const glm::mat4 back = glm::inverse(camera.view), into = glm::inverse(*stands);
    const float high = std::tan(camera.fov * 0.5f), wide = high * camera.aspect;
    std::optional<std::uint32_t> part;
    // The point itself, then round it (a thin rod the pick took).
    constexpr float round[][2] = {{0.0f, 0.0f}, {0.002f, 0.0f}, {-0.002f, 0.0f}, {0.0f, 0.003f}, {0.0f, -0.003f}};
    for (const auto& off : round) {
        const glm::vec3 along = glm::mat3(into) * (glm::mat3(back) * glm::vec3{((over_x_ + off[0]) * 2.0f - 1.0f) * wide, (1.0f - (over_y_ + off[1]) * 2.0f) * high, -1.0f});
        const glm::vec3 from{into * back[3]};
        part = assets::part_under(look_->model, {from.x, from.y, from.z}, {along.x, along.y, along.z});
        if (part) break;
    }
    if (!part) return;
    target_.part = part;
    if (over_whole_) target_.selector = {.all = true};
    else target_.selector = formats::stable_selector(look_->parts, *part);
}

void MaterialWindow::part_seen(const ImVec2 size) {
    if (ready(part_made_)) {
        auto made = part_made_.get();
        const auto& piece = made.picture;
        if (piece.width > 0 && frame_.bridge->picture)
            seen_ = Seen{.x = piece.x, .y = piece.y, .width = piece.width, .height = piece.height, .whole_width = made.whole_width, .whole_height = made.whole_height,
                         .texture = frame_.bridge->picture(made.key, piece.width, piece.height, piece.pixels), .key = made.key};
    }
    if (over_frame_ != ImGui::GetFrameCount()) return; // let go: nothing more is wanted
    const auto* item = find(dragged_);
    if (!item || !target_.part || !target_.why.empty() || !look_ || look_key_ != look_wanted_) return;
    const auto& camera = frame_.frame->edit_camera;
    const auto stands = placed(*target_.key);
    const auto vfs = frame_.bridge->vfs ? frame_.bridge->vfs() : nullptr;
    if (!stands || !vfs) return;
    // Not finer than 1280 across: it is there before the mouse goes on.
    const float scale = (std::min)(1.0f, 1280.0f / size.x);
    const auto width = static_cast<std::uint32_t>(std::lround(size.x * scale)), height = static_cast<std::uint32_t>(std::lround(size.y * scale));
    if (width == 0 || height == 0) return;
    assets::PartView view{.width = width, .height = height};
    {
        const glm::mat4 clip = glm::perspective(camera.fov, camera.aspect, 0.05f, 10000.0f) * camera.view * *stands;
        for (int c = 0; c < 4; ++c)
            for (int r = 0; r < 4; ++r) view.clip[static_cast<std::size_t>(c * 4 + r)] = clip[c][r];
        const glm::vec3 eye{glm::inverse(*stands) * glm::inverse(camera.view)[3]};
        view.eye = {eye.x, eye.y, eye.z};
        // The studio stands upright and turns with the camera: its x to the
        // picture's right, its z to the eye along the ground.
        const glm::mat3 rows = glm::transpose(glm::mat3(camera.view));
        const auto level = [](const glm::vec3 v, const glm::vec3 otherwise) {
            const glm::vec3 flat{v.x, 0.0f, v.z};
            return glm::length(flat) > 1e-3f ? glm::normalize(flat) : otherwise;
        };
        const auto right = level(rows[0], {1.0f, 0.0f, 0.0f});
        const auto towards = level(rows[2], level(-rows[1], {0.0f, 0.0f, 1.0f}));
        glm::mat3 turn{*stands};
        for (int c = 0; c < 3; ++c) turn[c] = glm::length(turn[c]) > 1e-9f ? glm::normalize(turn[c]) : turn[c];
        for (int c = 0; c < 3; ++c) {
            view.studio[static_cast<std::size_t>(c * 3)] = glm::dot(right, turn[c]);
            view.studio[static_cast<std::size_t>(c * 3 + 1)] = turn[c].y;
            view.studio[static_cast<std::size_t>(c * 3 + 2)] = glm::dot(towards, turn[c]);
        }
    }
    core::HashBuilder hash;
    hash.add(item->key).add(look_key_).add(std::uint64_t{over_whole_ ? 0xffffffffu : *target_.part}).add(std::uint64_t{width}).add(std::uint64_t{height});
    hash.add(std::string_view(reinterpret_cast<const char*>(view.clip.data()), sizeof view.clip));
    hash.add(std::string_view(reinterpret_cast<const char*>(view.studio.data()), sizeof view.studio));
    part_key_ = "part:" + hex(hash.digest()[0]);
    if (part_made_.valid() || (seen_ && seen_->key == part_key_)) return;
    std::vector<std::uint32_t> parts;
    if (over_whole_)
        for (std::uint32_t i = 0; i < look_->model.materials.size(); ++i) parts.push_back(i);
    else parts.push_back(*target_.part);
    const auto accent = ImGui::GetStyleColorVec4(ImGuiCol_CheckMark);
    const std::array<std::uint8_t, 3> outline{static_cast<std::uint8_t>(accent.x * 255.0f), static_cast<std::uint8_t>(accent.y * 255.0f), static_cast<std::uint8_t>(accent.z * 255.0f)};
    part_made_ = std::async(std::launch::async, [content = content(), source = item->source, patch = item->patch, maps = maps_, look = look_, parts = std::move(parts), view, vfs, outline,
                                                 key = part_key_] {
        PartMade made{.whole_width = view.width, .whole_height = view.height, .key = key};
        try {
            const auto material = read_preview(content, source, patch, *maps);
            std::vector<assets::PreviewMap> own;
            if (material.own_picture) {
                own.resize(look->model.materials.size());
                for (const auto part : parts)
                    if (const auto* drawn = look->model.materials[part].drawn_texture(); drawn && drawn->image < look->model.images.size())
                        own[part] = own_picture(*vfs, look->file, look->model.images[drawn->image]);
            }
            made.picture = assets::part_picture(look->model, parts, material, own, view, outline);
        } catch (const std::exception&) {
            made.picture = {}; // no memory for it: none shown
        }
        return made;
    });
}

void MaterialWindow::draw_seen(const ImVec2 pos, const ImVec2 size) {
    if (!seen_ || !frame_.bridge->picture) return;
    const auto now = std::chrono::steady_clock::now();
    if (seen_->key != part_key_) return;
    if (over_frame_ + 1 < ImGui::GetFrameCount() || !target_.part) {
        if (!laid_at_) return;
        // Laid: till the model comes back from the build, or the view moves on.
        const auto vfs = frame_.bridge->vfs ? frame_.bridge->vfs() : nullptr;
        if (vfs && vfs->generation() != laid_generation_ && !built_at_) built_at_ = now;
        if (frame_.frame->edit_camera.view != laid_view_ || now - *laid_at_ > std::chrono::seconds(12) || (built_at_ && now - *built_at_ > std::chrono::milliseconds(700))) {
            laid_at_.reset();
            return;
        }
    }
    const auto texture = frame_.bridge->picture(seen_->key, 0, 0, {});
    if (!texture) return;
    const float sx = size.x / static_cast<float>(seen_->whole_width), sy = size.y / static_cast<float>(seen_->whole_height);
    const ImVec2 a{pos.x + static_cast<float>(seen_->x) * sx, pos.y + static_cast<float>(seen_->y) * sy};
    ImGui::GetWindowDrawList()->AddImage(texture, a, {a.x + static_cast<float>(seen_->width) * sx, a.y + static_cast<float>(seen_->height) * sy});
}

bool MaterialWindow::let_go() {
    const bool loading = look_read_.valid() && target_.why.empty() && target_.key;
    if ((asking_ || !known_ || loading) && std::chrono::steady_clock::now() - let_go_at_ < std::chrono::seconds(5)) return false; // not known yet
    letting_go_ = false;
    if (target_.figure && target_.why.empty() && target_.face) {
        laid_ = onto_figure_(*target_.key, over_x_, over_y_, over_whole_, dragged_, true).has_value();
        return true;
    }
    if (!target_.why.empty() || !target_.part || target_.model.empty()) {
        say(target_.why.empty() ? std::string(tr("There is no model here")) : target_.why, true);
        laid_ = false;
        return true;
    }
    laid_ = lay(target_.model, target_.selector, dragged_);
    if (laid_) {
        const auto vfs = frame_.bridge->vfs ? frame_.bridge->vfs() : nullptr;
        laid_at_ = std::chrono::steady_clock::now();
        built_at_.reset();
        laid_generation_ = vfs ? vfs->generation() : 0;
        laid_view_ = frame_.frame->edit_camera.view;
    }
    return true;
}

// The tool's drag: what is under it, and whether it was laid there.
void MaterialWindow::held_answer() {
    auto answer = target_.figure ? mcp::object_value({{"figure", mcp::string_value(target_line())}})
                                 : mcp::object_value({{"model", mcp::string_value(target_.model.empty() ? target_.file.str() : target_.model)},
                                                      {"part", target_.part ? mcp::string_value(part_label(target_.selector)) : mcp::null_value()}});
    auto why = target_.why;
    if (why.empty() && !target_.found()) why = tr("There is no model here");
    if (held_->drop) {
        mcp::set_member(answer, "laid", mcp::boolean_value(laid_));
        if (!laid_ && why.empty()) why = message_;
    }
    if (!why.empty()) mcp::set_member(answer, "why", mcp::string_value(why));
    std::exchange(held_->reply, nullptr)(mcp::text_result(core::json5::write(answer, {.strict = true}), !why.empty()));
}

void MaterialWindow::draw_in_picture(const ImVec2 pos, const ImVec2 size) {
    if (!frame_.project || !frame_.frame || !frame_.bridge || !frame_.frame->edit_camera.valid || size.x < 1.0f || size.y < 1.0f) return;
    const int frame = ImGui::GetFrameCount();
    if (ImGui::BeginDragDropTarget()) {
        if (const auto* payload = ImGui::AcceptDragDropPayload(material_payload, ImGuiDragDropFlags_AcceptBeforeDelivery | ImGuiDragDropFlags_AcceptNoDrawDefaultRect)) {
            if (over_frame_ + 2 < frame) new_drag();
            const std::string source(static_cast<const char*>(payload->Data), static_cast<std::size_t>(payload->DataSize));
            const auto& io = ImGui::GetIO();
            over_picture(source, (io.MousePos.x - pos.x) / size.x, (io.MousePos.y - pos.y) / size.y, io.KeyCtrl, size);
            if (payload->IsDelivery()) {
                letting_go_ = true;
                let_go_at_ = std::chrono::steady_clock::now();
            }
        }
        ImGui::EndDragDropTarget();
    }
    if (held_) {
        const auto now = std::chrono::steady_clock::now();
        const bool late = now > held_->until;
        if (!letting_go_) {
            over_picture(held_->source, held_->x, held_->y, held_->whole, size);
            const bool known = known_ && (!target_.why.empty() || target_.found());
            if (held_->reply && (known || late)) {
                if (held_->drop) {
                    letting_go_ = true;
                    let_go_at_ = now;
                } else {
                    held_answer();
                }
            }
        } else {
            find_part();
            by_tool_ = true;
            const bool done = let_go();
            by_tool_ = false;
            if (done) held_answer();
        }
        if (held_ && !held_->reply && (late || held_->drop)) held_.reset();
    } else if (letting_go_) {
        find_part();
        (void)let_go();
    }
    part_seen(size);
    draw_seen(pos, size);
}

// ---- MCP --------------------------------------------------------------------

namespace {

mcp::json5::Value selector_value(const formats::PrimitiveSelector& part) {
    auto out = mcp::object_value();
    if (part.all) mcp::set_member(out, "all", mcp::boolean_value(true));
    if (part.name) mcp::set_member(out, "name", mcp::string_value(*part.name));
    if (part.image) mcp::set_member(out, "image", mcp::string_value(*part.image));
    if (part.matrix) mcp::set_member(out, "node", mcp::string_value(*part.matrix));
    if (part.index) mcp::set_member(out, "index", mcp::number_value(*part.index));
    return out;
}

std::string text_of(const mcp::json5::Value& args, const char* key) {
    const auto* value = args.find(key);
    return value && value->is_string() ? value->string : std::string();
}

bool flag_of(const mcp::json5::Value& args, const char* key) {
    const auto* value = args.find(key);
    return value && value->is_boolean() && value->boolean;
}

} // namespace

void MaterialWindow::add_tools(mcp::Endpoint& endpoint) {
    using mcp::object_schema;
    using mcp::typed_schema;
    const auto uses_of = [](const MaterialItem& item) {
        std::vector<mcp::json5::Value> uses;
        for (const auto& use : item.uses) uses.push_back(mcp::object_value({{"model", mcp::string_value(use.model)}, {"part", selector_value(use.part)}}));
        return mcp::array_value(std::move(uses));
    };
    const auto strict = [](const mcp::json5::Value& value) { return core::json5::write(value, {.strict = true}); };
    endpoint.add_tool({
        .name = "materials_list",
        .title = "The project's shared materials",
        .description = "The shared materials of the open project (docs/editor.md 3.1, \"Materials of their own\"): each one's file in Content/, its name, "
                       "the models' parts it lies on, why it does not read; and how many images there are for their maps (assets_find lists files).",
        .input_schema = object_schema({}),
        .changes = false,
        .call =
            [this, uses_of, strict](const mcp::json5::Value&, const mcp::Reply& reply) {
                if (!frame_.project) return reply(mcp::text_result("no project is open", true));
                list_now();
                std::vector<mcp::json5::Value> items;
                for (const auto& item : listing_.items) {
                    auto one = mcp::object_value({{"file", mcp::string_value(item.source)}, {"name", mcp::string_value(item.name)}, {"uses", uses_of(item)}});
                    if (!item.picture.empty()) mcp::set_member(one, "texture", mcp::string_value(item.picture));
                    if (!item.error.empty()) mcp::set_member(one, "error", mcp::string_value(item.error));
                    items.push_back(std::move(one));
                }
                reply(mcp::text_result(strict(mcp::object_value({{"materials", mcp::array_value(std::move(items))},
                                                                 {"images", mcp::number_value(static_cast<double>(listing_.images.size()))},
                                                                 {"window", mcp::boolean_value(window_open_)},
                                                                 {"chosen", mcp::string_value(chosen_)}}))));
            },
    });
    endpoint.add_tool({
        .name = "material_read",
        .title = "A shared material, or a model's parts",
        .description = "file: a shared material's file as it is (docs/pbr-materials.md: its fields) and the parts it lies on; the Materials window shows it "
                       "when show is true. model: a model of the project (its path in Content/, e.g. Models/wagon.glb), its parts (index, name, image, node) "
                       "for material_apply.",
        .input_schema = object_schema({{"file", typed_schema("string", "The material's file in Content/.")},
                                       {"show", typed_schema("boolean", "Open the Materials window at it.")},
                                       {"model", typed_schema("string", "The model's file in Content/.")}}),
        .changes = false,
        .call =
            [this, uses_of, strict](const mcp::json5::Value& args, const mcp::Reply& reply) {
                if (!frame_.project) return reply(mcp::text_result("no project is open", true));
                if (const auto model = text_of(args, "model"); !model.empty()) {
                    const auto vfs = frame_.bridge && frame_.bridge->vfs ? frame_.bridge->vfs() : nullptr;
                    const auto path = core::VirtualPath::parse("ROUTES/" + frame_.project->id + "/" + model);
                    if (!vfs || !path || !assets::exists(*vfs, *path)) return reply(mcp::text_result("the built route has no such model (project_build first): " + model, true));
                    const auto loaded = assets::load_msts_shape(*vfs, *path);
                    if (!loaded.model.ok()) return reply(mcp::text_result(loaded.model.error, true));
                    std::vector<mcp::json5::Value> parts;
                    for (const auto& part : assets::material_signatures(loaded.model))
                        parts.push_back(mcp::object_value({{"index", mcp::number_value(part.index)}, {"name", mcp::string_value(part.name)},
                                                           {"image", mcp::string_value(part.image)}, {"node", mcp::string_value(part.matrix)}}));
                    return reply(mcp::text_result(strict(mcp::object_value({{"model", mcp::string_value(model)}, {"parts", mcp::array_value(std::move(parts))}}))));
                }
                list_now();
                const auto* item = find(text_of(args, "file"));
                if (!item) return reply(mcp::text_result("no such material (materials_list)", true));
                if (flag_of(args, "show")) open_material(item->source);
                auto out = mcp::object_value({{"file", mcp::string_value(item->source)}, {"text", mcp::string_value(item->text)}, {"uses", uses_of(*item)}});
                if (!item->error.empty()) mcp::set_member(out, "error", mcp::string_value(item->error));
                reply(mcp::text_result(strict(out)));
            },
    });
    endpoint.add_tool({
        .name = "material_edit",
        .title = "Make, change, rename or delete a shared material",
        .description = "One step of the undo. fields: the file's keys and their values (docs/pbr-materials.md, e.g. {\"roughness\": 0.4, \"metallic\": 1, "
                       "\"base_color_factor\": [0.5, 0.5, 0.5, 1], \"base_color\": \"steel.png\"}; maps by their paths from the material's folder; "
                       "base_color null: a plain colour, no picture); remove: the keys to take out. create true: a new one, file its name (\"steel\"), "
                       "made in Materials/. name: its new name (the models naming it follow). delete true: gone, taken off the models.",
        .input_schema = object_schema({{"file", typed_schema("string", "The material's file in Content/ (create: the new one's name).")},
                                       {"fields", typed_schema("object", "Keys and values to set.")},
                                       {"remove", typed_schema("array", "Keys to take out.")},
                                       {"create", typed_schema("boolean", "Make a new one.")},
                                       {"name", typed_schema("string", "Its new name.")},
                                       {"delete", typed_schema("boolean", "Delete it.")}},
                                      {"file"}),
        .changes = true,
        .call = [this](const mcp::json5::Value& args, const mcp::Reply& reply) { tool_edit(args, reply); },
    });
    endpoint.add_tool({
        .name = "material_apply",
        .title = "Lay a shared material on a model's part",
        .description = "model: a model of the project in Content/ (material_read lists its parts); part: its index or its name; whole true: every part. file: the "
                       "material's file in Content/; left out: the part's shared material taken off. One step of the undo; the project builds the model again.",
        .input_schema = object_schema({{"model", typed_schema("string", "The model's file in Content/.")},
                                       {"file", typed_schema("string", "The material's file in Content/.")},
                                       {"part", mcp::object_value({{"description", mcp::string_value("The part's index (a number) or name.")}})},
                                       {"whole", typed_schema("boolean", "Every part of the model.")}},
                                      {"model"}),
        .changes = true,
        .call = [this](const mcp::json5::Value& args, const mcp::Reply& reply) { tool_apply(args, reply); },
    });
    endpoint.add_tool({
        .name = "material_drop",
        .title = "Drag a shared material onto the Edit picture",
        .description = "As the mouse would: the material over the point x, y of the Edit picture (0..1 from its top left), shown on the part under it for ten seconds "
                       "(snapshot shows it); drop true: laid on it. whole: the whole model (Ctrl). Answers the model and the part.",
        .input_schema = object_schema({{"file", typed_schema("string", "The material's file in Content/.")},
                                       {"x", typed_schema("number", "0 left .. 1 right.")},
                                       {"y", typed_schema("number", "0 top .. 1 bottom.")},
                                       {"whole", typed_schema("boolean", "The whole model.")},
                                       {"drop", typed_schema("boolean", "Lay it.")}},
                                      {"file", "x", "y"}),
        .changes = true,
        .call =
            [this](const mcp::json5::Value& args, const mcp::Reply& reply) {
                if (!frame_.project) return reply(mcp::text_result("no project is open", true));
                list_now();
                const auto* item = find(text_of(args, "file"));
                const auto *x = args.find("x"), *y = args.find("y");
                if (!item || !x || !y || !x->is_number() || !y->is_number()) return reply(mcp::text_result("give file (materials_list), x and y", true));
                if (held_ && held_->reply) return reply(mcp::text_result("another is being dropped", true));
                new_drag();
                held_ = Held{.source = item->source, .x = static_cast<float>(x->number), .y = static_cast<float>(y->number), .whole = flag_of(args, "whole"),
                             .drop = flag_of(args, "drop"), .until = std::chrono::steady_clock::now() + std::chrono::seconds(10), .reply = reply};
            },
    });
}

void MaterialWindow::tool_edit(const mcp::json5::Value& args, const mcp::Reply& reply) {
    if (!frame_.project) return reply(mcp::text_result("no project is open", true));
    list_now();
    const auto file = text_of(args, "file");
    std::string source, text;
    std::vector<FileChange> changes;
    std::string error, name;
    if (flag_of(args, "create")) {
        if (file.empty() || file.find_first_of("/\\:*?\"<>|") != std::string::npos) return reply(mcp::text_result("file: the new material's name", true));
        formats::MaterialPatch plain;
        plain.base_color = formats::MaterialMap{};
        auto change = new_material(content(), file, plain, source);
        if (!change) return reply(mcp::text_result("no free name", true));
        text = change->after.value_or("");
        changes.push_back(std::move(*change));
        name = trf("New material: %s", file.c_str());
    } else {
        auto* item = find(file);
        if (!item) return reply(mcp::text_result("no such material (materials_list)", true));
        source = item->source;
        if (const auto to = text_of(args, "name"); !to.empty()) {
            by_tool_ = true;
            say({});
            chosen_ = item->source;
            rename(std::string(item->source), to, [this, reply] { reply(mcp::text_result(message_error_ ? message_ : chosen_, message_error_)); });
            by_tool_ = false;
            return;
        }
        if (flag_of(args, "delete")) {
            by_tool_ = true;
            say({});
            remove(*item);
            by_tool_ = false;
            return reply(mcp::text_result(message_error_ ? message_ : "deleted", message_error_));
        }
        text = item->text;
        changes.push_back({.file = content_path(content(), source), .before = item->text, .after = std::nullopt});
        name = trf("Material: %s", item->name.c_str());
    }
    const auto step = [&](std::optional<std::string> now, const std::string& key) {
        if (now) text = std::move(*now);
        else if (error.empty()) error = "cannot set " + key;
    };
    if (const auto* fields = args.find("fields"); fields && fields->is_object())
        for (const auto& [key, value] : fields->members) step(core::json5::set_member(text, {}, key, core::json5::write(value)), key);
    if (const auto* gone = args.find("remove"); gone && gone->is_array())
        for (const auto& key : gone->items)
            if (key.is_string()) step(core::json5::remove_member(text, {}, key.string), key.string);
    const auto parsed = formats::parse_material(text, source, true);
    if (error.empty()) error = parsed.error;
    if (error.empty() && !parsed.warnings.empty()) error = parsed.warnings.front();
    if (!error.empty()) return reply(mcp::text_result(error, true));
    changes.back().after = text;
    if (changes.back().after != changes.back().before) {
        by_tool_ = true;
        const bool done = run(std::move(changes), name);
        by_tool_ = false;
        if (!done) return reply(mcp::text_result(message_, true));
    }
    chosen_ = source;
    scroll_ = true;
    reply(mcp::text_result(core::json5::write(mcp::object_value({{"file", mcp::string_value(source)}, {"text", mcp::string_value(text)}}), {.strict = true})));
}

void MaterialWindow::tool_apply(const mcp::json5::Value& args, const mcp::Reply& reply) {
    if (!frame_.project) return reply(mcp::text_result("no project is open", true));
    list_now();
    const auto model = text_of(args, "model"), file = text_of(args, "file");
    std::error_code ec;
    if (model.empty() || !fs::is_regular_file(content_path(content(), model), ec)) return reply(mcp::text_result("no such model in Content/: " + model, true));
    if (!file.empty() && !find(file)) return reply(mcp::text_result("no such material (materials_list)", true));
    formats::PrimitiveSelector selector;
    if (flag_of(args, "whole")) {
        selector.all = true;
    } else {
        const auto vfs = frame_.bridge && frame_.bridge->vfs ? frame_.bridge->vfs() : nullptr;
        const auto path = core::VirtualPath::parse("ROUTES/" + frame_.project->id + "/" + model);
        if (!vfs || !path || !assets::exists(*vfs, *path)) return reply(mcp::text_result("the built route has no such model yet (project_build)", true));
        const auto loaded = assets::load_msts_shape(*vfs, *path);
        const auto parts = assets::material_signatures(loaded.model);
        const auto* part = args.find("part");
        std::optional<std::uint32_t> index;
        if (part && part->is_number() && part->number >= 0.0 && part->number < static_cast<double>(parts.size())) index = static_cast<std::uint32_t>(part->number);
        if (part && part->is_string())
            for (const auto& each : parts)
                if (each.name == part->string) index = each.index;
        if (!index) return reply(mcp::text_result("part: an index or a name of material_read's, or whole true", true));
        selector = formats::stable_selector(parts, *index);
    }
    by_tool_ = true;
    say({});
    const bool done = lay(model, selector, file.empty() ? std::string() : find(file)->source);
    by_tool_ = false;
    reply(mcp::text_result(done ? core::json5::write(mcp::object_value({{"model", mcp::string_value(model)}, {"part", selector_value(selector)}, {"file", mcp::string_value(file)}}), {.strict = true})
                                : message_,
                           !done));
}

} // namespace openrts::editor

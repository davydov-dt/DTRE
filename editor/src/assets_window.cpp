// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "assets_window.hpp"

#include "consist_window.hpp"
#include "import_files.hpp"
#include "material_library.hpp"
#include "project_work.hpp"

#include <openrts/assets/model_import.hpp>
#include <openrts/project/materials.hpp>
#include <openrts/scene/prefab.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include <imgui.h>

#include <algorithm>
#include <map>
#include <set>
#include <optional>
#include <string_view>
#include <cctype>
#include <utility>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#endif

namespace openrts::editor {

using ui::tr;
using ui::trf;
namespace look = ui::look;

namespace {

[[nodiscard]] std::string lower(std::string_view text) {
    std::string out(text);
    for (auto& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

// The names a folder has a shape's own .sd or an OBJ's own .mtl beside, all
// lower case ("x.sd", "x.mtl").
[[nodiscard]] bool behind_its_shape(const std::set<std::string>& names, const std::string& name) {
    return (name.ends_with(".sd") && names.contains(name.substr(0, name.size() - 1)))
        || (name.ends_with(".mtl") && names.contains(name.substr(0, name.size() - 3) + "obj"));
}

[[nodiscard]] const char* layer_name(const core::VfsLayer layer) {
    switch (layer) {
    case core::VfsLayer::base_pack: return tr("base pack");
    case core::VfsLayer::folder: return tr("installation");
    case core::VfsLayer::patch_pack: return tr("patch pack");
    case core::VfsLayer::mod: return tr("mod");
    }
    return "";
}

[[nodiscard]] std::string size_text(const std::uint64_t bytes) {
    char text[32];
    if (bytes >= 1024 * 1024) std::snprintf(text, sizeof text, tr("%.1f MB"), static_cast<double>(bytes) / (1024.0 * 1024.0));
    else if (bytes >= 1024) std::snprintf(text, sizeof text, tr("%.1f KB"), static_cast<double>(bytes) / 1024.0);
    else std::snprintf(text, sizeof text, tr("%llu B"), static_cast<unsigned long long>(bytes));
    return text;
}

void relist(AssetsBrowser& browser, const core::Vfs& vfs) {
    browser.rows.clear();
    browser.chosen = -1;
    auto entries = vfs.list(browser.folder);
    std::sort(entries.begin(), entries.end(), [](const core::VfsEntry& a, const core::VfsEntry& b) {
        if (a.directory != b.directory) return a.directory;
        return a.path.key() < b.path.key();
    });
    for (auto& entry : entries) {
        std::string source;
        if (!entry.directory) {
            if (const auto origin = vfs.origin(entry.path)) source = std::string(layer_name(origin->layer)) + ": " + origin->source_name;
        }
        browser.rows.push_back({std::move(entry), std::move(source)});
    }
    std::set<std::string> names;
    for (const auto& row : browser.rows) names.insert(lower(row.entry.path.filename()));
    for (auto& row : browser.rows) row.behind = behind_its_shape(names, lower(row.entry.path.filename()));
    browser.listed = browser.folder;
    browser.listed_generation = vfs.generation();
    browser.listed_vfs = &vfs;
}

void show_in_explorer([[maybe_unused]] const std::filesystem::path& file) {
#ifdef _WIN32
    const std::wstring arguments = L"/select,\"" + file.wstring() + L"\"";
    ShellExecuteW(nullptr, L"open", L"explorer.exe", arguments.c_str(), nullptr, SW_SHOWNORMAL);
#endif
}

std::string utf8(const std::filesystem::path& path) {
    const auto text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

// A model dragged into the Edit picture (the live world's "OPENRTS_ASSET",
// docs/editor.md 3.1): a shape of a SHAPES folder by its bare name (the route's
// SHAPES, then GLOBAL's, as the world files name them), another by its path.
// A prefab ("OPENRTS_PREFAB": a model's place does not take it) by its path.
void model_drag_source(std::string path) {
    std::replace(path.begin(), path.end(), '\\', '/');
    const auto low = lower(path);
    const bool prefab = scene::prefab_file(path);
    if (assets::model_file(low) == assets::ModelFile::none && !prefab) return;
    if (!ImGui::BeginDragDropSource()) return;
    std::string payload = path;
    if (const auto at = low.rfind("shapes/"); at != std::string::npos && low.ends_with(".s")) payload = path.substr(at + 7);
    ImGui::SetDragDropPayload(prefab ? "OPENRTS_PREFAB" : "OPENRTS_ASSET", payload.data(), payload.size());
    ImGui::TextUnformatted(payload.c_str()); // where it is held says what it would do
    ImGui::EndDragDropSource();
}

// The row just drawn, a prefab's: opened by a double click.
void prefab_row(const AssetsBrowser& browser, const std::string& source) {
    if (browser.open_prefab && scene::prefab_file(source) && ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) browser.open_prefab(source);
}

// A shared material of the project (docs/editor.md 3.1, "Materials of their
// own"): opened by a double click, dragged onto a model in the Edit picture.
bool shared_material(const std::string& source) { return project::material_file(source) && project::material_model(source).empty(); }
void material_row(AssetsBrowser& browser, std::string source) {
    std::replace(source.begin(), source.end(), '\\', '/');
    if (!shared_material(source)) return;
    if (browser.open_material && ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) browser.open_material(source);
    if (!ImGui::BeginDragDropSource()) return;
    ImGui::SetDragDropPayload(material_payload, source.data(), source.size());
    ImGui::TextUnformatted(source.substr(source.rfind('/') + 1).c_str());
    ImGui::TextDisabled("%s", tr("Drag it onto a model"));
    ImGui::EndDragDropSource();
}

// The row or the tile just drawn, a graph's: opened by a double click.
void graph_row(const AssetsBrowser& browser, const std::string& path, const bool game) {
    if (browser.open_graph && graph_kind_of(path) && ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) browser.open_graph(path, game);
}

// "Create": what is made here, not in another program.
void create_menu(const AssetsBrowser& browser, const bool flat) {
    if (!browser.make_graph) return;
    const look::ButtonLook how{.menu = true};
    ui::same_line_if_fits(look::button_width(look::Icon::plus, tr("Create"), how));
    if (look::button(look::Icon::plus, tr("Create"), how)) ImGui::OpenPopup("##create");
    if (!ImGui::BeginPopup("##create")) return;
    // Beside the model chosen, of its name: a model's graph lies so.
    const auto& chosen = browser.chosen_source;
    const auto slash = chosen.rfind('/');
    const auto folder_of_chosen = slash == std::string::npos ? std::string() : chosen.substr(0, slash);
    const bool model = assets::model_file(chosen) != assets::ModelFile::none && (flat || folder_of_chosen == browser.source_folder);
    const auto file = chosen.substr(slash == std::string::npos ? 0 : slash + 1);
    for (const auto& kind : graph_kinds())
        if (ImGui::MenuItem(look::label(look::Icon::graph, tr(kind.what)).c_str()))
            browser.make_graph(kind, model ? folder_of_chosen : browser.source_folder, model ? file.substr(0, file.rfind('.')) : std::string());
    ImGui::EndPopup();
}

// The list, a splitter, the chosen file's picture and name at the window's
// right: the splitter dragged sets the picture's width.
constexpr float splitter_width = 8.0f;
constexpr float min_preview = 90.0f;
constexpr float min_list = 200.0f;

// A file's kind before its name in the table.
[[nodiscard]] look::Icon kind_icon(const std::string_view name) {
    const auto low = lower(name);
    const auto is = [&](const std::string_view end) { return low.ends_with(end); };
    if (is(".s.orc") || assets::model_file(name) != assets::ModelFile::none) return look::Icon::cube;
    if (is(".ace") || is(".png") || is(".dds") || is(".jpg") || is(".jpeg") || is(".tga") || is(".bmp") || is(".ace.orc")) return look::Icon::image;
    if (is(".wav") || is(".ogg") || is(".sms")) return look::Icon::sound;
    if (is(".con")) return look::Icon::train;
    if (is(scene::prefab_suffix)) return look::Icon::prefab;
    if (graph_kind_of(name)) return look::Icon::graph;
    return look::Icon::file;
}

// A folder of the path over the list: a quiet button, beside the last one
// when it fits in the row. `root`: the first one, a folder before its name.
bool crumb(const char* label, const bool root) {
    const look::ButtonLook how{.quiet = true};
    const look::Icon icon = root ? look::Icon::folder : look::Icon::none;
    if (!root) {
        const char* arrow = look::glyph(look::Icon::chevron_right);
        ui::same_line_if_fits(ImGui::CalcTextSize(arrow).x + look::button_width(icon, label, how));
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", arrow);
        ImGui::SameLine(0.0f, 0.0f);
    }
    return look::button(icon, label, how);
}

// The table or the tiles, and how large they are.
void view_switch(AssetsBrowser& browser) {
    look::same_line_for_box(tr("Tiles"));
    ImGui::Checkbox(tr("Tiles"), &browser.tiles.on);
    if (!browser.tiles.on) return;
    // The number beside it: the handle would cover it.
    const float width = ImGui::GetFontSize() * 6.0f;
    const auto label = trf("Size %.0f", browser.tiles.size);
    ui::same_line_if_fits(width + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize(label.c_str()).x);
    ImGui::SetNextItemWidth(width);
    ImGui::SliderFloat((label + "###tile_size").c_str(), &browser.tiles.size, TileView::least, TileView::most, "", ImGuiSliderFlags_AlwaysClamp);
}

// In a table just begun: another folder's files from their top.
void table_from_top(AssetsBrowser& browser, const std::string& place) {
    if (browser.table_place == place) return;
    browser.table_place = place;
    ImGui::SetScrollY(0.0f);
}

// Why the list just drawn is empty, in its middle.
void empty_note(const char* text) {
    const auto min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
    const float wrap = std::max(1.0f, (max.x - min.x) * 0.8f);
    const auto room = ImGui::CalcTextSize(text, nullptr, false, wrap);
    const ImVec2 at{std::floor((min.x + max.x - room.x) * 0.5f), std::floor((min.y + max.y - room.y) * 0.5f)};
    // Over the columns' lines, not through them.
    const float edge = ImGui::GetFontSize() * 0.5f;
    ImGui::GetWindowDrawList()->AddRectFilled({at.x - edge, at.y}, {at.x + room.x + edge, at.y + room.y}, ImGui::GetColorU32(ImGuiCol_WindowBg));
    ImGui::GetWindowDrawList()->AddText(ImGui::GetFont(), ImGui::GetFontSize(), at, ImGui::GetColorU32(ImGuiCol_TextDisabled), text, nullptr, wrap);
}

// The list's width beside the picture (0: the whole width, no picture).
float list_width_of(AssetsBrowser& browser) {
    if (!browser.previews) return 0.0f;
    const float available = ImGui::GetContentRegionAvail().x;
    browser.preview_width = std::clamp(browser.preview_width, min_preview, std::max(min_preview, available - min_list - splitter_width));
    return std::max(1.0f, available - browser.preview_width - splitter_width);
}

void preview_splitter(AssetsBrowser& browser, const float height) {
    ImGui::SameLine(0.0f, 0.0f);
    ImGui::InvisibleButton("##assets_splitter", {splitter_width, std::max(height, 1.0f)});
    const bool active = ImGui::IsItemActive();
    const bool hovered = ImGui::IsItemHovered();
    if (active) browser.preview_width -= ImGui::GetIO().MouseDelta.x;
    if (active || hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    const auto min = ImGui::GetItemRectMin();
    const auto max = ImGui::GetItemRectMax();
    const float x = std::floor((min.x + max.x) * 0.5f);
    const auto colour = ImGui::GetColorU32(active ? ImGuiCol_SeparatorActive : hovered ? ImGuiCol_SeparatorHovered : ImGuiCol_Separator);
    ImGui::GetWindowDrawList()->AddLine({x, min.y}, {x, max.y}, colour, active || hovered ? 3.0f : 1.0f);
    ImGui::SameLine(0.0f, 0.0f);
}

void preview_pane(AssetsBrowser& browser, const std::string& path, const std::string& name, const float height) {
    ImGui::BeginChild("##assets_preview", {browser.preview_width, std::max(height, 1.0f)}, ImGuiChildFlags_Borders);
    if (path.empty()) {
        ImGui::TextWrapped("%s", tr("Choose a model or an image: its picture here."));
    } else {
        const auto shown = browser.thumbnail ? browser.thumbnail(path) : Thumbnail{.state = Thumbnail::State::failed};
        // Square, as large as the pane lets it with the name under it.
        const auto room = ImGui::GetContentRegionAvail();
        const float side = std::max(16.0f, std::min(room.x, room.y - ImGui::GetTextLineHeightWithSpacing() * 2.0f));
        if (shown.state == Thumbnail::State::ready) {
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, (room.x - side) * 0.5f));
            ImGui::Image(shown.texture, {side, side});
        } else if (shown.state == Thumbnail::State::waiting) {
            ImGui::Dummy({side, side * 0.4f});
            ImGui::TextWrapped("%s", tr("Drawing its picture..."));
        } else {
            ImGui::TextWrapped("%s", shown.error.empty() ? tr("No picture.") : trf("No picture: %s", shown.error.c_str()).c_str());
        }
        ImGui::TextWrapped("%s", name.c_str());
    }
    ImGui::EndChild();
}

// The rows of "Where it is used" and "What it needs" for the chosen source.
void make_link_rows(AssetsBrowser& browser) {
    using Where = project::Found::Where;
    const auto& links = *browser.links;
    const auto& source = browser.chosen_source;
    browser.rows_source = source;
    browser.rows_links = browser.links.get();
    browser.used_rows.clear();
    browser.needs_rows.clear();
    // Who uses it: a row per file, a scene's objects under it.
    const auto uses = links.used_by(source);
    browser.used_count = uses.size();
    std::map<const project::FileReferences*, std::size_t> rows;
    std::map<const project::FileReferences*, std::uint32_t> planted;
    for (const auto& use : uses) {
        const auto& file = use.file->file;
        const auto [it, fresh] = rows.try_emplace(use.file, browser.used_rows.size());
        if (fresh) {
            const bool scene = file.root == project::Root::scenes || (file.root == project::Root::content && scene::prefab_file(file.path));
            AssetsBrowser::LinkRow row{.text = project::shown_name(file)};
            if (scene) row.scene = file;
            if (file.root == project::Root::content && links.content().has(file.path)) row.source = file.path;
            if (!use.file->own) row.note = assets::model_file(file.path) == assets::ModelFile::fbx ? tr("FBX file") : tr("MSTS file");
            else if (use.reference->line > 0 && !scene) row.note = trf("line %d", use.reference->line);
            browser.used_rows.push_back(std::move(row));
        }
        auto& row = browser.used_rows[it->second];
        if (use.reference->planted > 0) row.note = trf("planted: %u", planted[use.file] += use.reference->planted); // under several names, it may be
        if (use.reference->object != 0 && row.scene)
            row.objects.emplace_back(use.reference->object, use.reference->object_name.empty() ? std::to_string(use.reference->object) : use.reference->object_name);
    }
    for (const auto& owner : links.content().owners(source)) {
        browser.used_rows.push_back({.text = owner, .note = tr("by its name"), .source = owner});
        ++browser.used_count;
    }
    // What it needs: each file once.
    std::map<std::string, bool> seen;
    for (const auto& need : links.needs({project::Root::content, source})) {
        const auto where = need.found->where;
        if (!seen.emplace(std::to_string(static_cast<int>(where)) + need.found->path, true).second) continue;
        AssetsBrowser::LinkRow row{.text = need.found->path, .missing = where == Where::missing};
        if (where == Where::content) row.source = need.found->path;
        if (where == Where::game) row.game = need.found->path;
        if (row.missing) row.note = tr("no such file");
        browser.needs_rows.push_back(std::move(row));
    }
    for (const auto& name : links.content().belongings(source)) browser.needs_rows.push_back({.text = name, .note = tr("by its name"), .source = name});
    browser.needs_count = browser.needs_rows.size();
}

void draw_link_rows(AssetsBrowser& browser, const std::vector<AssetsBrowser::LinkRow>& rows, const char* id, const char* none) {
    ImGui::PushID(id);
    if (rows.empty()) ImGui::TextDisabled("%s", none);
    constexpr std::size_t most = 300; // a tree placed thousands of times
    std::string go_source, go_game;
    for (std::size_t i = 0; i < rows.size() && i < most; ++i) {
        const auto& row = rows[i];
        ImGui::PushID(static_cast<int>(i));
        const auto note = [&] {
            if (row.note.empty()) return;
            ImGui::SameLine();
            ImGui::TextDisabled("%s", row.note.c_str());
        };
        if (row.objects.size() > 1) {
            if (ImGui::TreeNode("##objects", "%s", trf("%s: objects %zu", row.text.c_str(), row.objects.size()).c_str())) {
                for (std::size_t o = 0; o < row.objects.size() && o < most; ++o) {
                    ImGui::PushID(static_cast<int>(o));
                    if (ImGui::Selectable(row.objects[o].second.c_str()) && browser.show_object) browser.show_object(*row.scene, row.objects[o].first);
                    ImGui::PopID();
                }
                if (row.objects.size() > most) ImGui::TextDisabled("%s", trf("and %zu more", row.objects.size() - most).c_str());
                ImGui::TreePop();
            }
        } else if (row.objects.size() == 1) {
            if (ImGui::Selectable((row.text + ": " + row.objects.front().second).c_str()) && browser.show_object)
                browser.show_object(*row.scene, row.objects.front().first);
        } else if (!row.source.empty() || !row.game.empty()) {
            const auto width = ImGui::CalcTextSize(row.text.c_str()).x;
            if (ImGui::Selectable(row.text.c_str(), false, 0, {width, 0.0f})) {
                go_source = row.source;
                go_game = row.game;
            }
            note();
        } else {
            if (row.missing) ImGui::TextColored(look::colour::bad, "%s", row.text.c_str());
            else ImGui::TextUnformatted(row.text.c_str());
            note();
        }
        ImGui::PopID();
    }
    if (rows.size() > most) ImGui::TextDisabled("%s", trf("and %zu more", rows.size() - most).c_str());
    ImGui::PopID();
    if (!go_source.empty()) browser.reveal_source = go_source;
    if (!go_game.empty()) browser.reveal = go_game;
}

// The chosen source at the project tab's right: its picture, who uses it,
// what it needs. Long paths scroll sideways.
void source_pane(AssetsBrowser& browser, const std::string& path, const float height, const char* note) {
    ImGui::BeginChild("##assets_preview", {browser.preview_width, std::max(height, 1.0f)}, ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
    const auto& source = browser.chosen_source;
    if (source.empty()) {
        ImGui::TextWrapped("%s", tr("Choose a file: its picture, where it is used and what it needs are here."));
        ImGui::EndChild();
        return;
    }
    const auto room = ImGui::GetContentRegionAvail();
    {
        const look::FontScope bold(look::Font::bold);
        ImGui::TextWrapped("%s", source.c_str());
    }
    const auto shown = !path.empty() && browser.thumbnail ? browser.thumbnail(path) : Thumbnail{.state = Thumbnail::State::failed};
    if (shown.state == Thumbnail::State::ready) {
        const float side = std::max(16.0f, std::min(room.x, height * 0.45f));
        ImGui::Image(shown.texture, {side, side});
    } else if (path.empty() && note) {
        ImGui::TextWrapped("%s", note);
    } else if (shown.state == Thumbnail::State::waiting) {
        ImGui::TextWrapped("%s", tr("Drawing its picture..."));
    }
    browser.links_wanted = true;
    if (!browser.links) {
        ImGui::TextDisabled("%s", tr("Reading the project's files..."));
        ImGui::EndChild();
        return;
    }
    if (browser.rows_source != source || browser.rows_links != browser.links.get()) make_link_rows(browser);
    if (const auto* read = browser.links->file({project::Root::content, source}); read && !read->error.empty())
        ImGui::TextWrapped("%s", trf("Its references could not be read: %s", read->error.c_str()).c_str());
    if (ImGui::CollapsingHeader((trf("Where it is used: %zu", browser.used_count) + "###links_used").c_str(), ImGuiTreeNodeFlags_DefaultOpen))
        draw_link_rows(browser, browser.used_rows, "used", tr("Nowhere in the project."));
    if (ImGui::CollapsingHeader((trf("What it needs: %zu", browser.needs_count) + "###links_needs").c_str(), ImGuiTreeNodeFlags_DefaultOpen))
        draw_link_rows(browser, browser.needs_rows, "needs", tr("Nothing."));
    ImGui::EndChild();
}

// A model's or an image's picture by the cursor while it rests on the row
// (the row's name says what it is; the picture only shows it). Other files
// have none: nothing shown.
void hover_preview(AssetsBrowser& browser, const std::string& path) {
    if (!browser.thumbnail || ImGui::GetDragDropPayload() || !ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) return;
    const auto shown = browser.thumbnail(path);
    if (shown.state == Thumbnail::State::failed) return;
    const float side = ImGui::GetFontSize() * 11.0f;
    ImGui::BeginTooltip();
    if (shown.state == Thumbnail::State::ready) {
        ImGui::Image(shown.texture, {side, side});
    } else {
        ImGui::Dummy({side, side * 0.3f});
        ImGui::TextUnformatted(tr("Drawing its picture..."));
    }
    ImGui::EndTooltip();
}

// A project source's path as the game reads it (its built file).
std::string built_path(const project::Project& project, std::string source) {
    std::replace(source.begin(), source.end(), '\\', '/');
    return "ROUTES/" + project.id + "/" + source;
}

// A project source's state for its row: in the route, waiting for a build,
// failed, or not built yet.
enum SourceStatus : std::uint8_t { source_ok, source_waiting, source_failed, source_unknown };

SourceStatus status_of(const ProjectWork::SourceView& view) {
    using State = project::SourceState::State;
    if (view.known && view.state == State::failed) return source_failed;
    if (view.stale) return source_waiting;
    return view.known ? source_ok : source_unknown;
}

// The rows of the shown folder (folders first, each with its problems
// counted), or, with a filter or "only these", every matching file.
void make_source_rows(AssetsBrowser& browser, const std::string& filter) {
    browser.source_rows.clear();
    const bool flat = !filter.empty() || browser.only_problems;
    const std::string prefix = browser.source_folder.empty() ? std::string() : browser.source_folder + "/";
    std::map<std::string, std::pair<std::size_t, std::size_t>> folders; // name: failed, waiting
    std::map<std::string, std::string> unread;                          // name: why
    for (const auto& u : browser.unread_folders) {
        if (flat && browser.only_problems) unread[u.path] = u.why;
        if (flat || !u.path.starts_with(prefix)) continue;
        const auto rest = u.path.substr(prefix.size());
        const auto slash = rest.find('/');
        if (rest.empty()) continue;
        ++folders[rest.substr(0, slash)].first;
        if (slash == std::string::npos) unread[rest] = u.why;
    }
    for (std::size_t i = 0; i < browser.sources.size(); ++i) {
        const auto& source = browser.sources[i];
        const auto status = i < browser.source_status.size() ? browser.source_status[i] : source_unknown;
        if (flat) {
            if (!filter.empty() && lower(source).find(filter) == std::string::npos) continue;
            if (browser.only_problems && status != source_failed && status != source_waiting) continue;
            browser.source_rows.push_back({.name = source, .index = static_cast<int>(i)});
            continue;
        }
        if (!source.starts_with(prefix)) continue;
        const auto rest = std::string_view(source).substr(prefix.size());
        if (const auto slash = rest.find('/'); slash != std::string_view::npos) {
            auto& counts = folders[std::string(rest.substr(0, slash))];
            if (status == source_failed) ++counts.first;
            else if (status == source_waiting) ++counts.second;
        } else {
            browser.source_rows.push_back({.name = std::string(rest), .index = static_cast<int>(i), .behind = status != source_failed && status != source_waiting});
        }
    }
    std::set<std::string> names;
    for (const auto& row : browser.source_rows) names.insert(lower(row.name));
    for (auto& row : browser.source_rows) row.behind = row.behind && behind_its_shape(names, lower(row.name));
    std::vector<AssetsBrowser::SourceRow> rows;
    rows.reserve(folders.size() + browser.source_rows.size());
    if (flat)
        for (const auto& [name, why] : unread) rows.push_back({.name = name, .folder = true, .failed = 1, .error = why});
    for (const auto& [name, counts] : folders) rows.push_back({.name = name, .folder = true, .failed = counts.first, .waiting = counts.second, .error = unread[name]});
    for (auto& row : browser.source_rows) rows.push_back(std::move(row));
    browser.source_rows = std::move(rows);
}

void draw_project_sources(AssetsBrowser& browser, ProjectWork& work, const core::Vfs* vfs) {
    namespace fs = std::filesystem;
    const auto& project = *work.project();
    const auto content = project.content();
    // Listed again every 5 s and when a build ends (it or the watcher may
    // change them); the paths cut lexically (fs::relative asks the disk for
    // each: a big route's 7000 files took 0.4 s).
    const auto now = static_cast<std::uint64_t>(ImGui::GetTime()) / 5;
    const bool build_ended = browser.sources_building && !work.building();
    browser.sources_building = work.building();
    if (browser.sources_listed_at != now || build_ended || browser.sources.empty()) {
        const bool chosen_listed = std::binary_search(browser.sources.begin(), browser.sources.end(), browser.chosen_source);
        browser.sources.clear();
        auto walk = project::walk_files(content);
        for (auto& file : walk.files)
            if (!lower(file.path).ends_with(".import.json5")) browser.sources.push_back(std::move(file.path));
        browser.unread_folders = std::move(walk.unread);
        std::sort(browser.sources.begin(), browser.sources.end());
        // The chosen one deleted (its import taken back): nothing is chosen.
        if (chosen_listed && !std::binary_search(browser.sources.begin(), browser.sources.end(), browser.chosen_source)) browser.chosen_source.clear();
        browser.source_status.assign(browser.sources.size(), source_unknown);
        browser.source_failed = browser.unread_folders.size();
        browser.source_waiting = 0;
        for (std::size_t i = 0; i < browser.sources.size(); ++i) {
            browser.source_status[i] = status_of(work.source(browser.sources[i]));
            if (browser.source_status[i] == source_failed) ++browser.source_failed;
            else if (browser.source_status[i] == source_waiting) ++browser.source_waiting;
        }
        if (browser.source_failed + browser.source_waiting == 0) browser.only_problems = false;
        browser.sources_listed_at = now;
        ++browser.sources_version;
    }
    // A file to show: its folder, it chosen, scrolled to.
    bool scroll_to_chosen = false;
    if (!browser.reveal_source.empty()) {
        const auto slash = browser.reveal_source.rfind('/');
        browser.source_folder = slash == std::string::npos ? std::string() : browser.reveal_source.substr(0, slash);
        browser.chosen_source = std::exchange(browser.reveal_source, {});
        browser.source_filter[0] = '\0';
        browser.only_problems = false;
        scroll_to_chosen = true;
    }
    // The bar: building, the filter.
    if (look::button(look::Icon::build, work.building() ? tr("Building...") : tr("Build (Ctrl+B)")) && !work.building()) work.build();
    look::same_line_for_box(tr("Build when a file changes"));
    ImGui::Checkbox(tr("Build when a file changes"), &work.auto_build);
    ui::same_line_if_fits(look::button_width(look::Icon::folder, tr("Open the built route's folder")));
    if (look::button(look::Icon::folder, tr("Open the built route's folder"))) show_in_explorer(work.output() / "route.orc");
    create_menu(browser, browser.source_filter[0] != '\0' || browser.only_problems);
    look::same_line_for_box(tr("Picture and links"));
    ImGui::Checkbox(tr("Picture and links"), &browser.previews);
    view_switch(browser);
    ui::same_line_if_fits(ImGui::GetFontSize() * 11.0f);
    ImGui::SetNextItemWidth(-1.0f);
    look::search_field("##sources_filter", tr("Search the whole project by name"), browser.source_filter, sizeof browser.source_filter);
    const std::string filter = lower(browser.source_filter);
    const bool flat = !filter.empty() || browser.only_problems;
    const std::string place = "project\n" + browser.source_folder + (browser.only_problems ? "\n1\n" : "\n0\n") + filter;
    const std::string rows_key = browser.source_folder + '\n' + filter + (browser.only_problems ? "\n1\n" : "\n0\n") + std::to_string(browser.sources_version);
    if (rows_key != browser.source_rows_key) {
        make_source_rows(browser, filter);
        browser.source_rows_key = rows_key;
    }
    // Where: Content/, then a button per folder down to the shown one.
    if (!flat) {
        if (crumb(tr("Content (the project's files)##sources_root"), true)) browser.source_folder.clear();
        std::size_t at = 0;
        const std::string path = browser.source_folder; // a copy: a click changes it
        while (at < path.size()) {
            const auto slash = path.find('/', at);
            const auto end = slash == std::string::npos ? path.size() : slash;
            const std::string label = path.substr(at, end - at) + "##source_crumb" + path.substr(0, end);
            if (crumb(label.c_str(), false)) browser.source_folder = path.substr(0, end);
            at = end + 1;
        }
    } else {
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", trf(browser.only_problems ? "Files with problems, the whole project: %zu." : "Found in the whole project: %zu.", browser.source_rows.size()).c_str());
    }
    // What is in the route, what is not: the problems counted, shown alone
    // on a tick. In the row of the path where it fits.
    const auto total = trf("Files in the project: %zu.", browser.sources.size());
    const bool problems = browser.source_failed + browser.source_waiting > 0;
    ui::same_line_if_fits(ImGui::CalcTextSize(total.c_str()).x + ImGui::GetFontSize() * (problems ? 34.0f : 12.0f));
    if (ImGui::GetCursorPosX() > ImGui::GetFontSize() * 2.0f) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + ImGui::GetFontSize());
    ImGui::AlignTextToFramePadding();
    // None yet: the empty list says so.
    if (browser.sources.empty() && !problems) ImGui::TextDisabled("%s", work.building() ? tr("Building the route...") : "");
    else ImGui::TextDisabled("%s", total.c_str());
    if (!problems) {
        ImGui::SameLine();
        if (!browser.sources.empty()) ImGui::TextDisabled("%s", work.building() ? tr("Building the route...") : tr("All are in the route."));
    } else {
        if (browser.source_failed) {
            ImGui::SameLine();
            ImGui::TextColored(look::colour::bad, "%s", trf("Not built, errors: %zu.", browser.source_failed).c_str());
        }
        if (browser.source_waiting) {
            ImGui::SameLine();
            ImGui::TextColored(look::colour::warn, "%s", trf("Changed, not built yet: %zu.", browser.source_waiting).c_str());
        }
        ImGui::SameLine();
        ImGui::Checkbox(tr("Show only these"), &browser.only_problems);
    }
    if (browser.moved_outside > 0) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(look::colour::warn, "%s %s", look::glyph(look::Icon::warning), trf("Files moved outside the editor: %zu.", browser.moved_outside).c_str());
        ui::same_line_if_fits(look::button_width(look::Icon::none, tr("Fix the references...")));
        if (look::button(look::Icon::none, tr("Fix the references...")) && browser.show_moved) browser.show_moved();
    }
    // Pictures come from the built route: the game shows it only when it is
    // the route open.
    const bool route_shown = [&] {
        const auto manifest = core::VirtualPath::parse("ROUTES/" + project.id + "/route.orc");
        return vfs && manifest && vfs->exists(*manifest);
    }();
    if (!browser.chosen_source.empty() && browser.move && !ImGui::GetIO().WantTextInput && ImGui::Shortcut(ImGuiKey_F2)) browser.move(browser.chosen_source, false);
    const float height = std::max(ImGui::GetContentRegionAvail().y, 1.0f);
    const float list_width = list_width_of(browser);
    std::optional<std::string> enter;
    const auto up = [&] {
        const auto slash = browser.source_folder.rfind('/');
        return slash == std::string::npos ? std::string() : browser.source_folder.substr(0, slash);
    };
    const auto folder_of_row = [&](const AssetsBrowser::SourceRow& row) { return flat || browser.source_folder.empty() ? row.name : browser.source_folder + "/" + row.name; };
    // A row's menu and drag, the table's and the tiles'.
    const auto folder_menu = [&](const std::string& folder) {
        if (!ImGui::BeginPopupContextItem()) return;
        if (ImGui::MenuItem(tr("Rename or move...")) && browser.move) browser.move(folder, true);
        if (ImGui::MenuItem(tr("Show in Explorer"))) show_in_explorer(content / std::filesystem::path(std::u8string(folder.begin(), folder.end())));
        ImGui::EndPopup();
    };
    const auto source_menu = [&](const std::string& source) {
        model_drag_source(source);
        material_row(browser, source);
        graph_row(browser, source, false);
        if (!ImGui::BeginPopupContextItem()) return;
        browser.chosen_source = source; // the menu's file is the one lit
        if (scene::prefab_file(source) && ImGui::MenuItem(tr("Open the prefab")) && browser.open_prefab) browser.open_prefab(source);
        if (browser.open_material && shared_material(source) && ImGui::MenuItem(tr("Open the material"))) browser.open_material(source);
        if (browser.open_graph && graph_kind_of(source) && ImGui::MenuItem(tr("Open the graph"))) browser.open_graph(source, false);
        if (browser.open_import && foreign_model(content_path(content, source)) && ImGui::MenuItem(tr("Unit and axes..."))) browser.open_import(source);
        if (ImGui::MenuItem(tr("Rename or move..."), "F2") && browser.move) browser.move(source, false);
        if (ImGui::MenuItem(tr("Import again"), nullptr, false, !work.building())) work.build({{project::Root::content, source}}, true);
        if (ImGui::MenuItem(tr("Show in Explorer"))) show_in_explorer(content / std::filesystem::path(std::u8string(source.begin(), source.end())));
        if (ImGui::MenuItem(tr("Copy the path"))) ImGui::SetClipboardText(source.c_str());
        ImGui::EndPopup();
    };
    if (browser.tiles.on) {
        const int first = !flat && !browser.source_folder.empty() ? 1 : 0; // the way up
        // A model's .sd and .mtl stand behind its tile, but for the one chosen.
        std::vector<int> shown;
        int scroll_to = -1;
        for (std::size_t r = 0; r < browser.source_rows.size(); ++r) {
            const auto& row = browser.source_rows[r];
            const bool chosen = row.index >= 0 && (row.behind || scroll_to_chosen) && browser.sources[static_cast<std::size_t>(row.index)] == browser.chosen_source;
            if (row.behind && !chosen) continue;
            if (scroll_to_chosen && chosen) scroll_to = static_cast<int>(shown.size()) + first;
            shown.push_back(static_cast<int>(r));
        }
        const auto row_at = [&](const int i) -> const AssetsBrowser::SourceRow& {
            return browser.source_rows[static_cast<std::size_t>(shown[static_cast<std::size_t>(i - first)])];
        };
        const auto source_at = [&](const int i) -> const std::string& { return browser.sources[static_cast<std::size_t>(row_at(i).index)]; };
        constexpr ImVec4 red = look::colour::bad, yellow = look::colour::warn;
        const auto events = draw_tiles(
            browser.tiles, "##sources_tiles", {list_width, height}, static_cast<int>(shown.size()) + first, place, "project\n" + rows_key,
            [&](const int i) {
                if (i < first) return AssetTile{.name = tr("Up a folder"), .folder = true, .up = true};
                const auto& row = row_at(i);
                if (row.folder) {
                    AssetTile t{.name = row.name, .folder = true};
                    if (row.failed) t.note = trf("errors: %zu", row.failed), t.note_colour = red;
                    else if (row.waiting) t.note = trf("not built yet: %zu", row.waiting), t.note_colour = yellow;
                    return t;
                }
                const auto& source = source_at(i);
                AssetTile t{.name = row.name.substr(row.name.rfind('/') + 1), .chosen = browser.chosen_source == source};
                const auto status = browser.source_status[static_cast<std::size_t>(row.index)];
                if (status == source_failed) t.note = tr("error"), t.note_colour = red;
                else if (status == source_waiting) t.note = tr("not built yet"), t.note_colour = yellow;
                else if (row.name.size() > t.name.size()) t.note = row.name.substr(0, row.name.size() - t.name.size() - 1), t.note_colour = ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
                if (route_shown) t.picture = built_path(project, source);
                return t;
            },
            browser.thumbnail, scroll_to,
            [&](const int i) {
                if (i < first) return;
                if (const auto& row = row_at(i); row.folder) folder_menu(folder_of_row(row));
                else source_menu(source_at(i));
            });
        if (events.clicked >= first && !row_at(events.clicked).folder) browser.chosen_source = source_at(events.clicked);
        if (events.opened >= first && row_at(events.opened).folder) enter = folder_of_row(row_at(events.opened));
        else if (events.opened == 0 && first == 1) enter = up();
        else if (events.opened >= first && browser.open_prefab && scene::prefab_file(source_at(events.opened))) browser.open_prefab(source_at(events.opened));
    }
    if (!browser.tiles.on && ImGui::BeginTable("##sources_table", 2, ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV,
                          {list_width, height})) {
        table_from_top(browser, place);
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(tr("Name"), ImGuiTableColumnFlags_WidthStretch, 0.6f);
        ImGui::TableSetupColumn(tr("In the route"), ImGuiTableColumnFlags_WidthStretch, 0.4f);
        ImGui::TableHeadersRow();
        if (!flat && !browser.source_folder.empty()) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (ImGui::Selectable(look::label(look::Icon::folder, tr(".. (up)##sources_up")).c_str(), false, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick)
                && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                enter = up();
        }
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(browser.source_rows.size()));
        if (scroll_to_chosen)
            for (std::size_t r = 0; r < browser.source_rows.size(); ++r)
                if (const auto& row = browser.source_rows[r]; row.index >= 0 && browser.sources[static_cast<std::size_t>(row.index)] == browser.chosen_source)
                    clipper.IncludeItemByIndex(static_cast<int>(r));
        while (clipper.Step()) {
            for (int r = clipper.DisplayStart; r < clipper.DisplayEnd; ++r) {
                const auto& row = browser.source_rows[static_cast<std::size_t>(r)];
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                if (row.folder) {
                    const std::string folder = folder_of_row(row);
                    const std::string label = look::label(look::Icon::folder, (row.name + "##source_folder" + folder).c_str());
                    if (ImGui::Selectable(label.c_str(), false, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick)
                        && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                        enter = folder;
                    folder_menu(folder);
                    ImGui::TableNextColumn();
                    if (!row.error.empty()) ImGui::TextColored(look::colour::bad, "%s", trf("no, an error: %s", row.error.c_str()).c_str());
                    else if (row.failed) ImGui::TextColored(look::colour::bad, "%s", trf("errors: %zu", row.failed).c_str());
                    else if (row.waiting) ImGui::TextColored(look::colour::warn, "%s", trf("not built yet: %zu", row.waiting).c_str());
                    continue;
                }
                const auto& source = browser.sources[static_cast<std::size_t>(row.index)];
                const std::string label = look::label(kind_icon(row.name), (row.name + "##source" + source).c_str());
                if (ImGui::Selectable(label.c_str(), browser.chosen_source == source, ImGuiSelectableFlags_SpanAllColumns))
                    browser.chosen_source = source;
                if (scroll_to_chosen && browser.chosen_source == source) ImGui::SetScrollHereY(0.5f);
                if (route_shown) hover_preview(browser, built_path(project, source));
                prefab_row(browser, source);
                source_menu(source);
                ImGui::TableNextColumn();
                const auto status = browser.source_status[static_cast<std::size_t>(row.index)];
                if (status == source_failed) {
                    ImGui::TextColored(look::colour::bad, "%s", trf("no, an error: %s", work.source(source).words.c_str()).c_str());
                } else if (status == source_waiting) {
                    ImGui::TextColored(look::colour::warn, "%s", work.source(source).known ? tr("changed, not built yet") : tr("new, not built yet"));
                } else if (status == source_unknown) {
                    ImGui::TextDisabled("%s", work.building() ? tr("building...") : tr("not built yet"));
                } else {
                    ImGui::TextDisabled("%s", tr("yes"));
                }
            }
        }
        ImGui::EndTable();
    }
    if (browser.source_rows.empty()) empty_note(flat ? tr("Nothing found.") : tr("No files here. Drag some in from Explorer."));
    if (enter) {
        browser.source_folder = *enter;
        browser.only_problems = false; // from their list
    }
    if (browser.previews) {
        // The chosen source as the game reads it (its built file).
        std::string path;
        if (!browser.chosen_source.empty() && route_shown) path = built_path(project, browser.chosen_source);
        preview_splitter(browser, height);
        source_pane(browser, path, height,
                    route_shown ? nullptr : tr("Pictures of the project's files show when its route is open (the button over the Edit picture)."));
    }
}

} // namespace

void draw_assets_window(const char* title, bool* open, AssetsBrowser& browser, const core::Vfs* vfs, ProjectWork* work) {
    ImGui::SetNextWindowSize({620.0f, 320.0f}, ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(title, open)) {
        ImGui::End();
        return;
    }
    if (work && work->project()) {
        if (!ImGui::BeginTabBar("##assets_tabs")) {
            ImGui::End();
            return;
        }
        // The tabs choose; what they show follows the bar.
        const std::string project_tab = trf("Project %s", work->project()->id.c_str()) + "###assets_project";
        const bool sources = ImGui::BeginTabItem(project_tab.c_str(), nullptr, browser.reveal_source.empty() && !browser.show_sources ? 0 : ImGuiTabItemFlags_SetSelected);
        if (sources) {
            ImGui::EndTabItem();
            browser.show_sources = false;
        }
        if (ImGui::BeginTabItem(tr("The game's files###assets_vfs"), nullptr, browser.reveal.empty() && !browser.show_game ? 0 : ImGuiTabItemFlags_SetSelected)) {
            ImGui::EndTabItem();
            browser.show_game = false;
        }
        ImGui::EndTabBar();
        if (sources) {
            draw_project_sources(browser, *work, vfs);
            ImGui::End();
            return;
        }
    }
    if (!vfs) {
        ImGui::TextDisabled("%s", tr("No files: the scene has no file system."));
        ImGui::End();
        return;
    }
    // A file to show: its folder, then it chosen and scrolled to.
    bool scroll_to_chosen = false;
    if (!browser.reveal.empty()) {
        if (const auto file = core::VirtualPath::parse(browser.reveal)) {
            browser.folder = file->parent();
            if (browser.listed_vfs != vfs || browser.listed.key() != browser.folder.key() || browser.listed_generation != vfs->generation())
                relist(browser, *vfs);
            for (std::size_t i = 0; i < browser.rows.size(); ++i)
                if (const auto& key = browser.rows[i].entry.path.key(); key == file->key() || key == file->key() + ".orc")
                    browser.chosen = static_cast<int>(i);
            browser.filter[0] = '\0';
            browser.previews = true;
            scroll_to_chosen = true;
        }
        browser.reveal.clear();
    }
    if (browser.listed_vfs != vfs || browser.listed.key() != browser.folder.key() || browser.listed_generation != vfs->generation())
        relist(browser, *vfs);
    // Where: a button per folder up the path.
    if (crumb(tr("Root##assets_root"), true)) browser.folder = {};
    {
        std::string so_far;
        const std::string path = browser.folder.str(); // a copy: a click changes it
        std::size_t at = 0;
        while (at < path.size()) {
            const auto slash = path.find('/', at);
            const auto part = path.substr(at, slash == std::string::npos ? std::string::npos : slash - at);
            so_far += (so_far.empty() ? "" : "/") + part;
            const std::string label = part + "##crumb" + so_far;
            if (crumb(label.c_str(), false)) {
                if (auto parsed = core::VirtualPath::parse(so_far)) browser.folder = *parsed;
            }
            if (slash == std::string::npos) break;
            at = slash + 1;
        }
    }
    ui::same_line_if_fits(ImGui::GetFontSize() * 11.0f);
    ImGui::SetNextItemWidth(-1.0f);
    look::search_field("##assets_filter", tr("Filter by name"), browser.filter, sizeof browser.filter);
    const std::string filter = lower(browser.filter);
    ImGui::Checkbox(tr("Pictures"), &browser.previews);
    view_switch(browser);
    {
        // Beside the ticks when it fits whole, else under them, wrapped.
        const char* what = tr("Double click: into a folder; a .con into the consist editor, an .eng or .wag into the car editor, a graph into its own. Files from GLOBAL, TRAINS and packs are read only here.");
        ui::same_line_if_fits(ImGui::CalcTextSize(what).x);
        ImGui::AlignTextToFramePadding();
        look::hint(what);
    }
    const float height = std::max(ImGui::GetContentRegionAvail().y, 1.0f);
    const float list_width = list_width_of(browser);
    // A row's menu and drag, the table's and the tiles'.
    const auto file_menu = [&](const AssetsBrowser::Row& row) {
        if (!row.entry.directory) {
            model_drag_source(row.entry.path.str());
            stock_drag_source(row.entry.path.str());
            graph_row(browser, row.entry.path.str(), true);
        }
        if (!ImGui::BeginPopupContextItem()) return;
        if (!row.entry.directory && browser.open_graph && graph_kind_of(row.entry.path.str())) {
            if (ImGui::MenuItem(tr("Open the graph"))) browser.open_graph(row.entry.path.str(), true);
            ImGui::Separator();
        }
        if (!row.entry.directory && browser.open_car && stock_item_of(row.entry.path.str())) {
            if (ImGui::MenuItem(tr("Open the car"))) (void)browser.open_car(row.entry.path.str());
            ImGui::Separator();
        }
        browser.chosen = static_cast<int>(&row - browser.rows.data()); // the menu's file is the one lit
        if (ImGui::MenuItem(tr("Copy the path"))) ImGui::SetClipboardText(row.entry.path.str().c_str());
        // A file on disk (not in a pack): its place shown.
        const auto origin = row.entry.directory ? std::nullopt : vfs->origin(row.entry.path);
        const bool on_disk = origin && !origin->archive;
        if (ImGui::MenuItem(tr("Show in Explorer"), nullptr, false, on_disk)) show_in_explorer(origin->location);
        ImGui::EndPopup();
    };
    const std::string place = "game\n" + browser.folder.key() + "\n" + filter;
    if (browser.tiles.on) {
        // The rows the filter leaves.
        std::vector<int> shown;
        int scroll_to = -1;
        for (int i = 0; i < static_cast<int>(browser.rows.size()); ++i) {
            if (!filter.empty() && lower(browser.rows[static_cast<std::size_t>(i)].entry.path.filename()).find(filter) == std::string::npos) continue;
            if (filter.empty() && browser.rows[static_cast<std::size_t>(i)].behind && browser.chosen != i) continue; // its model's tile stands for it
            if (scroll_to_chosen && browser.chosen == i) scroll_to = static_cast<int>(shown.size()) + (browser.folder.empty() ? 0 : 1);
            shown.push_back(i);
        }
        const int first = browser.folder.empty() ? 0 : 1; // the way up
        const auto row_at = [&](const int i) -> const AssetsBrowser::Row& { return browser.rows[static_cast<std::size_t>(shown[static_cast<std::size_t>(i - first)])]; };
        const auto events = draw_tiles(
            browser.tiles, "##assets_tiles", {list_width, height}, static_cast<int>(shown.size()) + first,
            place, place + "\n" + std::to_string(browser.listed_generation),
            [&](const int i) {
                if (i < first) return AssetTile{.name = tr("Up a folder"), .folder = true, .up = true};
                const auto& row = row_at(i);
                return AssetTile{.name = std::string(row.entry.path.filename()),
                                 .picture = row.entry.directory ? std::string() : row.entry.path.str(),
                                 .folder = row.entry.directory,
                                 .chosen = browser.chosen == shown[static_cast<std::size_t>(i - first)]};
            },
            browser.thumbnail, scroll_to, [&](const int i) {
                if (i >= first) file_menu(row_at(i));
            });
        if (events.clicked >= first) browser.chosen = shown[static_cast<std::size_t>(events.clicked - first)];
        if (events.opened >= first && row_at(events.opened).entry.directory) browser.folder = core::VirtualPath(row_at(events.opened).entry.path);
        else if (events.opened == 0 && first == 1) browser.folder = browser.folder.parent();
        else if (events.opened >= first && browser.open_consist && lower(row_at(events.opened).entry.path.str()).ends_with(".con"))
            browser.open_consist(row_at(events.opened).entry.path.str());
        else if (events.opened >= first && browser.open_car) (void)browser.open_car(row_at(events.opened).entry.path.str());
        if (shown.empty()) empty_note(filter.empty() ? tr("No files here.") : tr("Nothing found."));
    }
    if (!browser.tiles.on && ImGui::BeginTable("##assets_table", 3, ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV,
                          {list_width, height})) {
        table_from_top(browser, place);
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(tr("Name"), ImGuiTableColumnFlags_WidthStretch, 0.5f);
        ImGui::TableSetupColumn(tr("Size"), ImGuiTableColumnFlags_WidthFixed, 90.0f);
        ImGui::TableSetupColumn(tr("From"), ImGuiTableColumnFlags_WidthStretch, 0.4f);
        ImGui::TableHeadersRow();
        std::optional<core::VirtualPath> enter;
        if (!browser.folder.empty()) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (ImGui::Selectable(look::label(look::Icon::folder, tr(".. (up)##assets_up")).c_str(), false, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick)
                && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                enter = browser.folder.parent();
        }
        for (int i = 0; i < static_cast<int>(browser.rows.size()); ++i) {
            const auto& row = browser.rows[static_cast<std::size_t>(i)];
            const auto name = std::string(row.entry.path.filename());
            if (!filter.empty() && lower(name).find(filter) == std::string::npos) continue;
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            const std::string label = look::label(row.entry.directory ? look::Icon::folder : kind_icon(name), (name + "##asset" + std::to_string(i)).c_str());
            if (ImGui::Selectable(label.c_str(), browser.chosen == i, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick)) {
                browser.chosen = i;
                if (row.entry.directory && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) enter = row.entry.path;
                if (browser.open_consist && lower(name).ends_with(".con") && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) browser.open_consist(row.entry.path.str());
                if (!row.entry.directory && browser.open_car && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) (void)browser.open_car(row.entry.path.str());
            }
            if (scroll_to_chosen && browser.chosen == i) ImGui::SetScrollHereY(0.5f);
            if (!row.entry.directory) hover_preview(browser, row.entry.path.str());
            file_menu(row);
            ImGui::TableNextColumn();
            if (!row.entry.directory) ImGui::TextUnformatted(size_text(row.entry.size).c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(row.source.c_str());
        }
        ImGui::EndTable();
        if (enter) browser.folder = *enter;
    }
    if (browser.previews) {
        std::string path, name;
        if (browser.chosen >= 0 && static_cast<std::size_t>(browser.chosen) < browser.rows.size()
            && !browser.rows[static_cast<std::size_t>(browser.chosen)].entry.directory) {
            path = browser.rows[static_cast<std::size_t>(browser.chosen)].entry.path.str();
            name = std::string(browser.rows[static_cast<std::size_t>(browser.chosen)].entry.path.filename());
        }
        preview_splitter(browser, height);
        preview_pane(browser, path, name, height);
    }
    ImGui::End();
}

} // namespace openrts::editor

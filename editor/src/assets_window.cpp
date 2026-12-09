#include "assets_window.hpp"
#include "project_work.hpp"

#include <openrts/ui/text.hpp>

#include <imgui.h>

#include <algorithm>
#include <map>
#include <optional>
#include <string_view>
#include <cctype>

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

namespace {

[[nodiscard]] std::string lower(std::string_view text) {
    std::string out(text);
    for (auto& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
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
    if (bytes >= 1024 * 1024) std::snprintf(text, sizeof text, "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    else if (bytes >= 1024) std::snprintf(text, sizeof text, "%.1f KB", static_cast<double>(bytes) / 1024.0);
    else std::snprintf(text, sizeof text, "%llu B", static_cast<unsigned long long>(bytes));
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
void model_drag_source(std::string path) {
    std::replace(path.begin(), path.end(), '\\', '/');
    const auto low = lower(path);
    if (!low.ends_with(".s") && !low.ends_with(".gltf") && !low.ends_with(".glb")) return;
    if (!ImGui::BeginDragDropSource()) return;
    std::string payload = path;
    if (const auto at = low.rfind("shapes/"); at != std::string::npos && low.ends_with(".s")) payload = path.substr(at + 7);
    ImGui::SetDragDropPayload("OPENRTS_ASSET", payload.data(), payload.size());
    ImGui::TextUnformatted(trf("Place in the world: %s", payload.c_str()).c_str());
    ImGui::EndDragDropSource();
}

// The list, a splitter, the chosen file's picture and name at the window's
// right: the splitter dragged sets the picture's width.
constexpr float splitter_width = 8.0f;
constexpr float min_preview = 90.0f;
constexpr float min_list = 200.0f;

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

void preview_pane(AssetsBrowser& browser, const std::string& path, const std::string& name, const float height,
                  const char* note = nullptr) {
    ImGui::BeginChild("##assets_preview", {browser.preview_width, std::max(height, 1.0f)}, ImGuiChildFlags_Borders);
    if (path.empty()) {
        ImGui::TextWrapped("%s", note ? note : tr("Choose a model or an image: its picture here."));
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
            browser.source_rows.push_back({.name = std::string(rest), .index = static_cast<int>(i)});
        }
    }
    std::vector<AssetsBrowser::SourceRow> rows;
    rows.reserve(folders.size() + browser.source_rows.size());
    for (const auto& [name, counts] : folders) rows.push_back({.name = name, .folder = true, .failed = counts.first, .waiting = counts.second});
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
        browser.sources.clear();
        std::error_code ec;
        for (auto it = fs::recursive_directory_iterator(content, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (!it->is_regular_file(ec)) continue;
            auto relative = utf8(it->path().lexically_relative(content));
            if (relative.find(".tmp-") != std::string::npos || lower(relative).ends_with(".import.json5")) continue;
            browser.sources.push_back(std::move(relative));
        }
        std::sort(browser.sources.begin(), browser.sources.end());
        browser.source_status.assign(browser.sources.size(), source_unknown);
        browser.source_failed = browser.source_waiting = 0;
        for (std::size_t i = 0; i < browser.sources.size(); ++i) {
            browser.source_status[i] = status_of(work.source(browser.sources[i]));
            if (browser.source_status[i] == source_failed) ++browser.source_failed;
            else if (browser.source_status[i] == source_waiting) ++browser.source_waiting;
        }
        if (browser.source_failed + browser.source_waiting == 0) browser.only_problems = false;
        browser.sources_listed_at = now;
        ++browser.sources_version;
    }
    // The bar: building, the filter.
    if (ImGui::SmallButton(work.building() ? tr("Building...") : tr("Build (Ctrl+B)")) && !work.building()) work.build();
    ImGui::SameLine();
    ImGui::Checkbox(tr("Build when a file changes"), &work.auto_build);
    ImGui::SameLine();
    if (ImGui::SmallButton(tr("Open the built route's folder"))) show_in_explorer(work.output() / "route.orc");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("##sources_filter", tr("Search the whole project by name"), browser.source_filter, sizeof browser.source_filter);
    const std::string filter = lower(browser.source_filter);
    // What is in the route, what is not: the problems counted, shown alone
    // on a tick.
    ImGui::TextUnformatted(trf("Files in the project: %zu.", browser.sources.size()).c_str());
    if (browser.source_failed + browser.source_waiting == 0) {
        ImGui::SameLine();
        ImGui::TextDisabled("%s", work.building() ? tr("Building the route...") : tr("All are in the route."));
    } else {
        if (browser.source_failed) {
            ImGui::SameLine();
            ImGui::TextColored({1.0f, 0.45f, 0.4f, 1.0f}, "%s", trf("Not built, errors: %zu.", browser.source_failed).c_str());
        }
        if (browser.source_waiting) {
            ImGui::SameLine();
            ImGui::TextColored({1.0f, 0.8f, 0.3f, 1.0f}, "%s", trf("Changed, not built yet: %zu.", browser.source_waiting).c_str());
        }
        ImGui::SameLine();
        ImGui::Checkbox(tr("Show only these"), &browser.only_problems);
    }
    const bool flat = !filter.empty() || browser.only_problems;
    // Where: Content/, then a button per folder down to the shown one.
    if (!flat) {
        if (ImGui::SmallButton(tr("Content (the project's files)##sources_root"))) browser.source_folder.clear();
        std::size_t at = 0;
        const std::string& path = browser.source_folder;
        while (at < path.size()) {
            const auto slash = path.find('/', at);
            const auto end = slash == std::string::npos ? path.size() : slash;
            ImGui::SameLine();
            ImGui::TextDisabled("/");
            ImGui::SameLine();
            const std::string label = path.substr(at, end - at) + "##source_crumb" + path.substr(0, end);
            if (ImGui::SmallButton(label.c_str())) {
                browser.source_folder = path.substr(0, end);
                break;
            }
            at = end + 1;
        }
    } else {
        ImGui::TextDisabled("%s", browser.only_problems ? tr("Files with problems, the whole project:") : tr("Found in the whole project:"));
    }
    const std::string rows_key = browser.source_folder + '\n' + filter + (browser.only_problems ? "\n1\n" : "\n0\n") + std::to_string(browser.sources_version);
    if (rows_key != browser.source_rows_key) {
        make_source_rows(browser, filter);
        browser.source_rows_key = rows_key;
    }
    // Pictures come from the built route: the game shows it only when it is
    // the route open.
    const bool route_shown = [&] {
        const auto manifest = core::VirtualPath::parse("ROUTES/" + project.id + "/route.orc");
        return vfs && manifest && vfs->exists(*manifest);
    }();
    const float height = std::max(ImGui::GetContentRegionAvail().y, 1.0f);
    const float list_width = list_width_of(browser);
    std::optional<std::string> enter;
    if (ImGui::BeginTable("##sources_table", 2, ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV,
                          {list_width, height})) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(tr("Name"), ImGuiTableColumnFlags_WidthStretch, 0.6f);
        ImGui::TableSetupColumn(tr("In the route"), ImGuiTableColumnFlags_WidthStretch, 0.4f);
        ImGui::TableHeadersRow();
        if (!flat && !browser.source_folder.empty()) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (ImGui::Selectable(tr(".. (up)##sources_up"), false, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick)
                && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                const auto slash = browser.source_folder.rfind('/');
                enter = slash == std::string::npos ? std::string() : browser.source_folder.substr(0, slash);
            }
        }
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(browser.source_rows.size()));
        while (clipper.Step()) {
            for (int r = clipper.DisplayStart; r < clipper.DisplayEnd; ++r) {
                const auto& row = browser.source_rows[static_cast<std::size_t>(r)];
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                if (row.folder) {
                    const std::string folder = browser.source_folder.empty() ? row.name : browser.source_folder + "/" + row.name;
                    const std::string label = "[" + row.name + "]##source_folder" + folder;
                    if (ImGui::Selectable(label.c_str(), false, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick)
                        && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                        enter = folder;
                    if (ImGui::BeginPopupContextItem()) {
                        if (ImGui::MenuItem(tr("Show in Explorer"))) show_in_explorer(content / std::filesystem::path(std::u8string(folder.begin(), folder.end())));
                        ImGui::EndPopup();
                    }
                    ImGui::TableNextColumn();
                    if (row.failed) ImGui::TextColored({1.0f, 0.45f, 0.4f, 1.0f}, "%s", trf("errors: %zu", row.failed).c_str());
                    else if (row.waiting) ImGui::TextColored({1.0f, 0.8f, 0.3f, 1.0f}, "%s", trf("not built yet: %zu", row.waiting).c_str());
                    continue;
                }
                const auto& source = browser.sources[static_cast<std::size_t>(row.index)];
                const std::string label = row.name + "##source" + source;
                if (ImGui::Selectable(label.c_str(), browser.chosen_source == source, ImGuiSelectableFlags_SpanAllColumns))
                    browser.chosen_source = source;
                if (route_shown) hover_preview(browser, built_path(project, source));
                model_drag_source(source);
                if (ImGui::BeginPopupContextItem()) {
                    if (ImGui::MenuItem(tr("Import again"), nullptr, false, !work.building())) work.build({source}, true);
                    if (ImGui::MenuItem(tr("Show in Explorer"))) show_in_explorer(content / std::filesystem::path(std::u8string(source.begin(), source.end())));
                    if (ImGui::MenuItem(tr("Copy the path"))) ImGui::SetClipboardText(source.c_str());
                    ImGui::EndPopup();
                }
                ImGui::TableNextColumn();
                const auto status = browser.source_status[static_cast<std::size_t>(row.index)];
                if (status == source_failed) {
                    ImGui::TextColored({1.0f, 0.45f, 0.4f, 1.0f}, "%s", trf("no, an error: %s", work.source(source).message.c_str()).c_str());
                } else if (status == source_waiting) {
                    ImGui::TextColored({1.0f, 0.8f, 0.3f, 1.0f}, "%s", work.source(source).known ? tr("changed, not built yet") : tr("new, not built yet"));
                } else if (status == source_unknown) {
                    ImGui::TextDisabled("%s", work.building() ? tr("building...") : tr("not built yet"));
                } else {
                    ImGui::TextDisabled("%s", tr("yes"));
                }
            }
        }
        ImGui::EndTable();
    }
    if (enter) browser.source_folder = *enter;
    if (browser.previews) {
        // The chosen source as the game reads it (its built file).
        std::string path;
        if (!browser.chosen_source.empty() && route_shown) path = built_path(project, browser.chosen_source);
        const auto slash = browser.chosen_source.rfind('/');
        const std::string name = slash == std::string::npos ? browser.chosen_source : browser.chosen_source.substr(slash + 1);
        preview_splitter(browser, height);
        preview_pane(browser, path, name, height,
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
        const bool sources = ImGui::BeginTabItem(project_tab.c_str());
        if (sources) ImGui::EndTabItem();
        if (ImGui::BeginTabItem(tr("The game's files###assets_vfs"), nullptr, browser.reveal.empty() ? 0 : ImGuiTabItemFlags_SetSelected))
            ImGui::EndTabItem();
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
    if (ImGui::SmallButton(tr("Root##assets_root"))) browser.folder = {};
    {
        std::string so_far;
        const std::string& path = browser.folder.str();
        std::size_t at = 0;
        while (at < path.size()) {
            const auto slash = path.find('/', at);
            const auto part = path.substr(at, slash == std::string::npos ? std::string::npos : slash - at);
            so_far += (so_far.empty() ? "" : "/") + part;
            ImGui::SameLine();
            ImGui::TextDisabled("/");
            ImGui::SameLine();
            const std::string label = part + "##crumb" + so_far;
            if (ImGui::SmallButton(label.c_str())) {
                if (auto parsed = core::VirtualPath::parse(so_far)) browser.folder = *parsed;
            }
            if (slash == std::string::npos) break;
            at = slash + 1;
        }
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("##assets_filter", tr("Filter by name"), browser.filter, sizeof browser.filter);
    const std::string filter = lower(browser.filter);
    ImGui::TextDisabled("%s", tr("Double click: into a folder. Files from GLOBAL, TRAINS and packs are read only here."));
    ImGui::SameLine();
    ImGui::Checkbox(tr("Pictures"), &browser.previews);
    const float height = std::max(ImGui::GetContentRegionAvail().y, 1.0f);
    const float list_width = list_width_of(browser);
    if (ImGui::BeginTable("##assets_table", 3, ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV,
                          {list_width, height})) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(tr("Name"), ImGuiTableColumnFlags_WidthStretch, 0.5f);
        ImGui::TableSetupColumn(tr("Size"), ImGuiTableColumnFlags_WidthFixed, 90.0f);
        ImGui::TableSetupColumn(tr("From"), ImGuiTableColumnFlags_WidthStretch, 0.4f);
        ImGui::TableHeadersRow();
        std::optional<core::VirtualPath> enter;
        if (!browser.folder.empty()) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (ImGui::Selectable(tr(".. (up)##assets_up"), false, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick)
                && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                enter = browser.folder.parent();
        }
        for (int i = 0; i < static_cast<int>(browser.rows.size()); ++i) {
            const auto& row = browser.rows[static_cast<std::size_t>(i)];
            const auto name = std::string(row.entry.path.filename());
            if (!filter.empty() && lower(name).find(filter) == std::string::npos) continue;
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            const std::string label = (row.entry.directory ? "[" + name + "]" : name) + "##asset" + std::to_string(i);
            if (ImGui::Selectable(label.c_str(), browser.chosen == i, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick)) {
                browser.chosen = i;
                if (row.entry.directory && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) enter = row.entry.path;
            }
            if (scroll_to_chosen && browser.chosen == i) ImGui::SetScrollHereY(0.5f);
            if (!row.entry.directory) {
                hover_preview(browser, row.entry.path.str());
                model_drag_source(row.entry.path.str());
            }
            if (ImGui::BeginPopupContextItem()) {
                if (ImGui::MenuItem(tr("Copy the path"))) ImGui::SetClipboardText(row.entry.path.str().c_str());
                // A file on disk (not in a pack): its place shown.
                const auto origin = row.entry.directory ? std::nullopt : vfs->origin(row.entry.path);
                const bool on_disk = origin && !origin->archive;
                if (ImGui::MenuItem(tr("Show in Explorer"), nullptr, false, on_disk)) show_in_explorer(origin->location);
                ImGui::EndPopup();
            }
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

// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "graph_window.hpp"

#include <openrts/core/hash.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/project/build.hpp>
#include <openrts/project/project.hpp>
#include <openrts/ui/game_view.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include <imgui_internal.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>

namespace openrts::editor {

namespace look = ui::look;
namespace colour = ui::look::colour;
namespace fs = std::filesystem;
using ui::tr;
using ui::trf;

namespace {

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

[[nodiscard]] bool inside(const fs::path& file, const fs::path& folder) {
    if (folder.empty()) return false;
    std::error_code ec;
    const auto a = core::fold_case(utf8(fs::weakly_canonical(file, ec))), b = core::fold_case(utf8(fs::weakly_canonical(folder, ec)));
    return a.size() > b.size() && a.starts_with(b) && a[b.size()] == '/';
}

// Dragged, it makes what is before it (`grows` 1) or after it (-1) larger.
void splitter(const char* id, const bool upright, const float length, float& size, const float least, const float most, const float grows) {
    const float thick = look::px(6.0f);
    ImGui::InvisibleButton(id, upright ? ImVec2{thick, length} : ImVec2{length, thick});
    const bool held = ImGui::IsItemActive();
    if (held || ImGui::IsItemHovered()) ImGui::SetMouseCursor(upright ? ImGuiMouseCursor_ResizeEW : ImGuiMouseCursor_ResizeNS);
    if (held) size = std::clamp(size + grows * (upright ? ImGui::GetIO().MouseDelta.x : ImGui::GetIO().MouseDelta.y) / look::scale(), least, (std::max)(most, least));
    const auto low = ImGui::GetItemRectMin(), high = ImGui::GetItemRectMax();
    const auto tone = look::u32(held ? colour::accent : ImGui::IsItemHovered() ? colour::rim : colour::border_soft);
    if (upright) ImGui::GetWindowDrawList()->AddLine({(low.x + high.x) * 0.5f, low.y}, {(low.x + high.x) * 0.5f, high.y}, tone, look::px(1.0f));
    else ImGui::GetWindowDrawList()->AddLine({low.x, (low.y + high.y) * 0.5f}, {high.x, (low.y + high.y) * 0.5f}, tone, look::px(1.0f));
}

// The open one of tabs inside a window stands out from it (a docked window's
// tab joins its window, and is of its colour).
struct OpenTab {
    OpenTab() {
        ImGui::PushStyleColor(ImGuiCol_TabSelected, colour::raised);
        ImGui::PushStyleColor(ImGuiCol_TabDimmedSelected, colour::raised);
    }
    ~OpenTab() { ImGui::PopStyleColor(2); }
    OpenTab(const OpenTab&) = delete;
    OpenTab& operator=(const OpenTab&) = delete;
};

// A document's weight on the undo, about.
[[nodiscard]] std::size_t weight_of(const std::vector<graph::Node>& nodes, const std::vector<graph::Link>& links) {
    std::size_t out = links.size() * 260;
    for (const auto& n : nodes) out += 420 + weight_of(n.nodes, n.links);
    return out;
}

} // namespace

std::size_t GraphFile::errors() const noexcept {
    return static_cast<std::size_t>(std::count_if(messages.begin(), messages.end(), [](const graph::Message& m) { return m.severity == graph::Message::Severity::error; }));
}

std::string GraphFile::title() const {
    const auto name = place.name();
    return kind && core::fold_case(name).ends_with(kind->extension) ? name.substr(0, name.size() - kind->extension.size()) : name;
}

GraphWindow::~GraphWindow() = default;

fs::path GraphWindow::content() const { return frame_.project ? frame_.project->content() : fs::path(); }

GraphFrame GraphWindow::companion_frame() const {
    return {.bridge = frame_.bridge, .vfs = frame_.vfs, .content = content(), .settings = frame_.settings, .seconds = frame_.seconds};
}

GraphCanvasFrame GraphWindow::canvas_frame(GraphFile& file) const {
    return {.editing = file.editing.get(), .companion = file.companion.get(), .messages = &file.messages, .messages_version = file.messages_version, .live = file.companion->live(),
            .read_only = file.read_only};
}

GraphFormFrame GraphWindow::form_frame(GraphFile& file) const {
    return {.editing = file.editing.get(), .companion = file.companion.get(), .messages = &file.messages, .read_only = file.read_only};
}

// --- the files that are open ------------------------------------------------------------------

GraphFile* GraphWindow::shown() noexcept {
    for (const auto& f : files_)
        if (f->id == shown_) return f.get();
    return files_.empty() ? nullptr : files_.front().get();
}

GraphFile* GraphWindow::find(const std::string& key) noexcept {
    for (const auto& f : files_)
        if (!key.empty() && f->place.key() == key) return f.get();
    return nullptr;
}

void GraphWindow::show(GraphFile& file) {
    shown_ = ask_tab_ = file.id;
    if (!open_ || files_.empty()) fit_ = 6;
    open_ = show_ = true;
}

bool GraphWindow::has_keys() const noexcept { return open_ && focused_ && ImGui::GetFrameCount() - drawn_at_ <= 1; }

UndoStack* GraphWindow::undo() noexcept {
    auto* file = open_ && worked_in_ && ImGui::GetFrameCount() - drawn_at_ <= 1 ? shown() : nullptr;
    return file ? &file->undo : nullptr;
}

std::string GraphWindow::open_text(const GraphKind& kind, GraphPlace place, const std::string& bytes, const bool read_only) {
    std::vector<graph::Message> messages;
    auto document = graph::read(bytes, messages);
    if (!document) return messages.empty() ? std::string(tr("the file is no graph")) : messages.front().shown();
    if (document->kind != kind.schema->kind) return trf("a graph of the kind \"%s\", not \"%s\"", document->kind.c_str(), kind.schema->kind.c_str());
    // What could not be read of it would be gone with the first save.
    const auto broken = std::find_if(messages.begin(), messages.end(), [](const graph::Message& m) { return m.severity == graph::Message::Severity::error; });
    if (broken != messages.end()) return trf("the file has an error, set it right in a text editor first: %s", broken->shown().c_str());
    auto file = std::make_unique<GraphFile>();
    file->kind = &kind;
    file->place = std::move(place);
    file->read_only = read_only;
    file->comments = !read_only && graph::has_comments(bytes);
    file->editing = std::make_unique<graph::Editing>(*kind.schema, std::move(*document));
    file->companion = kind.companion ? kind.companion() : std::make_unique<GraphCompanion>();
    file->saved = file->text = graph::write(file->editing->document());
    file->text_of = file->editing->revision();
    file->id = next_id_++;
    if (!file->place.file.empty()) {
        std::error_code ec;
        file->file_time = fs::last_write_time(file->place.file, ec);
        file->file_size = fs::file_size(file->place.file, ec);
    }
    auto* raw = file.get();
    file->editing->on_step([raw](const std::string& name, const graph::Editing::State& before, const graph::Editing::State& after) {
        const auto bytes_of = [](const graph::Editing::State& s) { return weight_of(s.document->nodes, s.document->links); };
        raw->undo.push({.name = name,
                        .undo = [raw, before] { raw->editing->put(before); },
                        .redo = [raw, after] { raw->editing->put(after); },
                        .bytes = bytes_of(before) + bytes_of(after)});
    });
    show(*file);
    files_.push_back(std::move(file));
    return {};
}

std::string GraphWindow::open_file(const fs::path& path) {
    const auto* kind = graph_kind_of(utf8(path.filename()));
    if (!kind) return tr("the file is no graph");
    GraphPlace place{.file = path};
    if (inside(path, content())) {
        std::error_code ec;
        place.source = utf8(fs::relative(path, content(), ec));
    }
    if (auto* there = find(place.key())) return show(*there), std::string();
    const auto bytes = bytes_of(path);
    if (!bytes) return trf("the file does not open: %s", utf8(path.filename()).c_str());
    return open_text(*kind, std::move(place), *bytes, false);
}

std::string GraphWindow::open_source(const std::string& source) {
    if (!frame_.project) return tr("No project is open.");
    return open_file(content() / from_utf8(source));
}

std::string GraphWindow::open_game(const std::string& path) {
    const auto parsed = core::VirtualPath::parse(path);
    if (!frame_.vfs || !parsed) return tr("the game's files are not there yet");
    // The open project's built route: the file it was built of.
    if (frame_.project) {
        const auto route = core::fold_case("ROUTES/" + frame_.project->id + "/");
        std::error_code ec;
        if (core::fold_case(parsed->str()).starts_with(route))
            if (const auto file = content() / from_utf8(parsed->str().substr(route.size())); fs::is_regular_file(file, ec)) return open_file(file);
    }
    const auto* kind = graph_kind_of(path);
    if (!kind) return tr("the file is no graph");
    const auto origin = frame_.vfs->origin(*parsed);
    GraphPlace place{.game = parsed->str()};
    // A mod's folder is worked on; the game's own files and archives are looked at.
    const bool own = origin && !origin->archive && origin->layer == core::VfsLayer::mod;
    if (own) place.file = origin->location;
    if (auto* there = find(place.key())) return show(*there), std::string();
    std::string error;
    const auto bytes = frame_.vfs->read(*parsed, &error);
    if (!bytes) return trf("the file does not open: %s", error.c_str());
    return open_text(*kind, std::move(place), *bytes, !own);
}

void GraphWindow::close(const int id) {
    std::erase_if(files_, [&](const auto& f) { return f->id == id; });
    if (shown_ == id) shown_ = files_.empty() ? 0 : files_.back()->id;
}

// --- saving ---------------------------------------------------------------------------------------

bool GraphWindow::save(GraphFile& file, std::string& error) {
    if (file.read_only || file.place.file.empty()) {
        error = tr("it has no file of its own yet");
        return false;
    }
    after_change(file);
    std::error_code ec;
    fs::create_directories(file.place.file.parent_path(), ec);
    if (!project::write_file_atomically(file.place.file, file.text)) {
        error = trf("the file is not written: %s", utf8(file.place.file).c_str());
        return false;
    }
    file.saved = file.text;
    file.outside.reset();
    file.comments = false; // they are gone
    file.file_time = fs::last_write_time(file.place.file, ec);
    file.file_size = fs::file_size(file.place.file, ec);
    if (inside(file.place.file, content()) && frame_.saved) frame_.saved();
    return true;
}

std::size_t GraphWindow::unsaved() const noexcept {
    return static_cast<std::size_t>(std::count_if(files_.begin(), files_.end(), [](const auto& f) { return f->unsaved(); }));
}

std::vector<std::string> GraphWindow::unsaved_names() const {
    std::vector<std::string> out;
    for (const auto& f : files_)
        if (f->unsaved()) out.push_back(f->title());
    return out;
}

bool GraphWindow::save_all(std::string& error) {
    for (const auto& f : files_)
        if (f->unsaved() && !save(*f, error)) {
            error = trf("the graph \"%s\"", f->title().c_str()) + ": " + error;
            show(*f);
            return false;
        }
    return true;
}

void GraphWindow::unsaved_parts(std::vector<UnsavedPart>& out) {
    for (const auto& f : files_) {
        // (A drag under way is not whole yet: as it was before it.)
        if (!f->unsaved()) continue;
        out.push_back({.unit = {unit_kind, f->place.source.empty() ? f->place.key() : f->place.source},
                       .version = core::hash64(f->text),
                       .note = mcp::object_value({{"file", mcp::string_value(utf8(f->place.file))}, {"source", mcp::string_value(f->place.source)}})});
    }
}

project::AutosaveStore::Make GraphWindow::unsaved_files(const UnsavedPart& part) const {
    for (const auto& f : files_) {
        if (part.unit.name != (f->place.source.empty() ? f->place.key() : f->place.source)) continue;
        project::AutosaveFile file{.path = utf8(f->place.file), .bytes = f->text};
        if (frame_.project && inside(f->place.file, frame_.project->root)) {
            std::error_code ec;
            file.path = utf8(fs::relative(f->place.file, frame_.project->root, ec));
        }
        return [file] { return std::vector<project::AutosaveFile>{file}; };
    }
    return {};
}

std::string GraphWindow::restore(const project::AutosavePart& part) {
    if (part.files.empty()) return {};
    const auto text = [&](const char* name) {
        const auto* v = part.note.find(name);
        return v && v->is_string() ? v->string : std::string();
    };
    const auto file = !text("source").empty() && frame_.project ? content() / from_utf8(text("source")) : from_utf8(text("file"));
    const auto* kind = graph_kind_of(utf8(file.filename()));
    if (!kind) return tr("the file is no graph");
    std::error_code ec;
    if (fs::is_regular_file(file, ec)) {
        if (const auto error = open_file(file); !error.empty()) return error;
    } else {
        GraphPlace place{.file = file, .source = text("source")};
        if (const auto error = open_text(*kind, std::move(place), part.files.front().bytes, false); !error.empty()) return error;
        files_.back()->saved.clear(); // no file has it
        return {};
    }
    auto& open = *shown();
    if (open.unsaved()) return tr("another one is open and not saved");
    std::vector<graph::Message> messages;
    auto document = graph::read(part.files.front().bytes, messages);
    if (!document) return messages.empty() ? std::string(tr("the file is no graph")) : messages.front().shown();
    open.editing->replace(std::move(*document), tr("The autosave's copy"));
    after_change(open);
    return {};
}

// --- each frame --------------------------------------------------------------------------------------

void GraphWindow::after_change(GraphFile& file) {
    if (file.text_of == file.editing->revision()) return;
    file.text_of = file.editing->revision();
    file.text = graph::write(file.editing->document());
}

void GraphWindow::check(GraphFile& file) {
    const auto revision = file.editing->revision(), names = file.companion->names_version();
    if (file.checked_once && file.checked == revision && file.checked_names == names) return;
    file.checked_once = true;
    file.checked = revision;
    file.checked_names = names;
    ++file.messages_version;
    file.messages = graph::check(file.editing->document(), file.editing->schema());
    // Beyond the schema only what the schema lets through: nothing is said twice.
    if (!graph::has_errors(file.messages)) {
        for (auto& m : file.companion->check(file.editing->document())) {
            const bool said = std::any_of(file.messages.begin(), file.messages.end(), [&](const graph::Message& other) { return other.where == m.where && other.text == m.text; });
            if (!said) file.messages.push_back(std::move(m));
        }
    }
    std::stable_partition(file.messages.begin(), file.messages.end(), [](const graph::Message& m) { return m.severity == graph::Message::Severity::error; });
}

void GraphWindow::take_outside(GraphFile& file) {
    if (!file.outside) return;
    const auto bytes = *std::exchange(file.outside, std::nullopt);
    std::vector<graph::Message> messages;
    auto document = graph::read(bytes, messages);
    if (!document || graph::has_errors(messages) || document->kind != file.kind->schema->kind) {
        // (Its author may be halfway: it is looked at again as it changes.)
        look::toast(look::Icon::warning, trf("%s was changed outside, and there is an error in it: what is here stays", file.title().c_str()), look::Tone::warn, 5.0f, "graph_outside");
        return;
    }
    file.editing->replace(std::move(*document), tr("The file read again"));
    after_change(file);
    file.saved = file.text;
    file.comments = graph::has_comments(bytes);
    look::toast(look::Icon::refresh, trf("%s was changed outside: read again", file.title().c_str()), look::Tone::neutral, 4.0f, "graph_outside");
}

void GraphWindow::look_at_file(GraphFile& file) {
    const double now = ImGui::GetTime();
    if (file.place.file.empty() || now - file.looked < 1.0) return;
    file.looked = now;
    std::error_code ec;
    const auto time = fs::last_write_time(file.place.file, ec);
    if (ec) return;
    const auto size = fs::file_size(file.place.file, ec);
    if (ec || (time == file.file_time && size == file.file_size)) return;
    const auto bytes = bytes_of(file.place.file);
    if (!bytes) return;
    file.file_time = time;
    file.file_size = size;
    if (*bytes == file.saved) return;
    file.outside = bytes;
    // Nothing of one's own is lost: at once.
    if (!file.unsaved() && !file.editing->under_way()) take_outside(file);
}

void GraphWindow::update(const GraphWindowFrame& frame) {
    frame_ = frame;
    // Another project (or none): what is open stays, and is the project's or not.
    if (const auto root = frame_.project ? frame_.project->root : fs::path(); root != root_) {
        root_ = root;
        std::error_code ec;
        for (const auto& f : files_)
            if (!f->place.file.empty()) f->place.source = inside(f->place.file, content()) ? utf8(fs::relative(f->place.file, content(), ec)) : std::string();
    }
    for (const auto& f : files_) {
        if (!f->editing->under_way()) after_change(*f);
        look_at_file(*f);
    }
    if (auto* file = shown()) {
        const bool seen = open_ && drawn_;
        if (seen) file->companion->update(companion_frame(), file->place, file->editing->document(), file->editing->revision());
        check(*file);
    }
}

// --- the window -----------------------------------------------------------------------------------------

void GraphWindow::draw_window() {
    focused_ = drawn_ = false;
    if (!open_) return;
    ui::dockable_next_window();
    ImGui::SetNextWindowSize({look::px(1100.0f), look::px(700.0f)}, ImGuiCond_FirstUseEver);
    const auto* file = shown();
    const auto title = (file ? trf("Graph: %s", file->title().c_str()) : std::string(tr("Graph##window"))) + window;
    constexpr auto still = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
    bool seen = true;
    if (full_) {
        // Its own window over the others' places: its tab there is as it was.
        const auto* viewport = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(viewport->WorkPos);
        ImGui::SetNextWindowSize(viewport->WorkSize);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
        ImGui::Begin(full_window, nullptr, still | ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking);
        ImGui::PopStyleVar();
    } else {
        seen = ImGui::Begin(title.c_str(), &open_, still);
    }
    if (seen) {
        focused_ = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows | ImGuiFocusedFlags_NoPopupHierarchy);
        drawn_ = true;
        drawn_at_ = ImGui::GetFrameCount();
        if (const auto* nav = ImGui::GetCurrentContext()->NavWindow; focused_) worked_in_ = true;
        else if (nav && !(nav->Flags & (ImGuiWindowFlags_Popup | ImGuiWindowFlags_Modal | ImGuiWindowFlags_ChildMenu)) && !std::strstr(nav->Name, "##MainMenuBar")) worked_in_ = false;
        if (files_.empty()) {
            const float tall = ImGui::GetContentRegionAvail().y;
            ImGui::BeginChild("##graph_empty", {0.0f, tall * 0.62f});
            look::empty_state(look::Icon::graph, tr("No graph is open"), tr("Double click one in Assets, or make a new one."));
            ImGui::EndChild();
            const bool can_open = frame_.bridge && frame_.bridge->open_files;
            float wide = 0.0f;
            for (const auto& kind : graph_kinds()) wide += look::button_width(look::Icon::plus, trf("New: %s", tr(kind.what)).c_str()) + ImGui::GetStyle().ItemSpacing.x;
            if (can_open) wide += look::button_width(look::Icon::folder, tr("Open a file..."));
            ImGui::SetCursorPosX((std::max)((ImGui::GetWindowWidth() - wide) * 0.5f, ImGui::GetStyle().WindowPadding.x));
            for (const auto& kind : graph_kinds()) {
                if (look::button(look::Icon::plus, trf("New: %s", tr(kind.what)).c_str(), {.primary = true})) ask_new(kind, {}, {});
                ui::same_line_if_fits(look::button_width(look::Icon::folder, tr("Open a file...")));
            }
            if (can_open && look::button(look::Icon::folder, tr("Open a file...")))
                for (const auto& chosen : frame_.bridge->open_files(tr("Graph files"), "*.animgraph.json5"))
                    if (const auto error = open_file(chosen); !error.empty()) message_ = error;
            if (!message_.empty()) look::note(look::Icon::error, message_.c_str(), look::Tone::bad);
        } else {
            message_.clear();
            tabs();
            if (auto* now = shown()) {
                keys(*now);
                body(*now);
                now->form.settle(*now->editing);
                // Little room where it is docked (a small screen): over the whole editor.
                if (fit_ > 0 && --fit_ == 0 && !full_ && (now->canvas.room().x < look::px(440.0f) || now->canvas.room().y < look::px(240.0f))) set_full(true);
            }
        }
    }
    ImGui::End();
    if (!seen)
        if (auto* now = shown()) now->companion->shown(false);
    dialogs();
}

void GraphWindow::tabs() {
    const OpenTab open_tab;
    if (!ImGui::BeginTabBar("##graphs", ImGuiTabBarFlags_Reorderable | ImGuiTabBarFlags_FittingPolicyScroll | ImGuiTabBarFlags_AutoSelectNewTabs)) return;
    std::optional<int> close_now;
    int selected = 0;
    for (const auto& f : files_) {
        bool stays = true;
        const auto name = f->title() + "###graph" + std::to_string(f->id);
        const auto flags = (f->unsaved() ? ImGuiTabItemFlags_UnsavedDocument : 0) | (ask_tab_ == f->id ? ImGuiTabItemFlags_SetSelected : 0);
        if (ImGui::BeginTabItem(name.c_str(), &stays, flags)) {
            selected = f->id;
            ImGui::EndTabItem();
        }
        if (!stays) close_now = f->id;
    }
    ImGui::EndTabBar();
    if (ask_tab_ == 0 || selected == ask_tab_) {
        if (selected != 0 && selected != shown_) {
            if (auto* before = shown()) before->companion->shown(false);
            shown_ = selected;
        }
        ask_tab_ = 0;
    }
    if (close_now) {
        const auto it = std::find_if(files_.begin(), files_.end(), [&](const auto& f) { return f->id == *close_now; });
        if ((*it)->unsaved()) closing_ = *close_now, ask_closing_ = true, closing_error_.clear();
        else close(*close_now);
    }
}

void GraphWindow::toolbar(GraphFile& file) {
    auto& editing = *file.editing;
    const bool may = !file.read_only;
    const auto beside = [](const look::Icon icon, const char* text, const look::ButtonLook& how = {}) {
        ui::same_line_if_fits(look::button_width(icon, text, how));
        return look::button(icon, text, how);
    };
    if (may) {
        if (look::button(look::Icon::save, tr("Save"), {.enabled = file.unsaved()})) {
            std::string error;
            if (save(file, error)) look::toast(look::Icon::check, tr("Saved"), look::Tone::good);
            else look::toast(look::Icon::error, error, look::Tone::bad, 6.0f);
        }
        if (beside(look::Icon::undo, tr("Undo"), {.enabled = file.undo.can_undo()})) (void)file.undo.undo();
        if (beside(look::Icon::redo, tr("Redo"), {.enabled = file.undo.can_redo()})) (void)file.undo.redo();
        if (beside(look::Icon::plus, tr("Add a node"), {.primary = editing.nodes().empty()})) file.canvas.ask_add();
        if (beside(look::Icon::none, tr("Put in order"), {.enabled = !editing.nodes().empty()})) file.canvas.arrange(canvas_frame(file));
        const bool several = editing.choice().nodes.size() + (editing.choice().any ? 1 : 0) > 1;
        if (beside(look::Icon::none, tr("Align"), {.enabled = several, .menu = true})) ImGui::OpenPopup("##align");
        if (ImGui::BeginPopup("##align")) {
            static constexpr std::pair<const char*, graph::Align> ways[] = {
                {"By the left edge", graph::Align::left}, {"By the middle, one under another", graph::Align::centre}, {"By the right edge", graph::Align::right},
                {"By the top edge", graph::Align::top},   {"By the middle, in a row", graph::Align::middle},          {"By the bottom edge", graph::Align::bottom},
                {"Even gaps across", graph::Align::across}, {"Even gaps down", graph::Align::down}};
            for (const auto& [name, how] : ways)
                if (ImGui::MenuItem(tr(name))) file.canvas.align(canvas_frame(file), how);
            ImGui::EndPopup();
        }
        if (beside(look::Icon::none, tr("Show all"))) file.canvas.show_all();
    } else {
        if (look::button(look::Icon::none, tr("Show all"))) file.canvas.show_all();
    }
    if (beside(look::Icon::centre, tr("To the chosen"), {.enabled = !editing.choice().empty()})) file.canvas.show_chosen();
    if (beside(look::Icon::fullscreen, full_ ? tr("Back to its place") : tr("Whole window"))) set_full(!full_);
}

void GraphWindow::path_row(GraphFile& file) {
    auto& editing = *file.editing;
    const auto inside_now = editing.inside();
    const look::ButtonLook quiet{.quiet = true};
    // From the whole graph down to the open one: a click goes there.
    std::optional<std::string> go;
    if (look::button(look::Icon::graph, (file.title() + "##top").c_str(), {.selected = inside_now.empty(), .quiet = true})) go = std::string();
    std::size_t at = 0;
    while (at < inside_now.size()) {
        const auto slash = inside_now.find('/', at);
        const auto end = slash == std::string::npos ? inside_now.size() : slash;
        const auto label = inside_now.substr(at, end - at) + "##" + inside_now.substr(0, end);
        const char* arrow = look::glyph(look::Icon::chevron_right);
        ui::same_line_if_fits(ImGui::CalcTextSize(arrow).x + look::button_width(look::Icon::none, label.c_str(), quiet));
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", arrow);
        ImGui::SameLine(0.0f, 0.0f);
        if (look::button(look::Icon::none, label.c_str(), {.selected = end == inside_now.size(), .quiet = true})) go = inside_now.substr(0, end);
        at = end + 1;
    }
    if (go) (void)editing.enter(*go);
    // The search at the row's right end.
    const float wide = look::px(230.0f);
    ui::same_line_if_fits(wide);
    const float x = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - wide;
    if (x > ImGui::GetCursorPosX()) ImGui::SetCursorPosX(x);
    ImGui::SetNextItemWidth((std::min)(wide, ImGui::GetContentRegionAvail().x));
    look::search_field("##graph_search", tr("Find a node or a parameter"), file.search, sizeof file.search);
    const bool typing = ImGui::IsItemActive(), enter = ImGui::IsItemDeactivated() && ImGui::IsKeyPressed(ImGuiKey_Enter);
    const auto low = ImGui::GetItemRectMin(), high = ImGui::GetItemRectMax();
    if (!file.search[0]) return;
    const auto key = std::string(file.search) + "|" + std::to_string(editing.revision());
    if (key != file.found_key) {
        file.found_key = key;
        file.found = graph::search(editing.document(), editing.schema(), file.search);
    }
    const auto jump = [&](const graph::Found& found) {
        if (!found.place.parameter.empty()) {
            file.form.open_parameter(found.place.parameter);
            ask_side_ = 1;
        } else {
            editing.go(found.place);
            file.canvas.show_chosen();
            ask_side_ = 0;
        }
        file.search[0] = '\0';
    };
    if (enter && !file.found.empty()) return jump(file.found.front());
    // What was found, under the field, while it is typed in or the list is
    // under the mouse.
    ImGui::SetNextWindowPos({(std::max)(high.x - look::px(320.0f), ImGui::GetWindowPos().x), high.y + look::px(2.0f)});
    ImGui::SetNextWindowSize({look::px(320.0f), 0.0f});
    ImGui::SetNextWindowSizeConstraints({look::px(320.0f), 0.0f}, {look::px(320.0f), look::px(320.0f)});
    ImGui::PushStyleColor(ImGuiCol_WindowBg, colour::raised);
    (void)low;
    if (ImGui::Begin("##graph_found", nullptr,
                     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoFocusOnAppearing
                         | ImGuiWindowFlags_AlwaysAutoResize)) {
        if (typing) ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
        constexpr std::size_t most = 40;
        for (std::size_t i = 0; i < file.found.size() && i < most; ++i) {
            const auto& found = file.found[i];
            ImGui::PushID(static_cast<int>(i));
            const auto icon = found.place.parameter.empty() ? look::Icon::graph : look::Icon::sliders;
            const bool chosen = ImGui::Selectable(look::label(icon, found.name.c_str()).c_str());
            look::row_note(found.words.c_str());
            ImGui::PopID();
            if (chosen) {
                jump(found);
                break;
            }
        }
        if (file.found.empty()) look::hint(tr("Nothing found."));
        else if (file.found.size() > most) look::hint(trf("And %zu more.", file.found.size() - most).c_str());
    }
    ImGui::End();
    ImGui::PopStyleColor();
}

void GraphWindow::notes(GraphFile& file) {
    if (file.read_only) {
        look::note(look::Icon::lock, tr("One of the game's own files: it is only looked at here."), look::Tone::neutral);
        ui::same_line_if_fits(look::button_width(look::Icon::copy, tr("Save a copy...")));
        if (look::button(look::Icon::copy, tr("Save a copy..."))) begin_copy(file);
    }
    if (file.comments) {
        look::note(look::Icon::warning, tr("There are comments in the file: a save will not keep them."), look::Tone::warn);
        ui::same_line_if_fits(look::button_width(look::Icon::none, tr("I see")));
        if (look::button(look::Icon::none, tr("I see"))) file.comments = false;
    }
    if (file.outside) {
        look::note(look::Icon::warning, tr("The file was changed outside, and there are changes not saved here."), look::Tone::warn);
        if (look::button(look::Icon::refresh, tr("Take the file's"))) take_outside(file);
        ui::same_line_if_fits(look::button_width(look::Icon::none, tr("Keep what is here")));
        if (look::button(look::Icon::none, tr("Keep what is here"))) file.outside.reset();
    }
}

void GraphWindow::problems(GraphFile& file, const float height) {
    const auto errors = file.errors(), warnings = file.messages.size() - errors;
    const auto words = file.messages.empty() ? std::string(tr("Nothing wrong found"))
                                             : (errors > 0 ? trf("Errors: %zu", errors) : std::string()) + (errors > 0 && warnings > 0 ? ". " : "") + (warnings > 0 ? trf("Warnings: %zu", warnings) : std::string());
    const auto tone = errors > 0 ? look::Tone::bad : warnings > 0 ? look::Tone::warn : look::Tone::good;
    const auto icon = errors > 0 ? look::Icon::error : warnings > 0 ? look::Icon::warning : look::Icon::check;
    if (file.messages.empty()) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(look::tone_colour(tone), "%s %s", look::glyph(icon), words.c_str());
        return;
    }
    if (look::button(problems_open_ ? look::Icon::chevron_down : look::Icon::chevron_right, (words + "###graph_problems").c_str(), {.quiet = true, .tone = tone})) problems_open_ = !problems_open_;
    if (!problems_open_) {
        // The first one at once.
        const auto& first = file.messages.front();
        const auto text = (first.where.empty() ? std::string() : first.where + ": ") + first.text;
        ui::same_line_if_fits(ImGui::CalcTextSize(text.c_str()).x);
        ImGui::AlignTextToFramePadding();
        if (ImGui::GetContentRegionAvail().x >= ImGui::CalcTextSize(text.c_str()).x) ImGui::TextDisabled("%s", text.c_str());
        else ImGui::NewLine();
        return;
    }
    if (ImGui::BeginChild("##graph_problem_list", {0.0f, height}, ImGuiChildFlags_Borders)) {
        for (std::size_t i = 0; i < file.messages.size(); ++i) {
            const auto& m = file.messages[i];
            const bool error = m.severity == graph::Message::Severity::error;
            ImGui::PushID(static_cast<int>(i));
            ImGui::BeginGroup();
            look::note(error ? look::Icon::error : look::Icon::warning, ((m.where.empty() ? std::string() : m.where + ": ") + m.text).c_str(), error ? look::Tone::bad : look::Tone::warn);
            ImGui::EndGroup();
            if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            if (ImGui::IsItemClicked()) {
                const auto place = graph::place_of(file.editing->document(), m.where);
                if (!place.parameter.empty()) {
                    file.form.open_parameter(place.parameter);
                    ask_side_ = 1;
                } else {
                    file.editing->go(place);
                    file.canvas.show_chosen();
                    ask_side_ = 0;
                }
            }
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
}

void GraphWindow::keys(GraphFile& file) {
    if (!focused_ || ImGui::GetIO().WantTextInput) return;
    if (ImGui::Shortcut(ImGuiMod_Shift | ImGuiKey_Space)) set_full(!full_);
    if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_S) && !file.read_only) {
        std::string error;
        if (!file.unsaved() || save(file, error)) look::toast(look::Icon::check, tr("Saved"), look::Tone::good);
        else look::toast(look::Icon::error, error, look::Tone::bad, 6.0f);
    }
    if (!file.canvas.busy() && !file.form.holding()) {
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Z)) (void)file.undo.undo();
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Y) || ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z)) (void)file.undo.redo();
    }
    file.canvas.keys(canvas_frame(file));
}

void GraphWindow::body(GraphFile& file) {
    toolbar(file);
    path_row(file);
    notes(file);
    if (file.canvas.take_rename()) file.form.ask_name(), ask_side_ = 0;
    const auto& style = ImGui::GetStyle();
    const auto room = ImGui::GetContentRegionAvail();
    const float list = problems_open_ && !file.messages.empty() ? (std::min)(look::px(120.0f), room.y * 0.3f) : 0.0f;
    const float under = ImGui::GetFrameHeightWithSpacing() + (list > 0.0f ? list + style.ItemSpacing.y : 0.0f);
    const float high = (std::max)(room.y - under, look::px(80.0f));
    const float ui = look::scale(), split = look::px(6.0f);
    const bool preview = file.companion->has_preview();
    const auto panel = [](const char* id, const ImVec2 size, const auto& draw) {
        if (ImGui::BeginChild(id, size, ImGuiChildFlags_AlwaysUseWindowPadding)) draw();
        ImGui::EndChild();
    };
    const auto chosen = [&] { file.form.draw_chosen(form_frame(file)); };
    const auto parameters = [&] { file.form.draw_parameters(form_frame(file)); };
    if (room.x >= look::px(1120.0f)) {
        // Three beside each other: the preview over the parameters, the
        // canvas, what is chosen.
        const float most = room.x / ui * 0.4f;
        left_ = std::clamp(left_, 200.0f, (std::max)(most, 200.0f));
        right_ = std::clamp(right_, 240.0f, (std::max)(most, 240.0f));
        ImGui::BeginGroup();
        if (preview) {
            const float tall = std::clamp(look::px(preview_), look::px(140.0f), (std::max)(high - look::px(140.0f), look::px(140.0f)));
            file.companion->draw_preview({look::px(left_), tall});
            splitter("##under_preview", false, look::px(left_), preview_, 140.0f, high / ui - 140.0f, 1.0f);
            panel("##graph_left", {look::px(left_), high - tall - split - style.ItemSpacing.y * 2.0f}, parameters);
        } else {
            panel("##graph_left", {look::px(left_), high}, parameters);
        }
        ImGui::EndGroup();
        ImGui::SameLine(0.0f, 0.0f);
        splitter("##after_left", true, high, left_, 200.0f, most, 1.0f);
        ImGui::SameLine(0.0f, 0.0f);
        const float wide = room.x - look::px(left_) - look::px(right_) - split * 2.0f;
        file.canvas.draw(canvas_frame(file), {wide, high});
        ImGui::SameLine(0.0f, 0.0f);
        splitter("##before_right", true, high, right_, 240.0f, most, -1.0f);
        ImGui::SameLine(0.0f, 0.0f);
        panel("##graph_right", {look::px(right_), high}, chosen);
        ask_side_.reset();
    } else {
        // One panel with tabs, beside the canvas or, in a narrow window, under it.
        const bool below = room.x < look::px(560.0f);
        if (file.canvas.take_picked() && side_tab_ == 1) ask_side_ = 0;
        const float most = room.x / ui * 0.6f;
        side_ = std::clamp(side_, 220.0f, (std::max)(most, 220.0f));
        const float canvas_high = below ? high * 0.55f : high;
        file.canvas.draw(canvas_frame(file), {below ? room.x : room.x - look::px(side_) - split, canvas_high});
        if (!below) {
            ImGui::SameLine(0.0f, 0.0f);
            splitter("##before_side", true, high, side_, 220.0f, most, -1.0f);
            ImGui::SameLine(0.0f, 0.0f);
        }
        const ImVec2 size{below ? room.x : look::px(side_), below ? high - canvas_high - style.ItemSpacing.y : high};
        if (ImGui::BeginChild("##graph_side", size)) {
            const OpenTab open_tab;
            if (ImGui::BeginTabBar("##graph_side_tabs", ImGuiTabBarFlags_FittingPolicyScroll)) {
                const auto tab = [&](const char* name, const int which, const auto& draw) {
                    const bool asked = ask_side_ == which;
                    if (!ImGui::BeginTabItem(name, nullptr, asked ? ImGuiTabItemFlags_SetSelected : 0)) return;
                    if (!ask_side_ || asked) side_tab_ = which, ask_side_.reset();
                    draw();
                    ImGui::EndTabItem();
                };
                const auto scrolled = [&](const char* id, const auto& draw) {
                    if (ImGui::BeginChild(id, {0.0f, 0.0f}, ImGuiChildFlags_AlwaysUseWindowPadding)) draw();
                    ImGui::EndChild();
                };
                tab(tr("Chosen##graph"), 0, [&] { scrolled("##graph_right", chosen); });
                tab(tr("Parameters"), 1, [&] { scrolled("##graph_left", parameters); });
                if (preview) tab(tr("Preview"), 2, [&] { file.companion->draw_preview(ImGui::GetContentRegionAvail()); });
                ImGui::EndTabBar();
            }
        }
        ImGui::EndChild();
    }
    (void)file.canvas.take_picked();
    problems(file, list);
}

// --- the dialogs -----------------------------------------------------------------------------------------

void GraphWindow::ask_new(const GraphKind& kind, const std::string& folder, const std::string& name) {
    new_ = {.ask = true, .kind = &kind, .folder = folder};
    // A name nobody has there yet.
    auto wanted = name.empty() ? kind.file : name;
    std::error_code ec;
    if (frame_.project)
        for (int n = 2; fs::exists(content() / from_utf8(folder) / from_utf8(wanted + kind.extension), ec); ++n) wanted = (name.empty() ? kind.file : name) + std::to_string(n);
    std::snprintf(new_.name, sizeof new_.name, "%s", wanted.c_str());
}

void GraphWindow::begin_copy(const GraphFile& file) {
    ask_new(*file.kind, frame_.project ? "Models" : "", file.title());
    new_.copy = true;
    new_.of = file.id;
}

std::string GraphWindow::new_file(fs::path& file, std::string& source) const {
    std::string name = new_.name;
    if (core::fold_case(name).ends_with(new_.kind->extension)) name.resize(name.size() - new_.kind->extension.size());
    if (name.empty()) return tr("a name is needed");
    if (name.find_first_of("\\:*?\"<>|") != std::string::npos || name.find("..") != std::string::npos || name.front() == '/' || name.back() == '/' || name.back() == '.')
        return tr("the name has a character a file may not have");
    source = (new_.folder.empty() ? std::string() : new_.folder + "/") + name + new_.kind->extension;
    if (frame_.project) file = content() / from_utf8(source);
    else file = from_utf8(name + new_.kind->extension);
    std::error_code ec;
    if (frame_.project && fs::exists(file, ec)) return tr("there is such a file already");
    return {};
}

void GraphWindow::dialogs() {
    const auto title = std::string(new_.copy ? tr("A copy of the graph") : tr("A new graph")) + "###graph_new";
    if (std::exchange(new_.ask, false)) ImGui::OpenPopup(title.c_str());
    if (look::begin_dialog(title.c_str(), 520.0f)) {
        if (look::begin_form("##graph_new")) {
            look::form_row(tr("Name"));
            if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
            ImGui::InputText("##name", new_.name, sizeof new_.name, ImGuiInputTextFlags_AutoSelectAll);
            look::end_form();
        }
        fs::path file;
        std::string source;
        const auto why = new_file(file, source);
        if (!why.empty()) look::note(look::Icon::warning, why.c_str(), look::Tone::warn);
        else if (frame_.project) look::hint(trf("The project's file: %s", source.c_str()).c_str());
        else look::hint(tr("The folder is asked for next."));
        if (!new_.error.empty()) look::note(look::Icon::error, new_.error.c_str(), look::Tone::bad);
        const auto choice = look::dialog_buttons(new_.copy ? tr("Save") : tr("Make it"), tr("Cancel"), why.empty());
        if (choice == look::DialogChoice::ok) {
            bool go = true;
            if (!frame_.project) {
                const auto folder = frame_.bridge && frame_.bridge->pick_folder ? frame_.bridge->pick_folder({}, tr("Where the graph goes")) : std::nullopt;
                go = folder.has_value();
                if (folder) file = *folder / file;
                std::error_code ec;
                if (go && fs::exists(file, ec)) go = false, new_.error = tr("there is such a file already");
            }
            if (go) {
                std::string text;
                if (new_.copy) {
                    for (const auto& f : files_)
                        if (f->id == new_.of) text = f->text;
                } else {
                    text = graph::write(new_.kind->fresh ? new_.kind->fresh() : graph::Document{.kind = new_.kind->schema->kind});
                }
                std::error_code ec;
                fs::create_directories(file.parent_path(), ec);
                if (!project::write_file_atomically(file, text)) new_.error = trf("the file is not written: %s", utf8(file).c_str());
                else if (new_.error = open_file(file); new_.error.empty()) {
                    const bool copy = new_.copy;
                    if (copy) close(new_.of);
                    if (inside(file, content()) && frame_.saved) frame_.saved();
                    ImGui::CloseCurrentPopup();
                }
            }
        } else if (choice == look::DialogChoice::cancel) {
            ImGui::CloseCurrentPopup();
        }
        look::end_dialog();
    }
    // A tab closed with something not saved.
    const auto question = std::string(tr("Save the changes?")) + "###graph_close";
    if (std::exchange(ask_closing_, false)) ImGui::OpenPopup(question.c_str());
    if (look::begin_dialog(question.c_str(), 480.0f)) {
        GraphFile* file = nullptr;
        for (const auto& f : files_)
            if (f->id == closing_) file = f.get();
        if (!file) {
            ImGui::CloseCurrentPopup();
        } else {
            ui::wrapped_text(trf("The graph \"%s\" is not saved.", file->title().c_str()).c_str());
            if (!closing_error_.empty()) look::note(look::Icon::error, closing_error_.c_str(), look::Tone::bad);
            const auto choice = look::dialog_buttons(tr("Save"), tr("Cancel"), true, true, tr("Do not save"));
            if (choice == look::DialogChoice::ok) {
                closing_error_.clear();
                if (save(*file, closing_error_)) close(closing_), ImGui::CloseCurrentPopup();
            } else if (choice == look::DialogChoice::other) {
                close(closing_);
                ImGui::CloseCurrentPopup();
            } else if (choice == look::DialogChoice::cancel) {
                ImGui::CloseCurrentPopup();
            }
        }
        look::end_dialog();
    }
}

} // namespace openrts::editor

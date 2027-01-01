// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The overlays' layers of marks and lines (docs/editor.md 3.4): a .gpx or
// .kml taken into the project, what the "Map overlays" window and MCP show
// of it, the camera over a mark or a line. mark_layers.* draws them.

#include "overlay_tools.hpp"
#include "track_issues.hpp"

#include <openrts/core/core.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <fstream>
#include <iterator>
#include <utility>

namespace openrts::editor {

namespace fs = std::filesystem;
namespace json5 = core::json5;
namespace look = ui::look;
using ui::tr;
using ui::trf;

namespace {

constexpr double far_away = 10000.0; // metres from the route: said, with a way there

// Why a file is not read, for the player.
[[nodiscard]] std::string problem_text(const formats::GeoMarksResult& result) {
    using enum formats::GeoMarksProblem;
    const auto what = [&]() -> std::string {
        switch (result.problem) {
        case none: return {};
        case not_read: return tr("the file does not open");
        case too_big: return tr("the file is larger than 64 MB");
        case encoding: return trf("the encoding %s is not read (UTF-8, UTF-16, windows-1251 are)", result.detail.c_str());
        case not_xml: return tr("it is not a .gpx or .kml");
        case not_marks: return trf("it is not a .gpx or .kml: <%s>", result.detail.c_str());
        case broken_tag: return tr("a tag is broken");
        case wrong_end: return trf("another tag is closed here: %s", result.detail.c_str());
        case cut_short: return tr("the file breaks off");
        case too_deep: return tr("too many elements in one another");
        case too_many: return tr("more than a million points");
        case empty: return tr("no marks and no lines in it");
        case only_links: return tr("only links to the network in it: they are not loaded");
        case archive: return tr("the .kmz does not open");
        case no_kml: return tr("no .kml in the .kmz");
        }
        return {};
    }();
    return result.line > 0 ? trf("line %zu: %s", result.line, what.c_str()) : what;
}

// What of a file is left out, in one line; "" when all of it is there.
[[nodiscard]] std::string skipped_text(const formats::GeoMarks& marks) {
    std::string out;
    const auto part = [&](const std::size_t count, const char* text) {
        if (count == 0) return;
        if (!out.empty()) out += ", ";
        out += trf(text, count);
    };
    part(marks.bad_points, tr("points with wrong coordinates %zu"));
    part(marks.network_links, tr("network links %zu"));
    part(marks.pictures, tr("pictures %zu"));
    part(marks.icons, tr("icons %zu"));
    return out.empty() ? out : trf("Left out: %s.", out.c_str());
}

[[nodiscard]] std::string name_of(const formats::GeoMarks& marks, const std::size_t index, const bool line) {
    const auto& name = line ? marks.lines[index].name : marks.marks[index].name;
    if (!name.empty()) return name;
    return line ? trf("Line %zu", index + 1) : trf("Mark %zu", index + 1);
}

// Whether all of the query's words are in the text (both folded).
[[nodiscard]] bool has_words(const std::string& text, const std::string& query) {
    std::size_t at = 0;
    while (at < query.size()) {
        const auto end = (std::min)(query.find(' ', at), query.size());
        if (end > at && text.find(std::string_view(query).substr(at, end - at)) == std::string::npos) return false;
        at = end + 1;
    }
    return true;
}

[[nodiscard]] std::string words_of(const formats::GeoMarks& marks, const std::size_t index, const bool line) {
    const auto of = [&](const auto& item) { return core::fold_case(name_of(marks, index, line) + "\n" + marks.folders[item.folder] + "\n" + plain_text(item.description)); };
    return line ? of(marks.lines[index]) : of(marks.marks[index]);
}

[[nodiscard]] ImVec4 ink(const std::uint32_t colour) {
    return {static_cast<float>((colour >> 16) & 0xFF) / 255.0f, static_cast<float>((colour >> 8) & 0xFF) / 255.0f, static_cast<float>(colour & 0xFF) / 255.0f, 1.0f};
}

} // namespace

struct OverlayTools::MarksUi {
    bool open_list = false; // as it was just added
    char query[128] = {};
    // What the list shows, for the file and the query it was made for.
    std::shared_ptr<const formats::GeoMarks> of;
    bool has_colours = false; // the file gives some
    std::string made_for;
    struct Row {
        std::uint32_t index = 0;
        bool line = false;
    };
    std::vector<std::string> words; // the lines', then the marks'
    std::vector<Row> rows;
    std::optional<Row> chosen;
    std::string note; // why the camera did not go there
    // How far it lies: worked out anew once a second or two.
    std::shared_ptr<const PlacedMarks> far_of;
    std::optional<double> far;
    double looked = -1.0;
};

OverlayTools::MarksUi& OverlayTools::marks_ui_of(const std::string& name) {
    auto& ui = marks_ui_[name];
    if (!ui) ui = std::make_shared<MarksUi>();
    return *ui;
}

Overlay OverlayTools::next_marks() const {
    Overlay layer;
    layer.kind = OverlayKind::marks;
    layer.opacity = 1.0;
    std::size_t least = overlays_.size() + 1;
    for (const auto colour : marks_colours) {
        const auto used = static_cast<std::size_t>(
            std::count_if(overlays_.begin(), overlays_.end(), [&](const Overlay& o) { return o.kind == OverlayKind::marks && o.colour == colour; }));
        if (used >= least) continue;
        least = used;
        layer.colour = colour;
    }
    for (const auto& o : overlays_) layer.order = (std::max)(layer.order, o.order + 1);
    return layer;
}

std::string OverlayTools::add_marks(const fs::path& file, Overlay layer, const bool by_tool, std::string* added) {
    if (folder_.empty()) return tr("Overlays belong to a project: open one.");
    const auto from = (file.is_absolute() ? file : root_ / file).lexically_normal();
    auto read_file = formats::read_geo_marks_file(from);
    if (!read_file.ok()) return problem_text(read_file);
    const auto taken = [&](const std::string& name) { return std::any_of(overlays_.begin(), overlays_.end(), [&](const Overlay& o) { return core::fold_case(o.name) == core::fold_case(name); }); };
    auto extension = core::path_text(from.extension());
    std::transform(extension.begin(), extension.end(), extension.begin(), [](const unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (extension != ".gpx" && extension != ".kml" && extension != ".kmz") extension = ".kml";
    const bool there = from.parent_path() == folder_.lexically_normal();
    const auto copy_of = [&](const std::string& name) { return folder_ / core::utf8_path(name + extension); };
    if (layer.name.empty()) {
        const auto base = overlay_name_of(core::path_text(from.stem()));
        std::error_code ec;
        layer.name = base;
        for (int i = 2; taken(layer.name) || (!there && fs::exists(copy_of(layer.name), ec)); ++i) layer.name = base + " " + std::to_string(i);
    } else {
        std::error_code ec;
        if (!overlay_name_ok(layer.name)) return tr("a name of letters, digits, '-', '_' and spaces");
        if (taken(layer.name)) return tr("an overlay of that name is there already");
        if (!there && fs::exists(copy_of(layer.name), ec)) return trf("the file %s is there already", (layer.name + extension).c_str());
    }
    Step step;
    const auto kept_at = there ? from : copy_of(layer.name).lexically_normal();
    if (!there) {
        std::ifstream in(from, std::ios::binary);
        auto bytes = std::make_shared<const std::string>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (!in || bytes->empty()) return tr("the file does not open");
        step.files.push_back({.file = kept_at, .before = {}, .after = std::move(bytes)});
    }
    layer.kind = OverlayKind::marks;
    layer.file = core::path_text(folder_.filename() / kept_at.filename());
    std::replace(layer.file.begin(), layer.file.end(), '\\', '/');
    // Checked as it would be read back.
    std::string error;
    auto checked = read_overlay(write_overlay(layer), layer.name, error);
    if (!checked) return error;
    const auto name = layer.name;
    step.overlays.push_back({.name = name, .before = {}, .after = std::move(checked)});
    if (error = commit(trf("Add the marks %s", name.c_str()), std::move(step), by_tool); !error.empty()) return error;
    marks_.read_already(kept_at, std::make_shared<const formats::GeoMarks>(std::move(*read_file.marks)));
    marks_ui_.erase(name);
    marks_ui_of(name).open_list = true;
    if (added) *added = name;
    return {};
}

std::optional<double> OverlayTools::marks_far(const std::string& name) {
    const auto* file = marks_.file(name);
    if (!file || !file->placed || !frame_.route_tiles || (frame_.place_open && frame_.place_open())) return std::nullopt;
    auto& ui = marks_ui_of(name);
    const double now = ImGui::GetCurrentContext() ? ImGui::GetTime() : 0.0;
    if (ui.far_of != file->placed || ui.looked < 0.0 || now - ui.looked > 2.0 || now < ui.looked) {
        ui.far_of = file->placed;
        ui.looked = now;
        ui.far = file->placed->distance(frame_.route_tiles());
        if (ui.far && *ui.far < far_away) ui.far.reset();
    }
    return ui.far;
}

std::string OverlayTools::show_marks(const std::string& name, const std::optional<std::size_t> index, const bool line) {
    const auto* file = marks_.file(name);
    if (!file || !file->placed) return tr("The file is still being read.");
    const auto& placed = *file->placed;
    const auto& marks = placed.file();
    if (index && *index >= (line ? marks.lines.size() : marks.marks.size())) return trf("no such mark or line: %zu", *index);
    const auto at = !index ? placed.middle_place() : line ? placed.line_middle(*index) : placed.mark(*index);
    if (!at) return tr("It is off the route's map: the project is tied to another place.");
    if (!frame_.frame || !frame_.frame->edit_camera.valid || !frame_.bridge) return tr("No picture of the world yet.");
    const auto& origin = frame_.frame->edit_camera.origin;
    constexpr double most = 500000.0; // the camera's own (the viewer's editor_set_camera)
    const double from_x = origin.tile_x * formats::route_tile_size, from_z = origin.tile_z * formats::route_tile_size;
    if (std::abs(at->x - from_x) > most - 5000.0 || std::abs(at->z - from_z) > most - 5000.0)
        return trf("%.0f km from the view: the camera goes 500 km at most.", std::hypot(at->x - from_x, at->z - from_z) / 1000.0);
    const auto place = route_position(*at);
    double height = 0.0;
    if (frame_.bridge->ground_at)
        if (const auto hit = frame_.bridge->ground_at(place)) height = hit->place.y;
    const double distance = index ? line ? std::clamp(placed.line_size(*index) * 0.9, 120.0, 2500.0) : 120.0 : 900.0;
    return camera_to(frame_.bridge, frame_.frame, {at->x, height, at->z}, distance);
}

// The window

std::string OverlayTools::marks_status(const Overlay& layer) const {
    const auto* file = marks_.file(layer.name);
    if (!file) return {};
    if (file->failed.problem != formats::GeoMarksProblem::none) return trf("Not read: %s", problem_text(file->failed).c_str());
    if (!file->marks) return tr("The file is being read...");
    auto out = trf("Marks: %zu, lines: %zu.", file->marks->marks.size(), file->marks->lines.size());
    if (const auto skipped = skipped_text(*file->marks); !skipped.empty()) out += "\n" + skipped;
    return out;
}

void OverlayTools::add_marks_ui() {
    if (!frame_.bridge || !frame_.bridge->open_files) return;
    const std::string label = std::string(tr("Add marks and lines (.gpx, .kml)")) + "###add_marks";
    if (!ui::wrapped_button(label.c_str())) return;
    last_error_.clear();
    for (const auto& file : frame_.bridge->open_files(tr("Marks and lines"), "*.gpx;*.kml;*.kmz"))
        if (const auto error = add_marks(file, next_marks()); !error.empty())
            last_error_ += (last_error_.empty() ? "" : "\n") + trf("Not added: %s", (core::path_text(file.filename()) + ": " + error).c_str());
}

bool OverlayTools::marks_ui(Overlay& layer) {
    bool changed = false;
    const auto* file = marks_.file(layer.name);
    if (!file || !file->marks || !file->placed) return false;
    auto& ui = marks_ui_of(layer.name);
    // Its colour, and whether the file's own count.
    ui::wrapped_text(tr("Colour"));
    const float side = ImGui::GetFrameHeight();
    for (std::size_t i = 0; i < std::size(marks_colours); ++i) {
        if (i > 0) ui::same_line_if_fits(side);
        const auto colour = marks_colours[i];
        ImGui::PushID(static_cast<int>(i));
        const auto at = ImGui::GetCursorScreenPos();
        if (ImGui::InvisibleButton("##colour", {side, side}) && layer.colour != colour) {
            layer.colour = colour;
            changed = true;
        }
        const ImVec2 middle{at.x + side * 0.5f, at.y + side * 0.5f};
        auto* list = ImGui::GetWindowDrawList();
        list->AddCircleFilled(middle, side * 0.32f, ImGui::GetColorU32(ink(colour)));
        if (layer.colour == colour) list->AddCircle(middle, side * 0.45f, look::u32(look::colour::text), 0, look::px(1.5f));
        else if (ImGui::IsItemHovered()) list->AddCircle(middle, side * 0.45f, look::u32(look::colour::text_dim), 0, look::px(1.0f));
        ImGui::PopID();
    }
    const auto coloured = [](const auto& item) { return item.colour.has_value(); };
    const auto& marks = *file->marks;
    if (ui.of != file->marks) {
        ui.of = file->marks;
        ui.words.clear();
        ui.rows.clear();
        ui.made_for = "\n"; // no query is that
        ui.chosen.reset();
        ui.has_colours = std::any_of(marks.lines.begin(), marks.lines.end(), coloured) || std::any_of(marks.marks.begin(), marks.marks.end(), coloured);
    }
    if (ui.has_colours) {
        bool own = layer.own_colours;
        if (ui::wrapped_checkbox((std::string(tr("The file's own colours")) + "###own_colours").c_str(), &own)) {
            layer.own_colours = own;
            changed = true;
        }
    }
    // Where it lies: the project tied by it, or a way there when it is far.
    if (frame_.place_open && frame_.tie && frame_.place_open()) {
        ui::wrapped_text(tr("The project is not on the globe yet."));
        if (ui::wrapped_button((std::string(tr("Tie it by the file's middle")) + "###tie").c_str())) {
            std::string error;
            ui.note.clear();
            if (!frame_.tie(file->placed->middle(), error)) ui.note = error;
        }
    } else {
        if (file->placed->tiles().empty()) ui::wrapped_text(tr("It is off the route's map: the project is tied to another place."));
        else {
            if (const auto far = marks_far(layer.name)) look::note(look::Icon::warning, trf("%.0f km from the route.", *far / 1000.0).c_str());
            if (ui::wrapped_button((std::string(tr("Show it")) + "###show").c_str())) ui.note = show_marks(layer.name, std::nullopt, false);
        }
    }
    if (!ui.note.empty()) ui::wrapped_hint(ui.note.c_str());
    if (std::exchange(ui.open_list, false)) ImGui::SetNextItemOpen(true);
    if (ImGui::CollapsingHeader((std::string(tr("The list")) + "###list").c_str())) marks_list_ui(layer, *file, ui);
    return changed;
}

void OverlayTools::marks_list_ui(const Overlay& layer, const MarkLayers::File& file, MarksUi& ui) {
    const auto& marks = *file.marks;
    ImGui::SetNextItemWidth(-FLT_MIN);
    look::search_field("##marks_search", tr("Search"), ui.query, sizeof ui.query);
    const auto query = core::fold_case(ui.query);
    if (query != ui.made_for) {
        ui.made_for = query;
        ui.rows.clear();
        if (ui.words.empty() && !query.empty()) {
            ui.words.reserve(marks.lines.size() + marks.marks.size());
            for (std::size_t i = 0; i < marks.lines.size(); ++i) ui.words.push_back(words_of(marks, i, true));
            for (std::size_t i = 0; i < marks.marks.size(); ++i) ui.words.push_back(words_of(marks, i, false));
        }
        for (std::size_t i = 0; i < marks.lines.size() + marks.marks.size(); ++i) {
            const bool line = i < marks.lines.size();
            if (query.empty() || has_words(ui.words[i], query)) ui.rows.push_back({static_cast<std::uint32_t>(line ? i : i - marks.lines.size()), line});
        }
    }
    if (ui.rows.empty()) {
        ui::wrapped_hint(tr("Nothing found."));
        return;
    }
    const float line_height = ImGui::GetTextLineHeightWithSpacing();
    const float tall = line_height * static_cast<float>((std::min)(ui.rows.size(), std::size_t{9})) + ImGui::GetStyle().WindowPadding.y * 2.0f + ImGui::GetStyle().ScrollbarSize;
    // The names may be long: it scrolls sideways.
    ImGui::PushStyleColor(ImGuiCol_ChildBg, look::colour::base);
    if (ImGui::BeginChild("##marks_list", {0.0f, tall}, ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar)) {
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(ui.rows.size()), line_height);
        while (clipper.Step())
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                const auto row = ui.rows[static_cast<std::size_t>(i)];
                const auto& own = row.line ? marks.lines[row.index].colour : marks.marks[row.index].colour;
                const auto folder = row.line ? marks.lines[row.index].folder : marks.marks[row.index].folder;
                ImGui::PushID(static_cast<int>(row.index * 2 + (row.line ? 1 : 0)));
                const auto at = ImGui::GetCursorScreenPos();
                const float em = ImGui::GetTextLineHeight();
                ImGui::SetCursorPosX(ImGui::GetCursorPosX() + em * 1.3f);
                auto text = name_of(marks, row.index, row.line);
                if (!marks.folders[folder].empty()) text += "  \xC2\xB7  " + marks.folders[folder];
                const bool chosen = ui.chosen && ui.chosen->index == row.index && ui.chosen->line == row.line;
                if (ImGui::Selectable((text + "###row").c_str(), chosen)) {
                    ui.chosen = row;
                    ui.note = show_marks(layer.name, row.index, row.line);
                }
                auto* list = ImGui::GetWindowDrawList();
                const auto colour = ImGui::GetColorU32(ink(layer.own_colours && own ? *own : layer.colour));
                const float middle = at.y + em * 0.5f;
                if (row.line) list->AddLine({at.x + em * 0.1f, middle + em * 0.22f}, {at.x + em * 0.85f, middle - em * 0.22f}, colour, look::px(2.5f));
                else list->AddCircleFilled({at.x + em * 0.47f, middle}, em * 0.24f, colour);
                ImGui::PopID();
            }
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();
    // What the file says of the chosen one.
    if (ui.chosen) {
        const auto row = *ui.chosen;
        const auto text = plain_text(row.line ? marks.lines[row.index].description : marks.marks[row.index].description);
        if (!row.line) ui::wrapped_hint(trf("%.6f, %.6f", marks.marks[row.index].at.latitude, marks.marks[row.index].at.longitude).c_str());
        if (!text.empty()) ui::wrapped_hint(text.c_str());
    }
}

// MCP

json5::Value OverlayTools::marks_json(const Overlay& layer, const std::string& query, const std::size_t most) const {
    const auto* file = marks_.file(layer.name);
    const auto& placed = *file->placed;
    const auto& marks = placed.file();
    const auto words = core::fold_case(query);
    std::vector<json5::Value> items;
    std::size_t found = 0;
    const auto put = [&](const std::size_t i, const bool line) {
        if (!words.empty() && !has_words(words_of(marks, i, line), words)) return;
        if (++found > most) return;
        const auto folder = line ? marks.lines[i].folder : marks.marks[i].folder;
        const auto description = plain_text(line ? marks.lines[i].description : marks.marks[i].description);
        auto item = mcp::object_value({{"index", mcp::number_value(static_cast<double>(i))},
                                       {"line", mcp::boolean_value(line)},
                                       {"name", mcp::string_value(line ? marks.lines[i].name : marks.marks[i].name)}});
        if (!marks.folders[folder].empty()) mcp::set_member(item, "folder", mcp::string_value(marks.folders[folder]));
        if (!description.empty()) mcp::set_member(item, "description", mcp::string_value(description));
        if (const auto& own = line ? marks.lines[i].colour : marks.marks[i].colour) mcp::set_member(item, "colour", mcp::string_value(colour_text(*own)));
        if (!line) {
            mcp::set_member(item, "latitude", mcp::number_value(marks.marks[i].at.latitude));
            mcp::set_member(item, "longitude", mcp::number_value(marks.marks[i].at.longitude));
        } else {
            std::size_t points = 0;
            for (const auto& part : marks.lines[i].parts) points += part.size();
            mcp::set_member(item, "parts", mcp::number_value(static_cast<double>(marks.lines[i].parts.size())));
            mcp::set_member(item, "points", mcp::number_value(static_cast<double>(points)));
        }
        // A line's: its middle point.
        if (const auto at = line ? placed.line_middle(i) : placed.mark(i)) {
            const auto place = route_position(*at);
            mcp::set_member(item, "place",
                            mcp::object_value({{"tile_x", mcp::number_value(place.tile_x)},
                                               {"tile_z", mcp::number_value(place.tile_z)},
                                               {"x", mcp::number_value(place.x)},
                                               {"z", mcp::number_value(place.z)}}));
        }
        items.push_back(std::move(item));
    };
    for (std::size_t i = 0; i < marks.lines.size(); ++i) put(i, true);
    for (std::size_t i = 0; i < marks.marks.size(); ++i) put(i, false);
    return mcp::object_value({{"marks", mcp::number_value(static_cast<double>(marks.marks.size()))},
                              {"lines", mcp::number_value(static_cast<double>(marks.lines.size()))},
                              {"found", mcp::number_value(static_cast<double>(found))},
                              {"items", mcp::array_value(std::move(items))}});
}

} // namespace openrts::editor

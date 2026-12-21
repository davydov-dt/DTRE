// The Track window's turnouts by their parameters (docs/editor.md stage 5,
// part 5): the frog's mark, the switch curve's radius, the lengths and the
// gauge give a turnout (track/turnout.hpp), saved as an own piece of the
// library in Content/Track and chosen to lay; a piece made so is made
// again with other parameters; the MCP tool.

#include "track_tools.hpp"

#include <openrts/project/project.hpp>
#include <openrts/track/library.hpp>
#include <openrts/track/turnout.hpp>
#include <openrts/ui/layout.hpp>
#include <openrts/ui/text.hpp>

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <numbers>

namespace openrts::editor {

namespace json5 = core::json5;
using ui::tr;
using ui::trf;

namespace {

constexpr double degrees = std::numbers::pi / 180.0;
constexpr ImU32 colour_straight = IM_COL32(200, 200, 200, 230);
constexpr ImU32 colour_diverging = IM_COL32(120, 200, 255, 240);
constexpr ImU32 colour_mark = IM_COL32(255, 200, 90, 240);

[[nodiscard]] double number_of(const json5::Value* value, const double otherwise) {
    return value && value->is_number() ? value->number : otherwise;
}
[[nodiscard]] std::string string_of(const json5::Value* value, std::string otherwise = {}) {
    return value && value->is_string() ? value->string : std::move(otherwise);
}

bool number_field(const char* label, const char* id, double& value, const double step, const double fast, const char* format) {
    ui::wrapped_text(label);
    ImGui::SetNextItemWidth(-FLT_MIN);
    return ImGui::InputDouble(id, &value, step, fast, format);
}

// Its name in the library when none is given.
[[nodiscard]] std::string default_name(const track::TurnoutParameters& p) {
    return trf("Turnout 1/%g, R %g m, %s", p.mark, p.radius, p.left ? tr("to the left") : tr("to the right"));
}

[[nodiscard]] json5::Value design_value(const track::TurnoutDesign& d) {
    return mcp::object_value({{"angle_degrees", mcp::number_value(d.angle / degrees)},
                              {"curve", mcp::number_value(d.curve)},
                              {"insert", mcp::number_value(d.insert)},
                              {"theoretical", mcp::number_value(d.theoretical)},
                              {"length", mcp::number_value(d.length)},
                              {"diverging", mcp::number_value(d.diverging)},
                              {"offset", mcp::number_value(d.offset)},
                              {"clearance", mcp::number_value(d.clearance)}});
}

// The plan of it: both routes' axes, the switch's point and the frog's
// centre marked; across stretched so the diverging route shows.
void draw_plan(const track::TrackPieceDefinition& piece, const track::TurnoutParameters& p, const track::TurnoutDesign& d) {
    const float width = ImGui::GetContentRegionAvail().x;
    const float height = ImGui::GetTextLineHeight() * 5.0f;
    if (width < 40.0f || piece.paths.size() != 2) return;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::Dummy({width, height});
    auto* list = ImGui::GetWindowDrawList();
    const double along = (width - 8.0f) / std::max(d.length, 1.0);
    const double across = std::min(along * 20.0, (height - 8.0f) / std::max(std::abs(d.offset), 0.1));
    const float base = p.left ? at.y + height - 4.0f : at.y + 4.0f;
    const auto point = [&](const glm::dvec2& xz) {
        return ImVec2(at.x + 4.0f + static_cast<float>(xz.y * along), base + static_cast<float>(xz.x * across));
    };
    for (std::size_t i = 0; i < 2; ++i) {
        const auto& path = piece.paths[i];
        const double length = track::path_length(path);
        ImVec2 last = point(track::path_pose(path, 0.0).position);
        for (int k = 1; k <= 48; ++k) {
            const ImVec2 now = point(track::path_pose(path, length * k / 48.0).position);
            list->AddLine(last, now, i == 0 ? colour_straight : colour_diverging, 2.0f);
            last = now;
        }
    }
    const auto tick = [&](const double z, const char* label) {
        const ImVec2 a = point({0.0, z});
        list->AddLine({a.x, at.y + 2.0f}, {a.x, at.y + height - 2.0f}, colour_mark, 1.0f);
        list->AddText({a.x + 3.0f, at.y + height * 0.5f - ImGui::GetTextLineHeight() * 0.5f}, colour_mark, label);
    };
    tick(p.front, tr("the switch's point"));
    tick(p.front + d.theoretical, tr("the frog's centre"));
    ui::wrapped_hint(trf("The plan: across stretched %.0f times.", across / along).c_str());
}

} // namespace

std::optional<track::TurnoutParameters> TrackTools::turnout_of(const std::string& path) {
    if (path.empty() || !frame_.project) return std::nullopt;
    if (turnout_read_path_ == path) return turnout_read_;
    turnout_read_path_ = path;
    turnout_read_.reset();
    const auto file = frame_.project->content() / std::filesystem::path(std::u8string(path.begin(), path.end()));
    std::ifstream input(file, std::ios::binary);
    if (!input) return std::nullopt;
    const std::string text{std::istreambuf_iterator<char>(input), {}};
    turnout_read_ = track::turnout_parameters(text);
    return turnout_read_;
}

bool TrackTools::save_turnout(const track::TurnoutParameters& parameters, const std::string& path, std::string& error, std::string* saved) {
    error.clear();
    if (!frame_.project) {
        error = tr("no project is open");
        return false;
    }
    auto p = parameters;
    if (p.name.empty()) p.name = default_name(p);
    const auto piece = track::turnout_piece(p, error);
    if (!error.empty()) {
        error = std::string(tr(error.c_str()));
        return false;
    }
    load_library();
    auto where = path;
    if (where.empty()) {
        std::vector<std::string> taken;
        for (const auto& entry : library())
            if (entry.own()) taken.push_back(track::piece_key(entry.path));
        for (const auto& f : library_errors_) taken.push_back(track::piece_key(f.substr(0, f.find(": "))));
        where = track::new_piece_path(track::turnout_file_stem(p), taken);
    } else if (!turnout_of(where)) {
        error = trf("%s: not a turnout made by parameters", where.c_str());
        return false;
    }
    const auto file = frame_.project->content() / std::filesystem::path(std::u8string(where.begin(), where.end()));
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    {
        std::ofstream out(file, std::ios::binary);
        out << track::save_turnout_piece(piece, p);
        if (!out) {
            error = trf("%s: cannot be written", where.c_str());
            return false;
        }
    }
    // Read again: the pieces laid with it (a file made again) follow it.
    turnout_read_path_.clear();
    reload_library();
    load_library();
    if (const auto* made = own_piece(where)) chosen_shape = made->shape;
    mode = TrackMode::piece;
    turnout_open_ = true;
    if (saved) *saved = where;
    return true;
}

void TrackTools::turnout_ui() {
    // Opened once a turnout is saved (over MCP too): what was made shown.
    if (turnout_open_) ImGui::SetNextItemOpen(true);
    turnout_open_ = false;
    if (!ImGui::CollapsingHeader(tr("Turnouts by parameters"))) return;
    auto& p = turnout;
    number_field(tr("The frog's mark 1/N: N"), "##turnout_mark", p.mark, 1.0, 2.0, "%.2f");
    number_field(tr("The switch curve's radius on the track's axis, m"), "##turnout_radius", p.radius, 10.0, 50.0, "%.1f");
    number_field(tr("From the toe (the stock rails' joint) to the switch's point, m"), "##turnout_front", p.front, 0.1, 1.0, "%.3f");
    number_field(tr("Past the frog's centre, on both routes, m"), "##turnout_tail", p.tail, 0.1, 1.0, "%.3f");
    number_field(tr("Gauge, m"), "##turnout_gauge", p.gauge, 0.001, 0.01, "%.3f");
    number_field(tr("Between the tracks' axes at the fouling point, m"), "##turnout_spacing", p.spacing, 0.1, 0.5, "%.2f");
    p.mark = std::clamp(p.mark, 2.0, 100.0);
    p.radius = std::clamp(p.radius, 1.0, 100000.0);
    p.front = std::clamp(p.front, 0.0, 1000.0);
    p.tail = std::clamp(p.tail, 0.0, 1000.0);
    p.gauge = std::clamp(p.gauge, 0.1, 5.0);
    p.spacing = std::clamp(p.spacing, 0.1, 100.0);
    if (ImGui::RadioButton(tr("diverging to the right"), !p.left)) p.left = false;
    ui::same_line_if_fits(ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x + ImGui::CalcTextSize(tr("diverging to the left")).x);
    if (ImGui::RadioButton(tr("diverging to the left"), p.left)) p.left = true;
    ui::wrapped_text(tr("Its name in the library (empty: by its mark, radius and side):"));
    {
        char buffer[256];
        std::snprintf(buffer, sizeof buffer, "%s", p.name.c_str());
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::InputTextWithHint("##turnout_name", default_name(p).c_str(), buffer, sizeof buffer)) p.name = buffer;
    }
    std::string error;
    const auto d = track::turnout_design(p, error);
    if (!error.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(255, 110, 90, 255));
        ui::wrapped_text(tr(error.c_str()));
        ImGui::PopStyleColor();
    } else {
        ui::wrapped_text(trf("The frog's angle %.4f degrees; the switch curve %.3f m, then a straight %.3f m to the frog's centre.", d.angle / degrees,
                             d.curve, d.insert)
                             .c_str());
        ui::wrapped_text(trf("From the switch's point to the frog's centre %.3f m; the straight route %.3f m, the diverging %.3f m, its end "
                             "%.3f m off the straight's axis.",
                             d.theoretical, d.length, d.diverging, d.offset)
                             .c_str());
        ui::wrapped_text(trf("The fouling point (ClearanceDist) %.2f m from the toe.", d.clearance).c_str());
        auto named = p;
        if (named.name.empty()) named.name = default_name(named);
        std::string piece_error;
        const auto piece = track::turnout_piece(named, piece_error);
        if (piece_error.empty()) draw_plan(piece, p, d);
    }
    ImGui::BeginDisabled(!error.empty() || !frame_.project);
    if (ImGui::Button(tr("Save it to the library and choose it to lay"))) {
        std::string why, path;
        turnout_note_ = save_turnout(p, {}, why, &path) ? trf("Saved as %s and chosen: a click lays it.", path.c_str()) : trf("Not saved: %s", why.c_str());
    }
    ImGui::EndDisabled();
    // The chosen piece, made by parameters: they are taken, or it is made
    // again with these.
    const auto* chosen = chosen_shape ? library_piece(*chosen_shape) : nullptr;
    if (chosen && chosen->own())
        if (const auto made = turnout_of(chosen->path)) {
            ui::wrapped_text(trf("The chosen piece %s was made by parameters (1/%g, R %g m).", chosen->path.c_str(), made->mark, made->radius).c_str());
            if (ImGui::Button(tr("Take its parameters"))) {
                turnout = *made;
                // A name by its numbers follows them.
                if (turnout.name == default_name(*made)) turnout.name.clear();
            }
            ui::same_line_for(tr("Make it again with these"));
            ImGui::BeginDisabled(!error.empty());
            if (ImGui::Button(tr("Make it again with these"))) {
                std::string why, path;
                const auto at = chosen->path;
                turnout_note_ = save_turnout(p, at, why, &path) ? trf("%s made again: the pieces laid with it follow it.", path.c_str())
                                                                : trf("Not made again: %s", why.c_str());
            }
            ImGui::EndDisabled();
        }
    ui::wrapped_hint(tr("A turnout no ready piece is there for: the straight route, the diverging one by a straight to the switch's point, "
                        "the switch curve, a straight to the frog's centre (worked out from the gauge: there the diverging track's rail "
                        "crosses the straight's) and on past it. Saved as an own piece (Content/Track, no model: drawn as its paths); "
                        "the build makes it a TrackShape of the route's own, its main route the straight. Mirroring a laid one is "
                        "the piece's \"mirror image\"."));
    if (!turnout_note_.empty()) ui::wrapped_text(turnout_note_.c_str());
}

void TrackTools::add_turnout_tools(mcp::Endpoint& endpoint) {
    using mcp::object_schema;
    using mcp::typed_schema;
    endpoint.add_tool({
        .name = "track_turnout",
        .title = "A turnout by its parameters",
        .description = "A turnout made by its parameters (docs/editor.md stage 5, part 5): `mark` (N of the frog's 1/N, 11 default), `radius` "
                       "(m, the switch curve on the track's axis, 300), `front` (m from the toe to the switch's point, 3), `tail` (m past the "
                       "frog's centre on both routes, 4), `gauge` (m, 1.52), `spacing` (m between the axes at the fouling point, 4.1), "
                       "`left`, `name`. Answers its design: the frog's angle, the switch curve's length, the straight to the frog "
                       "(insert), from the switch's point to the frog's centre (theoretical), the routes' lengths, the diverging end's "
                       "offset, the clearance (ClearanceDist). `save`: written to Content/Track as an own piece and chosen "
                       "(track_lay_piece lays it by `piece`, its path); `remake`: an own piece made by parameters (its path) written "
                       "again with these (the pieces laid with it change); `read`: an own piece's parameters (its path) the start for "
                       "the rest.",
        .input_schema = object_schema({{"mark", typed_schema("number", "N of the frog's mark 1/N.")},
                                       {"radius", typed_schema("number", "The switch curve's radius on the track's axis, m.")},
                                       {"front", typed_schema("number", "From the toe to the switch's point, m.")},
                                       {"tail", typed_schema("number", "Past the frog's centre, m.")},
                                       {"gauge", typed_schema("number", "Gauge, m.")},
                                       {"spacing", typed_schema("number", "Between the tracks' axes at the fouling point, m.")},
                                       {"left", typed_schema("boolean", "Diverging to the left.")},
                                       {"name", typed_schema("string", "Its name in the library.")},
                                       {"save", typed_schema("boolean", "Written to Content/Track and chosen to lay.")},
                                       {"remake", typed_schema("string", "An own piece made by parameters, written again with these.")},
                                       {"read", typed_schema("string", "An own piece made by parameters: its parameters the start.")}}),
        .changes = true,
        .call =
            [this](const json5::Value& args, const mcp::Reply& reply) {
                track::TurnoutParameters p;
                const auto read = string_of(args.find("read"));
                const auto remake = string_of(args.find("remake"));
                for (const auto& from : {read, remake}) {
                    if (from.empty()) continue;
                    const auto made = turnout_of(from);
                    if (!made) return reply(mcp::text_result(from + ": not a turnout made by parameters", true));
                    p = *made;
                    // A name by its numbers follows them.
                    if (p.name == default_name(*made)) p.name.clear();
                    break;
                }
                p.mark = number_of(args.find("mark"), p.mark);
                p.radius = number_of(args.find("radius"), p.radius);
                p.front = number_of(args.find("front"), p.front);
                p.tail = number_of(args.find("tail"), p.tail);
                p.gauge = number_of(args.find("gauge"), p.gauge);
                p.spacing = number_of(args.find("spacing"), p.spacing);
                if (const auto* left = args.find("left"); left && left->is_boolean()) p.left = left->boolean;
                p.name = string_of(args.find("name"), p.name);
                if (p.name.empty()) p.name = default_name(p);
                std::string error;
                const auto d = track::turnout_design(p, error);
                if (!error.empty()) return reply(mcp::text_result(error, true));
                std::vector<std::pair<std::string, json5::Value>> out{{"parameters", reflect::to_json5(p)}, {"design", design_value(d)}};
                const auto* save = args.find("save");
                if (!remake.empty() || (save && save->is_boolean() && save->boolean)) {
                    std::string path;
                    if (!save_turnout(p, remake, error, &path)) return reply(mcp::text_result(error, true));
                    out.emplace_back("piece", mcp::string_value(path));
                }
                reply(mcp::text_result(json5::write(mcp::object_value(std::move(out)), {.strict = true})));
            },
    });
}

} // namespace openrts::editor

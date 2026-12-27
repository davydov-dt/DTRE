// The station diagram (diagram/): Берёзово's layout read from its JSON5,
// a route setting its switches, and the drawing reporting a click on a
// signal through ImGui's own events, with no window (no backend: the frame
// is built, not shown).
// And where a train's number stands in a switch section: on the way the
// switch is set to.

#include <openrts/diagram/builder.hpp>
#include <openrts/diagram/draw.hpp>
#include <openrts/diagram/layout.hpp>
#include <openrts/ui/text.hpp>

#include <imgui.h>
#include <imgui_internal.h>

#include <cmath>
#include <cstdio>
#include <optional>
#include <set>
#include <string>

namespace {

int failures = 0;

void check(const bool ok, const std::string& what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
        ++failures;
    }
}

} // namespace

int main() {
    using namespace openrts::diagram;
    openrts::ui::set_ui_language(openrts::ui::UiLanguage::russian);

    const auto loaded = load_layout(OPENRTS_SOURCE_DIR "/arm/demo/berezovo.layout.json5");
    check(loaded.ok(), "Берёзово's layout reads: " + loaded.error);
    if (!loaded.ok()) return 1;
    const Layout& layout = *loaded.layout;
    check(layout.station == "Берёзово", "the station's name");
    check(layout.switches.size() == 13, "13 switches (1-12 and 14), got " + std::to_string(layout.switches.size()));
    check(layout.find_signal("Н") && layout.find_signal("ЧД") && layout.find_signal("М4"), "signals by name");
    check(!layout.pieces.empty() && !layout.joints.empty(), "pieces and joints made by finish()");

    // Н → 3П: switch 1 straight, 9 and 11 to the branch (the object panel of screen 01).
    const auto* route = layout.find_route("Н-3П");
    check(route != nullptr, "route Н-3П");
    if (route) {
        LiveState state;
        state.set_route(*route);
        const auto at = [&](const char* n) { return state.switches.contains(n) ? state.switches.at(n) : SwitchState{}; };
        check(at("1").in_route && at("1").position == SwitchPosition::plus, "Н → 3П: switch 1 in «+»");
        check(at("9").in_route && at("9").position == SwitchPosition::minus, "Н → 3П: switch 9 in «−»");
        check(at("11").in_route && at("11").position == SwitchPosition::minus, "Н → 3П: switch 11 in «−»");
        check(state.routes.size() == 1 && !state.routes.front().shunting, "one train route");
    }

    // A broken file: the reason, not a layout.
    const auto broken = parse_layout("{ tracks: [ ");
    check(!broken.ok() && !broken.error.empty(), "a broken layout gives its reason");

    // A click on signal Н: hovered and clicked through ImGui's events, while
    // the canvas under it takes the mouse (as in the station window).
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = {1600.0f, 800.0f};
    io.DeltaTime = 1.0f / 60.0f;
    unsigned char* pixels = nullptr;
    int w = 0;
    int h = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
    LiveState state;
    state.signals["Н"].aspect = Aspect::two_yellow;
    std::optional<Pick> clicked;
    ImVec2 target{};
    for (int frame = 0; frame < 4; ++frame) {
        if (frame == 1) io.AddMousePosEvent(target.x, target.y);
        if (frame == 2) io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
        if (frame == 3) io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0.0f, 0.0f});
        ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::Begin("diagram", nullptr, ImGuiWindowFlags_NoDecoration);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const ImVec2 size = ImGui::GetContentRegionAvail();
        ImGui::InvisibleButton("##canvas", size);
        Interaction interaction;
        const auto g = draw(ImGui::GetWindowDrawList(), ImRect{p, {p.x + size.x, p.y + size.y}}, layout, state, DrawOptions{}, &interaction);
        if (frame == 0) {
            const auto it = g.signal_boxes.find("Н");
            check(it != g.signal_boxes.end(), "signal Н has a box");
            if (it != g.signal_boxes.end()) target = it->second.GetCenter();
        }
        if (frame >= 1) check(interaction.hovered == Pick{PickKind::signal, "Н"}, "the mouse over Н hovers it (frame " + std::to_string(frame) + ")");
        if (interaction.clicked) clicked = interaction.clicked;
        ImGui::End();
        ImGui::Render();
    }
    check(clicked == Pick{PickKind::signal, "Н"}, "a click on Н picks it");

    // A train's number in a switch section stands on the way the switch is
    // set to (the testers, 2026-12-18: 2404 received onto track 6 was written
    // on 8СП's branch to track 4, beside 2402 standing there). 8СП: switch 8
    // at (47, 4), plus up the diagonal to track 6, minus level to track 4.
    const auto number_at = [&](const SwitchPosition position, const std::optional<double> x = std::nullopt) {
        LiveState live;
        live.switches["8"].position = position;
        TrainTag tag;
        tag.number = "2404";
        tag.section = "8СП";
        tag.dir = -1;
        tag.kind = TrainKind::freight;
        tag.x = x;
        live.trains.push_back(tag);
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0.0f, 0.0f});
        ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::Begin("diagram", nullptr, ImGuiWindowFlags_NoDecoration);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const ImVec2 size = ImGui::GetContentRegionAvail();
        const auto g = draw(ImGui::GetWindowDrawList(), ImRect{p, {p.x + size.x, p.y + size.y}}, layout, live, DrawOptions{});
        ImGui::End();
        ImGui::Render();
        const auto it = g.train_boxes.find("2404");
        check(it != g.train_boxes.end(), "the train in 8СП has a number drawn");
        // Back in grid units.
        const ImVec2 c = it != g.train_boxes.end() ? it->second.GetCenter() : ImVec2{};
        return Point{(c.x - g.origin.x) / g.unit, (g.origin.y - c.y) / g.unit_y};
    };
    const auto near_point = [](const Point p, const double x, const double y) { return std::abs(p.x - x) < 0.3 && std::abs(p.y - y) < 0.3; };
    const auto text_of = [](const Point p) { return "(" + std::to_string(p.x) + ", " + std::to_string(p.y) + ")"; };
    {
        // To track 6: on the level piece by Н6, (42, 6)-(45, 6); never on the branch to track 4 (row 4).
        const Point p = number_at(SwitchPosition::plus);
        check(near_point(p, 43.5, 6.0), "switch 8 in «+»: the number of a train in 8СП is on the way to track 6, got " + text_of(p));
        check(std::abs(p.y - 4.0) > 1.0, "switch 8 in «+»: the number is not on the branch to track 4");
    }
    {
        // To track 4: on that branch, (42, 4)-(47, 4).
        const Point p = number_at(SwitchPosition::minus);
        check(near_point(p, 44.5, 4.0), "switch 8 in «−»: the number of a train in 8СП is on the branch to track 4, got " + text_of(p));
    }
    {
        // No control of the switch: both ways are lit, the number at the section's middle as before.
        const Point p = number_at(SwitchPosition::no_control);
        const auto middle = layout.section_middle("8СП");
        check(middle && near_point(p, middle->x, middle->y), "switch 8 without control: the number is at the section's middle, got " + text_of(p));
    }
    {
        // A scene's own x keeps the row it was drawn for.
        const Point p = number_at(SwitchPosition::plus, 44.0);
        const auto middle = layout.section_middle("8СП");
        check(middle && near_point(p, 44.0, middle->y), "a number with its own x keeps the middle's row, got " + text_of(p));
    }
    {
        // The tracks with no overhead wire (2026-12-27): a blue hatching along the line, under it, where the
        // layout says, and nowhere else.
        const auto wired = parse_layout("{ station: 'С', tracks: [ { section: '1П', a: [0, 0], b: [10, 0] }, { section: '3П', a: [10, 0], b: [20, 0] },"
                                        " { section: '5П', a: [0, 3], b: [20, 3] } ], wire: 'parts', bare: [ [0, 0, 6, 0], [0, 3, 20, 3] ] }");
        check(wired.ok(), "a layout with its wire reads: " + wired.error);
        if (wired.ok()) {
            check(wired.layout->wire == WireCover::parts && wired.layout->bare.size() == 2 && wired.layout->bare[0].b.x == 6.0, "the wire's parts are read");
            const auto again = parse_layout(write_layout(*wired.layout));
            check(again.ok() && again.layout->wire == WireCover::parts && again.layout->bare.size() == 2 && again.layout->bare[1].b.x == 20.0, "and written");
            for (const bool occupied : {false, true}) {
                LiveState live;
                if (occupied) live.occupied.insert("1П");
                ImGui::NewFrame();
                ImGui::SetNextWindowPos({0.0f, 0.0f});
                ImGui::SetNextWindowSize(io.DisplaySize);
                ImGui::Begin("diagram", nullptr, ImGuiWindowFlags_NoDecoration);
                auto* list = ImGui::GetWindowDrawList();
                const ImVec2 p = ImGui::GetCursorScreenPos();
                const ImVec2 size = ImGui::GetContentRegionAvail();
                const auto g = draw(list, ImRect{p, {p.x + size.x, p.y + size.y}}, *wired.layout, live, DrawOptions{});
                std::size_t strokes = 0, strays = 0;
                int last_stroke = -1, first_red = -1;
                bool out_past = false;
                for (int i = 0; i < list->VtxBuffer.Size; ++i) {
                    const auto& v = list->VtxBuffer[i];
                    const auto rgb = v.col & ~IM_COL32_A_MASK;
                    if (occupied && first_red < 0 && rgb == (colour("occupied") & ~IM_COL32_A_MASK)) first_red = i;
                    if (rgb != (colour("bare") & ~IM_COL32_A_MASK)) continue;
                    ++strokes;
                    last_stroke = i;
                    const double x = (v.pos.x - g.origin.x) / g.unit, y = (g.origin.y - v.pos.y) / g.unit_y;
                    const double off = std::min(std::abs(y), std::abs(y - 3.0)) * g.unit_y;
                    out_past = out_past || off > g.line / 2 + 1.5;
                    if (off > g.line * 2.5 || (std::abs(y) < 1.0 && x > 6.4)) ++strays;
                }
                check(strokes > 100 && strays == 0, "the strokes lie along the tracks with no wire only (" + std::to_string(strokes) + " vertices, " + std::to_string(strays) + " elsewhere)");
                check(out_past, "they stand out past the line's edges");
                if (occupied) check(first_red > last_stroke, "and under the line: an occupied track's red is whole");
                ImGui::End();
                ImGui::Render();
            }
        }
        const auto silent = parse_layout("{ station: 'С', tracks: [ { section: '1П', a: [0, 0], b: [10, 0] } ] }");
        check(silent.ok() && silent.layout->wire == WireCover::unknown && silent.layout->bare.empty() && write_layout(*silent.layout).find("wire") == std::string::npos,
              "a layout that says nothing of the wire stays so");
    }
    ImGui::DestroyContext();

    {
        // The three yellows of a reception up to a dividing signal: the mast's three yellow lenses, not its red.
        std::set<int> lit, flashing;
        check(aspect_from("YYY") == Aspect::three_yellow, "a scene names the three yellows «YYY»");
        aspect_lenses(Aspect::three_yellow, "ЖЖКЖ", lit, flashing);
        check(lit == std::set<int>{0, 1, 3} && flashing.empty(), "three yellows light the three yellow lenses, steady");
        lit.clear();
        aspect_lenses(Aspect::two_yellow, "ЖЖКЖ", lit, flashing);
        check(lit.size() == 2 && !lit.contains(2), "two yellows light two of them");
    }

    // The trainer's hand-made stations in the diagram's part of a 1920 × 1080 console: no text lies
    // over another or over a signal's lamps.
    for (const char* file : {"berezovo.layout.json5", "sim-passing.layout.json5", "klenovaya.layout.json5"}) {
        const auto station = load_layout(std::string(OPENRTS_SOURCE_DIR "/arm/demo/") + file);
        check(station.ok(), std::string(file) + " reads: " + station.error);
        if (!station.ok()) continue;
        LabelView window;
        window.width = 1470.0;
        window.height = 500.0;
        window.switch_numbers = true;
        const auto count = count_labels(*station.layout, window);
        std::printf("diagram: %s in the console: %.1f px a column, %zu texts, %zu overlapping pairs, %zu over lamps\n", file, count.unit, count.labels,
                    count.overlaps, count.over_lamps);
        for (const auto& p : count.pairs) std::printf("  overlap: %s\n", p.c_str());
        check(count.overlaps == 0 && count.over_lamps == 0, std::string(file) + ": its texts are clear of one another and of the lamps");
    }

    if (failures == 0) std::puts("diagram: ok");
    return failures == 0 ? 0 : 1;
}

// The station diagram (diagram/): Берёзово's layout read from its JSON5,
// a route setting its switches, and the drawing reporting a click on a
// signal through ImGui's own events, with no window (no backend: the frame
// is built, not shown).

#include <openrts/diagram/draw.hpp>
#include <openrts/diagram/layout.hpp>
#include <openrts/ui/text.hpp>

#include <imgui.h>
#include <imgui_internal.h>

#include <cstdio>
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
    ImGui::DestroyContext();

    if (failures == 0) std::puts("diagram: ok");
    return failures == 0 ? 0 : 1;
}

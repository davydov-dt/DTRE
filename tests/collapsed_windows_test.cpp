// Collapsed windows as wide as their title (ui/layout.hpp,
// narrow_collapsed_windows; testers 2026-12-22), with ImGui and no window:
// a 600 px window collapsed shrinks to its title, opened again it is 600 px;
// the open width outlives the layout file; a docked-off (NoCollapse) window
// and a child are left alone.
#include <cstring>
#include <iostream>
#include <string>

#include <imgui.h>
#include <imgui_internal.h>

#include <openrts/ui/layout.hpp>

namespace {

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

enum class Collapse { keep, collapse, open };

// One frame: the window "Track control" (600 x 300 at first), collapsed or
// opened as asked, and a NoCollapse window beside it.
void frame(const Collapse collapse) {
    auto& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1600.0f, 900.0f);
    io.DeltaTime = 1.0f / 60.0f;
    openrts::ui::narrow_collapsed_windows();
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(10.0f, 10.0f), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(600.0f, 300.0f), ImGuiCond_FirstUseEver);
    if (collapse != Collapse::keep) ImGui::SetNextWindowCollapsed(collapse == Collapse::collapse);
    bool open = true;
    if (ImGui::Begin("Track control###track", &open)) ImGui::TextUnformatted("rows");
    ImGui::End();
    ImGui::SetNextWindowSize(ImVec2(500.0f, 200.0f), ImGuiCond_FirstUseEver);
    ImGui::Begin("fixed", nullptr, ImGuiWindowFlags_NoCollapse);
    ImGui::End();
    ImGui::Render();
}

float width_of(const char* name) {
    const ImGuiWindow* window = ImGui::FindWindowByName(name);
    return window ? window->Size.x : -1.0f;
}

} // namespace

int main() {
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    unsigned char* pixels = nullptr;
    int width = 0, height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);

    for (int i = 0; i < 3; ++i) frame(Collapse::keep);
    check(width_of("Track control###track") == 600.0f, "open at first: 600 px");

    frame(Collapse::collapse);
    for (int i = 0; i < 2; ++i) frame(Collapse::keep);
    const float narrow = width_of("Track control###track");
    const float title = ImGui::CalcTextSize("Track control").x;
    check(narrow > title && narrow < 300.0f, "collapsed: about its title's width, got " + std::to_string(narrow));
    check(width_of("fixed") == 500.0f, "a window that does not collapse keeps its width");

    // The layout file keeps the open width beside ImGui's narrow one.
    const std::string saved = ImGui::SaveIniSettingsToMemory();
    check(saved.find("[OpenrtsCollapsed][Widths]") != std::string::npos, "the layout file has the open widths");

    frame(Collapse::open);
    for (int i = 0; i < 2; ++i) frame(Collapse::keep);
    check(width_of("Track control###track") == 600.0f, "opened again: 600 px, got " + std::to_string(width_of("Track control###track")));

    // A new run: collapsed from the layout file, opened at its old width.
    ImGui::DestroyContext();
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    openrts::ui::narrow_collapsed_windows(); // its settings' reader before the file is read
    ImGui::LoadIniSettingsFromMemory(saved.c_str(), saved.size());
    for (int i = 0; i < 3; ++i) frame(Collapse::keep);
    check(width_of("Track control###track") < 300.0f, "a new run: still collapsed and narrow");
    frame(Collapse::open);
    for (int i = 0; i < 2; ++i) frame(Collapse::keep);
    check(width_of("Track control###track") == 600.0f, "a new run, opened: 600 px, got " + std::to_string(width_of("Track control###track")));
    ImGui::DestroyContext();

    if (failures == 0) std::cout << "collapsed windows: ok\n";
    return failures == 0 ? 0 : 1;
}

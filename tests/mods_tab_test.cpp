// The start menu's Mods tab (game/src/mods_tab.hpp), drawn without a window:
// its boxes and buttons pressed, openrts.ini read after each.
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

#include <imgui.h>
#include <imgui_internal.h>

#include "mods_tab.hpp"
#include "test_temp.hpp"

namespace {

namespace fs = std::filesystem;

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

void write(const fs::path& file, const std::string& text) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << text;
}

std::string read(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
}

openrts::game::ModsTab tab;
fs::path root;

// One frame of the menu with the tab in it; true: the tab changed the file.
bool frame() {
    auto& io = ImGui::GetIO();
    io.DisplaySize = {1000.0f, 700.0f};
    io.DeltaTime = 1.0f / 60.0f;
    ImGui::NewFrame();
    ImGui::SetNextWindowPos({0.0f, 0.0f});
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::Begin("menu", nullptr, ImGuiWindowFlags_NoDecoration);
    const bool changed = tab.draw(root, 600.0f);
    ImGui::End();
    ImGui::Render();
    return changed;
}

struct Spot {
    ImGuiID id;
    ImVec2 at;
};

// The controls a line across the window meets, in order.
std::vector<Spot> controls(const ImVec2 from, const ImVec2 to) {
    std::vector<Spot> found;
    for (int i = 0; i <= 250; ++i) {
        const float t = static_cast<float>(i) / 250.0f;
        const ImVec2 at{from.x + (to.x - from.x) * t, from.y + (to.y - from.y) * t};
        ImGui::GetIO().AddMousePosEvent(at.x, at.y);
        frame();
        const auto id = ImGui::GetCurrentContext()->HoveredId;
        if (id != 0 && std::none_of(found.begin(), found.end(), [&](const Spot& s) { return s.id == id; })) found.push_back({id, at});
    }
    return found;
}

bool press(const ImVec2 at) {
    auto& io = ImGui::GetIO();
    bool changed = false;
    io.AddMousePosEvent(at.x + 2.0f, at.y + 2.0f);
    changed |= frame();
    io.AddMouseButtonEvent(0, true);
    changed |= frame();
    io.AddMouseButtonEvent(0, false);
    changed |= frame();
    changed |= frame();
    return changed;
}

} // namespace

int main() {
    const auto work = openrts::tests::test_temp_folder("openrts-mods-tab-test");
    fs::remove_all(work);
    root = work;
    const auto ini = root / "openrts.ini";
    const auto folder = root / "MODS_OPENRTS";
    write(folder / "textures" / "ROUTES" / "X" / "a.ace", "a");
    write(folder / "clock" / "mod.json5", R"({ id: "clock", name: "Часы", version: "1.2.0", api: "1.0" })");
    write(folder / "packed" / "openrts-pack.ini", "[Pack]\nName = Packed route\nVersion = 2025.01\n");
    write(ini, "; mine\n[Vfs]\nHotReload = 1\n[Mods]\n1 = textures ; from the forum\n2 = away\n");

    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    unsigned char* pixels = nullptr;
    int width = 0, height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    for (int i = 0; i < 3; ++i) check(!frame(), "drawn: the file not touched");

    const auto& mods = tab.mods();
    check(mods.size() == 4 && mods[0].file == "textures" && mods[0].on && mods[1].file == "away" && mods[1].on && !mods[1].there, "the mods on, in their order");
    check(mods.size() == 4 && mods[2].file == "clock" && !mods[2].on && mods[2].name == "Часы" && mods[2].version == "1.2.0" && mods[2].script &&
              mods[3].file == "packed" && mods[3].name == "Packed route" && mods[3].version == "2025.01" && !mods[3].script,
          "the rest by name, with the names and versions they give");

    // The boxes down the first column (its heading above them, the folder's
    // button below).
    const float x = 20.0f;
    const auto column = [&] {
        auto found = controls({x, 0.0f}, {x, 600.0f});
        if (!found.empty()) found.erase(found.begin());
        return found;
    };
    auto boxes = column();
    check(boxes.size() >= 4, "a box for each mod: " + std::to_string(boxes.size()));
    if (boxes.size() < 4) return 1;
    check(press(boxes[2].at), "the clock's box pressed");
    check(read(ini) == "; mine\n[Vfs]\nHotReload = 1\n[Mods]\n1 = textures ; from the forum\n2 = away\n3 = clock\n", "a mod on: " + read(ini));
    check(press(boxes[1].at), "the missing mod's box pressed");
    check(read(ini) == "; mine\n[Vfs]\nHotReload = 1\n[Mods]\n1 = textures ; from the forum\n3 = clock\n", "a missing mod off: " + read(ini));

    // The first mod's row: its box, Up (greyed), Down.
    const auto row = controls({x, boxes[0].at.y + 2.0f}, {990.0f, boxes[0].at.y + 2.0f});
    check(row.size() == 3, "a row's controls: " + std::to_string(row.size()));
    if (row.size() == 3) {
        const auto before = read(ini);
        check(!press(row[1].at) && read(ini) == before, "Up on the first one: greyed");
        check(press(row[2].at), "Down pressed");
        check(read(ini) == "; mine\n[Vfs]\nHotReload = 1\n[Mods]\n1 = clock\n3 = textures ; from the forum\n", "the order changed: " + read(ini));
        check(tab.mods()[0].file == "clock" && tab.mods()[1].file == "textures", "the table follows");
    }

    // A mod whose name the file cannot hold: told, the file as it was.
    fs::remove_all(folder);
    write(folder / "a;b" / "x.txt", "x");
    write(ini, "[Mods]\n");
    root = work / ".";
    for (int i = 0; i < 3; ++i) frame();
    boxes = column();
    check(!boxes.empty() && !press(boxes.front().at) && read(ini) == "[Mods]\n", "a name with a ; is refused");

    ImGui::DestroyContext();
    fs::remove_all(work);
    if (failures == 0) std::cout << "mods tab: ok\n";
    return failures == 0 ? 0 : 1;
}

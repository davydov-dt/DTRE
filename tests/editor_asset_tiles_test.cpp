// The Assets window's tiles (docs/editor.md, "Tiles"): only those in sight
// are drawn and ask for their pictures, a folder of ten thousand files too;
// a long name wraps; the click, the double click, a file brought into sight.
// ImGui alone, without a window: its mouse is the test's.

#include <chrono>
#include <iostream>
#include <set>
#include <string>
#include <vector>

#include <imgui.h>

#include "asset_tiles.hpp"

using namespace openrts::editor;

namespace {

int failures = 0;

void check(const bool condition, const std::string& message) {
    if (condition) return;
    ++failures;
    std::cerr << "FAIL: " << message << "\n";
}

struct Seen {
    TileEvents events;
    std::set<std::string> pictures;
    std::vector<ImVec2> middles; // by tile, those laid out in this frame
    int items = 0;
};

Seen frame(TileView& view, const int count, const std::string& list, const std::function<AssetTile(int)>& tile, const int scroll_to = -1) {
    auto& io = ImGui::GetIO();
    io.DisplaySize = {800.0f, 600.0f};
    io.DeltaTime = 1.0f / 60.0f;
    ImGui::NewFrame();
    ImGui::SetNextWindowPos({0, 0});
    ImGui::SetNextWindowSize({800.0f, 600.0f});
    ImGui::Begin("tiles", nullptr, ImGuiWindowFlags_NoDecoration);
    Seen seen;
    seen.middles.resize(static_cast<std::size_t>(count), {-1.0f, -1.0f});
    seen.events = draw_tiles(
        view, "##t", {0, 0}, count, list, list, tile,
        [&](const std::string& path) {
            seen.pictures.insert(path);
            return Thumbnail{};
        },
        scroll_to,
        [&](const int i) {
            ++seen.items;
            const auto a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
            seen.middles[static_cast<std::size_t>(i)] = {(a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f};
        });
    ImGui::End();
    ImGui::Render();
    return seen;
}

} // namespace

int main() {
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    unsigned char* pixels = nullptr;
    int w = 0, h = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
    io.Fonts->SetTexID(static_cast<ImTextureID>(1));

    TileView view{.on = true, .size = 96.0f};
    const auto file = [](const int i) { return AssetTile{.name = "house " + std::to_string(i) + ".s", .picture = "SHAPES/house " + std::to_string(i) + ".s", .chosen = i == 3}; };

    // Ten thousand: a screenful of them, in little time.
    frame(view, 10000, "many", file);
    const auto began = std::chrono::steady_clock::now();
    auto seen = frame(view, 10000, "many", file);
    const auto took = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
    check(seen.items > 20 && seen.items < 120, "a screenful is laid out: " + std::to_string(seen.items));
    check(!seen.pictures.empty() && static_cast<int>(seen.pictures.size()) <= seen.items && seen.pictures.contains("SHAPES/house 0.s"), "those alone ask: " + std::to_string(seen.pictures.size()));
    check(took < 20.0, "a frame of ten thousand: " + std::to_string(took) + " ms");
    std::cout << "10000 tiles: " << seen.items << " laid out, " << took << " ms\n";

    // The least size on a large pane: no more pictures than the viewer keeps.
    view.size = 1.0f;
    seen = frame(view, 10000, "many", file);
    check(view.size == TileView::least && seen.pictures.size() <= 288, "the least size: " + std::to_string(seen.pictures.size()));
    view.size = 96.0f;

    // One far down is brought into sight.
    frame(view, 10000, "many", file, 7777);
    seen = frame(view, 10000, "many", file);
    const auto far = seen.middles[7777];
    check(far.y > 0.0f && far.y < 600.0f, "brought into sight: " + std::to_string(far.y));

    // Another folder begins at its top.
    frame(view, 10000, "another", file);
    seen = frame(view, 10000, "another", file);
    check(seen.middles[0].y > 0.0f && seen.middles[7777].y < 0.0f, "another folder from its top");

    // A name longer than its tile wraps: its row alone is higher. One word
    // with no place to break at, a name of a letter, an empty one end too.
    const std::vector<std::string> names = {"a.s", "b.s", "Очень длинное имя станционного здания с пристройкой 1905 года.s",
                                            "оченьдлинноеимястанционногозданияспристройкойбезпробелов.s", "", "x"};
    const auto named = [&](const int i) { return AssetTile{.name = names[static_cast<std::size_t>(i)]}; };
    view = {.on = true, .size = 256.0f};
    frame(view, 2, "short", named);
    const float low = view.tops.at(1);
    view = {.on = true, .size = 96.0f};
    frame(view, 6, "long", named);
    const float tall = view.tops.at(1);
    TileView plain{.on = true, .size = 96.0f};
    frame(plain, 2, "short", named);
    check(tall > plain.tops.at(1) + ImGui::GetTextLineHeight() * 2.0f, "a long name's row is higher: " + std::to_string(tall) + " " + std::to_string(plain.tops.at(1)));
    check(low > tall * 0.5f, "a large tile is a large one");

    // The mouse: a click chooses, a double click opens.
    view = {.on = true, .size = 96.0f};
    const auto mixed = [&](const int i) { return i == 1 ? AssetTile{.name = "folder", .folder = true} : file(i); };
    io.AddMousePosEvent(-100.0f, -100.0f);
    frame(view, 20, "mixed", mixed);
    seen = frame(view, 20, "mixed", mixed);
    const auto press = [&](const ImVec2 at) {
        TileEvents all;
        const auto merge = [&](const Seen& s) {
            if (s.events.clicked >= 0) all.clicked = s.events.clicked;
            if (s.events.opened >= 0) all.opened = s.events.opened;
        };
        io.AddMousePosEvent(at.x, at.y);
        merge(frame(view, 20, "mixed", mixed));
        io.AddMouseButtonEvent(0, true);
        merge(frame(view, 20, "mixed", mixed));
        io.AddMouseButtonEvent(0, false);
        merge(frame(view, 20, "mixed", mixed));
        return all;
    };
    auto events = press(seen.middles[4]);
    check(events.clicked == 4 && events.opened == -1, "a click chooses: " + std::to_string(events.clicked) + " " + std::to_string(events.opened));
    events = press(seen.middles[1]);
    check(events.clicked == 1 && events.opened == -1, "one click on a folder does not open it: " + std::to_string(events.opened));
    events = press(seen.middles[1]);
    check(events.opened == 1, "the second one does: " + std::to_string(events.opened));

    // Nothing to show.
    seen = frame(view, 0, "none", file);
    check(seen.items == 0 && seen.events.clicked == -1, "an empty folder");

    ImGui::DestroyContext();
    if (failures == 0) std::cout << "editor asset tiles: ok\n";
    return failures == 0 ? 0 : 1;
}

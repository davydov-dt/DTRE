// The track map's retarder layer (trackmap/track_map.hpp), with ImGui and no
// window: a retarder's point picked under the cursor (a train over it wins
// unless the cursor is right on its mark), a left drag up setting it
// (150 px the whole range), the drag's end told, and nothing dragged on a
// map that does not set them.
#include <cmath>
#include <iostream>
#include <memory>
#include <optional>
#include <string>

#include <imgui.h>

#include <openrts/formats/object_index.hpp>
#include <openrts/simulation/retarders.hpp>
#include <openrts/simulation/track_network.hpp>
#include <openrts/simulation/train.hpp>
#include <openrts/trackmap/track_map.hpp>

namespace {

using namespace openrts;

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

// One frame of the map in a 800 x 600 window, the cursor at `mouse`, the
// left button as given.
trackmap::TrackMap::Frame frame(trackmap::TrackMap& map, const ImVec2 mouse, const bool down) {
    auto& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(800.0f, 600.0f);
    io.DeltaTime = 1.0f / 60.0f;
    io.AddMousePosEvent(mouse.x, mouse.y);
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(800.0f, 600.0f));
    ImGui::Begin("map", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove);
    const auto result = map.draw(nullptr);
    ImGui::End();
    ImGui::Render();
    return result;
}

} // namespace

int main() {
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    unsigned char* pixels = nullptr;
    int width = 0, height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);

    auto network = simulation::straight_test_track(1000.0);
    formats::RouteRetarders route;
    formats::RouteRetarder r;
    r.id = 4;
    r.name = "ВЗ-1";
    r.position = formats::RoutePosition{.z = 300.0};
    r.min_force = 0.0f;
    r.max_force = 40000.0f;
    r.points.push_back({.radius = 10.0f, .decline = 5000.0f});
    r.initial.push_back(50.0f);
    route.retarders.push_back(r);
    network->set_retarders(simulation::Retarders::build(route, *network));
    auto& retarders = *network->retarders();

    trackmap::TrackMap map(*network, formats::RoutePosition{});
    const auto at = network->point(1, 300.0);
    check(at.has_value(), "the point's track");
    if (!at) return 1;
    map.centre_on(*at, 2.0);
    frame(map, ImVec2(-100.0f, -100.0f), false); // lays the canvas out
    const ImVec2 mark = map.screen(*at);

    const auto picked = map.pick(mark, nullptr);
    check(picked.kind == trackmap::PickKind::retarder && picked.retarder == 4 && picked.retarder_point == 0, "the retarder's point picked");

    // A car over it: the car, 6 px along the track off the mark; the
    // retarder right on it.
    const auto before = network->point(1, 290.0), after = network->point(1, 310.0);
    map.trains.push_back({.id = 9, .colour = IM_COL32(0, 0, 200, 255), .cars = {{*after, *before}}});
    const ImVec2 along(mark.x, mark.y - 6.0f);
    check(map.pick(along, nullptr).kind == trackmap::PickKind::train, "a car over it, the cursor off its mark: the car");
    check(map.pick(mark, nullptr).kind == trackmap::PickKind::retarder, "the cursor on its mark: the retarder");
    map.trains.clear();

    // Not editable: no drag.
    frame(map, mark, false);
    auto f = frame(map, mark, true);
    f = frame(map, ImVec2(mark.x, mark.y - 75.0f), true);
    check(!f.retarder, "a map that does not set them drags nothing");
    frame(map, ImVec2(mark.x, mark.y - 75.0f), false);

    // Editable: press on it, drag 75 px up: +50 %.
    map.retarders_editable = true;
    frame(map, mark, false);
    f = frame(map, mark, true);
    check(f.left_click && f.left_click->kind == trackmap::PickKind::retarder, "the press picks it");
    f = frame(map, ImVec2(mark.x, mark.y - 75.0f), true);
    check(f.retarder && f.retarder->retarder == 4 && f.retarder->point == 0 && f.retarder->setting == 100.0f && !f.retarder->done,
          "75 px up from 50 %: 100 %");
    if (f.retarder) retarders.set(f.retarder->retarder, f.retarder->point, f.retarder->setting);
    f = frame(map, ImVec2(mark.x, mark.y + 400.0f), true);
    check(f.retarder && f.retarder->setting == 0.0f, "far down: held at 0 %");
    f = frame(map, ImVec2(mark.x, mark.y + 400.0f), false);
    check(f.retarder && f.retarder->done && f.retarder->setting == 0.0f, "let go: the drag's end told");
    f = frame(map, ImVec2(mark.x, mark.y), false);
    check(!f.retarder, "nothing after it");
    check(retarders.point(4, 0)->setting == 100.0f, "the map sets nothing itself: its owner does");

    ImGui::DestroyContext();
    if (failures == 0) std::cout << "retarder map tests passed\n";
    return failures == 0 ? 0 : 1;
}

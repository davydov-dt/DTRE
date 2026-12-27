// The track map's names kept apart (trackmap/label_layout.hpp, 2026-12-21):
// turned boxes overlap or not; names piled on one point come out apart, the
// most important at its own place, the rest moved or left out; the same
// places after a pan and after a name added; one moved off its own place
// keeps its new one while that fits, goes back once its own is free; and
// 100 trains with 600 stations put in well under a frame. Then the track
// map itself (ImGui without a window): 20 trains on one spot named apart,
// the picked one at its own place, the same after a pan.
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <random>
#include <string>
#include <vector>

#include <imgui.h>

#include <openrts/simulation/track_network.hpp>
#include <openrts/simulation/train.hpp>
#include <openrts/trackmap/label_layout.hpp>
#include <openrts/trackmap/track_map.hpp>

namespace {

using namespace openrts::trackmap;

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

// A level name's places round a point, as the map makes them: its own
// corner (upper right), the other corners, above, below, then twice more
// farther off and beside it.
std::vector<LabelBox> level_places(const float x, const float y, const float w, const float h, const float gap = 6.0f) {
    std::vector<LabelBox> places;
    const auto box = [&](const float cx, const float cy) { places.push_back({.x = cx, .y = cy, .half_length = w * 0.5f, .half_height = h * 0.5f}); };
    for (int ring = 0; ring < 3; ++ring) {
        const float gx = gap + static_cast<float>(ring) * 12.0f, gy = gap + static_cast<float>(ring) * (h + 4.0f);
        const float right = x + gx + w * 0.5f, left = x - gx - w * 0.5f, up = y - gy - h * 0.5f, down = y + gy + h * 0.5f;
        box(right, up);
        box(right, down);
        box(left, up);
        box(left, down);
        box(x, up);
        box(x, down);
        if (ring > 0) {
            box(right, y);
            box(left, y);
        }
    }
    return places;
}

std::vector<LabelBox> moved(std::vector<LabelBox> places, const float dx, const float dy) {
    for (auto& b : places) {
        b.x += dx;
        b.y += dy;
    }
    return places;
}

struct Name {
    std::uint64_t key;
    int priority;
    std::vector<LabelBox> places;
};

// One frame: every name added, solved; the places chosen (-1 left out).
std::vector<int> frame(LabelLayout& layout, const std::vector<Name>& names) {
    layout.begin();
    for (const auto& n : names) layout.add(n.key, n.priority, n.places);
    layout.solve(2.0f);
    std::vector<int> out;
    for (std::size_t i = 0; i < names.size(); ++i) {
        const auto c = layout.chosen(i);
        out.push_back(c ? static_cast<int>(*c) : -1);
    }
    return out;
}

// One frame of the map in an 800 x 600 window.
void map_frame(TrackMap& map) {
    auto& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(800.0f, 600.0f);
    io.DeltaTime = 1.0f / 60.0f;
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(800.0f, 600.0f));
    ImGui::Begin("map", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove);
    map.draw(nullptr);
    ImGui::End();
    ImGui::Render();
}

// The places a layout chose (-1 left out).
std::vector<int> chosen_of(const LabelLayout& layout) {
    std::vector<int> out;
    for (std::size_t i = 0; i < layout.size(); ++i) {
        const auto c = layout.chosen(i);
        out.push_back(c ? static_cast<int>(*c) : -1);
    }
    return out;
}

// No two names put come within 2 px of each other (a hair less: floats).
bool apart(const LabelLayout& layout, const std::vector<int>& chosen) {
    for (std::size_t i = 0; i < chosen.size(); ++i) {
        if (chosen[i] < 0) continue;
        for (std::size_t j = i + 1; j < chosen.size(); ++j) {
            if (chosen[j] < 0) continue;
            if (labels_overlap(layout.place(i, static_cast<std::size_t>(chosen[i])), layout.place(j, static_cast<std::size_t>(chosen[j])), 1.9f))
                return false;
        }
    }
    return true;
}

} // namespace

int main() {
    // Boxes: level ones apart and touching; a cross of two turned ones; two
    // turned ones side by side whose screen boxes meet though they do not.
    const LabelBox a{.x = 0.0f, .y = 0.0f, .half_length = 20.0f, .half_height = 5.0f};
    check(!labels_overlap(a, {.x = 50.0f, .y = 0.0f, .half_length = 20.0f, .half_height = 5.0f}), "level boxes 10 px apart");
    check(labels_overlap(a, {.x = 39.0f, .y = 0.0f, .half_length = 20.0f, .half_height = 5.0f}), "level boxes overlapping by 1 px");
    check(labels_overlap(a, {.x = 0.0f, .y = 11.5f, .half_length = 20.0f, .half_height = 5.0f}, 2.0f), "level boxes 1.5 px apart, 2 px kept");
    const float d = std::sqrt(0.5f);
    const LabelBox up{.x = 0.0f, .y = 0.0f, .along_x = d, .along_y = d, .half_length = 30.0f, .half_height = 4.0f};
    const LabelBox down{.x = 0.0f, .y = 0.0f, .along_x = d, .along_y = -d, .half_length = 30.0f, .half_height = 4.0f};
    check(labels_overlap(up, down), "two turned boxes crossing");
    const LabelBox beside{.x = -10.0f * d, .y = 10.0f * d, .along_x = d, .along_y = d, .half_length = 30.0f, .half_height = 4.0f};
    check(!labels_overlap(up, beside), "two turned boxes 2 px apart side by side (their screen boxes meet)");

    // 40 names on one point (a station with trains on top of each other):
    // apart, the picked train at its own place, the rest moved or left out.
    std::vector<Name> pile;
    pile.push_back({.key = 1, .priority = 1000, .places = level_places(400.0f, 300.0f, 90.0f, 14.0f)});
    for (std::uint64_t k = 2; k <= 30; ++k) pile.push_back({.key = k, .priority = 800, .places = level_places(400.0f, 300.0f, 90.0f, 14.0f)});
    for (std::uint64_t k = 31; k <= 40; ++k) pile.push_back({.key = k, .priority = 600, .places = level_places(400.0f, 300.0f, 120.0f, 18.0f)});
    LabelLayout layout;
    const auto first = frame(layout, pile);
    check(apart(layout, first), "a pile of 40 names comes out apart");
    check(first[0] == 0, "the picked train at its own place");
    int shown = 0, stations = 0;
    for (std::size_t i = 0; i < first.size(); ++i) {
        shown += first[i] >= 0 ? 1 : 0;
        stations += i >= 30 && first[i] >= 0 ? 1 : 0;
    }
    check(shown > 5 && shown < 40, "some of the pile shown, the rest left out (" + std::to_string(shown) + " shown)");
    check(stations < 10, "the stations under the trains go first");
    // The same names again, and after a pan: the same places.
    check(frame(layout, pile) == first, "the same frame again: the same places");
    std::vector<Name> panned = pile;
    for (auto& n : panned) n.places = moved(n.places, 123.5f, -47.25f);
    check(frame(layout, panned) == first, "panned: the same places");

    // A name added under the others: they keep their places.
    std::vector<Name> more = panned;
    more.push_back({.key = 99, .priority = 200, .places = level_places(523.5f, 252.75f, 60.0f, 12.0f)});
    auto with_new = frame(layout, more);
    with_new.pop_back();
    check(with_new == first, "a signal's name added: the others stay");

    // Moved off its own place, a name keeps its new one while that fits and
    // the place before it frees, and goes back to its own once it is clear.
    {
        LabelLayout two;
        const LabelBox own{.x = 100.0f, .y = 100.0f, .half_length = 30.0f, .half_height = 6.0f};
        const LabelBox second{.x = 100.0f, .y = 130.0f, .half_length = 30.0f, .half_height = 6.0f};
        const LabelBox third{.x = 100.0f, .y = 160.0f, .half_length = 30.0f, .half_height = 6.0f};
        const Name b{.key = 2, .priority = 600, .places = {own, second, third}};
        const Name over_own{.key = 1, .priority = 800, .places = {{.x = 105.0f, .y = 100.0f, .half_length = 30.0f, .half_height = 6.0f}}};
        const Name over_second{.key = 3, .priority = 800, .places = {{.x = 100.0f, .y = 131.0f, .half_length = 30.0f, .half_height = 6.0f}}};
        const auto f1 = frame(two, {over_own, over_second, b});
        check(f1[2] == 2, "its own and the next taken: the third place");
        const auto f2 = frame(two, {over_own, b});
        check(f2[1] == 2, "the next freed, its own still taken: it stays (no jump)");
        const auto f3 = frame(two, {b});
        check(f3[0] == 0, "its own free: back to it");
        // Its own just free (1 px): it stays where it is till it is clear.
        const Name near_own{.key = 1, .priority = 800, .places = {{.x = 100.0f, .y = 100.0f - 15.0f, .half_length = 30.0f, .half_height = 6.0f}}};
        frame(two, {over_own, b});
        const auto f4 = frame(two, {over_own, b});
        check(f4[1] == 1, "moved again by the next free place");
        const auto f5 = frame(two, {near_own, b});
        check(f5[1] == 1, "its own free by 1 px only: it stays off it");
    }

    // A newcomer of the same priority does not take a shown name's place.
    {
        LabelLayout two;
        const auto here = level_places(200.0f, 200.0f, 80.0f, 14.0f);
        const auto f1 = frame(two, {{.key = 50, .priority = 800, .places = here}});
        const auto f2 = frame(two, {{.key = 10, .priority = 800, .places = here}, {.key = 50, .priority = 800, .places = here}});
        check(f1[0] == 0 && f2[1] == 0 && f2[0] > 0, "a train shown keeps its place before a newcomer with a smaller key");
    }

    // 100 trains and 600 stations over a big screen: apart, and quick.
    {
        std::mt19937 random(2026);
        std::uniform_real_distribution<float> x(0.0f, 1920.0f), y(0.0f, 1080.0f), w(60.0f, 200.0f);
        std::vector<Name> many;
        for (std::uint64_t k = 0; k < 100; ++k) many.push_back({.key = k, .priority = 800, .places = level_places(x(random), y(random), w(random), 14.0f)});
        for (std::uint64_t k = 100; k < 700; ++k) many.push_back({.key = k, .priority = 600, .places = level_places(x(random), y(random), w(random), 18.0f)});
        LabelLayout big;
        auto result = frame(big, many);
        check(apart(big, result), "700 names over the screen come out apart");
        const auto start = std::chrono::steady_clock::now();
        constexpr int frames = 50;
        for (int f = 0; f < frames; ++f) {
            // The trains move a little each frame.
            for (std::size_t i = 0; i < 100; ++i) many[i].places = moved(many[i].places, 0.5f, 0.0f);
            result = frame(big, many);
        }
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / frames;
        int put = 0;
        for (const auto c : result) put += c >= 0 ? 1 : 0;
        std::cout << "700 names: " << put << " shown, " << ms << " ms a frame\n";
        check(apart(big, result), "700 names moving: still apart");
        check(ms < 8.0, "700 names in under 8 ms a frame");
    }

    // The track map: 20 one-car trains within 40 m of each other on a
    // straight track, the 7th picked, and two names of the owner's.
    {
        ImGui::CreateContext();
        auto& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        unsigned char* pixels = nullptr;
        int width = 0, height = 0;
        io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
        auto network = openrts::simulation::straight_test_track(1000.0);
        TrackMap map(*network, openrts::formats::RoutePosition{});
        const auto middle = network->point(1, 500.0);
        check(middle.has_value(), "the test track");
        if (middle) {
            map.centre_on(*middle, 0.5);
            for (std::uint64_t id = 1; id <= 20; ++id) {
                const auto front = network->point(1, 480.0 + static_cast<double>(id) * 2.0), rear = network->point(1, 470.0 + static_cast<double>(id) * 2.0);
                map.trains.push_back({.id = id, .label = "№" + std::to_string(2000 + id) + " Иванов 40 km/h", .colour = IM_COL32(0, 0, 200, 255),
                                      .cars = {{*front, *rear}}});
            }
            map.selected_train = 7;
            map.labels.push_back({.at = *middle, .text = "моя зона радиосвязи", .colour = IM_COL32(20, 150, 60, 255)});
            map.labels.push_back({.at = *middle, .text = "ДСП Лозовая", .colour = IM_COL32(90, 90, 100, 255)});
            map_frame(map);
            const auto& drawn = map.label_layout();
            const auto on_map = chosen_of(drawn);
            check(drawn.size() == 22, "the map's names: 20 trains and 2 of the owner's (" + std::to_string(drawn.size()) + ")");
            check(apart(drawn, on_map), "the map's names on one spot come out apart");
            check(on_map.size() == 22 && on_map[6] == 0, "the picked train's name at its own place");
            int named = 0;
            for (const auto c : on_map) named += c >= 0 ? 1 : 0;
            check(named > 3 && named < 22, "some of the piled names left out (" + std::to_string(named) + " shown)");
            map_frame(map);
            check(chosen_of(map.label_layout()) == on_map, "the next frame: the same places");
            map.centre(map.centre_x() + 37.0 / map.scale(), map.centre_z() - 11.0 / map.scale());
            map_frame(map);
            check(chosen_of(map.label_layout()) == on_map, "panned 37 px and 11 px: the same places");

            // A way of 400 km (40 000 points): what is drawn after it (the
            // overlay) has its own vertices, and a way off the window none.
            io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;
            openrts::trackmap::MapLine way{.colour = IM_COL32(0, 120, 255, 220), .width = 7.0f, .over = true};
            for (int k = 0; k < 40000; ++k) way.points.push_back(*network->point(1, 400.0 + static_cast<double>(k % 20) * 10.0));
            map.trains.clear();
            map.labels.clear();
            map.lines.push_back(way);
            bool own = false;
            int vertices = 0;
            map.overlay = [&](ImDrawList* draw) {
                vertices = draw->VtxBuffer.Size;
                draw->AddRectFilled(ImVec2(10.0f, 10.0f), ImVec2(20.0f, 20.0f), IM_COL32(220, 30, 30, 255));
                own = draw->CmdBuffer.back().VtxOffset + draw->IdxBuffer.back() + 1 == static_cast<unsigned>(draw->VtxBuffer.Size);
            };
            map_frame(map);
            check(vertices > 80000 && own, "a mark drawn after a way of 40 000 points is drawn where it is (" + std::to_string(vertices) + " vertices)");
            const int with_way = vertices;
            map.centre(map.centre_x() + 100000.0, map.centre_z());
            map_frame(map);
            check(vertices < with_way - 79000 && own, "the way off the window: not drawn");
        }
        ImGui::DestroyContext();
    }

    if (failures == 0) std::cout << "trackmap labels: all checks passed\n";
    return failures == 0 ? 0 : 1;
}

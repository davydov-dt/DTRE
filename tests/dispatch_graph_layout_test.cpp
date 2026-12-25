// The ГИД's rows and the line's mini-diagram beside it (dispatch/graph.hpp),
// laid out in ImGui frames with no window shown (the frame is built, not
// drawn): a line of many stations at «Высота: все станции по окну» keeps
// its rows apart and scrolls, the wheel scrolls it there too; the
// mini-diagram's plates stand on the graph's rows at every height and
// scroll with them, never over one another, its block sections are drawn
// only in the room between two plates, the trains' badges never lie on
// each other or on a plate; a line of four stations still has them all.

#include <openrts/dispatch/graph.hpp>
#include <openrts/ui/text.hpp>

#include <imgui.h>
#include <imgui_internal.h>

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace {

using namespace openrts::dispatch;

int failures = 0;

void check(const bool ok, const std::string& what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
        ++failures;
    }
}

bool overlap(const ImRect& a, const ImRect& b) {
    return a.Min.x < b.Max.x && b.Min.x < a.Max.x && a.Min.y < b.Max.y && b.Min.y < a.Max.y;
}

// A line like Uspensk's: 27 stations, some of them close (a junction's two yards).
GraphView long_line() {
    GraphView view;
    const double kms[] = {0.0, 3.1, 4.0, 6.2, 7.0, 11.5, 15.8, 21.0, 26.3, 31.0, 34.2, 34.9, 35.6, 41.0,
                          47.5, 52.1, 57.0, 57.8, 63.3, 69.0, 74.4, 78.1, 83.0, 88.6, 93.0, 99.5, 104.0};
    for (std::size_t i = 0; i < std::size(kms); ++i) {
        GraphStation s;
        s.name = i == 0 ? "ППЖТ Леспромхоз (УЖД) с очень длинным названием" : "Станция " + std::to_string(i + 1);
        s.km = kms[i];
        s.control = "никто";
        s.tracks = {"I", "II", "3"};
        view.stations.push_back(std::move(s));
    }
    view.begin = 7 * 60.0 + 8.0;
    view.end = 8 * 60.0 + 8.0;
    view.now = 7 * 60.0 + 53.0;
    return view;
}

GraphMini mini_of(const GraphView& view) {
    GraphMini mini;
    mini.stations = view.stations;
    for (std::size_t i = 0; i + 1 < view.stations.size(); ++i) mini.blocks.push_back(static_cast<int>(2 + i % 5));
    return mini;
}

void add_trains(GraphMini& mini) {
    const auto on_stretch = [&](const char* number, const int stretch, const char* track, const int block) {
        GraphMiniTrain t;
        t.number = number;
        t.stretch = stretch;
        t.track = track;
        t.block = block;
        t.delay = "+5";
        mini.trains.push_back(t);
    };
    const auto at_station = [&](const char* number, const std::string& station, const char* track) {
        GraphMiniTrain t;
        t.number = number;
        t.station = station;
        t.track = track;
        mini.trains.push_back(t);
    };
    // Close together: two stretches side by side, a station between them, two trains on one track.
    on_stretch("2406", 0, "II", 0);
    on_stretch("2408", 0, "II", 1);
    on_stretch("2403", 0, "I", 1);
    at_station("6812", mini.stations[1].name, "4П");
    on_stretch("2410", 1, "II", 0);
    at_station("2405", mini.stations[2].name, "3П");
    on_stretch("6811", 10, "I", 0);
    on_stretch("6813", 11, "I", 0);
    at_station("6815", mini.stations[11].name, "IП");
}

struct Frame {
    ImVec2 graph_origin;
    ImVec2 graph_size;
    ImVec2 mini_origin;
    ImVec2 mini_size;
    GraphMiniLayout layout;
};

// One frame: the graph in a window `width` × `height` and the mini-diagram beside it, as the ГИД's window has them.
Frame frame(GraphView& view, GraphMini& mini, const float width, const float height) {
    Frame f;
    ImGui::NewFrame();
    ImGui::SetNextWindowPos({0.0f, 0.0f});
    ImGui::SetNextWindowSize({width, height});
    ImGui::Begin("graph", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    Context context;
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float mini_w = 330.0f;
    f.graph_origin = ImGui::GetCursorScreenPos();
    f.graph_size = {avail.x - mini_w - ImGui::GetStyle().ItemSpacing.x, avail.y};
    draw_graph(view, context, f.graph_size);
    ImGui::SameLine();
    f.mini_origin = ImGui::GetCursorScreenPos();
    f.mini_size = {mini_w, avail.y};
    draw_graph_mini(mini, context, f.mini_size, &view);
    f.layout = graph_mini_layout(mini, context, f.mini_origin, f.mini_size, &view.rows);
    ImGui::End();
    ImGui::Render();
    return f;
}

// The rows of the graph: one a station, never nearer than the least gap.
void check_rows(const GraphView& view, const std::string& what) {
    const GraphRows& rows = view.rows;
    check(rows.first.size() == view.stations.size() && rows.last.size() == view.stations.size(), what + ": a row for each station");
    for (std::size_t i = 0; i + 1 < rows.first.size() && i + 1 < rows.last.size(); ++i)
        check(rows.first[i + 1] - rows.last[i] >= graph_station_gap - 0.01f,
              what + ": stations " + std::to_string(i + 1) + " and " + std::to_string(i + 2) + " are " + std::to_string(rows.first[i + 1] - rows.last[i]) + " px apart");
    check(rows.bottom > rows.top && std::abs(rows.shown - (rows.bottom - rows.top)) < 0.5f, what + ": the rows' part of the window");
}

// The mini-diagram on the graph's rows: each plate on its station's line, none over another, the
// block sections between them, the badges clear of each other and of the plates.
void check_mini(const GraphView& view, const GraphMini& mini, const GraphMiniLayout& lay, const std::string& what) {
    const GraphRows& rows = view.rows;
    check(lay.plates.size() == mini.stations.size(), what + ": a plate for each station");
    check(std::abs(lay.top - rows.top) < 0.5f && std::abs(lay.bottom - rows.bottom) < 0.5f, what + ": the mini-diagram's rows are the graph's");
    for (std::size_t i = 0; i < lay.plates.size() && i < rows.first.size(); ++i) {
        const float line = (rows.first[i] + rows.last[i]) / 2;
        check(std::abs(lay.plates[i].GetCenter().y - line) <= 0.5f,
              what + ": plate " + std::to_string(i + 1) + " at " + std::to_string(lay.plates[i].GetCenter().y) + ", its line at " + std::to_string(line));
        check(lay.plates[i].Min.y <= rows.first[i] && lay.plates[i].Max.y >= rows.last[i], what + ": plate " + std::to_string(i + 1) + " over its tracks");
        if (i + 1 < lay.plates.size()) check(lay.plates[i].Max.y <= lay.plates[i + 1].Min.y, what + ": plates " + std::to_string(i + 1) + " and " + std::to_string(i + 2) + " apart");
    }
    check(lay.stretches.size() + 1 == lay.plates.size(), what + ": a stretch between each two plates");
    for (std::size_t i = 0; i < lay.stretches.size() && i + 1 < lay.plates.size(); ++i) {
        const auto& s = lay.stretches[i];
        if (s.shown == GraphMiniLayout::Blocks::none) continue;
        check(s.top >= lay.plates[i].Max.y && s.bottom <= lay.plates[i + 1].Min.y && s.bottom > s.top,
              what + ": stretch " + std::to_string(i + 1) + "'s sections lie between its plates");
        if (s.shown == GraphMiniLayout::Blocks::all)
            check((s.bottom - s.top - 8.0f) / static_cast<float>(s.blocks) >= 10.0f, what + ": stretch " + std::to_string(i + 1) + "'s sections drawn in full have room");
    }
    std::vector<std::size_t> drawn;
    for (std::size_t k = 0; k < lay.badges.size(); ++k)
        if (lay.badges[k].GetWidth() > 0.0f) drawn.push_back(k);
    check(drawn.size() == mini.trains.size(), what + ": every train has its badge");
    for (std::size_t a = 0; a < drawn.size(); ++a) {
        const ImRect& r = lay.badges[drawn[a]];
        for (std::size_t b = a + 1; b < drawn.size(); ++b)
            check(!overlap(r, lay.badges[drawn[b]]), what + ": badges of " + mini.trains[drawn[a]].number + " and " + mini.trains[drawn[b]].number + " apart");
        for (std::size_t p = 0; p < lay.plates.size(); ++p)
            check(!overlap(r, lay.plates[p]), what + ": the badge of " + mini.trains[drawn[a]].number + " off plate " + std::to_string(p + 1));
    }
}

} // namespace

int main() {
    openrts::ui::set_ui_language(openrts::ui::UiLanguage::russian);
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = {1600.0f, 900.0f};
    io.DeltaTime = 1.0f / 60.0f;
    unsigned char* pixels = nullptr;
    int w = 0;
    int h = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);

    // 27 stations, «все станции по окну», in a window of a laptop's height: they do not all fit at
    // the least gap, so the graph scrolls (and says so) rather than squeezing them.
    {
        GraphView view = long_line();
        GraphMini mini = mini_of(view);
        add_trains(mini);
        const Frame f = frame(view, mini, 1500.0f, 420.0f);
        check_rows(view, "27 stations by the window");
        check(view.rows.scrolls(), "27 stations in 420 px: the section scrolls rather than squeezes");
        check(view.rows.seen > 0 && view.rows.seen < 27, "27 stations in 420 px: some seen, not all (" + std::to_string(view.rows.seen) + ")");
        check_mini(view, mini, f.layout, "27 stations by the window");
        bool simpler = false;
        for (const auto& s : f.layout.stretches) simpler = simpler || s.shown != GraphMiniLayout::Blocks::all;
        check(simpler, "27 stations by the window: the tight stretches are drawn simpler");

        // The wheel over the graph scrolls it at «по окну» too (the rows need more than the window).
        const ImVec2 over{f.graph_origin.x + f.graph_size.x / 2, f.graph_origin.y + f.graph_size.y / 2};
        io.AddMousePosEvent(over.x, over.y);
        frame(view, mini, 1500.0f, 420.0f);
        io.AddMouseWheelEvent(0.0f, -1.0f);
        frame(view, mini, 1500.0f, 420.0f);
        check(view.scroll > 0.0, "the wheel scrolls the graph at «по окну»");
        // ... and over the mini-diagram: the graph's rows, the plates with them.
        const double before = view.scroll;
        const ImVec2 beside{f.mini_origin.x + f.mini_size.x / 2, f.mini_origin.y + f.mini_size.y / 2};
        io.AddMousePosEvent(beside.x, beside.y);
        frame(view, mini, 1500.0f, 420.0f);
        io.AddMouseWheelEvent(0.0f, -1.0f);
        frame(view, mini, 1500.0f, 420.0f);
        check(view.scroll > before, "the wheel over the mini-diagram scrolls the graph");
        const Frame g = frame(view, mini, 1500.0f, 420.0f);
        check_mini(view, mini, g.layout, "27 stations by the window, scrolled");
        io.AddMousePosEvent(-1.0f, -1.0f);
    }

    // The same at ×6, scrolled to the middle, with two stations opened into their tracks: the
    // plates follow the scale and the scroll, the stretches have room for all their sections.
    {
        GraphView view = long_line();
        view.height_scale = 6.0;
        view.scroll = 0.5;
        view.stations[5].opened = true;
        view.stations[6].opened = true;
        GraphMini mini = mini_of(view);
        add_trains(mini);
        const Frame f = frame(view, mini, 1500.0f, 560.0f);
        check_rows(view, "27 stations at ×6");
        check(view.rows.scrolls() && view.rows.offset > 0.0f, "×6: scrolled to the middle");
        check_mini(view, mini, f.layout, "27 stations at ×6");
        // Two stations 120 px apart or more leave room for six sections in full.
        int full = 0;
        for (std::size_t i = 0; i < f.layout.stretches.size(); ++i) {
            const bool all = f.layout.stretches[i].shown == GraphMiniLayout::Blocks::all;
            full += all ? 1 : 0;
            if (view.rows.first[i + 1] - view.rows.last[i] >= 120.0f) check(all, "×6: stretch " + std::to_string(i + 1) + " has room for its sections in full");
        }
        check(full >= 15, "×6: most stretches have all their sections (" + std::to_string(full) + " of 26)");
    }

    // Four stations (the plan's sheet 25): all of them in the window, every stretch in full.
    {
        GraphView view;
        const std::pair<const char*, double> stations[] = {{"Сосновка", 0.0}, {"Берёзово", 7.4}, {"Липовая", 16.5}, {"Кедровая", 24.8}};
        for (const auto& [name, km] : stations) {
            GraphStation s;
            s.name = name;
            s.km = km;
            view.stations.push_back(s);
        }
        GraphMini mini;
        mini.stations = view.stations;
        mini.blocks = {4, 5, 4};
        GraphMiniTrain t;
        t.number = "6814";
        t.stretch = 0;
        t.track = "II";
        t.block = 2;
        mini.trains.push_back(t);
        t.number = "2403";
        t.track = "I";
        t.block = 3;
        mini.trains.push_back(t);
        const Frame f = frame(view, mini, 1500.0f, 560.0f);
        check_rows(view, "4 stations");
        check(!view.rows.scrolls() && view.rows.seen == 4, "4 stations: all in the window, nothing to scroll");
        check_mini(view, mini, f.layout, "4 stations");
        for (const auto& s : f.layout.stretches) check(s.shown == GraphMiniLayout::Blocks::all, "4 stations: every stretch's sections in full");
        // On its own (a scene's block, no graph beside it): still no plate over another.
        GraphMini alone = mini;
        ImGui::NewFrame();
        Context context;
        const GraphMiniLayout lay = graph_mini_layout(alone, context, {0.0f, 0.0f}, {330.0f, 400.0f}, nullptr);
        ImGui::EndFrame();
        check(lay.plates.size() == 4, "on its own: four plates");
        for (std::size_t i = 0; i + 1 < lay.plates.size(); ++i) check(lay.plates[i].Max.y <= lay.plates[i + 1].Min.y, "on its own: plates apart");
    }

    ImGui::DestroyContext();
    if (failures) {
        std::fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    std::puts("dispatch graph layout: ok");
    return 0;
}

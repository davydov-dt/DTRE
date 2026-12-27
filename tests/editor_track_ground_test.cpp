// The ground brought to the track (docs/editor.md 3.3, "The ground to the
// track"; editor/track_ground.hpp, editor/src/track_ground_tools.hpp) and a
// drawn track's profile along the ground (track/ground_profile.hpp): the
// profile no steeper than asked, as deep in a hill as high over a valley,
// the ends' heights and grades kept, no ground bridged; the ground: an
// embankment and a cutting by their widths and slopes, never over the
// track's base nor hanging under it on a curve and a grade, brought twice
// the same, two tracks' beds side by side, a track beside neither buried nor
// undercut, a platform not buried, a valley left for a bridge, one track
// over another; the tools in a project: one step of the undo with the
// objects on the ground moved and the track's own kept, a stretch of a
// track, a train path's way, the MCP tools.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <imgui.h>

#include <openrts/assets/route_content.hpp>
#include <openrts/assets/terrain_tile.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/editor/host.hpp>
#include <openrts/editor/terrain_edit.hpp>
#include <openrts/editor/track_ground.hpp>
#include <openrts/editor/world.hpp>
#include <openrts/formats/track_sections.hpp>
#include <openrts/mcp/endpoint.hpp>
#include <openrts/project/build.hpp>
#include <openrts/project/project.hpp>
#include <openrts/scene/components.hpp>
#include <openrts/track/components.hpp>
#include <openrts/track/drawing.hpp>
#include <openrts/track/ground_profile.hpp>
#include <openrts/track/train_paths.hpp>
#include <openrts/ui/text.hpp>

#include <glm/geometric.hpp>

#include "terrain_tools.hpp"
#include "track_ground_tools.hpp"
#include "track_object_tools.hpp"
#include "track_tools.hpp"

using namespace openrts;
using namespace openrts::editor;
namespace fs = std::filesystem;

namespace {

int failures = 0;

void check(const bool condition, const std::string& message) {
    if (condition) return;
    ++failures;
    std::cerr << "FAIL: " << message << "\n";
}

bool near(const double a, const double b, const double tolerance = 0.011) { return std::abs(a - b) <= tolerance; }

void write(const fs::path& file, const std::string& bytes) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << bytes;
}

constexpr double pi = 3.14159265358979323846;

// GLOBAL's tsection.dat: a straight of 25 m.
constexpr const char* sections_text =
    "SIMISA@@@@@@@@@@JINX0T0t______\r\n\r\nTrackSections ( 1\r\n"
    "\tTrackSection ( 1 SectionSize ( 1.5 25 ) )\r\n)\r\n"
    "TrackShapes ( 1\r\n"
    "\tTrackShape ( 1 FileName ( A1t25mStrt.s ) NumPaths ( 1 ) SectionIdx ( 1 0 0 0 0 1 ) )\r\n)\r\n";

std::string call_tool(mcp::Endpoint& endpoint, const std::string& name, const std::string& arguments, bool* error = nullptr) {
    mcp::HttpRequest request{.method = "POST", .target = "/mcp",
                             .body = R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":")" + name + R"(","arguments":)" + arguments + "}}"};
    request.headers.emplace_back("Content-Type", "application/json");
    request.headers.emplace_back("Authorization", "Bearer t");
    const auto response = endpoint.handle(request);
    const auto parsed = core::json5::parse(response.body);
    if (!parsed.ok()) return {};
    const auto* result = parsed.value->find("result");
    if (error) *error = result && result->find("isError") && result->find("isError")->boolean;
    const auto* content = result ? result->find("content") : nullptr;
    if (!content || !content->is_array() || content->items.empty()) return {};
    const auto* text = content->items[0].find("text");
    return text && text->is_string() ? text->string : std::string();
}

double number_in(const std::string& answer, const char* name) {
    const auto parsed = core::json5::parse(answer);
    const auto* v = parsed.ok() ? parsed.value->find(name) : nullptr;
    return v && v->is_number() ? v->number : -1e9;
}

bool flag_in(const std::string& answer, const char* name) {
    const auto parsed = core::json5::parse(answer);
    const auto* v = parsed.ok() ? parsed.value->find(name) : nullptr;
    return v && v->is_boolean() && v->boolean;
}

// ---- The profile along the ground ----------------------------------------

// The profile's height at a chainage, its runs straight.
double height_at(const std::vector<track::ProfilePoint>& points, const double s) {
    for (std::size_t i = 0; i + 1 < points.size(); ++i)
        if (s <= points[i + 1].chainage + 1e-9)
            return points[i].height + (points[i + 1].height - points[i].height) * (s - points[i].chainage) / (points[i + 1].chainage - points[i].chainage);
    return points.empty() ? 0.0 : points.back().height;
}

void the_profile() {
    using track::ground_profile;
    const track::GroundProfileSettings settings{.max_grade = 0.010};
    using Height = std::optional<double>;
    {
        const auto p = ground_profile(1000.0, [](double) { return Height(50.0); }, {.height = 50.0}, {.height = 50.0}, settings);
        check(p.ok() && p.points.size() == 2 && p.steepest < 1e-9 && p.cut < 1e-9 && p.fill < 1e-9 && !p.over_limit, "flat ground: one level run");
    }
    // Gentle ground: along it.
    {
        const auto hill = [](const double s) { return Height(20.0 + 2.5 * std::sin(s / 1000.0 * pi)); };
        const auto p = ground_profile(1000.0, hill, {.height = 20.0}, {.height = 20.0}, settings);
        check(p.ok() && p.cut < 0.5 && p.fill < 0.5 && p.steepest <= 0.010 + 1e-9 && p.points.size() >= 4,
              "a gentle hill: along it, " + std::to_string(p.cut) + " m in it, " + std::to_string(p.fill) + " m over it");
        // Its vertical curves fit between the bends.
        bool fit = true;
        const auto tangent = [&](const std::size_t k) {
            const auto& a = p.points[k - 1];
            const auto& b = p.points[k];
            const auto& c = p.points[k + 1];
            return b.radius * std::abs((c.height - b.height) / (c.chainage - b.chainage) - (b.height - a.height) / (b.chainage - a.chainage)) * 0.5;
        };
        for (std::size_t k = 1; k + 1 < p.points.size(); ++k) {
            fit = fit && p.points[k].radius > 0.0 && p.points[k].radius <= settings.vertical_radius + 1e-6;
            if (k + 2 < p.points.size()) fit = fit && tangent(k) + tangent(k + 1) <= p.points[k + 1].chainage - p.points[k].chainage + 1e-6;
        }
        check(fit, "its vertical curves between its runs, none over another");
    }
    // A hill and a valley far too steep: the limit kept, as deep in the one as high over the other.
    {
        const auto steep = [](const double s) { return Height(100.0 + 20.0 * std::sin(s / 1000.0 * pi)); };
        const auto p = ground_profile(2000.0, steep, {.height = 100.0}, {.height = 100.0}, settings);
        check(p.ok() && p.steepest <= 0.010 + 1e-9 && !p.over_limit, "no steeper than 10 per mille: " + std::to_string(p.steepest * 1000.0));
        check(p.cut > 5.0 && p.fill > 5.0 && std::abs(p.cut - p.fill) < 0.15 * p.cut + 0.5,
              "a cutting as deep as the embankment is high: " + std::to_string(p.cut) + ", " + std::to_string(p.fill));
        const auto gentler = ground_profile(2000.0, steep, {.height = 100.0}, {.height = 100.0}, {.max_grade = 0.004});
        check(gentler.steepest <= 0.004 + 1e-9 && gentler.cut > p.cut, "a gentler limit: deeper in the hill");
    }
    // A connector's grade kept at the start; the ends' heights kept.
    {
        const auto p = ground_profile(1000.0, [](double) { return Height(0.0); }, {.height = 0.0, .grade = 0.005}, {.height = 2.0}, settings);
        check(p.ok() && near(p.points[1].chainage, 50.0) && near(p.points[1].height, 0.25, 1e-6), "the start's grade over the first 50 m");
        check(near(p.points.back().chainage, 1000.0) && near(p.points.back().height, 2.0, 1e-6) && p.points.front().height == 0.0, "the ends' heights");
    }
    // The ends too far apart for the limit: as gentle as they let, said.
    {
        const auto p = ground_profile(1000.0, [](double) { return Height(0.0); }, {.height = 0.0}, {.height = 30.0}, settings);
        check(p.ok() && p.over_limit && near(p.steepest, 0.030, 1e-6) && p.points.size() == 2, "30 m up in 1000 m: 30 per mille, told");
    }
    // No ground anywhere: no profile; a gap: from one side of it to the other.
    {
        check(!ground_profile(1000.0, [](double) { return Height(); }, {}, {}, settings).ok(), "no ground: no profile along it");
        const auto gap = [](const double s) { return s < 400.0 ? Height(10.0) : s > 600.0 ? Height(12.0) : Height(); };
        const auto p = ground_profile(1000.0, gap, {.height = 10.0}, {.height = 12.0}, settings);
        const double middle = p.ok() ? 10.0 + height_at(p.points, 500.0) : 0.0;
        check(p.ok() && middle > 10.5 && middle < 11.5 && p.fill < 0.6 && p.cut < 0.6, "a gap in the ground: between its sides, " + std::to_string(middle));
    }
    // Drawn: its heights between the ends, over a hump the straight line would run through.
    {
        track::DrawSettings draw{.radius = 300.0};
        draw.ground = [](const double, const double z) { return Height(100.0 + 0.004 * z + 6.0 * std::exp(-((z - 500.0) / 150.0) * ((z - 500.0) / 150.0))); };
        const std::vector<glm::dvec3> places{{0.0, 100.0, 0.0}, {0.0, 104.0, 1000.0}};
        const auto drawn = track::draw_alignment(std::nullopt, places, std::nullopt, draw);
        check(drawn.ok() && drawn.along_ground && drawn.along_ground->steepest <= 0.010 + 1e-9 && near(drawn.profile.back().height, 4.0, 1e-6)
                  && drawn.profile.size() > 3 && height_at(drawn.profile, 500.0) > 3.0,
              "a drawn track up over the hump: " + std::to_string(drawn.profile.empty() ? 0.0 : height_at(drawn.profile, 500.0)));
        draw.ground = {};
        const auto straight = track::draw_alignment(std::nullopt, places, std::nullopt, draw);
        check(straight.ok() && !straight.along_ground && near(height_at(straight.profile, 500.0), 2.0, 1e-6), "not asked: straight between the ends");
    }
}

// ---- The ground ------------------------------------------------------------

// A route's ground by a function, what was brought to a track over it.
struct Ground {
    std::function<std::optional<double>(double x, double z)> given;
    std::map<std::pair<std::int64_t, std::int64_t>, double> made;
    [[nodiscard]] SampleReader reader() const {
        return [this](const std::int64_t c, const std::int64_t r) -> std::optional<double> {
            if (const auto it = made.find({c, r}); it != made.end()) return it->second;
            return given(static_cast<double>(c) * 2.0, static_cast<double>(r) * 2.0);
        };
    }
    [[nodiscard]] double at(const double x, const double z) const { return grid_height(reader(), {x, z}).value_or(-1e9); }
    void put(const TrackGround& ground) {
        for (const auto& s : ground.samples) made[{s.column, s.row}] = s.height;
    }
};

Ground level(const double height = 100.0) {
    return {.given = [height](double, double) { return std::optional(height); }};
}

TrackGroundLine along_z(const double x, const double y, const double from, const double to, const bool worked = true) {
    TrackGroundLine line{.worked = worked};
    for (double z = from; z < to; z += 4.0) line.points.emplace_back(x, y, z);
    line.points.emplace_back(x, y, to);
    return line;
}

void the_ground() {
    const TrackGroundSettings settings; // 7.5 m, 1 to 1.5, 0.05 m under
    // An embankment 3 m high.
    {
        auto ground = level();
        const std::vector lines{along_z(0.0, 103.0, 0.0, 200.0)};
        const auto made = ground_to_track(lines, {}, settings, ground.reader());
        ground.put(made);
        check(near(ground.at(0.0, 100.0), 102.95) && near(ground.at(2.0, 100.0), 102.95) && near(ground.at(-2.0, 57.0), 102.95), "the bed 0.05 m under the track's base");
        check(near(ground.at(8.0, 100.0), 102.95 - 4.25 / 1.5) && near(ground.at(-6.0, 100.0), 102.95 - 2.25 / 1.5), "its slopes 1 to 1.5 from 3.75 m off");
        check(ground.at(10.0, 100.0) == 100.0 && ground.at(0.0, 212.0) == 100.0, "the ground past them as it was");
        check(made.fill > 0.0 && made.cut == 0.0 && near(made.highest, 2.95) && made.deepest <= 0.0 && near(made.length, 200.0) && made.left == 0.0, "told: only fill, 2.95 m, 200 m");
        // By hand: (7.5 + 1.5 * 2.95) * 2.95 m2 a metre, the ends' halves of cones.
        const double by_hand = (7.5 + 1.5 * 2.95) * 2.95 * 200.0;
        check(made.fill > by_hand * 0.95 && made.fill < by_hand * 1.2, "its volume: " + std::to_string(made.fill) + ", by hand " + std::to_string(by_hand) + " and its ends");
        check(made.sections.size() == 21 && near(made.sections[10].axis.z, 100.0) && near(std::abs(made.sections[10].edge[0].x), 3.75)
                  && std::abs(made.sections[10].foot[0].x) > 7.5 && std::abs(made.sections[10].foot[0].x) < 10.5 && near(made.sections[10].fill[1], 2.95),
              "lines each 10 m: the bed's edges, the slopes' feet");
        check(made.sections[10].edge[0].x < 0.0 && made.sections[10].edge[1].x > 0.0, "the left ones west of a track north");
        const auto again = ground_to_track(lines, {}, settings, ground.reader());
        check(again.empty() && again.fill == 0.0 && again.cut == 0.0, "brought again: nothing to change (" + std::to_string(again.samples.size()) + ")");
    }
    // A cutting 3 m deep.
    {
        auto ground = level();
        const std::vector lines{along_z(0.0, 97.0, 0.0, 200.0)};
        const auto made = ground_to_track(lines, {}, settings, ground.reader());
        ground.put(made);
        check(near(ground.at(0.0, 100.0), 96.95) && near(ground.at(8.0, 100.0), 96.95 + 4.25 / 1.5) && ground.at(10.0, 100.0) == 100.0, "a cutting with its slopes");
        check(made.cut > 0.0 && made.fill == 0.0 && near(made.deepest, 3.05), "told: only cut, 3.05 m");
        // A wider bed, gentler slopes.
        auto wide = level();
        wide.put(ground_to_track(lines, {}, {.width = 12.0, .slope = 3.0}, wide.reader()));
        check(near(wide.at(6.0, 100.0), 96.95) && near(wide.at(12.0, 100.0), 98.95), "a bed 12 m wide, slopes 1 to 3");
    }
    // On a curve, a grade and uneven ground: nowhere over the track's base, nowhere hanging under it.
    {
        Ground ground{.given = [](const double x, const double z) { return std::optional(100.0 + 0.03 * x + 3.0 * std::sin(z / 35.0) + 1.5 * std::cos(x / 23.0)); }};
        TrackGroundLine line;
        for (double s = 0.0; s <= 600.0; s += 4.0)
            line.points.emplace_back(300.0 - 300.0 * std::cos(s / 300.0), 100.0 + 0.012 * s, 300.0 * std::sin(s / 300.0));
        const std::vector lines{line};
        ground.put(ground_to_track(lines, {}, settings, ground.reader()));
        double least = 1e9, most = -1e9;
        for (double s = 2.0; s <= 598.0; s += 0.7)
            for (const double off : {-1.3, -0.76, 0.0, 0.76, 1.3}) {
                const double r = 300.0 - off;
                const double under = 100.0 + 0.012 * s - ground.at(300.0 - r * std::cos(s / 300.0), r * std::sin(s / 300.0));
                least = (std::min)(least, under);
                most = (std::max)(most, under);
            }
        check(least >= 0.0 && most <= 0.12, "under the sleepers on a curve: from " + std::to_string(least) + " to " + std::to_string(most) + " m under the base");
    }
    // Two tracks 5.3 m apart: one bed; at heights of their own: each its own.
    {
        auto ground = level();
        ground.put(ground_to_track(std::vector{along_z(0.0, 103.0, 0.0, 200.0), along_z(5.3, 103.0, 0.0, 200.0)}, {}, settings, ground.reader()));
        check(near(ground.at(2.65, 100.0), 102.95) && near(ground.at(5.3, 100.0), 102.95) && near(ground.at(8.0, 100.0), 102.95), "two tracks: one bed");
        auto uneven = level();
        const std::vector both{along_z(0.0, 103.0, 0.0, 200.0), along_z(5.3, 103.4, 0.0, 200.0)};
        uneven.put(ground_to_track(both, {}, settings, uneven.reader()));
        check(near(uneven.at(0.0, 100.0), 102.95, 0.03) && near(uneven.at(5.3, 100.0), 103.35, 0.03),
              "0.4 m apart in height: " + std::to_string(uneven.at(0.0, 100.0)) + ", " + std::to_string(uneven.at(5.3, 100.0)));
        check(uneven.at(1.3, 100.0) <= 103.0 && uneven.at(4.0, 100.0) <= 103.4 + 0.001, "neither through its rails");
    }
    // A track beside, not asked for: not buried, not undercut.
    {
        auto ground = level();
        ground.put(ground_to_track(std::vector{along_z(0.0, 103.0, 0.0, 200.0), along_z(8.0, 100.05, 0.0, 200.0, false)}, {}, settings, ground.reader()));
        check(near(ground.at(0.0, 100.0), 102.95) && ground.at(8.0, 100.0) <= 100.0 + 1e-9 && ground.at(6.5, 100.0) <= 100.0 + 1e-9, "beside an embankment: not buried");
        auto cut = level();
        cut.put(ground_to_track(std::vector{along_z(0.0, 97.0, 0.0, 200.0), along_z(8.0, 100.05, 0.0, 200.0, false)}, {}, settings, cut.reader()));
        check(near(cut.at(0.0, 100.0), 96.95) && cut.at(8.0, 100.0) >= 100.0 - 1e-9, "beside a cutting: not undercut: " + std::to_string(cut.at(0.0, 100.0)) + ", " + std::to_string(cut.at(8.0, 100.0)));
    }
    // A platform beside the track (its box): the bed goes under it, never through its top.
    {
        const std::vector platform{TrackGroundBox{.centre = {4.5, 100.0}, .along = {0.0, 1.0}, .half_length = 50.0, .half_width = 1.75, .top = 104.1}};
        auto ground = level();
        const auto made = ground_to_track(std::vector{along_z(0.0, 103.0, 0.0, 300.0)}, platform, settings, ground.reader());
        ground.put(made);
        check(near(ground.at(4.0, 100.0), 102.95) && near(ground.at(6.0, 100.0), 102.95) && near(ground.at(8.0, 100.0), 102.95 - 1.75 / 1.5), "an embankment goes on under a platform");
        check(near(ground.at(6.0, 200.0), 102.95 - 2.25 / 1.5), "past it as elsewhere");
        const std::vector low{TrackGroundBox{.centre = {4.5, 100.0}, .along = {0.0, 1.0}, .half_length = 50.0, .half_width = 1.75, .top = 98.1}};
        auto cut = level();
        cut.put(ground_to_track(std::vector{along_z(0.0, 97.0, 0.0, 300.0)}, low, settings, cut.reader()));
        check(near(cut.at(0.0, 100.0), 96.95) && cut.at(4.0, 100.0) <= 97.9 + 1e-9 && cut.at(6.0, 100.0) <= 97.9 + 1e-9, "a cutting: the ground 0.2 m under its top");
    }
    // A valley 20 m deep: left for a bridge.
    {
        Ground ground{.given = [](double, const double z) { return std::optional(std::abs(z - 100.0) < 41.0 ? 80.0 : 100.0); }};
        const auto made = ground_to_track(std::vector{along_z(0.0, 100.5, 0.0, 200.0)}, {}, settings, ground.reader());
        ground.put(made);
        check(made.left > 70.0 && made.left < 90.0 && made.length > 105.0 && ground.at(0.0, 100.0) == 80.0, "left for a bridge: " + std::to_string(made.left) + " m");
        check(near(ground.at(0.0, 20.0), 100.45) && made.highest < 12.0, "the ground at it before the bridge");
        bool kept = true;
        for (double z = 64.0; z <= 136.0; z += 2.0) kept = kept && ground.at(0.0, z) == 80.0;
        check(kept, "nothing in the valley under the bridge");
        check(ground_to_track(std::vector{along_z(0.0, 100.5, 0.0, 200.0)}, {}, settings, ground.reader()).empty(), "brought twice: nothing more");
    }
    // A hill higher and higher: a cutting to its end 12 m deep, a tunnel on;
    // brought again the tunnel's mouth stays where it is.
    {
        Ground ground{.given = [](double, const double z) { return std::optional(100.0 + 0.12 * z); }};
        const std::vector lines{along_z(0.6, 100.0, 0.0, 200.0)};
        const auto made = ground_to_track(lines, {}, settings, ground.reader());
        ground.put(made);
        check(made.left > 95.0 && made.left < 110.0, "a tunnel: " + std::to_string(made.left) + " m");
        const auto again = ground_to_track(lines, {}, settings, ground.reader());
        check(again.empty() && near(again.left, made.left, 0.01), "again: " + std::to_string(again.left) + " m, " + std::to_string(again.samples.size()) + " samples");
        check(near(ground.at(0.6, 110.0), 113.2) && near(ground.at(0.6, 80.0), 99.95), "the ground past the mouth as it was");
    }
    // One track over another: the lower one's ground, no embankment over it.
    {
        auto ground = level();
        TrackGroundLine over;
        for (double x = -100.0; x <= 100.0; x += 4.0) over.points.emplace_back(x, 107.0, 100.0);
        ground.put(ground_to_track(std::vector{along_z(0.0, 100.05, 0.0, 200.0), over}, {}, settings, ground.reader()));
        check(near(ground.at(0.0, 100.0), 100.0) && near(ground.at(0.0, 106.0), 100.0) && near(ground.at(30.0, 100.0), 106.95), "one track over another: the lower one is free");
        // The one above not asked for: on a bridge over the cutting's whole width.
        auto cut = level();
        for (auto& p : over.points) p.y = 100.05;
        over.worked = false;
        cut.put(ground_to_track(std::vector{along_z(0.0, 94.0, 0.0, 200.0), over}, {}, settings, cut.reader()));
        check(near(cut.at(0.0, 100.0), 93.95) && near(cut.at(10.0, 100.0), 93.95 + 6.25 / 1.5) && cut.at(40.0, 100.0) == 100.0,
              "a bridge over a cutting: " + std::to_string(cut.at(10.0, 100.0)));
    }
    // No ground past z 100.
    {
        Ground ground{.given = [](double, const double z) { return z > 100.0 ? std::nullopt : std::optional(100.0); }};
        const auto made = ground_to_track(std::vector{along_z(0.0, 101.0, 0.0, 200.0)}, {}, settings, ground.reader());
        check(near(made.no_ground, 100.0, 5.0) && near(made.length, 100.0, 5.0) && !made.empty(), "no ground under half of it: " + std::to_string(made.no_ground));
    }
    // How far from the lines.
    {
        const std::vector lines{along_z(0.0, 103.0, 0.0, 200.0), along_z(50.0, 90.0, 0.0, 200.0, false)};
        const TrackGroundReach reach(lines, 20.0);
        check(near(reach.nearest({7.0, 100.0}).distance, 7.0) && near(reach.nearest({7.0, 100.0}).height, 103.0), "7 m from the track");
        check(near(reach.nearest({0.0, 215.0}).distance, 15.0) && !(reach.nearest({21.0, 100.0}).distance < 1e9) && !(reach.nearest({50.0, 100.0}).distance < 1e9),
              "past its end; none past the reach; the tracks beside not asked");
        check(!reach.area().empty && near(reach.area().low.x, -20.0) && near(reach.area().high.y, 220.0), "its box");
        check(near(box_distance({.centre = {0.0, 0.0}, .along = {0.0, 1.0}, .half_length = 10.0, .half_width = 2.0}, {5.0, 14.0}), 5.0), "3 m off a box's side and 4 m past its end: 5 m");
    }
}

// ---- The tools in a project -------------------------------------------------

void in_a_project() {
    const auto work = fs::temp_directory_path() / "openrts-editor-track-ground-test";
    std::error_code ec;
    fs::remove_all(work, ec);
    std::string error;
    const auto installation = work / "inst";
    write(installation / "GLOBAL" / "tsection.dat", sections_text);
    const auto made = project::create_project(work / "p", "Ground", "Ground_test", error);
    check(made.has_value(), "a project is made: " + error);
    if (!made) return;
    write(made->content() / "Ground_test.trk", "SIMISA@@@@@@@@@@JINX0r1t______\nTr_RouteFile ( RouteID ( Ground_test ) )\n");
    {
        auto sources = assets::terrain_tile_sources(assets::flat_terrain_tile(0, 0, 100.0));
        write(made->terrain() / "0_0.terrain.json5", sources.description);
        for (const auto& [file, bytes] : sources.files) write(made->terrain() / file, bytes);
    }
    const auto out = installation / "ROUTES_OPENRTS" / "Ground_test";
    const auto built = project::build_project(*made, {.installation = installation, .output = out, .jobs = 2, .version = "test"});
    check(built.ok(), "the project builds: " + built.error);
    auto vfs = std::make_shared<core::Vfs>();
    vfs->mount_directory(out, {.mount_point = *core::VirtualPath::parse("ROUTES/Ground_test")});
    vfs->build_index();
    std::shared_ptr<assets::RouteContent> content = assets::RouteContent::open(*vfs, *core::VirtualPath::parse("ROUTES/Ground_test"));

    ImGui::CreateContext();
    {
        World world;
        check(world.attach(*made, content, error) && world.active(), "the world attaches: " + error);
        FrameState frame;
        frame.route_content = content;
        // The models' boxes as the game would tell them: the platform's.
        std::optional<PickedObject> platform_drawn;
        Bridge bridge;
        bridge.model_box = [&](const PickedObject& object) -> std::optional<std::pair<glm::vec3, glm::vec3>> {
            if (platform_drawn && object == *platform_drawn) return std::pair{glm::vec3{-1.75f, 0.0f, -50.0f}, glm::vec3{1.75f, 1.1f, 50.0f}};
            return std::nullopt;
        };
        TrackTools track;
        track.set_sections(std::make_shared<formats::TrackSectionLibrary>(formats::parse_track_sections(sections_text)));
        TrackObjectTools objects(track);
        TerrainTools terrain;
        TrackGroundTools ground(track, objects, terrain);
        const TrackFrame tf{.frame = &frame, .bridge = &bridge, .project = &*made, .world = &world, .tab = Tab::edit, .tool = Tool::track,
                            .ground_height = [&terrain](const double x, const double z) { return terrain.tiles().height({x, z}); },
                            .installation = installation, .output = out};
        terrain.update({.frame = &frame, .bridge = &bridge, .project = &*made, .world = &world, .tab = Tab::edit, .tool = Tool::track});
        track.update(tf);
        objects.update(tf);
        ground.update(tf);
        const auto height = [&](const double x, const double z) { return terrain.tiles().height({x, z}).value_or(-1e9); };
        check(near(height(-400.0, -300.0), 100.0), "the project's ground");

        // A track 3 m over the ground, a platform by it, a house where its
        // slope comes, a mast by its rails, one more track 20 m off.
        track.along_ground = false;
        const auto laid = track.draw_alignment(std::nullopt, std::vector<glm::dvec3>{{-400.0, 103.0, -500.0}, {-400.0, 103.0, -100.0}}, std::nullopt, "Draw");
        const auto other = track.draw_alignment(std::nullopt, std::vector<glm::dvec3>{{-380.0, 100.05, -500.0}, {-380.0, 100.05, -100.0}}, std::nullopt, "Draw");
        const auto high = track.draw_alignment(std::nullopt, std::vector<glm::dvec3>{{600.0, 130.0, -500.0}, {600.0, 130.0, -100.0}}, std::nullopt, "Draw");
        const auto platform = world.create_model("SHAPES/platform.s", {.tile_x = 0, .tile_z = 0, .position = {-395.5, 103.0, -300.0}}, "Platform", error);
        const auto house = world.create_model("SHAPES/house.s", {.tile_x = 0, .tile_z = 0, .position = {-393.0, 100.0, -200.0}}, "House", error);
        const auto mast = world.create_model("SHAPES/mast.s", {.tile_x = 0, .tile_z = 0, .position = {-397.5, 100.0, -180.0}}, "Mast", error);
        check(laid.object && other.object && high.object && platform && house && mast, "the track and the objects placed: " + laid.error + other.error + error);
        if (!laid.object || !other.object || !high.object || !platform || !house || !mast) return;
        if (const auto* link = world.find(*platform)->get<scene::MstsLink>()) platform_drawn = PickedObject{link->tile_x, link->tile_z, link->uid};
        check(platform_drawn.has_value(), "the platform has its UiD");

        const std::vector chosen{*laid.object, *house};
        world.choose(chosen);
        check(ground.chosen().objects == std::vector{*laid.object}, "of the choice only its track");
        const auto steps = world.undo().size();
        const auto found = ground.find(ground.chosen(), ground.settings);
        check(found.error.empty() && found.pieces == 1 && near(found.length, 400.0, 0.5) && found.boxes.size() == 1 && !found.ground.empty(),
              "found: 400 m of track, a platform by it: " + found.error + " " + std::to_string(found.length) + " " + std::to_string(found.boxes.size()));
        check(found.lines.size() == 2 && found.lines[0].worked && !found.lines[1].worked, "the track 20 m off beside it: " + std::to_string(found.lines.size()));
        check(world.undo().size() == steps && near(height(-400.0, -300.0), 100.0), "only told: nothing changed");
        auto result = ground.apply(found, true, "The ground");
        check(result.error.empty() && result.changed && world.undo().size() == steps + 1 && world.undo().undo_name() == "The ground", "brought: one step, " + result.error);
        check(near(height(-400.0, -300.0), 102.95, 0.02) && near(height(-400.0, -120.0), 102.95, 0.02), "the bed under the track: " + std::to_string(height(-400.0, -300.0)));
        check(near(height(-394.0, -300.0), 102.95, 0.02) && near(height(-394.0, -400.0), 102.95 - 2.25 / 1.5, 0.02), "under the platform, and past its end");
        check(near(height(-380.0, -300.0), 100.0) && near(height(-388.0, -400.0), 100.0), "the track beside and the field as they were");
        check(result.objects_moved == 1 && result.objects_fixed == 1, "one object moved, one stayed: " + std::to_string(result.objects_moved) + ", " + std::to_string(result.objects_fixed));
        const auto y_of = [&](const ObjectKey& key) { return world.route_pose(key) ? world.route_pose(key)->position.y : -1e9; };
        check(near(y_of(*house), height(-393.0, -200.0), 0.02) && y_of(*house) > 100.5, "the house on the slope: " + std::to_string(y_of(*house)));
        check(y_of(*mast) == 100.0 && y_of(*platform) == 103.0, "the mast and the platform as they stood");
        const double raised = height(-400.0, -300.0), moved = y_of(*house);
        world.undo().undo();
        check(near(height(-400.0, -300.0), 100.0) && y_of(*house) == 100.0, "undone: the ground and the house");
        world.undo().redo();
        check(near(height(-400.0, -300.0), raised, 1e-9) && near(y_of(*house), moved, 1e-9), "redone");
        check(ground.find(ground.chosen(), ground.settings).ground.empty(), "brought already: nothing to change");
        check(terrain.unsaved() == 1 && terrain.save(error) && terrain.unsaved() == 0, "the tile saved: " + error);
        world.undo().undo();

        // What cannot be: nothing chosen, a track in the sky, a stretch turned round.
        check(!ground.find({}, ground.settings).error.empty(), "nothing chosen: told");
        check(ground.find({.objects = {*high.object}}, ground.settings).error.find("too far from the ground") != std::string::npos,
              "30 m over the ground: a bridge's, " + ground.find({.objects = {*high.object}}, ground.settings).error);
        check(!ground.find({.objects = {*laid.object}, .from = 200.0, .to = 100.0}, ground.settings).error.empty(), "a stretch that ends before it starts: told");

        // A train path's way, a stretch of it.
        const auto place = [&](const double z, const track::TrainPathPointKind kind = track::TrainPathPointKind::through) {
            const auto at = objects.track_place({-400.0, 103.0, z}, 5.0);
            return at ? track::train_path_point(*at, kind) : track::TrainPathPoint{};
        };
        const auto path = objects.train_paths().draw({place(-450.0), place(-150.0)}, {.name = "Along"}, "Draw a path", error);
        check(path.has_value(), "a train path along it: " + error);
        if (path) {
            const auto way = ground.find({.objects = {*path}, .from = 50.0, .to = 150.0}, ground.settings);
            check(way.error.empty() && near(way.length, 100.0, 0.5) && !way.lines.empty() && near(way.lines[0].points.front().z, -400.0, 0.5) && near(way.lines[0].points.back().z, -300.0, 0.5),
                  "100 m of the path's way: " + way.error + " " + std::to_string(way.length));
            result = ground.apply(way, true, "The ground");
            check(result.changed && near(height(-400.0, -350.0), 102.95, 0.02) && near(height(-400.0, -200.0), 100.0) && near(height(-400.0, -470.0), 100.0), "the ground at that stretch alone");
            world.undo().undo();
        }

        // MCP: told only, done, refused.
        mcp::Endpoint endpoint({.name = "openrts-editor", .title = "test", .version = "0", .instructions = "test"}, "t", 1);
        track.add_tools(endpoint);
        ground.add_tools(endpoint);
        bool failed = true;
        const auto id = std::to_string(laid.object->id);
        auto answer = call_tool(endpoint, "terrain_to_track", R"({"objects":[)" + id + R"(],"dry_run":true})", &failed);
        check(!failed && !flag_in(answer, "changed") && number_in(answer, "fill_m3") > 1000.0 && near(number_in(answer, "highest_m"), 2.95, 0.02)
                  && near(number_in(answer, "length_m"), 400.0, 0.5) && number_in(answer, "platforms_and_crossings") == 1.0 && near(height(-400.0, -300.0), 100.0),
              "terrain_to_track told only: " + answer);
        answer = call_tool(endpoint, "terrain_to_track", R"({"objects":[)" + id + R"(],"width":12,"slope":2,"from":100,"to":200})", &failed);
        check(!failed && flag_in(answer, "changed") && world.undo().undo_name() == std::string("MCP: ") + ui::tr("The ground to the track") && near(number_in(answer, "length_m"), 100.0, 0.5),
              "done, its step: " + answer + " " + world.undo().undo_name());
        check(near(height(-406.0, -350.0), 102.95, 0.02) && near(height(-400.0, -250.0), 100.0),
              "a bed 12 m wide along the stretch alone: " + std::to_string(height(-406.0, -350.0)) + ", " + std::to_string(height(-400.0, -250.0)));
        check(ground.settings.width == 7.5 && ground.settings.slope == 1.5, "the window's settings as they were");
        world.undo().undo();
        answer = call_tool(endpoint, "terrain_to_track", R"({"objects":[1]})", &failed);
        check(failed && answer.find("objects:") != std::string::npos, "no such track refused: " + answer);

        // Drawn along the ground: a hill between the ends.
        auto hill = BrushSettings{};
        hill.kind = BrushKind::set_height;
        hill.height = 106.0;
        hill.radius = 120.0;
        hill.strength = 1.0;
        const RoutePoint top{0.0, 300.0};
        check(terrain.stroke(hill, std::span(&top, 1), true, "Hill").changed && height(0.0, 300.0) > 103.0, "a hill: " + std::to_string(height(0.0, 300.0)));
        const std::string places = R"("points":[{"tile_x":0,"tile_z":0,"x":0,"z":-100,"y":100},{"tile_x":0,"tile_z":0,"x":0,"z":700,"y":100}])";
        answer = call_tool(endpoint, "track_draw", "{" + places + R"(,"profile":"ground","max_grade":8})", &failed);
        check(!failed && number_in(answer, "steepest") > 1.0 && number_in(answer, "steepest") <= 8.0 + 1e-6 && number_in(answer, "cut_m") < height(0.0, 300.0) - 100.0 - 0.5
                  && !flag_in(answer, "over_limit"),
              "track_draw along the ground: " + answer);
        world.undo().undo();
        answer = call_tool(endpoint, "track_draw", "{" + places + R"(,"profile":"straight"})", &failed);
        check(!failed && number_in(answer, "steepest") == -1e9 && !track.along_ground, "and straight, as before: " + answer);
        call_tool(endpoint, "track_draw", "{" + places + R"(,"profile":"up"})", &failed);
        check(failed, "another profile refused");

        // The settings kept.
        ground.settings.width = 9.0;
        TrackGroundTools kept(track, objects, terrain);
        kept.load_settings(ground.settings_json());
        check(kept.settings.width == 9.0 && kept.settings.slope == 1.5 && kept.settings.below == 0.05, "the settings written and read");
    }
    ImGui::DestroyContext();
    fs::remove_all(work, ec);
}

} // namespace

int main() {
    ui::set_ui_language(ui::UiLanguage::english);
    the_profile();
    the_ground();
    in_a_project();
    if (failures == 0) std::cout << "the ground to the track: all checks passed" << std::endl;
    return failures == 0 ? 0 : 1;
}

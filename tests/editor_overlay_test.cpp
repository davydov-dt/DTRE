// The map editor's overlays (docs/editor.md 3.4): their files read and
// written, images tied by pins (a similarity, an affine map) and by
// corners, Web Mercator's tiles and zooms, the tile cache under OSM's tile
// usage policy (the program's own User-Agent, https only, the server's
// caching headers or 7 days, conditional requests once stale, a refusing
// server left alone), the tiles a view shows (nearest first, none behind
// the camera, at most so many), a terrain tile's picture of the layers by
// opacity and order, its mip levels, the overlays tool in a project with
// its MCP tool and the attribution, and a built route without the
// project's Overlays folder.

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>

#include <openrts/core/json5.hpp>
#include <openrts/editor/host.hpp>
#include <openrts/editor/overlays.hpp>
#include <openrts/formats/msts_geo.hpp>
#include <openrts/formats/route_geo.hpp>
#include <openrts/formats/png_file.hpp>
#include <openrts/mcp/endpoint.hpp>
#include <openrts/platform/http.hpp>
#include <openrts/project/build.hpp>
#include <openrts/project/project.hpp>

#include "overlay_tools.hpp"

using namespace openrts;
using namespace openrts::editor;
namespace fs = std::filesystem;

namespace {

int failures = 0;

void check(const bool condition, const std::string& message) {
    if (!condition) {
        ++failures;
        std::cerr << "FAILED: " << message << '\n';
    }
}

bool near(const double a, const double b, const double tolerance = 1e-6) {
    return std::abs(a - b) <= tolerance;
}

void write(const fs::path& file, const std::string& bytes) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << bytes;
}

std::string png_of(const std::uint32_t w, const std::uint32_t h, const std::array<std::uint8_t, 4> rgba) {
    std::vector<std::uint8_t> pixels;
    for (std::uint32_t i = 0; i < w * h; ++i) pixels.insert(pixels.end(), rgba.begin(), rgba.end());
    return formats::encode_png(w, h, pixels);
}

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

// A place on a real route's map (48.5 N, 35 E).
RoutePoint place_at(const double latitude, const double longitude) {
    return route_point(*formats::msts_route_position(latitude, longitude));
}

void files() {
    std::string error;
    Overlay pinned;
    pinned.name = "station plan";
    pinned.image = "maps/plan.png";
    pinned.opacity = 0.4;
    pinned.order = 3;
    pinned.pins = {{.u = 0, .v = 0, .place = {100.0, 200.0}}, {.u = 100, .v = 0, .place = {150.0, 200.0}}};
    const auto back = read_overlay(write_overlay(pinned), pinned.name, error);
    check(back && back->kind == OverlayKind::image && back->image == pinned.image && back->pins.size() == 2 && near(back->opacity, 0.4)
              && back->order == 3 && near(back->pins[1].place.x, 150.0, 1e-3) && near(back->pins[1].place.z, 200.0, 1e-3),
          "an image by pins written and read back: " + error);
    Overlay cornered;
    cornered.name = "aerial";
    cornered.image = "C:/maps/aerial.jpg";
    cornered.corners = GeoBox{.north = 48.51, .south = 48.5, .west = 35.0, .east = 35.02};
    cornered.projection = OverlayProjection::degrees;
    const auto c = read_overlay(write_overlay(cornered), cornered.name, error);
    check(c && c->corners && near(c->corners->east, 35.02) && c->projection == OverlayProjection::degrees, "an image by corners: " + error);
    Overlay tiles;
    tiles.name = "osm";
    tiles.kind = OverlayKind::tiles;
    const auto t = read_overlay(write_overlay(tiles), tiles.name, error);
    check(t && t->kind == OverlayKind::tiles && t->url == osm_tile_url && t->max_zoom == 19, "tiles, OSM's by default: " + error);
    check(overlay_attribution(*t) == osm_attribution, "OSM's tiles never without OSM's attribution");
    tiles.attribution = "my notes";
    check(overlay_attribution(tiles).find("OpenStreetMap contributors") != std::string::npos, "not even with another text given");
    check(!read_overlay(R"({kind: "tiles", url: "http://tile.openstreetmap.org/{z}/{x}/{y}.png"})", "x", error), "http refused");
    check(!read_overlay(R"({kind: "tiles", url: "https://example.org/{z}/{x}.png"})", "x", error), "no {y} refused");
    check(!read_overlay(R"({kind: "image", image: "a.png"})", "x", error), "an image tied by nothing refused");
    check(!read_overlay(R"({kind: "image", image: "a.png", pins: [{u: 0, v: 0, x: 0, z: 0}, {u: 1, v: 1, x: 0, z: 0}]})", "x", error),
          "two pins on one place refused");
    check(overlay_name_ok("Карта 1") && !overlay_name_ok("../x") && !overlay_name_ok(""), "names");
    check(overlay_user_agent().rfind("openRTS-editor/", 0) == 0 && overlay_user_agent().find("openrts.dev") != std::string::npos,
          "the program's own User-Agent: " + overlay_user_agent());
}

void maps() {
    std::string error;
    // Two pins: a similarity, north up.
    const std::vector<OverlayPin> two{{.u = 10, .v = 20, .place = {1000.0, 5000.0}}, {.u = 110, .v = 20, .place = {1050.0, 5000.0}}};
    const auto m = pin_map(two, error);
    check(m.has_value(), "two pins: " + error);
    if (m) {
        const auto at = [&](const double x, const double z) {
            return std::array<double, 2>{(*m)[0] * x + (*m)[1] * z + (*m)[2], (*m)[3] * x + (*m)[4] * z + (*m)[5]};
        };
        check(near(at(1000, 5000)[0], 10) && near(at(1000, 5000)[1], 20) && near(at(1050, 5000)[0], 110), "the pins where they are");
        check(near(at(1000, 5010)[1], 0.0) && near(at(1000, 5010)[0], 10.0), "north up: 10 m north is 20 pixels up");
    }
    // Turned 90 degrees: the second pin north of the first.
    const std::vector<OverlayPin> turned{{.u = 0, .v = 0, .place = {0.0, 0.0}}, {.u = 100, .v = 0, .place = {0.0, 100.0}}};
    const auto r = pin_map(turned, error);
    check(r && near((*r)[0] * 100.0 + (*r)[2], 0.0) && near((*r)[3] * 100.0 + (*r)[5], 100.0), "turned: east is down the image");
    // Three pins: affine, each where it is.
    const std::vector<OverlayPin> three{{.u = 0, .v = 0, .place = {10.0, 10.0}}, {.u = 200, .v = 5, .place = {110.0, 12.0}},
                                        {.u = 7, .v = 300, .place = {15.0, -90.0}}};
    const auto a = pin_map(three, error);
    bool exact = a.has_value();
    for (const auto& p : three)
        exact = exact && near((*a)[0] * p.place.x + (*a)[1] * p.place.z + (*a)[2], p.u, 1e-6) && near((*a)[3] * p.place.x + (*a)[4] * p.place.z + (*a)[5], p.v, 1e-6);
    check(exact, "three pins: each where it is");
    const std::vector<OverlayPin> line{{.u = 0, .v = 0, .place = {0.0, 0.0}}, {.u = 1, .v = 0, .place = {10.0, 0.0}}, {.u = 2, .v = 0, .place = {20.0, 0.0}}};
    check(!pin_map(line, error), "three pins on a line refused");

    // Web Mercator.
    const auto centre = mercator_pixel(0.0, 0.0, 0);
    check(near(centre[0], 128.0) && near(centre[1], 128.0), "the map's centre");
    const auto kyiv = mercator_pixel(50.45, 30.52, 16);
    const auto back = mercator_geo(kyiv[0], kyiv[1], 16);
    check(near(back.latitude, 50.45, 1e-9) && near(back.longitude, 30.52, 1e-9), "Mercator there and back");
    check(static_cast<int>(kyiv[0] / 256) == 38323 && static_cast<int>(kyiv[1] / 256) == 22098, "Kyiv's tile at zoom 16: " +
          std::to_string(static_cast<int>(kyiv[0] / 256)) + " " + std::to_string(static_cast<int>(kyiv[1] / 256)));
    check(zoom_for(2.0, 50.0, 19) == 16 && zoom_for(2.0, 50.0, 12) == 12 && zoom_for(1e6, 50.0, 19) == 0, "zooms");
    check(tile_url(osm_tile_url, {.z = 3, .x = 4, .y = 5}) == "https://tile.openstreetmap.org/3/4/5.png", "the tile's address");
    const auto box = map_tile_box({.z = 1, .x = 0, .y = 0});
    check(near(box.west, -180.0) && near(box.east, 0.0) && near(box.south, 0.0, 1e-9) && box.north > 85.0, "a tile's box");
}

void caching() {
    check(parse_http_date("Sun, 06 Nov 1994 08:49:37 GMT") == 784111777, "an HTTP date");
    platform::HttpResponse r;
    r.headers = {{"cache-control", "public, max-age=3600"}};
    check(tile_fresh_until(r, 1000) == 4600, "max-age");
    r.headers.push_back({"age", "600"});
    check(tile_fresh_until(r, 1000) == 4000, "max-age less its age");
    r.headers = {{"cache-control", "no-cache"}};
    check(tile_fresh_until(r, 1000) == 1300, "no-cache: checked again, after 5 minutes");
    r.headers = {{"expires", "Sun, 06 Nov 1994 09:49:37 GMT"}, {"date", "Sun, 06 Nov 1994 08:49:37 GMT"}};
    check(tile_fresh_until(r, 1000) == 4600, "Expires against Date");
    r.headers = {{"expires", "Sun, 06 Nov 1994 08:49:37 GMT"}, {"date", "Sun, 06 Nov 1994 09:49:37 GMT"}};
    check(tile_fresh_until(r, 1000) == 1300, "Expires gone: 5 minutes");
    r.headers.clear();
    check(tile_fresh_until(r, 1000) == 1000 + 7 * 24 * 3600, "no headers: 7 days");
    // As OSM's CDN answers (2026-12-18): its copy older than max-age, shown
    // under stale-while-revalidate. Not asked again for an hour.
    r.headers = {{"cache-control", "max-age=16022, stale-while-revalidate=604800, stale-if-error=604800"}, {"age", "263360"}};
    check(tile_fresh_until(r, 1000) == 4600, "a CDN's stale copy: an hour");

    // The network's GET: https only, a User-Agent always.
    check(!platform::http_get({.url = "http://tile.openstreetmap.org/0/0/0.png", .user_agent = "x"}).error.empty(), "http refused");
    check(!platform::http_get({.url = "https://example.org/", .user_agent = ""}).error.empty(), "no User-Agent refused");

    const auto folder = fs::temp_directory_path() / "openrts-overlay-cache-test";
    std::error_code ec;
    fs::remove_all(folder, ec);
    std::int64_t now = 1'000'000;
    std::vector<platform::HttpRequest> asked;
    int status = 200;
    std::vector<std::pair<std::string, std::string>> headers{{"etag", "\"abc\""}, {"cache-control", "max-age=100"}};
    const auto tile_png = png_of(256, 256, {0, 0, 255, 255});
    const TileCache::Fetch fetch = [&](const platform::HttpRequest& request) {
        asked.push_back(request);
        platform::HttpResponse response;
        response.status = status;
        response.headers = headers;
        if (status == 200) response.body = tile_png;
        return response;
    };
    const std::string url = osm_tile_url;
    const TileKey key{.z = 5, .x = 18, .y = 11};
    std::string error;
    {
        TileCache cache(folder, fetch, [&] { return now; }, false);
        check(cache.load(url, key, error) && asked.size() == 1, "fetched: " + error);
        const auto& first = asked.front();
        bool no_cache_asked = true;
        for (const auto& [name, value] : first.headers) no_cache_asked = no_cache_asked && value.find("no-cache") == std::string::npos;
        check(first.url == "https://tile.openstreetmap.org/5/18/11.png" && first.user_agent == overlay_user_agent() && no_cache_asked,
              "asked with the program's User-Agent, nothing against caching");
        check(cache.peek(url, key) && cache.peek(url, key)->width == 256, "in memory");
        check(cache.load(url, key, error) && asked.size() == 1, "fresh: not asked again");
        check(cache.take_arrived().size() == 1 && cache.generation() == 1, "its arrival told");
    }
    {
        now += 50;
        TileCache cache(folder, fetch, [&] { return now; }, false);
        check(cache.load(url, key, error) && asked.size() == 1, "fresh on disk: not asked (another run)");
        now += 300; // max-age 100: fresh for the least wait, 5 minutes
        status = 304;
        check(cache.load(url, key, error) && asked.size() == 2, "stale: asked again");
        const auto& again = asked.back();
        const bool conditional = std::any_of(again.headers.begin(), again.headers.end(),
                                             [](const auto& h) { return h.first == "If-None-Match" && h.second == "\"abc\""; });
        check(conditional && cache.status().revalidated == 1 && cache.peek(url, key), "conditionally (If-None-Match), 304 kept the tile");
        // A refusing server: left alone a while.
        now += 400;
        status = 429;
        headers = {{"retry-after", "600"}};
        (void)cache.load(url, key, error);
        const auto count = asked.size();
        now += 10;
        const TileKey other{.z = 5, .x = 19, .y = 11};
        check(!cache.load(url, other, error) && asked.size() == count, "a refusing server not asked again at once");
        // want(): the queue the view's tiles not in memory (the refused
        // one's stale copy shown ten minutes more), others dropped.
        cache.want(url, {other, key});
        check(cache.status().waiting == 1, "the view's tiles waiting");
        cache.want(url, {});
        check(cache.status().waiting == 0, "a view gone: its tiles no longer asked");
    }
    // A copy stale when it comes: shown, not asked for again at once.
    fs::remove_all(folder, ec);
    {
        asked.clear();
        status = 200;
        headers = {{"cache-control", "max-age=100, stale-while-revalidate=604800"}, {"age", "5000"}};
        TileCache cache(folder, fetch, [&] { return now; }, false);
        for (int i = 0; i < 10; ++i) {
            (void)cache.load(url, key, error);
            cache.want(url, {key});
            now += 1;
        }
        check(asked.size() == 1 && cache.status().waiting == 0, "a stale copy asked for once: " + std::to_string(asked.size()));
    }
    fs::remove_all(folder, ec);
}

void views() {
    // Looking north and down from 150 m over the ground.
    OverlayView view;
    view.eye = place_at(48.5, 35.0);
    view.eye_height = 250.0;
    view.ground = 100.0;
    const glm::dmat4 projection = glm::perspective(1.0, 16.0 / 9.0, 0.5, 20000.0);
    const glm::dmat4 look = glm::lookAt(glm::dvec3(0.0), glm::dvec3(0.0, -150.0, 300.0), glm::dvec3(0.0, 1.0, 0.0));
    view.view_projection = projection * look;
    view.fov = 1.0;
    view.screen_height = 720.0;
    const auto keys = visible_tiles(view, 19, 96);
    check(!keys.empty() && keys.size() <= 96, "some tiles, at most 96: " + std::to_string(keys.size()));
    if (keys.empty()) return;
    check(keys.front().z >= keys.back().z, "nearest first, the finest");
    check(keys.front().z <= 16, "no finer than about 2 m: zoom " + std::to_string(keys.front().z));
    // The tile under the view's centre is there; none wholly behind the eye.
    const auto ahead = route_position({view.eye.x, view.eye.z + 300.0});
    const auto g = formats::msts_geo_point(ahead.tile_x, ahead.tile_z, ahead.x, ahead.z);
    bool found = false;
    for (const auto& k : keys) {
        const auto p = mercator_pixel(g->latitude, g->longitude, k.z);
        found = found || (static_cast<int>(p[0] / 256) == k.x && static_cast<int>(p[1] / 256) == k.y);
    }
    check(found, "the ground the view looks at");
    const auto behind = route_position({view.eye.x, view.eye.z - 700.0});
    const auto b = formats::msts_geo_point(behind.tile_x, behind.tile_z, behind.x, behind.z);
    bool none_behind = true;
    for (const auto& k : keys) {
        const auto box = map_tile_box(k);
        none_behind = none_behind && box.north > b->latitude;
    }
    check(none_behind, "nothing wholly behind the eye");
}

void pictures() {
    std::string error;
    // A red image, 4 x 4 pixels, tied by pins: 2 pixels a metre, its corner
    // 100 m in from the north-west corner of tile (0, 0).
    auto red = std::make_shared<TileImage>();
    red->width = red->height = 4;
    for (int i = 0; i < 16; ++i) red->pixels.insert(red->pixels.end(), {255, 0, 0, 255});
    const RoutePoint corner{-1024.0 + 100.0, 1024.0 - 100.0};
    const std::vector<OverlayPin> pins{{.u = 0, .v = 0, .place = corner}, {.u = 4, .v = 0, .place = {corner.x + 8.0, corner.z}}};
    OverlayLayer layer;
    layer.opacity = 0.5;
    layer.image = red;
    layer.pins = pin_map(pins, error);
    const auto picture = overlay_picture({}, 0, 0, 1024, std::span(&layer, 1));
    const auto texel = [&](const std::vector<std::uint8_t>& p, const int row, const int column) {
        return &p[(static_cast<std::size_t>(row) * 1024 + column) * 4];
    };
    const auto* in = texel(picture, 51, 51);
    check(in[0] == 128 && in[1] == 0 && in[3] == 128, "the image at half its opacity, premultiplied: " + std::to_string(in[0]) + " " + std::to_string(in[3]));
    check(texel(picture, 60, 60)[3] == 0 && texel(picture, 49, 51)[3] == 0, "none past it");
    // A green one over it.
    auto green = std::make_shared<TileImage>(*red);
    for (std::size_t i = 0; i < green->pixels.size(); i += 4) green->pixels[i] = 0, green->pixels[i + 1] = 255;
    OverlayLayer over = layer;
    over.image = green;
    over.opacity = 1.0;
    const std::array<OverlayLayer, 2> both{layer, over};
    const auto stacked = overlay_picture({}, 0, 0, 1024, both);
    check(texel(stacked, 51, 51)[1] == 255 && texel(stacked, 51, 51)[0] == 0, "the later one over the earlier");

    // Map tiles from the cache: blue at the zoom whose tiles cover the tile.
    const auto folder = fs::temp_directory_path() / "openrts-overlay-picture-test";
    std::error_code ec;
    fs::remove_all(folder, ec);
    const auto blue = png_of(256, 256, {0, 0, 255, 255});
    TileCache cache(folder, [&](const platform::HttpRequest&) {
        platform::HttpResponse response;
        response.status = 200;
        response.body = blue;
        return response;
    }, {}, false);
    const auto here = route_position(place_at(48.5, 35.0));
    const auto box = terrain_tile_box({}, here.tile_x, here.tile_z);
    check(box.has_value(), "the tile on the map");
    constexpr int zoom = 12;
    const auto nw = mercator_pixel(box->north, box->west, zoom), se = mercator_pixel(box->south, box->east, zoom);
    for (int y = static_cast<int>(nw[1] / 256); y <= static_cast<int>(se[1] / 256); ++y)
        for (int x = static_cast<int>(nw[0] / 256); x <= static_cast<int>(se[0] / 256); ++x) (void)cache.load(osm_tile_url, {zoom, x, y}, error);
    OverlayLayer tiles;
    tiles.opacity = 0.8;
    tiles.cache = &cache;
    tiles.url = osm_tile_url;
    tiles.max_zoom = 15;
    const auto map = overlay_picture({}, here.tile_x, here.tile_z, 256, std::span(&tiles, 1));
    const auto* m = &map[(128 * 256 + 128) * 4];
    check(m[2] == 204 && m[3] == 204 && m[0] == 0, "the map's tiles over the whole tile: " + std::to_string(m[2]) + " " + std::to_string(m[3]));
    fs::remove_all(folder, ec);

    // A project tied by a point of its own: an image by its corners lies on
    // its metres (100 m either side of tile 0, 0's middle), a texel 2 m.
    {
        const formats::RouteGeo own(formats::GeoAnchor{.latitude = 53.76, .longitude = 87.13});
        const double north = 100.0 / 111290.0, east = 100.0 / 65955.0; // degrees there
        OverlayLayer flat;
        flat.image = red;
        flat.corners = GeoBox{53.76 + north, 53.76 - north, 87.13 - east, 87.13 + east};
        const auto lies = overlay_picture(own, 0, 0, 1024, std::span(&flat, 1));
        check(texel(lies, 512, 512)[3] == 255 && texel(lies, 512 - 48, 512 - 48)[3] == 255 && texel(lies, 512 + 47, 512 + 47)[3] == 255
                  && texel(lies, 512 - 52, 512)[3] == 0 && texel(lies, 512, 512 + 52)[3] == 0 && texel(lies, 512 + 52, 512)[3] == 0,
              "an image by its corners where the project's own point says");
        const auto nowhere = overlay_picture({}, 0, 0, 1024, std::span(&flat, 1));
        check(texel(nowhere, 512, 512)[3] == 0, "on MSTS's map tile 0, 0 has no place");
        const auto tile_box = terrain_tile_box(own, 0, 0);
        check(tile_box && std::abs((tile_box->north - tile_box->south) * 111290.0 - 2048.0) < 2.0
                  && std::abs((tile_box->east - tile_box->west) * 65955.0 - 2048.0) < 3.0,
              "its tile a square of the ground");
    }

    // Mip levels: averaged, down to 1 x 1.
    std::vector<std::uint8_t> four(4 * 4 * 4, 0);
    for (int i = 0; i < 4; ++i) four[static_cast<std::size_t>(i) * 4 * 4 + 3] = 200; // the first column opaque
    const auto levels = picture_levels(four, 4);
    check(levels.size() == 3 && levels[1].size() == 16 && levels[1][3] == 100 && levels[2][3] == 50, "mip levels");
}

// The tool in a project: files, MCP, pictures round the camera, the
// attribution; the built route without them.
void in_a_project() {
    const auto work = fs::temp_directory_path() / "openrts-editor-overlay-test";
    std::error_code ec;
    fs::remove_all(work, ec);
    std::string error;
    const auto made = project::create_project(work / "p", "Maps", "Maps_test", error);
    check(made.has_value(), "a project: " + error);
    if (!made) return;
    write(made->root / "Overlays" / "plan.png", png_of(16, 16, {255, 0, 0, 255}));
    const auto here = place_at(48.5, 35.0);
    {
        OverlayTools tools(work / "cache", [](const platform::HttpRequest&) { return platform::HttpResponse{.status = 404}; }, false);
        tools.set_picture_size(256);
        FrameState frame;
        frame.edit_camera.valid = true;
        frame.edit_camera.origin = route_position(here, 100.0);
        frame.edit_camera.eye = {0.0f, 50.0f, 0.0f};
        frame.edit_camera.view = glm::lookAt(glm::vec3(0.0f, 50.0f, 0.0f), glm::vec3(0.0f, 0.0f, 40.0f), glm::vec3(0.0f, 1.0f, 0.0f));
        frame.edit_camera.fov = 1.0f;
        frame.edit_camera.aspect = 1.5f;
        frame.texture_height = 720.0f;
        tools.update({.frame = &frame, .project = &*made, .shown = true});
        mcp::Endpoint endpoint({.name = "openrts-editor", .title = "test", .version = "0", .instructions = "test"}, "t", 1);
        tools.add_tools(endpoint);
        bool failed = true;
        const auto place = route_position(here);
        const std::string pins = "[{u: 0, v: 0, tile_x: " + std::to_string(place.tile_x) + ", tile_z: " + std::to_string(place.tile_z) +
                                 ", x: " + std::to_string(place.x) + ", z: " + std::to_string(place.z) + "}, {u: 16, v: 0, tile_x: " +
                                 std::to_string(place.tile_x) + ", tile_z: " + std::to_string(place.tile_z) + ", x: " +
                                 std::to_string(place.x + 32.0) + ", z: " + std::to_string(place.z) + "}]";
        auto answer = call_tool(endpoint, "terrain_overlay",
                                R"({"action":"add","name":"plan","kind":"image","image":"Overlays/plan.png","opacity":0.7,"pins":)" + pins + "}",
                                &failed);
        check(!failed && fs::exists(made->root / "Overlays" / "plan.overlay.json5"), "terrain_overlay add: " + answer);
        answer = call_tool(endpoint, "terrain_overlay", R"({"action":"add","name":"osm","kind":"tiles","attribution":""})", &failed);
        check(!failed && tools.overlays().size() == 2, "map tiles added: " + answer);
        const auto lines = tools.attributions();
        check(lines.size() == 1 && lines[0] == osm_attribution, "OSM's attribution shown with its tiles");
        answer = call_tool(endpoint, "terrain_overlay", R"({"action":"set","name":"osm","shown":false})", &failed);
        check(!failed && tools.attributions().empty(), "hidden: no attribution needed: " + answer);
        answer = call_tool(endpoint, "terrain_overlay", R"({"action":"list"})", &failed);
        const auto listed = core::json5::parse(answer);
        const auto* overlays = listed.ok() ? listed.value->find("overlays") : nullptr;
        check(!failed && overlays && overlays->is_array() && overlays->items.size() == 2, "terrain_overlay list: " + answer);
        call_tool(endpoint, "terrain_overlay", R"({"action":"add","name":"bad","kind":"tiles","url":"http://x/{z}/{x}/{y}"})", &failed);
        check(failed, "an http address refused");
        // The pictures round the camera: the plan's tile red where it lies.
        tools.update({.frame = &frame, .project = &*made, .shown = true});
        tools.work_now();
        const auto pictures = tools.pictures();
        check(pictures.size() == 1 && pictures[0]->tile_x == place.tile_x && pictures[0]->tile_z == place.tile_z && pictures[0]->levels.size() == 9,
              "a picture of the plan's tile, its levels: " + std::to_string(pictures.size()));
        if (pictures.size() == 1) {
            const auto column = static_cast<int>((place.x + 1024.0 + 16.0) / 8.0), row = static_cast<int>((1024.0 - place.z + 2.0) / 8.0);
            const auto* p = &pictures[0]->levels[0][(static_cast<std::size_t>(row) * 256 + column) * 4];
            check(p[0] > 150 && p[3] > 150, "the plan in it: " + std::to_string(p[0]) + " " + std::to_string(p[3]));
        }
        tools.update({.frame = &frame, .project = &*made, .shown = false});
        check(tools.pictures().empty(), "Show > Map overlays off: nothing drawn");
        answer = call_tool(endpoint, "terrain_overlay", R"({"action":"remove","name":"osm"})", &failed);
        check(!failed && !fs::exists(made->root / "Overlays" / "osm.overlay.json5"), "removed: " + answer);
    }
    // Built: the route has nothing of the Overlays folder.
    const auto out = work / "out" / "Maps_test";
    const auto built = project::build_project(*made, {.output = out, .jobs = 1, .version = "test"});
    check(built.ok(), "the project builds: " + built.error);
    bool none = true;
    for (const auto& entry : fs::recursive_directory_iterator(out, ec)) {
        const auto name = entry.path().filename().string();
        none = none && name.find(".overlay.json5") == std::string::npos && name != "plan.png" && name != "Overlays";
    }
    check(none, "the built route has no overlay");
    fs::remove_all(work, ec);
}

} // namespace

int main() {
    files();
    maps();
    caching();
    views();
    pictures();
    in_a_project();
    if (failures) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    std::cout << "editor overlays: all checks passed\n";
    return 0;
}

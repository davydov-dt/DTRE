// Where a route is on the globe (formats/route_geo.hpp): the oblique
// stereographic projection against EPSG's published example (Amersfoort /
// RD New, Guidance Note 7-2, method 9809), there and back; a route tied by a
// point of its own: that point where it says, its scale and angles at it and
// 100 km away, true distances against the ellipsoid's, the south, across
// 180 degrees, far away nothing; a route without one on MSTS's map as
// before; the .trk's block written, read and left out.

#include <array>
#include <cmath>
#include <iostream>
#include <numbers>
#include <string>
#include <vector>

#include <openrts/formats/msts_geo.hpp>
#include <openrts/formats/route_geo.hpp>
#include <openrts/formats/route_world.hpp>

using namespace openrts::formats;

namespace {

int failures = 0;

void check(const bool condition, const std::string& message) {
    if (condition) return;
    ++failures;
    std::cerr << "FAIL: " << message << '\n';
}

[[nodiscard]] bool near(const double a, const double b, const double within) { return std::abs(a - b) <= within; }

constexpr double degrees = std::numbers::pi / 180.0;

// Metres a degree of the latitude and of the longitude at one, on WGS 84.
[[nodiscard]] std::array<double, 2> degree_metres(const double latitude) {
    const double f = 1.0 / wgs84.inverse_flattening, e2 = f * (2.0 - f);
    const double s = std::sin(latitude * degrees), w = 1.0 - e2 * s * s;
    return {wgs84.semi_major * (1.0 - e2) / std::pow(w, 1.5) * degrees, wgs84.semi_major / std::sqrt(w) * std::cos(latitude * degrees) * degrees};
}

// Metres of the route from (0, 0) to a place's.
[[nodiscard]] std::array<double, 2> metres(const RoutePosition& p) {
    return {p.tile_x * route_tile_size + p.x, p.tile_z * route_tile_size + p.z};
}

void epsg_example() {
    // Bessel 1841, 52°09'22.178" N 5°23'15.500" E, scale 0.9999079, false
    // origin 155000, 463000.
    const ObliqueStereographic rd({52.0 + 9.0 / 60.0 + 22.178 / 3600.0, 5.0 + 23.0 / 60.0 + 15.5 / 3600.0}, {6377397.155, 299.15281}, 0.9999079);
    const auto at = rd.forward({53.0, 6.0});
    check(near(at.east + 155000.0, 196105.283, 0.001) && near(at.north + 463000.0, 557057.739, 0.001),
          "EPSG's example: " + std::to_string(at.east + 155000.0) + ", " + std::to_string(at.north + 463000.0));
    const auto back = rd.inverse({196105.283 - 155000.0, 557057.739 - 463000.0});
    check(near(back.latitude, 53.0, 1e-8) && near(back.longitude, 6.0, 1e-8),
          "and back: " + std::to_string(back.latitude) + ", " + std::to_string(back.longitude));
}

void own_point() {
    const std::array<GeoAnchor, 6> anchors{{{.tile_x = 0, .tile_z = 0, .latitude = 50.45, .longitude = 30.52},
                                            {.tile_x = 0, .tile_z = 0, .latitude = 53.76, .longitude = 87.13},
                                            {.tile_x = 7, .tile_z = -3, .x = 100.5, .z = -900.25, .latitude = -33.9, .longitude = 151.2},
                                            {.tile_x = 0, .tile_z = 0, .latitude = 0.0, .longitude = -60.0},
                                            {.tile_x = -5000, .tile_z = 14000, .latitude = 66.0, .longitude = 179.99},
                                            {.tile_x = 0, .tile_z = 0, .latitude = 84.9, .longitude = 20.0}}};
    for (const auto& a : anchors) {
        const std::string name = std::to_string(a.latitude) + ", " + std::to_string(a.longitude) + ": ";
        const RouteGeo geo(a);
        check(geo.anchor() == a, name + "its own point");
        // The point itself, to a micron.
        const auto here = geo.route_position(a.latitude, a.longitude);
        check(here && here->tile_x == a.tile_x && here->tile_z == a.tile_z && near(here->x, a.x, 1e-6) && near(here->z, a.z, 1e-6), name + "lies where it says");
        const auto same = geo.geo_point(a.tile_x, a.tile_z, a.x, a.z);
        check(same && near(same->latitude, a.latitude, 1e-11) && near(same->longitude, a.longitude, 1e-11), name + "and says where it lies");
        // There and back over 900 km.
        double worst = 0.0;
        for (const double dx : {-600.0, -100.0, -1.0, 0.0, 3.0, 100.0, 640.0})
            for (const double dz : {-600.0, -90.0, 0.0, 2.0, 95.0, 610.0}) {
                const auto p = geo.geo_point(a.tile_x + static_cast<std::int32_t>(dx * 0.488), a.tile_z + static_cast<std::int32_t>(dz * 0.488), 511.0, -77.0);
                if (!p) {
                    check(false, name + "no place " + std::to_string(dx) + ", " + std::to_string(dz) + " km from it");
                    continue;
                }
                check(std::abs(p->longitude) <= 180.0 && std::abs(p->latitude) <= 90.0, name + "degrees within the globe's");
                const auto back = geo.route_position(p->latitude, p->longitude);
                if (!back) {
                    check(false, name + "no way back");
                    continue;
                }
                const auto to = metres(*back);
                const std::array from{(a.tile_x + static_cast<std::int32_t>(dx * 0.488)) * route_tile_size + 511.0,
                                      (a.tile_z + static_cast<std::int32_t>(dz * 0.488)) * route_tile_size - 77.0};
                worst = (std::max)(worst, std::hypot(to[0] - from[0], to[1] - from[1]));
            }
        check(worst < 1e-4, name + "there and back: off by " + std::to_string(worst) + " m");
        // A step north and one east at the point and 100 km away: as long as
        // on the ellipsoid (1 + d^2 / 4 R^2: 6e-5 there), at a right angle,
        // both the same (conformal).
        for (const double far : {0.0, 100'000.0}) {
            const auto p = geo.geo_point(a.tile_x, a.tile_z, a.x + far * 0.6, a.z + far * 0.8);
            if (!p) continue;
            const double step = 0.001; // degrees
            const auto unit = degree_metres(p->latitude);
            const auto n1 = metres(*geo.route_position(p->latitude + step, p->longitude)), n0 = metres(*geo.route_position(p->latitude - step, p->longitude));
            const auto e1 = metres(*geo.route_position(p->latitude, std::remainder(p->longitude + step, 360.0)));
            const auto e0 = metres(*geo.route_position(p->latitude, std::remainder(p->longitude - step, 360.0)));
            const std::array north{(n1[0] - n0[0]) / (2 * step * unit[0]), (n1[1] - n0[1]) / (2 * step * unit[0])};
            const std::array east{(e1[0] - e0[0]) / (2 * step * unit[1]), (e1[1] - e0[1]) / (2 * step * unit[1])};
            const double expected = 1.0 + far * far / (4.0 * 6371000.0 * 6371000.0);
            const double kn = std::hypot(north[0], north[1]), ke = std::hypot(east[0], east[1]);
            const std::string where = name + std::to_string(static_cast<int>(far / 1000.0)) + " km away: ";
            check(near(kn, expected, 2e-6) && near(ke, expected, 2e-6), where + "scale north " + std::to_string(kn) + ", east " + std::to_string(ke));
            check(near((north[0] * east[0] + north[1] * east[1]) / (kn * ke), 0.0, 2e-6), where + "north and east at a right angle");
            check(east[0] * north[1] - east[1] * north[0] > 0.9, where + "east to the right of north");
            // North is up at the point.
            if (far == 0.0) check(near(north[0], 0.0, 1e-6) && near(east[1], 0.0, 2e-5), name + "north up: " + std::to_string(north[0]));
        }
        // Past 1000 km nothing.
        check(!geo.geo_point(a.tile_x + 500, a.tile_z, 0.0, 0.0) && !geo.geo_point(a.tile_x, a.tile_z - 14800, 0.0, 0.0), name + "nothing 1000 km away");
        check(!geo.route_position(a.latitude > 0 ? a.latitude - 12.0 : a.latitude + 12.0, a.longitude) && !geo.route_position(-a.latitude, a.longitude - 100.0 < -180.0 ? a.longitude + 100.0 : a.longitude - 100.0),
              name + "nor there");
    }
    // Across 180 degrees: a place just past it is beside, not round the world.
    const RouteGeo edge(GeoAnchor{.latitude = 66.0, .longitude = 179.99});
    const auto over = edge.route_position(66.0, -179.99);
    check(over && near(metres(*over)[0], 0.02 * degree_metres(66.0)[1], 0.5), "across 180 degrees");
    const auto past = edge.geo_point(2, 0, 0.0, 0.0);
    check(past && past->longitude < -179.8, "and from there back");
    // The tiles about 0, 0.
    const RouteGeo zero(GeoAnchor{.latitude = 50.45, .longitude = 30.52});
    for (const auto& [x, tile] : {std::pair{-1025.0, -1}, std::pair{-1023.0, 0}, std::pair{1023.0, 0}, std::pair{1025.0, 1}}) {
        const auto g = zero.geo_point(0, 0, x, 0.0);
        const auto p = zero.route_position(g->latitude, g->longitude);
        check(p && p->tile_x == tile && p->tile_z == 0 && near(metres(*p)[0], x, 1e-6), "either side of a tile's edge");
    }
}

void msts_map() {
    // No point of its own, or one that is no good: MSTS's map to the bit.
    for (const auto& geo : {RouteGeo{}, RouteGeo(std::nullopt), RouteGeo(GeoAnchor{.latitude = 89.0}), RouteGeo(GeoAnchor{.latitude = std::nan(""), .longitude = 1.0})}) {
        check(!geo.anchor(), "no point of its own");
        const auto a = geo.route_position(53.76, 87.13), b = msts_route_position(53.76, 87.13);
        check(a && b && a->tile_x == b->tile_x && a->tile_z == b->tile_z && a->x == b->x && a->z == b->z, "MSTS's place");
        const auto c = geo.geo_point(a->tile_x, a->tile_z, 10.0, 20.0), d = msts_geo_point(a->tile_x, a->tile_z, 10.0, 20.0);
        check(c && d && c->latitude == d->latitude && c->longitude == d->longitude, "and back");
        check(!geo.geo_point(0, 0, 0.0, 0.0), "tile 0, 0 is off it");
    }
    check(RouteGeo{} == RouteGeo(std::nullopt) && !(RouteGeo{} == RouteGeo(GeoAnchor{.latitude = 1.0})), "compared by the point");
}

void route_file() {
    RouteDefinition route;
    route.route_id = "Test";
    route.name = "Test";
    route.start = RoutePosition{.tile_x = 0, .tile_z = 0};
    const std::vector<std::string> others{"Overhead ( 1 )"};
    const auto plain = route_file_text(route, others);
    check(plain.find("ORTSGeoAnchor") == std::string::npos, "no point: no block");
    route.geo_anchor = GeoAnchor{.tile_x = -3, .tile_z = 12, .x = 100.25, .z = -7.0, .latitude = 50.451234567890123, .longitude = -34.300000000000004};
    const auto text = route_file_text(route, others);
    const auto back = parse_route_definition(text);
    check(back.ok() && back.geo_anchor == route.geo_anchor && back.start && back.route_id == "Test", "the block written and read to the last figure: " + text);
    // Nothing else of the file moves, and the block is not one of "the others".
    std::string without;
    for (std::size_t at = 0; at < text.size();) {
        const auto end = text.find('\n', at) + 1;
        if (const auto line = text.substr(at, end - at); line.find("ORTSGeoAnchor") == std::string::npos) without += line;
        at = end;
    }
    check(without == plain, "only its line more");
    std::string error;
    check(route_file_other_blocks(text, &error) == route_file_other_blocks(plain, &error), "not among the other blocks " + error);
    // Blocks that are no good: MSTS's map, the rest of the file read on.
    for (const std::string bad : {"0 0 0 0 50.45", "0 0 0 0 99 34", "a 0 0 0 55 34", "", "0 0 0 0 ( 1 ) 55"}) {
        const auto d = parse_route_definition("SIMISA@@@@@@@@@@JINX0r1t______\nTr_RouteFile ( RouteID ( A ) ORTSGeoAnchor ( " + bad + " ) Name ( \"B\" ) RouteStart ( 5 6 1 2 ) )");
        check(d.ok() && !d.geo_anchor && d.name == "B" && d.start && d.start->tile_z == 6, "a wrong block left out: " + bad + " " + d.error);
    }
}

} // namespace

int main() {
    epsg_example();
    own_point();
    msts_map();
    route_file();
    if (failures) std::cerr << failures << " checks failed\n";
    else std::cout << "route geo: ok\n";
    return failures ? 1 : 0;
}

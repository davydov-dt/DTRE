// The engineer's walking rules without a cab or a route (viewer/src/walk_rules.cpp):
// - doorway_out: the way out through a cab's outer door, by its rooms
//   (InteriorAreas). The M62's cab.sd as it is written: DOOR_D's floor runs
//   across the whole vestibule of cab 2 (its middle by the car's middle: the
//   old "along the car" rule put him into cab 2's nose, on the ground under
//   it), DOOR_C5 and DOOR_C10 say MACHINE EXTERIOR but lead from the
//   vestibules into the engine room (opened, a step through them put him
//   beside the body or under cab 2; testers 2026-12-13).
// - see_through_for_walking: a world object's primitive he walks through
//   (trees' and bushes' crossed cards, grass), by its shader and texture.
#include <cmath>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

#include "../viewer/src/walk_rules.hpp"

namespace {

using namespace openrts;
using namespace openrts::viewer;

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

bool close_to(const float a, const float b, const float tolerance = 0.01f) { return std::abs(a - b) <= tolerance; }

formats::CabArea area(const char* name, const float x1, const float z1, const float x2, const float z2) {
    formats::CabArea a;
    a.name = name;
    a.x1 = x1;
    a.z1 = z1;
    a.x2 = x2;
    a.z2 = z2;
    return a;
}

formats::CabDoor door(const char* name, const char* from, const char* to, const std::array<float, 3> a, const std::array<float, 3> b) {
    formats::CabDoor d;
    d.name = name;
    d.from = from;
    d.to = to;
    d.plane.a = a;
    d.plane.b = b;
    return d;
}

bool same(const glm::vec3& a, const glm::vec3& b) { return close_to(a.x, b.x, 1e-4f) && close_to(a.y, b.y, 1e-4f) && close_to(a.z, b.z, 1e-4f); }

void doorways() {
    // mdd_M62-Alias/Cab/cab.sd's rooms and doors.
    const std::vector<formats::CabArea> m62{area("CABIN1", -1.428f, 8.061f, 1.447f, 6.541f),
                                            area("MACHINE", -1.428f, 6.541f, 1.447f, -6.551f),
                                            area("CABIN2", -1.428f, -6.551f, 1.447f, -8.071f)};
    const glm::vec3 right{1.0f, 0.0f, 0.0f}, left{-1.0f, 0.0f, 0.0f}, back{0.0f, 0.0f, -1.0f};

    // Across the vestibule of cab 2, 6 cm past the right side: out to the
    // right, its middle 1.38 m in from that side.
    const auto d = doorway_out(m62, door("DOOR_D", "MACHINE", "EXTERIOR", {-1.366f, 1.7f, -6.143f}, {1.508f, 1.7f, -6.434f}));
    check(same(d.out, right), "M62 DOOR_D: out to the right, not into cab 2");
    check(d.way_out && close_to(d.edge_exit, 0.0f), "M62 DOOR_D: a way out");
    check(close_to(d.exit, 1.377f), "M62 DOOR_D: 1.38 m from its middle to the side (" + std::to_string(d.exit) + ")");

    // A side door of the vestibule of cab 1: its floor through the side.
    const auto b = doorway_out(m62, door("DOOR_B", "MACHINE", "EXTERIOR", {-1.509f, 1.7f, 6.419f}, {-1.177f, 1.7f, 6.171f}));
    check(same(b.out, left) && b.way_out && close_to(b.edge_exit, 0.0f), "M62 DOOR_B: out to the left");

    // The engine room's doors labelled EXTERIOR: no way out.
    const auto c10 = doorway_out(m62, door("DOOR_C10", "MACHINE", "EXTERIOR", {-0.131f, 1.7f, -5.741f}, {0.201f, 1.7f, -6.058f}));
    check(!c10.way_out, "M62 DOOR_C10: no way out (" + std::to_string(c10.edge_exit) + " m to the side)");
    check(close_to(c10.edge_exit, 1.247f), "M62 DOOR_C10: 1.25 m from its floor to the side");
    const auto c5 = doorway_out(m62, door("DOOR_C5", "MACHINE", "EXTERIOR", {-0.751f, 1.7f, 4.698f}, {-0.515f, 1.7f, 4.451f}));
    check(!c5.way_out, "M62 DOOR_C5: no way out (" + std::to_string(c5.edge_exit) + " m to the side)");

    // Through two rooms: from the corridor's end the way back runs through
    // MACHINE and CABIN2 (0.49 + 1.52 m), more than to the side.
    check(close_to(c10.exit, 1.413f) && same(c10.out, right), "M62 DOOR_C10: the side nearer than the car's end");

    // A salon's door whose floor stays 0.1 m inside its room: out across
    // its side, near enough.
    const std::vector<formats::CabArea> salon{area("SALON", -1.5f, 10.0f, 1.5f, -10.0f)};
    const auto s = doorway_out(salon, door("DOOR1", "SALON", "EXTERIOR", {-1.4f, 1.0f, 2.0f}, {-1.2f, 1.0f, 3.0f}));
    check(same(s.out, left) && s.way_out && close_to(s.edge_exit, 0.101f), "salon door: out across the side, 0.1 m");

    // Without rooms: the old rule (across the side off the middle, else
    // along the car), always a way out.
    const auto none = doorway_out({}, door("DOOR_D", "MACHINE", "EXTERIOR", {-1.366f, 1.7f, -6.143f}, {1.508f, 1.7f, -6.434f}));
    check(same(none.out, back) && none.way_out, "no rooms: along the car for a door by the middle");

    // A door with only its Position, outside the rooms already.
    formats::CabDoor point;
    point.from = "MACHINE";
    point.to = "EXTERIOR";
    point.position = {1.6f, 2.7f, 3.0f};
    point.has_position = true;
    const auto p = doorway_out(m62, point);
    check(same(p.out, right) && p.way_out && close_to(p.exit, 0.0f), "door by its Position: out to the right");

    // Equally near both ways: the old rule's way is kept.
    const std::vector<formats::CabArea> box{area("ROOM", -1.0f, 1.0f, 1.0f, -1.0f)};
    const auto tie = doorway_out(box, door("D", "ROOM", "EXTERIOR", {-1.1f, 1.0f, 0.5f}, {1.1f, 1.0f, 1.1f}));
    check(same(tie.out, glm::vec3{0.0f, 0.0f, 1.0f}) && tie.way_out, "a tie keeps the old rule's way");
}

std::vector<std::uint8_t> texture(const std::uint32_t size, const std::uint8_t alpha, const std::uint32_t clear_columns = 0) {
    std::vector<std::uint8_t> rgba(static_cast<std::size_t>(size) * size * 4, 200);
    for (std::uint32_t y = 0; y < size; ++y) {
        for (std::uint32_t x = 0; x < size; ++x) rgba[(static_cast<std::size_t>(y) * size + x) * 4 + 3] = x < clear_columns ? 0 : alpha;
    }
    return rgba;
}

void see_through() {
    // The texture's whole square in two triangles (64 x 64 texels: 136
    // points a triangle).
    const std::vector<float> square{0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f};
    constexpr std::uint32_t n = 64;
    const auto opaque = texture(n, 255);
    const auto clear = texture(n, 0);
    const auto mostly = texture(n, 255, 3); // a house's: about 0.95 kept
    const auto card = texture(n, 255, 38);  // a tree's card: about 0.4 kept
    const auto glass = texture(n, 128);
    const auto dense = texture(n, 240);

    check(!see_through_for_walking("BlendATexDiff", true, square, n, n, opaque), "an opaque cut-out: a surface");
    check(!see_through_for_walking("BlendATexDiff", true, square, n, n, mostly), "a house's cut-out (0.95 kept): a surface");
    check(see_through_for_walking("BlendATexDiff", true, square, n, n, card), "a tree's card (0.4 kept): walked through");
    check(see_through_for_walking("BLENDATEX", true, square, n, n, clear), "the shader's name in any case");
    check(!see_through_for_walking("TexDiff", true, square, n, n, clear), "an opaque shader: a surface whatever its alpha");
    check(see_through_for_walking("BlendATexDiff", false, square, n, n, glass), "blended, alpha 128: walked through");
    check(!see_through_for_walking("BlendATexDiff", false, square, n, n, dense), "blended, alpha 240: a surface");
    check(!see_through_for_walking("BlendATexDiff", true, square, 0, 0, {}), "no texture: a surface");
    check(!see_through_for_walking("BlendATexDiff", true, {}, n, n, clear), "no triangle: a surface");
}

} // namespace

int main() {
    doorways();
    see_through();
    if (failures != 0) {
        std::cerr << failures << " check(s) failed\n";
        return 1;
    }
    std::cout << "walk rules: ok\n";
    return 0;
}

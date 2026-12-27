// A locomotive with a cab at each end in one cab shape (the ЭП20: headlight
// switches 25 and 225, both on H and G, CHECKDISTANCEONPRESS, 2 m): a key
// works the desk the engineer is at, the other end's switch stays
// (LegacyCab::key, key_reaches). The cab and its DLL's answers are made up here.
#include <functional>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <glm/vec3.hpp>

#include <openrts/dllhost/protocol.hpp>
#include <openrts/formats/cab_description.hpp>

#include "../viewer/src/legacy_cab.hpp"

using namespace openrts;
using namespace openrts::viewer;

namespace {

int failures = 0;

void check(const bool ok, const std::string& what) {
    if (ok) return;
    std::cerr << "FAIL: " << what << '\n';
    ++failures;
}

formats::CabSwitch control(const std::uint32_t id, const float z, const std::uint32_t flags, std::vector<std::string> keys,
                           const std::uint32_t states) {
    formats::CabSwitch out;
    out.id = id;
    out.name = "SWITCH" + std::to_string(id);
    out.position = {0.0f, 2.4f, z};
    out.radius = 2.0f;
    out.num_states = states;
    out.flags = flags;
    out.keys = std::move(keys);
    return out;
}

} // namespace

int main() {
    constexpr std::uint32_t light = 25, light_rear = 225, horn = 26, horn_rear = 226, wipers = 30;
    formats::CabDescription cab;
    cab.switches.push_back(control(light, -10.0f, formats::cab_check_distance, {"H", "G"}, 3));
    cab.switches.push_back(control(light_rear, 10.0f, formats::cab_check_distance, {"H", "G"}, 3));
    cab.switches.push_back(control(horn, -10.0f, formats::cab_check_distance | formats::cab_non_fixed, {"B"}, 2));
    cab.switches.push_back(control(horn_rear, 10.0f, formats::cab_check_distance | formats::cab_non_fixed, {"B"}, 2));
    cab.switches.push_back(control(wipers, 10.0f, 0, {"V"}, 2)); // without the flag: from anywhere

    dllhost::CarOutput output;
    output.switches.resize(227);
    for (const auto& s : cab.switches) output.switches[s.id].flags = s.flags;
    const auto keys = LegacyCab::remote({.output = [&](std::size_t) { return &output; },
                                         .cab = [&](std::size_t) { return &cab; },
                                         .operate =
                                             [&](std::size_t, const std::uint32_t id, const std::uint32_t state) {
                                                 output.switches[id].set_state = output.switches[id].state = state;
                                             },
                                         .drag = [](std::size_t, std::uint32_t, float, bool) {}},
                                        0);
    keys->set_keyboard(true);
    const auto at = [&](const std::uint32_t id) { return output.switches[id].set_state; };
    const auto send = [&](const char* key, const bool down, const std::optional<glm::vec3>& eye) {
        keys->key({.key = parse_cab_key(key).key, .down = down}, eye);
    };
    const auto press = [&](const char* key, const std::optional<glm::vec3>& eye) {
        send(key, true, eye);
        send(key, false, eye);
    };
    const glm::vec3 front{0.6f, 3.2f, -9.3f}, rear{-0.6f, 3.2f, 9.3f}, engine_room{0.0f, 3.2f, 0.0f};

    press("H", front);
    press("H", front);
    check(at(light) == 2 && at(light_rear) == 0, "H at the front desk: the front headlight only");
    press("G", front);
    press("G", front);
    check(at(light) == 0 && at(light_rear) == 0, "G at the front desk: put out, nothing left burning at the other end");
    press("H", rear);
    check(at(light) == 0 && at(light_rear) == 1, "H at the rear desk: the rear headlight only");
    press("G", front);
    check(at(light_rear) == 1, "G at the front desk: the rear headlight stays as its own desk has it");
    press("G", rear);
    check(at(light_rear) == 0, "G at the rear desk: the rear headlight out");
    press("H", engine_room);
    check(at(light) == 0 && at(light_rear) == 0, "H between the desks: neither");

    // The horn: pressed at a desk, let go from anywhere.
    send("B", true, front);
    check(at(horn) == 1 && at(horn_rear) == 0, "B at the front desk: the front horn only");
    send("B", false, rear);
    for (int i = 0; i < 60; ++i) keys->return_released(1.0f / 60.0f);
    check(at(horn) == 0 && at(horn_rear) == 0, "B let go after he moved: the horn is quiet");

    press("V", front);
    check(at(wipers) == 1, "a switch without CHECKDISTANCEONPRESS: from anywhere");

    // No 3-D cab: no place to measure from, the key works what it is bound to.
    check(key_reaches(cab.switches[0], std::nullopt) && key_reaches(cab.switches[1], std::nullopt), "no 3-D cab: every switch within reach");
    check(key_reaches(cab.switches[0], front) && !key_reaches(cab.switches[1], front), "the front desk: its own switch within reach");

    std::cout << (failures ? "cab keys: FAILED\n" : "cab keys: passed\n");
    return failures ? 1 : 0;
}

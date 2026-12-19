// The track retarders' sound (viewer/src/retarder_sounds.hpp): RTS's
// triggers 1..6 and openRTS's 7 from the setting and the cars braked, the
// cars a retarder brakes and its variables, and openRTS's own script: its
// loop while a car is braked, its release once let go to 0.
#include <cmath>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include <openrts/audio/audio_engine.hpp>
#include <openrts/audio/sound_instance.hpp>
#include <openrts/formats/object_index.hpp>
#include <openrts/formats/sound.hpp>
#include <openrts/simulation/retarders.hpp>
#include <openrts/simulation/train.hpp>

#include "../viewer/src/retarder_sounds.hpp"

namespace {

using namespace openrts;

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

std::string list(const std::vector<std::uint32_t>& codes) {
    std::string out;
    for (const auto code : codes) out += std::to_string(code) + ' ';
    return out;
}

void test_triggers() {
    viewer::RetarderTriggerState state;
    std::vector<std::uint32_t> out;
    viewer::RetarderHearing now;
    now.setting = 40.0f;
    viewer::retarder_triggers(state, now, 0.016f, out);
    check(out == std::vector<std::uint32_t>{1, 3}, "set up: rises (1), changing (3); got " + list(out));
    out.clear();
    now.setting = 60.0f;
    viewer::retarder_triggers(state, now, 0.016f, out);
    check(out == std::vector<std::uint32_t>{1}, "rising on: 1 alone; got " + list(out));
    out.clear();
    viewer::retarder_triggers(state, now, 0.2f, out);
    check(out.empty(), "unchanged 0.2 s: nothing yet");
    viewer::retarder_triggers(state, now, 0.1f, out);
    check(out == std::vector<std::uint32_t>{4}, "a quarter second still: stopped (4); got " + list(out));
    out.clear();
    now.braked = 2;
    viewer::retarder_triggers(state, now, 0.016f, out);
    check(out == std::vector<std::uint32_t>{5}, "the first car braked: 5; got " + list(out));
    out.clear();
    now.braked = 1;
    viewer::retarder_triggers(state, now, 0.016f, out);
    check(out.empty(), "one of two let go: nothing");
    now.braked = 0;
    now.setting = 0.0f;
    viewer::retarder_triggers(state, now, 0.016f, out);
    check(out == std::vector<std::uint32_t>{2, 3, viewer::retarder_released_trigger, 6},
          "let go to 0 with the last car: falls (2), changing (3), released (7), no car (6); got " + list(out));
}

formats::RouteRetarder retarder_at(const std::uint32_t id, const double z, const float max, const float initial) {
    formats::RouteRetarder r;
    r.id = id;
    r.position = formats::RoutePosition{.tile_x = 0, .tile_z = 0, .x = 0.0, .y = 0.0, .z = z};
    r.min_force = 0.0f;
    r.max_force = max;
    r.points.push_back({.radius = 10.0f, .decline = 5000.0f});
    r.initial.push_back(initial);
    return r;
}

void test_hearing() {
    auto network = simulation::straight_test_track(1000.0);
    check(network != nullptr, "test track");
    if (!network) return;
    formats::RouteRetarders route;
    route.retarders.push_back(retarder_at(5, 300.0, 50000.0f, 60.0f));
    route.retarders.push_back(retarder_at(6, 700.0, 50000.0f, 0.0f));
    const auto built = simulation::Retarders::build(route, *network);
    const auto& retarders = *built;
    const auto* point = retarders.point(5, 0);
    check(point && point->placed, "placed");
    if (!point) return;
    const std::uint32_t node = point->node;
    const std::vector<viewer::RetarderCar> cars{
        {.node = node, .offset = 305.0, .speed = 2.0f},
        {.node = node, .offset = 292.0, .speed = 3.0f},
        {.node = node, .offset = 400.0, .speed = 5.0f},
    };
    const auto heard = viewer::hear_retarder(retarders, retarders.retarders()[0], cars);
    check(heard.setting == 60.0f && std::abs(heard.set_force - 30000.0f) < 1.0f, "its setting and set force");
    check(heard.braked == 2, "two cars within its reach braked, the third not: " + std::to_string(heard.braked));
    check(heard.speed == 3.0f && std::abs(heard.car_force - 30000.0f) < 1.0f, "the fastest braked car's speed and force");
    // 5000 N/m less past its 10 m: at 13 m 15 kN, half its 30 kN.
    const std::vector<viewer::RetarderCar> edge{{.node = node, .offset = 313.0, .speed = 2.0f}, {.node = node, .offset = 315.0, .speed = 2.0f}};
    check(viewer::hear_retarder(retarders, retarders.retarders()[0], edge).braked == 2, "RTS's: any force brakes");
    check(viewer::hear_retarder(retarders, retarders.retarders()[0], edge, viewer::own_script_braked_share).braked == 1,
          "openRTS's script: at least half the force");
    const auto idle = viewer::hear_retarder(retarders, retarders.retarders()[1], cars);
    check(idle.braked == 0 && idle.set_force == 0.0f, "one at 0 % brakes none");
}

void test_own_script() {
    auto script = std::make_shared<formats::SoundScript>(formats::parse_sound_script(viewer::default_retarder_script()));
    check(script->ok(), "openRTS's retarder script reads: " + script->error);
    const auto* group = script->select_group(formats::SoundOwner::world);
    check(group != nullptr && group->streams.size() == 2, "a world object's group, two streams");
    if (!group) return;
    auto clip = std::make_shared<audio::AudioClip>();
    clip->channels = 1;
    clip->sample_rate = 22050;
    clip->frames = 22050;
    for (std::uint64_t i = 0; i < clip->frames; ++i)
        clip->samples.push_back(0.3f * static_cast<float>(std::sin(2.0 * 3.14159265 * 2100.0 * static_cast<double>(i) / 22050.0)));
    std::vector<std::string> asked;
    audio::SoundInstance sound(script, *group, formats::SoundOwner::world,
                               [&](const std::string& name) -> std::shared_ptr<const audio::AudioClip> {
                                   asked.push_back(name);
                                   return clip;
                               },
                               1);
    audio::AudioEngine engine({.device = false, .channels = 2, .sample_rate = 22050});
    engine.set_listener({0, 0, 0}, {0, 0, 1});
    std::vector<float> mix(2 * 2205);
    const auto run = [&](std::vector<std::uint32_t> codes, const float speed) {
        audio::SoundInputs inputs{.camera = audio::SoundCamera::external, .position = {0, 0, 20}};
        inputs[formats::SoundVariable::distance] = 20.0f;
        inputs[formats::SoundVariable::speed] = speed;
        inputs.fades_with_distance = true;
        inputs.discrete = codes;
        sound.update(0.1f, inputs, engine);
        engine.render(mix.data(), 2205);
        engine.update();
    };
    run({}, 0.0f);
    check(engine.active_voices() == 0, "nothing before a car is braked");
    run({5}, 2.0f);
    check(engine.active_voices() == 1 && !asked.empty() && asked.back() == "retarder_brake.wav", "a car braked: the squeal's loop");
    run({}, 2.0f);
    check(engine.audible_voices() == 1, "heard while the car rolls through");
    run({}, 0.0f);
    check(engine.audible_voices() == 0, "silent while the car stands in it");
    run({6}, 0.0f);
    for (int i = 0; i < 12; ++i) run({}, 0.0f);
    check(engine.active_voices() == 0, "the last car let go: the loop ends");
    run({viewer::retarder_released_trigger}, 0.0f);
    check(engine.active_voices() == 1 && asked.back() == "retarder_release.wav", "let go to 0: the release once");
}

} // namespace

int main() {
    test_triggers();
    test_hearing();
    test_own_script();
    if (failures != 0) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    std::cout << "retarder sounds: all checks passed\n";
    return 0;
}

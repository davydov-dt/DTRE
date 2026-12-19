// Road cars at a lit level crossing (viewer/src/road_crossing.cpp): one car
// driven up to a crossing as RoadTraffic::move does, with no car ahead and no
// curves, at the routes' usual 20-25 m/s and RTS's default deceleration of
// 1 m/s² as well as brisker ones. In the approach mode a car that can stop
// when the lights come on stops before the rails and stays while the
// barriers close; one that cannot passes before they close. RTS's rule holds
// every car up to 2 m past its line. The frame rate must not change that.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <iostream>
#include <string>
#include <tuple>

#include "../viewer/src/road_crossing.hpp"

namespace {

using namespace openrts::viewer;

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

constexpr std::uint32_t item = 7;
constexpr double crossing_at = 400.0;
constexpr float half_width = 6.0f;
constexpr double entry = crossing_at - half_width;
constexpr double exit_edge = crossing_at + half_width;
constexpr double approach_line = entry - 10.0; // 384 m
constexpr double rts_line = crossing_at - 10.0; // 390 m
constexpr float car_length = 4.5f;

struct Run {
    bool passed = false;        // its rear left the crossing
    int entered_state = -1;     // the crossing's state when its front reached the edge
    float entered_speed = 0.0f; // m/s then
    double along = 0.0;         // its front at the end
    float speed = 0.0f;         // m/s at the end
    RoadCrossingChoice choice;
};

// The car starts at 0 m at `kmh`; the lights come on when its front reaches
// `lit_at` m, the barriers close 14 s later and the crossing opens
// `open_after` s after the lights (never when negative).
Run drive(const float kmh, const float deceleration, const double lit_at, const float fps, const bool rts,
          const double open_after = -1.0) {
    Run run;
    const float cruise = kmh / 3.6f;
    const float elapsed = 1.0f / fps;
    double along = 0.0;
    float speed = cruise;
    double lit_time = -1.0;
    for (double time = 0.0; time < 240.0; time += elapsed) {
        if (lit_time < 0.0 && along >= lit_at) lit_time = time;
        std::uint8_t state = 0;
        if (lit_time >= 0.0) {
            state = time - lit_time >= 14.0 ? 2 : 1;
            if (open_after >= 0.0 && time - lit_time >= open_after) state = 0;
        }
        RoadCarObstacle obstacle{.target = cruise};
        const auto hold = road_crossing_hold({.along = along, .length = car_length, .speed = speed, .deceleration = deceleration},
                                             run.choice,
                                             {.item = item, .at = crossing_at, .half_width = half_width, .state = state}, rts);
        weigh_crossing_hold(obstacle, hold, speed, rts);
        speed = road_car_speed(speed, obstacle, 0.5f, deceleration, elapsed);
        const double before = along;
        along += static_cast<double>(speed) * elapsed;
        if (before <= entry && along > entry) {
            run.entered_state = state;
            run.entered_speed = speed;
        }
        if (along - car_length > exit_edge + 20.0) {
            run.passed = true;
            break;
        }
    }
    run.along = along;
    run.speed = speed;
    return run;
}

std::string label(const char* mode, const float kmh, const float deceleration, const double lit_at, const float fps) {
    char text[160];
    std::snprintf(text, sizeof text, "%s, %.0f km/h, %.1f m/s2, lit at %.0f m, %.0f fps", mode, kmh, deceleration, lit_at, fps);
    return text;
}

void test_approach_mode() {
    for (const float fps : {30.0f, 60.0f, 144.0f}) {
        // Room to stop: it stands at the stop line (or just past it), never
        // on the rails, and the closing barriers do not change its mind.
        for (const auto [kmh, deceleration, lit_before] :
             {std::tuple{72.0f, 1.0f, 250.0}, std::tuple{90.0f, 1.0f, 350.0}, std::tuple{60.0f, 3.0f, 150.0},
              std::tuple{30.0f, 4.0f, 20.0}}) {
            const double lit_at = approach_line - lit_before;
            const auto what = label("approach", kmh, deceleration, lit_at, fps);
            const auto run = drive(kmh, deceleration, lit_at, fps, false);
            check(!run.passed && run.entered_state < 0, what + ": the car stops for the lights");
            check(run.speed == 0.0f, what + ": it stands still");
            check(run.along <= entry - 1.0 + 1.0e-6 && run.along >= approach_line - 2.0,
                  what + ": at the stop line, before the rails (" + std::to_string(run.along) + " m)");
            check(run.choice.stops == item && run.choice.passes == 0, what + ": it decided to stop");
        }
        // Too close when the lights came on (200 m to stop from 72 km/h at
        // 1 m/s², 100 m left; 46 m from 60 km/h at 3 m/s², 15 m left): it
        // passes at its speed, before the barriers close.
        for (const auto [kmh, deceleration, lit_before] : {std::tuple{72.0f, 1.0f, 100.0}, std::tuple{60.0f, 3.0f, 15.0}}) {
            const double lit_at = approach_line - lit_before;
            const auto what = label("approach", kmh, deceleration, lit_at, fps);
            const auto run = drive(kmh, deceleration, lit_at, fps, false);
            check(run.passed && run.entered_state == 1, what + ": the car passes under the lights");
            check(std::abs(run.entered_speed - kmh / 3.6f) < 0.01f, what + ": without braking");
            check(run.choice.passes == item && run.choice.stops == 0, what + ": it decided to pass");
        }
        // Stopped at the line, then the crossing opens: it drives on.
        {
            const double lit_at = approach_line - 250.0;
            const auto what = label("approach", 72.0f, 1.0f, lit_at, fps) + ", open after 60 s";
            const auto run = drive(72.0f, 1.0f, lit_at, fps, false, 60.0);
            check(run.passed && run.entered_state == 0, what + ": the car goes once the crossing is open");
            check(run.choice.stops == 0 && run.choice.passes == 0, what + ": the choice is forgotten");
        }
    }
}

void test_rts_mode() {
    for (const float fps : {30.0f, 60.0f, 144.0f}) {
        // RTS's cars look 100 m ahead and brake at 1 m/s²: from 72 km/h they
        // reach the line still moving and stop there at once, up to 2 m past.
        for (const double lit_at : {rts_line - 300.0, rts_line - 1.0}) {
            const auto what = label("RTS", 72.0f, 1.0f, lit_at, fps);
            const auto run = drive(72.0f, 1.0f, lit_at, fps, true);
            check(!run.passed && run.speed == 0.0f, what + ": the car stops for the lights");
            check(run.along >= rts_line - 1.0e-6 && run.along < rts_line + 2.0,
                  what + ": within 2 m past RTS's line (" + std::to_string(run.along) + " m)");
            check(run.choice.passes == 0 && run.choice.stops == 0, what + ": RTS's rule makes no choice");
        }
        // More than 2 m past the line when the lights come on: it drives on.
        {
            const auto what = label("RTS", 72.0f, 1.0f, rts_line + 3.0, fps);
            const auto run = drive(72.0f, 1.0f, rts_line + 3.0, fps, true);
            check(run.passed && run.entered_state == 1, what + ": the car drives on");
        }
    }
}

} // namespace

int main() {
    test_approach_mode();
    test_rts_mode();
    if (failures != 0) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    std::cout << "road crossing: cars stop for the lights when they can, pass when they could not\n";
    return 0;
}

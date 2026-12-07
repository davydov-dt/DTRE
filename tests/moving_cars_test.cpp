// The trains' cars' moves frame to frame (renderer::MovingCars, 2026-12-05):
// a point on a car taken back to where it was the last frame, a car new this
// frame or one put elsewhere not moved, the nearest cars kept, the box found.
#include <cmath>
#include <iostream>
#include <string>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>

#include <openrts/renderer/moving_cars.hpp>

namespace {

using openrts::renderer::MovingBox;
using openrts::renderer::MovingCar;
using openrts::renderer::MovingCars;

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        ++failures;
        std::cout << "FAIL: " << what << '\n';
    }
}

bool close_to(const glm::vec3& a, const glm::vec3& b, const float within = 1e-3f) { return glm::length(a - b) <= within; }

glm::mat4 placed(const glm::vec3& at, const float heading) {
    return glm::rotate(glm::translate(glm::mat4{1.0f}, at), heading, glm::vec3{0.0f, 1.0f, 0.0f});
}

MovingCar car(const std::uint64_t key, const glm::mat4& transform) {
    return {.key = key, .transform = transform, .low = {-1.5f, 0.0f, -12.0f}, .high = {1.5f, 4.5f, 12.0f}};
}

// As the shaders do: the box holding the point, its last place.
const MovingBox* box_of(const std::span<const MovingBox> boxes, const glm::vec3& point) {
    for (const auto& box : boxes) {
        const glm::vec3 local{box.to_local * glm::vec4{point, 1.0f}};
        if (glm::all(glm::greaterThanEqual(local, glm::vec3(box.low))) && glm::all(glm::lessThanEqual(local, glm::vec3(box.high))))
            return &box;
    }
    return nullptr;
}

} // namespace

int main() {
    MovingCars cars;
    const glm::vec3 eye{0.0f, 2.0f, 0.0f};

    // The first frame: nothing moved yet.
    const auto then = placed({10.0f, 0.0f, 100.0f}, 0.30f);
    std::vector<MovingCar> frame{car(7, then)};
    cars.update(frame, eye);
    check(cars.boxes().size() == 1, "one box");
    check(cars.boxes()[0].to_previous == glm::mat4{1.0f}, "a new car: no move");

    // The next: it ran 1.4 m on and turned a little; a point on its side
    // goes back to where that point was.
    const auto now = placed({10.5f, 0.0f, 101.3f}, 0.31f);
    frame = {car(7, now)};
    cars.update(frame, eye);
    const glm::vec3 on_car{1.5f, 2.0f, -6.0f};
    const glm::vec3 point_now{now * glm::vec4{on_car, 1.0f}};
    const glm::vec3 point_then{then * glm::vec4{on_car, 1.0f}};
    const auto* box = box_of(cars.boxes(), point_now);
    check(box != nullptr, "the point is in its car's box");
    if (box) check(close_to(glm::vec3{box->to_previous * glm::vec4{point_now, 1.0f}}, point_then), "taken back to its last place");
    check(box_of(cars.boxes(), point_now + glm::vec3{0.0f, 10.0f, 0.0f}) == nullptr, "a point above the car: in no box");
    // The margin: a point just off its side still is.
    check(box_of(cars.boxes(), glm::vec3{now * glm::vec4{1.7f, 2.0f, 0.0f, 1.0f}}) != nullptr, "within the margin");

    // Put elsewhere (a jump of 300 m): no move.
    frame = {car(7, placed({310.0f, 0.0f, 101.0f}, 0.31f))};
    cars.update(frame, eye);
    check(cars.boxes()[0].to_previous == glm::mat4{1.0f}, "a jump: no move");

    // Two cars: each its own move; the nearer first.
    const auto a0 = placed({0.0f, 0.0f, 50.0f}, 0.0f), b0 = placed({0.0f, 0.0f, 400.0f}, 0.0f);
    cars.reset();
    frame = {car(1, b0), car(2, a0)};
    cars.update(frame, eye);
    const auto a1 = placed({0.0f, 0.0f, 52.0f}, 0.0f), b1 = placed({0.0f, 0.0f, 399.0f}, 0.0f);
    frame = {car(1, b1), car(2, a1)};
    cars.update(frame, eye);
    check(cars.boxes().size() == 2, "two boxes");
    check(close_to(glm::vec3(cars.boxes()[0].to_local[3]), glm::vec3{0.0f, 0.0f, -52.0f}), "the nearer car first");
    const glm::vec3 on_b{b1 * glm::vec4{0.0f, 1.0f, 0.0f, 1.0f}};
    const auto* box_b = box_of(cars.boxes(), on_b);
    check(box_b && close_to(glm::vec3{box_b->to_previous * glm::vec4{on_b, 1.0f}}, on_b + glm::vec3{0.0f, 0.0f, 1.0f}), "the other car's own move");

    // Beyond the reach: none.
    frame = {car(3, placed({0.0f, 0.0f, MovingCars::reach + 100.0f}, 0.0f))};
    cars.update(frame, eye);
    check(cars.boxes().empty(), "too far: no box");

    // No more than `most`, the nearest.
    frame.clear();
    for (std::uint64_t k = 0; k < MovingCars::most + 20; ++k) frame.push_back(car(100 + k, placed({0.0f, 0.0f, 30.0f + 5.0f * float(k)}, 0.0f)));
    cars.update(frame, eye);
    check(cars.boxes().size() == MovingCars::most, "at most the nearest 256");
    check(close_to(glm::vec3(cars.boxes().back().to_local[3]), glm::vec3{0.0f, 0.0f, -(30.0f + 5.0f * float(MovingCars::most - 1))}),
          "the furthest kept is the 256th");

    if (failures == 0) std::cout << "moving cars: all passed\n";
    return failures == 0 ? 0 : 1;
}

// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/mat4x4.hpp>
#include <glm/matrix.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

// The trains' cars as boxes that move (openRTS, 2026-12-05): the screen's
// motion (MotionVectors) and the light the rays throw back kept over the
// frames (SceneEffects, effects/ray_sky_keep) find a train's point in its
// car's box and take it where that car had it the last frame. Before, every
// train's pixels moved as the player's train (or the car he rides in): another
// train running by found no last frame on any of its pixels, and under the
// light thrown back by rays its whole body was grain (the developer, a network
// game's ЭП20 coming up to a platform at night).
namespace openrts::renderer {

// A car of a train as drawn this frame: its key (the same frame to frame),
// its model's place (the matrix it was drawn with) and its model's box in the
// model's space.
struct MovingCar {
    std::uint64_t key{};
    glm::mat4 transform{1.0f};
    glm::vec3 low{0.0f}, high{0.0f};
};

// As the shaders take it (std430, 160 bytes): from route space into the
// car's own, its move since the last frame (this frame's route space to the
// last's: none for a car new this frame), its box with a margin; low.w the
// car's id (its key's bits), high.w its distance from the eye (the boxes
// nearest first).
struct MovingBox {
    glm::mat4 to_local{1.0f};
    glm::mat4 to_previous{1.0f};
    glm::vec4 low{0.0f};
    glm::vec4 high{0.0f};
};
static_assert(sizeof(MovingBox) == 160);

// The buffer the shaders read: this head (16 bytes), then the boxes.
struct MovingBoxesHead {
    std::uint32_t count{};
    std::uint32_t pad[3]{};
};

class MovingCars {
public:
    static constexpr std::size_t most = 256;      // boxes a frame, the nearest
    static constexpr float reach = 2000.0f;        // m from the eye
    static constexpr float margin = 0.3f;          // m round each box
    static constexpr float jump = 50.0f;           // m: a car moved more is put anew, no move
    static constexpr std::size_t buffer_size = sizeof(MovingBoxesHead) + most * sizeof(MovingBox);

    // The frame's cars (once a frame, after they are drawn): each one's move
    // since the last frame by its key.
    void update(const std::span<const MovingCar> cars, const glm::vec3& eye) {
        std::vector<std::pair<float, std::size_t>> nearest;
        nearest.reserve(cars.size());
        for (std::size_t i = 0; i < cars.size(); ++i) {
            const float d = glm::distance(glm::vec3(cars[i].transform[3]), eye);
            if (d <= reach) nearest.emplace_back(d, i);
        }
        std::sort(nearest.begin(), nearest.end());
        if (nearest.size() > most) nearest.resize(most);
        boxes_.clear();
        for (const auto& [d, i] : nearest) {
            const auto& car = cars[i];
            MovingBox box;
            box.to_local = glm::inverse(car.transform);
            if (const auto it = last_.find(car.key);
                it != last_.end() && glm::distance(glm::vec3(it->second[3]), glm::vec3(car.transform[3])) < jump)
                box.to_previous = it->second * box.to_local;
            box.low = glm::vec4(car.low - glm::vec3(margin), 0.0f);
            box.high = glm::vec4(car.high + glm::vec3(margin), d);
            // The car's id for the light kept in the world (its cells in the
            // car's own space, effects/radiance_cache_common): its key's bits,
            // never 0 (the world's).
            const auto id = static_cast<std::uint32_t>(car.key ^ (car.key >> 32)) | 1u;
            std::memcpy(&box.low.w, &id, sizeof(id));
            boxes_.push_back(box);
        }
        last_.clear();
        for (const auto& car : cars) last_[car.key] = car.transform;
    }
    // Forgets the last frame (a cut: nothing moved from it).
    void reset() {
        last_.clear();
        boxes_.clear();
    }
    [[nodiscard]] std::span<const MovingBox> boxes() const noexcept { return boxes_; }

private:
    std::unordered_map<std::uint64_t, glm::mat4> last_;
    std::vector<MovingBox> boxes_;
};

} // namespace openrts::renderer

// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "people_places.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

#include <glm/geometric.hpp>
#include <glm/vec2.hpp>

namespace openrts::viewer {

namespace {

// Over the rail heads: lower is the ground, higher a roof. The low platforms of
// many a route lie at the heads' own height.
constexpr float lowest_platform = -0.15f;
constexpr float highest_platform = 1.45f;
// From the track's axis to the edge: a car is 1.6 m wide each way.
constexpr float nearest_edge = 1.3f;
constexpr float farthest_edge = 3.2f;
constexpr float least_depth = 1.4f; // narrower is no platform to wait on
constexpr float most_depth = 8.0f;
constexpr float level = 0.08f; // one surface: no more between two probes
// Whoever stands: more than half a metre from any edge, clear of all things.
constexpr float edge_room = 0.6f;
constexpr float body_room = 0.38f;
constexpr float head_room = 1.95f;
constexpr float apart = 0.9f;

// A person's own numbers: the same for the same (seed, number, use).
[[nodiscard]] constexpr std::uint64_t mixed(std::uint64_t v) noexcept {
    v += 0x9E3779B97F4A7C15ull;
    v = (v ^ (v >> 30)) * 0xBF58476D1CE4E5B9ull;
    v = (v ^ (v >> 27)) * 0x94D049BB133111EBull;
    return v ^ (v >> 31);
}

class Chance {
public:
    Chance(const std::uint64_t seed, const std::uint64_t what) : state_(mixed(seed ^ mixed(what))) {}
    [[nodiscard]] std::uint64_t bits() noexcept { return state_ = mixed(state_); }
    [[nodiscard]] float share() noexcept { return static_cast<float>(bits() >> 40) / static_cast<float>(1u << 24); }
    [[nodiscard]] float between(const float a, const float b) noexcept { return a + (b - a) * share(); }

private:
    std::uint64_t state_;
};

struct Along {
    glm::vec3 at;      // on the axis
    glm::vec3 forward; // in the plan, unit
};

[[nodiscard]] std::optional<Along> along(const PlatformLine& line, const float s) {
    if (line.axis.size() < 2) return std::nullopt;
    const float clamped = std::clamp(s, 0.0f, static_cast<float>(line.axis.size() - 1));
    const auto k = (std::min)(static_cast<std::size_t>(clamped), line.axis.size() - 2);
    const auto &a = line.axis[k], &b = line.axis[k + 1];
    glm::vec3 forward{b.x - a.x, 0.0f, b.z - a.z};
    const float length = glm::length(forward);
    if (length < 1e-3f) return std::nullopt;
    return Along{a + (b - a) * (clamped - static_cast<float>(k)), forward / length};
}

// To the left of who goes along (+z ahead, +x to the right).
[[nodiscard]] glm::vec3 outward(const glm::vec3& forward, const bool left) {
    return left ? glm::vec3{-forward.z, 0.0f, forward.x} : glm::vec3{forward.z, 0.0f, -forward.x};
}

[[nodiscard]] PlatformEdge::Place probe(const Along& here, const glm::vec3& out, const PlatformGround& ground) {
    PlatformEdge::Place place;
    const auto top_at = [&](const float d, const float low, const float high) {
        const auto p = here.at + out * d;
        return ground.surface(p.x, p.z, low, high);
    };
    for (float d = nearest_edge; d <= farthest_edge; d += 0.1f) {
        const auto top = top_at(d, here.at.y + lowest_platform, here.at.y + highest_platform);
        if (!top) continue;
        // Level from here on: how far.
        float depth = 0.0f, y = *top;
        for (float more = 0.25f; more <= most_depth; more += 0.25f) {
            const auto next = top_at(d + more, y - level, y + level);
            if (!next) break;
            y = *next;
            depth = more;
        }
        // Something narrow by the track (a box, a rail's guard): the platform may follow it.
        if (depth < least_depth) continue;
        place = {.found = true, .from_axis = d, .top = *top, .depth = depth};
        break;
    }
    return place;
}

[[nodiscard]] float turn_to(const glm::vec3& direction) { return std::atan2(direction.x, direction.z); }

} // namespace

bool PlatformEdge::any() const noexcept {
    const auto found = [](const Place& place) { return place.found; };
    return std::any_of(left.begin(), left.end(), found) || std::any_of(right.begin(), right.end(), found);
}

PlatformEdge find_platform_edge(const PlatformLine& line, const PlatformGround& ground) {
    PlatformEdge edge;
    if (line.axis.size() < 2) return edge;
    const float length = static_cast<float>(line.axis.size() - 1);
    const auto places = static_cast<std::size_t>(length / PlatformEdge::step) + 1;
    for (const bool left : {true, false}) {
        std::vector<PlatformEdge::Place> side(places);
        for (std::size_t k = 0; k < places; ++k)
            if (const auto here = along(line, static_cast<float>(k) * PlatformEdge::step)) side[k] = probe(*here, outward(here->forward, left), ground);
        // A platform goes on along the track: a top that has no like of it
        // over five places in a row is some hut's or fence's.
        std::vector<PlatformEdge::Place> kept(places);
        for (std::size_t k = 0; k < places; ++k) {
            if (!side[k].found) continue;
            const auto like = [&](const std::size_t other) {
                return side[other].found && std::abs(side[other].top - line.axis[(std::min)(other * 2, line.axis.size() - 1)].y
                                                     - side[k].top + line.axis[(std::min)(k * 2, line.axis.size() - 1)].y) < 0.25f
                       && std::abs(side[other].from_axis - side[k].from_axis) < 0.6f;
            };
            std::size_t run = 1;
            for (auto j = k; j > 0 && like(j - 1); --j) ++run;
            for (auto j = k + 1; j < places && like(j); ++j) ++run;
            if (run >= 5) kept[k] = side[k];
        }
        (left ? edge.left : edge.right) = std::move(kept);
    }
    return edge;
}

std::size_t people_wanted(const PeopleAmount amount, const float length) noexcept {
    if (amount == PeopleAmount::none || !(length >= 10.0f)) return 0;
    const auto of = [&](const float metres, const std::size_t most) {
        return (std::min)(most, static_cast<std::size_t>(length / metres) + 1);
    };
    return amount == PeopleAmount::few ? of(14.0f, 14) : of(5.0f, 45);
}

std::uint64_t platform_seed(const std::string_view route, const std::uint32_t marker) noexcept {
    std::uint64_t hash = 14695981039346656037ull;
    for (const char c : route) {
        const auto letter = static_cast<unsigned char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
        hash = (hash ^ letter) * 1099511628211ull;
    }
    return mixed(hash ^ mixed(marker));
}

std::vector<StandingPerson> stand_people(const PlatformLine& line, const PlatformGround& ground, const PeopleAmount amount) {
    std::vector<StandingPerson> people;
    if (line.axis.size() < 2) return people;
    const float length = static_cast<float>(line.axis.size() - 1);
    const auto wanted = people_wanted(amount, length);
    if (wanted == 0) return people;
    const auto edge = find_platform_edge(line, ground);
    if (!edge.any()) return people;

    // The directions round a person.
    constexpr std::size_t round = 12;
    static const auto circle = [] {
        std::array<glm::vec3, round> points;
        for (std::size_t k = 0; k < round; ++k) {
            const float a = 2.0f * std::numbers::pi_v<float> * static_cast<float>(k) / static_cast<float>(round);
            points[k] = {std::sin(a), 0.0f, std::cos(a)};
        }
        return points;
    }();

    // The soles' place at (x, z), when a person may stand there; `top`: the platform's near it.
    const auto standing = [&](const glm::vec3& at, const float top, const float own_track) -> std::optional<glm::vec3> {
        const auto y = ground.surface(at.x, at.z, top - 0.15f, top + 0.15f);
        if (!y) return std::nullopt;
        const glm::vec3 soles{at.x, *y, at.z};
        for (const auto& person : people)
            if (glm::distance(glm::vec2{person.at.x, person.at.z}, glm::vec2{soles.x, soles.z}) < apart) return std::nullopt;
        // The people of an island platform's other track stand on its half.
        if (ground.other_track(soles.x, soles.z) < own_track + 0.5f) return std::nullopt;
        for (const auto& way : circle) {
            const auto p = soles + way * edge_room;
            const auto ring = ground.surface(p.x, p.z, *y - level, *y + level);
            if (!ring) return std::nullopt;
        }
        // Nothing where the body is, nor right over the head.
        const auto up = [&](const float h) { return soles + glm::vec3{0.0f, h, 0.0f}; };
        if (ground.between(up(0.12f), up(head_room))) return std::nullopt;
        for (const float h : {0.2f, 0.45f, 0.9f, 1.35f, 1.75f}) {
            const auto centre = up(h);
            for (std::size_t k = 0; k < round; ++k) {
                if (ground.between(centre, centre + circle[k] * body_room)) return std::nullopt;
                for (const float r : {0.16f, body_room})
                    if (ground.between(centre + circle[k] * r, centre + circle[(k + 1) % round] * r)) return std::nullopt;
            }
        }
        // Shut in on all sides: inside a kiosk or a house.
        std::size_t walls = 0;
        for (const auto& way : circle)
            if (ground.between(up(1.5f), up(1.5f) + way * 5.0f)) ++walls;
        if (walls >= round - 1) return std::nullopt;
        return soles;
    };

    // They come by ones, twos and threes; a party's place is its own chance's.
    for (std::uint64_t party = 0; people.size() < wanted && party < 6 * wanted; ++party) {
        Chance chance(line.seed, party + 1);
        const bool centre = chance.share() < 0.5f;
        const float u = centre ? 0.5f * (chance.share() + chance.share()) : chance.share();
        const float s = length * (0.04f + 0.92f * u);
        const bool left_first = (chance.bits() & 1) != 0;
        const float across = std::pow(chance.share(), 1.25f);
        const float size_share = chance.share();
        const int size = size_share < 0.68f ? 1 : size_share < 0.94f ? 2 : 3;
        const float turn_share = chance.share(), turn = chance.between(-1.0f, 1.0f), about = chance.between(0.0f, 2.0f * std::numbers::pi_v<float>);
        const auto here = along(line, s);
        if (!here) continue;
        const auto k = static_cast<std::size_t>(s / PlatformEdge::step + 0.5f);
        const PlatformEdge::Place* place = nullptr;
        bool left = left_first;
        for (const bool side : {left_first, !left_first}) {
            const auto& places = side ? edge.left : edge.right;
            if (k < places.size() && places[k].found) {
                place = &places[k];
                left = side;
                break;
            }
        }
        if (!place) continue;
        const auto out = outward(here->forward, left);
        // Behind the edge as people wait: mostly in the first metres.
        const float room = (std::min)(place->depth, 5.5f);
        const float near_edge = size == 1 ? 0.75f : 1.15f;
        const float far_edge = room - (size == 1 ? 0.65f : 1.1f);
        if (far_edge < near_edge) continue;
        const float distance = place->from_axis + near_edge + (far_edge - near_edge) * across;
        const auto middle = here->at + out * distance;
        for (int n = 0; n < size && people.size() < wanted; ++n) {
            Chance own(line.seed, (party + 1) * 16 + static_cast<std::uint64_t>(n) + 0x10000u);
            glm::vec3 at = middle;
            float heading = 0.0f;
            float own_distance = distance;
            if (size == 1) {
                // To the track, along the platform for the train, somewhere.
                const auto towards = turn_share < 0.62f ? -out : turn_share < 0.88f ? (turn < 0.0f ? here->forward : -here->forward) : out;
                heading = turn_to(towards) + turn * (turn_share < 0.62f ? 0.75f : 0.5f);
            } else {
                const float a = about + 2.0f * std::numbers::pi_v<float> * static_cast<float>(n) / static_cast<float>(size);
                const glm::vec3 way{std::sin(a), 0.0f, std::cos(a)};
                at = middle + way * (size == 2 ? 0.50f : 0.62f);
                own_distance += glm::dot(way, out) * (size == 2 ? 0.50f : 0.62f);
                heading = turn_to(-way) + own.between(-0.45f, 0.45f);
            }
            if (const auto soles = standing(at, place->top, own_distance))
                people.push_back({.at = *soles, .heading = heading, .number = static_cast<std::uint32_t>(people.size()), .looks = own.bits()});
        }
    }
    return people;
}

} // namespace openrts::viewer

#pragma once

// A freight train with cars for bulk cargo on a real route, for the tests of
// the cars' destinations (docs/cargo.md, "Destinations"): the first consist
// of the installation that fits one of the route's paths.

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>

#include <openrts/net/placement.hpp>
#include <openrts/server/game_server.hpp>
#include <openrts/server/server_route.hpp>
#include <openrts/simulation/cargo.hpp>

namespace openrts::freight_on_route {

inline std::optional<std::uint32_t> add(server::GameServer& game, server::ServerRoute& route, const std::uint32_t number, std::string& name) {
    std::string error;
    for (const auto& file : route.consist_files()) {
        if (file.path.find("Груз") == std::string::npos && file.path.find("груз") == std::string::npos) continue;
        auto made = route.consist(file.path, number);
        if (!made.ok() || made.cars.size() > 40) continue;
        const bool carries = std::any_of(made.records.begin(), made.records.end(), [&](const net::TrainCar& c) {
            auto wag = net::to_utf8(c.file);
            wag.erase(0, wag.find_last_of("\\/") + 1);
            const auto* d = route.industries()->descriptions.find(wag);
            return d && (d->loading & formats::cargo_pile) != 0;
        });
        if (!carries) continue;
        double length = 0.0;
        for (const auto& c : made.cars) length += c.definition->length;
        for (const auto& path : route.paths()) {
            const auto front = route.path_front(path, length);
            if (!front) continue;
            server::NewTrain train{.cars = made.cars, .records = made.records, .node = front->node(), .offset = front->offset(), .forward = front->forward(),
                                   .number = number, .cargo = made.cargo};
            if (auto id = game.add_train(std::move(train), error)) {
                name = file.name + " on " + path.file;
                return id;
            }
        }
    }
    name = error;
    return std::nullopt;
}

} // namespace openrts::freight_on_route

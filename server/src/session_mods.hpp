// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The server's world for the script mods (docs/mods-api.md §6.2 - §6.9):
// what their modules read (trains, players, the track, the weather) and
// how their commands are done, through GameServer's and the console's own
// functions. The session (session.cpp) keeps one and gives it to its host.

#include <cstdint>
#include <map>
#include <memory>
#include <string>

#include <openrts/mods/host.hpp>

namespace openrts::assets {
class HeightField;
}

namespace openrts::server {

class GameServer;
class ServerRoute;

class ModServer final : public mods::WorldData, public mods::World {
public:
    ModServer(GameServer& game, ServerRoute& route);
    ~ModServer() override;

    // mods::WorldData
    [[nodiscard]] mods::RouteInfo route() const override;
    [[nodiscard]] mods::WeatherData weather() const override;
    [[nodiscard]] std::vector<mods::TrainData> trains() const override;
    [[nodiscard]] std::vector<mods::CarComponentSpec> car_components(const mods::CarData& car) const override;
    [[nodiscard]] std::optional<mods::CarEngineState> car_engine_state(const mods::CarData& car) const override;
    [[nodiscard]] std::optional<core::json5::Value> car_data(const mods::CarData& car, std::string_view path, std::string& error) const override;
    [[nodiscard]] std::vector<mods::PlayerData> players() const override;
    [[nodiscard]] std::vector<mods::SwitchData> switches() const override;
    [[nodiscard]] std::vector<mods::SignalData> signals() const override;
    [[nodiscard]] std::vector<mods::SegmentData> segments() const override;
    [[nodiscard]] std::vector<std::string> stations() const override;
    [[nodiscard]] std::vector<mods::StationRouteData> station_routes(std::string_view station) const override;
    [[nodiscard]] std::vector<mods::RouteChoiceData> next(std::uint32_t train, bool back) const override;
    [[nodiscard]] std::vector<mods::PlatformData> platforms() const override;
    [[nodiscard]] std::optional<mods::TrackPlace> locate(const mods::Point& point) const override;
    [[nodiscard]] std::optional<double> ground_height(double x, double z) const override;
    [[nodiscard]] std::optional<std::pair<double, double>> lat_lon(const mods::Point& point) const override;
    bool message(std::uint64_t player, const std::string& text, const std::string& kind, std::string& error) override;

    // mods::World: the time (stage 1), then the trains, the track and the
    // weather (stage 2).
    mods::Outcome apply(const mods::Command& command) override;

private:
    mods::Outcome apply_train(const mods::Command& command);
    mods::Outcome apply_track(const mods::Command& command);

    GameServer& game_;
    ServerRoute& route_;
    std::map<std::uint32_t, std::string> segments_by_; // the segments the mods queued: "mod <id>"
    mutable std::unique_ptr<assets::HeightField> ground_; // the route's terrain, made on the first GroundHeight
};

} // namespace openrts::server

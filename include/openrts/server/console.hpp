// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <openrts/net/placement.hpp>
#include <openrts/net/play.hpp>
#include <openrts/server/game_server.hpp>
#include <openrts/server/server_route.hpp>
#include <openrts/simulation/train_route.hpp>

// The openRTS server's console: the dispatcher's commands typed at the
// server (docs/server.md), until the dispatcher console of its own
// (roadmap step 6, stage 5).
namespace openrts::server {

// The cars made a train, its subtype from them: passenger cars make it
// "Пассажирский", else freight cars "Грузовой", else "Прочий"; a number of
// a passenger or freight range decides first (category_by_number, testers
// 2026-12-21).
[[nodiscard]] NewTrain made_train(ConsistTrain made, std::uint32_t number);

// A train from a consist, standing with its rear at a path's start; `slot`
// n > 0 puts it n of its lengths and 30 m each further back (the next place
// when one stands there).
[[nodiscard]] std::optional<NewTrain> train_on_path(ServerRoute& route, std::string_view consist, std::string_view path,
                                                    std::uint32_t number, std::string& error, std::uint32_t slot = 0);

// A train from a consist with the front of its first car at `front` (the
// way it faces is the way the train faces): the console's map's placing.
[[nodiscard]] std::optional<NewTrain> train_at(ServerRoute& route, std::string_view consist, const simulation::TrackLocation& front,
                                               std::uint32_t number, std::string& error);

// The placement generator (testers 2026-11-29): trains made from the
// route's consists by the rules, put on its station tracks (the route
// database's, as the ЭК's), one a track, at random; on the depots' tracks
// ("депо", "ТЧ", "отстой" in the station's or the track's name) the engines
// alone; a rake of cars alone (the MDD build's freight trains) on a station
// track an engine at its head, one that works under the line there; an
// electric engine only under a line it works on (DC or AC, its
// WorksOnLineVoltages), a diesel anywhere. Numbers the lowest free; saved
// and loaded as any placement. What to tell: a line a train, a summary.
struct GenerateRules {
    std::uint32_t trains = 10;
    enum class Kind : std::uint8_t { any, passenger, freight, engines } kind = Kind::any;
    float mass_min = 0.0f, mass_max = 0.0f;     // t, 0: no bound
    float length_min = 0.0f, length_max = 0.0f; // m, 0: no bound
    std::string at;                             // stations whose name has it (empty: every one)
    bool depots = true;                         // the engines alone on the depots' tracks
    bool by_line = true;                        // an electric engine under its line only
    bool engine = true;                         // a rake (no engine) on a station track gets one at its head
    std::uint32_t seed = 0;                     // 0: by the clock
};
[[nodiscard]] std::string generate_placement(GameServer& server, ServerRoute& route, const GenerateRules& rules);

// A console's consist by its cars (console_place) put on the track: at a
// path's start or at a place; what to tell the console.
[[nodiscard]] std::string place_cars(GameServer& server, ServerRoute& route, const net::ConsolePlace& place,
                                     std::uint32_t* placed = nullptr);
// A standing train put anew (2026-11-21, the organiser): at another place
// (the front of its first car, facing the way it runs) and/or with chocks
// under its ends (1 at its head, 2 at its tail; RTS's PlaceDrag), its
// number, names, kind, state and cars kept. Removed and placed again (a new
// id, `placed`), left where it was when the new place is refused; not a
// train a player drives.
[[nodiscard]] std::string replace_train(GameServer& server, ServerRoute& route, std::uint32_t train,
                                        const std::optional<simulation::TrackLocation>& at, std::optional<std::uint8_t> chocks,
                                        std::uint32_t* placed = nullptr);
// The chocks under a train's ends as replace_train takes them (1 head, 2 tail).
[[nodiscard]] std::uint8_t train_chocks(const GameServer& server, std::uint32_t train);
// A train's state reset (testers 2026-12-21; the console's "resetstate"):
// what was kept of it dropped, `state` (0 cold, 1 on, 2 running) for its
// next driver, its number and place kept (GameServer::reset_state); a train
// the server runs is put again (replace_train: a new id, `placed`) and run
// by the server anew, its owners back at its controls. Not a train a
// player's openRTS runs (take it back first).
[[nodiscard]] std::string reset_train_state(GameServer& server, ServerRoute& route, std::uint32_t train, std::uint8_t state,
                                            std::uint32_t* placed = nullptr);

// Trains lifted off the track (2026-12-12, the organiser): taken off and
// kept with everything a placement keeps (its cars, number, names, kind,
// state, chocks, its player and his openRTS's state of it, its cars'
// loads), to be put again later, where it stood or elsewhere; its player
// gets it back as it was. Kept in the route's placements folder
// (lifted/lifted.placement): a restart or a crash keeps them lifted.
// lift_train: a train an openRTS player has is lifted once his openRTS has
// sent its state now (finish_lifts, at most 5 s); what to tell. The lifted
// as a list to read, or for a console ("lifted:" and the placement's text);
// one put again (`at`: none, where it stood), or forgotten.
[[nodiscard]] std::string lift_train(GameServer& server, ServerRoute& route, std::uint32_t train);
[[nodiscard]] std::vector<std::string> finish_lifts(GameServer& server, ServerRoute& route);
[[nodiscard]] std::vector<net::PlacementTrain> lifted_trains(ServerRoute& route);
[[nodiscard]] std::string lifted_list(ServerRoute& route);
[[nodiscard]] std::string lifted_for_console(ServerRoute& route);
[[nodiscard]] std::string put_lifted(GameServer& server, ServerRoute& route, std::uint32_t key,
                                     const std::optional<simulation::TrackLocation>& at, std::uint32_t* placed = nullptr);
[[nodiscard]] std::string forget_lifted(GameServer& server, ServerRoute& route, std::uint32_t key);

// Placements (docs/server.md, "Placements"): every train on the track
// saved under a name in the route's placements folder, and put back (the
// trains on the track removed first, unless `add`); the names saved. What
// to tell the console.
[[nodiscard]] std::string save_placement(GameServer& server, ServerRoute& route, const std::string& name);
[[nodiscard]] std::string load_placement(GameServer& server, ServerRoute& route, const std::string& name, bool add);
[[nodiscard]] std::vector<std::string> placement_names(ServerRoute& route);
// The trains on the track now as a placement (net/placement.hpp); a saved
// one's file; every train removed (how many).
[[nodiscard]] std::vector<net::PlacementTrain> standing_placement(const GameServer& server);
[[nodiscard]] std::optional<std::string> placement_text(ServerRoute& route, const std::string& name);
std::size_t clear_trains(GameServer& server);
// A saved placement as it is, and written (whole, then put in place of the
// old file: a crash leaves the old one); with its included placements'
// trains (`from` theirs), what was wrong with them in `problems`.
[[nodiscard]] std::optional<net::Placement> placement_file_read(ServerRoute& route, const std::string& name, std::string& error);
[[nodiscard]] std::string placement_file_write(ServerRoute& route, const std::string& name, const net::Placement& placement);
[[nodiscard]] std::vector<net::PlacementTrain> placement_resolved(ServerRoute& route, const net::Placement& placement, const std::string& name,
                                                                  std::vector<std::string>& problems);
// A placement's includes: another one added or taken out.
[[nodiscard]] std::string placement_include(ServerRoute& route, const std::string& name, const std::string& other, bool add);
// The autosave (docs/server.md): every train on the track as the placement
// "autosave" (none on the track: the last one kept); at the start the last
// run's kept as "autosave-previous".
inline constexpr const char* autosave_name = "autosave";
inline constexpr const char* autosave_previous_name = "autosave-previous";
std::string autosave_placement(GameServer& server, ServerRoute& route);
void keep_previous_autosave(ServerRoute& route);

// The industry's statistics (docs/server.md, "Industry statistics"):
// <data>/server/<route>/industry/statistics.json and .csv. Read at the
// start (the count goes on over a restart; none: it begins now), written
// as they change and at the stop. A reset keeps the old pair as
// statistics-<date_time>. load_industry: a line for the log ("" none);
// save_industry: "" or why not; reset_industry: what was done.
[[nodiscard]] std::string load_industry(GameServer& server, ServerRoute& route);
[[nodiscard]] std::string save_industry(const GameServer& server, ServerRoute& route);
[[nodiscard]] std::string reset_industry(GameServer& server, ServerRoute& route);
// The open stores' stocks (docs/cargo.md, "Open stores"): stores.json there,
// as they change and at the stop. A line for the log, "" none; "" or why not.
[[nodiscard]] std::string load_stores_file(GameServer& server, ServerRoute& route);
[[nodiscard]] std::string save_stores_file(const GameServer& server, ServerRoute& route);
// The works' stocks (docs/cargo.md, "Works"): works_stock.json there, the same way.
[[nodiscard]] std::string load_works_file(GameServer& server, ServerRoute& route);
[[nodiscard]] std::string save_works_file(const GameServer& server, ServerRoute& route);
// A works' cargo as the players see it, and a recipe: «Лес круглый 300 т →
// Пиломатериалы 240 т, Щепа 60 т, 75 мин».
[[nodiscard]] std::string works_cargo_text(const GameServer& server, const industry::Works::Cargo& cargo);
[[nodiscard]] std::string recipe_text(const GameServer& server, const industry::Works& works, const industry::Works::Recipe& recipe);
// A store in words: «Уголь (Краснодар-2, путь 18)».
[[nodiscard]] std::string store_text(const GameServer& server, const ServerRoute& route, std::size_t store);
// The "industry" command's answer: each player's work, the total, the cargo.
[[nodiscard]] std::string industry_text(const GameServer& server);

// Splits a command line into words; "double quotes" keep spaces (consist
// names have them).
[[nodiscard]] std::vector<std::string> command_words(std::string_view line);

// Runs one command; returns what to print. `quit` is set by "quit".
[[nodiscard]] std::string run_command(GameServer& server, ServerRoute& route, std::string_view line, bool& quit);

// What cancelling a train's route did: freed, or (its train approaching)
// its signals closed and its junctions held a while more (approach locking).
[[nodiscard]] std::string route_cancelled_text(const GameServer& server, std::uint32_t train);

// Whether a command's answer is an error: it begins with tr("error: ")
// ("ошибка: " in Russian, 2026-12-03) or, as before, "error".
[[nodiscard]] bool is_error_answer(std::string_view answer);

// "HH:MM[:SS]" as seconds of the day.
[[nodiscard]] std::optional<double> parse_time_of_day(std::string_view text);

// The season's and weather's index from a name or a number; the weather's
// 3 (storm, гроза) is openRTS's thunderstorm: rain with lightning.
[[nodiscard]] std::optional<std::uint8_t> parse_season(std::string_view text);
[[nodiscard]] std::optional<std::uint8_t> parse_weather(std::string_view text);
// The rain's and snow's strength (net::OpenrtsWeatherEffects::strength, and
// `amount` for 4) from a word (weather, drizzle, rain, downpour, blizzard)
// or RTS's density times a number, 0.1 .. 3.
[[nodiscard]] std::optional<std::pair<std::uint8_t, float>> parse_precipitation(std::string_view text);
// A compass bearing the wind blows from: degrees (0 north, 90 east) or a
// point (n, ne, e, se, s, sw, w, nw; с, св, в, юв, ю, юз, з, сз).
[[nodiscard]] std::optional<float> parse_bearing(std::string_view text);
// The weather's effects in words, in the interface language (the log, the
// console's answers, the window): the strength ("as the weather",
// "drizzle"...), the wind ("the route's environment's", "calm", or where it
// blows from and how strong).
[[nodiscard]] std::string weather_strength_text(const net::OpenrtsWeatherEffects& effects);
[[nodiscard]] std::string wind_text(const net::OpenrtsWeatherEffects& effects);
// "Маршрут: <id>\r\nСезон: <season>", as rts_server.exe describes its game.
[[nodiscard]] std::u16string game_description(std::string_view route_id, std::uint8_t season);

} // namespace openrts::server

// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/server/session.hpp>

#include <openrts/server/signalling_host.hpp>
#include <openrts/server/signalling_route_host.hpp>
#include <openrts/assets/route_content.hpp>
#include <openrts/signalling/author.hpp>
#include <openrts/signalling/route_corrections.hpp>
#include <openrts/signalling/signalling_file.hpp>

#include <algorithm>
#include <chrono>
#include <thread>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <exception>
#include <deque>
#include <iostream>
#include <map>
#include <set>

#include <openrts/core/core.hpp>
#include <openrts/core/user_data.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/mods/bundle.hpp>
#include <openrts/mods/host.hpp>
#include <openrts/net/packages.hpp>
#include <openrts/net/v2/messages.hpp>
#include <openrts/server/console.hpp>
#include <openrts/server/exit_points.hpp>
#include <openrts/server/server_log.hpp>
#include <openrts/server/spawn_points.hpp>
#include <openrts/simulation/car_data.hpp>
#include <openrts/ui/text.hpp>

#include "session_mods.hpp"

namespace openrts::server {

using ui::tr;
using ui::trf;


struct ServerSession::Mods {
    // The world the mods read and change (session_mods.cpp); before the
    // host, so the host's Unloading still finds it.
    std::unique_ptr<ModServer> world;
    mods::ModHost host{mods::Side::server};
    std::set<std::uint64_t> connected; // the players connected at the last tick (net's queues)
    mods::Snapshot seen;      // the clock at the end of the last tick
    double last_now = -1.0;   // the session's `now` then
    // The admin's settings (<data>/server/mod_settings/<id>.json5).
    std::filesystem::path settings_folder;
    // The watch (on by default, the user 2026-12-18; SessionSettings::mods_watch):
    // a mod whose files change reloaded, looked at once a second.
    bool watch = true;
    double watched_at = 0.0;
    // Native modules: the rules now, and where the confirmed files are kept.
    mods::ModHost::NativePolicy native;
    std::filesystem::path native_file;
    double last_tick_real = 0.0; // s of real time the last tick stepped
    // The players' parts (mods/bundle.hpp) in the load order; the players
    // told their list, those whose openRTS takes none (older than protocol
    // 2 revision 3); the parts they asked and the bytes each may be sent now.
    std::vector<mods::ModBundle> bundles;
    std::set<std::uint32_t> offered, old;
    std::map<std::uint32_t, std::deque<net::v2::ModAsk>> asks;
    std::map<std::uint32_t, double> budget;
};

namespace {

// A player's download of the mods' parts: 2 MB a second at most, 16 parts asked at once.
constexpr double download_per_s = 2.0 * 1024.0 * 1024.0;
constexpr std::size_t asks_most = 16;

} // namespace

std::unique_ptr<ServerSession> ServerSession::start(SessionSettings settings, std::string& error, std::vector<std::string>& lines) {
    if (settings.data.empty()) settings.data = core::find_user_data_directory();
    server_log(trf("starting %s from %s: protocol %d, port %u, places %u, fast positions %s, UDP %s, the server runs trains %s, voice %s, voice records %s",
                   settings.route.c_str(), core::path_text(settings.root).c_str(), settings.protocol, static_cast<unsigned>(settings.port),
                   static_cast<unsigned>(settings.max_players), settings.fast_positions ? tr("yes") : tr("no"),
                   settings.udp_positions ? tr("yes") : tr("no"), settings.server_runs_trains ? tr("yes") : tr("no"),
                   settings.voice ? tr("yes") : tr("no"), settings.record_voice ? tr("yes") : tr("no")));
    std::unique_ptr<ServerSession> session(new ServerSession());
    auto& s = *session;
    s.settings_ = settings;
    const auto loading = std::chrono::steady_clock::now();
    s.route_ = ServerRoute::load(settings.root, settings.route, error, settings.data);
    if (!s.route_) return nullptr;
    auto& route = *s.route_;
    // The placement generator's consists, read on their own thread meanwhile.
    route.start_consist_summaries();
    for (const auto& note : route.notes()) lines.push_back(tr("note: ") + note);
    const auto& counts = route.counts();
    const std::string heads = route.signals() ? trf("%zu signal heads", route.signals()->heads().size()) : std::string(tr("no signals"));
    lines.push_back(trf("route %s (RouteID %s): %u track nodes, %u track items, %u substations, %u electrosections; %s, %zu paths; %.1f s",
                        route.folder().c_str(), route.route_id().c_str(), counts.nodes, counts.items, counts.substations, counts.sections,
                        heads.c_str(), route.paths().size(),
                        std::chrono::duration<double>(std::chrono::steady_clock::now() - loading).count()));
    if (!route.signal_modes().empty()) lines.push_back(tr("signals: ") + route.signal_modes());

    s.tcp_ = std::make_unique<TcpServer>();
    s.tcp_->set_protocol(settings.protocol);
    // Behind a proxy that sends the PROXY header (--proxy-protocol): the
    // players' own addresses from it, from those proxies alone.
    if (!settings.proxy_protocol.empty()) {
        ProxyTrust trust;
        if (!trust.set(settings.proxy_protocol, error)) {
            error = trf("--proxy-protocol: %s", error.c_str());
            return nullptr;
        }
        if (!trust.empty()) lines.push_back(trf("the PROXY protocol: the players' addresses from the proxy at %s (its header required from it)",
                                                trust.text().c_str()));
        s.tcp_->set_proxy_trust(std::move(trust));
    }
    if (!s.tcp_->listen(settings.port, error, settings.local)) return nullptr;
    ServerOptions options;
    options.protocol = settings.protocol == 1 ? 1 : 2;
    options.route_id = core::fold_case(route.route_id());
    options.description = game_description(route.route_id(), settings.season);
    options.season = settings.season;
    // A thunderstorm is rain to RTS (the login's weather), a storm to openRTS.
    options.weather = settings.weather == 3 ? std::uint8_t{2} : settings.weather;
    options.storm = settings.weather == 3;
    options.weather_dynamic = settings.weather_dynamic;
    options.weather_effects = settings.weather_effects;
    options.counts = counts;
    options.time_of_day = settings.time_of_day;
    options.admit = settings.admit;
    options.consoles = settings.consoles;
    if (!settings.old_versions) options.oldest_program = std::string(core::version());
    if (options.protocol == 2) {
        server_log(settings.old_versions ? std::string(tr("versions: openRTS and the АРМ older than the server are let in"))
                                         : trf("versions: openRTS and the АРМ from %s on are let in", options.oldest_program.c_str()));
    }
    options.dispatcher_password = settings.dispatcher_password;
    options.host_nick = settings.host_nick;
    options.host_token = settings.host_token;
    options.discord_join = settings.discord_join;
    options.public_address = settings.public_address;
    options.max_players = settings.max_players;
    options.fast_positions = settings.fast_positions;
    options.server_runs_trains = settings.server_runs_trains;
    options.physical_air = settings.physical_air;
    options.derailment = settings.derailment;
    options.release_delay = settings.release_delay;
    if (!settings.release_delay) server_log(tr("routes given up: let go in seconds, a train at the signal or not (no 3 min delay)"));
    options.tick_threads = settings.tick_threads;
    server_log(settings.derailment ? tr("derailment: on (a car of the server's trains comes off the rails on a curve too fast and at a hard hit)")
                                   : tr("derailment: off (no train the server runs comes off the rails)"));
    options.udp_positions = settings.udp_positions;
    options.voice = settings.voice;
    options.silence_limit = settings.silence_limit;
    if (settings.voice && settings.record_voice) {
        // <data>/voice_records/<YYYY-MM-DD_HH-MM-SS>: this run's talks.
        const std::time_t started = std::time(nullptr);
        std::tm local{};
#ifdef _WIN32
        localtime_s(&local, &started);
#else
        localtime_r(&started, &local);
#endif
        char name[32];
        std::strftime(name, sizeof name, "%Y-%m-%d_%H-%M-%S", &local);
        options.voice_records = settings.data / "voice_records" / name;
        const auto shown = std::filesystem::path(options.voice_records).make_preferred().u8string();
        lines.push_back(trf("voice records: each talk into %s", std::string(shown.begin(), shown.end()).c_str()));
    }
    // What goes in and out, into a dump while one is written (packet_dump.hpp;
    // `packets on|off`, the window's "Packet dump", --packet-dump).
    s.dump_ = std::make_unique<PacketDump>(settings.data / "packet_dumps");
    s.dump_->set_keep(settings.packet_dump_keep);
    s.dumping_ = std::make_unique<DumpingTransport>(*s.tcp_, *s.dump_);
    s.game_ = std::make_unique<GameServer>(*s.dumping_, options, route.network(), route.signals());
    // The forms at the players and the mods' messages (protocol v2 revision 3).
    {
        auto* game_server = s.game_.get();
        s.forms_ = std::make_unique<FormService>([game_server](const std::uint32_t user, const std::uint32_t type, const net::Bytes& body) {
            return game_server->send_mods_message(user, type, body);
        });
        auto* self = &s;
        s.game_->set_mods_handler(
            [self](const std::uint32_t user, const std::uint32_t type, const net::ByteView body) { self->mods_message(user, type, body); });
    }
    s.tapes_ = std::make_unique<TapeDesk>(
        settings.data / "tapes", settings.data / "tape-rules.json5",
        [game_server = s.game_.get()](const std::uint32_t user, const net::v2::TapeAnswer& answer) {
            (void)game_server->send_mods_message(user, static_cast<std::uint32_t>(net::v2::MessageType::tape_answer), net::v2::encode(answer));
        },
        [game_server = s.game_.get()](const std::string& line) { game_server->log_line(line); });
    s.tapes_->take(settings.tapes);
    s.game_->set_packet_dump(s.dump_.get());
    if (settings.packet_dump) {
        std::string dump_error;
        if (s.dump_->start(settings.packet_dump_file, dump_error)) {
            lines.push_back(trf("packet dump: writing %s", core::path_text(s.dump_->file()).c_str()));
        } else {
            lines.push_back(std::string(tr("error: ")) + dump_error);
        }
    }
    s.game_->set_electrification(route.electrification());
    // The trains the server runs itself load their DLLs from the route's content.
    s.game_->set_content(&route.vfs(), route.route_path(), &route.route_database());
    s.game_->set_industries(route.industries());
    s.game_->set_stores(route.stores());
    s.game_->set_works(route.works());
    {
        // The journal names the signals as the route database does (any
        // item of a named signal object).
        auto names = route.signal_item_names();
        s.game_->set_signal_namer([names = std::move(names)](const std::uint32_t item) {
            const auto it = names.find(item);
            return it == names.end() ? std::string{} : it->second;
        });
    }
    auto& game = *s.game_;
    // A console's commands are the server's own, but "quit".
    game.set_console_commands([&s, &game, &route](const std::string_view line) {
        const auto words = command_words(line);
        if (!words.empty() && (core::fold_case(words[0]) == "quit" || core::fold_case(words[0]) == "exit")) return std::string(tr("not from a console"));
        // The script mods from a dispatcher's console: their list only;
        // their settings, reloads and pauses are the server admin's (the
        // user, 2026-12-18), and the server has no admin login yet.
        if (!words.empty() && core::fold_case(words[0]) == "mods") return s.mods_command(words);
        if (!words.empty() && core::fold_case(words[0]) == "mod") {
            game.log_line(trf("%s asked \"%s\" from a dispatcher's console: refused (the server's admin's only)", game.command_by().c_str(),
                              std::string(line).c_str()));
            return std::string(tr("the script mods' settings, reloads and pauses are the server admin's: not from a dispatcher's console"));
        }
        // The points where trains appear are the host's; what they do anyone sees.
        if (words.size() > 1 && core::fold_case(words[0]) == "spawn") return std::string(tr("the points where trains appear are the server's host's: not from a dispatcher's console"));
        if (!words.empty() && core::fold_case(words[0]) == "spawn") return s.spawn_points_->command(words);
        if (words.size() > 1 && core::fold_case(words[0]) == "despawn") return std::string(tr("the points where trains leave are the server's host's: not from a dispatcher's console"));
        if (!words.empty() && core::fold_case(words[0]) == "despawn") return s.exit_points_->command(words);
        if (words.size() > 1 && core::fold_case(words[0]) == "destination" && core::fold_case(words[1]) == "random")
            return std::string(tr("whether destinations are chosen at random is the server's host's: not from a dispatcher's console"));
        bool ignored = false;
        return run_command(game, route, line, ignored);
    });
    game.set_console_place([&game, &route](const net::ConsolePlace& place) { return place_cars(game, route, place); });
    game.set_station_routes(&route.station_routes());
    if (settings.autosave_minutes > 0.0) keep_previous_autosave(route);
    // The industry's statistics go on from the last run on this route.
    if (const auto line = load_industry(game, route); !line.empty()) lines.push_back(line);
    s.industry_saved_ = game.industry().changes();
    if (const auto line = load_stores_file(game, route); !line.empty()) lines.push_back(line);
    s.stores_saved_ = game.stores().text();
    if (const auto line = load_works_file(game, route); !line.empty()) lines.push_back(line);
    s.works_saved_ = game.works().text();
    s.spawn_points_ = std::make_unique<SpawnPoints>(game, SpawnPoints::Route::of(route));
    if (const auto line = s.spawn_points_->load(); !line.empty()) lines.push_back(line);
    s.exit_points_ = std::make_unique<ExitPoints>(game, ExitPoints::Route::of(route));
    if (const auto line = s.exit_points_->load(); !line.empty()) lines.push_back(line);
    if (!settings.mods.empty()) s.start_mods(lines);
    // The dispatchers' consoles' line (signalling_host.hpp).
    if (!settings.signalling_line.empty()) {
#ifdef OPENRTS_SERVER_SIGNALLING
        std::string why;
        s.signalling_ = SignallingHost::start(game, settings.signalling_line, settings.signalling_trainer, why, lines);
        if (!s.signalling_) lines.push_back(std::string(tr("error: ")) + why);
#else
        lines.push_back(std::string(tr("error: ")) + tr("this build of the server keeps no consoles' line (--signalling-line)"));
#endif
    }
    // The interlocking on the route itself (signalling_route_host.hpp): a
    // route that gives no line leaves the server as it is without it.
    if (settings.signalling_route) {
#ifdef OPENRTS_SERVER_SIGNALLING
        if (s.signalling_) {
            lines.push_back(std::string(tr("error: ")) +
                            tr("--signalling-route is left out: the consoles have the trainer's line (--signalling-line), one line a server"));
        } else {
            std::string why;
            const auto corrections = signalling::load_route_corrections(route.vfs(), settings.route, &lines);
            // The map's own file: what its author says of the signals and the stretches, and whose lights the signals of
            // its zones have.
            std::vector<std::string> wrong;
            const auto file = signalling::load_signalling_file(route.vfs(), route.route_path(), wrong);
            const auto edits = file ? file->edits : signalling::AuthorEdits{};
            const auto places = signalling::signal_places(assets::signal_objects(route.vfs(), route.route_path(), signalling::signal_tiles(edits)));
            s.signalling_route_ = SignallingRouteHost::start(game, route.network(), route.signals(), route.route_database(), settings.route, settings.data, why, lines, &route.line(), &route.level_crossings(), route.speed_limit(), &corrections,
                                                               {.author = &edits, .places = &places, .side_tracks = signalling::side_tracks_coded(file ? &*file : nullptr)});
            if (!s.signalling_route_) lines.push_back(std::string(tr("error: ")) + why + tr("; the server runs without the interlocking"));
            else {
                if (file) {
                    for (const auto& note : file->notes) lines.push_back(trf("signalling.json5: %s", note.c_str()));
                    for (const auto& what : signalling::base_differences(file->base, signalling::signalling_base(route.vfs(), route.route_path())))
                        lines.push_back(trf("signalling.json5: %s", what.c_str()));
                    for (const auto& what : signalling::author_notes(s.signalling_route_->line())) lines.push_back(trf("signalling.json5: %s", what.c_str()));
                    s.signalling_route_->set_zones(*file, settings.signalling_lights, lines);
                } else if (!wrong.empty()) {
                    lines.push_back(std::string(tr("error: ")) + tr("signalling.json5 is not taken, the map's signalling lights every signal:"));
                    for (const auto& what : wrong) lines.push_back("  " + what);
                }
                if (settings.signalling_compare) lines.push_back(s.signalling_route_->compare(true));
            }
        }
#else
        lines.push_back(std::string(tr("error: ")) + tr("this build of the server has no interlocking on the route (--signalling-route)"));
#endif
    } else if (settings.signalling_compare) {
        lines.push_back(std::string(tr("error: ")) + tr("--signalling-compare is left out: it compares the interlocking on the route, which is off (--signalling-route)"));
    }
    lines.push_back(trf("listening on port %u", static_cast<unsigned>(s.tcp_->port())));
    return session;
}

void ServerSession::start_mods(std::vector<std::string>& lines) {
    const auto& mods_root = settings_.mods_folder.empty() ? settings_.root : settings_.mods_folder;
    auto catalog = mods::load_order(mods::server_mods(mods_root, settings_.mods));
    for (const auto& problem : catalog.problems) lines.push_back(tr("error: ") + problem);
    mods_ = std::make_unique<Mods>();
    auto& m = *mods_;
    m.watch = settings_.mods_watch;
    // The admin's values over mod.json5's defaults.
    m.settings_folder = settings_.data / "server" / "mod_settings";
    std::vector<std::string> problems;
    for (auto& mod : catalog.mods) mods::apply_saved_settings(mod.manifest, m.settings_folder, problems);
    for (const auto& problem : problems) lines.push_back(tr("warning: ") + problem);
    // The mods' journal lines go where the game's do (the window, the file);
    // those of the loading also to the lines the start shows.
    std::vector<std::string>* starting = &lines;
    m.host.set_log([this, &starting](mods::LogLevel, const std::string& line) {
        if (starting) starting->push_back(line);
        else game_->log_line(line);
    });
    m.world = std::make_unique<ModServer>(*game_, *route_);
    m.host.set_world_data(m.world.get());
    // A car's data as described (§6.5): car:GetData and SetData go by it.
    m.host.set_car_data_types(reflect::type_of<formats::WagonDefinition>(), reflect::type_of<formats::EngineDefinition>());
    // storage (§6.9): the mods' files in the server's data folder, their
    // storage.Save beside the route's placements; no storage.Player here.
    m.host.set_storage({.server_files = settings_.data / "server" / "mods", .save_folder = route_->placements_folder().parent_path() / "mods"});
    m.seen = {.tick = 0,
              .now = 0.0,
              .time_of_day = game_->time_of_day(),
              .paused = game_->paused(),
              .speed = static_cast<double>(game_->clock_speed())};
    // net (§6.8): the mods' events to the players whose openRTS takes them.
    m.host.set_net([this](mods::NetMessage message) {
        const auto type = static_cast<std::uint32_t>(message.unreliable ? net::v2::MessageType::mod_event_latest : net::v2::MessageType::mod_event);
        const auto body = net::v2::encode(net::v2::ModEvent{.name = std::move(message.name), .body = std::move(message.body)});
        if (!message.to_all) {
            (void)game_->send_mods_message(static_cast<std::uint32_t>(message.player), type, body);
            return;
        }
        for (const auto id : players_) (void)game_->send_mods_message(id, type, body);
    });
    m.host.set_forms(forms_.get());
    // The world's objects (stage 4): each player's share after the tick.
    m.host.set_objects_out([this](const std::uint64_t player, std::string body) {
        (void)game_->send_mods_message(static_cast<std::uint32_t>(player), static_cast<std::uint32_t>(net::v2::MessageType::world_objects),
                                       net::Bytes(body.begin(), body.end()));
    });
    // Native modules: off unless the admin turned them on; the confirmed
    // files of the keys and of <data>/server/native_modules.txt.
    m.native.enabled = settings_.native_modules;
    m.native.allowed = settings_.native_files;
    m.native_file = settings_.data / "server" / "native_modules.txt";
    {
        std::ifstream kept(m.native_file);
        for (std::string line; std::getline(kept, line);) {
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
            if (line.size() == 64) m.native.allowed.push_back(line);
        }
    }
    m.host.set_native(m.native);
    // The players' parts, offered to their openRTS as they join (§1.4).
    std::vector<mods::ModSource> sources = catalog.mods;
    m.host.load(std::move(catalog.mods), m.seen);
    for (const auto& source : sources) {
        std::string why;
        if (auto bundle = mods::make_bundle(source, settings_.data / "server" / "mod_bundles", why)) m.bundles.push_back(std::move(*bundle));
        else lines.push_back(tr("warning: ") + why);
    }
    starting = nullptr;
    m.host.set_log([this](mods::LogLevel, const std::string& line) { game_->log_line(line); });
    // A train about to be made (§6.5, trains.Spawning): the mods read and
    // change its cars' data before it is built.
    game_->set_spawning([this](TrainDraft& draft) {
        if (mods_) mods_->host.train_spawning(draft);
    });
}

mods::ModHost* ServerSession::mods() noexcept {
    return mods_ ? &mods_->host : nullptr;
}

// The mods' slot in the tick's inputs (docs/mods-api.md §2.2): what people
// changed since the last tick told first (their changes win, §2.5), then
// the mods' events, timers and time.Step, then their phase-1 commands.
void ServerSession::step_mods(const double now) {
    auto& m = *mods_;
    // The boundary between ticks: the mods whose files changed reloaded (§9.3).
    if (m.watch && now - m.watched_at >= 1.0) {
        m.watched_at = now;
        for (const auto& id : m.host.changed_on_disk()) (void)reload_mod(id);
    }
    const double real = m.last_now < 0.0 ? 0.0 : std::max(0.0, now - m.last_now);
    m.last_now = now;
    m.last_tick_real = real;
    const char* who = tr("the server's console");
    const bool paused = game_->paused();
    const double speed = game_->clock_speed();
    if (paused != m.seen.paused) m.host.changed_by("time.paused", who, paused);
    if (speed != m.seen.speed) m.host.changed_by("time.speed", who, speed);
    if (game_->time_of_day() != m.seen.time_of_day) m.host.changed_by("time.time_of_day", who, game_->time_of_day());
    const double dt = paused ? 0.0 : real * speed;
    m.seen.tick += 1;
    m.seen.time_of_day = game_->time_of_day();
    m.seen.paused = paused;
    m.seen.speed = speed;
    m.host.slot(m.seen, dt);
    // Their commands before the tick's world steps, phase by phase (§2.2):
    // inputs, then the trains' structure, then the infrastructure.
    m.host.apply(1, *m.world);
    m.host.apply(3, *m.world);
    m.host.apply(4, *m.world);
    m.seen.now += dt;
}

void ServerSession::after_tick_mods() {
    auto& m = *mods_;
    // net's outputs (§2.2, 6): within each player's budget; a player gone
    // takes his queue with him.
    std::set<std::uint64_t> connected;
    for (const auto& u : game_->users()) {
        if (u.connected) connected.insert(u.id);
    }
    for (const auto id : m.connected) {
        if (!connected.contains(id)) m.host.player_left(id);
    }
    m.connected = std::move(connected);
    // What was set for cars alone this tick (the mods' car:SetData, a
    // placement's kept data): on the cars for their players.
    for (const auto car : game_->take_car_data_changes()) m.host.car_data_changed(car, game_->car_data_set(car), game_->car_data_by(car));
    m.host.end_tick(m.last_tick_real);
    m.seen.time_of_day = game_->time_of_day();
    m.seen.paused = game_->paused();
    m.seen.speed = game_->clock_speed();
}

std::string ServerSession::reload_mod(const std::string_view id, const bool keep_state) {
    if (!mods_) return tr("no script mods run on this server (--mod <id> at the start)");
    const auto result = mods_->host.reload(id, keep_state);
    if (result.ok) remake_bundle(id);
    // Each mod's line went to the journal from the host; the answer tells them again.
    return result.message;
}

// --- the mods' messages and the forms (protocol v2 revision 3) ----------------------

void ServerSession::send_mod_list(const std::uint32_t user) {
    auto& m = *mods_;
    net::v2::ModList list;
    for (const auto& b : m.bundles)
        list.mods.push_back({.id = b.id, .version = b.version, .name = b.name, .hash = b.hash, .size = static_cast<std::uint64_t>(b.bytes.size())});
    if (game_->send_mods_message(user, static_cast<std::uint32_t>(net::v2::MessageType::mod_list), net::v2::encode(list))) {
        m.offered.insert(user);
    } else {
        m.old.insert(user);
    }
}

void ServerSession::remake_bundle(const std::string_view id) {
    auto& m = *mods_;
    auto catalog = mods::server_mods(settings_.mods_folder.empty() ? settings_.root : settings_.mods_folder, {std::string(id)});
    bool changed = false;
    for (const auto& source : catalog.mods) {
        std::string why;
        auto bundle = mods::make_bundle(source, settings_.data / "server" / "mod_bundles", why);
        if (!bundle) {
            game_->log_line(tr("warning: ") + why);
            continue;
        }
        const auto it = std::find_if(m.bundles.begin(), m.bundles.end(), [&](const mods::ModBundle& b) { return b.id == bundle->id; });
        if (it != m.bundles.end() && it->hash == bundle->hash) continue;
        if (it != m.bundles.end()) *it = std::move(*bundle);
        else m.bundles.push_back(std::move(*bundle));
        changed = true;
    }
    if (!changed) return;
    for (const auto user : std::set<std::uint32_t>(m.offered)) send_mod_list(user);
}

void ServerSession::mods_message(const std::uint32_t user, const std::uint32_t type, const net::ByteView body) {
    using net::v2::MessageType;
    switch (static_cast<MessageType>(type)) {
    case MessageType::mod_event:
    case MessageType::mod_event_latest:
        if (const auto e = net::v2::decode_mod_event(body); e && mods_) {
            mods_->host.receive({.name = e->name, .body = e->body, .player = user, .unreliable = type == static_cast<std::uint32_t>(MessageType::mod_event_latest)});
        }
        return;
    case MessageType::mod_ask:
        if (const auto ask = net::v2::decode_mod_ask(body); ask && mods_) {
            auto& queue = mods_->asks[user];
            if (queue.size() < asks_most) queue.push_back(*ask);
        }
        return;
    case MessageType::form_event:
    case MessageType::form_closed:
        (void)forms_->received(user, type, body, now_);
        return;
    case MessageType::tape_part:
        if (const auto part = net::v2::decode_tape_part(body); part && tapes_) {
            // Whose it is and his train's number: his first piece's alone.
            std::string nick;
            std::uint32_t number = 0;
            if (part->offset == 0) {
                for (const auto& u : game_->users()) {
                    if (u.id != user) continue;
                    nick = u.nick;
                    for (const auto& t : game_->trains())
                        if (number == 0 && std::find(u.trains.begin(), u.trains.end(), t.id) != u.trains.end()) number = t.number;
                }
            }
            tapes_->part(user, nick, number, *part, now_);
        }
        return;
    default:
        return; // the server's own messages coming back: left
    }
}

void ServerSession::step_players(const double real_dt) {
    std::set<std::uint32_t> now;
    for (const auto& u : game_->users()) {
        if (u.connected && !u.console) now.insert(u.id);
    }
    for (const auto id : players_) {
        if (now.contains(id)) continue;
        forms_->user_left(id);
        tapes_->user_left(id);
        if (mods_) {
            mods_->offered.erase(id);
            mods_->old.erase(id);
            mods_->asks.erase(id);
            mods_->budget.erase(id);
        }
    }
    players_ = std::move(now);
    if (!mods_) return;
    auto& m = *mods_;
    // The mods' list to each player come (his openRTS downloads what it has not).
    for (const auto id : players_) {
        if (!m.offered.contains(id) && !m.old.contains(id)) send_mod_list(id);
    }
    // The parts asked, one mod_part each, within the player's 2 MB a second.
    for (auto& [user, queue] : m.asks) {
        auto& budget = m.budget[user];
        budget = std::min(download_per_s, budget + real_dt * download_per_s);
        while (!queue.empty() && budget >= static_cast<double>(net::v2::mod_part_most)) {
            const auto ask = queue.front();
            queue.pop_front();
            net::v2::ModPart part{.id = ask.id, .hash = ask.hash, .offset = ask.offset};
            const auto it = std::find_if(m.bundles.begin(), m.bundles.end(), [&](const mods::ModBundle& b) { return b.id == ask.id; });
            if (it == m.bundles.end()) {
                part.error = "unknown";
            } else if (it->hash != ask.hash) {
                part.error = "changed"; // reloaded meanwhile: the list again has its new hash
            } else if (ask.offset > it->bytes.size()) {
                part.error = "offset";
            } else {
                part.total = it->bytes.size();
                part.data = it->bytes.substr(static_cast<std::size_t>(ask.offset), net::v2::mod_part_most);
            }
            budget -= static_cast<double>(std::max<std::size_t>(part.data.size(), 256));
            (void)game_->send_mods_message(user, static_cast<std::uint32_t>(net::v2::MessageType::mod_part), net::v2::encode(part));
        }
    }
}

bool ServerSession::set_mod_setting(const std::string_view id, const std::string_view name, const core::json5::Value& value, std::string& error,
                                    const std::string_view who) {
    if (!mods_) {
        error = tr("no script mods run on this server (--mod <id> at the start)");
        return false;
    }
    auto& host = mods_->host;
    // Its value before, for the journal.
    std::string before;
    for (const auto& s : host.status()) {
        if (s.id != id) continue;
        for (const auto& setting : s.settings) {
            if (setting.name == name) before = mods::value_text(setting.value);
        }
    }
    if (!host.set_setting(id, name, value)) {
        error = trf("mod %s has no setting %s that takes %s", std::string(id).c_str(), std::string(name).c_str(), mods::value_text(value).c_str());
        return false;
    }
    for (const auto& s : host.status()) {
        if (s.id != id) continue;
        if (!mods::save_settings(s.id, s.settings, mods_->settings_folder, error)) {
            game_->log_line(tr("error: ") + error);
            error.clear(); // set all the same, for this run
        }
        // Who, the mod, the setting, its value before and now (the user, 2026-12-18).
        game_->log_line(trf("mod %s: the setting %s changed from %s to %s (by %s)", s.id.c_str(), std::string(name).c_str(), before.c_str(),
                            mods::value_text(value).c_str(), std::string(who).c_str()));
    }
    return true;
}

bool ServerSession::watching_mods() const noexcept {
    return mods_ && mods_->watch;
}

void ServerSession::watch_mods(const bool on) {
    if (mods_) mods_->watch = on;
}

bool ServerSession::native_modules() const noexcept {
    return mods_ && mods_->native.enabled;
}

// The rules to the host; the mods whose modules may load now reloaded.
static void apply_native(ServerSession& session, mods::ModHost& host, const mods::ModHost::NativePolicy& policy) {
    host.set_native(policy);
    std::set<std::string> again;
    for (const auto& m : host.native_modules()) {
        if (m.state == mods::ModHost::NativeState::allowed) again.insert(m.mod);
    }
    for (const auto& id : again) (void)session.reload_mod(id);
}

void ServerSession::set_native_modules(const bool on) {
    if (!mods_ || mods_->native.enabled == on) return;
    mods_->native.enabled = on;
    game_->log_line(on ? tr("mods: native modules are on: a confirmed DLL of a mod is loaded") : tr("mods: native modules are off: no new DLL of a mod is loaded"));
    apply_native(*this, mods_->host, mods_->native);
}

std::string ServerSession::confirm_native_module(const std::string_view hash) {
    if (!mods_) return tr("no script mods run on this server (--mod <id> at the start)");
    const std::string folded = core::fold_case(hash);
    if (folded.size() != 64 || folded.find_first_not_of("0123456789abcdef") != std::string::npos)
        return tr("mod native allow: a file's SHA-256 expected, 64 hex digits (mod native lists them)");
    auto& m = *mods_;
    if (std::find(m.native.allowed.begin(), m.native.allowed.end(), folded) == m.native.allowed.end()) {
        m.native.allowed.push_back(folded);
        std::error_code ignored;
        std::filesystem::create_directories(m.native_file.parent_path(), ignored);
        std::ofstream(m.native_file, std::ios::app) << folded << '\n';
    }
    game_->log_line(trf("mods: the native module's file %s is confirmed", folded.c_str()));
    apply_native(*this, m.host, m.native);
    return m.native.enabled ? trf("the file %s is confirmed: its module loads when its mod asks for it", folded.c_str())
                            : trf("the file %s is confirmed; native modules are off still (mod native on, or the key --native-modules)", folded.c_str());
}

// A native module's line for the console.
static std::string native_line(const mods::ModHost::NativeModule& m) {
    using State = mods::ModHost::NativeState;
    const char* what = m.state == State::loaded        ? tr("loaded, runs")
                       : m.state == State::allowed     ? tr("confirmed, not loaded now")
                       : m.state == State::unconfirmed ? tr("not confirmed")
                       : m.state == State::off         ? tr("native modules are off")
                       : m.state == State::missing     ? tr("its file is not there")
                                                       : tr("refused");
    std::string out = trf("Mod %s, native module %s: %s", m.mod.c_str(), m.name.c_str(), what);
    if (!m.hash.empty()) out += "\n  " + trf("SHA-256 of the file: %s", m.hash.c_str());
    if (!m.file.empty()) out += "\n  " + trf("Its file: %s", m.file.c_str());
    return out;
}

std::string ServerSession::mods_command(const std::vector<std::string>& words) {
    if (!mods_) return tr("no script mods run on this server (--mod <id> at the start)");
    auto& host = mods_->host;
    const auto command = core::fold_case(words[0]);
    if (command == "mods") {
        std::string out;
        for (const auto& s : host.status()) {
            const char* state = s.state == mods::ModState::running ? tr("works") : s.state == mods::ModState::paused ? tr("is paused") : tr("did not load");
            out += trf("%s %s (%s): %s; %.2f ms a tick, %.0f KB, %zu timers, %zu handlers, %zu errors", s.id.c_str(), s.version.c_str(), s.name.c_str(),
                       state, s.average_ms, static_cast<double>(s.memory) / 1024.0, s.timers, s.connections, s.error_count);
            if (!s.why.empty()) out += " — " + s.why;
            out += '\n';
            if (!s.errors.empty()) out += "  " + s.errors.back().text.substr(0, s.errors.back().text.find('\n')) + '\n';
        }
        // Their native modules, each with its file's hash.
        for (const auto& m : host.native_modules()) out += native_line(m) + '\n';
        if (out.empty()) return tr("no script mods loaded");
        out.pop_back();
        return out;
    }
    const std::string usage = std::string(tr("mod pause|resume|reload|settings <id> | mod reload <id> fresh | mod set <id> <setting> <value> | mod watch on|off")) +
                              "\n" + tr("mod break <id> <file> <line> | mod unbreak <id> [<file> <line>] | mod breaks (the debugger: the game does not stop)") +
                              "\n" + tr("mod native | mod native on|off | mod native allow <sha256> (the mods' DLLs: programs with full access to this computer)");
    // Native modules: the list with the hashes; the switch; a file confirmed.
    if (words.size() >= 2 && core::fold_case(words[1]) == "native") {
        if (words.size() == 2) {
            std::string out = native_modules() ? tr("native modules are on") : tr("native modules are off (mod native on, or the key --native-modules)");
            for (const auto& m : host.native_modules()) out += '\n' + native_line(m);
            return out;
        }
        const auto what = core::fold_case(words[2]);
        if (what == "on" || what == "off") {
            set_native_modules(what == "on");
            return native_modules() ? tr("native modules are on") : tr("native modules are off (mod native on, or the key --native-modules)");
        }
        if (what == "allow" && words.size() >= 4) return confirm_native_module(words[3]);
        return usage;
    }
    // The debugger (stage 6): its breakpoints, each with its last pass's stack and locals.
    if (words.size() >= 2 && core::fold_case(words[1]) == "breaks") {
        std::string out;
        for (const auto& b : host.breakpoints()) {
            out += trf("mod %s, %s line %d: passed %llu times", b.mod.c_str(), b.file.c_str(), b.line, static_cast<unsigned long long>(b.hits)) + '\n';
            for (const auto& frame : b.stack) out += "  " + frame + '\n';
            for (const auto& [name, value] : b.locals) out += "    " + name + " = " + value + '\n';
        }
        if (out.empty()) return tr("no breakpoints");
        out.pop_back();
        return out;
    }
    if (words.size() < 3) return usage;
    const auto what = core::fold_case(words[1]);
    if (what == "break") {
        if (words.size() < 5) return usage;
        std::string error;
        const auto line = host.set_breakpoint(words[2], words[3], std::atoi(words[4].c_str()), error);
        return line ? trf("breakpoint: mod %s, %s line %d", words[2].c_str(), words[3].c_str(), *line) : std::string(tr("error: ")) + error;
    }
    if (what == "unbreak") {
        if (words.size() < 4) {
            for (const auto& b : host.breakpoints()) {
                if (b.mod == words[2]) (void)host.clear_breakpoint(b.mod, b.file, b.line);
            }
            return trf("mod %s: its breakpoints removed", words[2].c_str());
        }
        const int line = words.size() > 4 ? std::atoi(words[4].c_str()) : 0;
        return host.clear_breakpoint(words[2], words[3], line) ? trf("mod %s: its breakpoints removed", words[2].c_str()) : std::string(tr("no such breakpoint"));
    }
    // A dispatcher's console (ДСП, ДНЦ) from afar never gets here (its
    // commands: the set_console_commands above refuses `mod`).
    if (what == "pause") return host.pause(words[2]) ? trf("mod %s paused", words[2].c_str()) : trf("mod %s is not running", words[2].c_str());
    if (what == "resume") return host.resume(words[2]) ? trf("mod %s resumed", words[2].c_str()) : trf("mod %s is not paused", words[2].c_str());
    if (what == "reload") return reload_mod(words[2], !(words.size() > 3 && core::fold_case(words[3]) == "fresh"));
    if (what == "watch") {
        const auto on = core::fold_case(words[2]);
        if (on != "on" && on != "off") return usage;
        watch_mods(on == "on");
        return on == "on" ? tr("the mods' files watched: a changed mod is reloaded") : tr("the mods' files not watched");
    }
    if (what == "settings") {
        for (const auto& s : host.status()) {
            if (s.id != words[2]) continue;
            if (s.settings.empty()) return trf("mod %s has no settings", s.id.c_str());
            std::string out;
            for (const auto& setting : s.settings) {
                out += trf("%s = %s (%s; mod.json5's default %s)", setting.name.c_str(), mods::value_text(setting.value).c_str(), setting.label.c_str(),
                           mods::value_text(setting.initial).c_str());
                out += '\n';
            }
            out.pop_back();
            return out;
        }
        return trf("mod %s is not among the server's mods", words[2].c_str());
    }
    if (what == "set") {
        if (words.size() < 5) return usage;
        std::string typed = words[4];
        for (std::size_t w = 5; w < words.size(); ++w) typed += ' ' + words[w];
        for (const auto& s : host.status()) {
            if (s.id != words[2]) continue;
            for (const auto& setting : s.settings) {
                if (setting.name != words[3]) continue;
                const auto value = setting.parse(typed);
                std::string error;
                if (!value) return trf("mod %s: %s = %s does not fit it", s.id.c_str(), setting.name.c_str(), typed.c_str());
                if (!set_mod_setting(s.id, setting.name, *value, error, tr("the server's console"))) return std::string(tr("error: ")) + error;
                return trf("mod %s: %s = %s", s.id.c_str(), setting.name.c_str(), mods::value_text(*value).c_str());
            }
            return trf("mod %s has no setting %s (mod settings %s)", s.id.c_str(), words[3].c_str(), s.id.c_str());
        }
        return trf("mod %s is not among the server's mods", words[2].c_str());
    }
    return usage;
}

ServerSession::~ServerSession() {
    // The mods first: MOD.Unloading while the game is there.
    mods_.reset();
    exit_points_.reset();
    spawn_points_.reset();
    // Those whose tapes came are told before the goodbye.
    tapes_.reset();
    server_activity(ServerActivity::saving);
    if (game_ && route_ && settings_.autosave_minutes > 0.0) (void)autosave_placement(*game_, *route_);
    if (game_ && route_ && game_->industry().changes() != industry_saved_) (void)save_industry(*game_, *route_);
    if (game_ && route_ && game_->stores().text() != stores_saved_) (void)save_stores_file(*game_, *route_);
    if (game_ && route_ && game_->works().text() != works_saved_) (void)save_works_file(*game_, *route_);
    // Protocol v2's goodbye, a moment to go out before the sockets shut.
    if (game_ && game_->farewell() > 0) std::this_thread::sleep_for(std::chrono::milliseconds(200));
    // Before the game: each takes its hook off it as it goes.
    signalling_route_.reset();
    signalling_.reset();
    game_.reset();
    if (dump_) dump_->stop("server stopped");
    if (tcp_) tcp_->stop();
    server_log(tr("server stopped"));
}

void ServerSession::step(const double now) {
    const auto began = std::chrono::steady_clock::now();
    auto events = tcp_->take_events();
    for (auto& event : events) {
        switch (event.kind) {
        case NetEvent::Kind::connected:
            dump_->note(event.connection, "connected from " + event.address);
            server_activity(ServerActivity::connected, event.connection);
            server_log(trf("connection %u from %s", static_cast<unsigned>(event.connection), event.address.c_str()));
            game_->connected(event.connection, std::move(event.address));
            break;
        case NetEvent::Kind::package:
            dump_->received(event.connection, event.id, event.body);
            server_activity(ServerActivity::package, event.connection, event.id, static_cast<std::uint32_t>(event.body.size()));
            // A package the game cannot take (a bug of the server's or a
            // broken one) costs that package, not the server with everyone on
            // it; the journal says which.
            try {
                game_->received(event.connection, event.id, event.body, {.train = event.stamp_train, .version = event.stamp_version}, event.at_us,
                                event.datagram);
            } catch (const std::exception& e) {
                const auto name = net::package_name(event.id);
                game_->log_line(trf("error in package 0x%04X %s (%zu bytes) from connection %u: %s", static_cast<unsigned>(event.id),
                                    std::string(name).c_str(), event.body.size(), static_cast<unsigned>(event.connection), e.what()));
            } catch (...) {
                const auto name = net::package_name(event.id);
                game_->log_line(trf("error in package 0x%04X %s (%zu bytes) from connection %u: %s", static_cast<unsigned>(event.id),
                                    std::string(name).c_str(), event.body.size(), static_cast<unsigned>(event.connection),
                                    tr("an exception that is not a std::exception")));
            }
            break;
        case NetEvent::Kind::closed:
            dump_->note(event.connection, "closed: " + (event.why.empty() ? std::string("?") : event.why));
            server_activity(ServerActivity::closed, event.connection);
            server_log(trf("connection %u closed: %s", static_cast<unsigned>(event.connection),
                           event.why.empty() ? "?" : event.why.c_str()));
            game_->closed(event.connection);
            break;
        case NetEvent::Kind::note:
            server_log(trf("connection %u: %s", static_cast<unsigned>(event.connection), event.why.c_str()));
            break;
        case NetEvent::Kind::message:
            dump_->message(event.connection, event.type, event.body, true);
            server_activity(ServerActivity::package, event.connection, 0, static_cast<std::uint32_t>(event.body.size()));
            try {
                game_->received_message(event.connection, event.type, event.body);
            } catch (const std::exception& e) {
                game_->log_line(trf("error in message %u %s (%zu bytes) from connection %u: %s", static_cast<unsigned>(event.type),
                                    std::string(net::v2::message_name(event.type)).c_str(), event.body.size(),
                                    static_cast<unsigned>(event.connection), e.what()));
            }
            break;
        }
    }
    server_activity(ServerActivity::step);
    const double real_dt = std::max(0.0, now - now_);
    now_ = now;
    if (mods_) step_mods(now);
    game_->tick(now);
    if (mods_) after_tick_mods();
#ifdef OPENRTS_SERVER_SIGNALLING
    if (signalling_) signalling_->step(real_dt);
    if (signalling_route_) signalling_route_->step(real_dt);
#endif
    step_players(real_dt);
    tapes_->step();
    // Trains lifted off the track once their player's openRTS sent their
    // state (lift_train; told in the journal and to the consoles).
    (void)finish_lifts(*game_, *route_);
    exit_points_->step();
    spawn_points_->step(now);
    // The packet dump stopped by itself (its size limit, a write error).
    if (const auto stopped = dump_->take_stopped(); !stopped.empty()) game_->log_line(stopped);
    if (settings_.autosave_minutes > 0.0 && now - autosaved_at_ >= settings_.autosave_minutes * 60.0) {
        autosaved_at_ = now;
        server_activity(ServerActivity::saving);
        (void)autosave_placement(*game_, *route_);
        if (mods_) mods_->host.save_storage(); // storage.Save with the autosave
    }
    // The industry's statistics written at most every 30 s while they change.
    if (game_->industry().changes() != industry_saved_ && now - industry_saved_at_ >= 30.0) {
        industry_saved_at_ = now;
        industry_saved_ = game_->industry().changes();
        server_activity(ServerActivity::saving);
        if (const auto problem = save_industry(*game_, *route_); !problem.empty()) {
            std::cout << problem << std::endl;
            server_log(problem);
        }
    }
    // The open stores' and the works' stocks, at most once a minute.
    if (now - stores_saved_at_ >= 60.0) {
        stores_saved_at_ = now;
        const auto save = [&](std::string text, std::string& saved, const auto& write) {
            if (text == saved) return;
            saved = std::move(text);
            server_activity(ServerActivity::saving);
            if (const auto problem = write(*game_, *route_); !problem.empty()) {
                std::cout << problem << std::endl;
                server_log(problem);
            }
        };
        if (!game_->stores().empty()) save(game_->stores().text(), stores_saved_, save_stores_file);
        if (!game_->works().empty()) save(game_->works().text(), works_saved_, save_works_file);
    }
    server_activity(ServerActivity::idle);
    const double took = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
    status_steps_ms_ += took;
    status_longest_ms_ = std::max(status_longest_ms_, took);
    ++status_steps_;
    if (took >= 1000.0) server_log(trf("a slow step: %.0f ms (%zu network events)", took, events.size()));
    if (now - status_at_ >= 60.0) log_status(now);
}

void ServerSession::log_status(const double now) {
    const auto net = tcp_->stats();
    const double seconds = std::max(1.0, now - status_at_);
    std::size_t connected = 0, playing = 0, consoles = 0;
    for (const auto& user : game_->users()) {
        if (!user.connected) continue;
        ++connected;
        if (user.console) ++consoles;
        if (user.playing) ++playing;
    }
    server_log(trf("status: %zu connected (%zu playing, %zu dispatchers), %zu trains; steps %.1f ms on average, %.0f ms at most; "
                   "in %.1f KB/s (%.0f packages/s), out %.1f KB/s; %zu packages wait to be sent (%.0f KB), at most %.0f KB to connection %u; "
                   "memory %s",
                   connected, playing, consoles, game_->trains().size(), status_steps_ ? status_steps_ms_ / static_cast<double>(status_steps_) : 0.0,
                   status_longest_ms_, static_cast<double>(net.bytes_in - status_net_.bytes_in) / 1024.0 / seconds,
                   static_cast<double>(net.packages_in - status_net_.packages_in) / seconds,
                   static_cast<double>(net.bytes_out - status_net_.bytes_out) / 1024.0 / seconds, net.waiting, net.waiting_bytes / 1024.0,
                   net.most_waiting_bytes / 1024.0, static_cast<unsigned>(net.most_waiting), process_status().c_str()));
    status_at_ = now;
    status_net_ = net;
    status_steps_ms_ = status_longest_ms_ = 0.0;
    status_steps_ = 0;
}

std::string ServerSession::command(const std::string_view line, bool& quit) {
    server_activity(ServerActivity::command);
    // The script mods' commands are the server's console's alone.
    const auto words = command_words(line);
    const auto first = words.empty() ? std::string{} : core::fold_case(words[0]);
    if (first == "mods" || first == "mod") return mods_command(words);
    if (first == "spawn") return spawn_points_->command(words);
    if (first == "despawn") return exit_points_->command(words);
    if (first == "destination" && words.size() > 1 && core::fold_case(words[1]) == "random") {
        if (words.size() > 3) return "usage: destination random [on|off]";
        if (words.size() == 3) {
            const auto what = core::fold_case(words[2]);
            if (what != "on" && what != "off") return "usage: destination random [on|off]";
            exit_points_->set_random(what == "on");
        }
        return std::string(exit_points_->random() ? tr("the cars' destinations are chosen at random") : tr("the cars' destinations: the nearest place that suits"));
    }
    if (first == "tapes") {
        if (words.size() > 2) return "usage: tapes [<number> | on | off]";
        if (words.size() == 2) {
            const auto what = core::fold_case(words[1]);
            if (what != "on" && what != "off") return tape_text(*tapes_, static_cast<std::uint32_t>(std::strtoul(what.c_str(), nullptr, 10)));
            tapes_->take(what == "on");
        }
        return tapes_text(*tapes_);
    }
    // What the sending and the receiving are made of (KindTraffic).
    if (first == "packets" && words.size() >= 2 && core::fold_case(words[1]) == "counts") {
        const bool reset = words.size() == 3 && core::fold_case(words[2]) == "reset";
        if (words.size() > 3 || (words.size() == 3 && !reset)) return "usage: packets counts [reset]";
        auto answer = kinds_report();
        if (reset) {
            reset_kinds();
            answer += '\n';
            answer += tr("counted anew from now");
        }
        return answer;
    }
#ifdef OPENRTS_SERVER_SIGNALLING
    if (first == "signalling" && signalling_) return signalling_->command(words);
    if (first == "signalling" && signalling_route_) {
        // What a signalling file says of the map it is made for.
        if (words.size() == 2 && core::fold_case(words[1]) == "base") {
            const auto base = signalling::signalling_base(route_->vfs(), route_->route_path());
            return trf("for the map's signalling.json5: base: { tdb: \"%s\", world: \"%s\", sigcfg: \"%s\" },", base.tdb.c_str(), base.world.c_str(), base.sigcfg.c_str());
        }
        return signalling_route_->command(words);
    }
#endif
    if (first == "signalling") return std::string(tr("no consoles' line on this server (--signalling-line)"));
    auto answer = run_command(*game_, *route_, line, quit);
    if (first == "help" || first == "?") {
        answer += '\n';
        answer += tr("  mods                           the script mods: running or paused, their time and memory, the last error\n"
                     "  mod pause|resume <id>          a script mod paused or resumed (one over its time limit is paused)\n"
                     "  mod reload <id> [fresh]        a script mod's files read again and its new version run; the old one runs on if it fails\n"
                     "                                 (fresh: without MOD.Save and MOD.Load)\n"
                     "  mod settings <id>              its settings from mod.json5 and the values set\n"
                     "  mod set <id> <setting> <value> a setting set (kept in the server's folder)\n"
                     "  mod watch on|off               a mod whose files change reloaded by itself");
        answer += '\n';
        answer += tr("  mod native                     the mods' native modules (DLL) with their files' SHA-256\n"
                     "  mod native on|off              the mods' native modules loaded or not (off by default: a DLL has full access to this computer)\n"
                     "  mod native allow <sha256>      a native module's file confirmed: it may be loaded");
        answer += '\n';
        answer += tr("  signalling [pause|go|speed <n>|restart]  the dispatchers' consoles' line: who sits where, its time, its scenario anew");
        answer += '\n';
        answer += tr("  tapes [<number>]               the speed recorder tapes the drivers handed in and what was found on them; one's findings\n"
                     "  tapes on|off                   the drivers' tapes taken for decoding or not");
        answer += '\n';
        answer += tr("  spawn                          the points where freight trains appear: how many of each's trains are there, what holds it\n"
                     "  spawn add <node> <offset> <forward|back> [name]  a point put: the trains' front there; the cars suit the route's industries,\n"
                     "                                 the engine the line; each comes on a free track, stands and waits for a driver\n"
                     "  spawn <point> now              one train more, by the host's word\n"
                     "  spawn <point> on|off|remove    trains by themselves or not; the point removed (its trains stay)\n"
                     "  spawn <point> keep <trains>    so many of its trains on the track; every <s>: how often it looks\n"
                     "  spawn <point> consists <text>|any  cars only of the consists with the text in their name or folder\n"
                     "  spawn <point> place <industry>|any  cars only for one place (its number: destination)\n"
                     "  spawn <point> name <text> | move <node> <offset> <forward|back>\n"
                     "  spawn limit <trains>           the most trains of all the points together");
        answer += '\n';
        answer += tr("  despawn                        the points where TRAFFIC trains leave the map: which trains have gone, how many cars are sent there\n"
                     "  despawn add <node> <offset> [forward|back] [name]  a point put; no way given: to the nearer end of the track\n"
                     "  despawn <exit> on|off|turn|remove  trains leave there or not; its way out turned; the point removed\n"
                     "  despawn <exit> name <text> | move <node> <offset> [forward|back]\n"
                     "  destination random [on|off]    a car just loaded or unloaded goes to any place that suits it or off the map, or to the nearest");
        answer += '\n';
        answer += tr("  packets counts [reset]         what went out and came in by kind of package: how many, bytes, a second, its share\n"
                     "                                 (reset: counted anew from now)");
    }
    return answer;
}

std::uint16_t ServerSession::port() const {
    return tcp_->port();
}

std::vector<ConnectionTraffic> ServerSession::traffic() const {
    return tcp_->traffic();
}

std::string ServerSession::kinds_report() const {
    const auto kinds = tcp_->kinds();
    const double seconds = std::max(1.0, now_ - kinds_began_);
    std::size_t connected = 0;
    for (const auto& user : game_->users()) connected += user.connected ? 1 : 0;
    std::string out;
    for (const bool incoming : {false, true}) {
        std::uint64_t bytes = 0, count = 0;
        for (const auto& k : kinds) {
            if ((k.way == KindTraffic::Way::in_tcp || k.way == KindTraffic::Way::in_udp) != incoming) continue;
            bytes += k.bytes;
            count += k.count;
        }
        if (!out.empty()) out += '\n';
        const double kb = static_cast<double>(bytes) / 1024.0;
        const auto packages = static_cast<unsigned long long>(count);
        const double rate = static_cast<double>(count) / seconds;
        const double each = connected ? kb / seconds / static_cast<double>(connected) : 0.0;
        out += incoming ? trf("received in %.0f s: %.1f KB (%.2f KB/s), %llu packages (%.0f a second); connected now: %zu (%.2f KB/s each)", seconds, kb,
                              kb / seconds, packages, rate, connected, each)
                        : trf("sent in %.0f s: %.1f KB (%.2f KB/s), %llu packages (%.0f a second); connected now: %zu (%.2f KB/s each)", seconds, kb,
                              kb / seconds, packages, rate, connected, each);
        // The kinds of this way, TCP and UDP together, the largest first.
        std::vector<const KindTraffic*> rows;
        for (const auto& k : kinds)
            if ((k.way == KindTraffic::Way::in_tcp || k.way == KindTraffic::Way::in_udp) == incoming) rows.push_back(&k);
        std::stable_sort(rows.begin(), rows.end(), [](const KindTraffic* a, const KindTraffic* b) { return a->bytes > b->bytes; });
        for (const auto* k : rows) {
            const bool udp = k->way == KindTraffic::Way::out_udp || k->way == KindTraffic::Way::in_udp;
            char kind[64];
            if (k->message && k->kind == KindTraffic::other) {
                std::snprintf(kind, sizeof kind, "v2 ?");
            } else if (k->message) {
                const auto name = net::v2::message_name(k->kind);
                std::snprintf(kind, sizeof kind, "v2 %-4u %.*s", static_cast<unsigned>(k->kind), static_cast<int>(name.size()), name.data());
            } else {
                const auto name = net::package_name(static_cast<std::uint16_t>(k->kind));
                std::snprintf(kind, sizeof kind, "0x%04X  %.*s", static_cast<unsigned>(k->kind), static_cast<int>(name.size()), name.data());
            }
            out += '\n';
            out += trf("  %s %-36s %9llu %8.1f/s %10.1f KB %8.2f KB/s %5.1f %% %6.0f B each", udp ? "UDP" : "TCP", kind,
                       static_cast<unsigned long long>(k->count), static_cast<double>(k->count) / seconds, static_cast<double>(k->bytes) / 1024.0,
                       static_cast<double>(k->bytes) / 1024.0 / seconds, bytes ? 100.0 * static_cast<double>(k->bytes) / static_cast<double>(bytes) : 0.0,
                       k->count ? static_cast<double>(k->bytes) / static_cast<double>(k->count) : 0.0);
        }
    }
    // What the sockets took meanwhile: less than the kinds' sum by what a
    // newer package took the place of in a slow connection's queue.
    const auto net = tcp_->stats();
    const double wire_out = static_cast<double>(net.bytes_out - kinds_base_out_) / 1024.0;
    const double wire_in = static_cast<double>(net.bytes_in - kinds_base_in_) / 1024.0;
    out += '\n';
    out += trf("through the sockets in that time: out %.1f KB (%.2f KB/s), in %.1f KB (%.2f KB/s)", wire_out, wire_out / seconds, wire_in,
               wire_in / seconds);
    return out;
}

void ServerSession::reset_kinds() {
    tcp_->reset_kinds();
    kinds_began_ = now_;
    const auto net = tcp_->stats();
    kinds_base_out_ = net.bytes_out;
    kinds_base_in_ = net.bytes_in;
}

} // namespace openrts::server
